cmake_minimum_required(VERSION 3.20)
project(SDL3_AI_MIDI_Studio VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Portable RPATH so executables always find libinfer/libllama/libggml in their own <exeDir> folder
if(APPLE)
    set(CMAKE_BUILD_RPATH "@executable_path;@loader_path")
    set(CMAKE_INSTALL_RPATH "@executable_path;@loader_path")
elseif(UNIX)
    set(CMAKE_BUILD_RPATH "$ORIGIN")
    set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()

option(STUDIO_ENABLE_FLUIDSYNTH "Link FluidSynth SoundFont2 synthesizer if found" ON)
option(STUDIO_ENABLE_LIBINFER   "Link codeboxqc/libinfer C ABI directly if present" ON)
option(STUDIO_FETCH_LIBINFER_PREBUILT "Download latest prebuilt codeboxqc/libinfer release (CUDA + Vulkan + Multi-CPU)" ON)
option(STUDIO_ENABLE_CURL       "Use libcurl for HTTPS model downloads if found" ON)
option(STUDIO_BUILD_TESTS       "Build automated CTest test suite" ON)
set(LIBINFER_ROOT "" CACHE PATH "Path to prebuilt or cloned codeboxqc/libinfer directory")

include(FetchContent)
find_package(Threads REQUIRED)

# 1. SDL3 (system package or FetchContent)
find_package(SDL3 QUIET)
if(NOT SDL3_FOUND)
    message(STATUS "SDL3 not found on system; fetching SDL3 via FetchContent...")
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG release-3.2.18
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(SDL3)
endif()

# 2. Dear ImGui (docking branch)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG docking
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui_sdl3 STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
)
target_include_directories(imgui_sdl3 PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_sdl3 PUBLIC SDL3::SDL3)

# 3. nlohmann/json (header-only)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

# 4. Optional FluidSynth
set(STUDIO_EXTRA_LIBS "")
set(STUDIO_EXTRA_INCLUDES "")
set(STUDIO_EXTRA_DEFS "")

