
#include "piano/virtual_piano.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace studio {

namespace {
bool isBlackKey(int pitch) {
    int m = pitch % 12;
    return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
}
} // namespace

VirtualPiano::VirtualPiano() {
    // Standard 2-row musical QWERTY keyboard mapping (C..E2)
    keyMap_ = {
        {SDL_SCANCODE_Z, 0},  {SDL_SCANCODE_S, 1},  {SDL_SCANCODE_X, 2},  {SDL_SCANCODE_D, 3},
        {SDL_SCANCODE_C, 4},  {SDL_SCANCODE_V, 5},  {SDL_SCANCODE_G, 6},  {SDL_SCANCODE_B, 7},
        {SDL_SCANCODE_H, 8},  {SDL_SCANCODE_N, 9},  {SDL_SCANCODE_J, 10}, {SDL_SCANCODE_M, 11},
        {SDL_SCANCODE_Q, 12}, {SDL_SCANCODE_2, 13}, {SDL_SCANCODE_W, 14}, {SDL_SCANCODE_3, 15},
        {SDL_SCANCODE_E, 16}, {SDL_SCANCODE_R, 17}, {SDL_SCANCODE_5, 18}, {SDL_SCANCODE_T, 19},
        {SDL_SCANCODE_6, 20}, {SDL_SCANCODE_Y, 21}, {SDL_SCANCODE_7, 22}, {SDL_SCANCODE_U, 23},
        {SDL_SCANCODE_I, 24}, {SDL_SCANCODE_9, 25}, {SDL_SCANCODE_O, 26}, {SDL_SCANCODE_0, 27},
        {SDL_SCANCODE_P, 28}
    };
}

int VirtualPiano::mapScancodeToMidi(SDL_Scancode sc) const {
    auto it = keyMap_.find(sc);
    if (it == keyMap_.end()) return -1;
    int p = (baseOctave + 1) * 12 + it->second;
    return (p >= 21 && p <= 108) ? p : -1;
}

void VirtualPiano::triggerNoteOn(uint8_t pitch, AudioEngine& audio, double /*nowSec*/, MidiSong* recSong) {
    if (pitch >= 128) return;
    userHeld_[pitch] = true;
    lastPitch_ = pitch;
    lastVel_ = velocity;
    audio.sendNoteOn(engine, channel, pitch, velocity);
    if (recording && recSong) {
        recNoteStartTick_[pitch] = audio.sequencer().currentTick();
    }
    if (onUserNoteOn) onUserNoteOn(pitch, velocity);
}

void VirtualPiano::triggerNoteOff(uint8_t pitch, AudioEngine& audio, double /*nowSec*/, MidiSong* recSong) {
    if (pitch >= 128) return;
    userHeld_[pitch] = false;
    audio.sendNoteOff(engine, channel, pitch);
    if (recording && recSong && !recSong->tracks.empty()) {
        int ti = std::clamp(recordTrackIndex, 0, static_cast<int>(recSong->tracks.size()) - 1);
        uint64_t st = recNoteStartTick_[pitch];
        uint64_t nowT = audio.sequencer().currentTick();
        uint64_t dur = (nowT > st) ? (nowT - st) : static_cast<uint64_t>(recSong->ppq / 2);
        recSong->tracks[ti].notes.push_back({recSong->allocateNoteId(), st, dur, recSong->tracks[ti].channel, pitch, velocity, false});
    }
    if (onUserNoteOff) onUserNoteOff(pitch);
}

void VirtualPiano::handleKeyEvent(const SDL_Event& ev, AudioEngine& audio, double nowSec, MidiSong* recSong) {
    if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
        if (ev.key.scancode == SDL_SCANCODE_SPACE) {
            sustainPedal = true;
            audio.sendControlChange(engine, channel, 64, 127);
            return;
        }
        if (ev.key.scancode == SDL_SCANCODE_LEFTBRACKET) { baseOctave = std::max(1, baseOctave - 1); return; }
        if (ev.key.scancode == SDL_SCANCODE_RIGHTBRACKET) { baseOctave = std::min(6, baseOctave + 1); return; }
        int midi = mapScancodeToMidi(ev.key.scancode);
        if (midi >= 0) triggerNoteOn(static_cast<uint8_t>(midi), audio, nowSec, recSong);
    } else if (ev.type == SDL_EVENT_KEY_UP) {
        if (ev.key.scancode == SDL_SCANCODE_SPACE) {
            sustainPedal = false;
            audio.sendControlChange(engine, channel, 64, 0);
            return;
        }
        int midi = mapScancodeToMidi(ev.key.scancode);
        if (midi >= 0) triggerNoteOff(static_cast<uint8_t>(midi), audio, nowSec, recSong);
    }
}

