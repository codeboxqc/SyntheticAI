@echo off
setlocal enabledelayedexpansion

echo === SDL3 AI MIDI Studio — Visual Studio 2022 (x64) Builder ===

if not exist "third_party\libinfer\CMakeLists.txt" (
    echo [1/4] Cloning codeboxqc/libinfer...
    if not exist "third_party" mkdir third_party
    git clone --depth 1 https://github.com/codeboxqc/libinfer.git third_party\libinfer
)
if not exist "third_party\libinfer\third_party\llama.cpp\CMakeLists.txt" (
    echo [2/4] Cloning llama.cpp for libinfer...
    if not exist "third_party\libinfer\third_party" mkdir third_party\libinfer\third_party
    git clone --depth 1 https://github.com/ggml-org/llama.cpp.git third_party\libinfer\third_party\llama.cpp
)

echo [3/4] Building libinfer (Release x64)...
cmake -S third_party\libinfer -B third_party\libinfer\build\windows-vs2022 -G "Visual Studio 17 2022" -A x64
if errorlevel 1 goto :err
cmake --build third_party\libinfer\build\windows-vs2022 --config Release --parallel
if errorlevel 1 goto :err

echo [4/4] Configuring & Building SDL3_AI_MIDI_Studio (Release x64)...
set "TOOLCHAIN_ARG="
if defined VCPKG_ROOT (
    if exist "%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" (
        set "TOOLCHAIN_ARG=-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake"
    )
)
cmake -S . -B build\windows-vs2022 -G "Visual Studio 17 2022" -A x64 %TOOLCHAIN_ARG%
if errorlevel 1 goto :err
cmake --build build\windows-vs2022 --config Release --parallel
if errorlevel 1 goto :err

ctest --test-dir build\windows-vs2022 -C Release --output-on-failure
echo.
echo === DONE! Executable: build\windows-vs2022\Release\SDL3_AI_MIDI_Studio.exe ===
pause
exit /b 0

:err
echo.
echo [ERROR] Build failed! Ensure Visual Studio 2022 (C++ Desktop workload), CMake, and Git are installed.
pause
exit /b 1
