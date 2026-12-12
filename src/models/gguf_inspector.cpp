
#include "models/gguf_inspector.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace studio {

namespace {

enum GgufValType : uint32_t {
    UINT8 = 0, INT8 = 1, UINT16 = 2, INT16 = 3, UINT32 = 4, INT32 = 5,
    FLOAT32 = 6, BOOL = 7, STRING = 8, ARRAY = 9, UINT64 = 10, INT64 = 11, FLOAT64 = 12
};

template <typename T>
bool readPod(std::ifstream& f, T& v) {
    return static_cast<bool>(f.read(reinterpret_cast<char*>(&v), sizeof(T)));
}

bool readStr(std::ifstream& f, std::string& out) {
    uint64_t len = 0;
    if (!readPod(f, len) || len > (1ULL << 24)) return false;
    out.resize(static_cast<size_t>(len));
    return len == 0 || static_cast<bool>(f.read(out.data(), static_cast<std::streamsize>(len)));
}

bool skipVal(std::ifstream& f, uint32_t type) {
    switch (type) {
        case UINT8: case INT8: case BOOL: f.seekg(1, std::ios::cur); return f.good();
        case UINT16: case INT16: f.seekg(2, std::ios::cur); return f.good();
        case UINT32: case INT32: case FLOAT32: f.seekg(4, std::ios::cur); return f.good();
        case UINT64: case INT64: case FLOAT64: f.seekg(8, std::ios::cur); return f.good();
        case STRING: { std::string s; return readStr(f, s); }
        case ARRAY: {
            uint32_t elemType = 0; uint64_t count = 0;
            if (!readPod(f, elemType) || !readPod(f, count)) return false;
            if (elemType == STRING || elemType == ARRAY) {
                for (uint64_t i = 0; i < count; ++i) if (!skipVal(f, elemType)) return false;
                return true;
            }
            size_t esz = (elemType <= 1 || elemType == 7) ? 1 :
                         (elemType <= 3) ? 2 : (elemType <= 6) ? 4 : 8;
            f.seekg(static_cast<std::streamoff>(count * esz), std::ios::cur);
            return f.good();
        }
        default: return false;
    }
}

std::string fileTypeToQuantName(uint32_t ft, const std::string& fname) {
    switch (ft) {
        case 0: return "F32";
        case 1: return "F16";
        case 2: return "Q4_0";
        case 3: return "Q4_1";
        case 7: return "Q8_0";
        case 8: return "Q5_0";
        case 10: return "Q2_K";
        case 11: return "Q3_K_S";
        case 12: return "Q3_K_M";
        case 13: return "Q3_K_L";
        case 14: return "Q4_K_S";
        case 15: return "Q4_K_M";
        case 16: return "Q5_K_S";
        case 17: return "Q5_K_M";
        case 18: return "Q6_K";
        default: break;
    }
    // Fallback: parse common quant tag from filename
    for (const char* tag : {"F16", "f16", "Q8_0", "Q6_K", "Q5_K_M", "Q4_K_M", "Q4_K_S", "Q3_K_M", "IQ3_XS"}) {
        if (fname.find(tag) != std::string::npos) return tag;
    }
    return "GGUF-" + std::to_string(ft);
}

} // namespace

const char* GgufInspector::kvQuantName(KvCacheQuant q) {
    switch (q) {
        case KvCacheQuant::F16:  return "F16";
        case KvCacheQuant::Q8_0: return "Q8_0";
        case KvCacheQuant::Q4_0: return "Q4_0";
    }
    return "Q8_0";
}

