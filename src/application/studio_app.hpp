
#pragma once
#include "ai/libinfer_engine.hpp"
#include "audio/audio_engine.hpp"
#include "midi/midi_hardware.hpp"
#include "models/model_manager.hpp"
#include "piano/virtual_piano.hpp"
#include "platform/studio_paths.hpp"
#include "project/project_manager.hpp"
#include "training/note_trainer.hpp"
#include "ui/studio_ui.hpp"
#include <SDL3/SDL.h>

namespace studio {

class StudioApp {
public:
    bool initialize();
    void run();
    void shutdown();

private:
    void createStarterDemoSong();

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    float dpiScale_ = 1.0f;
    bool running_ = false;
    bool isShutDown_ = false;
    double lastAutosaveSec_ = 0.0;
    StudioPaths paths_{};

    AudioEngine audio_;
    MidiHardwareIO midiHw_;
    ModelManager models_;
    LibInferEngine ai_;
    NoteByNoteTrainer trainer_;
    VirtualPiano piano_;
    StudioProject project_;
    StudioUI ui_;
};

} // namespace studio