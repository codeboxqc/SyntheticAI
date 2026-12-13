
#include "audio/custom_synth.hpp"
#include <algorithm>
#include <cmath>

namespace studio {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
double polyBlep(double t, double dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
    return 0.0;
}
} // namespace

void CustomSynth::loadBank(const InstrumentBank& bank) {
    for (int i = 0; i < 128; ++i) gmPresets_[i] = bank.getGmCustomPreset(static_cast<uint8_t>(i));
    chVol_.fill(1.0f);
    chPan_.fill(0.0f);
    chSustain_.fill(false);
    chHasOverride_.fill(false);
    chBendRatio_.fill(1.0);
    chModWheel_.fill(0.0f);
}

void CustomSynth::setChannelProgram(uint8_t ch, uint8_t program) {
    chProgram_[ch & 0x0F] = program & 0x7F;
    chHasOverride_[ch & 0x0F] = false;
}
void CustomSynth::setChannelPresetOverride(uint8_t ch, const CustomSynthPreset& preset) {
    ch &= 0x0F;
    chOverride_[ch] = preset;
    chHasOverride_[ch] = true;
    // Live-update any active voices on this channel so slider edits & AI instrument changes morph immediately!
    for (auto& v : voices_) {
        if (v.active && v.channel == ch) {
            v.preset = preset;
        }
    }
}
void CustomSynth::clearChannelOverride(uint8_t ch) { chHasOverride_[ch & 0x0F] = false; }
void CustomSynth::setChannelVolume(uint8_t ch, float vol) { chVol_[ch & 0x0F] = std::clamp(vol, 0.0f, 1.5f); }
void CustomSynth::setChannelPan(uint8_t ch, float pan) { chPan_[ch & 0x0F] = std::clamp(pan, -1.0f, 1.0f); }
void CustomSynth::setChannelModWheel(uint8_t ch, float mod01) { chModWheel_[ch & 0x0F] = std::clamp(mod01, 0.0f, 1.0f); }
void CustomSynth::setChannelPitchBend(uint8_t ch, int16_t bend) {
    chBendRatio_[ch & 0x0F] = std::pow(2.0, (static_cast<double>(bend) / 8192.0) * 2.0 / 12.0);
}
void CustomSynth::setChannelSustain(uint8_t ch, bool down) {
    ch &= 0x0F;
    chSustain_[ch] = down;
    if (!down) {
        for (auto& v : voices_) {
            if (v.active && v.channel == ch && v.sustained) {
                v.sustained = false;
                v.stage = Stage::Release;
            }
        }
    }
}

void CustomSynth::noteOn(uint8_t ch, uint8_t pitch, uint8_t velocity) {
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
    v.velGain = std::pow(static_cast<float>(velocity) / 127.0f, 1.35f);
    v.age = ++ageCounter_;
    v.preset = chHasOverride_[ch] ? chOverride_[ch] : gmPresets_[chProgram_[ch]];
    v.stage = Stage::Attack;
}

void CustomSynth::noteOff(uint8_t ch, uint8_t pitch) {
    ch &= 0x0F;
    for (auto& v : voices_) {
        if (v.active && v.channel == ch && v.pitch == pitch && v.held) {
            v.held = false;
            if (chSustain_[ch]) v.sustained = true;
            else v.stage = Stage::Release;
        }
    }
}

void CustomSynth::allNotesOff() {
    for (auto& v : voices_) {
        if (v.active) { v.held = false; v.sustained = false; v.stage = Stage::Release; }
    }
}

void CustomSynth::allNotesOffChannel(uint8_t ch) {
    ch &= 0x0F;
    for (auto& v : voices_) {
        if (v.active && v.channel == ch) { v.held = false; v.sustained = false; v.stage = Stage::Release; }
    }
}

double CustomSynth::evalOsc(OscWave w, double p, double dt, uint32_t& rng) {
    switch (w) {
        case OscWave::Sine:     return std::sin(kTwoPi * p);
        case OscWave::Triangle: return 1.0 - 4.0 * std::abs(p - 0.5);
        case OscWave::Saw:      return (2.0 * p - 1.0) - polyBlep(p, dt);
        case OscWave::Square: {
            double v = (p < 0.5) ? 1.0 : -1.0;
            return v + polyBlep(p, dt) - polyBlep(std::fmod(p + 0.5, 1.0), dt);
        }
        case OscWave::Pulse: {
            double v = (p < 0.25) ? 1.0 : -1.0;
            return v + polyBlep(p, dt) - polyBlep(std::fmod(p + 0.75, 1.0), dt);
        }
        case OscWave::Noise:
            rng = rng * 1664525u + 1013904223u;
            return static_cast<int32_t>(rng) / 2147483648.0;
    }
    return 0.0;
}

