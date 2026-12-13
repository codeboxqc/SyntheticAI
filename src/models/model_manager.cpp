#include "models/model_manager.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef STUDIO_HAS_CURL
#include <curl/curl.h>
#endif

namespace fs = std::filesystem;

namespace studio {

namespace {

std::string trimCopy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Converts HuggingFace /blob/ URLs to direct /resolve/ download URLs
std::string normalizeDownloadUrl(std::string url) {
    url = trimCopy(url);
    if (url.find("huggingface.co/") != std::string::npos) {
        auto pos = url.find("/blob/");
        if (pos != std::string::npos) {
            url.replace(pos, 6, "/resolve/");
        }
    }
    return url;
}

std::string extractFileNameFromUrl(const std::string& url) {
    std::string clean = url;
    auto q = clean.find('?');
    if (q != std::string::npos) clean = clean.substr(0, q);
    auto slash = clean.find_last_of('/');
    std::string name = (slash != std::string::npos) ? clean.substr(slash + 1) : clean;
    if (name.empty()) name = "custom_model.gguf";
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.size() < 5 || lower.substr(lower.size() - 5) != ".gguf") {
        name += ".gguf";
    }
    for (char& ch : name) {
        if (ch == '\\' || ch == '/' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|')
            ch = '_';
    }
    return name;
}

std::string formatMiB(uint64_t bytes) {
    char buf[64];
    double mib = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mib >= 1024.0) std::snprintf(buf, sizeof(buf), "%.2f GiB", mib / 1024.0);
    else std::snprintf(buf, sizeof(buf), "%.1f MiB", mib);
    return buf;
}

} // namespace

ModelManager::~ModelManager() {
    cancelDownload();
    if (dlThread_.joinable()) dlThread_.join();
}

void ModelManager::appendDownloadLog(const std::string& line) {
    std::lock_guard<std::mutex> lk(dlMtx_);
    dlLogs_.push_back(line);
    if (dlLogs_.size() > 120) {
        dlLogs_.erase(dlLogs_.begin(), dlLogs_.begin() + static_cast<std::ptrdiff_t>(dlLogs_.size() - 120));
    }
}

std::vector<std::string> ModelManager::downloadLogs() const {
    std::lock_guard<std::mutex> lk(dlMtx_);
    return dlLogs_;
}

void ModelManager::setHuggingFaceToken(const std::string& token) {
    std::lock_guard<std::mutex> lk(dlMtx_);
    hfToken_ = trimCopy(token);
}

std::string ModelManager::huggingFaceToken() const {
    std::lock_guard<std::mutex> lk(dlMtx_);
    return hfToken_;
}

void ModelManager::initialize(const std::string& modelsDir, const HardwareInfo& hw) {
#ifdef STUDIO_HAS_CURL
    static std::once_flag sCurlInitFlag;
    std::call_once(sCurlInitFlag, []() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    });
