#pragma once
#include "imgui.h"
#include <cstddef>

namespace UI {
    struct Fonts {
        ImFont* Regular = nullptr;
        ImFont* Small   = nullptr;
        ImFont* Bold    = nullptr;
        ImFont* Title   = nullptr;
        ImFont* Hero    = nullptr;
    };

    struct ThemeState {
        int   R = 175;
        int   G = 36;
        int   B = 52;
        bool  AnimatedBg   = true;
        bool  RainbowTheme = false;
        bool  AlwaysOnTop  = false;
    };

    extern Fonts      g_Fonts;
    extern ThemeState g_Theme;

    ImU32  AccentCol(int alpha = 255, int delta = 0);
    ImVec4 AccentVec4(float alpha = 1.0f, int delta = 0);

    namespace Light {
        inline constexpr ImVec4 TextInk       = ImVec4(0.086f, 0.094f, 0.125f, 1.00f);
        inline constexpr ImVec4 TextSecondary = ImVec4(0.275f, 0.300f, 0.365f, 1.00f);
        inline constexpr ImVec4 TextMuted     = ImVec4(0.470f, 0.502f, 0.580f, 1.00f);
        inline constexpr ImVec4 Emerald       = ImVec4(0.078f, 0.580f, 0.314f, 1.00f);
        inline constexpr ImVec4 Amber         = ImVec4(0.851f, 0.467f, 0.024f, 1.00f);
        inline constexpr ImVec4 Crimson       = ImVec4(0.769f, 0.188f, 0.235f, 1.00f);
        inline constexpr ImVec4 Cobalt        = ImVec4(0.145f, 0.388f, 0.922f, 1.00f);
        inline constexpr ImVec4 Slate         = ImVec4(0.420f, 0.455f, 0.540f, 1.00f);
    }

    void ApplyWhiteRoomTheme(float s = 1.0f);
    void DrawWhiteRoomBackground(ImDrawList* draw, ImVec2 winPos, ImVec2 winSize, float s = 1.0f);
    void ShowTooltip(const char* text);

    void DrawWhiteCard(ImDrawList* draw, ImVec2 min, ImVec2 max, float alpha = 1.0f, float rounding = 14.0f);
    bool AnimatedButton(const char* label, const ImVec2& size = ImVec2(0, 0), bool accentText = false);
    bool Toggle2(const char* label, bool* v);
    bool SearchBox(const char* id, const char* hint, char* buf, size_t bufSize, float width);

    void DrawBadge(const char* text, ImVec4 color);
    void DrawTableBadge(const char* text, ImVec4 color);
    void DrawSpinner(ImDrawList* dl, ImVec2 center, float radius, ImU32 col);
}
