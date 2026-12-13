#pragma once
#include "midi/midi_types.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace studio {

struct ScheduledEvent {
    enum class Type : uint8_t { NoteOn, NoteOff, Program, ControlChange, PitchBend };
    double timeSec = 0.0;
    uint64_t tick = 0;
    int trackIndex = 0;
    uint8_t channel = 0;
    SynthEngineType engine = SynthEngineType::FluidSynth;
    Type type = Type::NoteOn;
    uint8_t d1 = 0;
    uint8_t d2 = 0;
    int16_t bend = 0;
    float trackGain = 1.0f;
};

struct PlaybackSnapshot {
    uint64_t version = 0;
    double durationSec = 0.0;
    uint64_t totalTicks = 0;
    uint16_t ppq = 480;
    double baseBpm = 120.0;
    std::vector<ScheduledEvent> events;
    std::vector<TempoEvent> tempoMap;
};

// Lock-free triple buffer for safe live MIDI editing during audio playback
class SnapshotTripleBuffer {
public:
    PlaybackSnapshot& acquireWriteSlot() { return slots_[writeIdx_]; }
    void publishWriteSlot() {
        slots_[writeIdx_].version = ++writeVersion_;
        int prevReady = readyIdx_.exchange(writeIdx_, std::memory_order_acq_rel);
        writeIdx_ = prevReady;
        hasNew_.store(true, std::memory_order_release);
    }
    const PlaybackSnapshot& readAudioSlot() {
        if (hasNew_.exchange(false, std::memory_order_acq_rel)) {
            int prevRead = readIdx_;
            readIdx_ = readyIdx_.exchange(prevRead, std::memory_order_acq_rel);
        }
        return slots_[readIdx_];
    }

private:
    std::array<PlaybackSnapshot, 3> slots_;
    int writeIdx_ = 0;
    std::atomic<int> readyIdx_{1};
    int readIdx_ = 2;
    std::atomic<bool> hasNew_{false};
    uint64_t writeVersion_ = 0;
};

class MidiSequencer {
public:
    using DispatchFn = std::function<void(const ScheduledEvent&)>;

    void compileAndPublish(const MidiSong& song);

    // Called from audio thread ONLY (lock-free, zero heap allocation)
    void advanceAudio(double dtSec, const DispatchFn& dispatch,
                      const std::function<void()>& allNotesOffFn);

    // Transport controls (thread-safe via atomics)
    void play()    { playing_.store(true, std::memory_order_release); }
    void pause()   { playing_.store(false, std::memory_order_release); }
    void stop()    { playing_.store(false, std::memory_order_release); seekSeconds(0.0); }
    void restart() { seekSeconds(0.0); playing_.store(true, std::memory_order_release); }

    void setLoop(bool en, double startSec = 0.0, double endSec = 0.0) {
        loopEnabled_.store(en, std::memory_order_release);
        loopStartSec_.store(startSec, std::memory_order_release);
        loopEndSec_.store(endSec, std::memory_order_release);
    }
    void setLiveHoldAtEnd(bool en) {
        liveHoldAtEnd_.store(en, std::memory_order_release);
    }
    void setSpeedMultiplier(double mult) { speedMult_.store(std::clamp(mult, 0.25, 2.5), std::memory_order_release); }
    void seekSeconds(double sec) {
        seekTargetSec_.store(std::max(0.0, sec), std::memory_order_release);
        seekRequested_.store(true, std::memory_order_release);
    }

    bool isPlaying() const { return playing_.load(std::memory_order_acquire); }
    bool isLooping() const { return loopEnabled_.load(std::memory_order_acquire); }
    double currentSeconds() const { return playheadSec_.load(std::memory_order_acquire); }
    uint64_t currentTick() const { return playheadTick_.load(std::memory_order_acquire); }
    double durationSeconds() const { return durationSec_.load(std::memory_order_acquire); }
    double speedMultiplier() const { return speedMult_.load(std::memory_order_acquire); }

    bool isNoteActive(uint8_t pitch) const {
        return pitch < 128 && activeNoteCounts_[pitch].load(std::memory_order_relaxed) > 0;
    }
    int lastPlayedPitch() const { return lastPlayedPitch_.load(std::memory_order_relaxed); }

    // Per-channel & drum-kit live telemetry for real-time UI instrument animations (zero allocation, lock-free)
    int channelActiveNotes(uint8_t ch) const { return chActiveCounts_[ch & 0x0F].load(std::memory_order_relaxed); }
    int channelLastPitch(uint8_t ch) const { return chLastPitch_[ch & 0x0F].load(std::memory_order_relaxed); }
    int channelLastVelocity(uint8_t ch) const { return chLastVel_[ch & 0x0F].load(std::memory_order_relaxed); }
    uint32_t channelTriggerCount(uint8_t ch) const { return chTriggerCount_[ch & 0x0F].load(std::memory_order_relaxed); }
    uint32_t drumPieceTriggerCount(int pieceIdx) const {
        // pieceIdx: 0=Kick, 1=Snare, 2=HiHat, 3=Crash/Ride, 4=Toms
        return (pieceIdx >= 0 && pieceIdx < 5) ? drumTriggers_[pieceIdx].load(std::memory_order_relaxed) : 0u;
    }

private:
    SnapshotTripleBuffer snapshots_;
    size_t cursor_ = 0;
    uint64_t lastVersion_ = 0;
    double audioSec_ = 0.0;

    std::atomic<bool> playing_{false};
    std::atomic<bool> loopEnabled_{false};
    std::atomic<bool> liveHoldAtEnd_{false};
    std::atomic<double> loopStartSec_{0.0};
    std::atomic<double> loopEndSec_{0.0};
    std::atomic<double> speedMult_{1.0};
    std::atomic<bool> seekRequested_{false};
    std::atomic<double> seekTargetSec_{0.0};
    std::atomic<double> playheadSec_{0.0};
    std::atomic<uint64_t> playheadTick_{0};
    std::atomic<double> durationSec_{0.0};
    std::array<std::atomic<int>, 128> activeNoteCounts_{};
    std::atomic<int> lastPlayedPitch_{-1};
    std::array<std::atomic<int>, 16> chActiveCounts_{};
    std::array<std::atomic<int>, 16> chLastPitch_{};
    std::array<std::atomic<int>, 16> chLastVel_{};
    std::array<std::atomic<uint32_t>, 16> chTriggerCount_{};
    std::array<std::atomic<uint32_t>, 5> drumTriggers_{};
};

} // namespace studio