GgufMetadata GgufInspector::inspectFile(const std::string& path) {
    GgufMetadata m;
    m.filePath = path;
    m.fileName = fs::path(path).filename().string();

    std::error_code ec;
    m.fileSizeBytes = fs::file_size(path, ec);
    if (ec) { m.error = "Cannot stat file."; return m; }

    std::ifstream f(path, std::ios::binary);
    if (!f) { m.error = "Cannot open file."; return m; }

    char magic[4]{};
    if (!f.read(magic, 4) || std::memcmp(magic, "GGUF", 4) != 0) {
        m.error = "Not a valid GGUF binary (bad magic).";
        return m;
    }
    uint64_t kvCount = 0;
    if (!readPod(f, m.ggufVersion) || !readPod(f, m.tensorCount) || !readPod(f, kvCount)) {
        m.error = "Truncated GGUF header.";
        return m;
    }
    if (m.ggufVersion < 2 || m.ggufVersion > 4) {
        m.error = "Unsupported GGUF version: " + std::to_string(m.ggufVersion);
        return m;
    }
    m.validGguf = true;

    uint32_t fileType = 999;
    bool gotKvHeads = false;
    for (uint64_t i = 0; i < kvCount && f.good(); ++i) {
        std::string key;
        uint32_t vtype = 0;
        if (!readStr(f, key) || !readPod(f, vtype)) break;

        if (key == "general.architecture" && vtype == STRING) {
            readStr(f, m.architecture);
        } else if (key == "general.name" && vtype == STRING) {
            readStr(f, m.modelName);
        } else if (key == "general.file_type" && vtype == UINT32) {
            readPod(f, fileType);
        } else if (key.ends_with(".block_count") && vtype == UINT32) {
            readPod(f, m.nLayers);
        } else if (key.ends_with(".embedding_length") && vtype == UINT32) {
            readPod(f, m.nEmbd);
        } else if (key.ends_with(".context_length") && vtype == UINT32) {
            readPod(f, m.trainContext);
        } else if (key.ends_with(".attention.head_count") && vtype == UINT32) {
            readPod(f, m.nHeads);
        } else if (key.ends_with(".attention.head_count_kv") && vtype == UINT32) {
            readPod(f, m.nHeadsKv);
            gotKvHeads = true;
        } else {
            if (!skipVal(f, vtype)) break;
        }
    }
    if (!gotKvHeads) m.nHeadsKv = m.nHeads;
    if (m.modelName.empty()) m.modelName = m.fileName;
    m.quantization = fileTypeToQuantName(fileType, m.fileName);

    // Check llama.cpp architecture compatibility
    static const std::set<std::string> kSupported = {
        "llama", "mistral", "qwen2", "qwen3", "gemma", "gemma2", "phi2", "phi3",
        "starcoder", "gpt2", "falcon", "command-r", "internlm2", "deepseek2", "mamba"
    };
    m.llamaCppSupported = kSupported.count(m.architecture) > 0;

    // Never assume every GGUF is a MIDI specialist; classify from metadata + model name
    std::string low = m.modelName + " " + m.fileName;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("midi") != std::string::npos || low.find("music") != std::string::npos ||
        low.find("composer") != std::string::npos) {
        m.capability = ModelCapability::MidiSpecialist;
    } else {
        m.capability = ModelCapability::GeneralMusicAssistant;
    }
    return m;
}

