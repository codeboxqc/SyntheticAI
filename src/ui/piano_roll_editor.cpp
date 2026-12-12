
#include "ui/piano_roll_editor.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace studio {

namespace {
double secondsToSmoothTick(const MidiSong& song, double sec) {
    if (sec <= 0.0) return 0.0;
    uint32_t curUspq = song.tempoMap.empty() ? 500000 : song.tempoMap.front().microsecondsPerQuarter;
    uint64_t prevTick = 0;
    double accumSec = 0.0;
    for (const auto& te : song.tempoMap) {
        if (te.tick > prevTick) {
            double segSec = (static_cast<double>(te.tick - prevTick) / song.ppq) * (curUspq / 1e6);
            if (accumSec + segSec >= sec) {
                double rem = sec - accumSec;
                return static_cast<double>(prevTick) + (rem / (curUspq / 1e6)) * song.ppq;
            }
            accumSec += segSec;
            prevTick = te.tick;
        }
        curUspq = te.microsecondsPerQuarter;
    }
    double rem = sec - accumSec;
    return static_cast<double>(prevTick) + (rem / (curUspq / 1e6)) * song.ppq;
}
} // namespace

void PianoRollEditor::focusOnSong(const MidiSong& song) {
    activeTrackIndex = 0;
    for (int i = 0; i < static_cast<int>(song.tracks.size()); ++i) {
        if (song.tracks[i].channel != 9 && !song.tracks[i].notes.empty()) {
            activeTrackIndex = i;
            break;
        }
    }
    if (!song.tracks.empty()) {
        const auto& ns = song.tracks[activeTrackIndex].notes;
        if (!ns.empty()) {
            long sum = 0;
            for (const auto& n : ns) sum += n.pitch;
            focusPitch_ = std::clamp<int>(static_cast<int>(sum / static_cast<long>(ns.size())), 36, 96);
        }
    }
    pendingFocusView_ = true;
}

void PianoRollEditor::pushUndoSnapshot(const MidiSong& song) {
    undoStack_.push_back(song);
    if (undoStack_.size() > 40) undoStack_.pop_front();
    redoStack_.clear();
}

bool PianoRollEditor::undo(MidiSong& song) {
    if (undoStack_.empty()) return false;
    redoStack_.push_back(song);
    song = std::move(undoStack_.back());
    undoStack_.pop_back();
    return true;
}

bool PianoRollEditor::redo(MidiSong& song) {
    if (redoStack_.empty()) return false;
    undoStack_.push_back(song);
    song = std::move(redoStack_.back());
    redoStack_.pop_back();
    return true;
}

