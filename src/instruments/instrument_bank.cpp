
#include "instruments/instrument_bank.hpp"
#include "instruments/sf2_writer.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace studio {

InstrumentBank::InstrumentBank() {
    const auto& names = gmInstrumentNames();
    for (int p = 0; p < 128; ++p) {
        int cat = p / 8;
        OplPatch op;
        op.name = std::string("OPL ") + names[p];

        CustomSynthPreset cs;
        cs.name = names[p];

        switch (cat) {
            case 0: // Piano (Warm acoustic & Rhodes electric piano — clean harmonic blend, zero buzz)
                op.mod = {2, 22, 15, 6, 8, 5, 0, 1, false, false, false, true};
                op.car = {1, 0,  15, 4, 6, 5, 0, 0, false, false, false, true};
                op.feedback = (p >= 4) ? 2 : 5;
                if (p == 4 || p == 5) { op.mod.mult = 4; op.mod.tl = 26; op.car.vib = true; } // Electric Piano
                cs.osc1Wave = (p >= 4) ? OscWave::Sine : OscWave::Triangle;
                cs.osc2Wave = OscWave::Sine; cs.osc2Semitone = 12; cs.osc2Mix = (p >= 4) ? 0.18f : 0.22f;
                cs.osc2DetuneCents = 1.5f;
                cs.attackSec = 0.005f; cs.decaySec = 0.75f; cs.sustainLevel = 0.22f; cs.releaseSec = 0.38f;
                cs.filterCutoffHz = (p >= 4) ? 2600.0f : 3200.0f; cs.filterEnvAmount = 0.35f; cs.filterResonance = 0.06f;
                break;
            case 1: // Chromatic Percussion
                op.mod = {4, 18, 15, 8, 12, 7, 0, 1, false, false, false, false};
                op.car = {1, 0,  15, 6, 12, 6, 0, 0, false, false, false, false};
                op.feedback = 1;
                cs.osc1Wave = OscWave::Sine; cs.osc2Wave = OscWave::Triangle; cs.osc2Semitone = 24;
                cs.attackSec = 0.002f; cs.decaySec = 0.45f; cs.sustainLevel = 0.0f; cs.releaseSec = 0.30f;
                break;
            case 2: // Organ
                op.mod = {2, 16, 14, 2, 2, 7, 1, 0, false, true, true, false};
                op.car = {1, 0,  14, 1, 1, 7, 1, 0, false, true, true, false};
                op.additive = true; op.feedback = 3;
                cs.osc1Wave = OscWave::Square; cs.osc2Wave = OscWave::Sine; cs.osc2Semitone = 12;
                cs.attackSec = 0.01f; cs.decaySec = 0.05f; cs.sustainLevel = 0.9f; cs.releaseSec = 0.08f;
                cs.filterCutoffHz = 3400.0f;
                break;
            case 3: // Guitar
                op.mod = {2, static_cast<uint8_t>(p >= 29 ? 8 : 20), 15, 7, 9, 6, static_cast<uint8_t>(p >= 29 ? 2 : 0), 1, false, false, false, true};
                op.car = {1, 0, 15, 5, 8, 6, static_cast<uint8_t>(p >= 29 ? 6 : 1), 0, false, false, false, true};
                op.feedback = (p >= 29) ? 7 : 4;
                cs.osc1Wave = (p >= 29) ? OscWave::Saw : OscWave::Triangle;
                cs.osc2Wave = OscWave::Pulse; cs.osc2Mix = 0.4f;
                cs.attackSec = 0.004f; cs.decaySec = 0.45f; cs.sustainLevel = 0.2f; cs.releaseSec = 0.25f;
                cs.filterCutoffHz = (p >= 29) ? 5500.0f : 2800.0f;
                break;
            case 4: // Bass
                op.mod = {1, 14, 15, 7, 6, 7, 0, 0, false, false, true, false};
                op.car = {1, 0,  15, 4, 3, 7, 1, 0, false, false, true, false};
                op.feedback = 5;
                cs.osc1Wave = OscWave::Saw; cs.osc2Wave = OscWave::Square; cs.osc2Semitone = -12; cs.osc2Mix = 0.5f;
                cs.attackSec = 0.006f; cs.decaySec = 0.25f; cs.sustainLevel = 0.55f; cs.releaseSec = 0.14f;
                cs.filterCutoffHz = 1100.0f; cs.filterResonance = 0.35f; cs.filterEnvAmount = 0.6f;
                break;
            case 5: case 6: // Strings & Ensemble
                op.mod = {1, 18, 6, 2, 2, 5, 2, 0, true, true, true, false};
                op.car = {1, 0,  6, 2, 1, 5, 1, 0, false, true, true, false};
                op.feedback = 5;
                cs.osc1Wave = OscWave::Saw; cs.osc2Wave = OscWave::Saw; cs.osc2DetuneCents = 14.0f; cs.osc2Semitone = 0;
                cs.attackSec = 0.18f; cs.decaySec = 0.3f; cs.sustainLevel = 0.85f; cs.releaseSec = 0.55f;
                cs.filterCutoffHz = 2900.0f; cs.lfoPitchDepth = 0.12f;
                break;
            case 7: // Brass
                op.mod = {1, 12, 11, 4, 3, 6, 2, 0, false, true, true, false};
                op.car = {1, 0,  12, 3, 2, 6, 1, 0, false, false, true, false};
                op.feedback = 6;
                cs.osc1Wave = OscWave::Saw; cs.osc2Wave = OscWave::Pulse; cs.osc2DetuneCents = 9.0f; cs.osc2Semitone = 0;
                cs.attackSec = 0.045f; cs.decaySec = 0.2f; cs.sustainLevel = 0.78f; cs.releaseSec = 0.18f;
                cs.filterCutoffHz = 2200.0f; cs.filterEnvAmount = 0.75f; cs.filterResonance = 0.3f;
                break;
            case 8: case 9: // Reed & Pipe (Woodwinds)
                op.mod = {3, 24, 10, 3, 2, 6, 0, 0, false, true, true, false};
                op.car = {1, 0,  10, 2, 1, 6, 0, 0, true, true, true, false};
                op.feedback = (cat == 8) ? 5 : 2;
                cs.osc1Wave = (cat == 8) ? OscWave::Pulse : OscWave::Sine;
                cs.osc2Wave = OscWave::Triangle; cs.osc2Mix = 0.3f; cs.osc2Semitone = 0;
                cs.attackSec = 0.04f; cs.decaySec = 0.15f; cs.sustainLevel = 0.85f; cs.releaseSec = 0.22f;
                cs.filterCutoffHz = (cat == 8) ? 2600.0f : 3800.0f;
                break;
            case 10: // Synth Lead
                op.mod = {1, 10, 15, 4, 3, 7, static_cast<uint8_t>(p % 2 == 0 ? 6 : 7), 0, false, true, true, false};
                op.car = {1, 0,  15, 2, 1, 7, static_cast<uint8_t>(p % 2 == 0 ? 6 : 2), 0, false, true, true, false};
                op.feedback = 6;
                cs.osc1Wave = (p % 2 == 0) ? OscWave::Square : OscWave::Saw;
                cs.osc2Wave = OscWave::Saw; cs.osc2DetuneCents = 12.0f; cs.osc2Semitone = (p == 86 ? 7 : 0);
                cs.attackSec = 0.008f; cs.decaySec = 0.2f; cs.sustainLevel = 0.8f; cs.releaseSec = 0.2f;
                cs.filterCutoffHz = 4800.0f; cs.filterResonance = 0.4f;
                break;
            case 11: case 12: // Synth Pad & FX
                op.mod = {2, 18, 5, 2, 2, 4, 3, 0, true, true, true, false};
                op.car = {1, 0,  5, 2, 1, 4, 0, 0, true, true, true, false};
                op.feedback = 3;
                cs.osc1Wave = OscWave::Saw; cs.osc2Wave = OscWave::Triangle; cs.osc2DetuneCents = 18.0f;
                cs.attackSec = 0.35f; cs.decaySec = 0.5f; cs.sustainLevel = 0.82f; cs.releaseSec = 0.85f;
                cs.filterCutoffHz = 1800.0f; cs.lfoRateHz = 1.5f; cs.lfoFilterDepth = 0.35f;
                break;
            case 13: // Ethnic (Koto, Shamisen, Sitar, etc.)
                op.mod = {3, 12, 15, 8, 10, 7, 2, 1, false, false, false, true};
                op.car = {1, 0,  15, 6, 11, 7, 1, 0, false, false, false, true};
                op.feedback = 6;
                cs.osc1Wave = OscWave::Pulse; cs.osc2Wave = OscWave::Saw; cs.osc2Semitone = 12; cs.osc2Mix = 0.35f;
                cs.attackSec = 0.002f; cs.decaySec = 0.35f; cs.sustainLevel = 0.08f; cs.releaseSec = 0.25f;
                cs.filterCutoffHz = 4600.0f; cs.filterResonance = 0.45f;
                break;
            default: // Percussive & SFX
                op.mod = {7, 6, 15, 10, 14, 9, 6, 0, false, false, false, false};
                op.car = {1, 0, 15, 9, 14, 9, 7, 0, false, false, false, false};
                op.feedback = 7;
                cs.osc1Wave = OscWave::Noise; cs.osc2Wave = OscWave::Triangle; cs.osc2Mix = 0.5f;
                cs.attackSec = 0.002f; cs.decaySec = 0.18f; cs.sustainLevel = 0.0f; cs.releaseSec = 0.15f;
                break;
        }
        gmOplPatches_[p] = op;
        gmCustomPresets_[p] = cs;
    }

    // Seed initial user presets
    userOplPatches_.push_back(gmOplPatches_[4]);
    userCustomPresets_.push_back(gmCustomPresets_[0]);
    userCustomPresets_.push_back(gmCustomPresets_[81]);
}

