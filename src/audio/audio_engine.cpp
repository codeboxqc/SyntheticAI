
#include "audio/audio_engine.hpp"
#include "midi/midi_file.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace studio {

AudioEngine::AudioEngine() = default;
AudioEngine::~AudioEngine() { shutdown(); }

bool AudioEngine::initialize(int sampleRate, int bufferFrames, SDL_AudioDeviceID deviceId) {
    shutdown();
    sampleRate_ = std::clamp(sampleRate, 22050, 96000);
    bufferFrames_ = std::clamp(bufferFrames, 128, 2048);
    activeDeviceId_ = deviceId;
    lastError_.clear();

    opl_.setSampleRate(sampleRate_);
    opl_.loadBank(bank_);
    custom_.setSampleRate(sampleRate_);
    custom_.loadBank(bank_);
    effects_.prepare(sampleRate_);

    const size_t maxChunk = static_cast<size_t>(std::max(bufferFrames_, 2048));
    bufL_.assign(maxChunk, 0.0f);
    bufR_.assign(maxChunk, 0.0f);
    fluidL_.assign(maxChunk, 0.0f);
    fluidR_.assign(maxChunk, 0.0f);
    interleaved_.assign(maxChunk * 2, 0.0f);

#ifdef STUDIO_HAS_FLUIDSYNTH
    fluidSettings_ = new_fluid_settings();
    fluid_settings_setnum(fluidSettings_, "synth.sample-rate", static_cast<double>(sampleRate_));
    fluid_settings_setint(fluidSettings_, "synth.polyphony", 128);
    fluid_settings_setnum(fluidSettings_, "synth.gain", 0.55);
    fluidSynth_ = new_fluid_synth(fluidSettings_);
#endif

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    spec.freq = sampleRate_;

    audioActive_.store(true, std::memory_order_release);
    stream_ = SDL_OpenAudioDeviceStream(deviceId, &spec,
                                        &AudioEngine::sdlAudioCallback, this);
    if (!stream_ && deviceId != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        activeDeviceId_ = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                            &AudioEngine::sdlAudioCallback, this);
    }
    if (!stream_) {
        audioActive_.store(false, std::memory_order_release);
        lastError_ = SDL_GetError() ? std::string(SDL_GetError()) : "SDL_OpenAudioDeviceStream failed";
        activeDeviceName_ = "Unavailable";
        return false;
    }
    if (activeDeviceId_ == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        activeDeviceName_ = "System Default";
    } else {
        const char* dn = SDL_GetAudioDeviceName(activeDeviceId_);
        activeDeviceName_ = dn ? dn : "Selected Audio Device";
    }
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

void AudioEngine::shutdown() {
    audioActive_.store(false, std::memory_order_release);
    if (stream_) {
        SDL_PauseAudioStreamDevice(stream_);
        SDL_SetAudioStreamGetCallback(stream_, nullptr, nullptr);
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> flk(fluidMtx_);
#ifdef STUDIO_HAS_FLUIDSYNTH
        if (fluidSynth_) { delete_fluid_synth(fluidSynth_); fluidSynth_ = nullptr; }
        if (fluidSettings_) { delete_fluid_settings(fluidSettings_); fluidSettings_ = nullptr; }
        fluidSfId_ = -1;
#endif
        soundFontLoaded_.store(false, std::memory_order_release);
    }
}

bool AudioEngine::reconfigure(int sampleRate, int bufferFrames, SDL_AudioDeviceID deviceId) {
    std::string oldSf = soundFontPath_;
    bool ok = initialize(sampleRate, bufferFrames, deviceId);
    if (ok && !oldSf.empty()) {
        std::string err;
        loadSoundFont(oldSf, err);
    }
    return ok;
}

std::vector<AudioOutputDeviceInfo> AudioEngine::listPlaybackDevices() const {
    std::vector<AudioOutputDeviceInfo> list;
    list.push_back({SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, "System Default"});
    int count = 0;
    if (SDL_AudioDeviceID* devs = SDL_GetAudioPlaybackDevices(&count)) {
        for (int i = 0; i < count; ++i) {
            const char* n = SDL_GetAudioDeviceName(devs[i]);
            list.push_back({devs[i], n ? std::string(n) : ("Device #" + std::to_string(devs[i]))});
        }
        SDL_free(devs);
    }
    return list;
}