#endif

    modelsDir_ = modelsDir;
    hw_ = hw;
    std::error_code ec;
    fs::create_directories(modelsDir_, ec);

    if (const char* envTok = std::getenv("HF_TOKEN"); envTok && *envTok) {
        setHuggingFaceToken(envTok);
    } else if (const char* envTok2 = std::getenv("HUGGING_FACE_HUB_TOKEN"); envTok2 && *envTok2) {
        setHuggingFaceToken(envTok2);
    }

    catalog_ = {
        // === 3 DEFAULT STARTUP & AUTO-DOWNLOAD MIDI-LLM MODELS ===
        {
            "midi-llm-llama32-1b-f16",
            "MIDI-LLM Llama-3.2-1B (F16 — Multi-Instrument Text-to-MIDI)",
            "mradermacher/MIDI-LLM_Llama-3.2-1B-GGUF",
            "MIDI-LLM_Llama-3.2-1B.f16.gguf",
            "https://huggingface.co/mradermacher/MIDI-LLM_Llama-3.2-1B-GGUF/resolve/main/MIDI-LLM_Llama-3.2-1B.f16.gguf",
            3680503808ULL, 16, 2048, 32, 8, 4.5, KvCacheQuant::Q8_0, 4096,
            "DEFAULT #1 (1B F16)",
            "Default #1: slseanwu/MIDI-LLM Llama-3.2-1B (183k vocab w/ 55k AMT multi-instrument MIDI tokens, full 16-bit F16).",
            true, false
        },
        {
            "llama-midi-v9-2-f16",
            "Llama-MIDI v9.2 (1B F16 — Unquantized 16-bit MIDI Specialist)",
            "mradermacher/llama-midi-v9-2-GGUF",
            "llama-midi-v9-2.f16.gguf",
            "https://huggingface.co/mradermacher/llama-midi-v9-2-GGUF/resolve/main/llama-midi-v9-2.f16.gguf",
            2479591680ULL, 16, 2048, 32, 8, 4.0, KvCacheQuant::Q8_0, 4096,
            "DEFAULT #2 (1B F16)",
            "Default #2: 2.31 GiB unquantized 16-bit MIDI note-event generator; expressive solo & continuation timing.",
            true, false
        },
        {
            "llama-midi-v9-2-q8",
            "Llama-MIDI v9.2 (1B Q8_0 — Fast 8-bit MIDI Specialist)",
            "mradermacher/llama-midi-v9-2-GGUF",
            "llama-midi-v9-2.Q8_0.gguf",
            "https://huggingface.co/mradermacher/llama-midi-v9-2-GGUF/resolve/main/llama-midi-v9-2.Q8_0.gguf",
            1321079040ULL, 16, 2048, 32, 8, 2.2, KvCacheQuant::Q8_0, 4096,
            "DEFAULT #3 (1B Q8_0)",
            "Default #3: 1.23 GiB fast near-lossless 8-bit weights; runs fast on CPU, ARM64 SBCs, and 2-4 GB GPUs.",
            true, false
        },

        // === MORE POWERFUL MODELS TO TEST (Multi-Instrument JSON, Synth DSP & Live Director) ===
        {
            "qwen25-7b-instruct-q4km",
            "Qwen 2.5 7B Instruct (Q4_K_M — Best All-Around Music + Synth DSP)",
            "bartowski/Qwen2.5-7B-Instruct-GGUF",
            "Qwen2.5-7B-Instruct-Q4_K_M.gguf",
            "https://huggingface.co/bartowski/Qwen2.5-7B-Instruct-GGUF/resolve/main/Qwen2.5-7B-Instruct-Q4_K_M.gguf",
            4683073536ULL, 28, 3584, 28, 4, 6.0, KvCacheQuant::Q8_0, 4096,
            "POWER TEST #1 (7B — 6GB+ GPU)",
            "RECOMMENDED POWER UPGRADE: Excels at 5-10 instrument structured MIDI songs, ultra-accurate Subtractive/OPL3 Synth patches, and Live Jam directing.",
            false, true
        },
        {
            "qwen25-3b-instruct-q8",
            "Qwen 2.5 3B Instruct (Q8_0 — Fast High-Precision 4GB GPU Upgrade)",
            "bartowski/Qwen2.5-3B-Instruct-GGUF",
            "Qwen2.5-3B-Instruct-Q8_0.gguf",
            "https://huggingface.co/bartowski/Qwen2.5-3B-Instruct-GGUF/resolve/main/Qwen2.5-3B-Instruct-Q8_0.gguf",
            3277490176ULL, 36, 2048, 16, 2, 4.0, KvCacheQuant::Q8_0, 4096,
            "POWER TEST #2 (3B — 4GB+ GPU)",
            "Fits easily on 4 GB VRAM or 8 GB RAM while giving much smarter multi-instrument JSON arrangements & AI Instrument Lab DSP patches than 1B models.",
            false, true
        },
        {
            "llama31-8b-instruct-q4km",
            "Meta-Llama 3.1 8B Instruct (Q4_K_M — Creative Orchestra & Band)",
            "bartowski/Meta-Llama-3.1-8B-Instruct-GGUF",
            "Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf",
            "https://huggingface.co/bartowski/Meta-Llama-3.1-8B-Instruct-GGUF/resolve/main/Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf",
            4920739232ULL, 32, 4096, 32, 8, 6.0, KvCacheQuant::Q8_0, 4096,
            "POWER TEST #3 (8B — 6GB+ GPU)",
            "Strong harmonic theory, song structure, multi-track band/orchestra composition, and factual MIDI chat analysis.",
            false, true
        },
        {
            "llama3-midi-composer-8b-q4km",
            "Llama-3 8B MIDI Composer (Q4_K_M — 8B Dedicated MIDI Fine-Tune)",
            "st192011/llama3-midi-composer-gguf",
            "llama-3-8b.Q4_K_M.gguf",
            "https://huggingface.co/st192011/llama3-midi-composer-gguf/resolve/main/llama-3-8b.Q4_K_M.gguf",
            4920734016ULL, 32, 4096, 32, 8, 6.0, KvCacheQuant::Q8_0, 4096,
            "POWER TEST #4 (8B MIDI — 6GB+ GPU)",
            "4.58 GiB 8-billion-parameter Llama-3 fine-tuned specifically on MIDI composition datasets.",
            false, true
        }
    };

    // Auto-select safest recommended model based on hardware VRAM/RAM math
    recommendedIdx_ = 2; // Default #3 (Q8_0) safe baseline
    for (int i = 0; i < static_cast<int>(catalog_.size()); ++i) {
        if (!catalog_[i].isDefaultStartupModel) continue;
        GgufMetadata sim;
        sim.fileSizeBytes = catalog_[i].approxFileBytes;
        sim.nLayers = catalog_[i].approxLayers;
        sim.nEmbd = catalog_[i].approxEmbd;
        sim.nHeads = catalog_[i].approxHeads;
        sim.nHeadsKv = catalog_[i].approxHeadsKv;
        auto est = GgufInspector::estimateMemory(sim, hw_, catalog_[i].defaultContext, catalog_[i].defaultKvQuant);
        if (est.fitsFullGpu || est.safeToRun) { recommendedIdx_ = i; break; }
    }

    scanModelsFolder();
}

