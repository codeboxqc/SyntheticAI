#pragma once
#include "midi/midi_types.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace studio {

// Authentic AdLib OPL2/OPL3 2-operator register layout
struct OplOperator {
    uint8_t mult = 1;       // 0..15 frequency multiplier (0 = 0.5x)
    uint8_t tl = 0;         // 0..63 total level (attenuation; 0 = loudest)
    uint8_t ar = 15;        // 0..15 attack rate
    uint8_t dr = 5;         // 0..15 decay rate
    uint8_t sl = 4;         // 0..15 sustain level (0 = loudest, 15 = quietest)
    uint8_t rr = 6;         // 0..15 release rate
    uint8_t waveform = 0;   // 0..7 OPL3 waveform select
    uint8_t ksl = 0;        // 0..3 key scale level
    bool am = false;        // tremolo
    bool vib = false;       // vibrato
    bool egt = true;        // sustaining envelope
    bool ksr = false;       // key scale rate
};

struct OplPatch {
    std::string name = "AdLib Grand";
    OplOperator mod;
    OplOperator car;
    uint8_t feedback = 4;   // 0..7 modulator self-feedback
    bool additive = false;  // false = FM (mod->car), true = additive (mod+car)
    int8_t transpose = 0;
};

enum class OscWave : uint8_t { Sine = 0, Triangle, Saw, Square, Pulse, Noise };
enum class FilterMode : uint8_t { LowPass = 0, BandPass, HighPass };

struct CustomSynthPreset {
    std::string name = "Warm Concert Piano";
    OscWave osc1Wave = OscWave::Triangle;
    OscWave osc2Wave = OscWave::Sine;
    float osc2Mix = 0.35f;
    float osc2DetuneCents = 2.0f;
    int osc2Semitone = 0;
    float attackSec = 0.006f;
    float decaySec = 0.45f;
    float sustainLevel = 0.35f;
    float releaseSec = 0.32f;
    FilterMode filterMode = FilterMode::LowPass;
    float filterCutoffHz = 3200.0f;
    float filterResonance = 0.08f;
    float filterEnvAmount = 0.30f;
    float lfoRateHz = 4.0f;
    float lfoPitchDepth = 0.0f;
    float lfoFilterDepth = 0.0f;
    float gain = 0.75f;
    float pan = 0.0f;
};

class InstrumentBank {
public:
    InstrumentBank();

    const OplPatch& getGmOplPatch(uint8_t program) const { return gmOplPatches_[program & 0x7F]; }
    void setGmOplPatch(uint8_t program, const OplPatch& p) { gmOplPatches_[program & 0x7F] = p; }

    const CustomSynthPreset& getGmCustomPreset(uint8_t program) const { return gmCustomPresets_[program & 0x7F]; }

    const std::vector<OplPatch>& userOplPatches() const { return userOplPatches_; }
    const std::vector<CustomSynthPreset>& userCustomPresets() const { return userCustomPresets_; }

    void addOrUpdateOplPatch(const OplPatch& p);
    void addOrUpdateCustomPreset(const CustomSynthPreset& p);
    std::string makeUniqueCustomName(const std::string& baseName) const;
    std::string makeUniqueOplName(const std::string& baseName) const;
    bool exportCustomSoundFont(const std::string& sf2Path, std::string& errorMsg) const;
    bool savePresetsToDir(const std::string& dirPath) const;
    bool loadPresetsFromDir(const std::string& dirPath);

private:
    std::array<OplPatch, 128> gmOplPatches_{};
    std::array<CustomSynthPreset, 128> gmCustomPresets_{};
    std::vector<OplPatch> userOplPatches_;
    std::vector<CustomSynthPreset> userCustomPresets_;
};

} // namespace studio