std::string AudioEngine::activeAudioDriver() const {
    const char* drv = SDL_GetCurrentAudioDriver();
    return drv ? std::string(drv) : "none";
}

bool AudioEngine::loadSoundFont(const std::string& sf2Path, std::string& errorMsg) {
    if (!std::filesystem::exists(sf2Path)) {
        errorMsg = "SoundFont file not found: " + sf2Path;
        return false;
    }
#ifdef STUDIO_HAS_FLUIDSYNTH
    std::lock_guard<std::mutex> flk(fluidMtx_);
    if (!fluidSynth_) { errorMsg = "FluidSynth not initialized."; return false; }
    if (fluidSfId_ >= 0) {
        fluid_synth_all_notes_off(fluidSynth_, -1);
        fluid_synth_sfunload(fluidSynth_, fluidSfId_, 0);
        fluidSfId_ = -1;
        soundFontLoaded_.store(false, std::memory_order_release);
    }
    int id = fluid_synth_sfload(fluidSynth_, sf2Path.c_str(), 1);
    if (id == FLUID_FAILED) {
        errorMsg = "FluidSynth failed to load SoundFont: " + sf2Path;
        return false;
    }
    fluidSfId_ = id;
    soundFontPath_ = sf2Path;
    soundFontLoaded_.store(true, std::memory_order_release);
    return true;
#else
    errorMsg = "Compiled without FluidSynth; using built-in CustomSynth & OPL3 engines.";
    soundFontPath_ = sf2Path;
    return false;
#endif
}

std::vector<SoundFontFileInfo> AudioEngine::scanSoundFonts(const std::vector<std::string>& searchDirs) {
    namespace fs = std::filesystem;
    std::vector<SoundFontFileInfo> out;
    std::vector<std::string> seenCanon;
    std::error_code ec;
    for (const auto& dir : searchDirs) {
        if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".sf2" && ext != ".sf3") continue;
            fs::path canon = fs::weakly_canonical(entry.path(), ec);
            std::string key = ec ? entry.path().string() : canon.string();
            if (std::find(seenCanon.begin(), seenCanon.end(), key) != seenCanon.end()) continue;
            seenCanon.push_back(key);
            out.push_back({entry.path().filename().string(), key, entry.file_size(ec)});
        }
    }
    std::sort(out.begin(), out.end(), [](const SoundFontFileInfo& a, const SoundFontFileInfo& b) {
        return a.name < b.name;
    });
    return out;
}

std::vector<Sf2PresetInfo> AudioEngine::listLoadedSoundFontPresets() const {
    std::vector<Sf2PresetInfo> presets;
#ifdef STUDIO_HAS_FLUIDSYNTH
    std::lock_guard<std::mutex> flk(fluidMtx_);
    if (!fluidSynth_ || fluidSfId_ < 0) return presets;
    fluid_sfont_t* sf = fluid_synth_get_sfont_by_id(fluidSynth_, fluidSfId_);
    if (!sf) return presets;
    fluid_sfont_iteration_start(sf);
    while (fluid_preset_t* pr = fluid_sfont_iteration_next(sf)) {
        const char* nm = fluid_preset_get_name(pr);
        presets.push_back({fluid_preset_get_banknum(pr), fluid_preset_get_num(pr), nm ? nm : "Preset"});
    }
    std::sort(presets.begin(), presets.end(), [](const Sf2PresetInfo& a, const Sf2PresetInfo& b) {
        if (a.bank != b.bank) return a.bank < b.bank;
        return a.program < b.program;
    });
#endif
    return presets;
}