void ModelManager::setExtraSearchDirs(const std::vector<std::string>& dirs) {
    extraSearchDirs_ = dirs;
    scanModelsFolder();
}

void ModelManager::scanModelsFolder() {
    std::vector<ManagedModelEntry> scanned;
    std::vector<std::string> seenCanon;
    std::vector<std::string> dirsToScan;
    dirsToScan.push_back(modelsDir_);
    for (const auto& d : extraSearchDirs_) dirsToScan.push_back(d);

    std::error_code ec;
    for (const auto& dir : dirsToScan) {
        if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file()) continue;
            auto ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".gguf") continue;

            fs::path canon = fs::weakly_canonical(entry.path(), ec);
            std::string canonStr = ec ? entry.path().string() : canon.string();
            if (std::find(seenCanon.begin(), seenCanon.end(), canonStr) != seenCanon.end()) continue;
            seenCanon.push_back(canonStr);

            ManagedModelEntry item;
            item.meta = GgufInspector::inspectFile(canonStr);
            item.estimate = GgufInspector::estimateMemory(item.meta, hw_, lastCtx_, lastKv_, lastManualNgl_);
            scanned.push_back(std::move(item));
        }
    }

    // Sort default 3 startup models first in priority order so they appear cleanly at top
    auto rankOf = [](const std::string& fn) -> int {
        std::string lo = fn;
        std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lo == "midi-llm_llama-3.2-1b.f16.gguf") return 0;
        if (lo == "llama-midi-v9-2.f16.gguf") return 1;
        if (lo == "llama-midi-v9-2.q8_0.gguf") return 2;
        return 10;
    };
    std::sort(scanned.begin(), scanned.end(), [&](const ManagedModelEntry& a, const ManagedModelEntry& b) {
        int ra = rankOf(a.meta.fileName), rb = rankOf(b.meta.fileName);
        if (ra != rb) return ra < rb;
        return a.meta.fileName < b.meta.fileName;
    });

    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& s : scanned) {
        for (const auto& old : localModels_) {
            if (old.meta.filePath == s.meta.filePath) {
                s.loaded = old.loaded;
                s.verifiedInference = old.verifiedInference;
                s.lastTokensPerSec = old.lastTokensPerSec;
                break;
            }
        }
    }
    localModels_ = std::move(scanned);
    if (localModels_.empty()) selectedIdx_ = -1;
    else if (selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(localModels_.size())) selectedIdx_ = 0;
}

void ModelManager::recalculateEstimates(uint32_t contextLen, KvCacheQuant kvQuant, int manualGpuLayers) {
    std::lock_guard<std::mutex> lk(mtx_);
    lastCtx_ = contextLen;
    lastKv_ = kvQuant;
    lastManualNgl_ = manualGpuLayers;
    for (auto& m : localModels_) {
        m.estimate = GgufInspector::estimateMemory(m.meta, hw_, contextLen, kvQuant, manualGpuLayers);
    }
}

std::vector<ManagedModelEntry> ModelManager::localModels() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return localModels_;
}

