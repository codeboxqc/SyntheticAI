#pragma once
#include "ai/libinfer_engine.hpp"
#include "audio/audio_engine.hpp"
#include "composer/LiveHelper.h"
#include "midi/midi_hardware.hpp"
#include "models/model_manager.hpp"
#include "piano/virtual_piano.hpp"
#include "platform/studio_paths.hpp"
#include "project/project_manager.hpp"
#include "training/note_trainer.hpp"
#include "ui/studio_ui.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace studio {

class StudioApp {
public:
    bool initialize();
    void run();
    void shutdown();

private:
    void createStarterDemoSong();
    void renderStartupLoadingOverlay(double nowSec, const std::string& headline,
                                     const std::string& subline, float progress01,
                                     bool allowSkipButton);
    void presentSplashStep(const std::string& stageMsg, float progress01);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    float dpiScale_ = 1.0f;
    bool running_ = false;
    bool isShutDown_ = false;
    double lastAutosaveSec_ = 0.0;
    double appStartSec_ = 0.0;
    StudioPaths paths_{};

    // Asynchronous AI model memory loader state (prevents black screen on startup!)
    std::thread startupLoaderThread_;
    std::atomic<bool> startupLoaderRunning_{false};
    std::atomic<bool> startupOverlayActive_{true};
    std::mutex startupMtx_;
    std::string startupModelName_;
    std::string startupStageText_ = "Initializing Studio Engine...";

    AudioEngine audio_;
    MidiHardwareIO midiHw_;
    ModelManager models_;
    LibInferEngine ai_;
    NoteByNoteTrainer trainer_;
    VirtualPiano piano_;
    StudioProject project_;
    studio::LiveHelper liveJam_;
    StudioUI ui_;

    // Thread-safe handoff from LiveHelper background threads to main UI thread
    std::mutex liveCallbackMtx_;
    MidiSong pendingLiveSong_{};
    bool hasPendingLiveSong_ = false;
    LiveJamStatus pendingLiveEvoStatus_{};
    bool hasPendingLiveEvo_ = false;
    std::atomic<bool> pendingLiveAllNotesOff_{false};
};

} // namespace studio