void AudioEngine::sendNoteOn(SynthEngineType engine, uint8_t ch, uint8_t pitch, uint8_t velocity) {
    AudioCommand c; c.kind = AudioCommand::Kind::NoteOn; c.engine = engine;
    c.channel = ch; c.d1 = pitch; c.d2 = velocity;
    cmdQueue_.push(c);
}
void AudioEngine::sendNoteOff(SynthEngineType engine, uint8_t ch, uint8_t pitch) {
    AudioCommand c; c.kind = AudioCommand::Kind::NoteOff; c.engine = engine;
    c.channel = ch; c.d1 = pitch;
    cmdQueue_.push(c);
}
void AudioEngine::sendProgramChange(SynthEngineType engine, uint8_t ch, uint8_t program) {
    AudioCommand c; c.kind = AudioCommand::Kind::ProgramChange; c.engine = engine;
    c.channel = ch; c.d1 = program;
    cmdQueue_.push(c);
}
void AudioEngine::sendControlChange(SynthEngineType engine, uint8_t ch, uint8_t cc, uint8_t val) {
    AudioCommand c; c.kind = AudioCommand::Kind::ControlChange; c.engine = engine;
    c.channel = ch; c.d1 = cc; c.d2 = val;
    cmdQueue_.push(c);
}
void AudioEngine::sendPitchBend(SynthEngineType engine, uint8_t ch, int16_t bend) {
    AudioCommand c; c.kind = AudioCommand::Kind::PitchBend; c.engine = engine;
    c.channel = ch; c.bend = bend;
    cmdQueue_.push(c);
}
void AudioEngine::sendAllNotesOff() {
    AudioCommand c; c.kind = AudioCommand::Kind::AllNotesOff;
    cmdQueue_.push(c);
}
void AudioEngine::sendChannelNotesOff(SynthEngineType engine, uint8_t ch) {
    AudioCommand c; c.kind = AudioCommand::Kind::ChannelAllNotesOff;
    c.engine = engine; c.channel = ch & 0x0F;
    cmdQueue_.push(c);
}
void AudioEngine::sendPanic() {
    AudioCommand c; c.kind = AudioCommand::Kind::Panic;
    cmdQueue_.push(c);
}
void AudioEngine::clearChannelOverride(uint8_t ch) {
    pendingOplDirtyMask_.fetch_and(static_cast<uint16_t>(~(1u << (ch & 0x0F))), std::memory_order_acq_rel);
    pendingCustomDirtyMask_.fetch_and(static_cast<uint16_t>(~(1u << (ch & 0x0F))), std::memory_order_acq_rel);
    AudioCommand c; c.kind = AudioCommand::Kind::ClearOverride;
    c.channel = ch & 0x0F;
    cmdQueue_.push(c);
}
void AudioEngine::previewOplPatch(uint8_t ch, const OplPatch& patch) {
    {
        std::lock_guard<std::mutex> lk(overrideMtx_);
        pendingOplOverrides_[ch & 0x0F] = patch;
    }
    pendingOplDirtyMask_.fetch_or(static_cast<uint16_t>(1u << (ch & 0x0F)), std::memory_order_release);
    AudioCommand c; c.kind = AudioCommand::Kind::SetOplOverride;
    c.engine = SynthEngineType::AdLibOPL; c.channel = ch & 0x0F;
    cmdQueue_.push(c);
}
void AudioEngine::previewCustomPreset(uint8_t ch, const CustomSynthPreset& preset) {
    {
        std::lock_guard<std::mutex> lk(overrideMtx_);
        pendingCustomOverrides_[ch & 0x0F] = preset;
    }
    pendingCustomDirtyMask_.fetch_or(static_cast<uint16_t>(1u << (ch & 0x0F)), std::memory_order_release);
    AudioCommand c; c.kind = AudioCommand::Kind::SetCustomOverride;
    c.engine = SynthEngineType::CustomSynth; c.channel = ch & 0x0F;
    cmdQueue_.push(c);
}