int ModelManager::findLocalIndexByFileName(const std::string& fileName) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string target = fileName;
    std::transform(target.begin(), target.end(), target.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (int i = 0; i < static_cast<int>(localModels_.size()); ++i) {
        std::string cur = localModels_[i].meta.fileName;
        std::transform(cur.begin(), cur.end(), cur.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (cur == target) return i;
    }
    return -1;
}

int ModelManager::findPreferredDefaultLocalIndex() const {
    static const char* kPreferredDefaults[] = {
        "MIDI-LLM_Llama-3.2-1B.f16.gguf",
        "llama-midi-v9-2.f16.gguf",
        "llama-midi-v9-2.Q8_0.gguf"
    };
    for (const char* fn : kPreferredDefaults) {
        int idx = findLocalIndexByFileName(fn);
        if (idx >= 0) return idx;
    }
    std::lock_guard<std::mutex> lk(mtx_);
    for (int i = 0; i < static_cast<int>(localModels_.size()); ++i) {
        if (localModels_[i].meta.validGguf) return i;
    }
    return -1;
}

void ModelManager::selectModelIndex(int idx) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (idx >= 0 && idx < static_cast<int>(localModels_.size())) selectedIdx_ = idx;
}

void ModelManager::markModelLoaded(const std::string& path, bool loaded, bool verified, double tps) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& m : localModels_) {
        if (m.meta.filePath == path) {
            m.loaded = loaded;
            if (verified) m.verifiedInference = true;
            if (tps > 0.0) m.lastTokensPerSec = tps;
        } else if (loaded) {
            m.loaded = false;
        }
    }
}

bool ModelManager::removeLocalModel(const std::string& path, std::string& errorMsg) {
    std::error_code ec;
    if (!fs::remove(path, ec)) {
        errorMsg = "Failed to remove model: " + ec.message();
        return false;
    }
    scanModelsFolder();
    return true;
}

bool ModelManager::hasPartialDownload(const std::string& fileName, uint64_t* outBytes) const {
    std::error_code ec;
    fs::path p = fs::path(modelsDir_) / (fileName + ".part");
    if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
        uint64_t sz = fs::file_size(p, ec);
        if (!ec && sz > 0) {
            if (outBytes) *outBytes = sz;
            return true;
        }
    }
    return false;
}

bool ModelManager::clearPartialDownload(const std::string& fileName) {
    if (downloading_.load(std::memory_order_acquire)) return false;
    std::error_code ec;
    fs::path p = fs::path(modelsDir_) / (fileName + ".part");
    bool removed = fs::remove(p, ec);
    if (removed) appendDownloadLog("Cleared partial file: " + p.string());
    return removed;
}

size_t ModelManager::queuedDownloadCount() const {
    std::lock_guard<std::mutex> lk(dlMtx_);
    return dlQueue_.size();
}

std::string ModelManager::popLastCompletedModelPath() {
    std::lock_guard<std::mutex> lk(dlMtx_);
    std::string out = std::move(lastCompletedPath_);
    lastCompletedPath_.clear();
    return out;
}

