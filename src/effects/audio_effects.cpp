
#include "effects/audio_effects.hpp"
#include <algorithm>
#include <cmath>

namespace studio {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
inline float dbToLin(float db) { return std::pow(10.0f, db / 20.0f); }
}

void AudioEffectsChain::prepare(double sampleRate) {
    sampleRate_ = sampleRate > 8000.0 ? sampleRate : 48000.0;
    double scale = sampleRate_ / 44100.0;

    static constexpr int kCombSizes[kNumCombs] = {1116, 1188, 1277, 1356};
    static constexpr int kApSizes[kNumAllpass] = {556, 441};

    for (int i = 0; i < kNumCombs; ++i) {
        combBufL_[i].assign(static_cast<size_t>(kCombSizes[i] * scale) + 1, 0.0f);
        combBufR_[i].assign(static_cast<size_t>((kCombSizes[i] + 23) * scale) + 1, 0.0f);
        combIdxL_[i] = combIdxR_[i] = 0;
        combStoreL_[i] = combStoreR_[i] = 0.0f;
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        apBufL_[i].assign(static_cast<size_t>(kApSizes[i] * scale) + 1, 0.0f);
        apBufR_[i].assign(static_cast<size_t>((kApSizes[i] + 19) * scale) + 1, 0.0f);
        apIdxL_[i] = apIdxR_[i] = 0;
    }

    size_t maxDelay = static_cast<size_t>(sampleRate_ * 1.5) + 4;
    delayBufL_.assign(maxDelay, 0.0f);
    delayBufR_.assign(maxDelay, 0.0f);
    delayIdx_ = 0;

    size_t maxChorus = static_cast<size_t>(sampleRate_ * 0.06) + 8;
    chorusBufL_.assign(maxChorus, 0.0f);
    chorusBufR_.assign(maxChorus, 0.0f);
    chorusIdx_ = 0;

    paramsAudio_[0] = paramsUi_;
    paramsAudio_[1] = paramsUi_;
}

void AudioEffectsChain::clearBuffers() {
    for (int i = 0; i < kNumCombs; ++i) {
        std::fill(combBufL_[i].begin(), combBufL_[i].end(), 0.0f);
        std::fill(combBufR_[i].begin(), combBufR_[i].end(), 0.0f);
        combIdxL_[i] = combIdxR_[i] = 0;
        combStoreL_[i] = combStoreR_[i] = 0.0f;
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        std::fill(apBufL_[i].begin(), apBufL_[i].end(), 0.0f);
        std::fill(apBufR_[i].begin(), apBufR_[i].end(), 0.0f);
        apIdxL_[i] = apIdxR_[i] = 0;
    }
    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    delayIdx_ = 0;
    std::fill(chorusBufL_.begin(), chorusBufL_.end(), 0.0f);
    std::fill(chorusBufR_.begin(), chorusBufR_.end(), 0.0f);
    chorusIdx_ = 0;
    eqLowL_ = eqLowR_ = eqHighL_ = eqHighR_ = 0.0f;
    lpL_ = lpR_ = 0.0f;
    compEnv_ = 0.0f;
}

void AudioEffectsChain::setParams(const AudioEffectsParams& p) {
    paramsUi_ = p;
    int next = 1 - activeParamIdx_.load(std::memory_order_acquire);
    paramsAudio_[next] = p;
    activeParamIdx_.store(next, std::memory_order_release);
}