void CustomSynth::renderAdditive(float* outL, float* outR, int frames) {
    const double dt = 1.0 / sampleRate_;
    for (int i = 0; i < frames; ++i) {
        double mixL = 0.0, mixR = 0.0;
        for (auto& v : voices_) {
            if (!v.active) continue;
            const auto& pr = v.preset;

            // Smooth anti-click exponential ADSR envelope (never snaps or leaves tail garbage)
            switch (v.stage) {
                case Stage::Attack:
                    v.env += dt / std::max(0.005f, pr.attackSec);
                    if (v.env >= 1.0) { v.env = 1.0; v.stage = Stage::Decay; }
                    break;
                case Stage::Decay: {
                    double target = std::clamp<double>(pr.sustainLevel, 0.0, 1.0);
                    double tau = std::max(0.02, static_cast<double>(pr.decaySec));
                    double alpha = 1.0 - std::exp(-3.0 * dt / tau);
                    v.env += (target - v.env) * alpha;
                    if (std::abs(v.env - target) < 0.001) {
                        v.env = target;
                        v.stage = (target <= 0.001) ? Stage::Off : Stage::Sustain;
                        if (v.stage == Stage::Off) { v.active = false; continue; }
                    }
                    break;
                }
                case Stage::Sustain:
                    // Gentle natural acoustic string/piano decay while held so held notes sound organic
                    v.env *= (1.0 - dt * 0.25);
                    if (v.env <= 0.0005) { v.env = 0.0; v.stage = Stage::Off; v.active = false; continue; }
                    break;
                case Stage::Release: {
                    double tau = std::max(0.015, static_cast<double>(pr.releaseSec));
                    v.env *= std::exp(-6.5 * dt / tau);
                    if (v.env <= 0.00025) {
                        v.env = 0.0;
                        v.svfLow = 0.0;
                        v.svfBand = 0.0;
                        v.stage = Stage::Off;
                        v.active = false;
                        continue;
                    }
                    break;
                }
                case Stage::Off:
                    v.active = false; continue;
            }

            v.lfoPh += pr.lfoRateHz * dt;
            if (v.lfoPh >= 1.0) v.lfoPh -= 1.0;
            double lfo = std::sin(kTwoPi * v.lfoPh);

            double modDepth = pr.lfoPitchDepth + chModWheel_[v.channel] * 0.45;
            double baseFreq = MusicTheory::midiToFreq(v.pitch) * chBendRatio_[v.channel] *
                              std::pow(2.0, (lfo * modDepth) / 12.0);
            double osc2Freq = baseFreq * std::pow(2.0, (pr.osc2Semitone + pr.osc2DetuneCents / 100.0) / 12.0);

            double d1 = baseFreq * dt;
            double d2 = osc2Freq * dt;
            v.ph1 += d1; if (v.ph1 >= 1.0) v.ph1 -= 1.0;
            v.ph2 += d2; if (v.ph2 >= 1.0) v.ph2 -= 1.0;

            double s1 = evalOsc(pr.osc1Wave, v.ph1, d1, v.rng);
            double s2 = evalOsc(pr.osc2Wave, v.ph2, d2, v.rng);
            double raw = s1 * (1.0 - pr.osc2Mix) + s2 * pr.osc2Mix;

            // Unconditionally stable 2-pole cascaded TPT (Zero-Delay-Feedback) warm analog filter + resonance
            double cutoff = pr.filterCutoffHz * (1.0 + pr.filterEnvAmount * v.env * 1.1 +
                                                 pr.lfoFilterDepth * lfo * 0.25);
            cutoff = std::clamp(cutoff, 80.0, sampleRate_ * 0.40);
            double g = std::tan(3.14159265358979 * cutoff / sampleRate_);
            double G = g / (1.0 + g);
            double resFb = std::clamp<double>(pr.filterResonance, 0.0, 0.88) * 1.75;
            double resIn = std::clamp(raw - resFb * (v.svfLow - v.svfBand), -4.0, 4.0);
            // Stage 1 one-pole TPT
            double v1 = (resIn - v.svfLow) * G;
            double lp1 = v1 + v.svfLow;
            v.svfLow = lp1 + v1;
            // Stage 2 one-pole TPT (clean 12 dB/oct warmth with musical resonance peak)
            double v2 = (lp1 - v.svfBand) * G;
            double lp2 = v2 + v.svfBand;
            v.svfBand = lp2 + v2;
            if (!std::isfinite(v.svfLow) || !std::isfinite(v.svfBand)) {
                v.svfLow = 0.0;
                v.svfBand = 0.0;
                lp2 = 0.0;
            }
            double filtered = (pr.filterMode == FilterMode::LowPass) ? lp2 :
                              (pr.filterMode == FilterMode::BandPass) ? (lp1 - lp2) : (raw - lp1);

            double out = filtered * v.env * v.velGain * pr.gain * chVol_[v.channel] * 0.20;
            if (!std::isfinite(out)) out = 0.0;
            float pan = std::clamp(pr.pan + chPan_[v.channel], -1.0f, 1.0f);
            mixL += out * std::cos((pan + 1.0) * 0.25 * 3.1415926535);
            mixR += out * std::sin((pan + 1.0) * 0.25 * 3.1415926535);
        }
        outL[i] += static_cast<float>(mixL);
        outR[i] += static_cast<float>(mixR);
    }
}

} // namespace studio