#ifdef STUDIO_HAS_CURL
namespace {
struct CurlDlCtx {
    std::ofstream* ofs = nullptr;
    std::string partPath;
    std::string fileName;
    size_t remainingQueue = 0;
    uint64_t resumeOffset = 0;
    uint64_t expectedBytes = 0;
    std::atomic<bool>* cancel = nullptr;
    std::atomic<float>* progress = nullptr;
    std::atomic<uint64_t>* dlBytes = nullptr;
    std::atomic<uint64_t>* totBytes = nullptr;
    std::atomic<double>* speedMBps = nullptr;
    std::mutex* dlMtx = nullptr;
    std::string* dlStatus = nullptr;
    std::chrono::steady_clock::time_point lastUiTick = std::chrono::steady_clock::now();
    uint64_t lastTickBytes = 0;
    bool writeError = false;
};

size_t curlHeaderCb(char* buffer, size_t size, size_t nitems, void* ud) {
    size_t total = size * nitems;
    auto* c = static_cast<CurlDlCtx*>(ud);
    std::string hdr(buffer, total);
    if (c->resumeOffset > 0 && hdr.rfind("HTTP/", 0) == 0) {
        if (hdr.find(" 200 ") != std::string::npos || hdr.find(" 200\r") != std::string::npos) {
            c->ofs->close();
            c->ofs->open(c->partPath, std::ios::binary | std::ios::trunc);
            c->resumeOffset = 0;
            c->lastTickBytes = 0;
        }
    }
    return total;
}

size_t curlWriteCb(char* ptr, size_t size, size_t nmemb, void* ud) {
    auto* c = static_cast<CurlDlCtx*>(ud);
    if (c->cancel->load(std::memory_order_acquire)) return 0;
    const size_t n = size * nmemb;
    c->ofs->write(ptr, static_cast<std::streamsize>(n));
    if (!c->ofs->good()) {
        c->writeError = true;
        return 0;
    }
    return n;
}

int curlProgCb(void* ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* c = static_cast<CurlDlCtx*>(ud);
    if (c->cancel->load(std::memory_order_acquire)) return 1;

    uint64_t curBytes = c->resumeOffset + (dlnow > 0 ? static_cast<uint64_t>(dlnow) : 0ULL);
    uint64_t totBytes = (dltotal > 0) ? (c->resumeOffset + static_cast<uint64_t>(dltotal)) : c->expectedBytes;
    c->dlBytes->store(curBytes, std::memory_order_relaxed);
    if (totBytes > 0) c->totBytes->store(totBytes, std::memory_order_relaxed);

    double denom = (totBytes > 0) ? static_cast<double>(totBytes) : static_cast<double>(std::max<uint64_t>(1, curBytes));
    float pct = (totBytes > 0) ? static_cast<float>(std::clamp(curBytes / denom, 0.0, 1.0)) : 0.0f;
    c->progress->store(pct, std::memory_order_release);

    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - c->lastUiTick).count();
    if (dt >= 0.35) {
        double mbps = (curBytes >= c->lastTickBytes)
                          ? (static_cast<double>(curBytes - c->lastTickBytes) / (1024.0 * 1024.0)) / dt
                          : 0.0;
        c->speedMBps->store(mbps, std::memory_order_relaxed);
        c->lastTickBytes = curBytes;
        c->lastUiTick = now;

        char sbuf[300];
        std::string qTag = (c->remainingQueue > 0) ? (" [+" + std::to_string(c->remainingQueue) + " queued]") : "";
        if (totBytes > 0) {
            std::snprintf(sbuf, sizeof(sbuf), "Downloading %s%s: %s / %s (%.1f%%) @ %.2f MiB/s",
                          c->fileName.c_str(), qTag.c_str(), formatMiB(curBytes).c_str(), formatMiB(totBytes).c_str(),
                          pct * 100.0f, mbps);
        } else {
            std::snprintf(sbuf, sizeof(sbuf), "Downloading %s%s: %s @ %.2f MiB/s",
                          c->fileName.c_str(), qTag.c_str(), formatMiB(curBytes).c_str(), mbps);
        }
        std::lock_guard<std::mutex> lk(*(c->dlMtx));
        *(c->dlStatus) = sbuf;
    }
    return 0;
}
} // namespace
#endif

bool ModelManager::startCustomUrlDownload(const std::string& rawUrl, const std::string& customFileName, std::string& errorMsg) {
    std::string url = normalizeDownloadUrl(rawUrl);
    if (url.empty() || (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0)) {
        errorMsg = "Please enter a valid http:// or https:// GGUF URL (e.g. https://huggingface.co/.../resolve/main/model.gguf).";
        appendDownloadLog("[ERROR] " + errorMsg);
        return false;
    }

    RecommendedModelSpec spec;
    spec.id = "custom-url";
    spec.downloadUrl = url;
    spec.fileName = trimCopy(customFileName).empty() ? extractFileNameFromUrl(url) : extractFileNameFromUrl(trimCopy(customFileName));
    spec.displayName = spec.fileName;
    spec.repoId = "Custom URL";
    spec.approxFileBytes = 0;
    return enqueueDownload(spec, errorMsg);
}

