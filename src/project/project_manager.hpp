#pragma once
#include "effects/audio_effects.hpp"
#include "midi/midi_types.hpp"
#include <string>
#include <vector>

namespace studio {

struct StudioProject {
    std::string projectPath;
    MidiSong song;
    AudioEffectsParams effects;
};

struct LibraryItem {
    std::string name;
    std::string fullPath;
    bool isProject = true; // true = .aimidi.json, false = .mid/.midi
};

class ProjectManager {
public:
    static bool saveProject(const StudioProject& proj, const std::string& path, std::string& err);
    static bool loadProject(const std::string& path, StudioProject& outProj, std::string& err);
    static bool saveAutosave(const StudioProject& proj, const std::string& projectsDir);
    static bool hasAutosave(const std::string& projectsDir);
    static bool loadAutosave(const std::string& projectsDir, StudioProject& outProj, std::string& err);
    static std::vector<LibraryItem> scanLibrary(const std::string& projectsDir);
    static bool duplicateFile(const std::string& src, const std::string& dst, std::string& err);
    static bool renameFile(const std::string& src, const std::string& dst, std::string& err);
};

} // namespace studio