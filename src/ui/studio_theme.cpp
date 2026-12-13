
#include "ui/studio_theme.hpp"
#include <imgui.h>
#include <algorithm>
#include <cmath>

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

void renderAnimeLoadingOverlay(double nowSec, float dpiScale,
                               const std::string& headline,
                               const std::string& subline,
                               float progress01,
                               bool* showOverlayFlag,
                               const char* skipButtonLabel,
                               const char* windowId) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.04f, 0.05f, 0.10f, 0.94f));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;
    if (ImGui::Begin(windowId, nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p0 = vp->Pos;
        ImVec2 sz = vp->Size;
        ImVec2 center(p0.x + sz.x * 0.5f, p0.y + sz.y * 0.42f);
        float s = std::max(0.75f, dpiScale);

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
            float cometW = pbW * 0.34f;
            float slide = static_cast<float>(0.5 + 0.5 * std::sin(nowSec * 3.1));
            float cx = pbX + slide * (pbW - cometW);
            dl->AddRectFilled(ImVec2(cx, pbY), ImVec2(cx + cometW, pbY + pbH),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.88f, 1.0f, 0.95f)), 6.0f * s);
        }

        if (showOverlayFlag && skipButtonLabel) {
            ImGui::SetCursorScreenPos(ImVec2(center.x - 135.0f * s, pbY + 26.0f * s));
            if (ImGui::Button(skipButtonLabel, ImVec2(270.0f * s, 32.0f * s))) {
                *showOverlayFlag = false;
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

} // namespace studio