#pragma once
#include "ai/libinfer_engine.hpp"
#include "audio/audio_engine.hpp"
#include "composer/ai_composer.hpp"
#include "composer/LiveHelper.h"
#include "midi/midi_hardware.hpp"
#include "models/model_manager.hpp"
#include "piano/virtual_piano.hpp"
#include "platform/studio_paths.hpp"
#include "project/project_manager.hpp"
#include "training/note_trainer.hpp"
#include "ui/piano_roll_editor.hpp"
#include "ui/studio_theme.hpp"
#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace studio {

enum class StudioSection : int {
    Home = 0, AiComposer, MidiPlayer, VirtualPiano, NoteTraining,
    MidiEditor, InstrumentLibrary, AiInstrumentLab, AiMidiAnalyzer,
    ModelManager, AudioSettings, LiveAiJam, MidiHardware
};

class StudioUI {
public:
    StudioUI() = default;
    ~StudioUI();

    void initialize(AudioEngine& audio, ModelManager& models, LibInferEngine& ai,
                    NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& project,
                    const StudioPaths& paths, SDL_Window* window = nullptr,
                    LiveHelper* liveJam = nullptr);

    void shutdown(LibInferEngine& ai);

    void render(AudioEngine& audio, MidiHardwareIO& midiHw, ModelManager& models, LibInferEngine& ai,
                NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& project,
                double nowSec, float dpiScale);

    void syncSongToAudio(AudioEngine& audio, const MidiSong& song);
    void syncSongLive(AudioEngine& audio, const MidiSong& song);
    void onLiveSongUpdated(const MidiSong& song);
    void onLiveEvolutionNotified(const LiveJamStatus& status);
    void stopLiveJamIfActive();

private:
    void setStatus(const std::string& msg);
    void rescanSoundFonts(const AudioEngine& audio);
    bool rebuildCustomSoundFont(AudioEngine& audio, std::string& statusOut);
    void syncPianoToSongInstrument(AudioEngine& audio, VirtualPiano& piano, const MidiSong& song);
    void openMidiFileDialog(bool autoPlayAfterLoad = false);
    void pumpPendingMidiDialog(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& project);
    bool loadLocalModelEntry(ModelManager& models, LibInferEngine& ai, const ManagedModelEntry& m);
    void loadLocalModelEntryAsync(ModelManager& models, LibInferEngine& ai, const ManagedModelEntry& m);
    void startAsyncAiJob(LibInferEngine& ai, const std::string& label,
                         std::function<std::function<void(AudioEngine&, ModelManager&, StudioProject&)>()> workFn);
    void pumpCompletedAiJob(AudioEngine& audio, ModelManager& models, StudioProject& project);
    void renderHome(AudioEngine& audio, ModelManager& models, VirtualPiano& piano, StudioProject& proj);
    void renderAiComposer(AudioEngine& audio, LibInferEngine& ai, VirtualPiano& piano, StudioProject& proj);
    void renderMidiPlayer(AudioEngine& audio, StudioProject& proj);
    void renderVirtualPianoSection(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& proj, double nowSec);
    void renderNoteTraining(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& proj, double nowSec);
    void renderMidiEditor(AudioEngine& audio, StudioProject& proj);
    void renderInstrumentLibrary(AudioEngine& audio, VirtualPiano& piano, StudioProject& proj);
    void renderAiInstrumentLab(AudioEngine& audio, LibInferEngine& ai, VirtualPiano& piano, StudioProject& proj);
    void renderAiMidiAnalyzer(AudioEngine& audio, LibInferEngine& ai, VirtualPiano& piano, StudioProject& proj);
    void renderModelManager(ModelManager& models, LibInferEngine& ai);
    void renderAudioSettings(AudioEngine& audio, StudioProject& proj);
    void renderLiveAiJam(AudioEngine& audio, LibInferEngine& ai, NoteByNoteTrainer& trainer, StudioProject& proj, double nowSec);
    void renderLiveJamInstrumentAnimations(AudioEngine& audio, const MidiSong& song, double nowSec);
    void renderMidiHardware(AudioEngine& audio, MidiHardwareIO& midiHw, VirtualPiano& piano);
    void renderVisualizerWidget(const AudioTelemetry& telem, float height);

    StudioSection activeSection_ = StudioSection::Home;
    StudioThemeMode theme_ = StudioThemeMode::AnimeDark;
    PianoRollEditor pianoRoll_;
    StudioPaths paths_{};
    SDL_Window* sdlWindow_ = nullptr;

    // Native SDL3 Open-MIDI file dialog callback handoff
    std::mutex fileDlgMtx_;
    std::string pendingMidiOpenPath_;
    bool pendingMidiAutoPlay_ = false;

    // Workspace layout & auto-scroll preferences
    bool resetDockLayout_ = false;
    bool dockInitialized_ = false;
    bool autoScrollText_ = true;
    bool showActivityLog_ = true;
    bool scrollActivityToBottom_ = false;
    bool scrollChatToBottom_ = false;
    size_t lastDlLogCount_ = 0;
    size_t lastPracticeHistCount_ = 0;
    std::vector<std::string> activityLog_;

