#pragma once
#include "models/gguf_inspector.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace studio {

struct InferConfig {
    std::string modelPath;
    std::string inferCliPath = "third_party/libinfer/build/infer_cli";
    uint32_t contextLength = 4096;
    KvCacheQuant kvQuant = KvCacheQuant::Q8_0;
    int gpuLayers = -1; // -1 = auto safe count from MemoryEstimate
    float temperature = 0.7f;
    int maxTokens = 1024;
    std::string profile = "balanced"; // max_speed | balanced | max_model_size
};

struct InferResult {
    bool success = false;
    std::string text;
    std::string error;
    double tokensPerSec = 0.0;
    int tokensGenerated = 0;
};

struct InferDebugTrace {
    std::string command;
    std::string modelPath;
    std::string stdoutText;
    std::string stderrText;
    std::string error;
    std::string parseNote;
    int exitCode = 0;
    double elapsedSec = 0.0;
    int tokensGenerated = 0;
    bool hasRun = false;
};

class LibInferEngine {
public:
    LibInferEngine() = default;
    ~LibInferEngine();

    bool loadModel(const InferConfig& cfg, const GgufMetadata& meta, const MemoryEstimate& est, std::string& errorMsg);
    void unloadModel();
    bool isModelLoaded() const { return loaded_.load(std::memory_order_acquire); }
    const InferConfig& activeConfig() const { return activeCfg_; }
    const GgufMetadata& activeMeta() const { return activeMeta_; }

    // Synchronous generation (call from worker thread, NEVER audio or UI thread)
    InferResult generateSync(const std::string& systemPrompt, const std::string& userPrompt,
                             const std::function<void(const std::string&)>& onToken = nullptr,
                             bool enforceJsonGrammar = false,
                             int maxTokensOverride = -1,
                             float temperatureOverride = -1.0f,
                             uint32_t seedOverride = 0);

    // Asynchronous generation for UI responsiveness
    bool generateAsync(const std::string& systemPrompt, const std::string& userPrompt,
                       std::function<void(const std::string&)> onToken,
                       std::function<void(const InferResult&)> onComplete);

    void cancelGeneration();
    bool isBusy() const { return busy_.load(std::memory_order_acquire); }
    double lastTokensPerSec() const { return lastTps_.load(std::memory_order_relaxed); }

    // Verifies inference actually runs on the loaded GGUF
    InferResult runSelfTest();

    // Full debug trace of the most recent inference call
    InferDebugTrace lastDebugTrace() const;
    void setLastParseNote(const std::string& note);

private:
    InferConfig activeCfg_{};
    GgufMetadata activeMeta_{};
    MemoryEstimate activeEst_{};

    std::atomic<bool> loaded_{false};
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
    std::atomic<int> activeChildPid_{-1};
    std::atomic<double> lastTps_{0.0};
    std::thread worker_;
    std::mutex engineMtx_;
    mutable std::mutex debugMtx_;
    InferDebugTrace lastTrace_{};

#ifdef STUDIO_HAS_LIBINFER_DIRECT
    void* directModel_ = nullptr; // infer_model*
    void* directCtx_ = nullptr;   // infer_ctx*
#endif
};

} // namespace studio
