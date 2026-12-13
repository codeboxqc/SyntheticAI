#include "ai/libinfer_engine.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef STUDIO_HAS_LIBINFER_DIRECT
#include <infer.h> // From https://github.com/codeboxqc/libinfer
#endif

namespace fs = std::filesystem;

namespace studio {

LibInferEngine::~LibInferEngine() {
    cancelGeneration();
    if (worker_.joinable()) worker_.join();
    unloadModel();
}

void LibInferEngine::cancelGeneration() {
    cancel_.store(true, std::memory_order_release);
#ifdef STUDIO_HAS_LIBINFER_DIRECT
    if (directCtx_) {
        infer_abort(static_cast<infer_ctx*>(directCtx_));
    }
#endif
#ifndef _WIN32
    int pid = activeChildPid_.load(std::memory_order_acquire);
    if (pid > 0) {
        ::kill(static_cast<pid_t>(pid), SIGTERM);
    }
#endif
}

bool LibInferEngine::loadModel(const InferConfig& cfg, const GgufMetadata& meta,
                               const MemoryEstimate& est, std::string& errorMsg) {
    unloadModel();
    std::lock_guard<std::mutex> lk(engineMtx_);

    if (!fs::exists(cfg.modelPath)) {
        errorMsg = "GGUF model file does not exist: " + cfg.modelPath;
        return false;
    }
    if (!meta.validGguf || !meta.llamaCppSupported) {
        errorMsg = "Unsupported or invalid GGUF architecture: " + meta.architecture;
        return false;
    }

    activeCfg_ = cfg;
    activeMeta_ = meta;
    activeEst_ = est;
    if (activeCfg_.gpuLayers < 0) activeCfg_.gpuLayers = est.recommendedGpuLayers;

#ifdef STUDIO_HAS_LIBINFER_DIRECT
    infer_model_params params = infer_model_default_params();
    params.requested_ctx = activeCfg_.contextLength;
    params.n_gpu_layers = activeCfg_.gpuLayers;
    params.allow_gpu_layer_reduction = true;
    params.allow_ctx_reduction = true;
    switch (activeCfg_.kvQuant) {
        case KvCacheQuant::Q8_0: params.kv_type_k = INFER_KV_TYPE_Q8_0; params.kv_type_v = INFER_KV_TYPE_Q8_0; break;
        case KvCacheQuant::Q4_0: params.kv_type_k = INFER_KV_TYPE_Q4_0; params.kv_type_v = INFER_KV_TYPE_Q4_0; break;
        default:                 params.kv_type_k = INFER_KV_TYPE_F16;  params.kv_type_v = INFER_KV_TYPE_F16;  break;
    }
    if (activeCfg_.profile == "max_speed") params.profile = INFER_PROFILE_MAX_SPEED;
    else if (activeCfg_.profile == "max_model_size") params.profile = INFER_PROFILE_MAX_MODEL_SIZE;
    else params.profile = INFER_PROFILE_BALANCED;

    char errBuf[512] = {};
    infer_model* mdl = infer_model_load(activeCfg_.modelPath.c_str(), &params, errBuf, sizeof(errBuf));
    if (!mdl) {
        errorMsg = errBuf[0] ? errBuf : "libinfer failed to load GGUF model into memory.";
        return false;
    }
    infer_ctx* ctx = infer_ctx_create_from_model(mdl, &params, errBuf, sizeof(errBuf));
    if (!ctx) {
        errorMsg = errBuf[0] ? errBuf : "libinfer failed to create inference context.";
        infer_model_free(mdl);
        return false;
    }
    infer_sampler_params sp = infer_sampler_default_params();
    sp.temperature = activeCfg_.temperature;
    (void)infer_set_sampler(ctx, &sp);

    directModel_ = mdl;
    directCtx_ = ctx;
    loaded_.store(true, std::memory_order_release);
    return true;
#else
    if (!fs::exists(activeCfg_.inferCliPath)) {
        for (const char* cand : {
                 "infer_cli", "./infer_cli", "./infer_cli.exe",
                 "third_party/libinfer/build/infer_cli",
                 "third_party/libinfer/build/Release/infer_cli.exe",
                 "third_party/libinfer/build/bin/infer_cli"}) {
            if (fs::exists(cand)) { activeCfg_.inferCliPath = cand; break; }
        }
    }
    if (!fs::exists(activeCfg_.inferCliPath)) {
        errorMsg = "infer_cli executable not found at: " + activeCfg_.inferCliPath;
        return false;
    }
#ifndef _WIN32
    // Ensure ggml CPU backend plugin is discoverable next to infer_cli if built into bin/
    std::error_code ec;
    fs::path cliDir = fs::path(activeCfg_.inferCliPath).parent_path();
    fs::path binCpu = cliDir / "bin" / "libggml-cpu.so";
    fs::path topCpu = cliDir / "libggml-cpu.so";
    if (!fs::exists(topCpu, ec) && fs::exists(binCpu, ec)) {
        fs::create_symlink(fs::path("bin") / "libggml-cpu.so", topCpu, ec);
    }
#endif
    loaded_.store(true, std::memory_order_release);
    return true;
#endif
}

void LibInferEngine::unloadModel() {
    cancelGeneration();
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> lk(engineMtx_);
#ifdef STUDIO_HAS_LIBINFER_DIRECT
    if (directCtx_) { infer_free(static_cast<infer_ctx*>(directCtx_)); directCtx_ = nullptr; }
    if (directModel_) { infer_model_free(static_cast<infer_model*>(directModel_)); directModel_ = nullptr; }
#endif
    loaded_.store(false, std::memory_order_release);
}

#if defined(_WIN32) && !defined(STUDIO_HAS_LIBINFER_DIRECT)
static std::string escapeShellArg(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n' || c == '\r') out.push_back(' ');
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}
#endif

#ifdef STUDIO_HAS_LIBINFER_DIRECT
static const char* kJsonObjectGbnf =
    "root   ::= object\n"
    "value  ::= object | array | string | number | (\"true\" | \"false\" | \"null\") ws\n"
    "object ::= \"{\" ws ( string \":\" ws value (\",\" ws string \":\" ws value)* )? \"}\" ws\n"
    "array  ::= \"[\" ws ( value (\",\" ws value)* )? \"]\" ws\n"
    "string ::= \"\\\"\" ( [^\"\\\\\\x7F\\x00-\\x1F] | \"\\\\\" ([\"\\\\bfnrt] | \"u\" [0-9a-fA-F]{4}) )* \"\\\"\" ws\n"
    "number ::= (\"-\"? ([0-9] | [1-9] [0-9]{0,15})) (\".\" [0-9]+)? ([eE] [-+]? [0-9] [1-9]{0,15})? ws\n"
    "ws     ::= | \" \" | \"\\n\" [ \\t]{0,20}\n";
#endif

InferDebugTrace LibInferEngine::lastDebugTrace() const {
    std::lock_guard<std::mutex> lk(debugMtx_);
    return lastTrace_;
}

void LibInferEngine::setLastParseNote(const std::string& note) {
    std::lock_guard<std::mutex> lk(debugMtx_);
    lastTrace_.parseNote = note;
}

InferResult LibInferEngine::generateSync(const std::string& systemPrompt, const std::string& userPrompt,
                                         const std::function<void(const std::string&)>& onToken,
                                         bool enforceJsonGrammar,
                                         int maxTokensOverride,
                                         float temperatureOverride,
                                         uint32_t seedOverride) {
    InferResult res;
    if (!loaded_.load(std::memory_order_acquire)) {
        res.error = "No GGUF model is currently loaded.";
        return res;
    }

    std::lock_guard<std::mutex> lk(engineMtx_);
    cancel_.store(false, std::memory_order_release);
    auto t0 = std::chrono::steady_clock::now();
    const int effMaxTokens = (maxTokensOverride > 0) ? maxTokensOverride : activeCfg_.maxTokens;
    const float effTemp = (temperatureOverride > 0.0f) ? temperatureOverride : activeCfg_.temperature;

#ifdef STUDIO_HAS_LIBINFER_DIRECT
    auto* ctx = static_cast<infer_ctx*>(directCtx_);
    (void)infer_memory_clear(ctx);
    {
        infer_sampler_params sp = infer_sampler_default_params();
        sp.temperature = effTemp;
        sp.repeat_penalty = 1.08f;
        sp.seed = seedOverride;
        (void)infer_set_sampler(ctx, &sp);
    }
    if (enforceJsonGrammar) {
        (void)infer_set_grammar(ctx, kJsonObjectGbnf);
    } else {
        (void)infer_set_grammar(ctx, nullptr);
    }

    struct StreamBridge {
        std::string* accum;
        int* tokCount;
        std::atomic<bool>* cancel;
        const std::function<void(const std::string&)>* cb;
    } bridge{&res.text, &res.tokensGenerated, &cancel_, &onToken};

    auto tokenCb = [](const char* tok, void* ud) -> bool {
        auto* b = static_cast<StreamBridge*>(ud);
        if (b->cancel->load(std::memory_order_acquire)) return false;
        std::string piece(tok ? tok : "");
        *(b->accum) += piece;
        (*(b->tokCount))++;
        if (b->cb && *(b->cb)) (*(b->cb))(piece);
        return true;
    };

    bool ok = false;
    if (systemPrompt.empty()) {
        ok = infer_generate_completion(ctx, userPrompt.c_str(), static_cast<int32_t>(effMaxTokens), tokenCb, &bridge);
    } else {
        std::vector<infer_chat_msg> msgs;
        msgs.push_back({"system", systemPrompt.c_str()});
        msgs.push_back({"user", userPrompt.c_str()});
        ok = infer_generate_chat(ctx, msgs.data(), msgs.size(),
                                 static_cast<int32_t>(effMaxTokens),
                                 tokenCb, &bridge);
        // Fallback to raw completion if model has no chat template
        if (!ok && res.text.empty() && !cancel_.load(std::memory_order_acquire)) {
            (void)infer_memory_clear(ctx);
            std::string raw = systemPrompt + "\n\nUser: " + userPrompt + "\nAssistant:\n";
            ok = infer_generate_completion(ctx, raw.c_str(), static_cast<int32_t>(effMaxTokens), tokenCb, &bridge);
        }
    }
    if (enforceJsonGrammar) {
        (void)infer_set_grammar(ctx, nullptr);
    }
    res.success = (ok && !res.text.empty() && !cancel_.load(std::memory_order_acquire));
    if (!res.success) {
        if (cancel_.load(std::memory_order_acquire)) {
            res.error = "AI generation cancelled.";
        } else {
            char errBuf[512] = {};
            infer_get_last_error(ctx, errBuf, sizeof(errBuf));
            res.error = errBuf[0] ? errBuf : "libinfer generation failed.";
        }
    }
#else
    (void)enforceJsonGrammar;
    if (!fs::exists(activeCfg_.inferCliPath)) {
        res.error = "infer_cli executable not found at: " + activeCfg_.inferCliPath +
                    ". Build codeboxqc/libinfer or enable STUDIO_ENABLE_LIBINFER=ON.";
        return res;
    }

#ifdef _WIN32
    std::ostringstream cmd;
    cmd << escapeShellArg(activeCfg_.inferCliPath)
        << " -m " << escapeShellArg(activeCfg_.modelPath)
        << " -s " << escapeShellArg(systemPrompt)
        << " -p " << escapeShellArg(userPrompt)
        << " -c " << activeCfg_.contextLength
        << " -n " << effMaxTokens
        << " -ngl " << activeCfg_.gpuLayers
        << " --temp " << effTemp;
    (void)seedOverride;
    FILE* pipe = _popen(cmd.str().c_str(), "r");
    if (!pipe) {
        res.error = "Failed to spawn libinfer CLI process.";
        return res;
    }
    char buf[256];
    while (std::fgets(buf, sizeof(buf), pipe)) {
        if (cancel_.load(std::memory_order_acquire)) break;
        std::string chunk(buf);
        res.text += chunk;
        res.tokensGenerated += std::max(1, static_cast<int>(chunk.size() / 4));
        if (onToken) onToken(chunk);
    }
    int rc = _pclose(pipe);
    res.success = (rc == 0 && !res.text.empty() && !cancel_.load(std::memory_order_acquire));
    if (!res.success) res.error = cancel_.load() ? "AI generation cancelled." : ("infer_cli exited with code " + std::to_string(rc));
#else
    // POSIX fork + execv + non-blocking poll: instant cancellation, no shell escaping issues, stderr captured cleanly
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        if (outPipe[0] >= 0) { ::close(outPipe[0]); ::close(outPipe[1]); }
        if (errPipe[0] >= 0) { ::close(errPipe[0]); ::close(errPipe[1]); }
        res.error = "Failed to create pipes for infer_cli.";
        return res;
    }

