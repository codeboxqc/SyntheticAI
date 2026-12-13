#include "application/studio_app.hpp"
#include "platform/hardware_info.hpp"
#include "ui/studio_theme.hpp"
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>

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

void StudioApp::renderStartupLoadingOverlay(double nowSec, const std::string& headline,
                                            const std::string& subline, float progress01,
                                            bool allowSkipButton) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.04f, 0.05f, 0.10f, 0.98f));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin("##StartupAiLoaderOverlay", nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p0 = vp->Pos;
        ImVec2 sz = vp->Size;
        ImVec2 center(p0.x + sz.x * 0.5f, p0.y + sz.y * 0.42f);
        float s = dpiScale_;

        // 1. Subtle animated cosmic floating particles across background
        for (int i = 0; i < 28; ++i) {
            double ph = nowSec * (0.35 + (i % 5) * 0.12) + i * 1.73;
            float px = p0.x + sz.x * static_cast<float>(0.08 + 0.84 * (0.5 + 0.5 * std::sin(ph * 0.7 + i)));
            float py = p0.y + sz.y * static_cast<float>(0.08 + 0.84 * (0.5 + 0.5 * std::cos(ph * 0.5 + i * 2.1)));
            float pr = (1.8f + static_cast<float>(i % 4) * 1.1f) * s;
            float alpha = 0.15f + 0.25f * static_cast<float>(0.5 + 0.5 * std::sin(nowSec * 2.4 + i));
            ImU32 pcol = (i % 2 == 0)
                             ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.90f, 1.0f, alpha))
                             : ImGui::ColorConvertFloat4ToU32(ImVec4(0.72f, 0.38f, 1.0f, alpha));
            dl->AddCircleFilled(ImVec2(px, py), pr, pcol, 12);
        }

        // 2. Pulsing outer & inner radial neon rings + counter-rotating orbital arcs
        float pulse = static_cast<float>(0.5 + 0.5 * std::sin(nowSec * 3.2));
        float rOuter = (68.0f + pulse * 6.0f) * s;
        float rMid   = (50.0f - pulse * 3.0f) * s;
        float rCore  = (24.0f + pulse * 4.0f) * s;

        dl->AddCircle(center, rOuter + 14.0f * s,
                      ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.85f, 1.0f, 0.14f + 0.10f * pulse)), 64, 2.0f * s);
        dl->AddCircleFilled(center, rCore,
                            ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.65f, 1.0f, 0.24f + 0.18f * pulse)), 48);

        // Counter-rotating neon arcs
        auto drawArc = [&](float radius, float a0, float a1, ImVec4 col, float thick) {
            dl->PathClear();
            dl->PathArcTo(center, radius, a0, a1, 36);
            dl->PathStroke(ImGui::ColorConvertFloat4ToU32(col), 0, thick);
        };
        float ang1 = static_cast<float>(nowSec * 2.6);
        float ang2 = static_cast<float>(-nowSec * 1.9);
        drawArc(rOuter, ang1, ang1 + 1.85f, ImVec4(0.0f, 0.94f, 1.0f, 0.95f), 4.0f * s);
        drawArc(rOuter, ang1 + 3.14159f, ang1 + 4.99f, ImVec4(0.0f, 0.94f, 1.0f, 0.65f), 3.5f * s);
        drawArc(rMid, ang2, ang2 + 2.10f, ImVec4(0.75f, 0.40f, 1.0f, 0.95f), 3.5f * s);
        drawArc(rMid, ang2 + 3.14159f, ang2 + 5.10f, ImVec4(0.20f, 1.0f, 0.68f, 0.80f), 3.0f * s);

        // Orbiting glowing nodes
        for (int k = 0; k < 4; ++k) {
            float ka = ang1 + k * 1.570796f;
            ImVec2 np(center.x + std::cos(ka) * rOuter, center.y + std::sin(ka) * rOuter);
            dl->AddCircleFilled(np, 5.0f * s, ImGui::ColorConvertFloat4ToU32(ImVec4(0.45f, 0.98f, 1.0f, 0.95f)), 16);
        }

        // 3. Animated 24-Bar Equalizer & Ripple Piano Wave underneath the orbital core
        constexpr int kBars = 24;
        float barW = 9.0f * s;
        float barGap = 4.5f * s;
        float totalBarsW = kBars * barW + (kBars - 1) * barGap;
        float barsX0 = center.x - totalBarsW * 0.5f;
        float barsBaseY = center.y + rOuter + 66.0f * s;
        for (int b = 0; b < kBars; ++b) {
            double w1 = std::sin(nowSec * 5.2 + b * 0.42);
            double w2 = std::cos(nowSec * 3.4 - b * 0.27);
            float hNorm = static_cast<float>(0.20 + 0.80 * (0.5 + 0.32 * w1 + 0.18 * w2));
            float bh = (10.0f + hNorm * 38.0f) * s;
            float bx = barsX0 + b * (barW + barGap);
            float tCol = static_cast<float>(b) / static_cast<float>(kBars - 1);
            ImVec4 bc(0.05f + 0.70f * tCol, 0.92f - 0.35f * tCol, 1.0f, 0.90f);
            dl->AddRectFilled(ImVec2(bx, barsBaseY - bh), ImVec2(bx + barW, barsBaseY),
                              ImGui::ColorConvertFloat4ToU32(bc), 3.0f * s);
        }

        // Mini animated 14-key rippling piano keyboard below equalizer bars
        constexpr int kKeys = 14;
        float kw = 18.0f * s;
        float kh = 34.0f * s;
        float kx0 = center.x - (kKeys * kw) * 0.5f;
        float ky0 = barsBaseY + 14.0f * s;
        int activeRippleKey = static_cast<int>(std::fmod(nowSec * 9.0, static_cast<double>(kKeys)));
        for (int k = 0; k < kKeys; ++k) {
            bool lit = (k == activeRippleKey || k == (activeRippleKey + 4) % kKeys || k == (activeRippleKey + 7) % kKeys);
            float pressOffset = lit ? 3.0f * s : 0.0f;
            ImU32 kcol = lit ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.92f, 1.0f, 0.95f))
                             : ImGui::ColorConvertFloat4ToU32(ImVec4(0.86f, 0.90f, 0.98f, 0.85f));
            dl->AddRectFilled(ImVec2(kx0 + k * kw + 1.0f, ky0 + pressOffset),
                              ImVec2(kx0 + (k + 1) * kw - 1.0f, ky0 + kh + pressOffset), kcol, 2.5f * s);
        }

        // 4. Centered Title, Status & Shimmer Progress Bar
        float textY = ky0 + kh + 24.0f * s;
        auto drawCenteredText = [&](float y, const std::string& txt, ImVec4 col) {
            ImVec2 tsz = ImGui::CalcTextSize(txt.c_str());
            dl->AddText(ImVec2(center.x - tsz.x * 0.5f, y), ImGui::ColorConvertFloat4ToU32(col), txt.c_str());
        };

        drawCenteredText(center.y - rOuter - 52.0f * s,
                         "SDL3 AI MIDI STUDIO — NEURAL AUDIO WORKSTATION",
                         ImVec4(0.0f, 0.92f, 1.0f, 1.0f));
        drawCenteredText(textY, headline, ImVec4(0.95f, 0.97f, 1.0f, 1.0f));
        drawCenteredText(textY + 24.0f * s, subline, ImVec4(0.55f, 0.86f, 1.0f, 0.95f));

        // Animated shimmer progress track
        float pbW = std::min(460.0f * s, sz.x * 0.72f);
        float pbH = 12.0f * s;
        float pbX = center.x - pbW * 0.5f;
        float pbY = textY + 54.0f * s;
        dl->AddRectFilled(ImVec2(pbX, pbY), ImVec2(pbX + pbW, pbY + pbH),
                          ImGui::ColorConvertFloat4ToU32(ImVec4(0.12f, 0.16f, 0.26f, 1.0f)), 6.0f * s);
        if (progress01 >= 0.0f) {
            float fillW = std::clamp(progress01, 0.05f, 1.0f) * pbW;
            dl->AddRectFilled(ImVec2(pbX, pbY), ImVec2(pbX + fillW, pbY + pbH),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.88f, 1.0f, 0.95f)), 6.0f * s);
        } else {
            // Indeterminate sweeping neon comet while loading GGUF weights into RAM/VRAM
            float cometW = pbW * 0.34f;
            float slide = static_cast<float>(0.5 + 0.5 * std::sin(nowSec * 3.1));
            float cx = pbX + slide * (pbW - cometW);
            dl->AddRectFilled(ImVec2(cx, pbY), ImVec2(cx + cometW, pbY + pbH),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.88f, 1.0f, 0.95f)), 6.0f * s);
        }

        if (allowSkipButton) {
            ImGui::SetCursorScreenPos(ImVec2(center.x - 135.0f * s, pbY + 26.0f * s));
            if (ImGui::Button("Enter Studio (Continue in Background)", ImVec2(270.0f * s, 32.0f * s))) {
                startupOverlayActive_.store(false, std::memory_order_release);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void StudioApp::presentSplashStep(const std::string& stageMsg, float progress01) {
    if (!window_ || !renderer_) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        ImGui_ImplSDL3_ProcessEvent(&ev);
    }
    double nowSec = static_cast<double>(SDL_GetTicks()) * 0.001;
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    renderStartupLoadingOverlay(nowSec, "STARTING SDL3 AI MIDI STUDIO...", stageMsg, progress01, false);
    ImGui::Render();
    SDL_SetRenderDrawColor(renderer_, 10, 12, 24, 255);
    SDL_RenderClear(renderer_);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
    SDL_RenderPresent(renderer_);
}

bool StudioApp::initialize() {
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    // Resolve strict portable <exeDir>/ folders across Windows, Linux, macOS, ARM64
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
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr; // Keep imgui.ini inside <exeDir>/config/
    static std::string sIniPath = (paths_.configDir / "imgui.ini").string();
    io.IniFilename = sIniPath.c_str();
    applyStudioTheme(StudioThemeMode::AnimeDark, dpiScale_);

    ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer3_Init(renderer_);

    appStartSec_ = static_cast<double>(SDL_GetTicks()) * 0.001;
    // Immediately render Frame #1 so the window NEVER displays a black screen!
    presentSplashStep("Initializing Real-Time SDL3 Audio & Synth Engines...", 0.15f);

    audio_.initialize(48000, 512);
    midiHw_.initialize();
    audio_.instruments().loadPresetsFromDir(paths_.instrumentsDir.string());

    // Ensure <exeDir>/sounds/custom.sf2 exists on first launch so exe/sounds/ always contains custom.sf2
    {
        std::filesystem::path exeCustomSf2 = paths_.soundsDir / "custom.sf2";
        if (!std::filesystem::exists(exeCustomSf2)) {
            presentSplashStep("Building Starter Custom SoundFont (sounds/custom.sf2)...", 0.30f);
            std::string sfBuildErr;
            audio_.instruments().exportCustomSoundFont(exeCustomSf2.string(), sfBuildErr);
        }
    }

    presentSplashStep("Loading SoundFont & General MIDI Instrument Banks...", 0.45f);
    {
        std::vector<std::string> sfDirs = { paths_.soundsDir.string() };
        for (const auto& r : paths_.extraReadDirs) sfDirs.push_back((r / "sounds").string());
        auto sfs = AudioEngine::scanSoundFonts(sfDirs);
        std::string pickSf = (paths_.soundsDir / "FluidR3_GM.sf2").string();
        if (!std::filesystem::exists(pickSf) && !sfs.empty()) {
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

    presentSplashStep("Inspecting Hardware VRAM/RAM & GGUF AI Models...", 0.65f);
    auto hw = detectHardwareInfo(paths_.exeDir.string());
    models_.initialize(paths_.modelsDir.string(), hw);
    std::vector<std::string> extraDirs;
    for (const auto& d : paths_.modelSearchDirs) extraDirs.push_back(d.string());
    models_.setExtraSearchDirs(extraDirs);

    trainer_.loadHistory((paths_.configDir / "practice_history.json").string());
    createStarterDemoSong();

    // Wire Virtual Piano note presses directly into Note-by-Note Training Mode & optional MIDI OUT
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

    // Queue missing default models (MIDI-LLM_Llama-3.2-1B.f16, llama-midi-v9-2.f16, llama-midi-v9-2.Q8_0) automatically!
    models_.queueMissingDefaultModels();

    // Load local GGUF AI model into RAM/VRAM on a background thread while the 60 FPS startup animation runs smoothly!
    auto locals = models_.localModels();
    int pickIdx = -1;
    if (!locals.empty()) {
        std::string lastPref = paths_.loadLastModelPath();
        if (!lastPref.empty()) {
            for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
                if (locals[i].meta.validGguf &&
                    (locals[i].meta.filePath == lastPref || locals[i].meta.fileName == lastPref)) {
                    pickIdx = i;
                    break;
                }
            }
        }
        if (pickIdx < 0) pickIdx = models_.findPreferredDefaultLocalIndex();
    }

    if (pickIdx >= 0 && pickIdx < static_cast<int>(locals.size())) {
        ManagedModelEntry chosen = locals[pickIdx];
        {
            std::lock_guard<std::mutex> lk(startupMtx_);
            startupModelName_ = chosen.meta.fileName;
            startupStageText_ = "Loading AI Model into Memory: " + chosen.meta.fileName + " ...";
        }
        startupOverlayActive_.store(true, std::memory_order_release);
        startupLoaderRunning_.store(true, std::memory_order_release);
        startupLoaderThread_ = std::thread([this, chosen, pickIdx]() {
            InferConfig cfg;
            cfg.modelPath = chosen.meta.filePath;
            cfg.inferCliPath = paths_.inferCliPath;
            cfg.contextLength = 4096;
            cfg.kvQuant = KvCacheQuant::Q8_0;
            cfg.gpuLayers = -1;
            std::string loadErr;
            if (ai_.loadModel(cfg, chosen.meta, chosen.estimate, loadErr)) {
                models_.markModelLoaded(chosen.meta.filePath, true);
                models_.selectModelIndex(pickIdx);
            } else {
                std::lock_guard<std::mutex> lk(startupMtx_);
                startupStageText_ = "Model Load Warning: " + loadErr;
            }
            startupLoaderRunning_.store(false, std::memory_order_release);
        });
    } else {
        std::lock_guard<std::mutex> lk(startupMtx_);
        startupStageText_ = models_.isDownloading()
                                ? "Auto-Downloading Default AI Models into models/ ..."
                                : "Ready — Entering Studio Workspace...";
        startupOverlayActive_.store(true, std::memory_order_release);
    }

    running_ = true;
    isShutDown_ = false;
    return true;
}

void StudioApp::run() {
    while (running_) {
        double nowSec = static_cast<double>(SDL_GetTicks()) * 0.001;
        bool overlayOn = startupOverlayActive_.load(std::memory_order_acquire);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            bool touchHandledByPiano = false;
            if (!overlayOn && (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_FINGER_MOTION ||
                               ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED)) {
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
                piano_.releaseAll(audio_);
            }
            if (!overlayOn && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && !ImGui::GetIO().WantTextInput) {
                piano_.handleKeyEvent(ev, audio_, nowSec, &project_.song);
            }
        }
        if (!running_) break;

        // If a default model just finished auto-downloading and no AI model is loaded in memory yet, auto-load it!
        std::string newlyDownloaded = models_.popLastCompletedModelPath();
        if (!newlyDownloaded.empty() && !ai_.isModelLoaded() && !startupLoaderRunning_.load(std::memory_order_acquire)) {
            auto locals = models_.localModels();
            for (int i = 0; i < static_cast<int>(locals.size()); ++i) {
                if (locals[i].meta.filePath == newlyDownloaded && locals[i].meta.validGguf) {
                    if (startupLoaderThread_.joinable()) startupLoaderThread_.join();
                    ManagedModelEntry chosen = locals[i];
                    {
                        std::lock_guard<std::mutex> lk(startupMtx_);
                        startupModelName_ = chosen.meta.fileName;
                        startupStageText_ = "Loading Newly Downloaded AI Model into Memory: " + chosen.meta.fileName;
                    }
                    startupLoaderRunning_.store(true, std::memory_order_release);
                    startupLoaderThread_ = std::thread([this, chosen, i]() {
                        InferConfig cfg;
                        cfg.modelPath = chosen.meta.filePath;
                        cfg.inferCliPath = paths_.inferCliPath;
                        cfg.contextLength = 4096;
                        cfg.kvQuant = KvCacheQuant::Q8_0;
                        cfg.gpuLayers = -1;
                        std::string err;
                        if (ai_.loadModel(cfg, chosen.meta, chosen.estimate, err)) {
                            models_.markModelLoaded(chosen.meta.filePath, true);
                            models_.selectModelIndex(i);
                        }
                        startupLoaderRunning_.store(false, std::memory_order_release);
                    });
                    break;
                }
            }
        }

        // Dismiss startup animated overlay once AI model has finished loading into memory (after smooth >=1.35s intro)
        if (overlayOn) {
            bool loaderBusy = startupLoaderRunning_.load(std::memory_order_acquire);
            bool hasModel = ai_.isModelLoaded();
            if (!loaderBusy && (hasModel || !models_.isDownloading()) && (nowSec - appStartSec_ >= 1.35)) {
                startupOverlayActive_.store(false, std::memory_order_release);
                overlayOn = false;
            }
        }

        // 1. Drain incoming external hardware MIDI keyboard messages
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

        // 2. Drain lock-free sequencer MIDI OUT mirror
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

        if (nowSec - lastAutosaveSec_ >= 60.0) {
            ProjectManager::saveAutosave(project_, paths_.projectsDir.string());
            lastAutosaveSec_ = nowSec;
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        if (overlayOn) {
            std::string sub;
            {
                std::lock_guard<std::mutex> lk(startupMtx_);
                sub = startupStageText_;
            }
            bool loaderBusy = startupLoaderRunning_.load(std::memory_order_acquire);
            float prog = -1.0f;
            std::string head = loaderBusy ? "LOADING AI MODEL INTO MEMORY..." : "PREPARING AI ENGINE...";
            if (!loaderBusy && models_.isDownloading() && !ai_.isModelLoaded()) {
                head = "DOWNLOADING DEFAULT AI MODEL INTO MEMORY...";
                sub = models_.downloadStatus();
                prog = models_.downloadProgress();
            } else if (!loaderBusy && ai_.isModelLoaded()) {
                head = "AI MODEL LOADED IN MEMORY!";
                sub = "Active Model: " + ai_.activeMeta().fileName;
                prog = 1.0f;
            }
            renderStartupLoadingOverlay(nowSec, head, sub, prog, !loaderBusy || (nowSec - appStartSec_ > 2.5));
        } else {
            ui_.render(audio_, midiHw_, models_, ai_, trainer_, piano_, project_, nowSec, dpiScale_);
        }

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

    ui_.shutdown(ai_);
    models_.cancelDownload();
    ai_.cancelGeneration();
    if (startupLoaderThread_.joinable()) startupLoaderThread_.join();
    ai_.unloadModel();

    audio_.shutdown();
    midiHw_.shutdown();

    trainer_.saveHistory((paths_.configDir / "practice_history.json").string());
    ProjectManager::saveAutosave(project_, paths_.projectsDir.string());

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