void AudioEngine::dispatchEvent(SynthEngineType eng, uint8_t ch, ScheduledEvent::Type type,
                                uint8_t d1, uint8_t d2, int16_t bend) {
    // If FluidSynth requested but no SF2 is loaded, transparently route to CustomSynth (or OPL for drums)
    if (eng == SynthEngineType::FluidSynth && !soundFontLoaded_.load(std::memory_order_acquire)) {
        eng = (ch == 9) ? SynthEngineType::AdLibOPL : SynthEngineType::CustomSynth;
    }

    if (eng == SynthEngineType::FluidSynth) {
#ifdef STUDIO_HAS_FLUIDSYNTH
        std::unique_lock<std::mutex> flk(fluidMtx_, std::try_to_lock);
        if (flk.owns_lock() && fluidSynth_) {
            switch (type) {
                case ScheduledEvent::Type::NoteOn:        fluid_synth_noteon(fluidSynth_, ch, d1, d2); break;
                case ScheduledEvent::Type::NoteOff:       fluid_synth_noteoff(fluidSynth_, ch, d1); break;
                case ScheduledEvent::Type::Program:       fluid_synth_program_change(fluidSynth_, ch, d1); break;
                case ScheduledEvent::Type::ControlChange: fluid_synth_cc(fluidSynth_, ch, d1, d2); break;
                case ScheduledEvent::Type::PitchBend:     fluid_synth_pitch_bend(fluidSynth_, ch, bend + 8192); break;
            }
        }
#endif
    } else if (eng == SynthEngineType::AdLibOPL) {
        switch (type) {
            case ScheduledEvent::Type::NoteOn:  opl_.noteOn(ch, d1, d2); break;
            case ScheduledEvent::Type::NoteOff: opl_.noteOff(ch, d1); break;
            case ScheduledEvent::Type::Program: opl_.setChannelProgram(ch, d1); break;
            case ScheduledEvent::Type::ControlChange:
                if (d1 == 64) opl_.setChannelSustain(ch, d2 >= 64);
                else if (d1 == 7) opl_.setChannelVolume(ch, d2 / 127.0f);
                else if (d1 == 10) opl_.setChannelPan(ch, (d2 - 64.0f) / 64.0f);
                break;
            case ScheduledEvent::Type::PitchBend: opl_.setChannelPitchBend(ch, bend); break;
        }
    } else {
        switch (type) {
            case ScheduledEvent::Type::NoteOn:  custom_.noteOn(ch, d1, d2); break;
            case ScheduledEvent::Type::NoteOff: custom_.noteOff(ch, d1); break;
            case ScheduledEvent::Type::Program: custom_.setChannelProgram(ch, d1); break;
            case ScheduledEvent::Type::ControlChange:
                if (d1 == 64) custom_.setChannelSustain(ch, d2 >= 64);
                else if (d1 == 7) custom_.setChannelVolume(ch, d2 / 127.0f);
                else if (d1 == 10) custom_.setChannelPan(ch, (d2 - 64.0f) / 64.0f);
                else if (d1 == 1) custom_.setChannelModWheel(ch, d2 / 127.0f);
                break;
            case ScheduledEvent::Type::PitchBend: custom_.setChannelPitchBend(ch, bend); break;
        }
    }
}

void AudioEngine::renderMetronome(float* L, float* R, int frames) {
    if (!metronomeEnabled_.load(std::memory_order_acquire)) return;
    double samplesPerBeat = (60.0 / metronomeBpm_.load(std::memory_order_acquire)) * sampleRate_;
    for (int i = 0; i < frames; ++i) {
        if (metroPhaseSamples_ <= 0.0) {
            metroPhaseSamples_ += samplesPerBeat;
            metroClickRemain_ = static_cast<int>(sampleRate_ * 0.025);
            metroBeatIndex_ = (metroBeatIndex_ + 1) % 4;
        }
        metroPhaseSamples_ -= 1.0;
        if (metroClickRemain_ > 0) {
            double t = static_cast<double>(metroClickRemain_) / (sampleRate_ * 0.025);
            double freq = (metroBeatIndex_ == 1) ? 1450.0 : 950.0;
            float s = static_cast<float>(std::sin(6.2831853 * freq * t) * t * 0.25);
            L[i] += s;
            R[i] += s;
            --metroClickRemain_;
        }
    }
}

