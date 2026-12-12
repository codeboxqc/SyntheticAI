
#pragma once
#include "instruments/instrument_bank.hpp"
#include <array>
#include <cstdint>

namespace studio {

class OplSynth {
public:
    static constexpr int kMaxVoices = 24;

    void setSampleRate(double sr) { sampleRate_ = sr > 8000.0 ? sr : 48000.0; }
    void loadBank(const InstrumentBank& bank);
    void setChannelProgram(uint8_t ch, uint8_t program);
    void setChannelPatchOverride(uint8_t ch, const OplPatch& patch);
    void clearChannelOverride(uint8_t ch);
    void setChannelVolume(uint8_t ch, float vol);
    void setChannelPan(uint8_t ch, float pan);
    void setChannelSustain(uint8_t ch, bool down);
    void setChannelPitchBend(uint8_t ch, int16_t bend);

    void noteOn(uint8_t ch, uint8_t pitch, uint8_t velocity);
    void noteOff(uint8_t ch, uint8_t pitch);
    void allNotesOff();
    void allNotesOffChannel(uint8_t ch);

    // Renders additive stereo float samples into preallocated L/R buffers (zero allocations)
    void renderAdditive(float* outL, float* outR, int frames);

private:
    enum class EnvStage : uint8_t { Off = 0, Attack, Decay, Sustain, Release };

    struct OpState {
        double phase = 0.0;
        double env = 0.0;
        EnvStage stage = EnvStage::Off;
        double prev1 = 0.0;
        double prev2 = 0.0;
    };

    struct Voice {
        bool active = false;
        bool held = false;
        bool sustained = false;
        bool isDrum = false;
        uint8_t channel = 0;
        uint8_t pitch = 60;
        float velGain = 0.8f;
        uint64_t age = 0;
        OplPatch patch{};
        OpState mod{};
        OpState car{};
        uint32_t noiseState = 0x12345678u;
    };

    static double evalOplWave(uint8_t wf, double phase01);
    static double multFactor(uint8_t m);
    void stepOperatorEnv(OpState& st, const OplOperator& op, double dt);

    double sampleRate_ = 48000.0;
    double lfoPhase_ = 0.0;
    uint64_t voiceCounter_ = 0;

    std::array<OplPatch, 128> gmPatches_{};
    std::array<uint8_t, 16> chProgram_{};
    std::array<bool, 16> chHasOverride_{};
    std::array<OplPatch, 16> chOverride_{};
    std::array<float, 16> chVol_{};
    std::array<float, 16> chPan_{};
    std::array<bool, 16> chSustain_{};
    std::array<double, 16> chBendRatio_{};
    std::array<Voice, kMaxVoices> voices_{};
};

} // namespace studio