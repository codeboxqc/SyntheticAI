#include "application/studio_app.hpp"
#include "platform/hardware_info.hpp"
#include "ui/studio_theme.hpp"
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <cstdio>

namespace studio {

void StudioApp::createStarterDemoSong() {
    CompositionRequest req;
    req.prompt = "Starter Emotional Anime Piano Demo";
    req.genre = "Anime OST";
    req.mood = "Emotional";
    req.bpm = 108.0;
    req.keyRootPc = 9; // A minor
    req.scale = "minor";
    req.durationBars = 8;
    req.numInstruments = 3;
    std::string msg; bool used = false;
    AiComposer::composeSong(ai_, req, project_.song, msg, used);
    project_.song.title = "Starter Anime Piano Etude";
}

bool StudioApp::initialize() {
    // Enable full touchscreen support (touch -> ImGui mouse + dedicated multi-touch Virtual Piano)
    // and stabilize Linux ALSA/PulseAudio hardware period size across window focus switches
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    // Resolve portable cross-platform folders (exe directory, cwd, parent of build/Release)
    const char* basePath = SDL_GetBasePath();
    paths_ = StudioPaths::resolve(basePath);

    dpiScale_ = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (dpiScale_ <= 0.0f) dpiScale_ = 1.0f;

    window_ = SDL_CreateWindow("SDL3 AI MIDI Studio",
                               static_cast<int>(1520 * dpiScale_),
                               static_cast<int>(920 * dpiScale_),
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window_) return false;

    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) return false;
    SDL_SetRenderVSync(renderer_, 1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // Keep Docking enabled; leave NavEnableKeyboard off so QWERTY piano keys & Space sustain never trigger UI buttons
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    applyStudioTheme(StudioThemeMode::AnimeDark, dpiScale_);

    ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer3_Init(renderer_);

    // Core subsystems using resolved cross-platform paths (512-frame buffer for rock-solid Linux/Windows/macOS audio)
    audio_.initialize(48000, 512);
    midiHw_.initialize();
    audio_.instruments().loadPresetsFromDir(paths_.instrumentsDir.string());
    {
        std::vector<std::string> sfDirs = {
            (paths_.exeDir / "sounds").string(),
            paths_.soundsDir.string(),
            (paths_.dataRoot / "sounds").string()
        };
        auto sfs = AudioEngine::scanSoundFonts(sfDirs);
        std::string pickSf = (paths_.soundsDir / "FluidR3_GM.sf2").string();
        if (!std::filesystem::exists(pickSf) && !sfs.empty()) {
            // Prefer FluidR3_GM or any GM SoundFont before custom.sf2 on startup
            pickSf = sfs.front().path;
            for (const auto& sf : sfs) {
                std::string lo = sf.name;
                std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lo.find("fluid") != std::string::npos || lo.find("gm") != std::string::npos) {
                    pickSf = sf.path;
                    break;
                }
            }
        }
        std::string sfErr;
        audio_.loadSoundFont(pickSf, sfErr);
    }

    auto hw = detectHardwareInfo(paths_.dataRoot.string());
    models_.initialize(paths_.modelsDir.string(), hw);
    std::vector<std::string> extraDirs;
    for (const auto& d : paths_.modelSearchDirs) extraDirs.push_back(d.string());
    models_.setExtraSearchDirs(extraDirs);

    trainer_.loadHistory((paths_.configDir / "practice_history.json").string());

    // Build starter song BEFORE loading local GGUF so startup is instant (never blocks on LLM during init)
    createStarterDemoSong();

    // Auto-load local GGUF model on startup (remembers user's last choice when multiple models exist)
    auto locals = models_.localModels();
    if (!locals.empty()) {
        std::string lastPref = paths_.loadLastModelPath();
        int pickIdx = -1;
        if (!lastPref.empty()) {
            for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
                if (locals[i].meta.validGguf &&
                    (locals[i].meta.filePath == lastPref || locals[i].meta.fileName == lastPref)) {
                    pickIdx = i;
                    break;
                }
            }
        }
        if (pickIdx < 0) {
            for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
                if (locals[i].meta.validGguf) { pickIdx = i; break; }
            }
        }
        if (pickIdx >= 0) {
            const auto& m = locals[pickIdx];
            InferConfig cfg;
            cfg.modelPath = m.meta.filePath;
            cfg.inferCliPath = paths_.inferCliPath;
            cfg.contextLength = 4096;
            cfg.kvQuant = KvCacheQuant::Q8_0;
            cfg.gpuLayers = -1;
            std::string loadErr;
            if (ai_.loadModel(cfg, m.meta, m.estimate, loadErr)) {
                models_.markModelLoaded(m.meta.filePath, true);
                models_.selectModelIndex(pickIdx);
            }
        }
    }

    // Wire Virtual Piano note presses directly into Note-by-Note Training Mode & optional MIDI OUT!
    piano_.onUserNoteOn = [this](uint8_t pitch, uint8_t vel) {
        double nowSec = static_cast<double>(SDL_GetTicks()) * 0.001;
        if (trainer_.isActive()) trainer_.onUserKeyPressed(pitch, nowSec);
        if (midiHw_.isOutputOpen() && midiHw_.routePianoToMidiOut) {
            midiHw_.sendNoteOn(piano_.channel, pitch, vel);
        }
    };
    piano_.onUserNoteOff = [this](uint8_t pitch) {
        if (midiHw_.isOutputOpen() && midiHw_.routePianoToMidiOut) {
            midiHw_.sendNoteOff(piano_.channel, pitch);
        }
    };

    ui_.initialize(audio_, models_, ai_, trainer_, piano_, project_, paths_, window_);
    running_ = true;
    isShutDown_ = false;
    return true;
}