void InstrumentBank::addOrUpdateOplPatch(const OplPatch& p) {
    for (auto& existing : userOplPatches_) {
        if (existing.name == p.name) { existing = p; return; }
    }
    userOplPatches_.push_back(p);
}

void InstrumentBank::addOrUpdateCustomPreset(const CustomSynthPreset& p) {
    for (auto& existing : userCustomPresets_) {
        if (existing.name == p.name) { existing = p; return; }
    }
    userCustomPresets_.push_back(p);
}

std::string InstrumentBank::makeUniqueCustomName(const std::string& baseName) const {
    std::string clean = baseName;
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '\t')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t')) clean.pop_back();
    if (clean.empty()) clean = "AI Synth";
    auto exists = [&](const std::string& cand) {
        for (const auto& p : userCustomPresets_) if (p.name == cand) return true;
        return false;
    };
    if (!exists(clean)) return clean;
    for (int n = 2; n < 1000; ++n) {
        std::string cand = clean + " " + std::to_string(n);
        if (!exists(cand)) return cand;
    }
    return clean + " 999";
}

std::string InstrumentBank::makeUniqueOplName(const std::string& baseName) const {
    std::string clean = baseName;
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '\t')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t')) clean.pop_back();
    if (clean.empty()) clean = "OPL AI Patch";
    auto exists = [&](const std::string& cand) {
        for (const auto& p : userOplPatches_) if (p.name == cand) return true;
        return false;
    };
    if (!exists(clean)) return clean;
    for (int n = 2; n < 1000; ++n) {
        std::string cand = clean + " " + std::to_string(n);
        if (!exists(cand)) return cand;
    }
    return clean + " 999";
}