MemoryEstimate GgufInspector::estimateMemory(const GgufMetadata& meta,
                                             const HardwareInfo& hw,
                                             uint32_t contextLength,
                                             KvCacheQuant kvQuant,
                                             int requestedGpuLayers) {
    MemoryEstimate est;
    uint32_t layers = std::max(1u, meta.nLayers);
    uint32_t headDim = (meta.nHeads > 0) ? (meta.nEmbd / meta.nHeads) : 128;
    double bytesPerKvElem = (kvQuant == KvCacheQuant::F16) ? 2.0 :
                            (kvQuant == KvCacheQuant::Q8_0) ? 1.0625 : 0.5625;

    // Exact KV cache formula: 2 (K & V) * nLayers * nHeadsKv * headDim * ctxLen * bytesPerElem
    uint64_t fullKvBytes = static_cast<uint64_t>(
        2.0 * layers * std::max(1u, meta.nHeadsKv) * headDim * contextLength * bytesPerKvElem);

    // Compute graph & scratchpad overhead (~180 MiB + context/embedding scaling)
    uint64_t computeBytes = (180ULL * 1024ULL * 1024ULL) +
                            static_cast<uint64_t>(contextLength) * meta.nEmbd * 16ULL;

    // OS display compositor / driver VRAM reserve (~450 MiB on Windows/desktop)
    uint64_t osReserve = 450ULL * 1024ULL * 1024ULL;
    est.osOverheadBytes = osReserve;
    est.computeBufferBytes = computeBytes;

    // Full GPU offload VRAM need
    uint64_t fullVramNeed = meta.fileSizeBytes + fullKvBytes + computeBytes + osReserve;
    uint64_t gpuBudget = hw.dedicatedVramBytes;

    auto computeForLayers = [&](int ngl) {
        double ratio = static_cast<double>(std::clamp(ngl, 0, static_cast<int>(layers))) / layers;
        est.weightsVramBytes = static_cast<uint64_t>(meta.fileSizeBytes * ratio);
        est.kvCacheBytes = static_cast<uint64_t>(fullKvBytes * ratio);
        est.totalVramBytes = (ngl > 0)
                                 ? (est.weightsVramBytes + est.kvCacheBytes + computeBytes + osReserve)
                                 : 0;
        uint64_t cpuWeights = meta.fileSizeBytes - est.weightsVramBytes;
        uint64_t cpuKv = fullKvBytes - est.kvCacheBytes;
        est.ramRequiredBytes = cpuWeights + cpuKv + (320ULL * 1024ULL * 1024ULL);
        est.recommendedGpuLayers = ngl;
    };

    if (gpuBudget == 0 || (!hw.hasCuda && !hw.hasVulkan && !hw.hasMetal)) {
        computeForLayers(0);
        est.fitsFullGpu = false;
        est.fitsPartialGpu = false;
        est.safeToRun = (est.ramRequiredBytes < hw.availableRamBytes);
        est.recommendationNote = "No compatible GPU VRAM detected -> using CPU inference.";
        return est;
    }

    if (requestedGpuLayers >= 0) {
        int ngl = std::clamp(requestedGpuLayers, 0, static_cast<int>(layers));
        computeForLayers(ngl);
        est.fitsFullGpu = (fullVramNeed <= gpuBudget);
        est.fitsPartialGpu = (est.totalVramBytes <= gpuBudget);
        est.safeToRun = (est.totalVramBytes <= gpuBudget) && (est.ramRequiredBytes < hw.availableRamBytes);
        est.recommendationNote = est.safeToRun ? "Manual layer plan fits safely."
                                               : "WARNING: Manual config exceeds safe VRAM/RAM budget!";
        return est;
    }

    // Automatic safe VRAM planning
    if (fullVramNeed <= gpuBudget) {
        computeForLayers(static_cast<int>(layers));
        est.fitsFullGpu = true;
        est.fitsPartialGpu = true;
        est.safeToRun = true;
        est.recommendationNote = "Fits 100% in GPU VRAM safely (" + std::string(kvQuantName(kvQuant)) + " KV).";
    } else if (gpuBudget > osReserve + computeBytes + (256ULL << 20)) {
        // Compute maximum safe layers that stay strictly under VRAM budget
        uint64_t availForLayers = gpuBudget - osReserve - computeBytes;
        double perLayer = static_cast<double>(meta.fileSizeBytes + fullKvBytes) / layers;
        int safeLayers = std::clamp(static_cast<int>(std::floor(availForLayers / std::max(1.0, perLayer))),
                                    0, static_cast<int>(layers) - 1);
        computeForLayers(safeLayers);
        est.fitsFullGpu = false;
        est.fitsPartialGpu = (safeLayers > 0);
        est.safeToRun = (est.ramRequiredBytes < hw.availableRamBytes);
        est.recommendationNote = (safeLayers > 0)
            ? ("Partial GPU offload: " + std::to_string(safeLayers) + "/" + std::to_string(layers) +
               " layers on GPU + CPU fallback. Tip: use Q8_0/Q4_0 KV cache to fit more layers.")
            : "VRAM too small for offload -> automatic CPU inference fallback.";
    } else {
        computeForLayers(0);
        est.fitsFullGpu = false;
        est.fitsPartialGpu = false;
        est.safeToRun = (est.ramRequiredBytes < hw.availableRamBytes);
        est.recommendationNote = "Insufficient VRAM -> automatic CPU fallback.";
    }
    return est;
}

} // namespace studio