if(STUDIO_ENABLE_FLUIDSYNTH)
    set(_fluidsynth_resolved FALSE)

    # On macOS Homebrew, fluidsynth.pc lists keg-only formulas (e.g. 'readline') in Requires.private.
    # Without their pkgconfig dirs, pkgconf --modversion succeeds (FLUIDSYNTH_FOUND=1)
    # while pkgconf --libs fails silently, leaving PkgConfig::FLUIDSYNTH empty.
    set(_studio_saved_prefix_path "${CMAKE_PREFIX_PATH}")
    if(APPLE)
        foreach(_hb_prefix "/opt/homebrew" "/usr/local")
            foreach(_keg readline ncurses libffi gettext openssl@3 fluid-synth)
                if(EXISTS "${_hb_prefix}/opt/${_keg}/lib/pkgconfig")
                    list(APPEND CMAKE_PREFIX_PATH "${_hb_prefix}/opt/${_keg}")
                endif()
            endforeach()
            if(EXISTS "${_hb_prefix}/lib/pkgconfig")
                list(APPEND CMAKE_PREFIX_PATH "${_hb_prefix}")
            endif()
        endforeach()
    endif()

    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(FLUIDSYNTH QUIET IMPORTED_TARGET fluidsynth)
        if(FLUIDSYNTH_FOUND AND FLUIDSYNTH_LINK_LIBRARIES)
            list(APPEND STUDIO_EXTRA_LIBS PkgConfig::FLUIDSYNTH)
            list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_FLUIDSYNTH=1)
            set(_fluidsynth_resolved TRUE)
            message(STATUS "FluidSynth found via pkg-config (PkgConfig::FLUIDSYNTH): ${FLUIDSYNTH_LINK_LIBRARIES}")
        elseif(FLUIDSYNTH_FOUND)
            message(STATUS "pkg-config found fluidsynth metadata without link libraries; falling back to CMake config / find_library.")
        endif()
    endif()

    if(NOT _fluidsynth_resolved)
        find_package(FluidSynth CONFIG QUIET)
        if(FluidSynth_FOUND AND TARGET FluidSynth::libfluidsynth)
            list(APPEND STUDIO_EXTRA_LIBS FluidSynth::libfluidsynth)
            list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_FLUIDSYNTH=1)
            set(_fluidsynth_resolved TRUE)
            message(STATUS "FluidSynth found via CMake config (FluidSynth::libfluidsynth).")
        endif()
    endif()

    set(CMAKE_PREFIX_PATH "${_studio_saved_prefix_path}")

    if(NOT _fluidsynth_resolved)
        find_path(FLUIDSYNTH_FALLBACK_INCLUDE_DIR
            NAMES fluidsynth.h
            HINTS
                ${FLUIDSYNTH_INCLUDEDIR}
                /opt/homebrew/opt/fluid-synth/include
                /opt/homebrew/include
                /usr/local/opt/fluid-synth/include
                /usr/local/include
        )
        find_library(FLUIDSYNTH_FALLBACK_LIBRARY
            NAMES fluidsynth libfluidsynth
            HINTS
                ${FLUIDSYNTH_LIBDIR}
                /opt/homebrew/opt/fluid-synth/lib
                /opt/homebrew/lib
                /usr/local/opt/fluid-synth/lib
                /usr/local/lib
        )
        if(FLUIDSYNTH_FALLBACK_INCLUDE_DIR AND FLUIDSYNTH_FALLBACK_LIBRARY)
            list(APPEND STUDIO_EXTRA_LIBS "${FLUIDSYNTH_FALLBACK_LIBRARY}")
            list(APPEND STUDIO_EXTRA_INCLUDES "${FLUIDSYNTH_FALLBACK_INCLUDE_DIR}")
            list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_FLUIDSYNTH=1)
            set(_fluidsynth_resolved TRUE)
            message(STATUS "FluidSynth found via find_library: ${FLUIDSYNTH_FALLBACK_LIBRARY}")
        endif()
    endif()
endif()

# 5. Optional libcurl (for in-app HuggingFace downloads; falls back to curl CLI / WinHTTP)
if(STUDIO_ENABLE_CURL)
    find_package(CURL QUIET)
    if(CURL_FOUND)
        list(APPEND STUDIO_EXTRA_LIBS CURL::libcurl)
        list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_CURL=1)
        message(STATUS "libcurl found; enabling native HTTPS downloads.")
    endif()
endif()