bool ModelManager::performSingleDownload(const RecommendedModelSpec& cleanSpec) {
    std::error_code ec;
    fs::create_directories(modelsDir_, ec);
    if (ec) {
        std::string err = "Cannot create models directory '" + modelsDir_ + "': " + ec.message();
        appendDownloadLog("[ERROR] " + err);
        std::lock_guard<std::mutex> lk(dlMtx_);
        dlStatus_ = err;
        return false;
    }

    auto sp = fs::space(modelsDir_, ec);
    if (!ec && sp.available > 0) hw_.freeDiskBytes = sp.available;

    uint64_t existingPart = 0;
    hasPartialDownload(cleanSpec.fileName, &existingPart);
    uint64_t remainingNeeded = (cleanSpec.approxFileBytes > existingPart) ? (cleanSpec.approxFileBytes - existingPart) : 0;
    if (hw_.freeDiskBytes > 0 && remainingNeeded > 0 && hw_.freeDiskBytes < remainingNeeded + (256ULL << 20)) {
        std::string err = "Insufficient free disk space for " + cleanSpec.fileName + " (need " + formatMiB(remainingNeeded) + ").";
        appendDownloadLog("[ERROR] " + err);
        std::lock_guard<std::mutex> lk(dlMtx_);
        dlStatus_ = err;
        return false;
    }

    downloadedBytes_.store(existingPart, std::memory_order_release);
    downloadTotalBytes_.store(cleanSpec.approxFileBytes, std::memory_order_release);
    downloadSpeedMBps_.store(0.0, std::memory_order_release);
    float initPct = (cleanSpec.approxFileBytes > 0)
                        ? static_cast<float>(std::clamp(static_cast<double>(existingPart) / cleanSpec.approxFileBytes, 0.0, 1.0))
                        : 0.0f;
    downloadProgress_.store(initPct, std::memory_order_release);

    std::string destPath = (fs::path(modelsDir_) / cleanSpec.fileName).string();
    std::string partPath = destPath + ".part";
    std::string token = huggingFaceToken();

    size_t remQ = 0;
    {
        std::lock_guard<std::mutex> lk(dlMtx_);
        remQ = dlQueue_.size();
        dlStatus_ = (existingPart > 0)
                        ? ("Resuming " + cleanSpec.fileName + " from " + formatMiB(existingPart) + "...")
                        : ("Connecting to download " + cleanSpec.fileName + "...");
    }
    appendDownloadLog("Starting download: " + cleanSpec.downloadUrl + " -> " + destPath +
                      (existingPart > 0 ? (" (resuming at " + formatMiB(existingPart) + ")") : ""));

    bool ok = false;
    bool hardHttpError = false;
    std::string statusMsg;
    constexpr int kMaxAttempts = 6;

#ifdef STUDIO_HAS_CURL
    for (int attempt = 1; attempt <= kMaxAttempts && !cancelDl_.load(std::memory_order_acquire); ++attempt) {
        std::error_code fec;
        uint64_t resumeAt = (fs::exists(partPath, fec) && !fec) ? fs::file_size(partPath, fec) : 0ULL;
        if (fec) resumeAt = 0ULL;

        if (attempt > 1) {
            appendDownloadLog("Retry attempt " + std::to_string(attempt) + "/" + std::to_string(kMaxAttempts) +
                              " resuming at " + formatMiB(resumeAt) + "...");
            for (int w = 0; w < 15 && !cancelDl_.load(std::memory_order_acquire); ++w) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (cancelDl_.load(std::memory_order_acquire)) break;
        }

        std::ofstream ofs(partPath, std::ios::binary | (resumeAt > 0 ? std::ios::app : std::ios::trunc));
        if (!ofs.is_open()) {
            statusMsg = "Cannot open file for writing: " + partPath;
            appendDownloadLog("[ERROR] " + statusMsg);
            break;
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            statusMsg = "Failed to initialize libcurl handle.";
            break;
        }

        char errbuf[CURL_ERROR_SIZE]{};
        CurlDlCtx ctx;
        ctx.ofs = &ofs;
        ctx.partPath = partPath;
        ctx.fileName = cleanSpec.fileName;
        ctx.remainingQueue = remQ;
        ctx.resumeOffset = resumeAt;
        ctx.expectedBytes = cleanSpec.approxFileBytes;
        ctx.cancel = &cancelDl_;
        ctx.progress = &downloadProgress_;
        ctx.dlBytes = &downloadedBytes_;
        ctx.totBytes = &downloadTotalBytes_;
        ctx.speedMBps = &downloadSpeedMBps_;
        ctx.dlMtx = &dlMtx_;
        ctx.dlStatus = &dlStatus_;
        ctx.lastTickBytes = resumeAt;

        struct curl_slist* headers = nullptr;
        if (!token.empty()) {
            std::string auth = "Authorization: Bearer " + token;
            headers = curl_slist_append(headers, auth.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_UNRESTRICTED_AUTH, 0L);
        }

        curl_easy_setopt(curl, CURLOPT_URL, cleanSpec.downloadUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
        curl_easy_setopt(curl, CURLOPT_AUTOREFERER, 1L);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 262144L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 45L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPIDLE, 30L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPINTVL, 15L);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curlHeaderCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlProgCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "Mozilla/5.0 (compatible; SDL3-AI-MIDI-Studio/1.2; +https://huggingface.co)");
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);

        if (resumeAt > 0) {
            curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(resumeAt));
        }

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        if (headers) curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        ofs.flush();
        ofs.close();

        if (cancelDl_.load(std::memory_order_acquire)) {
            uint64_t saved = (fs::exists(partPath, fec) && !fec) ? fs::file_size(partPath, fec) : 0ULL;
            statusMsg = "Download paused at " + formatMiB(saved) + ". Click Download/Resume anytime to continue.";
            appendDownloadLog(statusMsg);
            break;
        }

        if (ctx.writeError) {
            statusMsg = "Disk write error while saving " + partPath + " (check free disk space / permissions).";
            appendDownloadLog("[ERROR] " + statusMsg);
            break;
        }

        if (res == CURLE_OK && ((httpCode >= 200 && httpCode < 300) || (httpCode == 416 && resumeAt > 1024))) {
            ok = true;
            break;
        }

        std::string detail = (errbuf[0] != '\0') ? std::string(errbuf) : std::string(curl_easy_strerror(res));
        if (httpCode >= 400) {
            std::ostringstream oss;
            oss << "HTTP " << httpCode << " from server";
            if (httpCode == 401 || httpCode == 403)
                oss << " (authentication required — enter a HuggingFace Read Token in Model Manager)";
            else if (httpCode == 404)
                oss << " (file not found at URL: " << cleanSpec.downloadUrl << ")";
            else if (httpCode == 429)
                oss << " (rate-limited by HuggingFace — retrying or add an HF Token)";
            statusMsg = oss.str();
            appendDownloadLog("[WARN] Attempt " + std::to_string(attempt) + ": " + statusMsg);
            if (httpCode == 401 || httpCode == 403 || httpCode == 404) {
                hardHttpError = true;
                break;
            }
        } else {
            statusMsg = "Network transfer interrupted (" + detail + ")";
            appendDownloadLog("[WARN] Attempt " + std::to_string(attempt) + ": " + statusMsg);
        }
    }
