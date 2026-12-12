
#include "ui/studio_theme.hpp"
#include <imgui.h>

namespace studio {

void applyStudioTheme(StudioThemeMode mode, float dpiScale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle{};
    s.WindowRounding = 8.0f;
    s.ChildRounding = 6.0f;
    s.FrameRounding = 5.0f;
    s.PopupRounding = 6.0f;
    s.GrabRounding = 4.0f;
    s.TabRounding = 6.0f;
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.WindowPadding = ImVec2(10, 10);
    s.FramePadding = ImVec2(8, 5);
    s.ItemSpacing = ImVec2(8, 6);

    if (mode == StudioThemeMode::AnimeDark) {
        ImGui::StyleColorsDark();
        auto& c = s.Colors;
        c[ImGuiCol_WindowBg]         = ImVec4(0.06f, 0.07f, 0.12f, 0.98f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.08f, 0.09f, 0.16f, 0.95f);
        c[ImGuiCol_PopupBg]          = ImVec4(0.09f, 0.10f, 0.18f, 0.98f);
        c[ImGuiCol_Border]           = ImVec4(0.23f, 0.31f, 0.56f, 0.45f);
        c[ImGuiCol_FrameBg]          = ImVec4(0.11f, 0.13f, 0.22f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.17f, 0.22f, 0.38f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.24f, 0.18f, 0.46f, 1.00f);
        c[ImGuiCol_TitleBg]          = ImVec4(0.05f, 0.06f, 0.11f, 1.00f);
        c[ImGuiCol_TitleBgActive]    = ImVec4(0.11f, 0.14f, 0.28f, 1.00f);
        c[ImGuiCol_Header]           = ImVec4(0.23f, 0.53f, 1.00f, 0.35f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.00f, 0.90f, 1.00f, 0.48f);
        c[ImGuiCol_HeaderActive]     = ImVec4(0.62f, 0.31f, 0.87f, 0.72f);
        c[ImGuiCol_Button]           = ImVec4(0.17f, 0.25f, 0.48f, 0.85f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.00f, 0.78f, 0.95f, 0.92f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.62f, 0.31f, 0.87f, 1.00f);
        c[ImGuiCol_SliderGrab]       = ImVec4(0.00f, 0.90f, 1.00f, 1.00f);
        c[ImGuiCol_SliderGrabActive] = ImVec4(0.62f, 0.31f, 0.87f, 1.00f);
        c[ImGuiCol_CheckMark]        = ImVec4(0.00f, 0.90f, 1.00f, 1.00f);
        c[ImGuiCol_Tab]              = ImVec4(0.10f, 0.12f, 0.22f, 1.00f);
        c[ImGuiCol_TabHovered]       = ImVec4(0.23f, 0.53f, 1.00f, 0.85f);
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19090
        c[ImGuiCol_TabSelected]      = ImVec4(0.38f, 0.22f, 0.68f, 1.00f);
#else
        c[ImGuiCol_TabActive]        = ImVec4(0.38f, 0.22f, 0.68f, 1.00f);
#endif
        c[ImGuiCol_PlotHistogram]    = ImVec4(0.00f, 0.88f, 1.00f, 1.00f);
        c[ImGuiCol_PlotLines]        = ImVec4(0.68f, 0.42f, 1.00f, 1.00f);
        c[ImGuiCol_Text]             = ImVec4(0.92f, 0.95f, 1.00f, 1.00f);
    } else {
        ImGui::StyleColorsLight();
        auto& c = s.Colors;
        c[ImGuiCol_WindowBg]         = ImVec4(0.95f, 0.96f, 0.99f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.24f, 0.48f, 0.94f, 0.85f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.14f, 0.62f, 0.96f, 0.95f);
        c[ImGuiCol_SliderGrab]       = ImVec4(0.38f, 0.24f, 0.80f, 1.00f);
    }

    if (dpiScale > 1.01f) s.ScaleAllSizes(dpiScale);
}

} // namespace studio