# 6. codeboxqc/libinfer integration (prebuilt latest release with CUDA/Vulkan/Multi-CPU, or source/local)
set(STUDIO_LIBINFER_PREBUILT_DIR "")
if(STUDIO_ENABLE_LIBINFER)
    set(_libinfer_resolved FALSE)

    # 6a. Prebuilt codeboxqc/libinfer release (latest infer.h + infer.dll/.so/.dylib + cuda/ + vulkan/ + multi-ISA CPU)
    if(STUDIO_FETCH_LIBINFER_PREBUILT AND NOT LIBINFER_ROOT)
        set(_pre_dir "${CMAKE_BINARY_DIR}/_deps/libinfer-prebuilt")
        string(TOLOWER "${CMAKE_GENERATOR_PLATFORM};${CMAKE_VS_PLATFORM_NAME};${CMAKE_SYSTEM_PROCESSOR}" _arch_probe)
        if(_arch_probe MATCHES "arm64|aarch64")
            set(_arch_tag "arm64")
        else()
            set(_arch_tag "x64")
        endif()

        if(WIN32)
            set(_asset_name "libinfer-windows-${_arch_tag}.zip")
            set(_lib_file "${_pre_dir}/infer.lib")
        elseif(APPLE)
            set(_asset_name "libinfer-macos-${_arch_tag}.zip")
            set(_lib_file "${_pre_dir}/libinfer.dylib")
        else()
            set(_asset_name "libinfer-linux-${_arch_tag}.zip")
            set(_lib_file "${_pre_dir}/libinfer.so")
        endif()

        if(NOT EXISTS "${_pre_dir}/infer.h" OR NOT EXISTS "${_lib_file}")
            set(_asset_url "https://github.com/codeboxqc/libinfer/releases/download/latest/${_asset_name}")
            set(_zip_path "${_pre_dir}/${_asset_name}")
            file(MAKE_DIRECTORY "${_pre_dir}")
            message(STATUS "Fetching latest prebuilt libinfer (${_asset_name})...")
            file(DOWNLOAD "${_asset_url}" "${_zip_path}"
                STATUS _dl_status
                SHOW_PROGRESS
            )
            list(GET _dl_status 0 _dl_code)
            if(_dl_code EQUAL 0 AND EXISTS "${_zip_path}")
                file(ARCHIVE_EXTRACT INPUT "${_zip_path}" DESTINATION "${_pre_dir}")
            else()
                list(GET _dl_status 1 _dl_msg)
                message(WARNING "Could not download prebuilt libinfer (${_dl_msg}); falling back to source/CLI.")
            endif()
        endif()

        if(EXISTS "${_pre_dir}/infer.h" AND EXISTS "${_lib_file}")
            list(APPEND STUDIO_EXTRA_LIBS "${_lib_file}")
            list(APPEND STUDIO_EXTRA_INCLUDES "${_pre_dir}")
            list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_LIBINFER_DIRECT=1)
            set(STUDIO_LIBINFER_PREBUILT_DIR "${_pre_dir}")
            set(_libinfer_resolved TRUE)
            message(STATUS "Using latest prebuilt codeboxqc/libinfer at: ${_pre_dir}")
        endif()
    endif()

    # 6b. Local prebuilt LIBINFER_ROOT (or prebuilt third_party/libinfer/build)
    set(_local_libinfer_root "${LIBINFER_ROOT}")
    if(NOT _local_libinfer_root AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/libinfer/include/infer.h")
        set(_local_libinfer_root "${CMAKE_SOURCE_DIR}/third_party/libinfer")
    endif()
    if(NOT _libinfer_resolved AND _local_libinfer_root AND
       (EXISTS "${_local_libinfer_root}/infer.h" OR EXISTS "${_local_libinfer_root}/include/infer.h"))
        find_library(LIBINFER_LIB NAMES infer libinfer
            PATHS
                "${_local_libinfer_root}"
                "${_local_libinfer_root}/lib"
                "${_local_libinfer_root}/build"
                "${_local_libinfer_root}/build/Release"
                "${_local_libinfer_root}/build/lib"
                "${_local_libinfer_root}/build/lib/Release"
            NO_DEFAULT_PATH)
        if(LIBINFER_LIB)
            list(APPEND STUDIO_EXTRA_LIBS "${LIBINFER_LIB}")
            if(EXISTS "${_local_libinfer_root}/include/infer.h")
                list(APPEND STUDIO_EXTRA_INCLUDES "${_local_libinfer_root}/include")
            else()
                list(APPEND STUDIO_EXTRA_INCLUDES "${_local_libinfer_root}")
            endif()
            list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_LIBINFER_DIRECT=1)
            get_filename_component(_libinfer_lib_dir "${LIBINFER_LIB}" DIRECTORY)
            set(STUDIO_LIBINFER_PREBUILT_DIR "${_libinfer_lib_dir}")
            if(UNIX AND NOT APPLE)
                list(APPEND CMAKE_BUILD_RPATH "${_libinfer_lib_dir}" "${_libinfer_lib_dir}/bin")
            endif()
            set(_libinfer_resolved TRUE)
            message(STATUS "Using prebuilt libinfer at: ${LIBINFER_LIB}")
        endif()
    endif()

    # 6c. Vendored source fallback (third_party/libinfer)
    if(NOT _libinfer_resolved AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/libinfer/CMakeLists.txt")
        set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
        set(INFER_BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
        set(INFER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(INFER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        if(NOT DEFINED GGML_CUDA)
            find_package(CUDAToolkit QUIET)
            if(CUDAToolkit_FOUND)
                set(GGML_CUDA ON CACHE BOOL "" FORCE)
                message(STATUS "CUDA Toolkit found; enabling GGML_CUDA for GPU inference.")
            endif()
        endif()
        add_subdirectory(third_party/libinfer)
        list(APPEND STUDIO_EXTRA_LIBS infer_core)
        list(APPEND STUDIO_EXTRA_INCLUDES "${CMAKE_SOURCE_DIR}/third_party/libinfer/include")
        list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_LIBINFER_DIRECT=1)
        set(_libinfer_resolved TRUE)
        message(STATUS "Using vendored codeboxqc/libinfer submodule.")
    endif()

    if(NOT _libinfer_resolved)
        message(WARNING "STUDIO_ENABLE_LIBINFER=ON but libinfer not found; using infer_cli bridge.")
    endif()
endif()

# Platform libs for hardware detection & native Hardware MIDI IN/OUT
if(WIN32)
    list(APPEND STUDIO_EXTRA_LIBS dxgi winhttp winmm)
elseif(APPLE)
    find_library(COREMIDI_FRAMEWORK CoreMIDI)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation)
    if(COREMIDI_FRAMEWORK)
        list(APPEND STUDIO_EXTRA_LIBS ${COREMIDI_FRAMEWORK} ${COREFOUNDATION_FRAMEWORK})
    endif()
elseif(UNIX AND NOT APPLE)
    list(APPEND STUDIO_EXTRA_LIBS dl)
    find_package(ALSA QUIET)
    if(ALSA_FOUND)
        list(APPEND STUDIO_EXTRA_LIBS ALSA::ALSA)
        list(APPEND STUDIO_EXTRA_DEFS STUDIO_HAS_ALSA=1)
        message(STATUS "ALSA found; enabling Linux hardware MIDI IN/OUT sequencer.")
    endif()
endif()

# Core studio library (shared between GUI executable and automated tests)
add_library(studio_core STATIC
    src/midi/midi_file.cpp
    src/midi/midi_sequencer.cpp
    src/midi/midi_hardware.cpp
    src/instruments/instrument_bank.cpp
    src/instruments/sf2_writer.cpp
    src/audio/opl_synth.cpp
    src/audio/custom_synth.cpp
    src/effects/audio_effects.cpp
    src/audio/audio_engine.cpp
    src/training/note_trainer.cpp
    src/platform/hardware_info.cpp
    src/models/gguf_inspector.cpp
    src/models/model_manager.cpp
    src/ai/libinfer_engine.cpp
    src/composer/ai_composer.cpp
    src/composer/LiveHelper.cpp
    src/composer/LiveHelper.h
    src/project/project_manager.cpp
)
target_include_directories(studio_core PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${STUDIO_EXTRA_INCLUDES}
)
target_compile_definitions(studio_core PUBLIC ${STUDIO_EXTRA_DEFS})
target_link_libraries(studio_core PUBLIC
    SDL3::SDL3
    nlohmann_json::nlohmann_json
    Threads::Threads
    ${STUDIO_EXTRA_LIBS}
)

if(MSVC)
    target_compile_options(studio_core PRIVATE /W4 /permissive- /Zc:__cplusplus)
else()
    target_compile_options(studio_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Main GUI Application
set(STUDIO_APP_SOURCES
    src/main/main.cpp
    src/application/studio_app.cpp
    src/piano/virtual_piano.cpp
    src/ui/studio_theme.cpp
    src/ui/piano_roll_editor.cpp
    src/ui/studio_ui.cpp
)
if(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/syth.ico")
    list(APPEND STUDIO_APP_SOURCES cmake/app_icon.rc)
endif()
add_executable(SDL3_AI_MIDI_Studio ${STUDIO_APP_SOURCES})
target_link_libraries(SDL3_AI_MIDI_Studio PRIVATE studio_core imgui_sdl3)

# Ensure portable <exeDir>/{config,exports,instruments,projects,sounds,models} exist & receive starter files
foreach(dir assets models sounds instruments projects exports config)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/${dir}")
endforeach()
if(EXISTS "${CMAKE_SOURCE_DIR}/config/studio_config.json")
    configure_file(config/studio_config.json "${CMAKE_BINARY_DIR}/config/studio_config.json" COPYONLY)
endif()
add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DSRC=${CMAKE_SOURCE_DIR}
        -DDST=$<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
        -P "${CMAKE_SOURCE_DIR}/cmake/sync_portable_dirs.cmake"
)

if(STUDIO_LIBINFER_PREBUILT_DIR)
    add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSRC=${STUDIO_LIBINFER_PREBUILT_DIR}
            -DDST=$<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
            -P "${CMAKE_SOURCE_DIR}/cmake/copy_libinfer_runtime.cmake"
    )
    if(WIN32)
        add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:SDL3::SDL3>
                $<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
        )
    elseif(UNIX AND NOT APPLE)
        set_target_properties(SDL3_AI_MIDI_Studio PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    elseif(APPLE)
        set_target_properties(SDL3_AI_MIDI_Studio PROPERTIES BUILD_RPATH "@loader_path" INSTALL_RPATH "@loader_path")
    endif()
elseif(WIN32)
    foreach(_rt_target SDL3::SDL3 infer_core llama ggml ggml-base ggml-cpu ggml-cuda ggml-vulkan ggml-opencl ggml-blas)
        if(TARGET ${_rt_target})
            add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:${_rt_target}>
                    $<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
            )
        endif()
    endforeach()
    if(CUDAToolkit_FOUND AND CUDAToolkit_BIN_DIR)
        file(GLOB _cuda_rt_dlls
            "${CUDAToolkit_BIN_DIR}/cudart64_*.dll"
            "${CUDAToolkit_BIN_DIR}/cublas64_*.dll"
            "${CUDAToolkit_BIN_DIR}/cublasLt64_*.dll"
        )
        foreach(_cuda_dll ${_cuda_rt_dlls})
            add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_cuda_dll}"
                    $<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
            )
        endforeach()
    endif()
