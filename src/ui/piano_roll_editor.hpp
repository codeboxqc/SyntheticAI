#pragma once
#include "audio/audio_engine.hpp"
#include "midi/midi_types.hpp"
#include <deque>
#include <vector>

namespace studio {

class PianoRollEditor {
public:
    int activeTrackIndex = 0;
    int gridDenominator = 16; // 1, 2, 4, 8, 16, 32
    float pixelsPerBeat = 38.0f;
    float rowHeight = 14.0f;
    bool fitVertical = true;
    bool full88Range = false;
    bool followPlayhead = true;
    bool showAllTracks = true;

    void focusOnSong(const MidiSong& song);
    void pushUndoSnapshot(const MidiSong& song);
    bool undo(MidiSong& song);
    bool redo(MidiSong& song);
    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }

    // Returns true whenever the song was edited (so caller republishes lock-free sequencer snapshot!)
    bool renderImGui(MidiSong& song, AudioEngine& audio);

private:
    std::deque<MidiSong> undoStack_;
    std::deque<MidiSong> redoStack_;
    std::vector<MidiNote> clipboard_;

    uint64_t dragNoteId_ = 0;
    bool draggingMove_ = false;
    bool draggingResize_ = false;
    bool marqueeActive_ = false;
    float marqueeX0_ = 0, marqueeY0_ = 0;
    int transposeSemis_ = 0;
    bool pendingFocusView_ = false;
    int focusPitch_ = 64;
};

} // namespace studio