    std::vector<std::string> argStrs = {
        activeCfg_.inferCliPath,
        "-m", activeCfg_.modelPath
    };
    if (!systemPrompt.empty()) {
        argStrs.push_back("-s");
        argStrs.push_back(systemPrompt);
    }
    argStrs.push_back("-p"); argStrs.push_back(userPrompt);
    argStrs.push_back("-c"); argStrs.push_back(std::to_string(activeCfg_.contextLength));
    argStrs.push_back("-n"); argStrs.push_back(std::to_string(effMaxTokens));
    argStrs.push_back("-ngl"); argStrs.push_back(std::to_string(activeCfg_.gpuLayers));
    argStrs.push_back("--temp"); argStrs.push_back(std::to_string(effTemp));
    (void)seedOverride;
    std::vector<char*> argv;
    argv.reserve(argStrs.size() + 1);
    for (auto& s : argStrs) argv.push_back(s.data());
    argv.push_back(nullptr);

    std::ostringstream cmdLog;
    for (size_t i = 0; i < argStrs.size(); ++i) {
        if (i) cmdLog << ' ';
        cmdLog << '"' << argStrs[i] << '"';
    }
    std::string cmdDisplay = cmdLog.str();

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        res.error = "Failed to fork infer_cli process.";
        return res;
    }

    if (pid == 0) {
        // Child process
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        ::execv(activeCfg_.inferCliPath.c_str(), argv.data());
        _exit(127);
    }

    // Parent process
    ::close(outPipe[1]);
    ::close(errPipe[1]);
    ::fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
    ::fcntl(errPipe[0], F_SETFL, O_NONBLOCK);
    activeChildPid_.store(static_cast<int>(pid), std::memory_order_release);

    std::string errLog;
    bool outOpen = true;
    bool errOpen = true;
    bool timedOut = false;
    constexpr double kTimeoutSec = 120.0;
    char buf[512];

    while (outOpen || errOpen) {
        if (cancel_.load(std::memory_order_acquire)) {
            ::kill(pid, SIGTERM);
            break;
        }
        double elapsedNow = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (elapsedNow > kTimeoutSec) {
            timedOut = true;
            ::kill(pid, SIGTERM);
            break;
        }

        struct pollfd pfds[2];
        int nfds = 0;
        int outIdx = -1, errIdx = -1;
        if (outOpen) { outIdx = nfds; pfds[nfds++] = {outPipe[0], POLLIN, 0}; }
        if (errOpen) { errIdx = nfds; pfds[nfds++] = {errPipe[0], POLLIN, 0}; }

        int pr = ::poll(pfds, static_cast<nfds_t>(nfds), 100);
        if (pr <= 0) continue;

        if (outIdx >= 0 && (pfds[outIdx].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(outPipe[0], buf, sizeof(buf) - 1);
            if (n > 0) {
                std::string chunk(buf, static_cast<size_t>(n));
                res.text += chunk;
                res.tokensGenerated += std::max(1, static_cast<int>(chunk.size() / 4));
                if (onToken) onToken(chunk);
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                outOpen = false;
            }
        }
        if (errIdx >= 0 && (pfds[errIdx].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = ::read(errPipe[0], buf, sizeof(buf) - 1);
            if (n > 0) {
                errLog.append(buf, static_cast<size_t>(n));
                if (errLog.size() > 4096) errLog.erase(0, errLog.size() - 4096);
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                errOpen = false;
            }
        }
    }

    ::close(outPipe[0]);
    ::close(errPipe[0]);

    int status = 0;
    if (cancel_.load(std::memory_order_acquire) || timedOut) {
        // Wait briefly for graceful SIGTERM exit, then SIGKILL so shutdown never hangs
        for (int i = 0; i < 15; ++i) {
            if (::waitpid(pid, &status, WNOHANG) == pid) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (i == 14) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, &status, 0);
            }
        }
    } else {
        ::waitpid(pid, &status, 0);
    }
    activeChildPid_.store(-1, std::memory_order_release);

    int exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    res.success = (exitCode == 0 && !res.text.empty() && !cancel_.load(std::memory_order_acquire) && !timedOut);
    if (!res.success) {
        if (cancel_.load(std::memory_order_acquire)) {
            res.error = "AI generation cancelled.";
        } else if (timedOut) {
            res.error = "AI generation timed out after 120s.";
        } else {
            // Extract last non-empty diagnostic line from stderr if available
            std::string lastErrLine;
            std::istringstream iss(errLog);
            std::string l;
            while (std::getline(iss, l)) {
                if (l.find("Failed") != std::string::npos || l.find("error") != std::string::npos ||
                    l.find("no backends") != std::string::npos) {
                    lastErrLine = l;
                }
            }
            res.error = "infer_cli exited with code " + std::to_string(exitCode) +
                        (lastErrLine.empty() ? "" : (" — " + lastErrLine));
        }
    }