void StudioApp::run() {
    while (running_) {
        double nowSec = static_cast<double>(SDL_GetTicks()) * 0.001;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            bool touchHandledByPiano = false;
            if (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_FINGER_MOTION ||
                ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) {
                touchHandledByPiano = piano_.handleTouchEvent(ev, window_, audio_, nowSec, &project_.song);
            }
            if (!touchHandledByPiano) {
                ImGui_ImplSDL3_ProcessEvent(&ev);
            }
            if (ev.type == SDL_EVENT_QUIT ||
                (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ev.window.windowID == SDL_GetWindowID(window_))) {
                running_ = false;
            }
            if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                // Release held QWERTY keys when switching windows so keys don't get stuck
                piano_.releaseAll(audio_);
            }
            if ((ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && !ImGui::GetIO().WantTextInput) {
                piano_.handleKeyEvent(ev, audio_, nowSec, &project_.song);
            }
        }
        if (!running_) break;

        // 1. Drain incoming external hardware MIDI keyboard messages -> AudioEngine, VirtualPiano, Trainer, MIDI Thru
        MidiWireMessage wire;
        while (midiHw_.popIncoming(wire)) {
            uint8_t cmd = wire.status & 0xF0;
            uint8_t ch = wire.status & 0x0F;
            if (cmd == 0x90 && wire.d2 > 0) {
                piano_.onExternalNoteOn(wire.d1, wire.d2, audio_, nowSec, &project_.song, midiHw_.routeInputToSynth);
                if (midiHw_.midiThru && midiHw_.isOutputOpen()) midiHw_.sendNoteOn(ch, wire.d1, wire.d2);
            } else if (cmd == 0x80 || (cmd == 0x90 && wire.d2 == 0)) {
                piano_.onExternalNoteOff(wire.d1, audio_, nowSec, &project_.song, midiHw_.routeInputToSynth);
                if (midiHw_.midiThru && midiHw_.isOutputOpen()) midiHw_.sendNoteOff(ch, wire.d1);
            } else if (cmd == 0xB0) {
                if (midiHw_.routeInputToSynth) audio_.sendControlChange(piano_.engine, piano_.channel, wire.d1, wire.d2);
                if (wire.d1 == 64) piano_.sustainPedal = (wire.d2 >= 64);
                if (midiHw_.midiThru && midiHw_.isOutputOpen()) midiHw_.sendControlChange(ch, wire.d1, wire.d2);
            } else if (cmd == 0xC0) {
                piano_.gmProgram = wire.d1;
                if (midiHw_.routeInputToSynth) audio_.sendProgramChange(piano_.engine, piano_.channel, wire.d1);
                if (midiHw_.midiThru && midiHw_.isOutputOpen()) midiHw_.sendProgramChange(ch, wire.d1);
            } else if (cmd == 0xE0) {
                int16_t bend = static_cast<int16_t>(((wire.d2 << 7) | wire.d1) - 8192);
                piano_.pitchBend = bend;
                if (midiHw_.routeInputToSynth) audio_.sendPitchBend(piano_.engine, piano_.channel, bend);
                if (midiHw_.midiThru && midiHw_.isOutputOpen()) midiHw_.sendPitchBend(ch, bend);
            }
        }

        // 2. Drain lock-free sequencer MIDI OUT mirror -> external hardware synth / digital piano
        audio_.setMidiOutMirrorEnabled(midiHw_.isOutputOpen() && midiHw_.routePlaybackToMidiOut);
        AudioCommand outCmd;
        while (audio_.popMidiOutMirror(outCmd)) {
            if (!midiHw_.isOutputOpen() || !midiHw_.routePlaybackToMidiOut) continue;
            switch (outCmd.kind) {
                case AudioCommand::Kind::NoteOn:        midiHw_.sendNoteOn(outCmd.channel, outCmd.d1, outCmd.d2); break;
                case AudioCommand::Kind::NoteOff:       midiHw_.sendNoteOff(outCmd.channel, outCmd.d1); break;
                case AudioCommand::Kind::ProgramChange: midiHw_.sendProgramChange(outCmd.channel, outCmd.d1); break;
                case AudioCommand::Kind::ControlChange: midiHw_.sendControlChange(outCmd.channel, outCmd.d1, outCmd.d2); break;
                case AudioCommand::Kind::PitchBend:     midiHw_.sendPitchBend(outCmd.channel, outCmd.bend); break;
                default: break;
            }
        }

        trainer_.update(nowSec);

        // Periodic crash-recovery autosave every 60 seconds
        if (nowSec - lastAutosaveSec_ >= 60.0) {
            ProjectManager::saveAutosave(project_, paths_.projectsDir.string());
            lastAutosaveSec_ = nowSec;
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        ui_.render(audio_, midiHw_, models_, ai_, trainer_, piano_, project_, nowSec, dpiScale_);

        ImGui::Render();
        SDL_SetRenderDrawColor(renderer_, 14, 16, 28, 255);
        SDL_RenderClear(renderer_);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
        SDL_RenderPresent(renderer_);
    }
}

void StudioApp::shutdown() {
    if (isShutDown_) return;
    isShutDown_ = true;

    // 1. Stop background AI jobs & downloads first so no thread touches engine/model state
    ui_.shutdown(ai_);
    models_.cancelDownload();
    ai_.unloadModel();

    // 2. Stop audio stream callback & hardware MIDI cleanly BEFORE destroying SDL or synths
    audio_.shutdown();
    midiHw_.shutdown();

    // 3. Persist lightweight user state
    trainer_.saveHistory((paths_.configDir / "practice_history.json").string());
    ProjectManager::saveAutosave(project_, paths_.projectsDir.string());

    // 4. Tear down ImGui & SDL3 in strict reverse initialization order
    if (renderer_) {
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    SDL_Quit();
}

} // namespace studio
