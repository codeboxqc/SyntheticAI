<div align="center">

# 🎹 SDL3 AI MIDI Studio

**Cross-Platform AI-Powered MIDI Workstation, Synthesizer & Piano Roll Studio**

[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux%20%7C%20macOS-0078D4?style=for-the-badge&logo=cmake&logoColor=white)](#-cross-platform-build)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](#)
[![SDL3](https://img.shields.io/badge/SDL3-3.2.18-1E88E5?style=for-the-badge&logo=libsdl&logoColor=white)](#)
[![Dear ImGui](https://img.shields.io/badge/UI-Dear%20ImGui%20Docking-8E24AA?style=for-the-badge)](#)
[![License: MIT](https://img.shields.io/badge/License-MIT-2EA44F?style=for-the-badge)](LICENSE)

</div>

---

## ✨ Features

| Area | Highlights |
| :--- | :--- |
| 🎼 **MIDI & Sequencing** | Multi-track MIDI file import/export, sequencer, virtual 88-key piano, and interactive piano roll editor |
| 🤖 **AI Composition** | Local LLM-assisted MIDI generation via [`libinfer`](https://github.com/codeboxqc/libinfer) / `llama.cpp` GGUF models with hardware-aware profiling |
| 🔊 **Audio & Synthesis** | Built-in custom synthesizer, OPL FM synthesizer, optional FluidSynth SoundFont2 (`.sf2`) support, and audio effects |
| 🔌 **Hardware MIDI I/O** | Native cross-platform MIDI IN/OUT via **WinMM** (Windows), **ALSA** (Linux), and **CoreMIDI** (macOS) |
| 🎓 **Note Trainer** | Interactive note-by-note practice & training mode |
| 🖥️ **Modern Docking UI** | Powered by **SDL3** + **Dear ImGui (docking)** with `anime_dark` theme and HiDPI support |

---




[screenshot_009.bmp](https://github.com/user-attachments/files/36291525/screenshot_009.bmp)
[screenshot_003.bmp](https://github.com/user-attachments/files/36291524/screenshot_003.bmp)


## 🛠️ Cross-Platform Build

Each platform uses its own isolated build directory (`build/<preset>`) so Windows, Linux, and macOS builds can coexist in the same workspace without `CMakeCache.txt` conflicts.

### 🪟 Windows (Visual Studio 2022 — x64)

```powershell
# Using CMake Presets
cmake --preset windows-vs2022
cmake --build --preset windows-vs2022-release --parallel
ctest --test-dir build/windows-vs2022 -C Release --output-on-failure
```

Or run the helper script (also clones & builds `libinfer`):

```bat
build_vs2022.bat
```

You can also open `SDL3_AI_MIDI_Studio.sln` directly in **Visual Studio 2022**.

### 🐧 Linux

```bash
# Install dependencies (Ubuntu/Debian)
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build git pkg-config \
  libfluidsynth-dev libcurl4-openssl-dev \
  libasound2-dev libpulse-dev libx11-dev libxext-dev libxrandr-dev \
  libxcursor-dev libxfixes-dev libxi-dev libxss-dev libwayland-dev \
  libxkbcommon-dev libdrm-dev libgbm-dev libgl1-mesa-dev

# Configure, build, and test
cmake --preset linux-release
cmake --build --preset linux-release --parallel
ctest --test-dir build/linux-release --output-on-failure
```

### 🍎 macOS

```bash
brew install cmake ninja fluid-synth curl sdl3

cmake --preset macos-release
cmake --build --preset macos-release --parallel
ctest --test-dir build/macos-release --output-on-failure
```

---

## ⚙️ CMake Options

| Option | Default | Description |
| :--- | :---: | :--- |
| `STUDIO_ENABLE_FLUIDSYNTH` | `ON` | Link FluidSynth SoundFont2 synthesizer if available |
| `STUDIO_ENABLE_LIBINFER` | `OFF` | Link `codeboxqc/libinfer` C ABI directly if present |
| `STUDIO_ENABLE_CURL` | `ON` | Use `libcurl` for HTTPS model downloads if available |
| `STUDIO_BUILD_TESTS` | `ON` | Build the automated `studio_tests` CTest suite |

---

## 📁 Project Layout

```text
SyntheticAI/
├── .github/workflows/build.yml   # CI matrix: Linux (x64/arm64), Windows (x64), macOS (arm64)
├── config/studio_config.json     # Default audio, UI, and AI runtime configuration
├── src/
│   ├── ai/                       # libinfer engine integration
│   ├── application/              # Main StudioApp lifecycle
│   ├── audio/                    # Audio engine, OPL synth, custom synth, lock-free ring
│   ├── composer/                 # AI composer
│   ├── effects/                  # Audio effects
│   ├── instruments/              # Instrument bank
│   ├── main/                     # Application entry point
│   ├── midi/                     # MIDI file, sequencer, hardware I/O
│   ├── models/                   # GGUF inspector & model manager
│   ├── piano/                    # Virtual piano
│   ├── platform/                 # Hardware info & platform paths
│   ├── project/                  # Project save/load & autosave
│   ├── training/                 # Note-by-note trainer
│   └── ui/                       # Dear ImGui studio UI, theme, piano roll editor
├── tests/                        # Automated CTest suite
├── CMakeLists.txt
├── CMakePresets.json
└── LICENSE                       # MIT License
```

---

## 📄 License

This project is licensed under the **MIT License** — see the [LICENSE](LICENSE) file for details.