bool PianoRollEditor::renderImGui(MidiSong& song, AudioEngine& audio) {
    bool modified = false;
    if (song.tracks.empty()) {
        if (ImGui::Button("+ Add New MIDI Track")) {
            pushUndoSnapshot(song);
            song.tracks.push_back({"Piano Track 1", 0, 0, SynthEngineType::FluidSynth});
            modified = true;
        }
        return modified;
    }

    activeTrackIndex = std::clamp(activeTrackIndex, 0, static_cast<int>(song.tracks.size()) - 1);
    auto& trk = song.tracks[activeTrackIndex];

    // Toolbar
    if (ImGui::Button("Undo") && undo(song)) return true;
    ImGui::SameLine();
    if (ImGui::Button("Redo") && redo(song)) return true;
    ImGui::SameLine();

    ImGui::SetNextItemWidth(160);
    if (ImGui::BeginCombo("Track##pr", trk.name.c_str())) {
        for (int i = 0; i < static_cast<int>(song.tracks.size()); ++i) {
            if (ImGui::Selectable((std::to_string(i + 1) + ": " + song.tracks[i].name).c_str(), i == activeTrackIndex))
                activeTrackIndex = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();

    static const int kGrids[] = {1, 2, 4, 8, 16, 32};
    static const char* kGridNames[] = {"1/1", "1/2", "1/4", "1/8", "1/16", "1/32"};
    int gIdx = 4;
    for (int i = 0; i < 6; ++i) if (kGrids[i] == gridDenominator) gIdx = i;
    ImGui::SetNextItemWidth(72);
    if (ImGui::Combo("Grid", &gIdx, kGridNames, 6)) gridDenominator = kGrids[gIdx];
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80); ImGui::SliderFloat("Zoom", &pixelsPerBeat, 8.0f, 180.0f);
    ImGui::SameLine();
    ImGui::Checkbox("Follow Camera", &followPlayhead);
    ImGui::SameLine();
    ImGui::Checkbox("Show Full Song (All Tracks)", &showAllTracks);
    ImGui::SameLine();
    if (ImGui::Button("Fit Full Song")) {
        float availW = std::max(260.0f, ImGui::GetContentRegionAvail().x - 64.0f);
        float songBeats = std::max(8.0f, static_cast<float>(song.totalTicks()) / std::max<uint16_t>(1, song.ppq) + 2.0f);
        pixelsPerBeat = std::clamp(availW / songBeats, 6.0f, 120.0f);
        pendingFocusView_ = true;
    }

    // Live Song Seek Bar (MM:SS / MM:SS)
    {
        auto& seq = audio.sequencer();
        float curSec = static_cast<float>(seq.currentSeconds());
        float durSec = std::max(0.1f, static_cast<float>(seq.durationSeconds()));
        int cm = static_cast<int>(curSec) / 60, cs = static_cast<int>(curSec) % 60;
        int dm = static_cast<int>(durSec) / 60, ds = static_cast<int>(durSec) % 60;
        char fmtBuf[64];
        std::snprintf(fmtBuf, sizeof(fmtBuf), "%02d:%02d / %02d:%02d", cm, cs, dm, ds);
        ImGui::SetNextItemWidth(std::max(180.0f, ImGui::GetContentRegionAvail().x - 90.0f));
        if (ImGui::SliderFloat("Seek##pr", &curSec, 0.0f, durSec, fmtBuf)) {
            seq.seekSeconds(curSec);
        }
    }

    uint64_t gridTicks = std::max<uint64_t>(1, (static_cast<uint64_t>(song.ppq) * 4) / static_cast<uint64_t>(gridDenominator));

    // Musical Editing Operations Row
    if (ImGui::Button("Quantize")) {
        pushUndoSnapshot(song);
        for (auto& n : trk.notes) n.startTick = ((n.startTick + gridTicks / 2) / gridTicks) * gridTicks;
        modified = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy")) {
        clipboard_.clear();
        for (const auto& n : trk.notes) if (n.selected) clipboard_.push_back(n);
    }
    ImGui::SameLine();
    if (ImGui::Button("Paste") && !clipboard_.empty()) {
        pushUndoSnapshot(song);
        uint64_t minT = clipboard_.front().startTick;
        for (const auto& n : clipboard_) minT = std::min(minT, n.startTick);
        uint64_t baseT = audio.sequencer().currentTick();
        for (auto n : clipboard_) {
            n.id = song.allocateNoteId();
            n.startTick = baseT + (n.startTick - minT);
            n.selected = true;
            trk.notes.push_back(n);
        }
        modified = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete Sel")) {
        pushUndoSnapshot(song);
        trk.notes.erase(std::remove_if(trk.notes.begin(), trk.notes.end(), [](const MidiNote& n) { return n.selected; }), trk.notes.end());
        modified = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(65); ImGui::InputInt("Semi", &transposeSemis_); ImGui::SameLine();
    if (ImGui::Button("Transpose") && transposeSemis_ != 0) {
        pushUndoSnapshot(song);
        bool anySel = std::any_of(trk.notes.begin(), trk.notes.end(), [](const MidiNote& n) { return n.selected; });
        for (auto& n : trk.notes) {
            if (!anySel || n.selected)
                n.pitch = static_cast<uint8_t>(std::clamp<int>(n.pitch + transposeSemis_, 21, 108));
        }
        modified = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Dup Section (4 Bars)")) {
        pushUndoSnapshot(song);
        uint64_t span = static_cast<uint64_t>(song.ppq) * 16;
        uint64_t endT = song.totalTicks();
        auto copy = trk.notes;
        for (auto n : copy) {
            if (n.startTick < span) { n.id = song.allocateNoteId(); n.startTick += endT; trk.notes.push_back(n); }
        }
        modified = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Split LH/RH (C4)")) {
        pushUndoSnapshot(song);
        MidiTrack lh = trk; lh.name = trk.name + " (LH)"; lh.notes.clear();
        std::vector<MidiNote> rh;
        for (const auto& n : trk.notes) (n.pitch < 60 ? lh.notes : rh).push_back(n);
        trk.notes = std::move(rh);
        if (!lh.notes.empty()) song.tracks.push_back(std::move(lh));
        modified = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Merge Next Track") && activeTrackIndex + 1 < static_cast<int>(song.tracks.size())) {
        pushUndoSnapshot(song);
        for (auto n : song.tracks[activeTrackIndex + 1].notes) { n.channel = trk.channel; trk.notes.push_back(n); }
        song.tracks.erase(song.tracks.begin() + activeTrackIndex + 1);
        modified = true;
    }

    // Selected note velocity control
    int selVel = 100;
    bool hasSel = false;
    for (const auto& n : trk.notes) if (n.selected) { selVel = n.velocity; hasSel = true; break; }
    if (hasSel) {
        ImGui::SetNextItemWidth(160);
        if (ImGui::SliderInt("Selected Velocity", &selVel, 1, 127)) {
            for (auto& n : trk.notes) if (n.selected) n.velocity = static_cast<uint8_t>(selVel);
            modified = true;
        }
    }

    // Scrollable Full-Range 88-Key Piano-Roll Grid Canvas (A0=21 .. C8=108)
    constexpr int kMinPitch = 21, kMaxPitch = 108;
    const int numRows = kMaxPitch - kMinPitch + 1;
    const float labelW = 46.0f;
    const float totalBeats = std::max(16.0f, static_cast<float>(song.totalTicks()) / song.ppq + 4.0f);
    const float canvasW = labelW + totalBeats * pixelsPerBeat;
    const float canvasH = numRows * rowHeight;

    ImGui::BeginChild("##pr_scroll", ImVec2(0, std::max(260.0f, ImGui::GetContentRegionAvail().y - 10.0f)), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##pr_canvas", ImVec2(canvasW, canvasH));
    bool hovered = ImGui::IsItemHovered();
    ImVec2 mp = ImGui::GetIO().MousePos;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const bool isPlaying = audio.sequencer().isPlaying();
    const double liveTick = isPlaying
                                ? secondsToSmoothTick(song, audio.sequencer().currentSeconds())
                                : static_cast<double>(audio.sequencer().currentTick());

    // Draw horizontal pitch rows & vertical grid lines (highlight active sounding pitches on left keyboard strip!)
    for (int p = kMaxPitch; p >= kMinPitch; --p) {
        float y = origin.y + (kMaxPitch - p) * rowHeight;
        int m = p % 12;
        bool blk = (m == 1 || m == 3 || m == 6 || m == 8 || m == 10);
        bool keySounding = isPlaying && audio.sequencer().isNoteActive(static_cast<uint8_t>(p));
        dl->AddRectFilled(ImVec2(origin.x + labelW, y), ImVec2(origin.x + canvasW, y + rowHeight),
                          keySounding ? IM_COL32(68, 24, 34, 255)
                                      : (blk ? IM_COL32(18, 21, 34, 255) : IM_COL32(25, 29, 46, 255)));
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + labelW, y + rowHeight),
                          keySounding ? IM_COL32(235, 32, 52, 255)
                                      : (blk ? IM_COL32(28, 30, 44, 255) : IM_COL32(215, 222, 240, 255)));
        if (m == 0 || keySounding)
            dl->AddText(ImVec2(origin.x + 4, y),
                        keySounding ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 25, 45, 255),
                        MusicTheory::noteNameWithOctave(static_cast<uint8_t>(p)).c_str());
        dl->AddLine(ImVec2(origin.x, y), ImVec2(origin.x + canvasW, y), IM_COL32(42, 48, 72, 140));
    }
    double gridBeats = 4.0 / gridDenominator;
    for (double b = 0; b <= totalBeats; b += gridBeats) {
        float x = origin.x + labelW + static_cast<float>(b * pixelsPerBeat);
        bool isBar = std::abs(std::fmod(b, 4.0)) < 0.001;
        bool isBeat = std::abs(std::fmod(b, 1.0)) < 0.001;
        dl->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + canvasH),
                    isBar ? IM_COL32(0, 229, 255, 130) : (isBeat ? IM_COL32(85, 98, 145, 120) : IM_COL32(50, 58, 86, 75)));
    }

    auto tickToX = [&](uint64_t t) { return origin.x + labelW + (static_cast<float>(t) / song.ppq) * pixelsPerBeat; };
    auto xToSnapTick = [&](float x) -> uint64_t {
        double beats = std::max(0.0, static_cast<double>(x - origin.x - labelW) / pixelsPerBeat);
        uint64_t raw = static_cast<uint64_t>(std::llround(beats * song.ppq));
        return (raw / gridTicks) * gridTicks;
    };
    auto yToPitch = [&](float y) -> uint8_t {
        int row = static_cast<int>((y - origin.y) / rowHeight);
        return static_cast<uint8_t>(std::clamp(kMaxPitch - row, kMinPitch, kMaxPitch));
    };

    // Draw all other tracks softly in background when "Show Full Song (All Tracks)" is enabled
    // (Palette avoids bright red so live-playing crimson notes always have maximum contrast)
    static constexpr ImU32 kTrackPalette[8] = {
        IM_COL32(85, 185, 245, 115),
        IM_COL32(105, 225, 150, 115),
        IM_COL32(165, 130, 255, 115),
        IM_COL32(85, 225, 215, 115),
        IM_COL32(230, 195, 85, 115),
        IM_COL32(190, 145, 245, 115),
        IM_COL32(125, 210, 115, 115),
        IM_COL32(110, 155, 235, 115)
    };
    if (showAllTracks) {
        for (int ti = 0; ti < static_cast<int>(song.tracks.size()); ++ti) {
            if (ti == activeTrackIndex) continue;
            ImU32 bgCol = kTrackPalette[ti % 8];
            for (const auto& n : song.tracks[ti].notes) {
                if (n.pitch < kMinPitch || n.pitch > kMaxPitch) continue;
                float x0 = tickToX(n.startTick);
                float x1 = std::max(x0 + 4.0f, tickToX(n.endTick()));
                float y0 = origin.y + (kMaxPitch - n.pitch) * rowHeight + 2.0f;
                float y1 = y0 + rowHeight - 4.0f;
                bool liveNow = isPlaying && (liveTick >= static_cast<double>(n.startTick) && liveTick <= static_cast<double>(n.endTick()));
                if (liveNow) {
                    dl->AddRectFilled(ImVec2(x0 - 1.5f, y0 - 1.5f), ImVec2(x1 + 1.5f, y1 + 1.5f),
                                      IM_COL32(255, 45, 65, 115), 3.5f);
                }
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                                  liveNow ? IM_COL32(238, 30, 48, 255) : bgCol, 2.5f);
                if (liveNow) {
                    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(255, 255, 255, 255), 2.5f, 0, 1.75f);
                }
            }
        }
    }

    // Draw active track notes + interaction (glows high-contrast crimson red when playing live!)
    int hitIdx = -1;
    bool hitRightEdge = false;
    for (int i = 0; i < static_cast<int>(trk.notes.size()); ++i) {
        const auto& n = trk.notes[i];
        if (n.pitch < kMinPitch || n.pitch > kMaxPitch) continue;
        float x0 = tickToX(n.startTick);
        float x1 = std::max(x0 + 6.0f, tickToX(n.endTick()));
        float y0 = origin.y + (kMaxPitch - n.pitch) * rowHeight + 1.0f;
        float y1 = y0 + rowHeight - 2.0f;
        bool liveNow = isPlaying && (liveTick >= static_cast<double>(n.startTick) && liveTick <= static_cast<double>(n.endTick()));
        if (liveNow) {
            dl->AddRectFilled(ImVec2(x0 - 2.0f, y0 - 2.0f), ImVec2(x1 + 2.0f, y1 + 2.0f),
                              IM_COL32(255, 40, 60, 125), 4.0f);
        }
        ImU32 col = liveNow ? IM_COL32(255, 28, 48, 255)
                            : (n.selected ? IM_COL32(0, 229, 255, 240)
                                          : IM_COL32(115 + n.velocity / 2, 75, 225, 230));
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col, 3.0f);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1),
                    liveNow ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 150),
                    3.0f, 0, liveNow ? 2.0f : 1.0f);
        if (hovered && mp.x >= x0 && mp.x <= x1 && mp.y >= y0 && mp.y <= y1) {
            hitIdx = i;
            hitRightEdge = (mp.x >= x1 - 7.0f);
        }
    }

    if (hovered) {
        // Right-click deletes note
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hitIdx >= 0) {
            pushUndoSnapshot(song);
            trk.notes.erase(trk.notes.begin() + hitIdx);
            modified = true;
        }
        // Left-click: select/drag existing, or add new note, or Shift-marquee select
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && mp.x > origin.x + labelW) {
            if (ImGui::GetIO().KeyShift) {
                marqueeActive_ = true; marqueeX0_ = mp.x; marqueeY0_ = mp.y;
            } else if (hitIdx >= 0) {
                pushUndoSnapshot(song);
                for (auto& n : trk.notes) n.selected = false;
                trk.notes[hitIdx].selected = true;
                dragNoteId_ = trk.notes[hitIdx].id;
                draggingResize_ = hitRightEdge;
                draggingMove_ = !hitRightEdge;
                audio.sendNoteOn(trk.engine, trk.channel, trk.notes[hitIdx].pitch, trk.notes[hitIdx].velocity);
            } else {
                pushUndoSnapshot(song);
                for (auto& n : trk.notes) n.selected = false;
                MidiNote n;
                n.id = song.allocateNoteId();
                n.startTick = xToSnapTick(mp.x);
                n.durationTicks = gridTicks;
                n.channel = trk.channel;
                n.pitch = yToPitch(mp.y);
                n.velocity = 100;
                n.selected = true;
                trk.notes.push_back(n);
                audio.sendNoteOn(trk.engine, trk.channel, n.pitch, n.velocity);
                modified = true;
            }
        }
    }

    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (draggingMove_ || draggingResize_) {
            for (auto& n : trk.notes) {
                if (n.id == dragNoteId_) {
                    if (draggingResize_) {
                        uint64_t endT = std::max(n.startTick + gridTicks, xToSnapTick(mp.x));
                        n.durationTicks = endT - n.startTick;
                    } else {
                        n.startTick = xToSnapTick(mp.x);
                        n.pitch = yToPitch(mp.y);
                    }
                    modified = true;
                    break;
                }
            }
        } else if (marqueeActive_) {
            dl->AddRectFilled(ImVec2(marqueeX0_, marqueeY0_), mp, IM_COL32(0, 229, 255, 40));
            dl->AddRect(ImVec2(marqueeX0_, marqueeY0_), mp, IM_COL32(0, 229, 255, 220));
        }
    } else {
        if (marqueeActive_) {
            float lx = std::min(marqueeX0_, mp.x), rx = std::max(marqueeX0_, mp.x);
            float ty = std::min(marqueeY0_, mp.y), by = std::max(marqueeY0_, mp.y);
            for (auto& n : trk.notes) {
                float nx = tickToX(n.startTick), ny = origin.y + (kMaxPitch - n.pitch) * rowHeight + rowHeight * 0.5f;
                n.selected = (nx >= lx && nx <= rx && ny >= ty && ny <= by);
            }
            marqueeActive_ = false;
        }
        if (draggingMove_ || draggingResize_) audio.sendAllNotesOff();
        draggingMove_ = draggingResize_ = false;
    }

    // Smooth Live Playhead Cursor + Live Camera Follow
    float playheadLocalX = labelW + (static_cast<float>(liveTick) / song.ppq) * pixelsPerBeat;
    float phX = origin.x + playheadLocalX;
    dl->AddLine(ImVec2(phX, origin.y), ImVec2(phX, origin.y + canvasH), IM_COL32(0, 255, 190, 240), 2.5f);

    if (pendingFocusView_) {
        pendingFocusView_ = false;
        ImGui::SetScrollX(0.0f);
        float targetY = static_cast<float>(kMaxPitch - focusPitch_) * rowHeight - ImGui::GetWindowHeight() * 0.45f;
        ImGui::SetScrollY(std::max(0.0f, targetY));
    } else if (followPlayhead && audio.sequencer().isPlaying()) {
        float viewW = ImGui::GetWindowWidth();
        float targetScrollX = std::max(0.0f, playheadLocalX - viewW * 0.30f);
        ImGui::SetScrollX(targetScrollX);
    }

    ImGui::EndChild();
    return modified;
}

} // namespace studio