void AudioEngine::processAudioBlock(int frames) {
    auto t0 = std::chrono::steady_clock::now();

    // 0. Flush any pending OPL / CustomSynth overrides that arrived or couldn't lock on the previous block
    if (pendingCustomDirtyMask_.load(std::memory_order_acquire) != 0 ||
        pendingOplDirtyMask_.load(std::memory_order_acquire) != 0) {
        std::unique_lock<std::mutex> lk(overrideMtx_, std::try_to_lock);
        if (lk.owns_lock()) {
            uint16_t cmask = pendingCustomDirtyMask_.exchange(0, std::memory_order_acq_rel);
            uint16_t omask = pendingOplDirtyMask_.exchange(0, std::memory_order_acq_rel);
            for (uint8_t ch = 0; ch < 16; ++ch) {
                if (cmask & (1u << ch)) custom_.setChannelPresetOverride(ch, pendingCustomOverrides_[ch]);
                if (omask & (1u << ch)) opl_.setChannelPatchOverride(ch, pendingOplOverrides_[ch]);
            }
        }
    }

    // 1. Drain live lock-free UI command queue
    AudioCommand cmd;
    while (cmdQueue_.pop(cmd)) {
        switch (cmd.kind) {
            case AudioCommand::Kind::NoteOn:
                dispatchEvent(cmd.engine, cmd.channel, ScheduledEvent::Type::NoteOn, cmd.d1, cmd.d2, 0); break;
            case AudioCommand::Kind::NoteOff:
                dispatchEvent(cmd.engine, cmd.channel, ScheduledEvent::Type::NoteOff, cmd.d1, 0, 0); break;
            case AudioCommand::Kind::ProgramChange:
                dispatchEvent(cmd.engine, cmd.channel, ScheduledEvent::Type::Program, cmd.d1, 0, 0); break;
            case AudioCommand::Kind::ControlChange:
                dispatchEvent(cmd.engine, cmd.channel, ScheduledEvent::Type::ControlChange, cmd.d1, cmd.d2, 0); break;
            case AudioCommand::Kind::PitchBend:
                dispatchEvent(cmd.engine, cmd.channel, ScheduledEvent::Type::PitchBend, 0, 0, cmd.bend); break;
            case AudioCommand::Kind::SetOplOverride: {
                std::unique_lock<std::mutex> lk(overrideMtx_, std::try_to_lock);
                if (lk.owns_lock()) opl_.setChannelPatchOverride(cmd.channel, pendingOplOverrides_[cmd.channel & 0x0F]);
                break;
            }
            case AudioCommand::Kind::SetCustomOverride: {
                std::unique_lock<std::mutex> lk(overrideMtx_, std::try_to_lock);
                if (lk.owns_lock()) custom_.setChannelPresetOverride(cmd.channel, pendingCustomOverrides_[cmd.channel & 0x0F]);
                break;
            }
            case AudioCommand::Kind::ClearOverride:
                opl_.clearChannelOverride(cmd.channel); custom_.clearChannelOverride(cmd.channel); break;
            case AudioCommand::Kind::ChannelAllNotesOff: {
                uint8_t ch = cmd.channel & 0x0F;
                if (cmd.engine == SynthEngineType::AdLibOPL) {
                    opl_.allNotesOffChannel(ch);
                } else if (cmd.engine == SynthEngineType::CustomSynth) {
                    custom_.allNotesOffChannel(ch);
                } else {
#ifdef STUDIO_HAS_FLUIDSYNTH
                    std::unique_lock<std::mutex> flk(fluidMtx_, std::try_to_lock);
                    if (flk.owns_lock() && fluidSynth_) fluid_synth_all_notes_off(fluidSynth_, ch);
#endif
                    if (!soundFontLoaded_.load(std::memory_order_acquire)) {
                        if (ch == 9) opl_.allNotesOffChannel(ch);
                        else custom_.allNotesOffChannel(ch);
                    }
                }
                break;
            }
            case AudioCommand::Kind::AllNotesOff:
                // Soft voice release ONLY — preserve reverb/delay/chorus tails so live FX never pop or drop!
                opl_.allNotesOff(); custom_.allNotesOff();
                for (uint8_t c = 0; c < 16; ++c) {
                    opl_.setChannelSustain(c, false); custom_.setChannelSustain(c, false);
                    opl_.setChannelPitchBend(c, 0); custom_.setChannelPitchBend(c, 0);
                }
#ifdef STUDIO_HAS_FLUIDSYNTH
                {
                    std::unique_lock<std::mutex> flk(fluidMtx_, std::try_to_lock);
                    if (flk.owns_lock() && fluidSynth_) fluid_synth_all_notes_off(fluidSynth_, -1);
                }
#endif
                break;
            case AudioCommand::Kind::Panic:
                opl_.allNotesOff(); custom_.allNotesOff();
                effects_.clearBuffers();
                for (uint8_t c = 0; c < 16; ++c) {
                    opl_.setChannelVolume(c, 1.0f); custom_.setChannelVolume(c, 1.0f);
                    opl_.setChannelSustain(c, false); custom_.setChannelSustain(c, false);
                    opl_.setChannelPitchBend(c, 0); custom_.setChannelPitchBend(c, 0);
                }
#ifdef STUDIO_HAS_FLUIDSYNTH
                {
                    std::unique_lock<std::mutex> flk(fluidMtx_, std::try_to_lock);
                    if (flk.owns_lock() && fluidSynth_) fluid_synth_all_sounds_off(fluidSynth_, -1);
                }
#endif
                break;
        }
    }

    // 2 & 3. Sample-accurate 64-frame (~1.33 ms) sub-block sequencing & rendering (eliminates block-boundary timing jitter!)
    std::fill_n(bufL_.data(), frames, 0.0f);
    std::fill_n(bufR_.data(), frames, 0.0f);

    constexpr int kSubSlice = 64;
    for (int offset = 0; offset < frames; offset += kSubSlice) {
        int slice = std::min(kSubSlice, frames - offset);
        sequencer_.advanceAudio(
            static_cast<double>(slice) / static_cast<double>(sampleRate_),
            [&](const ScheduledEvent& ev) {
                dispatchEvent(ev.engine, ev.channel, ev.type, ev.d1, ev.d2, ev.bend);
                if (mirrorMidiOut_.load(std::memory_order_relaxed)) {
                    AudioCommand m;
                    m.channel = ev.channel;
                    m.d1 = ev.d1;
                    m.d2 = ev.d2;
                    m.bend = ev.bend;
                    switch (ev.type) {
                        case ScheduledEvent::Type::NoteOn:        m.kind = AudioCommand::Kind::NoteOn; break;
                        case ScheduledEvent::Type::NoteOff:       m.kind = AudioCommand::Kind::NoteOff; break;
                        case ScheduledEvent::Type::Program:       m.kind = AudioCommand::Kind::ProgramChange; break;
                        case ScheduledEvent::Type::ControlChange: m.kind = AudioCommand::Kind::ControlChange; break;
                        case ScheduledEvent::Type::PitchBend:     m.kind = AudioCommand::Kind::PitchBend; break;
                    }
                    midiOutMirrorQueue_.push(m);
                }
            },
            [&]() {
                opl_.allNotesOff(); custom_.allNotesOff();
#ifdef STUDIO_HAS_FLUIDSYNTH
                if (fluidSynth_) fluid_synth_all_notes_off(fluidSynth_, -1);
#endif
            });

#ifdef STUDIO_HAS_FLUIDSYNTH
        if (soundFontLoaded_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> flk(fluidMtx_, std::try_to_lock);
            if (flk.owns_lock() && fluidSynth_) {
                fluid_synth_write_float(fluidSynth_, slice, fluidL_.data(), 0, 1, fluidR_.data(), 0, 1);
                for (int i = 0; i < slice; ++i) {
                    bufL_[offset + i] += fluidL_[i];
                    bufR_[offset + i] += fluidR_[i];
                }
            }
        }
#endif
        opl_.renderAdditive(bufL_.data() + offset, bufR_.data() + offset, slice);
        custom_.renderAdditive(bufL_.data() + offset, bufR_.data() + offset, slice);
        renderMetronome(bufL_.data() + offset, bufR_.data() + offset, slice);
    }

    // 4. Master DSP Effects Chain & Telemetry
    effects_.processStereo(bufL_.data(), bufR_.data(), frames);

    // 5. Interleave stereo F32
    for (int i = 0; i < frames; ++i) {
        interleaved_[i * 2]     = bufL_[i];
        interleaved_[i * 2 + 1] = bufR_[i];
    }

    auto t1 = std::chrono::steady_clock::now();
    lastCallbackUs_.store(std::chrono::duration<double, std::micro>(t1 - t0).count(),
                          std::memory_order_relaxed);
    callbackCount_.fetch_add(1, std::memory_order_relaxed);
}