elseif(UNIX AND NOT APPLE)
    set_target_properties(SDL3_AI_MIDI_Studio PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
    foreach(_rt_target infer_core llama ggml ggml-base ggml-cpu ggml-cuda ggml-vulkan ggml-opencl ggml-blas)
        if(TARGET ${_rt_target})
            add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:${_rt_target}>
                    $<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
            )
        endif()
    endforeach()
elseif(APPLE)
    set_target_properties(SDL3_AI_MIDI_Studio PROPERTIES BUILD_RPATH "@loader_path" INSTALL_RPATH "@loader_path")
    foreach(_rt_target infer_core llama ggml ggml-base ggml-cpu ggml-metal ggml-blas)
        if(TARGET ${_rt_target})
            add_custom_command(TARGET SDL3_AI_MIDI_Studio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:${_rt_target}>
                    $<TARGET_FILE_DIR:SDL3_AI_MIDI_Studio>
            )
        endif()
    endforeach()
endif()

# Automated Test Suite
if(STUDIO_BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/tests/test_studio.cpp")
    enable_testing()
    add_executable(studio_tests tests/test_studio.cpp)
    target_link_libraries(studio_tests PRIVATE studio_core)
    if(UNIX AND NOT APPLE)
        set_target_properties(studio_tests PROPERTIES BUILD_RPATH "$ORIGIN")
    elseif(APPLE)
        set_target_properties(studio_tests PROPERTIES BUILD_RPATH "@executable_path;@loader_path")
    endif()
    add_test(NAME StudioAutomatedSuite COMMAND studio_tests)
endif()