void AudioEffectsChain::processStereo(float* left, float* right, int frames) {
    const auto& p = paramsAudio_[activeParamIdx_.load(std::memory_order_acquire)];
    const float lowGain = dbToLin(p.eqLowDb);
    const float midGain = dbToLin(p.eqMidDb);
    const float highGain = dbToLin(p.eqHighDb);
    const float eqLowAlpha = static_cast<float>(1.0 - std::exp(-kTwoPi * 260.0 / sampleRate_));
    const float eqHighAlpha = static_cast<float>(1.0 - std::exp(-kTwoPi * 3200.0 / sampleRate_));
    const float lpAlpha = static_cast<float>(1.0 - std::exp(-kTwoPi * std::clamp(p.filterCutoffHz, 120.0f, 18000.0f) / sampleRate_));
    const int delaySamples = std::clamp<int>(static_cast<int>(p.delayTimeMs * 0.001 * sampleRate_),
                                             1, static_cast<int>(delayBufL_.size()) - 2);
    const float compThresh = dbToLin(p.compThresholdDb);

    float peakL = 0.0f, peakR = 0.0f;

    for (int i = 0; i < frames; ++i) {
        float l = std::isfinite(left[i]) ? left[i] : 0.0f;
        float r = std::isfinite(right[i]) ? right[i] : 0.0f;

        if (!p.dryBypass) {
            // 1. Distortion
            if (p.distortionEnabled) {
                float d = std::clamp(p.distortionDrive, 1.0f, 12.0f);
                l = std::tanh(l * d) / std::tanh(d);
                r = std::tanh(r * d) / std::tanh(d);
            }

            // 2. 3-Band EQ (crossover split)
            if (p.eqEnabled) {
                eqLowL_  += eqLowAlpha * (l - eqLowL_);
                eqLowR_  += eqLowAlpha * (r - eqLowR_);
                eqHighL_ += eqHighAlpha * (l - eqHighL_);
                eqHighR_ += eqHighAlpha * (r - eqHighR_);
                float midL = eqHighL_ - eqLowL_, highL = l - eqHighL_;
                float midR = eqHighR_ - eqLowR_, highR = r - eqHighR_;
                l = eqLowL_ * lowGain + midL * midGain + highL * highGain;
                r = eqLowR_ * lowGain + midR * midGain + highR * highGain;
            }

            // 3. Master Low-Pass Filter
            if (p.filterEnabled) {
                lpL_ += lpAlpha * (l - lpL_);
                lpR_ += lpAlpha * (r - lpR_);
                l = lpL_; r = lpR_;
            }

            // 4. Stereo Chorus
            if (p.chorusEnabled && !chorusBufL_.empty()) {
                chorusBufL_[chorusIdx_] = l;
                chorusBufR_[chorusIdx_] = r;
                chorusPhase_ += p.chorusRateHz / sampleRate_;
                if (chorusPhase_ >= 1.0) chorusPhase_ -= 1.0;
                double dL = (0.012 + 0.001 * p.chorusDepthMs * (0.5 + 0.5 * std::sin(kTwoPi * chorusPhase_))) * sampleRate_;
                double dR = (0.012 + 0.001 * p.chorusDepthMs * (0.5 + 0.5 * std::cos(kTwoPi * chorusPhase_))) * sampleRate_;
                int sz = static_cast<int>(chorusBufL_.size());
                int rL = (chorusIdx_ - static_cast<int>(dL) + sz) % sz;
                int rR = (chorusIdx_ - static_cast<int>(dR) + sz) % sz;
                l = l * (1.0f - p.chorusMix) + chorusBufL_[rL] * p.chorusMix;
                r = r * (1.0f - p.chorusMix) + chorusBufR_[rR] * p.chorusMix;
                chorusIdx_ = (chorusIdx_ + 1) % sz;
            }

            // 5. Stereo Ping-Pong Delay
            if (p.delayEnabled && !delayBufL_.empty()) {
                int sz = static_cast<int>(delayBufL_.size());
                int rIdx = (delayIdx_ - delaySamples + sz) % sz;
                float dL = delayBufL_[rIdx];
                float dR = delayBufR_[rIdx];
                delayBufL_[delayIdx_] = l + dR * std::clamp(p.delayFeedback, 0.0f, 0.85f);
                delayBufR_[delayIdx_] = r + dL * std::clamp(p.delayFeedback, 0.0f, 0.85f);
                l += dL * p.delayMix;
                r += dR * p.delayMix;
                delayIdx_ = (delayIdx_ + 1) % sz;
            }

            // 6. Clean Freeverb-style Stereo Reverb (gain-compensated so wet tail never clips or distorts)
            if (p.reverbEnabled && !combBufL_[0].empty()) {
                float inMono = (l + r) * 0.14f;
                float revL = 0.0f, revR = 0.0f;
                float fb = std::clamp(0.42f + p.reverbRoom * 0.42f, 0.2f, 0.86f);
                float damp = std::clamp(p.reverbDamp, 0.12f, 0.85f);
                for (int c = 0; c < kNumCombs; ++c) {
                    float oL = combBufL_[c][combIdxL_[c]];
                    if (!std::isfinite(oL)) oL = 0.0f;
                    combStoreL_[c] = oL * (1.0f - damp) + combStoreL_[c] * damp;
                    if (!std::isfinite(combStoreL_[c]) || std::abs(combStoreL_[c]) < 1e-20f) combStoreL_[c] = 0.0f;
                    combBufL_[c][combIdxL_[c]] = std::clamp(inMono + combStoreL_[c] * fb, -2.0f, 2.0f);
                    if (++combIdxL_[c] >= static_cast<int>(combBufL_[c].size())) combIdxL_[c] = 0;
                    revL += oL;

                    float oR = combBufR_[c][combIdxR_[c]];
                    if (!std::isfinite(oR)) oR = 0.0f;
                    combStoreR_[c] = oR * (1.0f - damp) + combStoreR_[c] * damp;
                    if (!std::isfinite(combStoreR_[c]) || std::abs(combStoreR_[c]) < 1e-20f) combStoreR_[c] = 0.0f;
                    combBufR_[c][combIdxR_[c]] = std::clamp(inMono + combStoreR_[c] * fb, -2.0f, 2.0f);
                    if (++combIdxR_[c] >= static_cast<int>(combBufR_[c].size())) combIdxR_[c] = 0;
                    revR += oR;
                }
                revL *= 0.25f; revR *= 0.25f;
                for (int a = 0; a < kNumAllpass; ++a) {
                    float bL = apBufL_[a][apIdxL_[a]];
                    if (!std::isfinite(bL)) bL = 0.0f;
                    float outL = -revL + bL;
                    apBufL_[a][apIdxL_[a]] = std::clamp(revL + bL * 0.5f, -2.0f, 2.0f);
                    revL = outL;
                    if (++apIdxL_[a] >= static_cast<int>(apBufL_[a].size())) apIdxL_[a] = 0;

                    float bR = apBufR_[a][apIdxR_[a]];
                    if (!std::isfinite(bR)) bR = 0.0f;
                    float outR = -revR + bR;
                    apBufR_[a][apIdxR_[a]] = std::clamp(revR + bR * 0.5f, -2.0f, 2.0f);
                    revR = outR;
                    if (++apIdxR_[a] >= static_cast<int>(apBufR_[a].size())) apIdxR_[a] = 0;
                }
                l = l * (1.0f - p.reverbMix * 0.5f) + revL * p.reverbMix;
                r = r * (1.0f - p.reverbMix * 0.5f) + revR * p.reverbMix;
            }

            // 7. Stereo Widener (Mid/Side)
            if (p.stereoWidenEnabled) {
                float mid = 0.5f * (l + r);
                float side = 0.5f * (l - r) * std::clamp(p.stereoWidth, 0.0f, 2.0f);
                l = mid + side;
                r = mid - side;
            }

            // 8. Transparent Smooth Compressor (5ms attack, ~220ms release — zero bass waveshaping distortion!)
            if (p.compressorEnabled) {
                float mag = std::max(std::abs(l), std::abs(r));
                float coef = (mag > compEnv_) ? 0.004f : 0.0001f;
                compEnv_ += coef * (mag - compEnv_);
                if (compEnv_ > compThresh && compEnv_ > 1e-6f) {
                    float over = compEnv_ / compThresh;
                    float gain = std::pow(over, (1.0f / std::max(1.0f, p.compRatio)) - 1.0f);
                    l *= gain; r *= gain;
                }
            }
        }

        // Master Gain & Transparent Soft-Knee Peak Limiter (100% linear below 0.85, zero harmonic fuzz!)
        l *= p.masterGain;
        r *= p.masterGain;
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        auto transparentLimit = [](float x) -> float {
            float ax = std::abs(x);
            if (ax <= 0.85f) return x;
            float excess = (ax - 0.85f) / 0.15f;
            float limited = 0.85f + 0.13f * std::tanh(excess);
            return (x < 0.0f) ? -limited : limited;
        };
        if (p.normalizeEnabled) {
            l = transparentLimit(l);
            r = transparentLimit(r);
        } else {
            l = std::clamp(l, -1.0f, 1.0f);
            r = std::clamp(r, -1.0f, 1.0f);
        }

        left[i] = l;
        right[i] = r;
        peakL = std::max(peakL, std::abs(l));
        peakR = std::max(peakR, std::abs(r));
    }

    // Populate visualizer telemetry (non-blocking double-buffer flip)
    int wIdx = 1 - telemIdx_.load(std::memory_order_acquire);
    auto& t = telemBuf_[wIdx];
    t.peakL = peakL;
    t.peakR = peakR;
    t.totalFrames += static_cast<uint64_t>(frames);
    int nCopy = std::min(frames, AudioTelemetry::kWaveSize);
    for (int i = 0; i < AudioTelemetry::kWaveSize; ++i) {
        int src = (i < nCopy) ? i : (nCopy - 1);
        t.waveL[i] = (nCopy > 0) ? left[src] : 0.0f;
        t.waveR[i] = (nCopy > 0) ? right[src] : 0.0f;
    }
    // Lightweight 32-band logarithmic DFT spectrum — decimated to ~15 Hz so audio callback stays ultra-fast
    const int N = std::min(frames, 64);
    if ((t.totalFrames / std::max(1, frames)) % 4 == 0) {
        for (int b = 0; b < AudioTelemetry::kBins; ++b) {
            double freqRatio = 0.002 * std::pow(1.18, b); // ~90 Hz .. ~16 kHz at 48k
            double re = 0.0, im = 0.0;
            for (int n = 0; n < N; ++n) {
                double s = 0.5 * (left[n] + right[n]) * (0.5 - 0.5 * std::cos(kTwoPi * n / std::max(1, N - 1)));
                double ang = kTwoPi * freqRatio * n;
                re += s * std::cos(ang);
                im -= s * std::sin(ang);
            }
            float mag = static_cast<float>(std::sqrt(re * re + im * im) / std::max(1, N) * 4.5);
            t.spectrum[b] = std::clamp(mag, 0.0f, 1.0f);
        }
    } else {
        t.spectrum = telemBuf_[1 - wIdx].spectrum;
    }
    telemIdx_.store(wIdx, std::memory_order_release);
}

AudioTelemetry AudioEffectsChain::readTelemetry() const {
    return telemBuf_[telemIdx_.load(std::memory_order_acquire)];
}

} // namespace studio