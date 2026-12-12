#include "ui/studio_ui.hpp"
#include "midi/midi_file.hpp"
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace studio {

namespace {

// Colored text that always word-wraps to the available panel width (never clips off the right edge)
void textColoredWrapped(const ImVec4& col, const char* fmt, ...) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    va_list args;
    va_start(args, fmt);
    ImGui::TextWrappedV(fmt, args);
    va_end(args);
    ImGui::PopStyleColor();
}

// Responsive SameLine: places the next widget on the same row ONLY if it fits inside the visible panel width
void flowSameLine(float estimatedNextItemWidth = 120.0f) {
    float windowVisibleX2 = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    float lastButtonX2 = ImGui::GetItemRectMax().x;
    float nextButtonX2 = lastButtonX2 + ImGui::GetStyle().ItemSpacing.x + estimatedNextItemWidth;
    if (nextButtonX2 < windowVisibleX2) {
        ImGui::SameLine();
    }
}

// Renders auto-scrolling (marquee) single-line text when constrained to a single-row bar (e.g. MainMenuBar)
void renderAutoScrollingSingleLine(const std::string& text, const ImVec4& color, double nowSec, bool autoScroll) {
    float availW = std::max(60.0f, ImGui::GetContentRegionAvail().x - 8.0f);
    ImVec2 textSz = ImGui::CalcTextSize(text.c_str());
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float lineH = ImGui::GetTextLineHeightWithSpacing();

    ImGui::InvisibleButton("##marquee_status", ImVec2(availW, lineH));
    if (ImGui::IsItemHovered() && textSz.x > availW) {
        ImGui::SetNextWindowSizeConstraints(ImVec2(260.0f, 0.0f), ImVec2(640.0f, 400.0f));
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(600.0f);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    float offsetX = 0.0f;
    if (autoScroll && textSz.x > availW) {
        float overflow = textSz.x - availW + 24.0f;
        // Smooth ping-pong scroll at ~45 px/s with brief pause at each end
        double travelSec = std::max(1.5, static_cast<double>(overflow) / 45.0);
        double pauseSec = 1.2;
        double cycle = 2.0 * (travelSec + pauseSec);
        double t = std::fmod(nowSec, cycle);
        if (t < pauseSec) {
            offsetX = 0.0f;
        } else if (t < pauseSec + travelSec) {
            offsetX = static_cast<float>((t - pauseSec) / travelSec) * overflow;
        } else if (t < 2.0 * pauseSec + travelSec) {
            offsetX = overflow;
        } else {
            offsetX = (1.0f - static_cast<float>((t - (2.0 * pauseSec + travelSec)) / travelSec)) * overflow;
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(pos, ImVec2(pos.x + availW, pos.y + lineH), true);
    dl->AddText(ImVec2(pos.x - offsetX, pos.y + (lineH - textSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(color), text.c_str());
    dl->PopClipRect();
}

} // namespace

void StudioUI::setStatus(const std::string& msg) {
    statusBarMsg_ = msg;
    if (!msg.empty() && (activityLog_.empty() || activityLog_.back() != msg)) {
        activityLog_.push_back(msg);
        if (activityLog_.size() > 150) {
            activityLog_.erase(activityLog_.begin(),
                               activityLog_.begin() + static_cast<std::ptrdiff_t>(activityLog_.size() - 150));
        }
        scrollActivityToBottom_ = true;
    }
}

StudioUI::~StudioUI() {
    liveJamActive_ = false;
    if (liveJamThread_.joinable()) liveJamThread_.join();
    if (aiJobThread_.joinable()) aiJobThread_.join();
}

void StudioUI::shutdown(LibInferEngine& ai) {
    liveJamActive_ = false;
    ai.cancelGeneration();
    if (liveJamThread_.joinable()) liveJamThread_.join();
    if (aiJobThread_.joinable()) aiJobThread_.join();
}

bool StudioUI::loadLocalModelEntry(ModelManager& models, LibInferEngine& ai, const ManagedModelEntry& m) {
    InferConfig cfg;
    cfg.modelPath = m.meta.filePath;
    cfg.inferCliPath = inferCliBuf_;
    cfg.contextLength = static_cast<uint32_t>(modelCtx_);
    cfg.kvQuant = static_cast<KvCacheQuant>(modelKvIdx_);
    cfg.gpuLayers = modelManualNgl_;
    std::string err;
    if (ai.loadModel(cfg, m.meta, m.estimate, err)) {
        models.markModelLoaded(m.meta.filePath, true);
        paths_.saveLastModelPath(m.meta.filePath);
        setStatus("Loaded GGUF: " + m.meta.fileName + " (" + m.meta.architecture + "/" + m.meta.quantization + ")");
        return true;
    }
    setStatus("Failed to load " + m.meta.fileName + ": " + err);
    return false;
}

void StudioUI::startAsyncAiJob(
    LibInferEngine& ai, const std::string& label,
    std::function<std::function<void(AudioEngine&, ModelManager&, StudioProject&)>()> workFn) {
    if (aiJobRunning_.exchange(true, std::memory_order_acq_rel)) {
        setStatus("AI is already running — click Cancel AI first.");
        return;
    }
    if (aiJobThread_.joinable()) aiJobThread_.join();
    {
        std::lock_guard<std::mutex> lk(aiJobMtx_);
        aiJobLabel_ = label;
        aiJobApplyFn_ = nullptr;
    }
    setStatus("AI Working: " + label + "...");
    aiJobThread_ = std::thread([this, &ai, fn = std::move(workFn)]() {
        (void)ai;
        auto applyFn = fn();
        {
            std::lock_guard<std::mutex> lk(aiJobMtx_);
            aiJobApplyFn_ = std::move(applyFn);
        }
        aiJobRunning_.store(false, std::memory_order_release);
    });
}

void StudioUI::pumpCompletedAiJob(AudioEngine& audio, ModelManager& models, StudioProject& project) {
    if (aiJobRunning_.load(std::memory_order_acquire)) return;
    std::function<void(AudioEngine&, ModelManager&, StudioProject&)> applyFn;
    {
        std::lock_guard<std::mutex> lk(aiJobMtx_);
        if (aiJobApplyFn_) {
            applyFn = std::move(aiJobApplyFn_);
            aiJobApplyFn_ = nullptr;
        }
    }
    if (applyFn) applyFn(audio, models, project);
}

void StudioUI::openMidiFileDialog(bool autoPlayAfterLoad) {
    {
        std::lock_guard<std::mutex> lk(fileDlgMtx_);
        pendingMidiAutoPlay_ = autoPlayAfterLoad;
    }
    static const SDL_DialogFileFilter kFilters[] = {
        {"MIDI Files (*.mid, *.midi)", "mid;midi"},
        {"All Files", "*"}
    };
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* filelist, int /*filter*/) {
            auto* self = static_cast<StudioUI*>(userdata);
            if (!self || !filelist || !filelist[0]) return;
            std::lock_guard<std::mutex> lk(self->fileDlgMtx_);
            self->pendingMidiOpenPath_ = filelist[0];
        },
        this, sdlWindow_, kFilters, 2, paths_.dataRoot.string().c_str(), false);
}

void StudioUI::syncPianoToSongInstrument(AudioEngine& audio, VirtualPiano& piano, const MidiSong& song) {
    // Adopt the first melodic track's GM instrument & synth engine so live piano matches the loaded MIDI song
    for (const auto& t : song.tracks) {
        if (t.channel != 9 && !t.notes.empty()) {
            piano.gmProgram = t.program;
            piano.engine = t.engine;
            piano.channel = t.channel;
            audio.sendProgramChange(piano.engine, piano.channel, piano.gmProgram);
            return;
        }
    }
    if (!song.tracks.empty()) {
        piano.gmProgram = song.tracks[0].program;
        piano.engine = song.tracks[0].engine;
        piano.channel = song.tracks[0].channel;
        audio.sendProgramChange(piano.engine, piano.channel, piano.gmProgram);
    }
}

void StudioUI::pumpPendingMidiDialog(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& project) {
    std::string chosen;
    bool autoPlay = false;
    {
        std::lock_guard<std::mutex> lk(fileDlgMtx_);
        if (pendingMidiOpenPath_.empty()) return;
        chosen = std::move(pendingMidiOpenPath_);
        pendingMidiOpenPath_.clear();
        autoPlay = pendingMidiAutoPlay_;
        pendingMidiAutoPlay_ = false;
    }
    std::snprintf(filePathBuf_, sizeof(filePathBuf_), "%s", chosen.c_str());
    std::string err;
    if (MidiFileIO::load(chosen, project.song, err)) {
        syncSongToAudio(audio, project.song);
        syncPianoToSongInstrument(audio, piano, project.song);
        pianoRoll_.focusOnSong(project.song);
        trainer.prepareFromSong(project.song);
        if (autoPlay) {
            audio.sequencer().restart();
            setStatus("Loaded & playing MIDI live (" + std::string(gmInstrumentNames()[piano.gmProgram]) + "): " + project.song.title);
        } else {
            setStatus("Loaded MIDI (" + std::string(gmInstrumentNames()[piano.gmProgram]) + "): " + project.song.title);
        }
    } else {
        setStatus("Failed to load MIDI: " + err);
    }
}

void StudioUI::initialize(AudioEngine& audio, ModelManager& models, LibInferEngine& ai,
                          NoteByNoteTrainer& trainer, VirtualPiano& /*piano*/, StudioProject& project,
                          const StudioPaths& paths, SDL_Window* window) {
    paths_ = paths;
    sdlWindow_ = window;
    audioDevices_ = audio.listPlaybackDevices();
    std::snprintf(inferCliBuf_, sizeof(inferCliBuf_), "%s", paths_.inferCliPath.c_str());
    std::snprintf(filePathBuf_, sizeof(filePathBuf_), "%s", (paths_.exportsDir / "composition.mid").string().c_str());
    std::snprintf(sf2PathBuf_, sizeof(sf2PathBuf_), "%s",
                  (audio.hasSoundFont() ? audio.soundFontPath() : (paths_.soundsDir / "FluidR3_GM.sf2").string()).c_str());
    std::snprintf(projPathBuf_, sizeof(projPathBuf_), "%s", (paths_.projectsDir / "my_song.aimidi.json").string().c_str());
    rescanSoundFonts(audio);

    labOpl_ = audio.instruments().getGmOplPatch(4);
    labSynth_ = audio.instruments().getGmCustomPreset(4);
    earQ_ = NoteByNoteTrainer::generateEarQuestion(EarTrainingQuestion::Kind::Chord, earSeed_++);
    libraryItems_ = ProjectManager::scanLibrary(paths_.projectsDir.string());

    std::string tok = models.huggingFaceToken();
    if (!tok.empty()) {
        std::snprintf(hfTokenBuf_, sizeof(hfTokenBuf_), "%s", tok.c_str());
    }

    syncSongToAudio(audio, project.song);
    trainer.prepareFromSong(project.song);

    // Default Live AI Jam plan autonomously inferred from default Mozart + Beethoven prompt
    liveJamPlan_ = AiComposer::planLiveJamFromPrompt(ai, liveJamPromptBuf_, false);
    if (!audio.isStreamOpen()) {
        setStatus("AUDIO WARNING: Could not open audio device (" + audio.lastError() + ") — pick a device in 11. AUDIO SETTINGS.");
    } else if (ai.isModelLoaded()) {
        setStatus("Ready (" + audio.activeAudioDriver() + " / " + audio.activeDeviceName() + "). Auto-loaded AI: " + ai.activeMeta().fileName);
    } else {
        setStatus("Ready (" + audio.activeAudioDriver() + " / " + audio.activeDeviceName() + ").");
    }
}

void StudioUI::rescanSoundFonts(const AudioEngine& audio) {
    std::vector<std::string> dirs = {
        (paths_.exeDir / "sounds").string(),
        paths_.soundsDir.string(),
        (paths_.dataRoot / "sounds").string()
    };
    availableSoundFonts_ = AudioEngine::scanSoundFonts(dirs);
    loadedSf2Presets_ = audio.listLoadedSoundFontPresets();
    selectedSf2Idx_ = -1;
    std::error_code ec;
    auto curCanon = audio.soundFontPath().empty() ? std::filesystem::path{}
                                                  : std::filesystem::weakly_canonical(audio.soundFontPath(), ec);
    for (int i = 0; i < static_cast<int>(availableSoundFonts_.size()); ++i) {
        auto pCanon = std::filesystem::weakly_canonical(availableSoundFonts_[i].path, ec);
        if (!curCanon.empty() && pCanon == curCanon) {
            selectedSf2Idx_ = i;
            break;
        }
    }
}

bool StudioUI::rebuildCustomSoundFont(AudioEngine& audio, std::string& statusOut) {
    namespace fs = std::filesystem;
    fs::path exeSounds = paths_.exeDir / "sounds";
    fs::path outPath = exeSounds / "custom.sf2";
    std::string err;
    if (!audio.instruments().exportCustomSoundFont(outPath.string(), err)) {
        statusOut = "Failed to build custom.sf2: " + err;
        return false;
    }
    // Also mirror into dataRoot/sounds/custom.sf2 if distinct so both locations stay in sync
    std::error_code ec;
    if (fs::weakly_canonical(exeSounds, ec) != fs::weakly_canonical(paths_.soundsDir, ec)) {
        fs::create_directories(paths_.soundsDir, ec);
        fs::copy_file(outPath, paths_.soundsDir / "custom.sf2", fs::copy_options::overwrite_existing, ec);
    }
    // If custom.sf2 is already the active SoundFont in FluidSynth, reload it seamlessly
    if (audio.hasSoundFont() && fs::path(audio.soundFontPath()).filename() == "custom.sf2") {
        std::string reloadErr;
        audio.loadSoundFont(outPath.string(), reloadErr);
    }
    rescanSoundFonts(audio);
    size_t totalCustom = audio.instruments().userCustomPresets().size() + audio.instruments().userOplPatches().size();
    statusOut = "Updated custom.sf2 (" + std::to_string(totalCustom) + " instruments) at " + outPath.string();
    return true;
}

void StudioUI::syncSongToAudio(AudioEngine& audio, const MidiSong& song) {
    audio.sendAllNotesOff();
    audio.sequencer().compileAndPublish(song);
    hasAnalysis_ = false;
}

void StudioUI::syncSongLive(AudioEngine& audio, const MidiSong& song) {
    // Glitch-free live update during playback: NEVER calls AllNotesOff or clears reverb/delay/chorus FX buffers!
    for (const auto& t : song.tracks) {
        audio.sendProgramChange(t.engine, t.channel, t.program);
        uint8_t ccVol = static_cast<uint8_t>(std::clamp(t.volume * 127.0f, 0.0f, 127.0f));
        audio.sendControlChange(t.engine, t.channel, 7, ccVol);
    }
    audio.sequencer().compileAndPublish(song);
    hasAnalysis_ = false;
}

void StudioUI::renderVisualizerWidget(const AudioTelemetry& telem, float height) {
    ImGui::TextWrapped("Live Stereo Waveform & 32-Band Spectrum | Peak L: %.2f  R: %.2f | Audio Callback: %.1f us",
                       telem.peakL, telem.peakR, telem.callbackUs);
    ImGui::Columns(2, nullptr, false);
    ImGui::PlotLines("##waveL", telem.waveL.data(), AudioTelemetry::kWaveSize, 0, "Stereo Wave (L)", -1.0f, 1.0f, ImVec2(-1, height));
    ImGui::NextColumn();
    ImGui::PlotHistogram("##spec", telem.spectrum.data(), AudioTelemetry::kBins, 0, "Frequency Spectrum", 0.0f, 1.0f, ImVec2(-1, height));
    ImGui::Columns(1);
    ImGui::ProgressBar(std::clamp(telem.peakL, 0.0f, 1.0f), ImVec2(ImGui::GetContentRegionAvail().x * 0.48f, 10), "L");
    ImGui::SameLine();
    ImGui::ProgressBar(std::clamp(telem.peakR, 0.0f, 1.0f), ImVec2(-1, 10), "R");
}

void StudioUI::render(AudioEngine& audio, MidiHardwareIO& midiHw, ModelManager& models, LibInferEngine& ai,
                      NoteByNoteTrainer& trainer, VirtualPiano& piano, StudioProject& project,
                      double nowSec, float dpiScale) {
    pumpCompletedAiJob(audio, models, project);
    pumpPendingMidiDialog(audio, trainer, piano, project);
    pumpLiveJam(audio, ai, project);

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGuiID dockspaceId = ImGui::GetID("StudioMainDockSpace");

    // Automatically dock Navigation (left) + Studio Workspace (main); keep Live Virtual Piano compact & floating
    if (!dockInitialized_ || resetDockLayout_) {
        dockInitialized_ = true;
        ImGuiDockNode* existingNode = ImGui::DockBuilderGetNode(dockspaceId);
        if (resetDockLayout_ || !existingNode || !existingNode->IsSplitNode()) {
            resetDockLayout_ = false;
            ImGui::DockBuilderRemoveNode(dockspaceId);
            ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockspaceId, viewport->WorkSize);

            ImGuiID dockMain = dockspaceId;
            ImGuiID dockLeft = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.165f, nullptr, &dockMain);

            ImGui::DockBuilderDockWindow("Navigation", dockLeft);
            ImGui::DockBuilderDockWindow("Studio Workspace", dockMain);
            ImGui::DockBuilderFinish(dockspaceId);
        }
    }

    ImGui::DockSpaceOverViewport(dockspaceId, viewport);

    // Main Top Menu Bar
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open MIDI File (.mid/.midi)...")) {
                openMidiFileDialog(true);
            }
            if (ImGui::MenuItem("New Song")) {
                project.song = MidiSong{};
                project.song.tracks.push_back({"Grand Piano", 0, 0, SynthEngineType::FluidSynth});
                syncSongToAudio(audio, project.song);
                setStatus("Created new empty song.");
            }
            if (ImGui::MenuItem("Save Project (.aimidi.json)")) {
                std::string err;
                if (ProjectManager::saveProject(project, projPathBuf_, err)) {
                    libraryItems_ = ProjectManager::scanLibrary(paths_.projectsDir.string());
                    setStatus("Saved project to " + std::string(projPathBuf_));
                } else setStatus(err);
            }
            if (ImGui::MenuItem("Export MIDI (Save As)")) {
                if (std::filesystem::exists(filePathBuf_)) {
                    pendingOverwritePath_ = filePathBuf_;
                    openOverwriteConfirmModal_ = true;
                } else {
                    std::string err;
                    setStatus(MidiFileIO::saveAs(project.song, filePathBuf_, err)
                                  ? ("Exported MIDI to " + std::string(filePathBuf_)) : err);
                }
            }
            if (ImGui::MenuItem("Recover Autosave", nullptr, false, ProjectManager::hasAutosave(paths_.projectsDir.string()))) {
                std::string err;
                if (ProjectManager::loadAutosave(paths_.projectsDir.string(), project, err)) {
                    audio.effects().setParams(project.effects);
                    syncSongToAudio(audio, project.song);
                    setStatus("Recovered autosaved project!");
                } else setStatus(err);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Auto-Scroll Long Text & Logs", nullptr, &autoScrollText_);
            ImGui::MenuItem("Show Workspace Activity Log", nullptr, &showActivityLog_);
            if (ImGui::MenuItem("Reset Workspace Dock Layout")) {
                resetDockLayout_ = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Theme")) {
            if (ImGui::MenuItem("Anime Neon Dark", nullptr, theme_ == StudioThemeMode::AnimeDark)) {
                theme_ = StudioThemeMode::AnimeDark; applyStudioTheme(theme_, dpiScale);
            }
            if (ImGui::MenuItem("Studio Light", nullptr, theme_ == StudioThemeMode::StudioLight)) {
                theme_ = StudioThemeMode::StudioLight; applyStudioTheme(theme_, dpiScale);
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        // Always-visible Top Transport Controls (Play / Pause, Stop, Loop, Load MIDI, Panic)
        {
            auto& seq = audio.sequencer();
            bool playing = seq.isPlaying();
            ImGui::PushStyleColor(ImGuiCol_Button, playing ? ImVec4(0.85f, 0.45f, 0.12f, 1.0f) : ImVec4(0.14f, 0.62f, 0.34f, 1.0f));
            if (ImGui::SmallButton(playing ? "Pause##top" : "Play##top")) {
                if (playing) seq.pause();
                else seq.play();
            }
            ImGui::PopStyleColor();
            if (ImGui::SmallButton("Stop##top")) {
                liveJamActive_ = false;
                seq.stop();
                audio.sendAllNotesOff();
            }
            bool lp = seq.isLooping();
            if (ImGui::Checkbox("Loop##top", &lp)) {
                seq.setLoop(lp, 0.0, seq.durationSeconds());
            }
            if (ImGui::SmallButton("Load MIDI##top")) {
                openMidiFileDialog(true);
            }
            if (ImGui::SmallButton("Panic##top")) {
                piano.releaseAll(audio);
                audio.sendAllNotesOff();
                midiHw.sendAllNotesOff();
            }
        }
        ImGui::Separator();
        std::string topMsg = "SDL3 AI MIDI STUDIO  |  " +
                             (models.isDownloading() ? models.downloadStatus() : statusBarMsg_);
        renderAutoScrollingSingleLine(topMsg, ImVec4(0.0f, 0.9f, 1.0f, 1.0f), nowSec, autoScrollText_);
        ImGui::EndMainMenuBar();
    }

    // Left Navigation Sidebar (13 Sections)
    ImGui::Begin("Navigation");
    static const char* kNavNames[13] = {
        "1. HOME", "2. AI COMPOSER", "3. MIDI PLAYER", "4. VIRTUAL PIANO",
        "5. NOTE-BY-NOTE TRAINING", "6. MIDI EDITOR", "7. INSTRUMENT LIBRARY",
        "8. AI INSTRUMENT LAB", "9. AI MIDI ANALYZER", "10. MODEL MANAGER",
        "11. AUDIO SETTINGS", "12. LIVE AI JAM", "13. MIDI HARDWARE"
    };
    for (int i = 0; i < 13; ++i) {
        bool sel = (static_cast<int>(activeSection_) == i);
        if (ImGui::Selectable(kNavNames[i], sel, 0, ImVec2(0, 28))) activeSection_ = static_cast<StudioSection>(i);
    }
    ImGui::Separator();
    ImGui::TextWrapped("Song: %s", project.song.title.c_str());
    ImGui::TextWrapped("Tracks: %zu | %.0f BPM", project.song.tracks.size(), project.song.initialBpm());
    textColoredWrapped(ai.isModelLoaded() ? ImVec4(0.2f, 1.0f, 0.55f, 1.0f) : ImVec4(1.0f, 0.72f, 0.25f, 1.0f),
                       "AI: %s", ai.isModelLoaded() ? ai.activeMeta().fileName.c_str() : "No GGUF Loaded");
    {
        auto navLocals = models.localModels();
        if (navLocals.size() > 1) {
            int curIdx = -1;
            for (int i = 0; i < static_cast<int>(navLocals.size()); ++i) {
                if (navLocals[i].loaded) { curIdx = i; break; }
            }
            const char* preview = (curIdx >= 0) ? navLocals[curIdx].meta.fileName.c_str() : "Select Model...";
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##navModelSwitch", preview)) {
                for (int i = 0; i < static_cast<int>(navLocals.size()); ++i) {
                    bool sel = (i == curIdx);
                    if (ImGui::Selectable(navLocals[i].meta.fileName.c_str(), sel)) {
                        loadLocalModelEntry(models, ai, navLocals[i]);
                    }
                }
                ImGui::EndCombo();
            }
        }
    }
    if (models.isDownloading()) {
        ImGui::ProgressBar(models.downloadProgress(), ImVec2(-1, 14));
        ImGui::TextWrapped("%.1f MiB/s", models.downloadSpeedMBps());
    }
    ImGui::End();

    // Main Docked Workspace Panel — wrapped text + horizontal/vertical scrolling + auto-scroll feed
    ImGui::Begin("Studio Workspace", nullptr, ImGuiWindowFlags_HorizontalScrollbar);

    // Wrapped Status & Auto-Scroll Control Strip inside Studio Workspace so long messages are ALWAYS visible
    {
        ImGui::Checkbox("Auto-Scroll Text", &autoScrollText_);
        ImGui::SameLine();
        ImGui::Checkbox("Activity Log", &showActivityLog_);
        if (showActivityLog_) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy Log")) {
                std::string all;
                for (const auto& l : activityLog_) all += l + "\n";
                for (const auto& dl : models.downloadLogs()) all += "[Downloader] " + dl + "\n";
                ImGui::SetClipboardText(all.c_str());
                setStatus("Copied activity log to clipboard.");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) {
                activityLog_.clear();
            }
        }
        if (aiJobRunning_.load(std::memory_order_acquire)) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.18f, 0.25f, 1.0f));
            if (ImGui::SmallButton("Cancel AI")) {
                ai.cancelGeneration();
                setStatus("Cancelling AI inference...");
            }
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        const std::string& activeBanner = models.isDownloading() ? models.downloadStatus() : statusBarMsg_;
        textColoredWrapped(ImVec4(0.35f, 0.92f, 1.0f, 1.0f), "%s", activeBanner.c_str());
        ImGui::Separator();
    }

    // Reserve space at bottom for optional auto-scrolling activity log
    float logReserveH = showActivityLog_ ? 78.0f : 0.0f;
    ImGui::BeginChild("##workspaceMainScroll", ImVec2(0, -logReserveH), false, ImGuiWindowFlags_HorizontalScrollbar);

    switch (activeSection_) {
        case StudioSection::Home:              renderHome(audio, models, piano, project); break;
        case StudioSection::AiComposer:        renderAiComposer(audio, ai, project); break;
        case StudioSection::MidiPlayer:        renderMidiPlayer(audio, project); break;
        case StudioSection::VirtualPiano:      renderVirtualPianoSection(audio, trainer, piano, project, nowSec); break;
        case StudioSection::NoteTraining:      renderNoteTraining(audio, trainer, piano, project, nowSec); break;
        case StudioSection::MidiEditor:        renderMidiEditor(audio, project); break;
        case StudioSection::InstrumentLibrary: renderInstrumentLibrary(audio, piano, project); break;
        case StudioSection::AiInstrumentLab:   renderAiInstrumentLab(audio, ai, piano, project); break;
        case StudioSection::AiMidiAnalyzer:    renderAiMidiAnalyzer(audio, ai, project); break;
        case StudioSection::ModelManager:      renderModelManager(models, ai); break;
        case StudioSection::AudioSettings:     renderAudioSettings(audio, project); break;
        case StudioSection::LiveAiJam:         renderLiveAiJam(audio, ai, project); break;
        case StudioSection::MidiHardware:      renderMidiHardware(audio, midiHw, piano); break;
    }

    ImGui::EndChild();

    // Auto-Scrolling Workspace Activity & Download Log Strip (click any line to copy to clipboard!)
    if (showActivityLog_) {
        ImGui::BeginChild("##workspaceActivityLog", ImVec2(0, 0), true);
        int logId = 0;
        for (const auto& line : activityLog_) {
            ImGui::PushID(logId++);
            if (ImGui::Selectable(("> " + line).c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                ImGui::SetClipboardText(line.c_str());
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy to clipboard");
            ImGui::PopID();
        }
        auto dlLogs = models.downloadLogs();
        bool newDlLog = (dlLogs.size() != lastDlLogCount_);
        lastDlLogCount_ = dlLogs.size();
        for (const auto& dl : dlLogs) {
            ImGui::PushID(logId++);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.65f, 0.88f, 1.0f, 1.0f));
            if (ImGui::Selectable(("[Downloader] " + dl).c_str(), false)) {
                ImGui::SetClipboardText(dl.c_str());
            }
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy to clipboard");
            ImGui::PopID();
        }
        if (autoScrollText_ && (scrollActivityToBottom_ || newDlLog || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 12.0f)) {
            ImGui::SetScrollHereY(1.0f);
        }
        scrollActivityToBottom_ = false;
        ImGui::EndChild();
    }

    ImGui::End();

    // Compact Floating Live Virtual Piano (restored small piano window; still dockable if dragged)
    if (activeSection_ != StudioSection::VirtualPiano) {
        ImGui::SetNextWindowSize(ImVec2(840.0f, 235.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 270.0f,
                                       std::max(viewport->WorkPos.y + 40.0f, viewport->WorkPos.y + viewport->WorkSize.y - 250.0f)),
                                ImGuiCond_FirstUseEver);
        ImGui::Begin("Live Virtual Piano");
        // Compact 1-click Load MIDI & Play Live transport right on the piano window!
        auto& seq = audio.sequencer();
        if (ImGui::SmallButton("Load MIDI...")) openMidiFileDialog(true);
        ImGui::SameLine();
        if (ImGui::SmallButton(seq.isPlaying() ? "Pause" : "Play Song")) {
            if (seq.isPlaying()) seq.pause(); else seq.play();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) { seq.stop(); audio.sendAllNotesOff(); }
        ImGui::SameLine();
        bool lp = seq.isLooping();
        if (ImGui::Checkbox("Loop##vp", &lp)) seq.setLoop(lp, 0.0, seq.durationSeconds());
        ImGui::SameLine();
        if (ImGui::SmallButton("Panic (Mute)")) { piano.releaseAll(audio); audio.sendPanic(); }
        ImGui::SameLine();
        ImGui::TextDisabled("| %s", project.song.title.c_str());
        ImGui::Separator();
        piano.renderImGui(audio, trainer, nowSec, &project.song);
        ImGui::End();
    }

    // Overwrite Protection Modal
    if (openOverwriteConfirmModal_) { ImGui::OpenPopup("Confirm Overwrite"); openOverwriteConfirmModal_ = false; }
    if (ImGui::BeginPopupModal("Confirm Overwrite", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("File already exists:\n%s\nOverwrite it?", pendingOverwritePath_.c_str());
        if (ImGui::Button("Yes, Overwrite")) {
            std::string err;
            setStatus(MidiFileIO::saveAs(project.song, pendingOverwritePath_, err) ? "Exported MIDI." : err);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void StudioUI::renderHome(AudioEngine& audio, ModelManager& models, VirtualPiano& piano, StudioProject& proj) {
    textColoredWrapped(ImVec4(0.0f, 0.9f, 1.0f, 1.0f), "SDL3 AI MIDI STUDIO — CROSS-PLATFORM AI WORKSTATION");
    ImGui::Separator();
    renderVisualizerWidget(audio.telemetry(), 82.0f);
    ImGui::Separator();

    const auto& hw = models.hardware();
    ImGui::TextWrapped("Hardware: %s (%s) | VRAM: %.2f GiB | RAM: %.1f/%.1f GiB | CPU: %s (%d cores) | Disk Free: %.1f GiB | Backend: %s",
                       hw.gpuModel.c_str(), hw.gpuVendor.c_str(), hw.vramGiB(),
                       hw.availRamGiB(), hw.ramGiB(), hw.cpuModel.c_str(), hw.cpuCores, hw.freeDiskGiB(), hw.preferredBackend().c_str());

    ImGui::Separator();
    ImGui::TextWrapped("Song Library & Quick Import/Export");
    ImGui::InputText("MIDI File Path", filePathBuf_, sizeof(filePathBuf_));
    if (ImGui::Button("Browse .mid/.midi...")) openMidiFileDialog(false);
    flowSameLine(140.0f);
    if (ImGui::Button("Import .mid/.midi")) {
        std::string err;
        if (MidiFileIO::load(filePathBuf_, proj.song, err)) {
            syncSongToAudio(audio, proj.song);
            syncPianoToSongInstrument(audio, piano, proj.song);
            pianoRoll_.focusOnSong(proj.song);
            setStatus("Loaded MIDI (" + std::string(gmInstrumentNames()[piano.gmProgram]) + "): " + proj.song.title);
        } else setStatus(err);
    }
    flowSameLine(120.0f);
    if (ImGui::Button("Save Project")) {
        std::string err;
        if (ProjectManager::saveProject(proj, projPathBuf_, err)) {
            libraryItems_ = ProjectManager::scanLibrary(paths_.projectsDir.string());
            setStatus("Project saved.");
        } else setStatus(err);
    }
    flowSameLine(130.0f);
    if (ImGui::Button("Refresh Library")) libraryItems_ = ProjectManager::scanLibrary(paths_.projectsDir.string());

    ImGui::InputText("Project Path", projPathBuf_, sizeof(projPathBuf_));
    for (const auto& item : libraryItems_) {
        if (ImGui::Button(("Open##" + item.fullPath).c_str())) {
            std::string err;
            bool ok = item.isProject ? ProjectManager::loadProject(item.fullPath, proj, err)
                                     : MidiFileIO::load(item.fullPath, proj.song, err);
            if (ok) {
                syncSongToAudio(audio, proj.song);
                syncPianoToSongInstrument(audio, piano, proj.song);
                pianoRoll_.focusOnSong(proj.song);
                setStatus("Opened " + item.name);
            }
            else setStatus(err);
        }
        ImGui::SameLine();
        ImGui::TextWrapped("%s [%s]", item.name.c_str(), item.isProject ? "Project" : "MIDI");
    }
}

void StudioUI::renderAiComposer(AudioEngine& audio, LibInferEngine& ai, StudioProject& proj) {
    textColoredWrapped(ImVec4(0.68f, 0.45f, 1.0f, 1.0f), "AI MUSIC COMPOSER & ORCHESTRA ARRANGER");
    ImGui::InputTextMultiline("Describe Your Music", composerPromptBuf_, sizeof(composerPromptBuf_), ImVec2(-1, 78));

    static const char* kGenres[] = {
        "Jazz", "Western", "Disco", "Classic Rock", "Video Game OST",
        "Blues", "Pop", "Classical", "Lo-Fi Hip-Hop", "Heavy Metal",
        "Synthwave / Electronic", "Funk / Soul", "Country / Folk",
        "Orchestral Cinematic", "Anime OST", "Japanese Instrumental", "Relaxing Piano"
    };
    static int genreIdx = 14; // Anime OST default
    if (ImGui::Combo("Genre", &genreIdx, kGenres, 17)) compReq_.genre = kGenres[genreIdx];
    static const char* kMoods[] = {"Emotional", "Uplifting", "Melancholic", "Epic", "Dark", "Relaxing", "Groovy", "Energetic"};
    static int moodIdx = 0;
    if (ImGui::Combo("Mood", &moodIdx, kMoods, 8)) compReq_.mood = kMoods[moodIdx];

    float bpmF = static_cast<float>(compReq_.bpm);
    if (ImGui::SliderFloat("BPM", &bpmF, 50.0f, 200.0f)) compReq_.bpm = bpmF;
    static const char* kKeys[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    ImGui::Combo("Key Root", &compReq_.keyRootPc, kKeys, 12);
    static const char* kScales[] = {"major", "minor", "harmonic_minor", "dorian", "pentatonic_major", "pentatonic_minor", "japanese_hirajoshi", "japanese_insen"};
    static int scIdx = 1;
    if (ImGui::Combo("Scale", &scIdx, kScales, 8)) compReq_.scale = kScales[scIdx];

    // Duration up to 12 minutes (slider in minutes OR exact bars up to 480 bars)
    float estMinutes = static_cast<float>((compReq_.durationBars * 4.0) / std::max(40.0, compReq_.bpm));
    if (ImGui::SliderFloat("Target Length (Min)", &estMinutes, 0.25f, 12.0f, "%.2f min")) {
        compReq_.durationBars = std::clamp(static_cast<int>(std::round((estMinutes * compReq_.bpm) / 4.0)), 4, 480);
    }
    ImGui::SliderInt("Duration (Bars)", &compReq_.durationBars, 4, 480);
    {
        int totalSec = static_cast<int>(std::round((compReq_.durationBars * 4.0 * 60.0) / std::max(40.0, compReq_.bpm)));
        ImGui::TextDisabled("Estimated Song Duration: %d:%02d (%d bars @ %.0f BPM)", totalSec / 60, totalSec % 60, compReq_.durationBars, compReq_.bpm);
    }
    ImGui::SliderInt("Instruments (1-8)", &compReq_.numInstruments, 1, 8);
    ImGui::SliderFloat("Melody Complexity", &compReq_.melodyComplexity, 0.1f, 1.0f);
    static char chordBuf[128] = "i - VI - III - VII";
    if (ImGui::InputText("Chord Progression", chordBuf, sizeof(chordBuf))) compReq_.chordProgression = chordBuf;

    ImGui::Checkbox("Bassline", &compReq_.includeBassline); flowSameLine(90.0f);
    ImGui::Checkbox("Drums", &compReq_.includeDrums);       flowSameLine(90.0f);
    ImGui::Checkbox("Intro", &compReq_.useIntro);           flowSameLine(90.0f);
    ImGui::Checkbox("Verse", &compReq_.useVerse);           flowSameLine(90.0f);
    ImGui::Checkbox("Chorus", &compReq_.useChorus);         flowSameLine(90.0f);
    ImGui::Checkbox("Bridge", &compReq_.useBridge);         flowSameLine(90.0f);
    ImGui::Checkbox("Outro", &compReq_.useOutro);

    ImGui::BeginDisabled(aiJobRunning_.load(std::memory_order_acquire));
    if (ImGui::Button("Compose Full Song", ImVec2(180, 34))) {
        compReq_.prompt = composerPromptBuf_;
        CompositionRequest reqCopy = compReq_;
        startAsyncAiJob(ai, "Compose Full Song", [this, &ai, reqCopy]() {
            MidiSong generated;
            std::string msg;
            bool usedLlm = false;
            bool ok = AiComposer::composeSong(ai, reqCopy, generated, msg, usedLlm);
            return [this, ok, generated = std::move(generated), msg](AudioEngine& a, ModelManager&, StudioProject& p) mutable {
                if (ok) {
                    p.song = std::move(generated);
                    syncSongToAudio(a, p.song);
                    pianoRoll_.focusOnSong(p.song);
                }
                setStatus("Done! " + msg);
            };
        });
    }
    flowSameLine(270.0f);
    if (ImGui::Button("AI Orchestra Arranger (Expand Melody)", ImVec2(260, 34))) {
        MidiSong songCopy = proj.song;
        startAsyncAiJob(ai, "AI Orchestra Arranger", [this, &ai, songCopy]() {
            MidiSong arr;
            std::string msg;
            bool ok = AiComposer::arrangeOrchestra(ai, songCopy, arr, msg);
            return [this, ok, arr = std::move(arr), msg](AudioEngine& a, ModelManager&, StudioProject& p) mutable {
                if (ok) {
                    p.song = std::move(arr);
                    syncSongToAudio(a, p.song);
                    pianoRoll_.focusOnSong(p.song);
                }
                setStatus("Done! " + msg);
            };
        });
    }

    if (!proj.song.sections.empty()) {
        ImGui::Separator();
        ImGui::TextWrapped("Regenerate Individual Section (Preserves Rest of Song):");
        for (size_t i = 0; i < proj.song.sections.size(); ++i) {
            const auto& s = proj.song.sections[i];
            if (i > 0) flowSameLine(120.0f);
            if (ImGui::Button(("Regen " + s.name).c_str())) {
                compReq_.prompt = composerPromptBuf_;
                CompositionRequest reqCopy = compReq_;
                std::string secName = s.name;
                MidiSong songCopy = proj.song;
                startAsyncAiJob(ai, "Regen " + secName, [this, &ai, reqCopy, secName, songCopy]() mutable {
                    std::string msg;
                    bool usedLlm = false;
                    AiComposer::regenerateSection(ai, reqCopy, secName, songCopy, msg, usedLlm);
                    return [this, songCopy = std::move(songCopy), msg](AudioEngine& a, ModelManager&, StudioProject& p) mutable {
                        p.song = std::move(songCopy);
                        syncSongToAudio(a, p.song);
                        setStatus("Done! " + msg);
                    };
                });
            }
        }
    }
    ImGui::EndDisabled();
}

void StudioUI::renderMidiPlayer(AudioEngine& audio, StudioProject& proj) {
    auto& seq = audio.sequencer();
    if (ImGui::Button("Load MIDI File...", ImVec2(130, 30))) openMidiFileDialog(true);
    flowSameLine(90.0f);
    if (ImGui::Button(seq.isPlaying() ? "Pause" : "Play", ImVec2(80, 30))) {
        if (seq.isPlaying()) seq.pause(); else seq.play();
    }
    flowSameLine(80.0f);
    if (ImGui::Button("Stop", ImVec2(70, 30))) { seq.stop(); audio.sendAllNotesOff(); }
    flowSameLine(85.0f);
    if (ImGui::Button("Restart", ImVec2(75, 30))) seq.restart();
    flowSameLine(75.0f);
    bool loop = seq.isLooping();
    if (ImGui::Checkbox("Loop", &loop)) seq.setLoop(loop, 0.0, seq.durationSeconds());
    flowSameLine(180.0f);
    float spd = static_cast<float>(seq.speedMultiplier());
    ImGui::SetNextItemWidth(120);
    if (ImGui::SliderFloat("Speed", &spd, 0.25f, 2.0f, "%.2fx")) seq.setSpeedMultiplier(spd);

    float pos = static_cast<float>(seq.currentSeconds());
    float dur = std::max(0.1f, static_cast<float>(seq.durationSeconds()));
    if (ImGui::SliderFloat("Timeline (sec)", &pos, 0.0f, dur)) seq.seekSeconds(pos);

    int lp = seq.lastPlayedPitch();
    if (lp >= 0 && lp < 128)
        textColoredWrapped(ImVec4(0.0f, 0.9f, 1.0f, 1.0f), "Currently Playing: %s (MIDI %d)",
                           MusicTheory::noteNameWithOctave(static_cast<uint8_t>(lp)).c_str(), lp);

    ImGui::Separator();
    ImGui::TextWrapped("Track Mixer & Instrument Assignment");
    bool changed = false;
    const char* engNames[] = {"FluidSynth", "AdLib OPL3", "CustomSynth"};
    for (int i = 0; i < static_cast<int>(proj.song.tracks.size()); ++i) {
        auto& t = proj.song.tracks[i];
        ImGui::PushID(i);
        if (ImGui::Checkbox("M", &t.muted)) changed = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("S", &t.solo)) changed = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(115);
        int e = static_cast<int>(t.engine);
        if (ImGui::Combo("##eng", &e, engNames, 3)) {
            SynthEngineType oldEng = t.engine;
            t.engine = static_cast<SynthEngineType>(e);
            audio.sendChannelNotesOff(oldEng, t.channel);
            audio.sendProgramChange(t.engine, t.channel, t.program);
            changed = true;
        }
        flowSameLine(190.0f);
        ImGui::SetNextItemWidth(180);
        int pr = t.program;
        if (ImGui::Combo("##gm", &pr, gmInstrumentNames().data(), 128)) {
            t.program = static_cast<uint8_t>(pr);
            audio.clearChannelOverride(t.channel);
            audio.sendProgramChange(t.engine, t.channel, t.program);
            changed = true;
        }
        flowSameLine(110.0f);
        ImGui::SetNextItemWidth(95);
        if (ImGui::SliderFloat("##vol", &t.volume, 0.0f, 1.0f)) changed = true;
        ImGui::SameLine();
        ImGui::TextWrapped("%s (Ch %d, %zu notes)", t.name.c_str(), t.channel + 1, t.notes.size());
        ImGui::PopID();
    }
    if (changed) syncSongLive(audio, proj.song);
}

void StudioUI::renderVirtualPianoSection(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& piano,
                                         StudioProject& proj, double nowSec) {
    ImGui::TextWrapped("Play with Mouse or Computer Keyboard (Z-M = lower octave, Q-P = upper octave, [ / ] = Octave, Space = Sustain)");
    auto& seq = audio.sequencer();
    if (ImGui::Button("Load MIDI & Play Live...")) openMidiFileDialog(true);
    flowSameLine(95.0f);
    if (ImGui::Button(seq.isPlaying() ? "Pause Song" : "Play Song")) {
        if (seq.isPlaying()) seq.pause(); else seq.play();
    }
    flowSameLine(70.0f);
    if (ImGui::Button("Stop")) { seq.stop(); audio.sendAllNotesOff(); }
    flowSameLine(70.0f);
    bool lp = seq.isLooping();
    if (ImGui::Checkbox("Loop", &lp)) seq.setLoop(lp, 0.0, seq.durationSeconds());
    flowSameLine(130.0f);
    if (ImGui::Button("Panic (All Notes Off)")) { piano.releaseAll(audio); audio.sendPanic(); }
    ImGui::Separator();
    piano.renderImGui(audio, trainer, nowSec, &proj.song);
}

void StudioUI::renderNoteTraining(AudioEngine& audio, NoteByNoteTrainer& trainer, VirtualPiano& /*piano*/,
                                  StudioProject& proj, double /*nowSec*/) {
    textColoredWrapped(ImVec4(0.0f, 0.95f, 1.0f, 1.0f), "NOTE-BY-NOTE PERFORMANCE TRAINING (STRICT NON-ADVANCING ENGINE)");

    if (ImGui::BeginTabBar("##trainTabs")) {
        if (ImGui::BeginTabItem("Note-by-Note Song Practice")) {
            int mIdx = static_cast<int>(trainer.mode);
            ImGui::RadioButton("Mode A: Note Display", &mIdx, 0); flowSameLine(230.0f);
            ImGui::RadioButton("Mode B: Challenge (Hidden Name)", &mIdx, 1);
            trainer.mode = static_cast<TrainingMode>(mIdx);

            int scIdx = static_cast<int>(trainer.scope);
            ImGui::RadioButton("Single Track", &scIdx, 0); flowSameLine(140.0f);
            ImGui::RadioButton("Both Hands", &scIdx, 1);
            trainer.scope = static_cast<TrainingScope>(scIdx);

            int maxT = std::max(0, static_cast<int>(proj.song.tracks.size()) - 1);
            ImGui::SetNextItemWidth(100); ImGui::SliderInt("Primary Track", &trainer.primaryTrackIdx, 0, maxT);
            if (trainer.scope == TrainingScope::BothHands) {
                flowSameLine(200.0f);
                ImGui::SetNextItemWidth(100); ImGui::SliderInt("Second Track", &trainer.secondaryTrackIdx, 0, maxT);
            }
            flowSameLine(170.0f);
            ImGui::Checkbox("Rhythm Timing Check", &trainer.rhythmModeEnabled);
            flowSameLine(140.0f);
            ImGui::Checkbox("Repeat Section", &trainer.repeatSection);

            float tout = static_cast<float>(trainer.noteTimeoutSec);
            ImGui::SetNextItemWidth(140);
            if (ImGui::SliderFloat("Note Timeout (0=Off)", &tout, 0.0f, 15.0f, "%.1fs")) trainer.noteTimeoutSec = tout;

            if (ImGui::Button("Prepare & Start Training", ImVec2(190, 32))) {
                audio.sequencer().stop();
                if (trainer.prepareFromSong(proj.song)) trainer.start();
            }
            flowSameLine(90.0f);
            if (ImGui::Button("Stop", ImVec2(80, 32))) trainer.stop();
            flowSameLine(90.0f);
            if (ImGui::Button("Restart", ImVec2(80, 32))) trainer.restart();

            ImGui::Separator();
            // Large Wrapped Visual Feedback Banner
            ImVec4 bannerCol = trainer.lastAttemptWasWrong() ? ImVec4(1.0f, 0.25f, 0.35f, 1.0f)
                                                             : ImVec4(0.15f, 0.95f, 0.65f, 1.0f);
            textColoredWrapped(bannerCol, "STATUS: %s", trainer.feedbackBanner().c_str());
            if (trainer.timeoutWarningActive())
                textColoredWrapped(ImVec4(1.0f, 0.75f, 0.1f, 1.0f), "Timeout exceeded — still waiting for exact expected key(s)!");

            if (const auto* st = trainer.currentStep(); trainer.isActive() && st) {
                std::string targetTxt;
                for (uint8_t p : st->requiredPitches) {
                    if (!targetTxt.empty()) targetTxt += " + ";
                    bool done = trainer.satisfiedInCurrentChord().count(p) > 0;
                    targetTxt += (trainer.mode == TrainingMode::ModeA_NoteDisplay || done)
                                     ? (MusicTheory::noteNameWithOctave(p) + (done ? " [OK]" : ""))
                                     : "[HIDDEN]";
                }
                textColoredWrapped(ImVec4(0.0f, 0.92f, 1.0f, 1.0f), "NEXT REQUIRED (%zu-note %s):  %s",
                                   st->requiredPitches.size(),
                                   st->requiredPitches.size() > 1 ? "CHORD" : "NOTE", targetTxt.c_str());
            }

            ImGui::ProgressBar(trainer.progressRatio(), ImVec2(-1, 20));
            ImGui::TextWrapped("Step: %zu / %zu  |  Score: %d  |  Accuracy: %.1f%%  |  Mistakes: %d  |  Streak: %d",
                               trainer.currentStepIndex(), trainer.totalSteps(),
                               trainer.score(), trainer.accuracyPercent(), trainer.mistakes(), trainer.streak());

            if (!trainer.history().empty()) {
                ImGui::Separator();
                ImGui::TextWrapped("Practice History:");
                ImGui::BeginChild("##practiceHistScroll", ImVec2(0, 120), true);
                bool addedHist = (trainer.history().size() != lastPracticeHistCount_);
                lastPracticeHistCount_ = trainer.history().size();
                for (const auto& h : trainer.history()) {
                    ImGui::TextWrapped("- %s | %s | %s | Acc %.1f%% | Mistakes %d | Score %d",
                                       h.timestamp.c_str(), h.songTitle.c_str(), h.modeName.c_str(),
                                       h.accuracyPct, h.mistakes, h.score);
                }
                if (autoScrollText_ && addedHist) ImGui::SetScrollHereY(1.0f);
                ImGui::EndChild();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Ear Training & Music Theory")) {
            if (ImGui::Button("New Note Quiz")) earQ_ = NoteByNoteTrainer::generateEarQuestion(EarTrainingQuestion::Kind::SingleNote, earSeed_++);
            flowSameLine(140.0f);
            if (ImGui::Button("New Interval Quiz")) earQ_ = NoteByNoteTrainer::generateEarQuestion(EarTrainingQuestion::Kind::Interval, earSeed_++);
            flowSameLine(140.0f);
            if (ImGui::Button("New Chord Quiz")) earQ_ = NoteByNoteTrainer::generateEarQuestion(EarTrainingQuestion::Kind::Chord, earSeed_++);
            flowSameLine(150.0f);
            if (ImGui::Button("Play Audio Prompt")) {
                audio.sendAllNotesOff();
                for (uint8_t p : earQ_.pitches) audio.sendNoteOn(SynthEngineType::CustomSynth, 0, p, 100);
            }
            for (int i = 0; i < static_cast<int>(earQ_.choices.size()); ++i) {
                if (i > 0) flowSameLine(110.0f);
                if (ImGui::Button(earQ_.choices[i].c_str())) earQ_.userChoiceIdx = i;
            }
            if (earQ_.userChoiceIdx >= 0) {
                bool ok = (earQ_.userChoiceIdx == earQ_.correctChoiceIdx);
                textColoredWrapped(ok ? ImVec4(0.2f, 1, 0.5f, 1) : ImVec4(1, 0.3f, 0.3f, 1),
                                   ok ? "Correct! Answer: %s" : "Incorrect — Answer was: %s", earQ_.answerLabel.c_str());
            }
            ImGui::Separator();
            static const char* kKeys[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
            static const char* kScs[] = {"major","minor","harmonic_minor","dorian","japanese_hirajoshi"};
            ImGui::Combo("Theory Root", &theoryRoot_, kKeys, 12);
            ImGui::Combo("Theory Scale", &theoryScaleIdx_, kScs, 5);
            auto ivs = MusicTheory::scaleIntervals(kScs[theoryScaleIdx_]);
            std::string scNotes;
            for (int iv : ivs) scNotes += MusicTheory::pitchClassName(theoryRoot_ + iv) + " ";
            ImGui::TextWrapped("Scale Notes: %s", scNotes.c_str());
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void StudioUI::renderMidiEditor(AudioEngine& audio, StudioProject& proj) {
    auto& seq = audio.sequencer();
    if (ImGui::Button("Load MIDI into Editor...")) openMidiFileDialog(false);
    flowSameLine(80.0f);
    if (ImGui::Button(seq.isPlaying() ? "Pause##ed" : "Play##ed")) {
        if (seq.isPlaying()) seq.pause(); else seq.play();
    }
    flowSameLine(65.0f);
    if (ImGui::Button("Stop##ed")) { seq.stop(); audio.sendAllNotesOff(); }
    flowSameLine(70.0f);
    bool lp = seq.isLooping();
    if (ImGui::Checkbox("Loop##ed", &lp)) seq.setLoop(lp, 0.0, seq.durationSeconds());
    ImGui::SameLine();
    ImGui::TextDisabled("| Song: %s", proj.song.title.c_str());
    ImGui::Separator();

    if (pianoRoll_.renderImGui(proj.song, audio)) syncSongLive(audio, proj.song);
    if (ImGui::CollapsingHeader("AI Music Repair & MIDI Comparison")) {
        if (ImGui::Button("AI Music Repair Scan")) repairSuggestions_ = AiComposer::analyzeForRepairs(proj.song);
        flowSameLine(360.0f);
        ImGui::SetNextItemWidth(220); ImGui::InputText("Compare MIDI Path", comparePathBuf_, sizeof(comparePathBuf_));
        flowSameLine(150.0f);
        if (ImGui::Button("Compare Two MIDIs")) {
            MidiSong other; std::string err;
            if (MidiFileIO::load(comparePathBuf_, other, err)) {
                lastCompare_ = AiComposer::compareSongs(proj.song, other);
                hasCompare_ = true;
            } else setStatus(err);
        }
        if (hasCompare_) ImGui::TextWrapped("MIDI Comparison: %s", lastCompare_.summary.c_str());
        for (size_t i = 0; i < std::min<size_t>(repairSuggestions_.size(), 8); ++i) {
            const auto& s = repairSuggestions_[i];
            if (ImGui::SmallButton(("Apply##rep" + std::to_string(i)).c_str())) {
                pianoRoll_.pushUndoSnapshot(proj.song);
                AiComposer::applyRepair(proj.song, s);
                syncSongLive(audio, proj.song);
                repairSuggestions_.erase(repairSuggestions_.begin() + i);
                break;
            }
            ImGui::SameLine();
            ImGui::TextWrapped("%s", s.issue.c_str());
        }
    }
}

void StudioUI::renderInstrumentLibrary(AudioEngine& audio, VirtualPiano& piano, StudioProject& proj) {
    textColoredWrapped(ImVec4(0.0f, 0.92f, 1.0f, 1.0f),
                       "INSTRUMENT LIBRARY — CLICK ANY INSTRUMENT TO PLAY ON VIRTUAL PIANO IMMEDIATELY");
    ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.65f, 1.0f), "Active on Piano: %s", pianoActiveInstrumentLabel_.c_str());

    // --- Auto-Scanned SoundFont (.sf2 / .sf3) Switcher ---
    ImGui::Separator();
    std::string curSfLabel = availableSoundFonts_.empty()
                                 ? "(No .sf2/.sf3 found in sounds/ folder)"
                                 : (selectedSf2Idx_ >= 0 && selectedSf2Idx_ < static_cast<int>(availableSoundFonts_.size())
                                        ? availableSoundFonts_[selectedSf2Idx_].name
                                        : (audio.hasSoundFont() ? std::filesystem::path(audio.soundFontPath()).filename().string()
                                                                : "Select SoundFont (.sf2)..."));
    ImGui::SetNextItemWidth(270.0f);
    if (ImGui::BeginCombo("SoundFont (sounds/)##sf2Pick", curSfLabel.c_str())) {
        for (int i = 0; i < static_cast<int>(availableSoundFonts_.size()); ++i) {
            const auto& sf = availableSoundFonts_[i];
            char itemLbl[256];
            std::snprintf(itemLbl, sizeof(itemLbl), "%s (%.1f MB)", sf.name.c_str(), sf.sizeBytes / 1048576.0);
            if (ImGui::Selectable(itemLbl, i == selectedSf2Idx_)) {
                std::string err;
                if (audio.loadSoundFont(sf.path, err)) {
                    selectedSf2Idx_ = i;
                    std::snprintf(sf2PathBuf_, sizeof(sf2PathBuf_), "%s", sf.path.c_str());
                    loadedSf2Presets_ = audio.listLoadedSoundFontPresets();
                    setStatus("Switched SoundFont to: " + sf.name + " (" + std::to_string(loadedSf2Presets_.size()) + " presets)");
                } else {
                    setStatus(err);
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Rescan sounds/")) {
        rescanSoundFonts(audio);
        setStatus("Scanned sounds/: found " + std::to_string(availableSoundFonts_.size()) + " SoundFont file(s).");
    }
    ImGui::SameLine();
    if (ImGui::Button("Build / Update custom.sf2")) {
        std::string sfStatus;
        rebuildCustomSoundFont(audio, sfStatus);
        setStatus(sfStatus);
    }

    // Engine Filter & Search Bar
    ImGui::Separator();
    static const char* kFilterLabels[] = {"All Engines", "FluidSynth (SF2)", "AdLib OPL3", "Custom Synth"};
    for (int f = 0; f < 4; ++f) {
        if (f > 0) ImGui::SameLine();
        bool active = (libEngineFilter_ == f);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.56f, 0.85f, 1.0f));
        if (ImGui::SmallButton(kFilterLabels[f])) libEngineFilter_ = f;
        if (active) ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(190.0f);
    ImGui::InputTextWithHint("##libSearch", "Search instruments...", libSearchBuf_, sizeof(libSearchBuf_));

    std::string qLow = libSearchBuf_;
    std::transform(qLow.begin(), qLow.end(), qLow.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto matchesFilter = [&](const std::string& text) {
        if (qLow.empty()) return true;
        std::string lo = text;
        std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return lo.find(qLow) != std::string::npos;
    };

    auto activateOnPiano = [&](SynthEngineType eng, uint8_t prog, const std::string& label,
                               const CustomSynthPreset* customOv, const OplPatch* oplOv) {
        SynthEngineType oldEng = piano.engine;
        if (oldEng != eng) audio.sendChannelNotesOff(oldEng, piano.channel);
        piano.engine = eng;
        piano.gmProgram = prog;
        if (customOv) {
            audio.previewCustomPreset(piano.channel, *customOv);
        } else if (oplOv) {
            audio.previewOplPatch(piano.channel, *oplOv);
        } else {
            audio.clearChannelOverride(piano.channel);
            audio.sendProgramChange(eng, piano.channel, prog);
        }
        pianoActiveInstrumentLabel_ = label;
        setStatus("Piano active: " + label);
    };

    float listW = std::clamp(ImGui::GetContentRegionAvail().x * 0.54f, 260.0f, 480.0f);
    ImGui::BeginChild("##instUnifiedList", ImVec2(listW, 0), true);
    const auto& gmNames = gmInstrumentNames();
    const auto& userCustoms = audio.instruments().userCustomPresets();
    const auto& userOpls = audio.instruments().userOplPatches();

    // 1. Saved User Custom Synth Presets
    if (libEngineFilter_ == 0 || libEngineFilter_ == 3) {
        if (!userCustoms.empty()) {
            ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.72f, 1.0f), "--- Custom Synth Presets (%zu) ---", userCustoms.size());
            for (int i = 0; i < static_cast<int>(userCustoms.size()); ++i) {
                const auto& cs = userCustoms[i];
                if (!matchesFilter(cs.name)) continue;
                std::string lbl = "[Custom] " + cs.name + "##uc_" + std::to_string(i);
                bool sel = (libSelectedKind_ == 3 && libSelectedIndex_ == i);
                if (ImGui::Selectable(lbl.c_str(), sel)) {
                    libSelectedKind_ = 3; libSelectedIndex_ = i;
                    activateOnPiano(SynthEngineType::CustomSynth, 0, "[Custom] " + cs.name, &cs, nullptr);
                }
            }
        }
    }

    // 2. Saved User AdLib OPL3 Patches
    if (libEngineFilter_ == 0 || libEngineFilter_ == 2) {
        if (!userOpls.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "--- Custom AdLib OPL3 Patches (%zu) ---", userOpls.size());
            for (int i = 0; i < static_cast<int>(userOpls.size()); ++i) {
                const auto& op = userOpls[i];
                if (!matchesFilter(op.name)) continue;
                std::string lbl = "[OPL3 Custom] " + op.name + "##uo_" + std::to_string(i);
                bool sel = (libSelectedKind_ == 4 && libSelectedIndex_ == i);
                if (ImGui::Selectable(lbl.c_str(), sel)) {
                    libSelectedKind_ = 4; libSelectedIndex_ = i;
                    activateOnPiano(SynthEngineType::AdLibOPL, 0, "[OPL3] " + op.name, nullptr, &op);
                }
            }
        }
    }

    // 3. FluidSynth / Loaded SF2 Presets (real SF2 presets if loaded, else GM 0-127)
    if (libEngineFilter_ == 0 || libEngineFilter_ == 1) {
        if (!loadedSf2Presets_.empty()) {
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "--- FluidSynth SF2 Presets (%zu) ---", loadedSf2Presets_.size());
            for (int i = 0; i < static_cast<int>(loadedSf2Presets_.size()); ++i) {
                const auto& pr = loadedSf2Presets_[i];
                if (!matchesFilter(pr.name)) continue;
                char lbl[160];
                std::snprintf(lbl, sizeof(lbl), "[SF2 %03d:%03d] %s##sfp_%d", pr.bank, pr.program, pr.name.c_str(), i);
                bool sel = (libSelectedKind_ == 5 && libSelectedIndex_ == i);
                if (ImGui::Selectable(lbl, sel)) {
                    libSelectedKind_ = 5; libSelectedIndex_ = i; libSelectedProgram_ = pr.program & 0x7F;
                    activateOnPiano(SynthEngineType::FluidSynth, static_cast<uint8_t>(pr.program & 0x7F),
                                    "[SF2] " + pr.name, nullptr, nullptr);
                }
            }
        } else {
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "--- FluidSynth / GM Bank (0-127) ---");
            for (int p = 0; p < 128; ++p) {
                std::string entry = std::string(gmCategoryName(static_cast<uint8_t>(p))) + " " + gmNames[p];
                if (!matchesFilter(entry)) continue;
                char lbl[160];
                std::snprintf(lbl, sizeof(lbl), "[Fluid %03d] %s (%s)##fl_%d", p, gmNames[p], gmCategoryName(static_cast<uint8_t>(p)), p);
                bool sel = (libSelectedKind_ == 0 && libSelectedIndex_ == p);
                if (ImGui::Selectable(lbl, sel)) {
                    libSelectedKind_ = 0; libSelectedIndex_ = p; libSelectedProgram_ = p;
                    activateOnPiano(SynthEngineType::FluidSynth, static_cast<uint8_t>(p),
                                    std::string("[Fluid] ") + gmNames[p], nullptr, nullptr);
                }
            }
        }
    }

    // 4. Built-in AdLib OPL3 GM Bank (0-127)
    if (libEngineFilter_ == 0 || libEngineFilter_ == 2) {
        ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.25f, 1.0f), "--- AdLib OPL3 GM Bank (0-127) ---");
        for (int p = 0; p < 128; ++p) {
            std::string entry = std::string("OPL ") + gmNames[p] + " " + gmCategoryName(static_cast<uint8_t>(p));
            if (!matchesFilter(entry)) continue;
            char lbl[160];
            std::snprintf(lbl, sizeof(lbl), "[AdLib %03d] %s##opl_%d", p, gmNames[p], p);
            bool sel = (libSelectedKind_ == 1 && libSelectedIndex_ == p);
            if (ImGui::Selectable(lbl, sel)) {
                libSelectedKind_ = 1; libSelectedIndex_ = p; libSelectedProgram_ = p;
                activateOnPiano(SynthEngineType::AdLibOPL, static_cast<uint8_t>(p),
                                std::string("[AdLib OPL3] ") + gmNames[p], nullptr, nullptr);
            }
        }
    }

    // 5. Built-in Custom Synth GM Bank (0-127)
    if (libEngineFilter_ == 0 || libEngineFilter_ == 3) {
        ImGui::TextColored(ImVec4(0.75f, 0.55f, 1.0f, 1.0f), "--- Custom Subtractive GM Bank (0-127) ---");
        for (int p = 0; p < 128; ++p) {
            std::string entry = std::string("Custom ") + gmNames[p] + " " + gmCategoryName(static_cast<uint8_t>(p));
            if (!matchesFilter(entry)) continue;
            char lbl[160];
            std::snprintf(lbl, sizeof(lbl), "[Synth %03d] %s##cs_%d", p, gmNames[p], p);
            bool sel = (libSelectedKind_ == 2 && libSelectedIndex_ == p);
            if (ImGui::Selectable(lbl, sel)) {
                libSelectedKind_ = 2; libSelectedIndex_ = p; libSelectedProgram_ = p;
                activateOnPiano(SynthEngineType::CustomSynth, static_cast<uint8_t>(p),
                                std::string("[Custom Synth] ") + gmNames[p], nullptr, nullptr);
            }
        }
    }
    ImGui::EndChild();

    // Right Preview & Assignment Pane
    ImGui::SameLine();
    ImGui::BeginChild("##gmPreview", ImVec2(0, 0), true);
    ImGui::TextWrapped("Selected on Piano:\n%s", pianoActiveInstrumentLabel_.c_str());
    ImGui::Separator();

    if (ImGui::Button("Preview Chord", ImVec2(130, 30))) {
        audio.sendNoteOn(piano.engine, piano.channel, 60, 100);
        audio.sendNoteOn(piano.engine, piano.channel, 64, 92);
        audio.sendNoteOn(piano.engine, piano.channel, 67, 94);
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop Preview", ImVec2(110, 30))) {
        audio.sendChannelNotesOff(piano.engine, piano.channel);
    }

    if (!proj.song.tracks.empty()) {
        ImGui::Separator();
        static int assignTrkIdx = 0;
        assignTrkIdx = std::clamp(assignTrkIdx, 0, static_cast<int>(proj.song.tracks.size()) - 1);
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::BeginCombo("Target Track", proj.song.tracks[assignTrkIdx].name.c_str())) {
            for (int ti = 0; ti < static_cast<int>(proj.song.tracks.size()); ++ti) {
                if (ImGui::Selectable((std::to_string(ti + 1) + ": " + proj.song.tracks[ti].name).c_str(), ti == assignTrkIdx))
                    assignTrkIdx = ti;
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Assign to Selected Track (Live)", ImVec2(220, 28))) {
            auto& tr = proj.song.tracks[assignTrkIdx];
            SynthEngineType oldEng = tr.engine;
            tr.engine = piano.engine;
            tr.program = piano.gmProgram;
            if (oldEng != tr.engine) audio.sendChannelNotesOff(oldEng, tr.channel);
            if (libSelectedKind_ == 3 && libSelectedIndex_ < static_cast<int>(userCustoms.size())) {
                audio.previewCustomPreset(tr.channel, userCustoms[libSelectedIndex_]);
            } else if (libSelectedKind_ == 4 && libSelectedIndex_ < static_cast<int>(userOpls.size())) {
                audio.previewOplPatch(tr.channel, userOpls[libSelectedIndex_]);
            } else {
                audio.clearChannelOverride(tr.channel);
            }
            syncSongLive(audio, proj.song);
            setStatus("Assigned " + pianoActiveInstrumentLabel_ + " to " + tr.name + " seamlessly!");
        }
    }

    ImGui::Separator();
    ImGui::TextWrapped("Custom SoundFont Bank (custom.sf2)");
    ImGui::TextWrapped("Saved Presets: %zu Subtractive, %zu OPL3", userCustoms.size(), userOpls.size());
    if (ImGui::Button("Save JSON + Export All to custom.sf2", ImVec2(-1, 30))) {
        audio.instruments().savePresetsToDir(paths_.instrumentsDir.string());
        std::string sfMsg;
        rebuildCustomSoundFont(audio, sfMsg);
        setStatus(sfMsg);
    }

    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##sf2Manual", sf2PathBuf_, sizeof(sf2PathBuf_));
    if (ImGui::Button("Load Custom .sf2 Path", ImVec2(-1, 26))) {
        std::string err;
        if (audio.loadSoundFont(sf2PathBuf_, err)) {
            rescanSoundFonts(audio);
            setStatus("Loaded SoundFont: " + std::string(sf2PathBuf_));
        } else {
            setStatus(err);
        }
    }
    ImGui::EndChild();
}

void StudioUI::renderAiInstrumentLab(AudioEngine& audio, LibInferEngine& ai, VirtualPiano& piano, StudioProject& proj) {
    textColoredWrapped(ImVec4(0.0f, 0.9f, 1.0f, 1.0f), "AI CUSTOM INSTRUMENT LABORATORY (OPL2/OPL3 & SUBTRACTIVE SYNTH -> custom.sf2)");
    ImGui::InputTextMultiline("Describe Custom Instrument", instPromptBuf_, sizeof(instPromptBuf_), ImVec2(-1, 56));
    ImGui::BeginDisabled(aiJobRunning_.load(std::memory_order_acquire));
    if (ImGui::Button("Generate Instrument", ImVec2(200, 32))) {
        std::string promptCopy = instPromptBuf_;
        OplPatch oplCopy = labOpl_;
        CustomSynthPreset synthCopy = labSynth_;
        VirtualPiano* pianoPtr = &piano;
        startAsyncAiJob(ai, "AI Instrument Design", [this, &ai, promptCopy, oplCopy, synthCopy, pianoPtr]() mutable {
            std::string msg;
            bool used = false;
            AiComposer::designInstrument(ai, promptCopy, oplCopy, synthCopy, msg, used);
            return [this, oplCopy, synthCopy, msg, pianoPtr](AudioEngine& a, ModelManager&, StudioProject&) {
                labOpl_ = oplCopy;
                labSynth_ = synthCopy;
                // Auto-activate the newly generated instrument on Virtual Piano immediately so you can play & test!
                if (pianoPtr) {
                    if (pianoPtr->engine != SynthEngineType::CustomSynth) {
                        a.sendChannelNotesOff(pianoPtr->engine, pianoPtr->channel);
                    }
                    pianoPtr->engine = SynthEngineType::CustomSynth;
                    a.previewCustomPreset(pianoPtr->channel, labSynth_);
                    a.previewOplPatch(pianoPtr->channel, labOpl_);
                }
                pianoActiveInstrumentLabel_ = "[AI Custom] " + labSynth_.name;
                setStatus("Done! (" + labSynth_.name + ") — play on Virtual Piano to test!");
            };
        });
    }
    ImGui::EndDisabled();
    flowSameLine(170.0f);
    if (ImGui::Button("Test on Piano (Custom)", ImVec2(165, 32))) {
        if (piano.engine != SynthEngineType::CustomSynth) audio.sendChannelNotesOff(piano.engine, piano.channel);
        piano.engine = SynthEngineType::CustomSynth;
        audio.previewCustomPreset(piano.channel, labSynth_);
        pianoActiveInstrumentLabel_ = "[AI Custom] " + labSynth_.name;
        audio.sendNoteOn(SynthEngineType::CustomSynth, piano.channel, 60, 104);
        audio.sendNoteOn(SynthEngineType::CustomSynth, piano.channel, 64, 96);
        audio.sendNoteOn(SynthEngineType::CustomSynth, piano.channel, 67, 98);
        setStatus("Piano testing Custom Synth: " + labSynth_.name);
    }
    flowSameLine(160.0f);
    if (ImGui::Button("Test on Piano (OPL3)", ImVec2(150, 32))) {
        if (piano.engine != SynthEngineType::AdLibOPL) audio.sendChannelNotesOff(piano.engine, piano.channel);
        piano.engine = SynthEngineType::AdLibOPL;
        audio.previewOplPatch(piano.channel, labOpl_);
        pianoActiveInstrumentLabel_ = "[AI OPL3] " + labOpl_.name;
        audio.sendNoteOn(SynthEngineType::AdLibOPL, piano.channel, 60, 104);
        audio.sendNoteOn(SynthEngineType::AdLibOPL, piano.channel, 64, 96);
        audio.sendNoteOn(SynthEngineType::AdLibOPL, piano.channel, 67, 98);
        setStatus("Piano testing OPL3 FM: " + labOpl_.name);
    }
    flowSameLine(190.0f);
    if (ImGui::Button("Save Instrument (+ custom.sf2)", ImVec2(215, 32))) {
        // Use AI instrument name; if it already exists, append sequential number (Name 2, Name 3, ...)
        CustomSynthPreset toSaveCustom = labSynth_;
        toSaveCustom.name = audio.instruments().makeUniqueCustomName(labSynth_.name);
        OplPatch toSaveOpl = labOpl_;
        toSaveOpl.name = audio.instruments().makeUniqueOplName("OPL " + toSaveCustom.name);
        labSynth_.name = toSaveCustom.name;
        labOpl_.name = toSaveOpl.name;

        audio.instruments().addOrUpdateCustomPreset(toSaveCustom);
        audio.instruments().addOrUpdateOplPatch(toSaveOpl);
        audio.instruments().savePresetsToDir(paths_.instrumentsDir.string());
        std::string sfMsg;
        rebuildCustomSoundFont(audio, sfMsg);
        pianoActiveInstrumentLabel_ = "[Custom] " + toSaveCustom.name;
        setStatus("Saved '" + toSaveCustom.name + "' & added to custom.sf2!");
    }
    if (!proj.song.tracks.empty()) {
        flowSameLine(145.0f);
        if (ImGui::Button("Assign to Track 1", ImVec2(135, 32))) {
            SynthEngineType oldEng = proj.song.tracks[0].engine;
            proj.song.tracks[0].engine = SynthEngineType::CustomSynth;
            if (oldEng != SynthEngineType::CustomSynth) audio.sendChannelNotesOff(oldEng, proj.song.tracks[0].channel);
            audio.previewCustomPreset(proj.song.tracks[0].channel, labSynth_);
            syncSongLive(audio, proj.song);
            setStatus("Assigned '" + labSynth_.name + "' to Track 1 live!");
        }
    }

    ImGui::Separator();
    ImGui::Columns(2);
    ImGui::TextWrapped("Subtractive Synth Editor (%s)", labSynth_.name.c_str());
    const char* waves[] = {"Sine", "Triangle", "Saw", "Square", "Pulse", "Noise"};
    int w1 = static_cast<int>(labSynth_.osc1Wave), w2 = static_cast<int>(labSynth_.osc2Wave);
    bool synthTouched = false;
    if (ImGui::Combo("Osc 1", &w1, waves, 6)) { labSynth_.osc1Wave = static_cast<OscWave>(w1); synthTouched = true; }
    if (ImGui::Combo("Osc 2", &w2, waves, 6)) { labSynth_.osc2Wave = static_cast<OscWave>(w2); synthTouched = true; }
    if (ImGui::SliderFloat("Osc 2 Mix", &labSynth_.osc2Mix, 0.0f, 1.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Detune (cents)", &labSynth_.osc2DetuneCents, -40.0f, 40.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Attack", &labSynth_.attackSec, 0.002f, 2.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Decay", &labSynth_.decaySec, 0.02f, 3.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Sustain", &labSynth_.sustainLevel, 0.0f, 1.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Release", &labSynth_.releaseSec, 0.02f, 4.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Cutoff Hz", &labSynth_.filterCutoffHz, 120.0f, 15000.0f)) synthTouched = true;
    if (ImGui::SliderFloat("Resonance", &labSynth_.filterResonance, 0.0f, 0.9f)) synthTouched = true;
    if (ImGui::SliderFloat("LFO Rate Hz", &labSynth_.lfoRateHz, 0.1f, 15.0f)) synthTouched = true;
    if (synthTouched) audio.previewCustomPreset(piano.channel, labSynth_);

    ImGui::NextColumn();
    ImGui::TextWrapped("AdLib OPL2/OPL3 FM Patch (%s)", labOpl_.name.c_str());
    int fb = labOpl_.feedback, mm = labOpl_.mod.mult, mtl = labOpl_.mod.tl, mw = labOpl_.mod.waveform;
    int cm = labOpl_.car.mult, cw = labOpl_.car.waveform, car = labOpl_.car.ar, crr = labOpl_.car.rr;
    bool oplTouched = false;
    if (ImGui::SliderInt("Feedback (0-7)", &fb, 0, 7)) { labOpl_.feedback = static_cast<uint8_t>(fb); oplTouched = true; }
    if (ImGui::Checkbox("Additive Mode", &labOpl_.additive)) oplTouched = true;
    if (ImGui::SliderInt("Mod Mult", &mm, 0, 15)) { labOpl_.mod.mult = static_cast<uint8_t>(mm); oplTouched = true; }
    if (ImGui::SliderInt("Mod Level (TL)", &mtl, 0, 63)) { labOpl_.mod.tl = static_cast<uint8_t>(mtl); oplTouched = true; }
    if (ImGui::SliderInt("Mod OPL3 Wave", &mw, 0, 7)) { labOpl_.mod.waveform = static_cast<uint8_t>(mw); oplTouched = true; }
    if (ImGui::SliderInt("Car Mult", &cm, 0, 15)) { labOpl_.car.mult = static_cast<uint8_t>(cm); oplTouched = true; }
    if (ImGui::SliderInt("Car OPL3 Wave", &cw, 0, 7)) { labOpl_.car.waveform = static_cast<uint8_t>(cw); oplTouched = true; }
    if (ImGui::SliderInt("Car Attack", &car, 0, 15)) { labOpl_.car.ar = static_cast<uint8_t>(car); oplTouched = true; }
    if (ImGui::SliderInt("Car Release", &crr, 0, 15)) { labOpl_.car.rr = static_cast<uint8_t>(crr); oplTouched = true; }
    if (oplTouched) audio.previewOplPatch(piano.channel, labOpl_);
    ImGui::Columns(1);
}

void StudioUI::renderAiMidiAnalyzer(AudioEngine& audio, LibInferEngine& ai, StudioProject& proj) {
    if (!hasAnalysis_ || ImGui::Button("Re-Analyze Loaded MIDI Events")) {
        lastAnalysis_ = AiComposer::analyzeMidiSong(proj.song);
        hasAnalysis_ = true;
    }

    ImGui::BeginChild("##analysisSummaryBox", ImVec2(0, 110), true);
    ImGui::TextWrapped("%s", lastAnalysis_.summaryText.c_str());
    ImGui::EndChild();
    ImGui::Separator();

    // Quick musical action prompts (flow-wrapped onto multiple rows if narrow)
    static const char* kQuick[] = {
        "What instruments are used in this song?",
        "Create a piano-only version.",
        "Replace the instruments with AdLib sounds.",
        "Add a bassline and drums.",
        "Make a more emotional version."
    };
    ImGui::BeginDisabled(aiJobRunning_.load(std::memory_order_acquire));
    for (int qi = 0; qi < 5; ++qi) {
        const char* q = kQuick[qi];
        if (qi > 0) {
            float btnW = ImGui::CalcTextSize(q).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
            flowSameLine(btnW);
        }
        if (ImGui::SmallButton(q)) {
            std::string qStr = q;
            MidiSong songCopy = proj.song;
            startAsyncAiJob(ai, "AI MIDI Chat", [this, &ai, qStr, songCopy]() {
                MidiSong transformed;
                bool did = false;
                std::string ans = AiComposer::chatAboutMidi(ai, songCopy, qStr, &transformed, did);
                return [this, qStr, ans, did, transformed = std::move(transformed)](AudioEngine& a, ModelManager&, StudioProject& p) mutable {
                    chatHistory_.push_back({qStr, ans});
                    scrollChatToBottom_ = true;
                    if (did) { p.song = std::move(transformed); syncSongToAudio(a, p.song); pianoRoll_.focusOnSong(p.song); }
                    setStatus("Done! " + ans);
                };
            });
        }
    }

    float sendBtnW = 70.0f;
    ImGui::SetNextItemWidth(std::max(180.0f, ImGui::GetContentRegionAvail().x - sendBtnW - 24.0f));
    bool enterPressed = ImGui::InputText("##chatIn", chatInputBuf_, sizeof(chatInputBuf_), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Send", ImVec2(sendBtnW, 0)) || enterPressed) {
        std::string qStr = chatInputBuf_;
        MidiSong songCopy = proj.song;
        startAsyncAiJob(ai, "AI MIDI Chat", [this, &ai, qStr, songCopy]() {
            MidiSong transformed;
            bool did = false;
            std::string ans = AiComposer::chatAboutMidi(ai, songCopy, qStr, &transformed, did);
            return [this, qStr, ans, did, transformed = std::move(transformed)](AudioEngine& a, ModelManager&, StudioProject& p) mutable {
                chatHistory_.push_back({qStr, ans});
                scrollChatToBottom_ = true;
                if (did) { p.song = std::move(transformed); syncSongToAudio(a, p.song); }
                setStatus(ans);
            };
        });
    }
    ImGui::EndDisabled();

    ImGui::BeginChild("##chatScroll", ImVec2(0, 0), true);
    for (const auto& [u, a] : chatHistory_) {
        textColoredWrapped(ImVec4(0.0f, 0.9f, 1.0f, 1.0f), "You: %s", u.c_str());
        ImGui::TextWrapped("AI: %s", a.c_str());
        ImGui::Separator();
    }
    if (autoScrollText_ && (scrollChatToBottom_ || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 10.0f)) {
        ImGui::SetScrollHereY(1.0f);
    }
    scrollChatToBottom_ = false;
    ImGui::EndChild();
}

void StudioUI::renderModelManager(ModelManager& models, LibInferEngine& ai) {
    const auto& hw = models.hardware();
    ImGui::TextWrapped("Detected Hardware: %s | Dedicated VRAM: %.2f GiB | Free RAM: %.2f GiB | Disk Free: %.1f GiB | Backend: %s",
                       hw.gpuModel.c_str(), hw.vramGiB(), hw.availRamGiB(), hw.freeDiskGiB(), hw.preferredBackend().c_str());

    ImGui::InputText("libinfer CLI Path", inferCliBuf_, sizeof(inferCliBuf_));
    static const char* kKvNames[] = {"F16 (2.0 B/elem)", "Q8_0 (~1.06 B/elem, Recommended 6GB)", "Q4_0 (~0.56 B/elem)"};
    bool recalc = false;
    ImGui::SetNextItemWidth(160);
    if (ImGui::SliderInt("Context Length", &modelCtx_, 512, 16384)) recalc = true;
    flowSameLine(360.0f);
    ImGui::SetNextItemWidth(250);
    if (ImGui::Combo("KV Cache Quant", &modelKvIdx_, kKvNames, 3)) recalc = true;
    flowSameLine(260.0f);
    ImGui::SetNextItemWidth(120);
    if (ImGui::InputInt("GPU Layers (-1=Auto)", &modelManualNgl_)) recalc = true;
    if (recalc) models.recalculateEstimates(static_cast<uint32_t>(modelCtx_), static_cast<KvCacheQuant>(modelKvIdx_), modelManualNgl_);

    ImGui::Separator();
    auto locals = models.localModels();

    // Quick Active Model Selector (especially handy when user has 2-3 local GGUF models)
    if (!locals.empty()) {
        int activeIdx = -1;
        for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
            if (locals[i].loaded) { activeIdx = i; break; }
        }
        const char* activeLabel = (activeIdx >= 0) ? locals[activeIdx].meta.fileName.c_str() : "(None Loaded — Click to Select)";
        ImGui::SetNextItemWidth(std::min(420.0f, ImGui::GetContentRegionAvail().x - 160.0f));
        if (ImGui::BeginCombo("Active AI Model", activeLabel)) {
            for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
                bool sel = (i == activeIdx);
                std::string rowLbl = locals[i].meta.fileName + " (" + locals[i].meta.quantization + ")";
                if (ImGui::Selectable(rowLbl.c_str(), sel)) {
                    loadLocalModelEntry(models, ai, locals[i]);
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::Separator();
    }

    textColoredWrapped(ImVec4(0.0f, 0.92f, 1.0f, 1.0f),
                       "Recommended HuggingFace GGUF Catalog (Already-installed models show Load instead of Download)");

    const auto& cat = models.catalog();
    for (int i = 0; i < static_cast<int>(cat.size()); ++i) {
        const auto& c = cat[i];
        bool rec = (i == models.recommendedCatalogIndex());
        int localIdx = models.findLocalIndexByFileName(c.fileName);
        bool existsLocally = (localIdx >= 0 && localIdx < static_cast<int>(locals.size()));
        bool isLoadedNow = existsLocally && locals[localIdx].loaded;
        uint64_t partBytes = 0;
        bool hasPart = !existsLocally && models.hasPartialDownload(c.fileName, &partBytes);

        ImGui::PushID(i);
        // If model already exists locally, disable Download and replace it with Load / Loaded!
        if (existsLocally) {
            if (isLoadedNow) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.55f, 0.30f, 1.0f));
                ImGui::BeginDisabled(true);
                ImGui::Button("Loaded", ImVec2(88, 0));
                ImGui::EndDisabled();
                ImGui::PopStyleColor();
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.58f, 0.36f, 1.0f));
                if (ImGui::Button("Load", ImVec2(88, 0))) {
                    loadLocalModelEntry(models, ai, locals[localIdx]);
                }
                ImGui::PopStyleColor();
            }
        } else {
            ImGui::BeginDisabled(models.isDownloading());
            std::string dlBtnLbl = hasPart ? "Resume" : "Download";
            if (ImGui::Button(dlBtnLbl.c_str(), ImVec2(88, 0))) {
                pendingDownloadCatalogIdx_ = i;
                openDownloadConfirmModal_ = true;
            }
            if (hasPart) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear .part")) {
                    models.clearPartialDownload(c.fileName);
                    setStatus("Cleared partial file for " + c.fileName);
                }
            }
            ImGui::EndDisabled();
        }

        ImGui::SameLine();
        std::string statusNote;
        if (isLoadedNow) statusNote = " [INSTALLED & LOADED]";
        else if (existsLocally) statusNote = " [INSTALLED]";
        else if (hasPart) {
            char pbuf[64];
            std::snprintf(pbuf, sizeof(pbuf), " [%.1f MiB saved — resumable]", partBytes / (1024.0 * 1024.0));
            statusNote = pbuf;
        }
        textColoredWrapped(isLoadedNow ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f)
                           : (rec ? ImVec4(0.35f, 0.95f, 0.78f, 1.0f) : ImVec4(0.88f, 0.91f, 0.98f, 1.0f)),
                           "%s[%s] %s (%.2f GiB)%s — %s",
                           rec ? "[RECOMMENDED] " : "", c.tierLabel.c_str(), c.displayName.c_str(),
                           c.approxFileBytes / 1073741824.0, statusNote.c_str(), c.notes.c_str());
        ImGui::PopID();
    }

    ImGui::Separator();
    ImGui::TextWrapped("Download Any Custom GGUF URL (Direct HuggingFace .gguf link) & Optional HF Token:");
    ImGui::InputText("Custom .gguf URL", customModelUrlBuf_, sizeof(customModelUrlBuf_));
    ImGui::SetNextItemWidth(220);
    ImGui::InputText("Save As (optional)", customModelNameBuf_, sizeof(customModelNameBuf_));
    flowSameLine(340.0f);
    ImGui::SetNextItemWidth(220);
    if (ImGui::InputText("HF Token (optional)", hfTokenBuf_, sizeof(hfTokenBuf_), ImGuiInputTextFlags_Password)) {
        models.setHuggingFaceToken(hfTokenBuf_);
    }
    flowSameLine(180.0f);
    ImGui::BeginDisabled(models.isDownloading());
    if (ImGui::Button("Download Custom GGUF")) {
        models.setHuggingFaceToken(hfTokenBuf_);
        std::string err;
        if (models.startCustomUrlDownload(customModelUrlBuf_, customModelNameBuf_, err)) {
            setStatus("Started custom GGUF download.");
        } else {
            setStatus(err);
        }
    }
    ImGui::EndDisabled();

    // Live Download Progress & Controls
    if (models.isDownloading()) {
        char ov[128];
        double dlMiB = models.downloadedBytes() / (1024.0 * 1024.0);
        double totMiB = models.downloadTotalBytes() / (1024.0 * 1024.0);
        if (totMiB > 0.1)
            std::snprintf(ov, sizeof(ov), "%.1f / %.1f MiB (%.0f%%) @ %.2f MiB/s",
                          dlMiB, totMiB, models.downloadProgress() * 100.0f, models.downloadSpeedMBps());
        else
            std::snprintf(ov, sizeof(ov), "%.1f MiB @ %.2f MiB/s", dlMiB, models.downloadSpeedMBps());

        ImGui::ProgressBar(models.downloadProgress(), ImVec2(std::min(460.0f, ImGui::GetContentRegionAvail().x - 130.0f), 20), ov);
        ImGui::SameLine();
        if (ImGui::Button("Pause / Cancel")) models.cancelDownload();
    }
    textColoredWrapped(ImVec4(0.45f, 0.92f, 1.0f, 1.0f), "Downloader Status: %s", models.downloadStatus().c_str());

    // Permission Confirmation Modal
    if (openDownloadConfirmModal_) { ImGui::OpenPopup("Confirm Large Model Download"); openDownloadConfirmModal_ = false; }
    if (ImGui::BeginPopupModal("Confirm Large Model Download", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto& c = cat[pendingDownloadCatalogIdx_];
        uint64_t partBytes = 0;
        bool hasPart = models.hasPartialDownload(c.fileName, &partBytes);
        ImGui::Text("Download %s from HuggingFace?\nRepo: %s\nFile Size: %.2f GiB\nDestination: models/%s",
                    c.displayName.c_str(), c.repoId.c_str(), c.approxFileBytes / 1073741824.0, c.fileName.c_str());
        if (hasPart) {
            ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.6f, 1.0f),
                               "Found %.1f MiB already downloaded — will resume automatically!",
                               partBytes / (1024.0 * 1024.0));
        }
        if (ImGui::Button(hasPart ? "Resume Download" : "Allow Download")) {
            models.setHuggingFaceToken(hfTokenBuf_);
            std::string err;
            if (!models.startDownload(c, err)) setStatus(err);
            else setStatus("Downloading " + c.fileName + "...");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::Separator();
    if (ImGui::Button("Scan models/ Folder")) {
        models.scanModelsFolder();
        setStatus("Scanned models/ directory (" + std::to_string(models.localModels().size()) + " GGUF model(s) found).");
    }
    if (ai.isModelLoaded()) {
        flowSameLine(170.0f);
        if (ImGui::Button("Unload Active Model")) {
            models.markModelLoaded(ai.activeMeta().filePath, false);
            ai.unloadModel();
            setStatus("Model unloaded.");
        }
    }

    locals = models.localModels();
    if (ImGui::BeginTable("LocalModels", 8,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch, 2.4f);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("Arch/Quant", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Est VRAM", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("KV Cache", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Plan", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Speed", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
            const auto& m = locals[i];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextWrapped("%s%s", m.loaded ? "[LOADED] " : "", m.meta.fileName.c_str());
            ImGui::TableSetColumnIndex(1); ImGui::Text("%.2f GiB", m.meta.fileSizeBytes / 1073741824.0);
            ImGui::TableSetColumnIndex(2); ImGui::TextWrapped("%s / %s", m.meta.architecture.c_str(), m.meta.quantization.c_str());
            ImGui::TableSetColumnIndex(3); ImGui::Text("%.2f GiB", m.estimate.totalVramGiB());
            ImGui::TableSetColumnIndex(4); ImGui::Text("%.0f MiB", m.estimate.kvCacheMiB());
            ImGui::TableSetColumnIndex(5); ImGui::TextWrapped("%d/%u GPU (%s)", m.estimate.recommendedGpuLayers, m.meta.nLayers,
                                                              m.estimate.safeToRun ? "Safe" : "Tight");
            ImGui::TableSetColumnIndex(6); ImGui::Text("%.1f tok/s", m.lastTokensPerSec);
            ImGui::TableSetColumnIndex(7);
            if (ImGui::SmallButton(("Load##m" + std::to_string(i)).c_str())) {
                loadLocalModelEntry(models, ai, m);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!m.loaded || aiJobRunning_.load(std::memory_order_acquire));
            if (ImGui::SmallButton(("Test##m" + std::to_string(i)).c_str())) {
                std::string mPath = m.meta.filePath;
                std::string mName = m.meta.fileName;
                startAsyncAiJob(ai, "Self-Test " + mName, [this, &ai, mPath]() {
                    auto r = ai.runSelfTest();
                    return [this, mPath, r](AudioEngine&, ModelManager& mm, StudioProject&) {
                        mm.markModelLoaded(mPath, true, r.success, r.tokensPerSec);
                        setStatus(r.success ? ("Done! Self-test OK (" + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s)") : ("Done (Error): " + r.error));
                    };
                });
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton(("Del##m" + std::to_string(i)).c_str())) {
                std::string err;
                if (m.loaded) ai.unloadModel();
                models.removeLocalModel(m.meta.filePath, err);
            }
        }
        ImGui::EndTable();
    }

    // AI Debug & Inference Diagnostics Panel (shows exact CLI path, exit code, stdout, stderr, and parse reason)
    ImGui::Separator();
    if (ImGui::CollapsingHeader("AI Debug & Inference Diagnostics", ImGuiTreeNodeFlags_DefaultOpen)) {
#ifdef STUDIO_HAS_LIBINFER_DIRECT
        textColoredWrapped(ImVec4(0.25f, 1.0f, 0.55f, 1.0f),
                           "Inference Backend: libinfer C ABI (in-memory) [ACTIVE]");
#else
        bool cliExists = std::filesystem::exists(inferCliBuf_);
        textColoredWrapped(cliExists ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f) : ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
                           "infer_cli: %s [%s]", inferCliBuf_, cliExists ? "FOUND" : "MISSING");
#endif
        ImGui::TextWrapped("Primary models/ folder: %s", paths_.modelsDir.string().c_str());

        auto tr = ai.lastDebugTrace();
        if (!tr.hasRun) {
            ImGui::TextWrapped("No inference run yet. Click 'Test' on a loaded model or 'Compose Full Song' to inspect live diagnostics.");
        } else {
            // One-click clipboard copy buttons for easy error/log sharing
            if (ImGui::SmallButton("Copy Full Debug")) {
                std::string rep = "Command: " + tr.command + "\nExitCode: " + std::to_string(tr.exitCode) +
                                  "\nElapsed: " + std::to_string(tr.elapsedSec) + "s\nError: " + tr.error +
                                  "\nParser: " + tr.parseNote + "\n--- stdout ---\n" + tr.stdoutText +
                                  "\n--- stderr ---\n" + tr.stderrText;
                ImGui::SetClipboardText(rep.c_str());
                setStatus("Copied full AI debug report to clipboard.");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy Error")) {
                std::string errCopy = tr.error.empty() ? tr.parseNote : (tr.error + (tr.parseNote.empty() ? "" : (" | " + tr.parseNote)));
                ImGui::SetClipboardText(errCopy.c_str());
                setStatus("Copied AI error to clipboard.");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy Raw Output")) {
                ImGui::SetClipboardText(tr.stdoutText.c_str());
                setStatus("Copied raw AI model output to clipboard.");
            }

            textColoredWrapped(tr.exitCode == 0 && tr.error.empty() ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f)
                                                                    : ImVec4(1.0f, 0.40f, 0.35f, 1.0f),
                               "Last Run: Exit Code %d | %.2fs | %d tokens | Error: %s",
                               tr.exitCode, tr.elapsedSec, tr.tokensGenerated,
                               tr.error.empty() ? "None" : tr.error.c_str());
            if (ImGui::IsItemClicked()) {
                ImGui::SetClipboardText(tr.error.empty() ? tr.parseNote.c_str() : tr.error.c_str());
                setStatus("Copied error line to clipboard.");
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy error to clipboard");

            if (!tr.parseNote.empty()) {
                textColoredWrapped(ImVec4(0.95f, 0.85f, 0.35f, 1.0f), "Parser: %s", tr.parseNote.c_str());
            }
            ImGui::TextWrapped("Command: %s", tr.command.c_str());
            ImGui::BeginChild("##aiDebugOut", ImVec2(0, 120), true);
            textColoredWrapped(ImVec4(0.55f, 0.95f, 1.0f, 1.0f), "--- Model Output (stdout) ---");
            ImGui::TextWrapped("%s", tr.stdoutText.empty() ? "(empty)" : tr.stdoutText.c_str());
            if (!tr.stderrText.empty()) {
                ImGui::Separator();
                textColoredWrapped(ImVec4(1.0f, 0.65f, 0.40f, 1.0f), "--- Backend Log (stderr tail) ---");
                ImGui::TextWrapped("%s", tr.stderrText.c_str());
            }
            ImGui::EndChild();
        }
    }
}

