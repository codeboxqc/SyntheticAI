#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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
    std::string inferCliPath;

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
                r / "third_party" / "libinfer" / "build" / "bin" / exeName
            };
            for (const auto& c : cands) {
                if (std::filesystem::exists(c, ec) && std::filesystem::is_regular_file(c, ec)) {
                    auto canon = std::filesystem::weakly_canonical(c, ec);
                    return ec ? c.string() : canon.string();
                }
            }
        }
        return (std::filesystem::path("third_party") / "libinfer" / "build" / exeName).string();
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
            p.exeDir = cwd;
        }

        // Candidate roots (portable exe folder, current working directory, parent of build/, grandparent of build/Release/)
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

        // Prefer a root that actually contains downloaded GGUF models, then one containing config/studio_config.json
        p.dataRoot = p.exeDir;
        bool picked = false;
        for (const auto& r : candidateRoots) {
            if (dirHasGguf(r / "models")) {
                p.dataRoot = r;
                picked = true;
                break;
            }
        }
        if (!picked) {
            for (const auto& r : candidateRoots) {
                if (fs::exists(r / "config" / "studio_config.json", ec) || fs::exists(r / "CMakeLists.txt", ec)) {
                    p.dataRoot = r;
                    picked = true;
                    break;
                }
            }
        }

        p.modelsDir      = p.dataRoot / "models";
        p.soundsDir      = p.dataRoot / "sounds";
        p.instrumentsDir = p.dataRoot / "instruments";
        p.projectsDir    = p.dataRoot / "projects";
        p.exportsDir     = p.dataRoot / "exports";
        p.configDir      = p.dataRoot / "config";

        // Ensure runtime directories exist cleanly on any platform
        for (const auto& d : {p.modelsDir, p.soundsDir, p.instrumentsDir, p.projectsDir, p.exportsDir, p.configDir}) {
            fs::create_directories(d, ec);
        }

        // Scan models/ in ALL candidate roots (exeDir/models, dataRoot/models, cwd/models, etc.) so models are never missed
        auto addModelDir = [&](const fs::path& d) {
            if (d.empty()) return;
            fs::path norm = fs::weakly_canonical(d, ec);
            if (ec) norm = d;
            for (const auto& existing : p.modelSearchDirs) {
                if (existing == norm) return;
            }
            p.modelSearchDirs.push_back(norm);
        };
        addModelDir(p.modelsDir);
        addModelDir(p.exeDir / "models");
        for (const auto& r : candidateRoots) addModelDir(r / "models");

        p.inferCliPath = findInferCliIn(candidateRoots);
        return p;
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
