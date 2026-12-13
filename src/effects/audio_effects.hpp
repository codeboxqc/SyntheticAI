
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace studio {

struct AudioEffectsParams {
    bool dryBypass = false;

    bool reverbEnabled = false; // Clean studio dry output by default (toggle ON in Audio Settings for smooth room reverb)
    float reverbMix = 0.14f;
    float reverbRoom = 0.55f;
    float reverbDamp = 0.65f;

    bool chorusEnabled = false;
    float chorusMix = 0.25f;
    float chorusRateHz = 1.2f;
    float chorusDepthMs = 4.0f;

    bool delayEnabled = false;
    float delayMix = 0.20f;
    float delayTimeMs = 320.0f;
    float delayFeedback = 0.35f;

    bool eqEnabled = false;
    float eqLowDb = 0.0f;
    float eqMidDb = 0.0f;
    float eqHighDb = 0.0f;

    bool stereoWidenEnabled = false;
    float stereoWidth = 1.25f; // 0 = mono, 1 = normal, 2 = wide

    bool compressorEnabled = false;
    float compThresholdDb = -10.0f;
    float compRatio = 3.0f;

    bool distortionEnabled = false;
    float distortionDrive = 2.0f;

    bool filterEnabled = false;
    float filterCutoffHz = 12000.0f;

    bool normalizeEnabled = true;
    float masterGain = 0.85f;
};

struct AudioTelemetry {
    static constexpr int kWaveSize = 256;
    static constexpr int kBins = 32;
    std::array<float, kWaveSize> waveL{};
    std::array<float, kWaveSize> waveR{};
    std::array<float, kBins> spectrum{};
    float peakL = 0.0f;
    float peakR = 0.0f;
    double callbackUs = 0.0;
    uint64_t totalFrames = 0;
};

class AudioEffectsChain {
public:
    void prepare(double sampleRate);
    void clearBuffers(); // Zeroes reverb/delay/chorus/filter states cleanly on Stop/Panic
    void setParams(const AudioEffectsParams& p); // thread-safe via double-buffered snapshot
    const AudioEffectsParams& currentParams() const { return paramsUi_; }

    // Audio-thread processing (lock-free, zero allocations)
    void processStereo(float* left, float* right, int frames);

    // Safe read for UI visualizer
    AudioTelemetry readTelemetry() const;

private:
    double sampleRate_ = 48000.0;
    AudioEffectsParams paramsUi_{};
    AudioEffectsParams paramsAudio_[2]{};
    std::atomic<int> activeParamIdx_{0};

    // Schroeder/Freeverb-style parallel combs + series allpasses
    static constexpr int kNumCombs = 4;
    static constexpr int kNumAllpass = 2;
    std::vector<float> combBufL_[kNumCombs], combBufR_[kNumCombs];
    int combIdxL_[kNumCombs]{}, combIdxR_[kNumCombs]{};
    float combStoreL_[kNumCombs]{}, combStoreR_[kNumCombs]{};
    std::vector<float> apBufL_[kNumAllpass], apBufR_[kNumAllpass];
    int apIdxL_[kNumAllpass]{}, apIdxR_[kNumAllpass]{};

    // Delay & Chorus circular buffers
    std::vector<float> delayBufL_, delayBufR_;
    int delayIdx_ = 0;
    std::vector<float> chorusBufL_, chorusBufR_;
    int chorusIdx_ = 0;
    double chorusPhase_ = 0.0;

    // 3-band EQ & Master filter state
    float eqLowL_ = 0, eqLowR_ = 0, eqHighL_ = 0, eqHighR_ = 0;
    float lpL_ = 0, lpR_ = 0;
    float compEnv_ = 0.0f;

    // Telemetry double-buffer
    AudioTelemetry telemBuf_[2]{};
    std::atomic<int> telemIdx_{0};
};

} // namespace studio