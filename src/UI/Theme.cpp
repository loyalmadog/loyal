#define IMGUI_DEFINE_MATH_OPERATORS
#include "Theme.h"
#include "imgui_internal.h"
#include <cmath>
#include <map>
#include <vector>

namespace UI {
    Fonts      g_Fonts;
    ThemeState g_Theme;

    ImU32 AccentCol(int alpha, int delta) {
        int r = ImClamp(g_Theme.R + delta, 0, 255);
        int g = ImClamp(g_Theme.G + delta, 0, 255);
        int b = ImClamp(g_Theme.B + delta, 0, 255);
        return IM_COL32(r, g, b, ImClamp(alpha, 0, 255));
    }

    ImVec4 AccentVec4(float alpha, int delta) {
        float r = ImClamp(g_Theme.R + delta, 0, 255) / 255.0f;
        float g = ImClamp(g_Theme.G + delta, 0, 255) / 255.0f;
        float b = ImClamp(g_Theme.B + delta, 0, 255) / 255.0f;
        return ImVec4(r, g, b, alpha);
    }

    void ApplyWhiteRoomTheme(float s) {
        ImGuiStyle& style = ImGui::GetStyle();

        style.AntiAliasedLines       = true;
        style.AntiAliasedFill        = true;
        style.AntiAliasedLinesUseTex = true;
        style.CurveTessellationTol   = 0.15f;
        style.CircleTessellationMaxError = 0.05f;

        style.WindowRounding    = 14.0f * s;
        style.ChildRounding     = 14.0f * s;
        style.FrameRounding     = 10.0f * s;
        style.PopupRounding     = 12.0f * s;
        style.GrabRounding      = 10.0f * s;
        style.ScrollbarRounding = 8.0f * s;
        style.TabRounding       = 6.0f * s;

        style.WindowPadding     = ImVec2(0.0f, 0.0f);
        style.FramePadding      = ImVec2(10.0f * s, 8.0f * s);
        style.CellPadding       = ImVec2(12.0f * s, 7.0f * s);
        style.ItemSpacing       = ImVec2(10.0f * s, 8.0f * s);
        style.ItemInnerSpacing  = ImVec2(10.0f * s, 5.0f * s);
        style.ScrollbarSize     = 10.0f * s;

        style.WindowBorderSize  = 1.8f * s;
        style.ChildBorderSize   = 1.4f * s;
        style.FrameBorderSize   = 1.4f * s;
        style.PopupBorderSize   = 1.5f * s;
        style.TabBorderSize     = 0.0f;

        ImVec4* c = style.Colors;
        c[ImGuiCol_Text]                 = ImColor(22, 24, 32, 255).Value;
        c[ImGuiCol_TextDisabled]         = ImColor(120, 128, 148, 255).Value;

        c[ImGuiCol_TitleBg]              = ImColor(238, 240, 246, 255).Value;
        c[ImGuiCol_TitleBgActive]        = ImColor(238, 240, 246, 255).Value;

        c[ImGuiCol_WindowBg]             = ImColor(246, 248, 251, 252).Value;
        c[ImGuiCol_ChildBg]              = ImColor(255, 255, 255, 200).Value;
        c[ImGuiCol_PopupBg]              = ImColor(248, 249, 252, 252).Value;

        c[ImGuiCol_PlotLines]            = AccentVec4();
        c[ImGuiCol_FrameBg]              = ImColor(225, 229, 238, 255).Value;
        c[ImGuiCol_FrameBgHovered]       = ImColor(212, 218, 230, 255).Value;
        c[ImGuiCol_FrameBgActive]        = ImColor(198, 206, 220, 255).Value;

        c[ImGuiCol_Button]               = ImColor(226, 230, 240, 255).Value;
        c[ImGuiCol_ButtonHovered]        = ImColor(210, 216, 230, 255).Value;
        c[ImGuiCol_ButtonActive]         = ImColor(194, 202, 218, 255).Value;

        c[ImGuiCol_Border]               = ImColor(148, 156, 174, 235).Value;
        c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
        c[ImGuiCol_Separator]            = ImColor(204, 210, 222, 210).Value;

        c[ImGuiCol_ScrollbarBg]          = ImColor(234, 237, 244, 255).Value;
        c[ImGuiCol_ScrollbarGrab]        = ImColor(190, 198, 212, 255).Value;
        c[ImGuiCol_ScrollbarGrabHovered] = ImColor(160, 170, 190, 255).Value;
        c[ImGuiCol_ScrollbarGrabActive]  = AccentVec4();

        c[ImGuiCol_Header]               = AccentVec4(0.14f);
        c[ImGuiCol_HeaderHovered]        = AccentVec4(0.22f);
        c[ImGuiCol_HeaderActive]         = AccentVec4(0.32f);

        c[ImGuiCol_CheckMark]            = AccentVec4();
        c[ImGuiCol_SliderGrab]           = ImColor((g_Theme.R + 240) / 2, (g_Theme.G + 240) / 2, (g_Theme.B + 240) / 2, 255).Value;
        c[ImGuiCol_SliderGrabActive]     = AccentVec4();

        c[ImGuiCol_Tab]                  = ImColor(226, 230, 240, 255).Value;
        c[ImGuiCol_TabHovered]           = ImColor(255, 255, 255, 250).Value;
        c[ImGuiCol_TabActive]            = ImColor(255, 255, 255, 255).Value;

        c[ImGuiCol_TableHeaderBg]        = ImColor(232, 236, 245, 255).Value;
        c[ImGuiCol_TableBorderStrong]    = ImColor(178, 186, 204, 220).Value;
        c[ImGuiCol_TableBorderLight]     = ImColor(214, 220, 232, 180).Value;
        c[ImGuiCol_TableRowBg]           = ImVec4(0, 0, 0, 0);
        c[ImGuiCol_TableRowBgAlt]        = ImColor(228, 233, 244, 95).Value;

        c[ImGuiCol_ModalWindowDimBg]     = ImColor(18, 22, 34, 125).Value;
    }