#endif

    if (!ok && !hardHttpError && !cancelDl_.load(std::memory_order_acquire)) {
        appendDownloadLog("Trying system curl CLI fallback with HTTP/1.1 byte-range resume...");
        {
            std::lock_guard<std::mutex> lk(dlMtx_);
            dlStatus_ = "Resuming via system curl CLI for " + cleanSpec.fileName + "...";
        }
        std::ostringstream cmd;
        cmd << "curl -L --http1.1 --fail --silent --show-error --retry 3 -C - ";
        if (!token.empty()) {
            cmd << "-H \"Authorization: Bearer " << token << "\" ";
        }
        cmd << "-o \"" << partPath << "\" \"" << cleanSpec.downloadUrl << "\"";
        int rc = std::system(cmd.str().c_str());
        std::error_code fec;
        if (rc == 0 && !cancelDl_.load(std::memory_order_acquire) && fs::exists(partPath, fec) && fs::file_size(partPath, fec) > 1024) {
            ok = true;
        } else if (statusMsg.empty()) {
            statusMsg = "Download failed via curl CLI (exit code " + std::to_string(rc) + "). Check internet connection.";
        }
    }

    std::error_code fec;
    if (ok) {
        auto checkMeta = GgufInspector::inspectFile(partPath);
        if (!checkMeta.validGguf) {
            ok = false;
            statusMsg = "Downloaded file is not a valid GGUF binary (" + checkMeta.error + "). Check URL or HuggingFace token.";
            appendDownloadLog("[ERROR] " + statusMsg);
            fs::remove(partPath, fec);
        } else {
            fs::remove(destPath, fec);
            fs::rename(partPath, destPath, fec);
            if (fec) {
                ok = false;
                statusMsg = "Failed to finalize model file '" + destPath + "': " + fec.message();
                appendDownloadLog("[ERROR] " + statusMsg);
            } else {
                uint64_t finalSz = fs::file_size(destPath, fec);
                downloadedBytes_.store(finalSz, std::memory_order_release);
                downloadTotalBytes_.store(finalSz, std::memory_order_release);
                downloadProgress_.store(1.0f, std::memory_order_release);
                statusMsg = "Downloaded & verified GGUF: " + cleanSpec.fileName + " (" + formatMiB(finalSz) + ") — ready!";
                appendDownloadLog("[OK] " + statusMsg);
                scanModelsFolder();
                std::lock_guard<std::mutex> lk(dlMtx_);
                lastCompletedPath_ = destPath;
            }
        }
    } else {
        if (hardHttpError) {
            uint64_t sz = (fs::exists(partPath, fec) && !fec) ? fs::file_size(partPath, fec) : 0ULL;
            if (sz < 4096) fs::remove(partPath, fec);
        } else if (!cancelDl_.load(std::memory_order_acquire)) {
            uint64_t saved = (fs::exists(partPath, fec) && !fec) ? fs::file_size(partPath, fec) : 0ULL;
            if (saved > 0) {
                statusMsg += " (Saved " + formatMiB(saved) + " in .part — click Resume to continue.)";
            }
            appendDownloadLog("[ERROR] " + statusMsg);
        }
    }

    downloadSpeedMBps_.store(0.0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(dlMtx_);
        dlStatus_ = statusMsg;
    }
    return ok;
}