bool InstrumentBank::exportCustomSoundFont(const std::string& sf2Path, std::string& errorMsg) const {
    return Sf2Writer::writeCustomBankSf2(*this, sf2Path, errorMsg);
}

static json oplOpToJson(const OplOperator& o) {
    return {{"mult", o.mult}, {"tl", o.tl}, {"ar", o.ar}, {"dr", o.dr}, {"sl", o.sl}, {"rr", o.rr},
            {"waveform", o.waveform}, {"ksl", o.ksl}, {"am", o.am}, {"vib", o.vib}, {"egt", o.egt}, {"ksr", o.ksr}};
}
static OplOperator oplOpFromJson(const json& j) {
    OplOperator o;
    o.mult = std::clamp<int>(j.value("mult", 1), 0, 15);
    o.tl = std::clamp<int>(j.value("tl", 0), 0, 63);
    o.ar = std::clamp<int>(j.value("ar", 15), 0, 15);
    o.dr = std::clamp<int>(j.value("dr", 5), 0, 15);
    o.sl = std::clamp<int>(j.value("sl", 4), 0, 15);
    o.rr = std::clamp<int>(j.value("rr", 6), 0, 15);
    o.waveform = std::clamp<int>(j.value("waveform", 0), 0, 7);
    o.ksl = std::clamp<int>(j.value("ksl", 0), 0, 3);
    o.am = j.value("am", false); o.vib = j.value("vib", false);
    o.egt = j.value("egt", true); o.ksr = j.value("ksr", false);
    return o;
}

