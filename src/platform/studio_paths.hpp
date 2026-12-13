#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace studio {

struct StudioPaths {
    std::filesystem::path exeDir;
    std::filesystem::path dataRoot;
    std::filesystem::path modelsDir;
    std::filesystem::path soundsDir;
    std::filesystem::path instrumentsDir;
    std::filesystem::path projectsDir;
    std::filesystem::path exportsDir;
    std::filesystem::path configDir;
    std::vector<std::filesystem::path> modelSearchDirs;
    std::vector<std::filesystem::path> extraReadDirs;
    std::string inferCliPath;

    static std::filesystem::path detectNativeExeDir() {
        namespace fs = std::filesystem;
        std::error_code ec;
#ifdef _WIN32
        std::wstring buf(32768, L'\0');
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len > 0 && len < buf.size()) {
            buf.resize(len);
            fs::path p(buf);
            if (p.has_parent_path()) {
                auto canon = fs::weakly_canonical(p.parent_path(), ec);
                return ec ? p.parent_path() : canon;
            }
        }
#elif defined(__APPLE__)
        uint32_t sz = 0;
        _NSGetExecutablePath(nullptr, &sz);
        if (sz > 0) {
            std::string buf(sz + 1, '\0');
            if (_NSGetExecutablePath(buf.data(), &sz) == 0) {
                fs::path p(buf.c_str());
                if (p.has_parent_path()) {
                    auto canon = fs::weakly_canonical(p.parent_path(), ec);
                    return ec ? p.parent_path() : canon;
                }
            }
        }
#elif defined(__linux__)
        std::vector<char> buf(4096, '\0');
        ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
        if (len > 0) {
            buf[static_cast<size_t>(len)] = '\0';
            fs::path p(buf.data());
            if (p.has_parent_path()) {
                auto canon = fs::weakly_canonical(p.parent_path(), ec);
                return ec ? p.parent_path() : canon;
            }
        }
#endif
        return fs::current_path(ec);
    }

    static bool dirHasGguf(const std::filesystem::path& dir) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return false;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file()) continue;
            auto ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".gguf") return true;
        }
        return false;
    }

    static std::string findInferCliIn(const std::vector<std::filesystem::path>& roots) {
#ifdef _WIN32
        const char* exeName = "infer_cli.exe";
#else
        const char* exeName = "infer_cli";
#endif
        std::error_code ec;
        for (const auto& r : roots) {
            if (r.empty()) continue;
            std::vector<std::filesystem::path> cands = {
                r / exeName,
                r / "bin" / exeName,
                r / "third_party" / "libinfer" / "build" / exeName,
                r / "third_party" / "libinfer" / "build" / "Release" / exeName,
                r / "third_party" / "libinfer" / "build" / "bin" / exeName,
                r / "third_party" / "libinfer" / "build" / "bin" / "Release" / exeName,
                r / "third_party" / "libinfer" / "build" / "windows-vs2022" / "Release" / exeName,
                r / "third_party" / "libinfer" / "build" / "windows-vs2022" / "bin" / "Release" / exeName,
                r / "third_party" / "libinfer" / "build" / "linux-release" / exeName,
                r / "third_party" / "libinfer" / "build" / "macos-release" / exeName
            };
            for (const auto& c : cands) {
                if (std::filesystem::exists(c, ec) && std::filesystem::is_regular_file(c, ec)) {
                    auto canon = std::filesystem::weakly_canonical(c, ec);
                    return ec ? c.string() : canon.string();
                }
            }
        }
        return (!roots.empty() ? (roots.front() / exeName).string() : std::string(exeName));
    }

    static StudioPaths resolve(const char* sdlBasePath = nullptr) {
        namespace fs = std::filesystem;
        std::error_code ec;
        StudioPaths p;

        fs::path cwd = fs::current_path(ec);
        if (sdlBasePath && *sdlBasePath) {
            p.exeDir = fs::weakly_canonical(fs::path(sdlBasePath), ec);
            if (ec) p.exeDir = fs::path(sdlBasePath);
        } else {
            p.exeDir = detectNativeExeDir();
            if (p.exeDir.empty()) p.exeDir = cwd;
        }

        // Candidate roots for locating dev-tree assets or infer_cli if running out of build/ or build/Release/
        std::vector<fs::path> candidateRoots;
        auto addRoot = [&](const fs::path& r) {
            if (r.empty()) return;
            fs::path norm = fs::weakly_canonical(r, ec);
            if (ec) norm = r;
            for (const auto& existing : candidateRoots) {
                if (existing == norm) return;
            }
            candidateRoots.push_back(norm);
        };

        addRoot(p.exeDir);
        addRoot(cwd);
        if (p.exeDir.has_parent_path()) addRoot(p.exeDir.parent_path());
        if (p.exeDir.has_parent_path() && p.exeDir.parent_path().has_parent_path())
            addRoot(p.exeDir.parent_path().parent_path());

        // STRICT PORTABLE RULE: Always read & save inside <exeDir>/... on ALL platforms (Windows, Linux, macOS, ARM64)
        p.dataRoot       = p.exeDir;
        p.modelsDir      = p.exeDir / "models";
        p.soundsDir      = p.exeDir / "sounds";
        p.instrumentsDir = p.exeDir / "instruments";
        p.projectsDir    = p.exeDir / "projects";
        p.exportsDir     = p.exeDir / "exports";
        p.configDir      = p.exeDir / "config";

        // Ensure all runtime directories always exist inside <exeDir>/ on every platform
        for (const auto& d : {p.modelsDir, p.soundsDir, p.instrumentsDir, p.projectsDir, p.exportsDir, p.configDir}) {
            fs::create_directories(d, ec);
        }

        // Seed default config/studio_config.json into <exeDir>/config/ if missing on first launch
        fs::path exeCfg = p.configDir / "studio_config.json";
        if (!fs::exists(exeCfg, ec)) {
            bool copied = false;
            for (const auto& r : candidateRoots) {
                if (r != p.exeDir && fs::exists(r / "config" / "studio_config.json", ec)) {
                    fs::copy_file(r / "config" / "studio_config.json", exeCfg, fs::copy_options::overwrite_existing, ec);
                    copied = !ec;
                    if (copied) break;
                }
            }
            if (!copied) {
                std::ofstream ofs(exeCfg, std::ios::trunc);
                if (ofs) {
                    ofs << "{\n"
                        << "  \"audio\": { \"sample_rate\": 48000, \"buffer_frames\": 512, \"soundfont_path\": \"sounds/FluidR3_GM.sf2\", \"master_volume\": 0.85 },\n"
                        << "  \"ui\": { \"theme\": \"anime_dark\", \"window_width\": 1600, \"window_height\": 960, \"piano_mode\": \"88key\", \"keyboard_base_octave\": 4 },\n"
                        << "  \"ai\": { \"models_dir\": \"models\", \"context_length\": 4096, \"kv_cache_quant\": \"Q8_0\", \"gpu_layers\": -1, \"profile\": \"balanced\", \"temperature\": 0.7 },\n"
                        << "  \"autosave_seconds\": 60\n"
                        << "}\n";
                }
            }
        }

        // Seed starter files from parent repo tree into <exeDir>/ folders when running from a local dev build/
        auto seedFolderIfEmpty = [&](const fs::path& dstDir, const char* folderName) {
            bool hasFiles = false;
            for (const auto& e : fs::directory_iterator(dstDir, ec)) {
                if (e.is_regular_file(ec)) { hasFiles = true; break; }
            }
            if (hasFiles) return;
            for (const auto& r : candidateRoots) {
                if (r == p.exeDir) continue;
                fs::path srcDir = r / folderName;
                if (!fs::exists(srcDir, ec) || !fs::is_directory(srcDir, ec)) continue;
                for (const auto& e : fs::directory_iterator(srcDir, ec)) {
                    if (!e.is_regular_file(ec)) continue;
                    // Don't auto-copy multi-GB .gguf models during startup; modelSearchDirs finds them cleanly
                    auto ext = e.path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (ext == ".gguf" || ext == ".part") continue;
                    fs::copy_file(e.path(), dstDir / e.path().filename(), fs::copy_options::skip_existing, ec);
                }
            }
        };
        seedFolderIfEmpty(p.soundsDir, "sounds");
        seedFolderIfEmpty(p.instrumentsDir, "instruments");
        seedFolderIfEmpty(p.projectsDir, "projects");
        seedFolderIfEmpty(p.exportsDir, "exports");

        p.modelSearchDirs.clear();
        p.modelSearchDirs.push_back(p.modelsDir);
        p.extraReadDirs.clear();
        for (const auto& r : candidateRoots) {
            if (r != p.exeDir) {
                p.extraReadDirs.push_back(r);
                if (fs::exists(r / "models", ec)) p.modelSearchDirs.push_back(r / "models");
            }
        }

        p.inferCliPath = findInferCliIn(candidateRoots);
        return p;
    }

    // Resolves any relative save path strictly inside <exeDir> (or fallbackSubdir if just a bare filename)
    std::string resolveExeSavePath(const std::string& rawPath, const std::filesystem::path& fallbackDir) const {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (rawPath.empty()) return fallbackDir.string();
        fs::path in(rawPath);
        fs::path out;
        if (in.is_absolute()) {
            out = in;
        } else if (in.has_parent_path()) {
            out = exeDir / in;
        } else {
            out = fallbackDir / in;
        }
        if (out.has_parent_path()) fs::create_directories(out.parent_path(), ec);
        return out.string();
    }

    std::string loadLastModelPath() const {
        std::ifstream ifs(configDir / "last_model.txt");
        std::string line;
        if (std::getline(ifs, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            return line;
        }
        return {};
    }

    void saveLastModelPath(const std::string& modelPath) const {
        std::error_code ec;
        std::filesystem::create_directories(configDir, ec);
        std::ofstream ofs(configDir / "last_model.txt", std::ios::trunc);
        if (ofs) ofs << modelPath << "\n";
    }
};

} // namespace studio