void ModelManager::launchWorkerIfIdleLocked() {
    if (downloading_.load(std::memory_order_acquire) || dlQueue_.empty()) return;
    if (dlThread_.joinable()) dlThread_.join();
    cancelDl_.store(false, std::memory_order_release);
    downloading_.store(true, std::memory_order_release);

    dlThread_ = std::thread([this]() {
        while (!cancelDl_.load(std::memory_order_acquire)) {
            RecommendedModelSpec next;
            {
                std::lock_guard<std::mutex> lk(dlMtx_);
                if (dlQueue_.empty()) break;
                next = dlQueue_.front();
                dlQueue_.pop_front();
            }
            if (findLocalIndexByFileName(next.fileName) >= 0) continue;
            performSingleDownload(next);
        }
        downloading_.store(false, std::memory_order_release);
    });
}

bool ModelManager::enqueueDownload(const RecommendedModelSpec& spec, std::string& errorMsg) {
    RecommendedModelSpec cleanSpec = spec;
    cleanSpec.downloadUrl = normalizeDownloadUrl(spec.downloadUrl);
    if (cleanSpec.downloadUrl.empty()) {
        errorMsg = "Invalid download URL.";
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(dlMtx_);
        for (const auto& q : dlQueue_) {
            if (q.fileName == cleanSpec.fileName) return true;
        }
        dlQueue_.push_back(cleanSpec);
    }
    appendDownloadLog("Queued model download: " + cleanSpec.fileName + " (" + cleanSpec.downloadUrl + ")");
    launchWorkerIfIdleLocked();
    return true;
}

bool ModelManager::startDownload(const RecommendedModelSpec& spec, std::string& errorMsg) {
    return enqueueDownload(spec, errorMsg);
}

int ModelManager::queueMissingDefaultModels() {
    scanModelsFolder();
    int queued = 0;
    // Queue fastest default first if NO model is installed yet so user gets an active AI model quickly,
    // while still downloading all 3 requested default models into <exeDir>/models/!
    bool anyLocal = !localModels().empty();
    std::vector<int> order;
    if (!anyLocal) {
        // Download Q8_0 (1.23 GiB) -> llama-midi-v9-2.f16 (2.31 GiB) -> MIDI-LLM_Llama-3.2-1B.f16 (3.43 GiB)
        for (int i = static_cast<int>(catalog_.size()) - 1; i >= 0; --i) {
            if (catalog_[i].isDefaultStartupModel) order.push_back(i);
        }
    } else {
        for (int i = 0; i < static_cast<int>(catalog_.size()); ++i) {
            if (catalog_[i].isDefaultStartupModel) order.push_back(i);
        }
    }
    for (int idx : order) {
        const auto& spec = catalog_[idx];
        if (findLocalIndexByFileName(spec.fileName) >= 0) continue;
        std::string err;
        if (enqueueDownload(spec, err)) ++queued;
    }
    return queued;
}

void ModelManager::cancelDownload() {
    {
        std::lock_guard<std::mutex> lk(dlMtx_);
        dlQueue_.clear();
    }
    cancelDl_.store(true, std::memory_order_release);
}

std::string ModelManager::downloadStatus() const {
    std::lock_guard<std::mutex> lk(dlMtx_);
    return dlStatus_;
}

} // namespace studio