void StudioUI::renderAudioSettings(AudioEngine& audio, StudioProject& proj) {
    static const int kSRs[] = {44100, 48000, 96000};
    static const char* kSRNames[] = {"44100 Hz", "48000 Hz", "96000 Hz"};
    static const int kBufs[] = {128, 256, 512, 1024};
    static const char* kBufNames[] = {"128 frames (~2.7ms)", "256 frames (~5.3ms)", "512 frames (~10.7ms, Recommended)", "1024 frames (~21.3ms)"};

    textColoredWrapped(audio.isStreamOpen() ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f) : ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
                       "Audio Stream: %s | Driver: %s | Device: %s | Callbacks: %llu (%.1f us)",
                       audio.isStreamOpen() ? "ACTIVE" : ("ERROR: " + audio.lastError()).c_str(),
                       audio.activeAudioDriver().c_str(), audio.activeDeviceName().c_str(),
                       static_cast<unsigned long long>(audio.callbackCount()), audio.lastCallbackUs());

    if (audioDevices_.empty()) audioDevices_ = audio.listPlaybackDevices();
    if (audioDeviceIdx_ < 0 || audioDeviceIdx_ >= static_cast<int>(audioDevices_.size())) audioDeviceIdx_ = 0;

    if (ImGui::BeginCombo("Audio Output Device", audioDevices_[audioDeviceIdx_].name.c_str())) {
        for (int i = 0; i < static_cast<int>(audioDevices_.size()); ++i) {
            bool sel = (i == audioDeviceIdx_);
            if (ImGui::Selectable(audioDevices_[i].name.c_str(), sel)) audioDeviceIdx_ = i;
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh##adev")) {
        audioDevices_ = audio.listPlaybackDevices();
        audioDeviceIdx_ = 0;
    }

    ImGui::Combo("Sample Rate", &audioSrIdx_, kSRNames, 3);
    ImGui::Combo("Buffer Size", &audioBufIdx_, kBufNames, 4);
    if (ImGui::Button("Apply Audio Engine Config")) {
        SDL_AudioDeviceID devId = audioDevices_[audioDeviceIdx_].id;
        setStatus(audio.reconfigure(kSRs[audioSrIdx_], kBufs[audioBufIdx_], devId)
                      ? ("Audio switched to: " + audio.activeDeviceName() + " (" + audio.activeAudioDriver() + ")")
                      : ("Audio reconfigure failed: " + audio.lastError()));
    }
    flowSameLine(180.0f);
    if (ImGui::Button("Test Audio (C Major)")) {
        audio.sendNoteOn(SynthEngineType::CustomSynth, 0, 60, 105);
        audio.sendNoteOn(SynthEngineType::CustomSynth, 0, 64, 100);
        audio.sendNoteOn(SynthEngineType::CustomSynth, 0, 67, 100);
        setStatus("Sent C Major test chord to " + audio.activeDeviceName());
    }
    flowSameLine(280.0f);
    if (ImGui::Button("Render Song to WAV (exports/render.wav)")) {
        std::string err;
        std::string wavPath = (paths_.exportsDir / "render.wav").string();
        setStatus(audio.renderSongToWav(proj.song, wavPath, err)
                      ? ("Rendered " + wavPath + "!") : err);
    }

    ImGui::Separator();
    auto fx = audio.effects().currentParams();
    bool fxChanged = false;
    fxChanged |= ImGui::Checkbox("DRY BYPASS (Disable All Effects)", &fx.dryBypass);
    fxChanged |= ImGui::SliderFloat("Master Volume", &fx.masterGain, 0.0f, 1.5f);
    fxChanged |= ImGui::Checkbox("Normalize / Soft-Clipper", &fx.normalizeEnabled);
    fxChanged |= ImGui::Checkbox("Reverb", &fx.reverbEnabled); ImGui::SameLine();
    fxChanged |= ImGui::SliderFloat("Mix##rev", &fx.reverbMix, 0.0f, 0.85f);
    fxChanged |= ImGui::Checkbox("Chorus", &fx.chorusEnabled); ImGui::SameLine();
    fxChanged |= ImGui::SliderFloat("Mix##cho", &fx.chorusMix, 0.0f, 0.8f);
    fxChanged |= ImGui::Checkbox("Ping-Pong Delay", &fx.delayEnabled); ImGui::SameLine();
    fxChanged |= ImGui::SliderFloat("Delay ms", &fx.delayTimeMs, 50.0f, 900.0f);
    fxChanged |= ImGui::Checkbox("3-Band EQ", &fx.eqEnabled);
    if (fx.eqEnabled) {
        fxChanged |= ImGui::SliderFloat("Low dB", &fx.eqLowDb, -12, 12);
        fxChanged |= ImGui::SliderFloat("Mid dB", &fx.eqMidDb, -12, 12);
        fxChanged |= ImGui::SliderFloat("High dB", &fx.eqHighDb, -12, 12);
    }
    fxChanged |= ImGui::Checkbox("Stereo Widener", &fx.stereoWidenEnabled); ImGui::SameLine();
    fxChanged |= ImGui::SliderFloat("Width", &fx.stereoWidth, 0.0f, 2.0f);
    fxChanged |= ImGui::Checkbox("Compressor", &fx.compressorEnabled); flowSameLine(110.0f);
    fxChanged |= ImGui::Checkbox("Distortion", &fx.distortionEnabled); flowSameLine(125.0f);
    fxChanged |= ImGui::Checkbox("Master Filter", &fx.filterEnabled);
    if (fx.filterEnabled) fxChanged |= ImGui::SliderFloat("Cutoff Hz##m", &fx.filterCutoffHz, 200.0f, 18000.0f);

    if (fxChanged) {
        proj.effects = fx;
        audio.effects().setParams(fx);
    }
}

