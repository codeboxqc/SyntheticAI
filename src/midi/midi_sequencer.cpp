#include "midi/midi_sequencer.hpp"
#include <algorithm>

namespace studio {

void MidiSequencer::compileAndPublish(const MidiSong& song) {
    auto& dst = snapshots_.acquireWriteSlot();
    dst.events.clear();
    dst.ppq = song.ppq;
    dst.baseBpm = song.initialBpm();
    dst.totalTicks = song.totalTicks();
    dst.durationSec = song.durationSeconds();
    dst.tempoMap = song.tempoMap;

    bool anySolo = false;
    for (const auto& t : song.tracks) if (t.solo) { anySolo = true; break; }

    for (int ti = 0; ti < static_cast<int>(song.tracks.size()); ++ti) {
        const auto& trk = song.tracks[ti];
        bool audible = anySolo ? trk.solo : !trk.muted;
        if (!audible) continue;

        // Initial program & full channel volume event so previous song fade-outs never leave channels muted
        dst.events.push_back({0.0, 0, ti, trk.channel, trk.engine,
                              ScheduledEvent::Type::Program, trk.program, 0, 0, trk.volume});
        dst.events.push_back({0.0, 0, ti, trk.channel, trk.engine,
                              ScheduledEvent::Type::ControlChange, 7,
                              static_cast<uint8_t>(std::clamp(trk.volume * 127.0f, 32.0f, 127.0f)), 0, trk.volume});
        for (const auto& pr : trk.programs) {
            dst.events.push_back({song.tickToSeconds(pr.tick), pr.tick, ti, pr.channel, trk.engine,
                                  ScheduledEvent::Type::Program, pr.program, 0, 0, trk.volume});
        }
        for (const auto& cc : trk.controls) {
            dst.events.push_back({song.tickToSeconds(cc.tick), cc.tick, ti, cc.channel, trk.engine,
                                  ScheduledEvent::Type::ControlChange, cc.controller, cc.value, 0, trk.volume});
        }
        for (const auto& pb : trk.pitchBends) {
            dst.events.push_back({song.tickToSeconds(pb.tick), pb.tick, ti, pb.channel, trk.engine,
                                  ScheduledEvent::Type::PitchBend, 0, 0, pb.value, trk.volume});
        }
        for (const auto& n : trk.notes) {
            uint8_t scaledVel = static_cast<uint8_t>(std::clamp(n.velocity * trk.volume, 1.0f, 127.0f));
            dst.events.push_back({song.tickToSeconds(n.startTick), n.startTick, ti, n.channel, trk.engine,
                                  ScheduledEvent::Type::NoteOn, n.pitch, scaledVel, 0, trk.volume});
            dst.events.push_back({song.tickToSeconds(n.endTick()), n.endTick(), ti, n.channel, trk.engine,
                                  ScheduledEvent::Type::NoteOff, n.pitch, 0, 0, trk.volume});
        }
    }

    auto eventOrder = [](ScheduledEvent::Type t) -> int {
        switch (t) {
            case ScheduledEvent::Type::Program:       return 0;
            case ScheduledEvent::Type::ControlChange: return 1;
            case ScheduledEvent::Type::PitchBend:     return 2;
            case ScheduledEvent::Type::NoteOff:       return 3;
            case ScheduledEvent::Type::NoteOn:        return 4;
        }
        return 5;
    };
    std::sort(dst.events.begin(), dst.events.end(), [&](const ScheduledEvent& a, const ScheduledEvent& b) {
        if (a.timeSec != b.timeSec) return a.timeSec < b.timeSec;
        return eventOrder(a.type) < eventOrder(b.type);
    });

    durationSec_.store(dst.durationSec, std::memory_order_release);
    snapshots_.publishWriteSlot();
}

void MidiSequencer::advanceAudio(double dtSec, const DispatchFn& dispatch,
                                 const std::function<void()>& allNotesOffFn) {
    const auto& snap = snapshots_.readAudioSlot();

    auto resetActiveCounts = [&]() {
        for (auto& c : activeNoteCounts_) c.store(0, std::memory_order_relaxed);
        for (auto& c : chActiveCounts_) c.store(0, std::memory_order_relaxed);
    };

    auto repositionCursor = [&](double tSec) {
        audioSec_ = std::clamp(tSec, 0.0, snap.durationSec);
        auto it = std::lower_bound(snap.events.begin(), snap.events.end(), audioSec_,
                                   [](const ScheduledEvent& e, double t) { return e.timeSec < t; });
        cursor_ = static_cast<size_t>(it - snap.events.begin());
        playheadSec_.store(audioSec_, std::memory_order_release);
    };

    if (seekRequested_.exchange(false, std::memory_order_acq_rel)) {
        allNotesOffFn();
        resetActiveCounts();
        repositionCursor(seekTargetSec_.load(std::memory_order_acquire));
    }

    if (snap.version != lastVersion_) {
        lastVersion_ = snap.version;
        repositionCursor(audioSec_);
    }

    if (!playing_.load(std::memory_order_acquire)) return;

    double effDt = dtSec * speedMult_.load(std::memory_order_acquire);
    double nextSec = audioSec_ + effDt;

    double loopEnd = loopEndSec_.load(std::memory_order_acquire);
    double loopStart = loopStartSec_.load(std::memory_order_acquire);
    bool looping = loopEnabled_.load(std::memory_order_acquire);
    double effectiveEnd = (looping && loopEnd > loopStart + 0.05) ? loopEnd : snap.durationSec;

    while (cursor_ < snap.events.size() && snap.events[cursor_].timeSec <= nextSec) {
        const auto& ev = snap.events[cursor_++];
        dispatch(ev);
        if (ev.type == ScheduledEvent::Type::NoteOn && ev.d1 < 128) {
            activeNoteCounts_[ev.d1].fetch_add(1, std::memory_order_relaxed);
            lastPlayedPitch_.store(ev.d1, std::memory_order_relaxed);
            uint8_t ch = ev.channel & 0x0F;
            chActiveCounts_[ch].fetch_add(1, std::memory_order_relaxed);
            chLastPitch_[ch].store(ev.d1, std::memory_order_relaxed);
            chLastVel_[ch].store(ev.d2, std::memory_order_relaxed);
            chTriggerCount_[ch].fetch_add(1, std::memory_order_relaxed);
            if (ch == 9) {
                int piece = 4; // Toms/Perc
                if (ev.d1 == 35 || ev.d1 == 36) piece = 0; // Kick
                else if (ev.d1 == 37 || ev.d1 == 38 || ev.d1 == 39 || ev.d1 == 40) piece = 1; // Snare
                else if (ev.d1 == 42 || ev.d1 == 44 || ev.d1 == 46) piece = 2; // Hi-hat
                else if (ev.d1 == 49 || ev.d1 == 51 || ev.d1 == 52 || ev.d1 == 55 || ev.d1 == 57 || ev.d1 == 59) piece = 3; // Crash/Ride
                drumTriggers_[piece].fetch_add(1, std::memory_order_relaxed);
            }
        } else if (ev.type == ScheduledEvent::Type::NoteOff && ev.d1 < 128) {
            int cur = activeNoteCounts_[ev.d1].load(std::memory_order_relaxed);
            if (cur > 0) activeNoteCounts_[ev.d1].fetch_sub(1, std::memory_order_relaxed);
            uint8_t ch = ev.channel & 0x0F;
            int chCur = chActiveCounts_[ch].load(std::memory_order_relaxed);
            if (chCur > 0) chActiveCounts_[ch].fetch_sub(1, std::memory_order_relaxed);
        }
        playheadTick_.store(ev.tick, std::memory_order_release);
    }

    audioSec_ = nextSec;
    if (audioSec_ >= effectiveEnd && effectiveEnd > 0.0) {
        if (looping) {
            allNotesOffFn();
            resetActiveCounts();
            repositionCursor(loopStart);
        } else if (liveHoldAtEnd_.load(std::memory_order_acquire)) {
            // Live AI Jam continuous mode: hold seamlessly at effectiveEnd without stopping or resetting to 0.0
            audioSec_ = effectiveEnd;
            playheadSec_.store(audioSec_, std::memory_order_release);
        } else {
            allNotesOffFn();
            resetActiveCounts();
            playing_.store(false, std::memory_order_release);
            repositionCursor(0.0);
        }
    } else {
        playheadSec_.store(audioSec_, std::memory_order_release);
    }
}

} // namespace studio