    // Background AI worker state (prevents UI freeze and allows instant Cancel / Quit)
    std::thread aiJobThread_;
    std::atomic<bool> aiJobRunning_{false};
    bool modelLoadingOverlayActive_ = false;
    std::string modelLoadingName_;
    std::mutex aiJobMtx_;
    std::string aiJobLabel_;
    std::function<void(AudioEngine&, ModelManager&, StudioProject&)> aiJobApplyFn_;

    // UI state buffers
    std::string statusBarMsg_ = "Ready. SDL3 Audio Engine running.";
    char filePathBuf_[512] = "exports/composition.mid";
    char sf2PathBuf_[512] = "sounds/FluidR3_GM.sf2";
    char projPathBuf_[512] = "projects/my_song.aimidi.json";
    char comparePathBuf_[512] = "";
    char composerPromptBuf_[1024] = "Create an emotional anime piano";
    char chatInputBuf_[512] = "What instruments and chords are used in this song?";
    char analyzerContPromptBuf_[512] = "";
    bool analyzerRandomInst_ = true;
    char instPromptBuf_[512] = "Create a warm vintage electric piano with dreamy chorus bell shimmer.";

    CompositionRequest compReq_{};
    bool hasLastAutoPlan_ = false;
    MidiAnalysisReport lastAnalysis_{};
    bool hasAnalysis_ = false;
    std::vector<std::pair<std::string, std::string>> chatHistory_;
    std::vector<MidiRepairSuggestion> repairSuggestions_;
    MidiComparisonReport lastCompare_{};
    bool hasCompare_ = false;

    OplPatch labOpl_{};
    CustomSynthPreset labSynth_{};
    int libSelectedProgram_ = 0;
    int libEngineFilter_ = 0;
    int libSelectedKind_ = 0;
    int libSelectedIndex_ = 0;
    char libSearchBuf_[128] = "";
    std::string pianoActiveInstrumentLabel_ = "Acoustic Grand Piano";
    std::vector<SoundFontFileInfo> availableSoundFonts_;
    std::vector<Sf2PresetInfo> loadedSf2Presets_;
    int selectedSf2Idx_ = -1;

    // Ear training & music theory state
    EarTrainingQuestion earQ_{};
    uint32_t earSeed_ = 42;
    int theoryRoot_ = 0;
    int theoryScaleIdx_ = 0;

    // Model manager settings & download confirmation modal
    int modelCtx_ = 4096;
    int modelKvIdx_ = 1; // Q8_0 default
    int modelManualNgl_ = -1;
    int pendingDownloadCatalogIdx_ = -1;
    bool openDownloadConfirmModal_ = false;
    bool openOverwriteConfirmModal_ = false;
    std::string pendingOverwritePath_;
    char inferCliBuf_[512] = "third_party/libinfer/build/infer_cli";
    char customModelUrlBuf_[1024] = "";
    char customModelNameBuf_[256] = "";
    char hfTokenBuf_[256] = "";

    std::vector<LibraryItem> libraryItems_;
    std::vector<AudioOutputDeviceInfo> audioDevices_;
    int audioDeviceIdx_ = 0;
    int audioSrIdx_ = 1; // 48000
    int audioBufIdx_ = 2; // 512

    // Menu 12: Live AI Jam (powered by LiveHelper Autonomous Live Jam Engine)
    LiveHelper* liveJam_ = nullptr;
    float liveJamEvolIntervalSec_ = 30.0f;
    int liveJamInstCount_ = 2; // Default 2: Lead + Support
    int liveJamEngineMode_ = 0; // 0=Auto Hybrid, 1=FluidSynth, 2=AdLib OPL3, 3=Custom Synth
    bool liveJamUseLlm_ = true;
    char liveJamPromptBuf_[1024] = "";
    char liveJamGenreOverrideBuf_[128] = "";
    float liveJamTempoOverride_ = 0.0f;
    int liveJamKeyIdx_ = 0; // 0 = Auto, 1..12 = C..B
    char liveJamScaleOverrideBuf_[64] = "";
    char liveJamSavePathBuf_[512] = "exports/live_jam_session.mid";
    CreativityConfig liveJamCreativity_ = CreativityConfig::Balanced();
    std::string liveJamSelfTestReport_;
    bool liveJamSelfTestRan_ = false;
    bool liveJamSelfTestPassed_ = false;

    // Smooth decay timers for Live Jam 5-instrument animations
    std::array<uint32_t, 16> prevChanTriggers_{};
    std::array<double, 16> chanLastHitTime_{};
    std::array<uint32_t, 5> prevDrumTriggers_{};
    std::array<double, 5> drumLastHitTime_{};

    // Menu 13: Hardware MIDI IN/OUT selection state
    int midiInSelectedIdx_ = 0;
    int midiOutSelectedIdx_ = 0;
    size_t lastMidiMonCount_ = 0;
};

} // namespace studio
