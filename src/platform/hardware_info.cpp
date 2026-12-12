
#include "platform/hardware_info.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <dxgi1_4.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <mach/mach.h>
#else
#include <dlfcn.h>
#include <sys/sysinfo.h>
#endif

namespace studio {

namespace {
std::string runCommandOneLine(const char* cmd) {
#ifdef _WIN32
    FILE* pipe = _popen(cmd, "r");
#else
    FILE* pipe = popen(cmd, "r");
#endif
    if (!pipe) return {};
    char buf[512]{};
    std::string res;
    if (std::fgets(buf, sizeof(buf), pipe)) res = buf;
#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    while (!res.empty() && (res.back() == '\n' || res.back() == '\r' || res.back() == ' ')) res.pop_back();
    return res;
}
} // namespace

HardwareInfo detectHardwareInfo(const std::string& storagePath) {
    HardwareInfo hw;
    hw.cpuCores = std::max(1u, std::thread::hardware_concurrency());

    // Storage free space
    std::error_code ec;
    auto sp = std::filesystem::space(storagePath, ec);
    if (!ec) hw.freeDiskBytes = sp.available;

#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        hw.totalRamBytes = ms.ullTotalPhys;
        hw.availableRamBytes = ms.ullAvailPhys;
    }
    // CPU Name via Registry
    HKEY hKey;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        char cpuName[256]{};
        DWORD sz = sizeof(cpuName);
        if (RegQueryValueExA(hKey, "ProcessorNameString", nullptr, nullptr, reinterpret_cast<LPBYTE>(cpuName), &sz) == ERROR_SUCCESS)
            hw.cpuModel = cpuName;
        RegCloseKey(hKey);
    }
    // GPU Detection via DXGI
    IDXGIFactory4* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)))) {
        IDXGIAdapter1* adapter = nullptr;
        uint64_t bestVram = 0;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.DedicatedVideoMemory >= bestVram) {
                bestVram = desc.DedicatedVideoMemory;
                hw.dedicatedVramBytes = desc.DedicatedVideoMemory;
                char nameBuf[256]{};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nameBuf, sizeof(nameBuf), nullptr, nullptr);
                hw.gpuModel = nameBuf;
                if (desc.VendorId == 0x10DE) { hw.gpuVendor = "NVIDIA"; hw.hasCuda = true; hw.hasVulkan = true; }
                else if (desc.VendorId == 0x1002) { hw.gpuVendor = "AMD"; hw.hasVulkan = true; }
                else if (desc.VendorId == 0x8086) { hw.gpuVendor = "Intel"; hw.hasVulkan = true; }
                else { hw.gpuVendor = "GPU"; hw.hasVulkan = true; }
            }
            adapter->Release();
        }
        factory->Release();
    }
#elif defined(__APPLE__)
    uint64_t memSize = 0; size_t len = sizeof(memSize);
    if (sysctlbyname("hw.memsize", &memSize, &len, nullptr, 0) == 0) {
        hw.totalRamBytes = memSize;
        hw.availableRamBytes = memSize / 2;
        // Apple Silicon unified memory allows ~65% GPU Metal allocation
        hw.dedicatedVramBytes = static_cast<uint64_t>(memSize * 0.65);
    }
    char brand[256]{}; len = sizeof(brand);
    if (sysctlbyname("machdep.cpu.brand_string", brand, &len, nullptr, 0) == 0) hw.cpuModel = brand;
    hw.gpuVendor = "Apple";
    hw.gpuModel = "Apple Metal GPU";
    hw.hasMetal = true;
#else
    struct sysinfo si{};
    if (sysinfo(&si) == 0) {
        hw.totalRamBytes = static_cast<uint64_t>(si.totalram) * si.mem_unit;
        hw.availableRamBytes = static_cast<uint64_t>(si.freeram) * si.mem_unit;
    }
    // Parse MemAvailable from /proc/meminfo for accurate Linux RAM availability
    std::ifstream memf("/proc/meminfo");
    std::string line;
    while (std::getline(memf, line)) {
        if (line.rfind("MemAvailable:", 0) == 0) {
            std::istringstream iss(line.substr(13));
            uint64_t kb = 0; iss >> kb;
            if (kb > 0) hw.availableRamBytes = kb * 1024ULL;
            break;
        }
    }
    std::ifstream cpuf("/proc/cpuinfo");
    while (std::getline(cpuf, line)) {
        if (line.rfind("model name", 0) == 0) {
            auto colon = line.find(':');
            if (colon != std::string::npos) { hw.cpuModel = line.substr(colon + 2); break; }
        }
    }
    // Check NVIDIA GPU via nvidia-smi
    std::string nv = runCommandOneLine("nvidia-smi --query-gpu=name,memory.total --format=csv,noheader,nounits 2>/dev/null");
    if (!nv.empty()) {
        auto comma = nv.find(',');
        if (comma != std::string::npos) {
            hw.gpuVendor = "NVIDIA";
            hw.gpuModel = nv.substr(0, comma);
            uint64_t mib = std::strtoull(nv.substr(comma + 1).c_str(), nullptr, 10);
            hw.dedicatedVramBytes = mib * 1024ULL * 1024ULL;
            hw.hasCuda = true;
            hw.hasVulkan = true;
        }
    } else {
        // Check AMD/Intel DRM sysfs VRAM + Vulkan loader
        std::ifstream vramf("/sys/class/drm/card0/device/mem_info_vram_total");
        uint64_t vram = 0;
        if (vramf >> vram && vram > 0) {
            hw.dedicatedVramBytes = vram;
            hw.gpuVendor = "AMD/DRM";
            hw.gpuModel = "Linux DRM GPU";
        }
        if (void* vk = dlopen("libvulkan.so.1", RTLD_LAZY)) {
            hw.hasVulkan = true;
            dlclose(vk);
        }
    }
#endif
    return hw;
}

} // namespace studio