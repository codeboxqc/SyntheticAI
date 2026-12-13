#pragma once
#include "models/gguf_inspector.hpp"
#include "platform/hardware_info.hpp"
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace studio {

struct RecommendedModelSpec {
    std::string id;
    std::string displayName;
    std::string repoId;
    std::string fileName;
    std::string downloadUrl;
    uint64_t approxFileBytes = 0;
    uint32_t approxLayers = 32;
    uint32_t approxEmbd = 4096;
    uint32_t approxHeads = 32;
    uint32_t approxHeadsKv = 8;
    double minRecommendedVramGiB = 4.0;
    KvCacheQuant defaultKvQuant = KvCacheQuant::Q8_0;
    uint32_t defaultContext = 4096;
    std::string tierLabel;
    std::string notes;
    bool isDefaultStartupModel = false;
    bool isPowerfulUpgrade = false;
};

struct ManagedModelEntry {
    GgufMetadata meta;
    MemoryEstimate estimate;
    bool loaded = false;
    bool verifiedInference = false;
    double lastTokensPerSec = 0.0;
};

class ModelManager {
public:
    ModelManager() = default;
    ~ModelManager();

    void initialize(const std::string& modelsDir, const HardwareInfo& hw);
    void setExtraSearchDirs(const std::vector<std::string>& dirs);
    void scanModelsFolder();
    void recalculateEstimates(uint32_t contextLen, KvCacheQuant kvQuant, int manualGpuLayers = -1);

    const HardwareInfo& hardware() const { return hw_; }
    const std::string& modelsDir() const { return modelsDir_; }
    const std::vector<RecommendedModelSpec>& catalog() const { return catalog_; }
    int recommendedCatalogIndex() const { return recommendedIdx_; }

    std::vector<ManagedModelEntry> localModels() const;
    int findLocalIndexByFileName(const std::string& fileName) const;
    int findPreferredDefaultLocalIndex() const;
    int selectedModelIndex() const { return selectedIdx_; }
    void selectModelIndex(int idx);
    void markModelLoaded(const std::string& path, bool loaded, bool verified = false, double tps = 0.0);
    bool removeLocalModel(const std::string& path, std::string& errorMsg);

    // Optional HuggingFace token for faster / higher-limit / gated downloads
    void setHuggingFaceToken(const std::string& token);
    std::string huggingFaceToken() const;

    // Asynchronous downloader + sequential queue for the 3 default startup models
    bool startDownload(const RecommendedModelSpec& spec, std::string& errorMsg);
    bool enqueueDownload(const RecommendedModelSpec& spec, std::string& errorMsg);
    int queueMissingDefaultModels();
    size_t queuedDownloadCount() const;
    std::string popLastCompletedModelPath();
    bool startCustomUrlDownload(const std::string& rawUrl, const std::string& customFileName, std::string& errorMsg);
    void cancelDownload();
    bool hasPartialDownload(const std::string& fileName, uint64_t* outBytes = nullptr) const;
    bool clearPartialDownload(const std::string& fileName);

    bool isDownloading() const { return downloading_.load(std::memory_order_acquire); }
    float downloadProgress() const { return downloadProgress_.load(std::memory_order_acquire); }
    uint64_t downloadedBytes() const { return downloadedBytes_.load(std::memory_order_acquire); }
    uint64_t downloadTotalBytes() const { return downloadTotalBytes_.load(std::memory_order_acquire); }
    double downloadSpeedMBps() const { return downloadSpeedMBps_.load(std::memory_order_acquire); }
    std::string downloadStatus() const;
    std::vector<std::string> downloadLogs() const;

private:
    void appendDownloadLog(const std::string& line);
    void launchWorkerIfIdleLocked();
    bool performSingleDownload(const RecommendedModelSpec& cleanSpec);

    std::string modelsDir_ = "models";
    std::vector<std::string> extraSearchDirs_;
    HardwareInfo hw_{};
    std::vector<RecommendedModelSpec> catalog_;
    int recommendedIdx_ = 0;

    mutable std::mutex mtx_;
    std::vector<ManagedModelEntry> localModels_;
    int selectedIdx_ = -1;
    uint32_t lastCtx_ = 4096;
    KvCacheQuant lastKv_ = KvCacheQuant::Q8_0;
    int lastManualNgl_ = -1;

    std::thread dlThread_;
    std::atomic<bool> downloading_{false};
    std::atomic<bool> cancelDl_{false};
    std::atomic<float> downloadProgress_{0.0f};
    std::atomic<uint64_t> downloadedBytes_{0};
    std::atomic<uint64_t> downloadTotalBytes_{0};
    std::atomic<double> downloadSpeedMBps_{0.0};
    mutable std::mutex dlMtx_;
    std::deque<RecommendedModelSpec> dlQueue_;
    std::string lastCompletedPath_;
    std::string dlStatus_ = "Idle";
    std::string hfToken_;
    std::vector<std::string> dlLogs_;
};

} // namespace studio
