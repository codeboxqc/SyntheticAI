
#pragma once

namespace studio {

enum class StudioThemeMode { AnimeDark = 0, StudioLight = 1 };

void applyStudioTheme(StudioThemeMode mode, float dpiScale = 1.0f);

} // namespace studio