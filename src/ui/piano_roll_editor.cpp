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

inline ImU32 scaleAlpha(ImU32 col, float alphaScale) {
    uint32_t a = static_cast<uint32_t>(std::clamp(((col >> 24) & 0xFF) * alphaScale, 0.0f, 255.0f));
    return (col & 0x00FFFFFFu) | (a << 24);
}

inline ImU32 modulateVel(uint8_t r, uint8_t g, uint8_t b, uint8_t vel, uint8_t a) {
    float k = 0.68f + 0.32f * (static_cast<float>(vel) / 127.0f);
    return IM_COL32(static_cast<int>(std::min(255.0f, r * k)),
                    static_cast<int>(std::min(255.0f, g * k)),
                    static_cast<int>(std::min(255.0f, b * k)), a);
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
    // Auto-select aesthetic horizontal density based on song length so notes never look stretched or cramped
    float totalBeats = std::max(8.0f, static_cast<float>(song.totalTicks()) / std::max<uint16_t>(1, song.ppq));
    if (totalBeats > 128.0f) pixelsPerBeat = 26.0f;
    else if (totalBeats > 48.0f) pixelsPerBeat = 34.0f;
    else pixelsPerBeat = 42.0f;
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
    uint64_t gridTicks = std::max<uint64_t>(1, (static_cast<uint64_t>(song.ppq) * 4) / static_cast<uint64_t>(gridDenominator));

    // --- Compact Single-Row Pro DAW Toolbar ---
    if (ImGui::SmallButton("Undo") && undo(song)) return true;
    ImGui::SameLine();
    if (ImGui::SmallButton("Redo") && redo(song)) return true;
    ImGui::SameLine();

    ImGui::SetNextItemWidth(165.0f);
    if (ImGui::BeginCombo("##prTrack", trk.name.c_str())) {
        for (int i = 0; i < static_cast<int>(song.tracks.size()); ++i) {
            std::string lbl = std::to_string(i + 1) + ": " + song.tracks[i].name +
                              " (" + std::to_string(song.tracks[i].notes.size()) + ")";
            if (ImGui::Selectable(lbl.c_str(), i == activeTrackIndex)) activeTrackIndex = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();

    static const int kGrids[] = {1, 2, 4, 8, 16, 32};
    static const char* kGridNames[] = {"1/1", "1/2", "1/4", "1/8", "1/16", "1/32"};
    int gIdx = 4;
    for (int i = 0; i < 6; ++i) if (kGrids[i] == gridDenominator) gIdx = i;
    ImGui::SetNextItemWidth(60.0f);
    if (ImGui::Combo("##prGrid", &gIdx, kGridNames, 6)) gridDenominator = kGrids[gIdx];
    ImGui::SameLine();

    ImGui::SetNextItemWidth(85.0f);
    ImGui::SliderFloat("##prZoomH", &pixelsPerBeat, 10.0f, 110.0f, "H %.0f");
    ImGui::SameLine();
    ImGui::Checkbox("Fit Screen", &fitVertical);
    ImGui::SameLine();
    if (!fitVertical) {
        ImGui::SetNextItemWidth(65.0f);
        ImGui::SliderFloat("##prRowH", &rowHeight, 8.0f, 24.0f, "V %.0f");
        ImGui::SameLine();
    }
    ImGui::Checkbox("88-Key", &full88Range);
    ImGui::SameLine();
    ImGui::Checkbox("All Tracks", &showAllTracks);
    ImGui::SameLine();
    ImGui::Checkbox("Follow", &followPlayhead);
    ImGui::SameLine();
    if (ImGui::SmallButton("Fit Song")) {
        float availW = std::max(280.0f, ImGui::GetContentRegionAvail().x - 64.0f);
        float songBeats = std::max(8.0f, static_cast<float>(song.totalTicks()) / std::max<uint16_t>(1, song.ppq) + 2.0f);
        pixelsPerBeat = std::clamp(availW / songBeats, 10.0f, 80.0f);
        fitVertical = true;
        pendingFocusView_ = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Edit Tools...")) ImGui::OpenPopup("##prEditTools");

    // Compact Pop-over Edit Menu (keeps canvas clean and full-height!)
    if (ImGui::BeginPopup("##prEditTools")) {
        if (ImGui::MenuItem("Quantize Track to Grid")) {
            pushUndoSnapshot(song);
            for (auto& n : trk.notes) n.startTick = ((n.startTick + gridTicks / 2) / gridTicks) * gridTicks;
            modified = true;
        }
        if (ImGui::MenuItem("Copy Selected Notes")) {
            clipboard_.clear();
            for (const auto& n : trk.notes) if (n.selected) clipboard_.push_back(n);
        }
        if (ImGui::MenuItem("Paste at Playhead", nullptr, false, !clipboard_.empty())) {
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
        if (ImGui::MenuItem("Delete Selected Notes")) {
            pushUndoSnapshot(song);
            trk.notes.erase(std::remove_if(trk.notes.begin(), trk.notes.end(), [](const MidiNote& n) { return n.selected; }), trk.notes.end());
            modified = true;
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(70.0f);
        ImGui::InputInt("Semitones", &transposeSemis_);
        if (ImGui::Button("Apply Transpose") && transposeSemis_ != 0) {
            pushUndoSnapshot(song);
            bool anySel = std::any_of(trk.notes.begin(), trk.notes.end(), [](const MidiNote& n) { return n.selected; });
            for (auto& n : trk.notes) {
                if (!anySel || n.selected)
                    n.pitch = static_cast<uint8_t>(std::clamp<int>(n.pitch + transposeSemis_, 21, 108));
            }
            modified = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Duplicate First 4 Bars")) {
            pushUndoSnapshot(song);
            uint64_t span = static_cast<uint64_t>(song.ppq) * 16;
            uint64_t endT = song.totalTicks();
            auto copy = trk.notes;
            for (auto n : copy) {
                if (n.startTick < span) { n.id = song.allocateNoteId(); n.startTick += endT; trk.notes.push_back(n); }
            }
            modified = true;
        }
        if (ImGui::MenuItem("Split LH / RH at C4")) {
            pushUndoSnapshot(song);
            MidiTrack lh = trk; lh.name = trk.name + " (LH)"; lh.notes.clear();
            std::vector<MidiNote> rh;
            for (const auto& n : trk.notes) (n.pitch < 60 ? lh.notes : rh).push_back(n);
            trk.notes = std::move(rh);
            if (!lh.notes.empty()) song.tracks.push_back(std::move(lh));
            modified = true;
        }
        if (ImGui::MenuItem("Merge Next Track", nullptr, false, activeTrackIndex + 1 < static_cast<int>(song.tracks.size()))) {
            pushUndoSnapshot(song);
            for (auto n : song.tracks[activeTrackIndex + 1].notes) { n.channel = trk.channel; trk.notes.push_back(n); }
            song.tracks.erase(song.tracks.begin() + activeTrackIndex + 1);
            modified = true;
        }
        int selVel = 100;
        bool hasSel = false;
        for (const auto& n : trk.notes) if (n.selected) { selVel = n.velocity; hasSel = true; break; }
        if (hasSel) {
            ImGui::Separator();
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::SliderInt("Selected Vel", &selVel, 1, 127)) {
                for (auto& n : trk.notes) if (n.selected) n.velocity = static_cast<uint8_t>(selVel);
                modified = true;
            }
        }
        ImGui::EndPopup();
    }

    // --- Compact Timeline Seek Bar (MM:SS / MM:SS) ---
    {
        auto& seq = audio.sequencer();
        float curSec = static_cast<float>(seq.currentSeconds());
        float durSec = std::max(0.1f, static_cast<float>(seq.durationSeconds()));
        int cm = static_cast<int>(curSec) / 60, cs = static_cast<int>(curSec) % 60;
        int dm = static_cast<int>(durSec) / 60, ds = static_cast<int>(durSec) % 60;
        char fmtBuf[64];
        std::snprintf(fmtBuf, sizeof(fmtBuf), "%02d:%02d / %02d:%02d", cm, cs, dm, ds);
        ImGui::SetNextItemWidth(std::max(180.0f, ImGui::GetContentRegionAvail().x - 4.0f));
        if (ImGui::SliderFloat("##prSeek", &curSec, 0.0f, durSec, fmtBuf)) {
            seq.seekSeconds(curSec);
        }
    }

    // --- Smart Vertical Range Calculation (fits ALL song pitches cleanly inside viewport!) ---
    int minPitch = 21, maxPitch = 108;
    if (!full88Range) {
        int lo = 108, hi = 21;
        auto scanNotes = [&](const std::vector<MidiNote>& ns) {
            for (const auto& n : ns) {
                if (n.pitch >= 21 && n.pitch <= 108) {
                    lo = std::min<int>(lo, n.pitch);
                    hi = std::max<int>(hi, n.pitch);
                }
            }
        };
        if (showAllTracks) {
            for (const auto& t : song.tracks) scanNotes(t.notes);
        } else {
            scanNotes(trk.notes);
        }
        if (lo > hi) {
            lo = 48; hi = 84; // Default 3 octaves around middle C
        } else {
            lo = std::max(21, lo - 3);
            hi = std::min(108, hi + 3);
            // Ensure at least 24 semitones (2 octaves) so rows aren't comically huge on sparse tracks
            while (hi - lo + 1 < 24) {
                if (lo > 21) lo--;
                if (hi - lo + 1 < 24 && hi < 108) hi++;
                if (lo == 21 && hi == 108) break;
            }
        }
        minPitch = lo;
        maxPitch = hi;
    }

    const int numRows = maxPitch - minPitch + 1;
    const float labelW = 54.0f;
    const float rulerH = 22.0f;

    // Reserve a tiny 26px margin at bottom for collapsible repair footer
    float childH = std::max(220.0f, ImGui::GetContentRegionAvail().y - 30.0f);
    ImGuiWindowFlags scrollFlags = ImGuiWindowFlags_HorizontalScrollbar;
    if (fitVertical) scrollFlags |= ImGuiWindowFlags_NoScrollbar;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.07f, 0.11f, 1.0f));
    ImGui::BeginChild("##pr_scroll", ImVec2(0, childH), true, scrollFlags);

    const float viewW = ImGui::GetWindowWidth();
    const float viewH = ImGui::GetWindowHeight();
    const float scrollbarPad = 16.0f; // Space for horizontal scrollbar at bottom
    const float effRowH = fitVertical
                              ? std::max(4.5f, (viewH - rulerH - scrollbarPad) / static_cast<float>(numRows))
                              : std::clamp(rowHeight, 8.0f, 26.0f);

    const float totalBeats = std::max(16.0f, static_cast<float>(song.totalTicks()) / std::max<uint16_t>(1, song.ppq) + 4.0f);
    const float canvasW = std::max(viewW, labelW + totalBeats * pixelsPerBeat);
    const float gridH = numRows * effRowH;
    const float canvasH = rulerH + gridH;

    ImVec2 origin = ImGui::GetCursorScreenPos();
    float scrollX = ImGui::GetScrollX();
    float scrollY = ImGui::GetScrollY();

    ImGui::InvisibleButton("##pr_canvas", ImVec2(canvasW, canvasH));
    bool hovered = ImGui::IsItemHovered();
    ImVec2 mp = ImGui::GetIO().MousePos;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float gridTop = origin.y + rulerH;
    const bool isPlaying = audio.sequencer().isPlaying();
    const double liveTick = isPlaying
                                ? secondsToSmoothTick(song, audio.sequencer().currentSeconds())
                                : static_cast<double>(audio.sequencer().currentTick());

    auto tickToX = [&](uint64_t t) { return origin.x + labelW + (static_cast<float>(t) / song.ppq) * pixelsPerBeat; };
    auto xToSnapTick = [&](float x) -> uint64_t {
        double beats = std::max(0.0, static_cast<double>(x - origin.x - labelW) / pixelsPerBeat);
        uint64_t raw = static_cast<uint64_t>(std::llround(beats * song.ppq));
        return (raw / gridTicks) * gridTicks;
    };
    auto yToPitch = [&](float y) -> uint8_t {
        int row = static_cast<int>((y - gridTop) / effRowH);
        return static_cast<uint8_t>(std::clamp(maxPitch - row, minPitch, maxPitch));
    };

    // 1. Alternating 4-beat bar phrasing columns (subtle DAW studio shading)
    int numBars = static_cast<int>(std::ceil(totalBeats / 4.0f));
    for (int bar = 0; bar < numBars; ++bar) {
        float bx0 = origin.x + labelW + bar * 4.0f * pixelsPerBeat;
        float bx1 = bx0 + 4.0f * pixelsPerBeat;
        ImU32 barBg = (bar % 2 == 0) ? IM_COL32(20, 24, 38, 255) : IM_COL32(16, 19, 31, 255);
        dl->AddRectFilled(ImVec2(bx0, gridTop), ImVec2(bx1, gridTop + gridH), barBg);
    }

    // 2. Pitch rows (soft black-key lane tint + crisp octave C dividers + active sounding lane highlight)
    for (int p = maxPitch; p >= minPitch; --p) {
        float y = gridTop + (maxPitch - p) * effRowH;
        int m = p % 12;
        bool blk = (m == 1 || m == 3 || m == 6 || m == 8 || m == 10);
        bool keySounding = isPlaying && audio.sequencer().isNoteActive(static_cast<uint8_t>(p));
        if (keySounding) {
            dl->AddRectFilled(ImVec2(origin.x + labelW, y), ImVec2(origin.x + canvasW, y + effRowH), IM_COL32(0, 210, 255, 28));
        } else if (blk) {
            dl->AddRectFilled(ImVec2(origin.x + labelW, y), ImVec2(origin.x + canvasW, y + effRowH), IM_COL32(6, 8, 16, 85));
        }
        // Highlight octave C boundaries cleanly
        ImU32 lineCol = (m == 0) ? IM_COL32(90, 115, 165, 130) : IM_COL32(42, 48, 72, 65);
        dl->AddLine(ImVec2(origin.x + labelW, y + effRowH), ImVec2(origin.x + canvasW, y + effRowH), lineCol, (m == 0) ? 1.2f : 1.0f);
    }

    // 3. Vertical Beat & Subdivision Grid Lines (auto-declutters sub-beat lines when zoomed out!)
    double gridStepBeats = 4.0 / gridDenominator;
    if (gridStepBeats * pixelsPerBeat < 9.0) gridStepBeats = 0.5;
    if (gridStepBeats * pixelsPerBeat < 9.0) gridStepBeats = 1.0;
    for (double b = 0.0; b <= totalBeats + 0.001; b += gridStepBeats) {
        float x = origin.x + labelW + static_cast<float>(b * pixelsPerBeat);
        bool isBar = std::abs(std::fmod(b, 4.0)) < 0.001;
        bool isBeat = std::abs(std::fmod(b, 1.0)) < 0.001;
        ImU32 gCol = isBar ? IM_COL32(75, 195, 235, 115) : (isBeat ? IM_COL32(75, 88, 130, 85) : IM_COL32(48, 56, 84, 42));
        dl->AddLine(ImVec2(x, gridTop), ImVec2(x, gridTop + gridH), gCol, isBar ? 1.3f : 1.0f);
    }

    // Modern Studio Track Palette (RGB triplets; alpha & brightness modulated by velocity!)
    struct Rgb { uint8_t r, g, b; };
    static constexpr Rgb kPalette[8] = {
        { 56, 189, 248}, // Sky Cyan
        {167, 139, 250}, // Electric Violet
        { 52, 211, 153}, // Mint Emerald
        {251, 191,  36}, // Warm Amber
        {244, 114, 182}, // Rose Pink
        { 96, 165, 250}, // Royal Blue
        { 45, 212, 191}, // Teal
        {251, 146,  60}  // Sunset Orange
    };

    // Helper: sleek, aesthetic DAW note capsule renderer (clean gap, subtle tail fade on long notes, velocity bar, glass sheen)
    auto drawAestheticNote = [&](const MidiNote& n, int trackIdx, bool isActiveTrack, bool isSelected, bool liveNow) {
        if (n.pitch < minPitch || n.pitch > maxPitch) return;
        float x0 = tickToX(n.startTick);
        float rawX1 = tickToX(n.endTick());
        // Always leave a crisp 2px articulation gap on the right so legato MIDI notes stay visually distinct & elegant!
        float w = std::max(5.0f, (rawX1 - x0) - 2.0f);
        float x1 = x0 + w;

        float padY = std::clamp(effRowH * 0.14f, 0.8f, 2.5f);
        float y0 = gridTop + (maxPitch - n.pitch) * effRowH + padY;
        float y1 = gridTop + (maxPitch - n.pitch + 1) * effRowH - padY;
        if (y1 - y0 < 3.0f) { y0 = gridTop + (maxPitch - n.pitch) * effRowH + 0.5f; y1 = y0 + std::max(3.0f, effRowH - 1.0f); }
        float h = y1 - y0;
        float rounding = std::min(4.0f, h * 0.35f);

        const Rgb base = kPalette[trackIdx % 8];
        uint8_t baseAlpha = isActiveTrack ? 235 : 105;

        // Live-playing luminous halo
        if (liveNow) {
            dl->AddRectFilled(ImVec2(x0 - 2.0f, y0 - 2.0f), ImVec2(x1 + 2.0f, y1 + 2.0f),
                              IM_COL32(255, 82, 118, isActiveTrack ? 120 : 75), rounding + 2.0f);
        }

        // Soft drop shadow for active track depth
        if (isActiveTrack && h >= 5.0f) {
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y0 + 1.5f), ImVec2(x1 + 1.0f, y1 + 1.5f),
                              IM_COL32(0, 0, 0, 85), rounding);
        }

        // Body fill: for long sustained MIDI notes (> 1.5 beats), render a sleek gradient that subtly tapers in opacity
        ImU32 bodyHead = liveNow ? IM_COL32(255, 72, 110, 255)
                                 : (isSelected ? IM_COL32(0, 232, 255, 245)
                                               : modulateVel(base.r, base.g, base.b, n.velocity, baseAlpha));
        bool longNote = (w > pixelsPerBeat * 1.4f);
        if (longNote && !liveNow) {
            ImU32 bodyTail = scaleAlpha(bodyHead, isActiveTrack ? 0.52f : 0.40f);
            dl->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(x1, y1), bodyHead, bodyTail, bodyTail, bodyHead);
        } else {
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), bodyHead, rounding);
        }

        // Crisp 3px attack/velocity head accent bar on the left (makes note onsets read like FL Studio / Logic Pro!)
        if (w >= 7.0f && h >= 4.0f) {
            float barW = std::min(3.5f, w * 0.25f);
            ImU32 accentCol = liveNow ? IM_COL32(255, 255, 255, 255)
                                      : (isSelected ? IM_COL32(230, 255, 255, 255)
                                                    : IM_COL32(std::min(255, base.r + 65), std::min(255, base.g + 65),
                                                               std::min(255, base.b + 65), isActiveTrack ? 250 : 140));
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + barW, y1), accentCol, rounding, ImDrawFlags_RoundCornersLeft);
        }

        // Subtle top glass specular highlight strip
        if (isActiveTrack && h >= 7.0f) {
            dl->AddRectFilled(ImVec2(x0 + 2.0f, y0 + 0.5f), ImVec2(x1 - 2.0f, y0 + 2.0f),
                              IM_COL32(255, 255, 255, liveNow ? 150 : 55), 1.0f);
        }

        // Subtle crisp outline
        ImU32 rim = liveNow ? IM_COL32(255, 255, 255, 245)
                            : (isSelected ? IM_COL32(255, 255, 255, 220)
                                          : IM_COL32(255, 255, 255, isActiveTrack ? 60 : 25));
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), rim, rounding, 0, liveNow ? 1.6f : 1.0f);

        // Clean note name text inside pill when there is room
        if (isActiveTrack && w >= 28.0f && h >= 11.0f) {
            std::string nm = MusicTheory::noteNameWithOctave(n.pitch);
            dl->AddText(ImVec2(x0 + 5.5f, y0 + (h - ImGui::GetFontSize()) * 0.5f),
                        IM_COL32(12, 16, 28, 230), nm.c_str());
        }
    };

    // 4. Draw background tracks first (ghosted, clean)
    if (showAllTracks) {
        for (int ti = 0; ti < static_cast<int>(song.tracks.size()); ++ti) {
            if (ti == activeTrackIndex) continue;
            for (const auto& n : song.tracks[ti].notes) {
                bool liveNow = isPlaying && (liveTick >= static_cast<double>(n.startTick) && liveTick <= static_cast<double>(n.endTick()));
                drawAestheticNote(n, ti, false, false, liveNow);
            }
        }
    }

    // 5. Draw active track notes + hit-test
    int hitIdx = -1;
    bool hitRightEdge = false;
    for (int i = 0; i < static_cast<int>(trk.notes.size()); ++i) {
        const auto& n = trk.notes[i];
        if (n.pitch < minPitch || n.pitch > maxPitch) continue;
        bool liveNow = isPlaying && (liveTick >= static_cast<double>(n.startTick) && liveTick <= static_cast<double>(n.endTick()));
        drawAestheticNote(n, activeTrackIndex, true, n.selected, liveNow);

        float x0 = tickToX(n.startTick);
        float x1 = x0 + std::max(5.0f, (tickToX(n.endTick()) - x0) - 2.0f);
        float y0 = gridTop + (maxPitch - n.pitch) * effRowH;
        float y1 = y0 + effRowH;
        if (hovered && mp.x >= x0 && mp.x <= x1 && mp.y >= y0 && mp.y <= y1) {
            hitIdx = i;
            hitRightEdge = (mp.x >= x1 - 7.0f);
        }
    }

    // 6. Mouse Interactions (Ruler seek + Note edit)
    const float pinnedKeyRight = origin.x + scrollX + labelW;
    const float pinnedRulerBottom = origin.y + scrollY + rulerH;
    if (hovered) {
        // Click on top bar ruler seeks playhead directly!
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && mp.y <= pinnedRulerBottom && mp.x > pinnedKeyRight) {
            uint64_t seekTick = xToSnapTick(mp.x);
            audio.sequencer().seekSeconds(song.tickToSeconds(seekTick));
        } else if (mp.y > pinnedRulerBottom && mp.x > pinnedKeyRight) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hitIdx >= 0) {
                pushUndoSnapshot(song);
                trk.notes.erase(trk.notes.begin() + hitIdx);
                modified = true;
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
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
            dl->AddRectFilled(ImVec2(marqueeX0_, marqueeY0_), mp, IM_COL32(0, 229, 255, 38));
            dl->AddRect(ImVec2(marqueeX0_, marqueeY0_), mp, IM_COL32(0, 229, 255, 220));
        }
    } else {
        if (marqueeActive_) {
            float lx = std::min(marqueeX0_, mp.x), rx = std::max(marqueeX0_, mp.x);
            float ty = std::min(marqueeY0_, mp.y), by = std::max(marqueeY0_, mp.y);
            for (auto& n : trk.notes) {
                float nx = tickToX(n.startTick), ny = gridTop + (maxPitch - n.pitch) * effRowH + effRowH * 0.5f;
                n.selected = (nx >= lx && nx <= rx && ny >= ty && ny <= by);
            }
            marqueeActive_ = false;
        }
        if (draggingMove_ || draggingResize_) audio.sendChannelNotesOff(trk.engine, trk.channel);
        draggingMove_ = draggingResize_ = false;
    }

    // 7. Live Playhead Glow Beam
    float playheadLocalX = labelW + (static_cast<float>(liveTick) / song.ppq) * pixelsPerBeat;
    float phX = origin.x + playheadLocalX;
    dl->AddRectFilled(ImVec2(phX - 3.0f, gridTop), ImVec2(phX + 3.0f, gridTop + gridH), IM_COL32(0, 255, 195, 36));
    dl->AddLine(ImVec2(phX, gridTop), ImVec2(phX, gridTop + gridH), IM_COL32(0, 255, 195, 245), 2.0f);

    // 8. Pinned Left Piano Key Strip (stays visible even when scrolling horizontally!)
    float keyX0 = origin.x + scrollX;
    float keyX1 = keyX0 + labelW;
    dl->AddRectFilled(ImVec2(keyX0, gridTop), ImVec2(keyX1, gridTop + gridH), IM_COL32(18, 21, 32, 255));
    for (int p = maxPitch; p >= minPitch; --p) {
        float y = gridTop + (maxPitch - p) * effRowH;
        int m = p % 12;
        bool blk = (m == 1 || m == 3 || m == 6 || m == 8 || m == 10);
        bool keySounding = isPlaying && audio.sequencer().isNoteActive(static_cast<uint8_t>(p));

        if (blk) {
            dl->AddRectFilled(ImVec2(keyX0, y), ImVec2(keyX1 - 1.0f, y + effRowH),
                              keySounding ? IM_COL32(255, 65, 105, 255) : IM_COL32(28, 32, 48, 255));
            dl->AddRectFilled(ImVec2(keyX0, y + 0.5f), ImVec2(keyX0 + labelW * 0.62f, y + effRowH - 0.5f),
                              keySounding ? IM_COL32(255, 90, 125, 255) : IM_COL32(14, 16, 26, 255), 1.5f);
        } else {
            dl->AddRectFilled(ImVec2(keyX0, y), ImVec2(keyX1 - 1.0f, y + effRowH),
                              keySounding ? IM_COL32(0, 225, 255, 255) : IM_COL32(226, 232, 245, 255));
        }
        dl->AddLine(ImVec2(keyX0, y + effRowH), ImVec2(keyX1, y + effRowH), IM_COL32(36, 42, 64, 180));
        if ((m == 0 && effRowH >= 6.5f) || (keySounding && effRowH >= 8.0f)) {
            std::string lbl = MusicTheory::noteNameWithOctave(static_cast<uint8_t>(p));
            float textY = y + std::max(0.0f, (effRowH - ImGui::GetFontSize()) * 0.5f);
            dl->AddText(ImVec2(keyX1 - 24.0f, textY),
                        keySounding ? IM_COL32(255, 255, 255, 255) : IM_COL32(28, 34, 54, 240), lbl.c_str());
        }
    }
    dl->AddLine(ImVec2(keyX1, origin.y), ImVec2(keyX1, gridTop + gridH), IM_COL32(0, 215, 255, 150), 1.5f);

    // 9. Pinned Top Bar/Beat Timeline Ruler
    float rulerY0 = origin.y + scrollY;
    float rulerY1 = rulerY0 + rulerH;
    dl->AddRectFilled(ImVec2(origin.x + scrollX, rulerY0), ImVec2(origin.x + scrollX + viewW, rulerY1), IM_COL32(14, 17, 28, 250));
    dl->AddLine(ImVec2(origin.x + scrollX, rulerY1), ImVec2(origin.x + scrollX + viewW, rulerY1), IM_COL32(0, 215, 255, 140), 1.0f);
    for (int bar = 0; bar <= numBars; ++bar) {
        float bx = origin.x + labelW + bar * 4.0f * pixelsPerBeat;
        if (bx < keyX1 - 20.0f || bx > origin.x + scrollX + viewW + 40.0f) continue;
        dl->AddLine(ImVec2(bx, rulerY0 + 3.0f), ImVec2(bx, rulerY1), IM_COL32(0, 225, 255, 180), 1.2f);
        char bTxt[16];
        std::snprintf(bTxt, sizeof(bTxt), "%d", bar + 1);
        dl->AddText(ImVec2(bx + 4.0f, rulerY0 + 4.0f), IM_COL32(190, 215, 245, 235), bTxt);
        // Subtle beat ticks inside bar
        if (pixelsPerBeat >= 22.0f) {
            for (int bt = 1; bt < 4; ++bt) {
                float btx = bx + bt * pixelsPerBeat;
                dl->AddLine(ImVec2(btx, rulerY1 - 6.0f), ImVec2(btx, rulerY1), IM_COL32(100, 120, 165, 130), 1.0f);
            }
        }
    }
    // Playhead chevron on top ruler
    if (phX >= keyX1) {
        dl->AddTriangleFilled(ImVec2(phX - 5.5f, rulerY0 + 3.0f), ImVec2(phX + 5.5f, rulerY0 + 3.0f),
                              ImVec2(phX, rulerY1 - 1.0f), IM_COL32(0, 255, 195, 255));
    }
    // Corner header box ("PITCH")
    dl->AddRectFilled(ImVec2(keyX0, rulerY0), ImVec2(keyX1, rulerY1), IM_COL32(20, 25, 40, 255));
    dl->AddText(ImVec2(keyX0 + 8.0f, rulerY0 + 4.0f), IM_COL32(130, 195, 235, 220), "KEYS");

    // 10. Auto-scroll & Focus Camera
    if (pendingFocusView_) {
        pendingFocusView_ = false;
        ImGui::SetScrollX(0.0f);
        if (!fitVertical) {
            float targetY = static_cast<float>(maxPitch - focusPitch_) * effRowH - viewH * 0.45f;
            ImGui::SetScrollY(std::max(0.0f, targetY));
        }
    } else if (followPlayhead && isPlaying) {
        float targetScrollX = std::max(0.0f, playheadLocalX - viewW * 0.30f);
        ImGui::SetScrollX(targetScrollX);
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    return modified;
}

} // namespace studio