    struct BgNode {
        float x, y, vx, vy, radius;
        bool crimson;
    };

    void DrawWhiteRoomBackground(ImDrawList* draw, ImVec2 winPos, ImVec2 winSize, float s) {
        const float dt = ImClamp(ImGui::GetIO().DeltaTime, 0.001f, 0.05f);
        const float t  = static_cast<float>(ImGui::GetTime());

        draw->PushClipRect(
            ImVec2(winPos.x + 2.0f * s, winPos.y + 2.0f * s),
            ImVec2(winPos.x + winSize.x - 2.0f * s, winPos.y + winSize.y - 2.0f * s),
            true
        );

        const float step  = 92.0f * s;
        const float drift = std::fmod(t * 28.0f * s, step);
        const ImU32 lineCol        = IM_COL32(182, 192, 212, 138);
        const ImU32 accentGridCol  = AccentCol(46);

        int idx = 0;
        for (float offset = -winSize.y - step; offset < winSize.x + winSize.y + step; offset += step, ++idx) {
            float x1 = offset + drift;
            ImU32 c1 = (idx % 3 == 0) ? accentGridCol : lineCol;
            draw->AddLine(
                ImVec2(winPos.x + x1, winPos.y),
                ImVec2(winPos.x + x1 + winSize.y, winPos.y + winSize.y),
                c1, ((idx % 3 == 0) ? 1.4f : 1.1f) * s
            );
            float x2 = offset - drift;
            draw->AddLine(
                ImVec2(winPos.x + x2 + winSize.y, winPos.y),
                ImVec2(winPos.x + x2, winPos.y + winSize.y),
                lineCol, 1.1f * s
            );
        }

        const float scanX = std::fmod(t * 95.0f * s, winSize.x + 320.0f * s) - 160.0f * s;
        draw->AddLine(
            ImVec2(winPos.x + scanX, winPos.y),
            ImVec2(winPos.x + scanX - 110.0f * s, winPos.y + winSize.y),
            AccentCol(34), 44.0f * s
        );
        draw->AddLine(
            ImVec2(winPos.x + scanX, winPos.y),
            ImVec2(winPos.x + scanX - 110.0f * s, winPos.y + winSize.y),
            AccentCol(85), 2.0f * s
        );

        for (int d = 0; d < 6; ++d) {
            float cx  = winPos.x + std::fmod(110.0f + d * 210.0f + t * (16.0f + d * 4.0f), winSize.x / s + 120.0f) * s - 60.0f * s;
            float cy  = winPos.y + (95.0f + d * 95.0f + std::sin(t * 0.9f + d * 1.4f) * 26.0f) * s;
            float rad = (18.0f + (d % 3) * 10.0f + std::sin(t * 1.6f + d) * 3.0f) * s;
            float rot = t * (d % 2 == 0 ? 0.55f : -0.45f) + d * 0.7f;

            ImVec2 pts[4];
            for (int k = 0; k < 4; ++k) {
                float a = rot + k * 1.5707963f;
                pts[k] = ImVec2(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
            }
            ImU32 dCol = (d % 2 == 0) ? AccentCol(78) : IM_COL32(105, 118, 146, 72);
            draw->AddPolyline(pts, 4, dCol, ImDrawFlags_Closed, 1.5f * s);
        }

        static std::vector<BgNode> nodes;
        if (nodes.empty()) {
            const int count = 42;
            nodes.reserve(count);
            for (int i = 0; i < count; ++i) {
                float rx  = std::fmod(static_cast<float>((i * 73 + 19) % 100) / 100.0f, 1.0f);
                float ry  = std::fmod(static_cast<float>((i * 41 + 37) % 100) / 100.0f, 1.0f);
                float ang = static_cast<float>(i) * 1.37f;
                float spd = (28.0f + static_cast<float>((i * 9) % 28)) * s;
                nodes.push_back(BgNode{
                    rx * winSize.x, ry * winSize.y,
                    std::cos(ang) * spd, std::sin(ang) * spd,
                    (3.0f + static_cast<float>(i % 3) * 1.0f) * s,
                    (i % 3 == 0)
                });
            }
        }

        for (auto& n : nodes) {
            n.x += n.vx * dt;
            n.y += n.vy * dt;
            if (n.x < 0.0f) { n.x = 0.0f; n.vx = std::fabs(n.vx); }
            else if (n.x > winSize.x) { n.x = winSize.x; n.vx = -std::fabs(n.vx); }
            if (n.y < 0.0f) { n.y = 0.0f; n.vy = std::fabs(n.vy); }
            else if (n.y > winSize.y) { n.y = winSize.y; n.vy = -std::fabs(n.vy); }
        }

        const float linkDist   = 175.0f * s;
        const float linkDistSq = linkDist * linkDist;

        for (size_t i = 0; i < nodes.size(); ++i) {
            const BgNode& a = nodes[i];
            ImVec2 pa(winPos.x + a.x, winPos.y + a.y);

            for (size_t j = i + 1; j < nodes.size(); ++j) {
                const BgNode& b = nodes[j];
                float dx = b.x - a.x;
                float dy = b.y - a.y;
                float dSq = dx * dx + dy * dy;
                if (dSq < linkDistSq) {
                    float factor = 1.0f - std::sqrt(dSq) / linkDist;
                    bool isAccent = a.crimson || b.crimson;
                    int alpha = static_cast<int>(factor * (isAccent ? 170.0f : 145.0f));
                    ImU32 col = isAccent ? AccentCol(alpha) : IM_COL32(102, 114, 140, alpha);
                    draw->AddLine(pa, ImVec2(winPos.x + b.x, winPos.y + b.y), col, (isAccent ? 1.5f : 1.3f) * s);
                }
            }

            if (a.crimson) {
                float pulse = 0.70f + 0.30f * std::sin(t * 3.0f + a.x * 0.02f);
                draw->AddCircleFilled(pa, a.radius * 1.15f, AccentCol(static_cast<int>(215.0f * pulse)), 18);
                draw->AddCircle(pa, a.radius * 2.5f, AccentCol(static_cast<int>(95.0f * pulse)), 18, 1.3f * s);
            } else {
                draw->AddCircleFilled(pa, a.radius, IM_COL32(98, 110, 136, 175), 16);
            }
        }

        draw->PopClipRect();
    }

    void ShowTooltip(const char* text) {
        if (ImGui::IsItemHovered() && text && text[0] != '\0') {
            ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(252, 253, 255, 250));
            ImGui::PushStyleColor(ImGuiCol_Border, AccentCol(210));
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(22, 24, 32, 255));
            ImGui::SetTooltip("%s", text);
            ImGui::PopStyleColor(3);
        }
    }

    void DrawWhiteCard(ImDrawList* draw, ImVec2 min, ImVec2 max, float alpha, float rounding) {
        draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, static_cast<int>(204.0f * alpha)), rounding);
        draw->AddRect(min, max, IM_COL32(148, 156, 174, static_cast<int>(235.0f * alpha)), rounding, 0, 1.5f);
    }

    struct ButtonAnim {
        bool clicked = false;
        bool reverse = false;
        float size   = 0.0f;
        float mult   = 0.0f;
        ImVec2 pos   = ImVec2(0, 0);
    };

    bool AnimatedButton(const char* label, const ImVec2& a_size, bool accentText) {
        static std::map<ImGuiID, ButtonAnim> circles;
        static std::map<ImGuiID, float> hovers;

        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (window->SkipItems) return false;

        ImGuiContext& g = *GImGui;
        const ImGuiStyle& style = g.Style;
        const ImGuiID id = window->GetID(label);
        const ImVec2 label_size = ImGui::CalcTextSize(label, NULL, true);

        ImVec2 pos = window->DC.CursorPos;
        ImVec2 size = ImGui::CalcItemSize(a_size, label_size.x + style.FramePadding.x * 2.0f, label_size.y + style.FramePadding.y * 2.0f);

        const ImRect bb(pos, pos + size);
        ImGui::ItemSize(size, style.FramePadding.y);
        if (!ImGui::ItemAdd(bb, id)) return false;

        bool hovered = false, held = false;
        bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, 0);

        const ImU32 col = ImGui::GetColorU32((held && hovered) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_Button);
        ImGui::RenderFrame(bb.Min, bb.Max, col, false, style.FrameRounding);

        auto& anim = circles[id];
        if (pressed) {
            anim.mult = 0.0f;
            anim.size = 0.0f;
            anim.reverse = false;
            anim.clicked = true;
            anim.pos = ImGui::GetIO().MousePos;
        }

        if (anim.clicked) {
            float dt = ImGui::GetIO().DeltaTime;
            if (!anim.reverse) {
                anim.size = ImClamp(anim.size + 1.5f * dt, 0.0f, 1.0f);
                anim.mult = ImClamp(anim.mult + 2.0f * dt, 0.0f, 1.0f);
                if (anim.mult >= 0.99f) anim.reverse = true;
            } else {
                anim.size = ImClamp(anim.size + 1.5f * dt, 0.0f, 1.0f);
                anim.mult = ImClamp(anim.mult - 2.0f * dt, 0.0f, 1.0f);
                if (anim.mult <= 0.01f) {
                    anim.mult = 0.0f;
                    anim.size = 0.0f;
                    anim.reverse = false;
                    anim.clicked = false;
                }
            }
        }

        ImVec4 circle_color = AccentVec4(anim.mult * 0.30f);
        float radius = ImMax(std::fabs(anim.pos.x - bb.Max.x), std::fabs(anim.pos.x - bb.Min.x)) * 2.0f;

        window->DrawList->PushClipRect(bb.Min, bb.Max, true);
        if (anim.clicked) {
            window->DrawList->AddCircleFilled(anim.pos, radius * anim.size, ImGui::GetColorU32(circle_color), 48);
        }
        window->DrawList->PopClipRect();

        float& hovT = hovers[id];
        hovT = ImClamp(hovT + 4.5f * ImGui::GetIO().DeltaTime * (hovered ? 1.0f : -1.0f), 0.0f, 1.0f);

        window->DrawList->AddRect(bb.Min, bb.Max, IM_COL32(138, 146, 166, 235), style.FrameRounding, 0, 1.6f);
        if (hovT > 0.01f) {
            window->DrawList->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(AccentVec4(hovT * 0.85f)), style.FrameRounding, 0, 1.8f);
        }

        if (accentText) ImGui::PushStyleColor(ImGuiCol_Text, AccentVec4());
        else            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(22, 24, 32, 255));
        ImGui::RenderTextClipped(bb.Min + style.FramePadding, bb.Max - style.FramePadding, label, NULL, &label_size, style.ButtonTextAlign, &bb);
        ImGui::PopStyleColor();

        return pressed;
    }

    bool Toggle2(const char* label, bool* v) {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (window->SkipItems) return false;

        ImGuiContext& g = *GImGui;
        const ImGuiStyle& style = g.Style;
        ImGuiID id = window->GetID(label);
        ImVec2 label_size = ImGui::CalcTextSize(label, NULL, true);

        const float boxSz = label_size.y + style.FramePadding.y * 2.0f;
        const ImRect check_bb(window->DC.CursorPos, window->DC.CursorPos + ImVec2(boxSz, boxSz));
        ImGui::ItemSize(check_bb, style.FramePadding.y);

        ImRect total_bb = check_bb;
        if (label_size.x > 0.0f) ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);

        const ImRect text_bb(window->DC.CursorPos + ImVec2(0, style.FramePadding.y), window->DC.CursorPos + ImVec2(0, style.FramePadding.y) + label_size);
        if (label_size.x > 0.0f) {
            ImGui::ItemSize(ImVec2(text_bb.GetWidth(), check_bb.GetHeight()), style.FramePadding.y);
            total_bb = ImRect(ImMin(check_bb.Min, text_bb.Min), ImMax(check_bb.Max, text_bb.Max));
        }

        if (!ImGui::ItemAdd(total_bb, id)) return false;

        bool hovered = false, held = false;
        bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);

        ImGui::RenderFrame(check_bb.Min, check_bb.Max,
            ImGui::GetColorU32((held && hovered) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg),
            false, style.FrameRounding);

        static std::map<ImGuiID, float> toggle_anim;
        if (pressed) {
            *v = !(*v);
            ImGui::MarkItemEdited(id);
        }

        auto it_anim = toggle_anim.find(id);
        if (it_anim == toggle_anim.end()) {
            it_anim = toggle_anim.insert({ id, *v ? 1.0f : 0.0f }).first;
        }

        const float target = *v ? 1.0f : 0.0f;
        const float step   = 8.0f * ImGui::GetIO().DeltaTime;
        if (it_anim->second < target)      it_anim->second = ImMin(it_anim->second + step, target);
        else if (it_anim->second > target) it_anim->second = ImMax(it_anim->second - step, target);

        float t = it_anim->second;
        const float check_sz = ImMin(check_bb.GetWidth(), check_bb.GetHeight());

        for (float i = 1.0f; i <= 4.0f; i += 1.0f) {
            float glowAlpha = t * 0.12f * (1.0f - (i - 1.0f) / 4.0f);
            window->DrawList->AddRectFilled(check_bb.Min - ImVec2(i, i), check_bb.Max + ImVec2(i, i),
                ImGui::GetColorU32(ImGuiCol_CheckMark, glowAlpha), style.FrameRounding + i);
        }

        window->DrawList->AddRectFilled(check_bb.Min, check_bb.Max, ImGui::GetColorU32(ImGuiCol_CheckMark, t), style.FrameRounding);

        if (t > 0.05f) {
            const float mark_sz = check_sz * 0.56f;
            const ImVec2 mark_pos(
                check_bb.Min.x + (check_bb.GetWidth() - mark_sz) * 0.5f,
                check_bb.Min.y + (check_bb.GetHeight() - mark_sz) * 0.5f
            );
            ImGui::RenderCheckMark(window->DrawList, mark_pos, IM_COL32(255, 255, 255, static_cast<int>(t * 255.0f)), mark_sz);
        }

        const ImU32 boxBorderCol = hovered
            ? AccentCol(240)
            : (t > 0.5f ? AccentCol(245, -26) : IM_COL32(120, 128, 148, 245));
        window->DrawList->AddRect(check_bb.Min, check_bb.Max, boxBorderCol, style.FrameRounding, 0, 1.8f);

        if (label_size.x > 0.0f) {
            ImGui::RenderText(text_bb.GetTL(), label);
        }

        return pressed;
    }

    bool SearchBox(const char* id, const char* hint, char* buf, size_t bufSize, float width) {
        ImGui::PushID(id);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 235));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(255, 255, 255, 250));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(255, 255, 255, 255));
        ImGui::SetNextItemWidth(width);
        bool changed = ImGui::InputTextWithHint("##search", hint, buf, bufSize);
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(2);
        ImGui::PopID();
        return changed;
    }

    static void DrawPillInternal(const char* text, ImVec4 color, float padX, float padY) {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (window->SkipItems) return;

        ImFont* font = g_Fonts.Small ? g_Fonts.Small : ImGui::GetFont();
        ImVec2 tsz = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text);

        ImVec2 pos = window->DC.CursorPos;
        ImVec2 size(tsz.x + padX * 2.0f, tsz.y + padY * 2.0f);
        const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));
        ImGui::ItemSize(size);
        if (!ImGui::ItemAdd(bb, 0)) return;

        ImDrawList* dl = window->DrawList;
        ImVec4 bg(color.x, color.y, color.z, 0.13f);
        ImVec4 bd(color.x, color.y, color.z, 0.45f);
        dl->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32(bg), size.y * 0.5f);
        dl->AddRect(bb.Min, bb.Max, ImGui::GetColorU32(bd), size.y * 0.5f, 0, 1.2f);
        dl->AddText(font, font->FontSize, ImVec2(pos.x + padX, pos.y + padY), ImGui::GetColorU32(color), text);
    }

    void DrawBadge(const char* text, ImVec4 color) {
        DrawPillInternal(text, color, 10.0f, 3.0f);
    }

    void DrawTableBadge(const char* text, ImVec4 color) {
        DrawPillInternal(text, color, 8.0f, 2.0f);
    }

    void DrawSpinner(ImDrawList* dl, ImVec2 center, float radius, ImU32 col) {
        float t = static_cast<float>(ImGui::GetTime()) * 5.2f;
        dl->PathClear();
        dl->PathArcTo(center, radius, t, t + 4.2f, 24);
        dl->PathStroke(col, ImDrawFlags_None, 2.2f);
    }
}
