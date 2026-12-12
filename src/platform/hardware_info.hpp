
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace studio {

struct HardwareInfo {
    std::string gpuVendor = "Unknown";
    std::string gpuModel = "CPU Only / Undetected";
    uint64_t dedicatedVramBytes = 0;
    uint64_t totalRamBytes = 0;
    uint64_t availableRamBytes = 0;
    std::string cpuModel = "Unknown CPU";
    int cpuCores = 4;
    uint64_t freeDiskBytes = 0;

    bool hasCuda = false;
    bool hasVulkan = false;
    bool hasMetal = false;
    bool hasCpu = true;

    double vramGiB() const { return static_cast<double>(dedicatedVramBytes) / (1024.0 * 1024.0 * 1024.0); }
    double ramGiB() const { return static_cast<double>(totalRamBytes) / (1024.0 * 1024.0 * 1024.0); }
    double availRamGiB() const { return static_cast<double>(availableRamBytes) / (1024.0 * 1024.0 * 1024.0); }
    double freeDiskGiB() const { return static_cast<double>(freeDiskBytes) / (1024.0 * 1024.0 * 1024.0); }
    std::string preferredBackend() const {
        if (hasCuda) return "CUDA";
        if (hasMetal) return "Metal";
        if (hasVulkan) return "Vulkan";
        return "CPU";
    }
};

HardwareInfo detectHardwareInfo(const std::string& storagePath = ".");

} // namespace studio