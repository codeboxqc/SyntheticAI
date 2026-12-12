
#include "audio/opl_synth.hpp"
#include <algorithm>
#include <cmath>

namespace studio {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
}

void OplSynth::loadBank(const InstrumentBank& bank) {
    for (int i = 0; i < 128; ++i) gmPatches_[i] = bank.getGmOplPatch(static_cast<uint8_t>(i));
    chVol_.fill(1.0f);
    chPan_.fill(0.0f);
    chSustain_.fill(false);
    chHasOverride_.fill(false);
    chBendRatio_.fill(1.0);
}

void OplSynth::setChannelProgram(uint8_t ch, uint8_t program) {
    chProgram_[ch & 0x0F] = program & 0x7F;
    chHasOverride_[ch & 0x0F] = false;
}
void OplSynth::setChannelPatchOverride(uint8_t ch, const OplPatch& patch) {
    chOverride_[ch & 0x0F] = patch;
    chHasOverride_[ch & 0x0F] = true;
}
void OplSynth::clearChannelOverride(uint8_t ch) { chHasOverride_[ch & 0x0F] = false; }
void OplSynth::setChannelVolume(uint8_t ch, float vol) { chVol_[ch & 0x0F] = std::clamp(vol, 0.0f, 1.5f); }
void OplSynth::setChannelPan(uint8_t ch, float pan) { chPan_[ch & 0x0F] = std::clamp(pan, -1.0f, 1.0f); }
void OplSynth::setChannelPitchBend(uint8_t ch, int16_t bend) {
    double semis = (static_cast<double>(bend) / 8192.0) * 2.0;
    chBendRatio_[ch & 0x0F] = std::pow(2.0, semis / 12.0);
}
void OplSynth::setChannelSustain(uint8_t ch, bool down) {
    ch &= 0x0F;
    chSustain_[ch] = down;
    if (!down) {
        for (auto& v : voices_) {
            if (v.active && v.channel == ch && v.sustained) {
                v.sustained = false;
                v.mod.stage = EnvStage::Release;
                v.car.stage = EnvStage::Release;
            }
        }
    }
}

void OplSynth::noteOn(uint8_t ch, uint8_t pitch, uint8_t velocity) {
    ch &= 0x0F;
    if (velocity == 0) { noteOff(ch, pitch); return; }

    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < kMaxVoices; ++i) {
        if (!voices_[i].active) { slot = i; break; }
        if (voices_[i].age < oldest) { oldest = voices_[i].age; slot = i; }
    }
    auto& v = voices_[slot];
    v = Voice{};
    v.active = true;
    v.held = true;
    v.channel = ch;
    v.pitch = pitch;
    v.velGain = std::pow(static_cast<float>(velocity) / 127.0f, 1.4f);
    v.age = ++voiceCounter_;
    v.isDrum = (ch == 9);
    if (v.isDrum) {
        // Synthesize authentic OPL percussion based on GM Drum map
        v.patch.name = "OPL Drum";
        v.patch.feedback = 7;
        v.patch.mod = {1, 8, 15, 11, 14, 10, 6, 0, false, false, false, false};
        v.patch.car = {1, 0, 15, 10, 14, 10, 0, 0, false, false, false, false};
        v.car.env = 1.0;
        v.car.stage = EnvStage::Decay;
        v.mod.stage = EnvStage::Off;
        return;
    } else {
        v.patch = chHasOverride_[ch] ? chOverride_[ch] : gmPatches_[chProgram_[ch]];
    }
    v.mod.stage = EnvStage::Attack;
    v.car.stage = EnvStage::Attack;
}

void OplSynth::noteOff(uint8_t ch, uint8_t pitch) {
    ch &= 0x0F;
    for (auto& v : voices_) {
        if (v.active && v.channel == ch && v.pitch == pitch && v.held) {
            v.held = false;
            if (chSustain_[ch]) {
                v.sustained = true;
            } else {
                v.mod.stage = EnvStage::Release;
                v.car.stage = EnvStage::Release;
            }
        }
    }
}

void OplSynth::allNotesOff() {
    for (auto& v : voices_) {
        if (v.active) {
            v.held = false;
            v.sustained = false;
            v.mod.stage = EnvStage::Release;
            v.car.stage = EnvStage::Release;
        }
    }
}

