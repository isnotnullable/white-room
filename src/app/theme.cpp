/* SPDX-License-Identifier: MIT */
#include "theme.h"
#include "imgui_internal.h" /* FindRenderedTextEnd, GetCurrentWindow */

#include <SDL3/SDL_stdinc.h>

/* Greys with a little blue, from back to front. */
static const ImU32 BACKDROP = IM_COL32(19, 21, 24, 255), CANVAS = IM_COL32(32, 34, 39, 255);
static const ImVec4 ACCENT(0.22f, 0.78f, 0.86f, 1), ON_ACCENT(0.03f, 0.09f, 0.11f, 1);

static ImVec4 grey(int r, int g, int b, float a = 1) {
    return ImVec4((float)r / 255, (float)g / 255, (float)b / 255, a);
}
static ImVec4 accent(float a) { return ImVec4(ACCENT.x, ACCENT.y, ACCENT.z, a); }

void theme_apply(ImGuiStyle *st) {
    ImGui::StyleColorsDark(st);
    st->WindowRounding = 12;
    st->ChildRounding = st->PopupRounding = 10;
    st->FrameRounding = 8;
    st->ImageRounding = 8;
    st->TabRounding = 8;
    st->SelectableRounding = st->MenuItemRounding = 6;
    st->GrabRounding = 9;
    st->GrabMinSize = 18;
    st->ScrollbarSize = 12;
    st->ScrollbarRounding = 6;
    st->WindowBorderSize = st->FrameBorderSize = 0;
    st->ChildBorderSize = st->PopupBorderSize = 1;
    st->WindowPadding = ImVec2(10, 10);
    st->FramePadding = ImVec2(8, 3);
    st->ItemSpacing = ImVec2(6, 4);
    st->ItemInnerSpacing = ImVec2(7, 4);
    st->SeparatorTextBorderSize = 1;
    st->SeparatorTextPadding = ImVec2(2, 3);

    ImVec4 *c = st->Colors;
    c[ImGuiCol_Text] = grey(232, 235, 239);
    c[ImGuiCol_TextDisabled] = grey(139, 146, 156);
    c[ImGuiCol_WindowBg] = grey(38, 41, 47);
    c[ImGuiCol_ChildBg] = grey(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = grey(45, 49, 56);
    c[ImGuiCol_Border] = grey(66, 72, 82);
    c[ImGuiCol_FrameBg] = grey(25, 27, 31);
    c[ImGuiCol_FrameBgHovered] = grey(31, 34, 39);
    c[ImGuiCol_FrameBgActive] = grey(35, 39, 45);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = grey(51, 56, 64);
    c[ImGuiCol_MenuBarBg] = ImGui::ColorConvertU32ToFloat4(BACKDROP);
    c[ImGuiCol_ScrollbarBg] = grey(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = grey(74, 81, 92);
    c[ImGuiCol_ScrollbarGrabHovered] = grey(92, 100, 113);
    c[ImGuiCol_ScrollbarGrabActive] = grey(110, 119, 133);
    c[ImGuiCol_CheckMark] = ON_ACCENT;
    c[ImGuiCol_CheckboxSelectedBg] = ACCENT;
    /* A slider's value is written across its knob, so the knob stays dim. */
    c[ImGuiCol_SliderGrab] = grey(38, 121, 136);
    c[ImGuiCol_SliderGrabActive] = grey(45, 140, 157);
    c[ImGuiCol_Button] = grey(58, 63, 72);
    c[ImGuiCol_ButtonHovered] = grey(71, 77, 88);
    c[ImGuiCol_ButtonActive] = grey(38, 121, 136);
    c[ImGuiCol_Header] = accent(0.24f);
    c[ImGuiCol_HeaderHovered] = accent(0.32f);
    c[ImGuiCol_HeaderActive] = accent(0.42f);
    c[ImGuiCol_Separator] = grey(62, 67, 76);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = ACCENT;
    c[ImGuiCol_ResizeGrip] = grey(74, 81, 92, 0.6f);
    c[ImGuiCol_ResizeGripHovered] = accent(0.6f);
    c[ImGuiCol_ResizeGripActive] = ACCENT;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = grey(48, 52, 60);
    c[ImGuiCol_TabHovered] = grey(71, 77, 88);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = grey(38, 121, 136);
    c[ImGuiCol_TableHeaderBg] = grey(51, 56, 64);
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_TableBorderLight] = grey(62, 67, 76);
    c[ImGuiCol_TableRowBgAlt] = grey(255, 255, 255, 0.04f);
    c[ImGuiCol_TextSelectedBg] = accent(0.35f);
    c[ImGuiCol_TextLink] = c[ImGuiCol_NavCursor] = c[ImGuiCol_DragDropTarget] = c[ImGuiCol_PlotHistogram] = ACCENT;
    c[ImGuiCol_ModalWindowDimBg] = grey(0, 0, 0, 0.5f);
}

void theme_for_fingers(ImGuiStyle *st) {
    st->FontSizeBase = 16;
    st->FramePadding = ImVec2(11, 10);
    st->FrameRounding = 10;
    st->ItemSpacing = ImVec2(8, 8);
    st->ItemInnerSpacing = ImVec2(8, 6);
    st->GrabMinSize = 28;
    st->ScrollbarSize = 7;
    st->TouchExtraPadding = ImVec2(3, 3);
}

/* The panels' own padding already follows the display scale. */
float theme_gap(void) { return SDL_roundf(ImGui::GetStyle().WindowPadding.x * 0.6f); }
ImU32 theme_backdrop(void) { return BACKDROP; }
ImU32 theme_canvas(void) { return CANVAS; }

void theme_push_choice(bool on) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImVec4 text = on ? ON_ACCENT : st.Colors[ImGuiCol_Text],
                 hover = on ? ACCENT : st.Colors[ImGuiCol_ButtonHovered];
    ImGui::PushStyleColor(ImGuiCol_Button, on ? ACCENT : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
}

void theme_pop_choice(void) { ImGui::PopStyleColor(3); }

bool theme_primary(const char *label, ImVec2 size) {
    theme_push_choice(true);
    const bool hit = ImGui::Button(label, size);
    theme_pop_choice();
    return hit;
}

bool theme_segments(const char *label, const char *const *names, int count, int *chosen, float width) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const float edge = SDL_roundf(ImGui::GetFontSize() * 0.2f), h = ImGui::GetFrameHeight();
    /* A window that fits itself around its content has no room of its own. */
    const bool fits = (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0;
    const float room = fits ? FLT_MAX : ImGui::GetContentRegionAvail().x;
    float text = 0;
    for (int i = 0; i < count; i++) text += ImGui::CalcTextSize(names[i]).x;
    float w = width > 0 ? width : text + (float)count * st.FramePadding.x * 2.4f + edge * 2;
    w = SDL_max(SDL_min(w, room), (float)count * 4 + edge * 2);
    const float pad = (w - edge * 2 - text) / (float)count; /* below 0 when names get cut off */
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(o, ImVec2(o.x + w, o.y + h + edge * 2),
                                              ImGui::GetColorU32(ImGuiCol_FrameBg), h);
    const int before = *chosen;
    ImGui::BeginGroup();
    ImGui::PushID(label);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, st.FramePadding.y));
    float x = o.x + edge;
    for (int i = 0; i < count; i++) {
        const float each = pad >= 0 ? ImGui::CalcTextSize(names[i]).x + pad : (w - edge * 2) / (float)count;
        ImGui::SetCursorScreenPos(ImVec2(x, o.y + edge));
        theme_push_choice(i == before);
        if (ImGui::Button(names[i], ImVec2(SDL_max(1.0f, each), h))) *chosen = i;
        theme_pop_choice();
        x += each;
    }
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(w, h + edge * 2));
    const char *end = ImGui::FindRenderedTextEnd(label);
    if (end > label) {
        ImGui::SameLine(0, st.ItemInnerSpacing.x);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + edge + st.FramePadding.y);
        ImGui::TextUnformatted(label, end);
    }
    ImGui::EndGroup();
    return *chosen != before;
}

void theme_round_corners(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    const float r = SDL_min(ImGui::GetStyle().WindowRounding, SDL_min(b.x - a.x, b.y - a.y) * 0.5f);
    if (r < 1) return;
    for (int i = 0; i < 4; i++) { /* from the top left */
        const bool right = i == 1 || i == 2, low = i >= 2;
        const ImVec2 corner(right ? b.x : a.x, low ? b.y : a.y);
        const ImVec2 mid(corner.x + (right ? -r : r), corner.y + (low ? -r : r));
        dl->PathLineTo(corner);
        dl->PathArcToFast(mid, r, 9 + i * 3, 6 + i * 3);
        dl->PathFillConcave(BACKDROP);
    }
}
