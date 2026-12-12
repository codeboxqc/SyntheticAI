#include "project/project_manager.hpp"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace studio {

bool ProjectManager::saveProject(const StudioProject& proj, const std::string& path, std::string& err) {
    try {
        std::error_code ec;
        if (auto parent = fs::path(path).parent_path(); !parent.empty()) fs::create_directories(parent, ec);

        json j;
        j["format"] = "SDL3-AI-MIDI-Studio-Project-v1";
        j["title"] = proj.song.title;
        j["source_midi"] = proj.song.sourceFilePath;
        j["ppq"] = proj.song.ppq;
        j["tempo_map"] = json::array();
        for (const auto& te : proj.song.tempoMap) j["tempo_map"].push_back({{"tick", te.tick}, {"uspq", te.microsecondsPerQuarter}});
        j["time_sigs"] = json::array();
        for (const auto& ts : proj.song.timeSigs) j["time_sigs"].push_back({{"tick", ts.tick}, {"num", ts.numerator}, {"den", ts.denominator}});
        j["sections"] = json::array();
        for (const auto& s : proj.song.sections) j["sections"].push_back({{"name", s.name}, {"start", s.startTick}, {"end", s.endTick}});

        j["tracks"] = json::array();
        for (const auto& t : proj.song.tracks) {
            json jt;
            jt["name"] = t.name; jt["channel"] = t.channel; jt["program"] = t.program;
            jt["engine"] = static_cast<int>(t.engine); jt["preset"] = t.customPresetName;
            jt["volume"] = t.volume; jt["pan"] = t.pan; jt["muted"] = t.muted; jt["solo"] = t.solo;
            jt["notes"] = json::array();
            for (const auto& n : t.notes)
                jt["notes"].push_back({n.startTick, n.durationTicks, n.channel, n.pitch, n.velocity});
            j["tracks"].push_back(std::move(jt));
        }

        const auto& fx = proj.effects;
        j["effects"] = {
            {"dryBypass", fx.dryBypass}, {"reverbEnabled", fx.reverbEnabled}, {"reverbMix", fx.reverbMix},
            {"reverbRoom", fx.reverbRoom}, {"chorusEnabled", fx.chorusEnabled}, {"chorusMix", fx.chorusMix},
            {"delayEnabled", fx.delayEnabled}, {"delayMix", fx.delayMix}, {"delayTimeMs", fx.delayTimeMs},
            {"eqEnabled", fx.eqEnabled}, {"eqLowDb", fx.eqLowDb}, {"eqMidDb", fx.eqMidDb}, {"eqHighDb", fx.eqHighDb},
            {"stereoWidenEnabled", fx.stereoWidenEnabled}, {"stereoWidth", fx.stereoWidth},
            {"compressorEnabled", fx.compressorEnabled}, {"distortionEnabled", fx.distortionEnabled},
            {"filterEnabled", fx.filterEnabled}, {"filterCutoffHz", fx.filterCutoffHz},
            {"normalizeEnabled", fx.normalizeEnabled}, {"masterGain", fx.masterGain}
        };

        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs) { err = "Unable to open project file for writing: " + path; return false; }
        ofs << j.dump(2);
        return ofs.good();
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

bool ProjectManager::loadProject(const std::string& path, StudioProject& outProj, std::string& err) {
    std::ifstream ifs(path);
    if (!ifs) { err = "Cannot open project: " + path; return false; }
    try {
        json j = json::parse(ifs);
        StudioProject p;
        p.projectPath = path;
        p.song.title = j.value("title", "Loaded Project");
        p.song.sourceFilePath = j.value("source_midi", "");
        p.song.ppq = j.value("ppq", 480);
        p.song.tempoMap.clear();
        for (const auto& te : j["tempo_map"]) p.song.tempoMap.push_back({te["tick"], te["uspq"]});
        if (p.song.tempoMap.empty()) p.song.tempoMap.push_back({0, 500000});
        p.song.timeSigs.clear();
        if (j.contains("time_sigs"))
            for (const auto& ts : j["time_sigs"]) p.song.timeSigs.push_back({ts["tick"], ts["num"], ts["den"]});
        if (p.song.timeSigs.empty()) p.song.timeSigs.push_back({0, 4, 4});
        if (j.contains("sections"))
            for (const auto& s : j["sections"]) p.song.sections.push_back({s["name"], s["start"], s["end"]});

        for (const auto& jt : j["tracks"]) {
            MidiTrack t;
            t.name = jt.value("name", "Track");
            t.channel = jt.value("channel", 0);
            t.program = jt.value("program", 0);
            t.engine = static_cast<SynthEngineType>(jt.value("engine", 0));
            t.customPresetName = jt.value("preset", "");
            t.volume = jt.value("volume", 1.0f);
            t.pan = jt.value("pan", 0.0f);
            t.muted = jt.value("muted", false);
            t.solo = jt.value("solo", false);
            for (const auto& jn : jt["notes"]) {
                MidiNote n;
                n.id = p.song.allocateNoteId();
                n.startTick = jn[0]; n.durationTicks = jn[1];
                n.channel = jn[2]; n.pitch = jn[3]; n.velocity = jn[4];
                t.notes.push_back(n);
            }
            p.song.tracks.push_back(std::move(t));
        }

        if (j.contains("effects")) {
            const auto& fx = j["effects"];
            p.effects.dryBypass = fx.value("dryBypass", false);
            p.effects.reverbEnabled = fx.value("reverbEnabled", true);
            p.effects.reverbMix = fx.value("reverbMix", 0.22f);
            p.effects.reverbRoom = fx.value("reverbRoom", 0.72f);
            p.effects.chorusEnabled = fx.value("chorusEnabled", false);
            p.effects.delayEnabled = fx.value("delayEnabled", false);
            p.effects.eqEnabled = fx.value("eqEnabled", false);
            p.effects.stereoWidenEnabled = fx.value("stereoWidenEnabled", false);
            p.effects.compressorEnabled = fx.value("compressorEnabled", true);
            p.effects.distortionEnabled = fx.value("distortionEnabled", false);
            p.effects.filterEnabled = fx.value("filterEnabled", false);
            p.effects.normalizeEnabled = fx.value("normalizeEnabled", true);
            p.effects.masterGain = fx.value("masterGain", 0.85f);
        }
        outProj = std::move(p);
        return true;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

bool ProjectManager::saveAutosave(const StudioProject& proj, const std::string& projectsDir) {
    std::string err;
    return saveProject(proj, (fs::path(projectsDir) / ".autosave_recovery.aimidi.json").string(), err);
}
bool ProjectManager::hasAutosave(const std::string& projectsDir) {
    return fs::exists(fs::path(projectsDir) / ".autosave_recovery.aimidi.json");
}
bool ProjectManager::loadAutosave(const std::string& projectsDir, StudioProject& outProj, std::string& err) {
    return loadProject((fs::path(projectsDir) / ".autosave_recovery.aimidi.json").string(), outProj, err);
}

std::vector<LibraryItem> ProjectManager::scanLibrary(const std::string& projectsDir) {
    std::vector<LibraryItem> items;
    std::error_code ec;
    if (!fs::exists(projectsDir, ec)) return items;
    for (const auto& entry : fs::recursive_directory_iterator(projectsDir, ec)) {
        if (!entry.is_regular_file()) continue;
        auto fn = entry.path().filename().string();
        if (!fn.empty() && fn[0] == '.') continue;
        if (fn.ends_with(".aimidi.json")) items.push_back({fn, entry.path().string(), true});
        else if (fn.ends_with(".mid") || fn.ends_with(".midi")) items.push_back({fn, entry.path().string(), false});
    }
    return items;
}

bool ProjectManager::duplicateFile(const std::string& src, const std::string& dst, std::string& err) {
    std::error_code ec;
    if (fs::exists(dst, ec)) { err = "Destination already exists; refusing to overwrite."; return false; }
    if (!fs::copy_file(src, dst, ec)) { err = ec.message(); return false; }
    return true;
}

bool ProjectManager::renameFile(const std::string& src, const std::string& dst, std::string& err) {
    std::error_code ec;
    if (fs::exists(dst, ec)) { err = "Target filename already exists; refusing to overwrite."; return false; }
    fs::rename(src, dst, ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

} // namespace studio