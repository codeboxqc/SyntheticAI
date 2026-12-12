#pragma once
#include "audio/audio_engine.hpp"
#include "midi/midi_types.hpp"
#include "training/note_trainer.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <functional>
#include <unordered_map>
#include <vector>

namespace studio {

class VirtualPiano {
public:
    VirtualPiano();

    bool full88KeyMode = true;   // true = A0(21)..C8(108), false = compact octave window
    int baseOctave = 4;          // C4 = MIDI 60 for computer keyboard mapping
    int compactOctaves = 3;      // 3 octaves in compact mode
    uint8_t velocity = 100;
    uint8_t channel = 0;
    uint8_t gmProgram = 0;
    SynthEngineType engine = SynthEngineType::FluidSynth;
    bool sustainPedal = false;
    int16_t pitchBend = 0;
    uint8_t modWheel = 0;
    float volume = 1.0f;

    // Live MIDI recording directly from Virtual Piano
    bool recording = false;
    int recordTrackIndex = 0;

    // Callbacks invoked on user press/release
    std::function<void(uint8_t pitch, uint8_t vel)> onUserNoteOn;
    std::function<void(uint8_t pitch)> onUserNoteOff;

    void handleKeyEvent(const SDL_Event& ev, AudioEngine& audio, double nowSec, MidiSong* recSong);
    // True multi-touch support on touchscreens (play multi-finger chords & glissandos on Virtual Piano!)
    bool handleTouchEvent(const SDL_Event& ev, SDL_Window* window, AudioEngine& audio, double nowSec, MidiSong* recSong);
    void onExternalNoteOn(uint8_t pitch, uint8_t vel, AudioEngine& audio, double nowSec, MidiSong* recSong, bool playAudio = true);
    void onExternalNoteOff(uint8_t pitch, AudioEngine& audio, double nowSec, MidiSong* recSong, bool playAudio = true);
    void releaseAll(AudioEngine& audio);
    void renderImGui(AudioEngine& audio, const NoteByNoteTrainer& trainer, double nowSec, MidiSong* recSong);

    int lastPlayedPitch() const { return lastPitch_; }
    uint8_t lastPlayedVelocity() const { return lastVel_; }
    std::optional<ChordMatch> activeChord() const;
    int mapScancodeToMidi(SDL_Scancode sc) const;

    // Configurable QWERTY mapping (semitone offset from baseOctave*12 + 12)
    std::unordered_map<SDL_Scancode, int>& keyMap() { return keyMap_; }

private:
    void triggerNoteOn(uint8_t pitch, AudioEngine& audio, double nowSec, MidiSong* recSong);
    void triggerNoteOff(uint8_t pitch, AudioEngine& audio, double nowSec, MidiSong* recSong);

    struct CachedKeyRect { int pitch; float x0, y0, x1, y1; };
    std::vector<CachedKeyRect> lastWhites_;
    std::vector<CachedKeyRect> lastBlacks_;
    float lastCanvasX0_ = 0.0f, lastCanvasY0_ = 0.0f, lastCanvasX1_ = 0.0f, lastCanvasY1_ = 0.0f;
    std::unordered_map<SDL_FingerID, int> fingerPitch_;

    std::unordered_map<SDL_Scancode, int> keyMap_;
    std::array<bool, 128> userHeld_{};
    std::array<uint64_t, 128> recNoteStartTick_{};
    int mousePressedPitch_ = -1;
    int lastPitch_ = 60;
    uint8_t lastVel_ = 100;
};

} // namespace studio