#pragma once
#include "instruments/instrument_bank.hpp"
#include <array>
#include <cstdint>

namespace studio {

class CustomSynth {
public:
    static constexpr int kMaxVoices = 32;

    void setSampleRate(double sr) { sampleRate_ = sr > 8000.0 ? sr : 48000.0; }
    void loadBank(const InstrumentBank& bank);
    void setChannelProgram(uint8_t ch, uint8_t program);
    void setChannelPresetOverride(uint8_t ch, const CustomSynthPreset& preset);
    void clearChannelOverride(uint8_t ch);
    void setChannelVolume(uint8_t ch, float vol);
    void setChannelPan(uint8_t ch, float pan);
    void setChannelModWheel(uint8_t ch, float mod01);
    void setChannelPitchBend(uint8_t ch, int16_t bend);
    void setChannelSustain(uint8_t ch, bool down);

    void noteOn(uint8_t ch, uint8_t pitch, uint8_t velocity);
    void noteOff(uint8_t ch, uint8_t pitch);
    void allNotesOff();
    void allNotesOffChannel(uint8_t ch);

    // Renders additive stereo float samples into preallocated L/R buffers (zero allocations)
    void renderAdditive(float* outL, float* outR, int frames);

private:
    enum class Stage : uint8_t { Off = 0, Attack, Decay, Sustain, Release };

    struct Voice {
        bool active = false;
        bool held = false;
        bool sustained = false;
        uint8_t channel = 0;
        uint8_t pitch = 60;
        float velGain = 0.8f;
        uint64_t age = 0;
        CustomSynthPreset preset{};
        Stage stage = Stage::Off;
        double env = 0.0;
        double ph1 = 0.0;
        double ph2 = 0.0;
        double lfoPh = 0.0;
        double svfLow = 0.0;
        double svfBand = 0.0;
        uint32_t rng = 0x9E3779B9u;
    };

    static double evalOsc(OscWave w, double p, double dt, uint32_t& rng);

    double sampleRate_ = 48000.0;
    uint64_t ageCounter_ = 0;

    std::array<CustomSynthPreset, 128> gmPresets_{};
    std::array<uint8_t, 16> chProgram_{};
    std::array<bool, 16> chHasOverride_{};
    std::array<CustomSynthPreset, 16> chOverride_{};
    std::array<float, 16> chVol_{};
    std::array<float, 16> chPan_{};
    std::array<float, 16> chModWheel_{};
    std::array<double, 16> chBendRatio_{};
    std::array<bool, 16> chSustain_{};
    std::array<Voice, kMaxVoices> voices_{};
};

} // namespace studio