void StudioUI::pumpLiveJam(AudioEngine& audio, LibInferEngine& ai, StudioProject& proj) {
    if (!liveJamActive_) return;

    auto& seq = audio.sequencer();
    const uint64_t ticksPerBar = static_cast<uint64_t>(proj.song.ppq) *
                                 (proj.song.timeSigs.empty() ? 4 : proj.song.timeSigs.front().numerator);
    double remSec = seq.durationSeconds() - seq.currentSeconds();

    // Helper: seamlessly append a new phrase onto the live song at the exact next bar boundary — ZERO stop, ZERO cut-off!
    auto appendPhraseSeamlessly = [&](const MidiSong& phrase, const std::string& statusNote) {
        uint64_t rawEnd = proj.song.totalTicks();
        uint64_t appendTick = ((rawEnd + ticksPerBar - 1) / std::max<uint64_t>(1, ticksPerBar)) * ticksPerBar;
        if (appendTick == 0) appendTick = ticksPerBar;

        // Match or add tracks cleanly without disturbing playing voices
        for (const auto& srcTrk : phrase.tracks) {
            MidiTrack* dstTrk = nullptr;
            for (auto& existing : proj.song.tracks) {
                if (existing.channel == srcTrk.channel) { dstTrk = &existing; break; }
            }
            if (!dstTrk) {
                MidiTrack nt = srcTrk;
                nt.notes.clear();
                proj.song.tracks.push_back(std::move(nt));
                dstTrk = &proj.song.tracks.back();
            }
            if (dstTrk->program != srcTrk.program) {
                dstTrk->programs.push_back({appendTick, srcTrk.channel, srcTrk.program});
            }
            dstTrk->name = srcTrk.name;
            dstTrk->program = srcTrk.program;
            dstTrk->engine = srcTrk.engine;
            for (auto n : srcTrk.notes) {
                n.id = proj.song.allocateNoteId();
                n.startTick += appendTick;
                dstTrk->notes.push_back(n);
            }
        }
        if (!phrase.tempoMap.empty()) {
            proj.song.tempoMap.push_back({appendTick, phrase.tempoMap.front().microsecondsPerQuarter});
        }
        // Publish lock-free WITHOUT calling restart() or allNotesOff() — audio continues 100% seamlessly!
        audio.sequencer().compileAndPublish(proj.song);
        if (!seq.isPlaying()) seq.play();
        setStatus(statusNote);
    };

    // 1. If a pre-generated phrase is ready and we are within 10s of the end, append it seamlessly ahead of time!
    bool didAppend = false;
    if (remSec < 10.0) {
        MidiSong nextSong;
        std::string nextStatus;
        bool ready = false;
        {
            std::lock_guard<std::mutex> lk(liveJamMtx_);
            if (liveJamHasNext_) {
                nextSong = std::move(liveJamNextPhrase_);
                nextStatus = liveJamNextStatus_;
                liveJamHasNext_ = false;
                ready = true;
            }
        }
        if (ready) {
            appendPhraseSeamlessly(nextSong, nextStatus);
            didAppend = true;
            remSec = seq.durationSeconds() - seq.currentSeconds();
        }
    }

    // 2. Safety net: if remaining playback drops below 3.0s while the local LLM is still thinking,
    //    instantly generate and append a seamless 4-bar bridge phrase (<1 ms) so Live Jam NEVER stops!
    if (!didAppend && remSec < 3.0) {
        LiveJamPlan planCopy = liveJamPlan_;
        MidiSong bridge;
        std::string st;
        AiComposer::composeLiveJamDuoPhrase(ai, planCopy, liveJamPromptBuf_, liveJamComplexity_,
                                            liveJamPhraseIdx_++, false, bridge, st, 4);
        appendPhraseSeamlessly(bridge, st + " (Seamless Bridge)");
    }

    // 3. Keep the next phrase pre-generated in the background so it is always ready before the playhead arrives
    bool needFetch = false;
    {
        std::lock_guard<std::mutex> lk(liveJamMtx_);
        if (!liveJamHasNext_ && !liveJamFetchingNext_) {
            needFetch = true;
            liveJamFetchingNext_ = true;
        }
    }
    if (needFetch) {
        if (liveJamThread_.joinable()) liveJamThread_.join();
        std::string promptSnap = liveJamPromptBuf_;
        LiveJamPlan planSnap = liveJamPlan_;
        float compSnap = liveJamComplexity_;
        uint32_t idx = liveJamPhraseIdx_++;
        bool useLlm = liveJamUseLlm_ && ai.isModelLoaded() && !aiJobRunning_.load(std::memory_order_acquire);
        liveJamThread_ = std::thread([this, &ai, promptSnap, planSnap, compSnap, idx, useLlm]() {
            MidiSong phrase;
            std::string st;
            AiComposer::composeLiveJamDuoPhrase(ai, planSnap, promptSnap, compSnap, idx, useLlm, phrase, st, 8);
            std::lock_guard<std::mutex> lk(liveJamMtx_);
            liveJamNextPhrase_ = std::move(phrase);
            liveJamNextStatus_ = st;
            liveJamHasNext_ = true;
            liveJamFetchingNext_ = false;
        });
    }
}