void SDLCALL AudioEngine::sdlAudioCallback(void* userdata, SDL_AudioStream* stream,
                                           int additionalAmount, int /*totalAmount*/) {
    auto* self = static_cast<AudioEngine*>(userdata);
    if (!self || additionalAmount <= 0 || !self->audioActive_.load(std::memory_order_acquire)) return;

    // Cap burst frames per callback so window focus-switch wakeups never dump a 1-second stale audio glitch
    int remainingFrames = std::min(additionalAmount / static_cast<int>(2 * sizeof(float)), 2048);
    const int chunkMax = static_cast<int>(self->bufL_.size());
    while (remainingFrames > 0 && self->audioActive_.load(std::memory_order_acquire)) {
        int n = std::min(remainingFrames, std::min(self->bufferFrames_, chunkMax));
        self->processAudioBlock(n);
        SDL_PutAudioStreamData(stream, self->interleaved_.data(), n * 2 * static_cast<int>(sizeof(float)));
        remainingFrames -= n;
    }
}

AudioTelemetry AudioEngine::telemetry() const {
    auto t = effects_.readTelemetry();
    t.callbackUs = lastCallbackUs_.load(std::memory_order_relaxed);
    return t;
}

bool AudioEngine::renderSongToWav(const MidiSong& song, const std::string& wavPath, std::string& errorMsg) {
    const int sr = sampleRate_;
    const double totalSec = song.durationSeconds() + 2.0; // tail for reverb/release
    const size_t totalFrames = static_cast<size_t>(std::ceil(totalSec * sr));

    OplSynth offOpl; offOpl.setSampleRate(sr); offOpl.loadBank(bank_);
    CustomSynth offCustom; offCustom.setSampleRate(sr); offCustom.loadBank(bank_);
    AudioEffectsChain offFx; offFx.prepare(sr); offFx.setParams(effects_.currentParams());
    MidiSequencer offSeq;
    offSeq.compileAndPublish(song);
    offSeq.play();

    std::vector<float> stereoOut;
    stereoOut.reserve(totalFrames * 2);
    const int blk = 256;
    std::vector<float> L(blk), R(blk);

    for (size_t done = 0; done < totalFrames; done += blk) {
        int n = static_cast<int>(std::min<size_t>(blk, totalFrames - done));
        offSeq.advanceAudio(static_cast<double>(n) / sr, [&](const ScheduledEvent& ev) {
            bool useOpl = (ev.engine == SynthEngineType::AdLibOPL || ev.channel == 9);
            if (useOpl) {
                if (ev.type == ScheduledEvent::Type::NoteOn) offOpl.noteOn(ev.channel, ev.d1, ev.d2);
                else if (ev.type == ScheduledEvent::Type::NoteOff) offOpl.noteOff(ev.channel, ev.d1);
                else if (ev.type == ScheduledEvent::Type::Program) offOpl.setChannelProgram(ev.channel, ev.d1);
            } else {
                if (ev.type == ScheduledEvent::Type::NoteOn) offCustom.noteOn(ev.channel, ev.d1, ev.d2);
                else if (ev.type == ScheduledEvent::Type::NoteOff) offCustom.noteOff(ev.channel, ev.d1);
                else if (ev.type == ScheduledEvent::Type::Program) offCustom.setChannelProgram(ev.channel, ev.d1);
            }
        }, [&]() { offOpl.allNotesOff(); offCustom.allNotesOff(); });

        std::fill(L.begin(), L.begin() + n, 0.0f);
        std::fill(R.begin(), R.begin() + n, 0.0f);
        offOpl.renderAdditive(L.data(), R.data(), n);
        offCustom.renderAdditive(L.data(), R.data(), n);
        offFx.processStereo(L.data(), R.data(), n);
        for (int i = 0; i < n; ++i) { stereoOut.push_back(L[i]); stereoOut.push_back(R[i]); }
    }
    return MidiFileIO::writeWavFile(wavPath, stereoOut, sr, errorMsg);
}

} // namespace studio