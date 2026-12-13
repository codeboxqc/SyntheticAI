
#pragma once
#include <string>

namespace studio {

enum class StudioThemeMode { AnimeDark = 0, StudioLight = 1 };

void applyStudioTheme(StudioThemeMode mode, float dpiScale = 1.0f);

// Shared anime neural loading overlay (used at startup and when loading/switching GGUF models in memory)
void renderAnimeLoadingOverlay(double nowSec, float dpiScale,
                               const std::string& headline,
                               const std::string& subline,
                               float progress01 = -1.0f,
                               bool* showOverlayFlag = nullptr,
                               const char* skipButtonLabel = "Continue in Background",
                               const char* windowId = "##AnimeAiLoaderOverlay");

} // namespace studio