void StudioUI::renderLiveAiJam(AudioEngine& audio, LibInferEngine& ai, StudioProject& proj) {
    textColoredWrapped(ImVec4(0.0f, 0.95f, 0.85f, 1.0f),
                       "12. LIVE AI JAM — AUTONOMOUS 2-INSTRUMENT REAL-TIME PERFORMANCE");
    ImGui::TextWrapped("Describe the style and 2 instruments in your prompt — the AI chooses style, BPM, key, scale, and both instruments automatically and plays live!");
    ImGui::Separator();

    ImGui::InputTextMultiline("Live Performance Prompt", liveJamPromptBuf_, sizeof(liveJamPromptBuf_), ImVec2(-1, 72));

    // Quick clickable live prompt examples
    static const char* kExamples[] = {
        "Mozart style piano solo + Beethoven on drums",
        "Chopin romantic nocturne piano solo + expressive cello",
        "Miles Davis late-night jazz trumpet solo + upright bass",
        "Bach baroque harpsichord solo + violin counterpoint"
    };
    ImGui::TextDisabled("Examples:");
    for (int ei = 0; ei < 4; ++ei) {
        ImGui::SameLine();
        std::string btn = (ei == 0 ? "Mozart Piano + Beethoven Drums"
                          : ei == 1 ? "Chopin Piano + Cello"
                          : ei == 2 ? "Jazz Trumpet + Bass"
                                    : "Bach Harpsichord + Violin");
        if (ImGui::SmallButton(btn.c_str())) {
            std::snprintf(liveJamPromptBuf_, sizeof(liveJamPromptBuf_), "%s", kExamples[ei]);
            liveJamPlan_ = AiComposer::planLiveJamFromPrompt(ai, liveJamPromptBuf_, false);
        }
    }

    ImGui::Separator();
    ImGui::SetNextItemWidth(260.0f);
    ImGui::SliderFloat("Solo Complexity (Musician Virtuosity)", &liveJamComplexity_, 0.1f, 1.0f, "%.2f");
    flowSameLine(230.0f);
    ImGui::Checkbox("Use Local GGUF Model", &liveJamUseLlm_);

    // Show what the AI autonomously planned from the prompt
    static const char* kKeyNames[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    textColoredWrapped(ImVec4(0.65f, 0.88f, 1.0f, 1.0f),
                       "AI Auto-Director: %s  |  %.0f BPM  |  %s %s  |  Inst 1: %s  +  Inst 2: %s",
                       liveJamPlan_.style.c_str(), liveJamPlan_.bpm,
                       kKeyNames[liveJamPlan_.keyRootPc % 12], liveJamPlan_.scale.c_str(),
                       liveJamPlan_.inst1Name.c_str(), liveJamPlan_.inst2Name.c_str());

    ImGui::Separator();
    if (!liveJamActive_) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.65f, 0.35f, 1.0f));
        if (ImGui::Button("START LIVE PERFORMANCE", ImVec2(240, 38))) {
            liveJamPlan_ = AiComposer::planLiveJamFromPrompt(ai, liveJamPromptBuf_, false);
            liveJamPhraseIdx_ = 0;
            {
                std::lock_guard<std::mutex> lk(liveJamMtx_);
                liveJamHasNext_ = false;
            }
            // Generate and start phrase #1 immediately for instant live 2-instrument audio!
            MidiSong firstPhrase;
            std::string st;
            AiComposer::composeLiveJamDuoPhrase(ai, liveJamPlan_, liveJamPromptBuf_, liveJamComplexity_,
                                                liveJamPhraseIdx_++, false, firstPhrase, st, 8);
            proj.song = std::move(firstPhrase);
            syncSongToAudio(audio, proj.song);
            audio.sequencer().setLoop(false);
            audio.sequencer().restart();
            pianoRoll_.focusOnSong(proj.song);
            liveJamActive_ = true;
            setStatus("Live AI Performance STARTED! (" + st + ") — playing until you click STOP.");
        }
        ImGui::PopStyleColor();
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.18f, 0.22f, 1.0f));
        if (ImGui::Button("STOP LIVE PERFORMANCE", ImVec2(240, 38))) {
            liveJamActive_ = false;
            ai.cancelGeneration();
            audio.sequencer().stop();
            audio.sendAllNotesOff();
            setStatus("Done! Live AI Performance stopped.");
        }
        ImGui::PopStyleColor();
        flowSameLine(220.0f);
        if (ImGui::Button("Apply Prompt Edit Now", ImVec2(200, 38))) {
            liveJamPlan_ = AiComposer::planLiveJamFromPrompt(ai, liveJamPromptBuf_, false);
            std::lock_guard<std::mutex> lk(liveJamMtx_);
            liveJamHasNext_ = false; // triggers immediate generation of next phrase with new AI plan!
            setStatus("AI updated live jam (" + liveJamPlan_.inst1Name + " + " + liveJamPlan_.inst2Name + ") — transitioning smoothly!");
        }
        ImGui::Separator();
        textColoredWrapped(ImVec4(0.25f, 1.0f, 0.55f, 1.0f),
                           "LIVE ON AIR: Phrase #%u | %s | %.0f BPM | %s %s | %s + %s",
                           liveJamPhraseIdx_, liveJamPlan_.style.c_str(), liveJamPlan_.bpm,
                           kKeyNames[liveJamPlan_.keyRootPc % 12], liveJamPlan_.scale.c_str(),
                           liveJamPlan_.inst1Name.c_str(), liveJamPlan_.inst2Name.c_str());
    }
}