void OplSynth::allNotesOffChannel(uint8_t ch) {
    ch &= 0x0F;
    for (auto& v : voices_) {
        if (v.active && v.channel == ch) {
            v.held = false;
            v.sustained = false;
            v.mod.stage = EnvStage::Release;
            v.car.stage = EnvStage::Release;
        }
    }
}

double OplSynth::multFactor(uint8_t m) {
    static constexpr double kTable[16] = {0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15};
    return kTable[m & 0x0F];
}

double OplSynth::evalOplWave(uint8_t wf, double p) {
    p = p - std::floor(p);
    switch (wf & 0x07) {
        case 0: return std::sin(kTwoPi * p);                                       // Sine
        case 1: return (p < 0.5) ? std::sin(kTwoPi * p) : 0.0;                     // Half-sine
        case 2: return std::abs(std::sin(kTwoPi * p));                             // Abs-sine
        case 3: return (p < 0.25 || (p >= 0.5 && p < 0.75)) ? std::abs(std::sin(kTwoPi * p)) : 0.0; // Pulse-sine
        case 4: return (p < 0.5) ? std::sin(kTwoPi * p * 2.0) : 0.0;               // Even-sine
        case 5: return (p < 0.5) ? std::abs(std::sin(kTwoPi * p * 2.0)) : 0.0;     // Abs even-sine
        case 6: return (p < 0.5) ? 1.0 : -1.0;                                     // Square
        default: return (p < 0.5) ? (1.0 - 4.0 * p) : (-1.0 + 4.0 * (p - 0.5));    // Derived saw/tri
    }
}

void OplSynth::stepOperatorEnv(OpState& st, const OplOperator& op, double dt) {
    double arRate = (op.ar == 0) ? 0.0 : std::pow(2.0, (op.ar - 4.0) * 0.65);
    double drRate = (op.dr == 0) ? 0.0 : std::pow(2.0, (op.dr - 6.0) * 0.55);
    double rrRate = (op.rr == 0) ? 0.5 : std::pow(2.0, (op.rr - 5.0) * 0.55);
    double slLevel = std::pow(10.0, -(static_cast<double>(op.sl) * 3.0) / 20.0);

    switch (st.stage) {
        case EnvStage::Attack:
            st.env += arRate * dt;
            if (st.env >= 1.0) { st.env = 1.0; st.stage = EnvStage::Decay; }
            break;
        case EnvStage::Decay:
            st.env -= drRate * dt * std::max(0.08, st.env);
            if (st.env <= slLevel) {
                st.env = slLevel;
                st.stage = op.egt ? EnvStage::Sustain : EnvStage::Release;
            }
            break;
        case EnvStage::Sustain:
            st.env = slLevel;
            break;
        case EnvStage::Release:
            st.env -= rrRate * dt * std::max(0.05, st.env);
            if (st.env <= 0.0005) { st.env = 0.0; st.stage = EnvStage::Off; }
            break;
        case EnvStage::Off:
            st.env = 0.0;
            break;
    }
}