#endif
#endif

    double elapsed = std::max(0.001, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    res.tokensPerSec = static_cast<double>(res.tokensGenerated) / elapsed;
    lastTps_.store(res.tokensPerSec, std::memory_order_relaxed);
#ifdef STUDIO_HAS_LIBINFER_DIRECT
    {
        std::lock_guard<std::mutex> dlk(debugMtx_);
        lastTrace_.hasRun = true;
        lastTrace_.command = "[libinfer in-memory] " + activeMeta_.fileName + (enforceJsonGrammar ? " [JSON-GBNF]" : "");
        lastTrace_.modelPath = activeCfg_.modelPath;
        lastTrace_.stdoutText = res.text;
        lastTrace_.stderrText.clear();
        lastTrace_.error = res.error;
        lastTrace_.parseNote.clear();
        lastTrace_.exitCode = res.success ? 0 : 1;
        lastTrace_.elapsedSec = elapsed;
        lastTrace_.tokensGenerated = res.tokensGenerated;
    }
#elif !defined(_WIN32)
    {
        std::lock_guard<std::mutex> dlk(debugMtx_);
        lastTrace_.hasRun = true;
        lastTrace_.command = cmdDisplay;
        lastTrace_.modelPath = activeCfg_.modelPath;
        lastTrace_.stdoutText = res.text;
        lastTrace_.stderrText = errLog;
        lastTrace_.error = res.error;
        lastTrace_.parseNote.clear();
        lastTrace_.exitCode = exitCode;
        lastTrace_.elapsedSec = elapsed;
        lastTrace_.tokensGenerated = res.tokensGenerated;
    }
#endif
    return res;
}

bool LibInferEngine::generateAsync(const std::string& systemPrompt, const std::string& userPrompt,
                                   std::function<void(const std::string&)> onToken,
                                   std::function<void(const InferResult&)> onComplete) {
    if (busy_.exchange(true, std::memory_order_acq_rel)) return false;
    if (worker_.joinable()) worker_.join();
    worker_ = std::thread([this, systemPrompt, userPrompt, onToken, onComplete]() {
        InferResult r = generateSync(systemPrompt, userPrompt, onToken);
        busy_.store(false, std::memory_order_release);
        if (onComplete) onComplete(r);
    });
    return true;
}

InferResult LibInferEngine::runSelfTest() {
    auto oldMax = activeCfg_.maxTokens;
    auto oldCtx = activeCfg_.contextLength;
    activeCfg_.maxTokens = 24;
    activeCfg_.contextLength = std::min<uint32_t>(activeCfg_.contextLength, 1024);
    auto r = generateSync("You are a music assistant.", "Reply with OK and the notes of a C major triad.");
    activeCfg_.maxTokens = oldMax;
    activeCfg_.contextLength = oldCtx;
    return r;
}

} // namespace studio
