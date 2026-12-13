#pragma once
#include "audio/custom_synth.hpp"
#include "audio/lockfree_ring.hpp"
#include "audio/opl_synth.hpp"
#include "effects/audio_effects.hpp"
#include "instruments/instrument_bank.hpp"
#include "midi/midi_sequencer.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#ifdef STUDIO_HAS_FLUIDSYNTH
#include <fluidsynth.h>
#endif

namespace studio {

// Strictly trivially-copyable POD command (zero heap allocation on NoteOn/NoteOff or inside audio callback!)
struct AudioCommand {
    enum class Kind : uint8_t {
        NoteOn, NoteOff, ProgramChange, ControlChange, PitchBend,
        AllNotesOff, ChannelAllNotesOff, Panic,
        SetOplOverride, SetCustomOverride, ClearOverride
    };
    Kind kind = Kind::NoteOn;
    SynthEngineType engine = SynthEngineType::FluidSynth;
    uint8_t channel = 0;
    uint8_t d1 = 0;
    uint8_t d2 = 0;
    int16_t bend = 0;
};
static_assert(std::is_trivially_copyable_v<AudioCommand>, "AudioCommand must be trivially copyable for lock-free audio queue");

struct AudioOutputDeviceInfo {
    SDL_AudioDeviceID id = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    std::string name;
};

struct Sf2PresetInfo {
    int bank = 0;
    int program = 0;
    std::string name;
};

struct SoundFontFileInfo {
    std::string name;
    std::string path;
    uint64_t sizeBytes = 0;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    bool initialize(int sampleRate = 48000, int bufferFrames = 512,
                    SDL_AudioDeviceID deviceId = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    void shutdown();
    bool reconfigure(int sampleRate, int bufferFrames,
                     SDL_AudioDeviceID deviceId = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);

    std::vector<AudioOutputDeviceInfo> listPlaybackDevices() const;
    std::string activeAudioDriver() const;
    std::string activeDeviceName() const { return activeDeviceName_; }
    SDL_AudioDeviceID activeDeviceId() const { return activeDeviceId_; }
    bool isStreamOpen() const { return stream_ != nullptr; }
    std::string lastError() const { return lastError_; }

    bool loadSoundFont(const std::string& sf2Path, std::string& errorMsg);
    bool hasSoundFont() const { return soundFontLoaded_.load(std::memory_order_acquire); }
    const std::string& soundFontPath() const { return soundFontPath_; }
    static std::vector<SoundFontFileInfo> scanSoundFonts(const std::vector<std::string>& searchDirs);
    std::vector<Sf2PresetInfo> listLoadedSoundFontPresets() const;

    // Real-time safe UI commands (zero heap allocation)
    void sendNoteOn(SynthEngineType engine, uint8_t ch, uint8_t pitch, uint8_t velocity);
    void sendNoteOff(SynthEngineType engine, uint8_t ch, uint8_t pitch);
    void sendProgramChange(SynthEngineType engine, uint8_t ch, uint8_t program);
    void sendControlChange(SynthEngineType engine, uint8_t ch, uint8_t cc, uint8_t val);
    void sendPitchBend(SynthEngineType engine, uint8_t ch, int16_t bend);
    void sendAllNotesOff();
    void sendChannelNotesOff(SynthEngineType engine, uint8_t ch);
    void sendPanic();
    void clearChannelOverride(uint8_t ch);
    void previewOplPatch(uint8_t ch, const OplPatch& patch);
    void previewCustomPreset(uint8_t ch, const CustomSynthPreset& preset);

    void setMetronome(bool enabled, double bpm) {
        metronomeEnabled_.store(enabled, std::memory_order_release);
        metronomeBpm_.store(std::clamp(bpm, 30.0, 280.0), std::memory_order_release);
    }
    bool metronomeEnabled() const { return metronomeEnabled_.load(std::memory_order_acquire); }

    // Offline WAV rendering (runs on worker/caller thread without disturbing live stream)
    bool renderSongToWav(const MidiSong& song, const std::string& wavPath, std::string& errorMsg);

    // Lock-free MIDI-OUT event mirror (drained on main thread to external hardware MIDI OUT)
    void setMidiOutMirrorEnabled(bool en) { mirrorMidiOut_.store(en, std::memory_order_release); }
    bool popMidiOutMirror(AudioCommand& out) { return midiOutMirrorQueue_.pop(out); }

    InstrumentBank& instruments() { return bank_; }
    const InstrumentBank& instruments() const { return bank_; }
    MidiSequencer& sequencer() { return sequencer_; }
    AudioEffectsChain& effects() { return effects_; }
    AudioTelemetry telemetry() const;

    int sampleRate() const { return sampleRate_; }
    int bufferFrames() const { return bufferFrames_; }
    double lastCallbackUs() const { return lastCallbackUs_.load(std::memory_order_relaxed); }
    uint64_t callbackCount() const { return callbackCount_.load(std::memory_order_relaxed); }

private:
    static void SDLCALL sdlAudioCallback(void* userdata, SDL_AudioStream* stream,
                                         int additionalAmount, int totalAmount);
    void processAudioBlock(int frames);
    void dispatchEvent(SynthEngineType eng, uint8_t ch, ScheduledEvent::Type type,
                       uint8_t d1, uint8_t d2, int16_t bend);
    void renderMetronome(float* L, float* R, int frames);

    SDL_AudioStream* stream_ = nullptr;
    SDL_AudioDeviceID activeDeviceId_ = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    std::string activeDeviceName_ = "System Default";
    std::string lastError_;
    std::atomic<bool> audioActive_{false};
    int sampleRate_ = 48000;
    int bufferFrames_ = 512;

    InstrumentBank bank_;
    OplSynth opl_;
    CustomSynth custom_;
    MidiSequencer sequencer_;
    AudioEffectsChain effects_;
    SpscQueue<AudioCommand, 512> cmdQueue_;
    SpscQueue<AudioCommand, 512> midiOutMirrorQueue_;
    std::atomic<bool> mirrorMidiOut_{false};

    // Separate staging buffers for non-POD preset overrides (applied reliably via atomic dirty masks)
    std::mutex overrideMtx_;
    std::array<OplPatch, 16> pendingOplOverrides_{};
    std::array<CustomSynthPreset, 16> pendingCustomOverrides_{};
    std::atomic<uint16_t> pendingOplDirtyMask_{0};
    std::atomic<uint16_t> pendingCustomDirtyMask_{0};

    // Preallocated scratch buffers (zero allocation inside audio callback)
    std::vector<float> bufL_, bufR_, fluidL_, fluidR_, interleaved_;

    std::atomic<bool> metronomeEnabled_{false};
    std::atomic<double> metronomeBpm_{120.0};
    double metroPhaseSamples_ = 0.0;
    int metroBeatIndex_ = 0;
    int metroClickRemain_ = 0;

    std::atomic<double> lastCallbackUs_{0.0};
    std::atomic<uint64_t> callbackCount_{0};

    std::atomic<bool> soundFontLoaded_{false};
    std::string soundFontPath_;
    mutable std::mutex fluidMtx_;
#ifdef STUDIO_HAS_FLUIDSYNTH
    fluid_settings_t* fluidSettings_ = nullptr;
    fluid_synth_t* fluidSynth_ = nullptr;
    int fluidSfId_ = -1;
#endif
};

} // namespace studio