void VirtualPiano::onExternalNoteOn(uint8_t pitch, uint8_t vel, AudioEngine& audio, double /*nowSec*/, MidiSong* recSong, bool playAudio) {
    if (pitch >= 128) return;
    uint8_t v = (vel == 0) ? velocity : vel;
    userHeld_[pitch] = true;
    lastPitch_ = pitch;
    lastVel_ = v;
    if (playAudio) audio.sendNoteOn(engine, channel, pitch, v);
    if (recording && recSong) {
        recNoteStartTick_[pitch] = audio.sequencer().currentTick();
    }
    if (onUserNoteOn) onUserNoteOn(pitch, v);
}

void VirtualPiano::onExternalNoteOff(uint8_t pitch, AudioEngine& audio, double /*nowSec*/, MidiSong* recSong, bool playAudio) {
    if (pitch >= 128) return;
    userHeld_[pitch] = false;
    if (playAudio) audio.sendNoteOff(engine, channel, pitch);
    if (recording && recSong && !recSong->tracks.empty()) {
        int ti = std::clamp(recordTrackIndex, 0, static_cast<int>(recSong->tracks.size()) - 1);
        uint64_t st = recNoteStartTick_[pitch];
        uint64_t nowT = audio.sequencer().currentTick();
        uint64_t dur = (nowT > st) ? (nowT - st) : static_cast<uint64_t>(recSong->ppq / 2);
        recSong->tracks[ti].notes.push_back({recSong->allocateNoteId(), st, dur, recSong->tracks[ti].channel, pitch, lastVel_, false});
    }
    if (onUserNoteOff) onUserNoteOff(pitch);
}

bool VirtualPiano::handleTouchEvent(const SDL_Event& ev, SDL_Window* window, AudioEngine& audio, double nowSec, MidiSong* recSong) {
    if (!window) return false;
    int winW = 0, winH = 0;
    SDL_GetWindowSize(window, &winW, &winH);
    if (winW <= 0 || winH <= 0) return false;

    float tx = ev.tfinger.x * static_cast<float>(winW);
    float ty = ev.tfinger.y * static_cast<float>(winH);
    SDL_FingerID fid = ev.tfinger.fingerID;

    auto hitKey = [&](float px, float py) -> int {
        if (px < lastCanvasX0_ || px > lastCanvasX1_ || py < lastCanvasY0_ || py > lastCanvasY1_) return -1;
        for (const auto& k : lastBlacks_)
            if (px >= k.x0 && px <= k.x1 && py >= k.y0 && py <= k.y1) return k.pitch;
        for (const auto& k : lastWhites_)
            if (px >= k.x0 && px <= k.x1 && py >= k.y0 && py <= k.y1) return k.pitch;
        return -1;
    };

    if (ev.type == SDL_EVENT_FINGER_DOWN) {
        int pitch = hitKey(tx, ty);
        if (pitch >= 0) {
            fingerPitch_[fid] = pitch;
            triggerNoteOn(static_cast<uint8_t>(pitch), audio, nowSec, recSong);
            return true;
        }
    } else if (ev.type == SDL_EVENT_FINGER_MOTION) {
        auto it = fingerPitch_.find(fid);
        if (it != fingerPitch_.end()) {
            int pitch = hitKey(tx, ty);
            if (pitch != it->second) {
                if (it->second >= 0) triggerNoteOff(static_cast<uint8_t>(it->second), audio, nowSec, recSong);
                if (pitch >= 0) {
                    it->second = pitch;
                    triggerNoteOn(static_cast<uint8_t>(pitch), audio, nowSec, recSong);
                } else {
                    fingerPitch_.erase(it);
                }
            }
            return true;
        }
    } else if (ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) {
        auto it = fingerPitch_.find(fid);
        if (it != fingerPitch_.end()) {
            if (it->second >= 0) triggerNoteOff(static_cast<uint8_t>(it->second), audio, nowSec, recSong);
            fingerPitch_.erase(it);
            return true;
        }
    }
    return false;
}

void VirtualPiano::releaseAll(AudioEngine& audio) {
    for (int p = 0; p < 128; ++p) {
        if (userHeld_[p]) { userHeld_[p] = false; audio.sendNoteOff(engine, channel, static_cast<uint8_t>(p)); }
    }
    mousePressedPitch_ = -1;
    fingerPitch_.clear();
}

std::optional<ChordMatch> VirtualPiano::activeChord() const {
    std::vector<uint8_t> held;
    for (int p = 0; p < 128; ++p) if (userHeld_[p]) held.push_back(static_cast<uint8_t>(p));
    return MusicTheory::identifyChord(held);
}