void StudioUI::renderMidiHardware(AudioEngine& /*audio*/, MidiHardwareIO& midiHw, VirtualPiano& piano) {
    textColoredWrapped(ImVec4(0.0f, 0.92f, 1.0f, 1.0f),
                       "13. HARDWARE MIDI KEYBOARD / PIANO IN & OUT SUITE");
    ImGui::TextWrapped("Backend: %s | Detected: %zu MIDI IN port(s), %zu MIDI OUT port(s) | Messages: %llu IN / %llu OUT",
                       midiHw.backendName().c_str(),
                       midiHw.inputPorts().size(), midiHw.outputPorts().size(),
                       static_cast<unsigned long long>(midiHw.messagesInCount()),
                       static_cast<unsigned long long>(midiHw.messagesOutCount()));

    if (ImGui::Button("Refresh / Detect Connected MIDI Keyboards")) {
        midiHw.refreshDevices();
        setStatus("Scanned hardware MIDI ports: " + std::to_string(midiHw.inputPorts().size()) +
                  " IN, " + std::to_string(midiHw.outputPorts().size()) + " OUT.");
    }
    ImGui::Separator();

    // MIDI INPUT (External Piano -> Studio)
    textColoredWrapped(midiHw.isInputOpen() ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f) : ImVec4(0.95f, 0.80f, 0.35f, 1.0f),
                       "EXTERNAL MIDI INPUT (Piano / Controller -> Studio): %s",
                       midiHw.isInputOpen() ? ("CONNECTED: " + midiHw.activeInputName()).c_str() : "Disconnected");

    const auto& inPorts = midiHw.inputPorts();
    if (inPorts.empty()) {
        ImGui::TextWrapped("No external MIDI input devices detected. Plug in a USB MIDI piano/keyboard and click Refresh.");
    } else {
        midiInSelectedIdx_ = std::clamp(midiInSelectedIdx_, 0, static_cast<int>(inPorts.size()) - 1);
        ImGui::SetNextItemWidth(std::min(420.0f, ImGui::GetContentRegionAvail().x - 200.0f));
        if (ImGui::BeginCombo("MIDI IN Port", inPorts[midiInSelectedIdx_].name.c_str())) {
            for (int i = 0; i < static_cast<int>(inPorts.size()); ++i) {
                bool sel = (i == midiInSelectedIdx_);
                if (ImGui::Selectable(inPorts[i].name.c_str(), sel)) midiInSelectedIdx_ = i;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        flowSameLine(180.0f);
        if (!midiHw.isInputOpen()) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.62f, 0.34f, 1.0f));
            if (ImGui::Button("Connect MIDI IN")) {
                std::string err;
                if (midiHw.openInput(midiInSelectedIdx_, err))
                    setStatus("Connected External MIDI IN: " + midiHw.activeInputName());
                else setStatus(err);
            }
            ImGui::PopStyleColor();
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.22f, 0.22f, 1.0f));
            if (ImGui::Button("Disconnect MIDI IN")) {
                midiHw.closeInput();
                setStatus("Disconnected External MIDI IN.");
            }
            ImGui::PopStyleColor();
        }
    }
    ImGui::Checkbox("Play Studio Synth from External Keyboard", &midiHw.routeInputToSynth); flowSameLine(250.0f);
    ImGui::Checkbox("Use External Keyboard for Note Training", &midiHw.routeInputToTrainer); flowSameLine(180.0f);
    ImGui::Checkbox("MIDI Thru (IN -> OUT)", &midiHw.midiThru);

    ImGui::Separator();

    // MIDI OUTPUT (Studio -> External Piano / Hardware Synth)
    textColoredWrapped(midiHw.isOutputOpen() ? ImVec4(0.25f, 1.0f, 0.55f, 1.0f) : ImVec4(0.95f, 0.80f, 0.35f, 1.0f),
                       "EXTERNAL MIDI OUTPUT (Studio -> External Piano / Synth): %s",
                       midiHw.isOutputOpen() ? ("CONNECTED: " + midiHw.activeOutputName()).c_str() : "Disconnected");

    const auto& outPorts = midiHw.outputPorts();
    if (outPorts.empty()) {
        ImGui::TextWrapped("No external MIDI output devices detected. Plug in a USB MIDI piano/synth and click Refresh.");
    } else {
        midiOutSelectedIdx_ = std::clamp(midiOutSelectedIdx_, 0, static_cast<int>(outPorts.size()) - 1);
        ImGui::SetNextItemWidth(std::min(420.0f, ImGui::GetContentRegionAvail().x - 200.0f));
        if (ImGui::BeginCombo("MIDI OUT Port", outPorts[midiOutSelectedIdx_].name.c_str())) {
            for (int i = 0; i < static_cast<int>(outPorts.size()); ++i) {
                bool sel = (i == midiOutSelectedIdx_);
                if (ImGui::Selectable(outPorts[i].name.c_str(), sel)) midiOutSelectedIdx_ = i;
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        flowSameLine(180.0f);
        if (!midiHw.isOutputOpen()) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.62f, 0.34f, 1.0f));
            if (ImGui::Button("Connect MIDI OUT")) {
                std::string err;
                if (midiHw.openOutput(midiOutSelectedIdx_, err))
                    setStatus("Connected External MIDI OUT: " + midiHw.activeOutputName());
                else setStatus(err);
            }
            ImGui::PopStyleColor();
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.22f, 0.22f, 1.0f));
            if (ImGui::Button("Disconnect MIDI OUT")) {
                midiHw.closeOutput();
                setStatus("Disconnected External MIDI OUT.");
            }
            ImGui::PopStyleColor();
        }
    }
    ImGui::Checkbox("Send Song / AI Playback to MIDI OUT", &midiHw.routePlaybackToMidiOut); flowSameLine(260.0f);
    ImGui::Checkbox("Send Virtual Piano Keys to MIDI OUT", &midiHw.routePianoToMidiOut);

    if (midiHw.isOutputOpen()) {
        if (ImGui::Button("Test MIDI OUT (Send C Major Chord)")) {
            midiHw.sendProgramChange(piano.channel, piano.gmProgram);
            midiHw.sendNoteOn(piano.channel, 60, 100);
            midiHw.sendNoteOn(piano.channel, 64, 96);
            midiHw.sendNoteOn(piano.channel, 67, 96);
            setStatus("Sent C Major chord to External MIDI OUT: " + midiHw.activeOutputName());
        }
        flowSameLine(180.0f);
        if (ImGui::Button("MIDI OUT All Notes Off")) {
            midiHw.sendAllNotesOff();
            setStatus("Sent All Notes Off (CC 123) to External MIDI OUT.");
        }
    }

    ImGui::Separator();
    ImGui::TextWrapped("Live Hardware MIDI IN/OUT Monitor (click any line to copy):");
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear##midimon")) midiHw.clearMonitorLog();

    auto mlog = midiHw.recentMonitorLog();
    bool newEv = (mlog.size() != lastMidiMonCount_);
    lastMidiMonCount_ = mlog.size();
    ImGui::BeginChild("##midiHwMonitor", ImVec2(0, 150), true);
    for (int i = 0; i < static_cast<int>(mlog.size()); ++i) {
        ImGui::PushID(i);
        bool isOut = (mlog[i].rfind("[OUT]", 0) == 0);
        ImGui::PushStyleColor(ImGuiCol_Text, isOut ? ImVec4(0.95f, 0.80f, 0.35f, 1.0f) : ImVec4(0.30f, 0.95f, 0.70f, 1.0f));
        if (ImGui::Selectable(mlog[i].c_str(), false)) ImGui::SetClipboardText(mlog[i].c_str());
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    if (autoScrollText_ && (newEv || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 10.0f)) {
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

} // namespace studio