void OplSynth::renderAdditive(float* outL, float* outR, int frames) {
    const double dt = 1.0 / sampleRate_;
    for (int i = 0; i < frames; ++i) {
        lfoPhase_ += 5.5 * dt;
        if (lfoPhase_ >= 1.0) lfoPhase_ -= 1.0;
        double vibLfo = std::sin(kTwoPi * lfoPhase_) * 0.008;
        double amLfo  = 1.0 - (0.5 + 0.5 * std::sin(kTwoPi * lfoPhase_ * 0.65)) * 0.14;

        double mixL = 0.0, mixR = 0.0;
        for (auto& v : voices_) {
            if (!v.active) continue;
            if (!v.isDrum) {
                stepOperatorEnv(v.mod, v.patch.mod, dt);
                stepOperatorEnv(v.car, v.patch.car, dt);
                if (v.car.stage == EnvStage::Off && (!v.patch.additive || v.mod.stage == EnvStage::Off)) {
                    v.active = false;
                    continue;
                }
            }

            double sample = 0.0;
            if (v.isDrum) {
                // Crisp, tight percussion (zero lingering white-noise garbage!)
                v.car.env *= std::exp(-dt * ((v.pitch == 42 || v.pitch == 44) ? 28.0 : 12.0));
                if (v.car.env <= 0.001) { v.active = false; continue; }
                v.noiseState = v.noiseState * 1664525u + 1013904223u;
                double noise = (static_cast<int32_t>(v.noiseState) / 2147483648.0);
                if (v.pitch == 35 || v.pitch == 36) {
                    double kickFreq = 46.0 + 110.0 * v.car.env * v.car.env;
                    v.car.phase += kickFreq * dt;
                    if (v.car.phase >= 1.0) v.car.phase -= 1.0;
                    sample = std::sin(kTwoPi * v.car.phase) * v.car.env * 1.1;
                } else if (v.pitch == 38 || v.pitch == 40) {
                    v.car.phase += 185.0 * dt;
                    if (v.car.phase >= 1.0) v.car.phase -= 1.0;
                    sample = (std::sin(kTwoPi * v.car.phase) * 0.45 + noise * 0.45) * v.car.env;
                } else if (v.pitch == 42 || v.pitch == 44 || v.pitch == 46 || v.pitch == 51) {
                    sample = noise * v.car.env * 0.28;
                } else {
                    double tomFreq = 80.0 + (v.pitch % 12) * 18.0;
                    v.car.phase += tomFreq * dt;
                    if (v.car.phase >= 1.0) v.car.phase -= 1.0;
                    sample = (std::sin(kTwoPi * v.car.phase) * 0.65 + noise * 0.12) * v.car.env;
                }
            } else {
                int effPitch = std::clamp<int>(v.pitch + v.patch.transpose, 12, 118);
                double baseFreq = MusicTheory::midiToFreq(static_cast<uint8_t>(effPitch)) * chBendRatio_[v.channel];
                double modFreq = baseFreq * multFactor(v.patch.mod.mult) * (v.patch.mod.vib ? (1.0 + vibLfo) : 1.0);
                double carFreq = baseFreq * multFactor(v.patch.car.mult) * (v.patch.car.vib ? (1.0 + vibLfo) : 1.0);

                v.mod.phase += modFreq * dt;
                if (v.mod.phase >= 1.0) v.mod.phase -= std::floor(v.mod.phase);
                v.car.phase += carFreq * dt;
                if (v.car.phase >= 1.0) v.car.phase -= std::floor(v.car.phase);

                double modAtten = std::pow(10.0, -(v.patch.mod.tl * 0.75) / 20.0);
                double carAtten = std::pow(10.0, -(v.patch.car.tl * 0.75) / 20.0);
                double fbGain = (v.patch.feedback == 0) ? 0.0 : std::pow(2.0, v.patch.feedback - 8.0) * 1.8;
                double fbTerm = (v.mod.prev1 + v.mod.prev2) * 0.5 * fbGain;

                double modOut = evalOplWave(v.patch.mod.waveform, v.mod.phase + fbTerm) *
                                v.mod.env * modAtten * (v.patch.mod.am ? amLfo : 1.0);
                v.mod.prev2 = v.mod.prev1;
                v.mod.prev1 = modOut;

                if (v.patch.additive) {
                    double carOut = evalOplWave(v.patch.car.waveform, v.car.phase) *
                                    v.car.env * carAtten * (v.patch.car.am ? amLfo : 1.0);
                    sample = (modOut + carOut) * 0.5;
                } else {
                    sample = evalOplWave(v.patch.car.waveform, v.car.phase + modOut * 1.15) *
                             v.car.env * carAtten * (v.patch.car.am ? amLfo : 1.0);
                }
            }

            double gain = sample * v.velGain * chVol_[v.channel] * 0.26;
            float pan = chPan_[v.channel];
            double gL = std::cos((pan + 1.0) * 0.25 * 3.1415926535);
            double gR = std::sin((pan + 1.0) * 0.25 * 3.1415926535);
            mixL += gain * gL;
            mixR += gain * gR;
        }
        outL[i] += static_cast<float>(mixL);
        outR[i] += static_cast<float>(mixR);
    }
}

} // namespace studio