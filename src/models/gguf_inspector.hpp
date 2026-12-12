
#pragma once
#include "platform/hardware_info.hpp"
#include <cstdint>
#include <string>

namespace studio {

enum class KvCacheQuant : uint8_t {
    F16 = 0,  // 2.0 bytes/elem
    Q8_0 = 1, // ~1.06 bytes/elem (recommended for 6 GB GPUs with 8B Q4_K_M!)
    Q4_0 = 2  // ~0.56 bytes/elem
};

enum class ModelCapability : uint8_t {
    Unknown = 0,
    MidiSpecialist,
    GeneralMusicAssistant
};

struct GgufMetadata {
    std::string filePath;
    std::string fileName;
    uint64_t fileSizeBytes = 0;
    uint32_t ggufVersion = 0;
    uint64_t tensorCount = 0;
    bool validGguf = false;
    bool llamaCppSupported = false;

    std::string architecture = "unknown";
    std::string modelName;
    std::string quantization = "Unknown";
    uint32_t nLayers = 32;
    uint32_t nEmbd = 4096;
    uint32_t nHeads = 32;
    uint32_t nHeadsKv = 8;
    uint32_t trainContext = 4096;

    ModelCapability capability = ModelCapability::Unknown;
    std::string error;
};

struct MemoryEstimate {
    uint64_t weightsVramBytes = 0;
    uint64_t kvCacheBytes = 0;
    uint64_t computeBufferBytes = 0;
    uint64_t osOverheadBytes = 0;
    uint64_t totalVramBytes = 0;
    uint64_t ramRequiredBytes = 0;

    int recommendedGpuLayers = 0; // 0 = CPU only, nLayers = full GPU offload
    bool fitsFullGpu = false;
    bool fitsPartialGpu = false;
    bool safeToRun = false;
    std::string recommendationNote;

    double totalVramGiB() const { return static_cast<double>(totalVramBytes) / (1024.0 * 1024.0 * 1024.0); }
    double kvCacheMiB() const { return static_cast<double>(kvCacheBytes) / (1024.0 * 1024.0); }
};

class GgufInspector {
public:
    static GgufMetadata inspectFile(const std::string& path);

    // Accurately models weights + KV cache (with Q8_0/Q4_0/F16) + compute graph + OS VRAM overhead
    static MemoryEstimate estimateMemory(const GgufMetadata& meta,
                                         const HardwareInfo& hw,
                                         uint32_t contextLength,
                                         KvCacheQuant kvQuant,
                                         int requestedGpuLayers = -1); // -1 = auto-plan safest max layers

    static const char* kvQuantName(KvCacheQuant q);
};

} // namespace studio