bool InstrumentBank::savePresetsToDir(const std::string& dirPath) const {
    std::error_code ec;
    fs::create_directories(dirPath, ec);
    json root;
    root["opl_patches"] = json::array();
    for (const auto& op : userOplPatches_) {
        root["opl_patches"].push_back({
            {"name", op.name}, {"feedback", op.feedback}, {"additive", op.additive},
            {"transpose", op.transpose}, {"mod", oplOpToJson(op.mod)}, {"car", oplOpToJson(op.car)}
        });
    }
    root["custom_presets"] = json::array();
    for (const auto& cs : userCustomPresets_) {
        root["custom_presets"].push_back({
            {"name", cs.name}, {"osc1Wave", (int)cs.osc1Wave}, {"osc2Wave", (int)cs.osc2Wave},
            {"osc2Mix", cs.osc2Mix}, {"osc2DetuneCents", cs.osc2DetuneCents}, {"osc2Semitone", cs.osc2Semitone},
            {"attackSec", cs.attackSec}, {"decaySec", cs.decaySec}, {"sustainLevel", cs.sustainLevel},
            {"releaseSec", cs.releaseSec}, {"filterMode", (int)cs.filterMode},
            {"filterCutoffHz", cs.filterCutoffHz}, {"filterResonance", cs.filterResonance},
            {"filterEnvAmount", cs.filterEnvAmount}, {"lfoRateHz", cs.lfoRateHz},
            {"lfoPitchDepth", cs.lfoPitchDepth}, {"lfoFilterDepth", cs.lfoFilterDepth},
            {"gain", cs.gain}, {"pan", cs.pan}
        });
    }
    std::ofstream ofs(fs::path(dirPath) / "user_instruments.json", std::ios::trunc);
    if (!ofs) return false;
    ofs << root.dump(2);
    return ofs.good();
}

bool InstrumentBank::loadPresetsFromDir(const std::string& dirPath) {
    auto file = fs::path(dirPath) / "user_instruments.json";
    if (!fs::exists(file)) return false;
    std::ifstream ifs(file);
    if (!ifs) return false;
    try {
        json root = json::parse(ifs);
        if (root.contains("opl_patches") && root["opl_patches"].is_array()) {
            userOplPatches_.clear();
            for (const auto& j : root["opl_patches"]) {
                OplPatch op;
                op.name = j.value("name", "Custom OPL");
                op.feedback = std::clamp<int>(j.value("feedback", 4), 0, 7);
                op.additive = j.value("additive", false);
                op.transpose = static_cast<int8_t>(std::clamp<int>(j.value("transpose", 0), -24, 24));
                if (j.contains("mod")) op.mod = oplOpFromJson(j["mod"]);
                if (j.contains("car")) op.car = oplOpFromJson(j["car"]);
                userOplPatches_.push_back(op);
            }
        }
        if (root.contains("custom_presets") && root["custom_presets"].is_array()) {
            userCustomPresets_.clear();
            for (const auto& j : root["custom_presets"]) {
                CustomSynthPreset cs;
                cs.name = j.value("name", "Custom Synth");
                cs.osc1Wave = static_cast<OscWave>(std::clamp<int>(j.value("osc1Wave", 2), 0, 5));
                cs.osc2Wave = static_cast<OscWave>(std::clamp<int>(j.value("osc2Wave", 1), 0, 5));
                cs.osc2Mix = std::clamp(j.value("osc2Mix", 0.4f), 0.0f, 1.0f);
                cs.osc2DetuneCents = std::clamp(j.value("osc2DetuneCents", 7.0f), -50.0f, 50.0f);
                cs.osc2Semitone = std::clamp(j.value("osc2Semitone", 0), -24, 24);
                cs.attackSec = std::clamp(j.value("attackSec", 0.01f), 0.001f, 4.0f);
                cs.decaySec = std::clamp(j.value("decaySec", 0.3f), 0.005f, 5.0f);
                cs.sustainLevel = std::clamp(j.value("sustainLevel", 0.6f), 0.0f, 1.0f);
                cs.releaseSec = std::clamp(j.value("releaseSec", 0.35f), 0.005f, 6.0f);
                cs.filterMode = static_cast<FilterMode>(std::clamp<int>(j.value("filterMode", 0), 0, 2));
                cs.filterCutoffHz = std::clamp(j.value("filterCutoffHz", 3500.0f), 80.0f, 16000.0f);
                cs.filterResonance = std::clamp(j.value("filterResonance", 0.25f), 0.0f, 0.92f);
                cs.filterEnvAmount = std::clamp(j.value("filterEnvAmount", 0.4f), -1.0f, 1.0f);
                cs.lfoRateHz = std::clamp(j.value("lfoRateHz", 4.0f), 0.1f, 20.0f);
                cs.lfoPitchDepth = std::clamp(j.value("lfoPitchDepth", 0.05f), 0.0f, 2.0f);
                cs.lfoFilterDepth = std::clamp(j.value("lfoFilterDepth", 0.1f), 0.0f, 1.0f);
                cs.gain = std::clamp(j.value("gain", 0.75f), 0.05f, 1.5f);
                cs.pan = std::clamp(j.value("pan", 0.0f), -1.0f, 1.0f);
                userCustomPresets_.push_back(cs);
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace studio