void VirtualPiano::renderImGui(AudioEngine& audio, const NoteByNoteTrainer& trainer, double nowSec, MidiSong* recSong) {
    // Top Controls Strip
    ImGui::Checkbox("88-Key Mode", &full88KeyMode); ImGui::SameLine();
    ImGui::SetNextItemWidth(75); ImGui::SliderInt("Octave", &baseOctave, 1, 6); ImGui::SameLine();
    int velI = velocity;
    ImGui::SetNextItemWidth(90);
    if (ImGui::SliderInt("Vel", &velI, 1, 127)) velocity = static_cast<uint8_t>(velI);
    ImGui::SameLine();
    if (ImGui::Checkbox("Sustain [Space]", &sustainPedal))
        audio.sendControlChange(engine, channel, 64, sustainPedal ? 127 : 0);
    ImGui::SameLine();
    if (ImGui::Checkbox("REC to Track", &recording) && recording && !audio.sequencer().isPlaying())
        audio.sequencer().play();
    ImGui::SameLine();
    bool metro = audio.metronomeEnabled();
    if (ImGui::Checkbox("Metronome", &metro)) audio.setMetronome(metro, recSong ? recSong->initialBpm() : 120.0);

    // Instrument, Pitch Bend, Mod, Volume + Live Note & Smart Chord HUD
    const char* engNames[] = {"FluidSynth (SF2)", "AdLib OPL3", "Custom Synth"};
    int eIdx = static_cast<int>(engine);
    ImGui::SetNextItemWidth(135);
    if (ImGui::Combo("Engine##vp", &eIdx, engNames, 3)) {
        SynthEngineType oldEng = engine;
        audio.sendChannelNotesOff(oldEng, channel);
        engine = static_cast<SynthEngineType>(eIdx);
        audio.clearChannelOverride(channel);
        audio.sendProgramChange(engine, channel, gmProgram);
    }
    ImGui::SameLine();
    int progI = gmProgram;
    ImGui::SetNextItemWidth(200);
    if (ImGui::Combo("GM Instrument##vp", &progI, gmInstrumentNames().data(), 128)) {
        gmProgram = static_cast<uint8_t>(progI);
        audio.clearChannelOverride(channel);
        audio.sendProgramChange(engine, channel, gmProgram);
    }
    ImGui::SameLine();
    int pb = pitchBend;
    ImGui::SetNextItemWidth(95);
    if (ImGui::SliderInt("Bend", &pb, -8192, 8191)) {
        pitchBend = static_cast<int16_t>(pb);
        audio.sendPitchBend(engine, channel, pitchBend);
    }
    ImGui::SameLine();
    int modI = modWheel;
    ImGui::SetNextItemWidth(80);
    if (ImGui::SliderInt("Mod", &modI, 0, 127)) {
        modWheel = static_cast<uint8_t>(modI);
        audio.sendControlChange(engine, channel, 1, modWheel);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    if (ImGui::SliderFloat("Vol##vp", &volume, 0.0f, 1.0f))
        audio.sendControlChange(engine, channel, 7, static_cast<uint8_t>(volume * 127));

    // Live Note & Smart Chord Recognition Telemetry Bar
    int oct = (lastPitch_ / 12) - 1;
    ImGui::TextColored(ImVec4(0.0f, 0.9f, 1.0f, 1.0f), "Note: %s  |  Octave: %d  |  MIDI#: %d  |  Vel: %d",
                       MusicTheory::noteNameWithOctave(static_cast<uint8_t>(lastPitch_)).c_str(), oct, lastPitch_, lastVel_);
    if (auto ch = activeChord()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.75f, 0.45f, 1.0f, 1.0f), "   [Chord: %s (%s, %s)]",
                           ch->name.c_str(), ch->quality.c_str(), ch->inversion.c_str());
    }

    // Full-Width Piano Keyboard Canvas
    int firstPitch = full88KeyMode ? 21 : std::clamp((baseOctave + 1) * 12, 21, 96);
    int lastPitch = full88KeyMode ? 108 : std::min(108, firstPitch + compactOctaves * 12);

    int whiteCount = 0;
    for (int p = firstPitch; p <= lastPitch; ++p) if (!isBlackKey(p)) whiteCount++;
    whiteCount = std::max(1, whiteCount);

    ImVec2 avail = ImGui::GetContentRegionAvail();
    float totalW = std::max(400.0f, avail.x);
    float totalH = std::clamp(avail.y - 4.0f, 120.0f, 220.0f);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##piano_canvas", ImVec2(totalW, totalH));
    bool hovered = ImGui::IsItemHovered();
    bool mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    ImVec2 mp = ImGui::GetIO().MousePos;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float whiteW = totalW / static_cast<float>(whiteCount);
    float blackW = whiteW * 0.62f;
    float blackH = totalH * 0.60f;

    struct KeyRect { int pitch; ImVec2 a, b; bool black; };
    std::vector<KeyRect> whites, blacks;
    int wi = 0;
    for (int p = firstPitch; p <= lastPitch; ++p) {
        if (!isBlackKey(p)) {
            float x0 = origin.x + wi * whiteW;
            whites.push_back({p, ImVec2(x0, origin.y), ImVec2(x0 + whiteW - 1.0f, origin.y + totalH), false});
            wi++;
        } else {
            float xCenter = origin.x + wi * whiteW;
            blacks.push_back({p, ImVec2(xCenter - blackW * 0.5f, origin.y),
                                 ImVec2(xCenter + blackW * 0.5f, origin.y + blackH), true});
        }
    }

    // Cache piano key geometry for multi-touch finger chord hit-testing
    lastCanvasX0_ = origin.x;
    lastCanvasY0_ = origin.y;
    lastCanvasX1_ = origin.x + totalW;
    lastCanvasY1_ = origin.y + totalH;
    lastWhites_.clear(); lastWhites_.reserve(whites.size());
    lastBlacks_.clear(); lastBlacks_.reserve(blacks.size());
    for (const auto& k : whites) lastWhites_.push_back({k.pitch, k.a.x, k.a.y, k.b.x, k.b.y});
    for (const auto& k : blacks) lastBlacks_.push_back({k.pitch, k.a.x, k.a.y, k.b.x, k.b.y});

    // Hit-test black keys first (on top), then white keys
    int hoveredPitch = -1;
    if (hovered && fingerPitch_.empty()) {
        for (const auto& k : blacks)
            if (mp.x >= k.a.x && mp.x <= k.b.x && mp.y >= k.a.y && mp.y <= k.b.y) { hoveredPitch = k.pitch; break; }
        if (hoveredPitch < 0) {
            for (const auto& k : whites)
                if (mp.x >= k.a.x && mp.x <= k.b.x && mp.y >= k.a.y && mp.y <= k.b.y) { hoveredPitch = k.pitch; break; }
        }
    }

    if (hovered && mouseDown && hoveredPitch >= 0) {
        if (mousePressedPitch_ != hoveredPitch) {
            if (mousePressedPitch_ >= 0) triggerNoteOff(static_cast<uint8_t>(mousePressedPitch_), audio, nowSec, recSong);
            mousePressedPitch_ = hoveredPitch;
            triggerNoteOn(static_cast<uint8_t>(mousePressedPitch_), audio, nowSec, recSong);
        }
    } else if (mousePressedPitch_ >= 0 && !mouseDown) {
        triggerNoteOff(static_cast<uint8_t>(mousePressedPitch_), audio, nowSec, recSong);
        mousePressedPitch_ = -1;
    }

    auto resolveKeyColor = [&](int p, bool black) -> ImU32 {
        // Training highlights take priority when active
        if (trainer.isActive()) {
            if (trainer.lastWrongPitch() == p) return IM_COL32(255, 55, 85, 255);      // Red wrong indicator
            if (trainer.lastCorrectPitch() == p) return IM_COL32(45, 235, 140, 255);   // Green success indicator
            if (const auto* st = trainer.currentStep(); st && st->requiredPitches.count(static_cast<uint8_t>(p))) {
                if (trainer.satisfiedInCurrentChord().count(static_cast<uint8_t>(p)))
                    return IM_COL32(60, 230, 150, 255);
                if (trainer.mode == TrainingMode::ModeA_NoteDisplay)
                    return IM_COL32(0, 229, 255, 255); // Neon cyan expected target key
            }
        }
        if (userHeld_[p]) return IM_COL32(157, 78, 221, 255);                       // Violet user pressed
        if (audio.sequencer().isNoteActive(static_cast<uint8_t>(p))) return IM_COL32(58, 134, 255, 255); // Neon blue MIDI playback
        return black ? IM_COL32(24, 26, 40, 255) : IM_COL32(236, 240, 250, 255);
    };

    for (const auto& k : whites) {
        dl->AddRectFilled(k.a, k.b, resolveKeyColor(k.pitch, false), 3.0f);
        dl->AddRect(k.a, k.b, IM_COL32(45, 52, 78, 255), 3.0f);
        if (k.pitch % 12 == 0) {
            std::string lbl = "C" + std::to_string((k.pitch / 12) - 1);
            dl->AddText(ImVec2(k.a.x + 2, k.b.y - 16), IM_COL32(40, 45, 65, 255), lbl.c_str());
        }
    }
    for (const auto& k : blacks) {
        dl->AddRectFilled(k.a, k.b, resolveKeyColor(k.pitch, true), 2.5f);
        dl->AddRect(k.a, k.b, IM_COL32(90, 100, 145, 220), 2.5f);
    }
}

} // namespace studio