/* SPDX-License-Identifier: MIT */
/* ImGui draws a multi-line text in one colour. So it gets a clear one here:
 * cursor, selection and scrolling stay ImGui's, and the letters are drawn on
 * top, at the same places, in the colour of their kind. */
#include "code_edit.h"

#include <math.h>
#include <string.h>

#include "ie/ie_hlsl.h"
#include "imgui_internal.h"

static ImU32 kind_colour(ie_hlsl_kind k) {
    switch (k) {
    case IE_HLSL_COMMENT: return IM_COL32(122, 142, 128, 255);
    case IE_HLSL_DIRECTIVE: return IM_COL32(190, 160, 232, 255);
    case IE_HLSL_KEYWORD: return IM_COL32(236, 135, 170, 255);
    case IE_HLSL_TYPE: return IM_COL32(94, 205, 196, 255);
    case IE_HLSL_NUMBER: return IM_COL32(240, 170, 105, 255);
    case IE_HLSL_STRING: return IM_COL32(166, 208, 120, 255);
    case IE_HLSL_FUNCTION: return IM_COL32(234, 212, 130, 255);
    case IE_HLSL_BUILTIN: return IM_COL32(125, 180, 245, 255);
    case IE_HLSL_PUNCT: return IM_COL32(160, 168, 180, 255);
    default: return ImGui::GetColorU32(ImGuiCol_Text);
    }
}

static float to_srgb(float v) {
    v = ImSaturate(v);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

/* What the mouse rests on. */
struct swatch {
    bool set, has_alpha, srgb;
    float rgba[4];
    const char *name; /* of a setting, else NULL */
};

static ImVec4 on_screen(const swatch &s) {
    ImVec4 c(s.rgba[0], s.rgba[1], s.rgba[2], s.has_alpha ? ImSaturate(s.rgba[3]) : 1.0f);
    if (s.srgb) return ImVec4(ImSaturate(c.x), ImSaturate(c.y), ImSaturate(c.z), c.w);
    return ImVec4(to_srgb(c.x), to_srgb(c.y), to_srgb(c.z), c.w);
}

static void tooltip(const swatch &s) {
    const float em = ImGui::GetFontSize();
    const ImVec4 c = on_screen(s);
    if (!ImGui::BeginTooltip()) return;
    ImGui::ColorButton("##swatch", c, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_AlphaPreviewHalf,
                       ImVec2(em * 5, em * 3));
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (s.name) ImGui::TextUnformatted(s.name);
    ImGui::Text("#%02X%02X%02X", (int)(c.x * 255 + 0.5f), (int)(c.y * 255 + 0.5f), (int)(c.z * 255 + 0.5f));
    if (s.has_alpha)
        ImGui::Text("%.3g, %.3g, %.3g, %.3g", s.rgba[0], s.rgba[1], s.rgba[2], s.rgba[3]);
    else
        ImGui::Text("%.3g, %.3g, %.3g", s.rgba[0], s.rgba[1], s.rgba[2]);
    ImGui::TextDisabled(s.srgb ? "sRGB" : "linear light, shown as on screen");
    if (s.rgba[0] > 1 || s.rgba[1] > 1 || s.rgba[2] > 1) ImGui::TextDisabled("brighter than white: clipped here");
    ImGui::EndGroup();
    ImGui::EndTooltip();
}

/* Walks forward through the text and keeps the place on screen. */
struct pen {
    const char *text;
    size_t at;
    int line;
    float x; /* from the left edge of the text */
    ImFont *font;
    float size;

    float width(size_t from, size_t to) const {
        return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text + from, text + to).x;
    }
    void move(size_t to) {
        size_t start = at;
        for (const char *nl; (nl = (const char *)memchr(text + start, '\n', to - start)) != NULL;) {
            start = (size_t)(nl - text) + 1;
            line++;
            x = 0;
        }
        x += width(start, to);
        at = to;
    }
};

bool code_edit(const char *label, char *text, size_t cap, ImVec2 size, const ie_shader *shader, int error_line,
               code_mark *mark) {
    ImGuiContext &g = *ImGui::GetCurrentContext();
    ImGuiWindow *parent = ImGui::GetCurrentWindow();
    ImFont *font = ImGui::GetFont();
    const float em = ImGui::GetFontSize();

    int lines = 1;
    for (const char *p = text; (p = strchr(p, '\n')) != NULL; p++) lines++;
    char widest[16];
    ImFormatString(widest, sizeof widest, "%d", ImMax(lines, 99));
    const float gutter = ImGui::CalcTextSize(widest).x + em * 0.5f;
    const float left = ImGui::GetCursorScreenPos().x;
    const float wide = size.x < 0 ? ImGui::GetContentRegionAvail().x : size.x;
    ImGui::SetCursorScreenPos(ImVec2(left + gutter, ImGui::GetCursorScreenPos().y));

    const ImGuiID id = ImGui::GetID(label);
    const ImU32 plain = ImGui::GetColorU32(ImGuiCol_Text);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
    const bool changed = ImGui::InputTextMultiline(label, text, cap, ImVec2(ImMax(wide - gutter, em * 4), size.y),
                                                   ImGuiInputTextFlags_AllowTabInput);
    ImGui::PopStyleColor();

    ImGuiWindow *box = NULL; /* the scrolling window that ImGui keeps the text in */
    for (ImGuiWindow *w : parent->DC.ChildWindows)
        if (w->ChildId == id) box = w;
    if (!box || box->SkipItems) return changed;

    float scroll_x = 0;
    const ImGuiInputTextState *state = ImGui::GetInputTextState(id);
    if (state && (g.ActiveId == id || g.ActiveId == ImGui::GetWindowScrollbarID(box, ImGuiAxis_Y)))
        scroll_x = state->Scroll.x;
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    const ImVec2 origin(ImTrunc(box->Pos.x + pad.x - scroll_x), ImTrunc(box->Pos.y + pad.y - box->Scroll.y));
    const ImRect clip = box->InnerClipRect;
    const int first = ImMax(0, (int)((clip.Min.y - origin.y) / em));
    const int last = (int)((clip.Max.y - origin.y) / em) + 1;

    ImDrawList *dl = box->DrawList;
    dl->PushClipRect(clip.Min, clip.Max, false);
    if (changed || (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && g.HoveredWindow == box)) mark->line = 0;
    if (mark->line > 0) {
        const float y = origin.y + (float)(mark->line - 1) * em;
        dl->AddRectFilled(ImVec2(clip.Min.x, y), ImVec2(clip.Max.x, y + em),
                          ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
        if (mark->jump) { /* the line in the middle, and the box itself on screen */
            ImGui::SetScrollY(box, ImMax(0.0f, (float)(mark->line - 1) * em - box->InnerRect.GetHeight() * 0.5f));
            ImGui::ScrollToRect(parent, box->Rect());
        }
    }
    mark->jump = false;
    if (error_line > 0) {
        const float y = origin.y + (float)(error_line - 1) * em;
        dl->AddRectFilled(ImVec2(clip.Min.x, y), ImVec2(clip.Max.x, y + em), IM_COL32(255, 90, 80, 45));
    }

    const size_t len = strlen(text);
    const bool hovering = g.HoveredWindow == box && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                          clip.Contains(ImGui::GetIO().MousePos);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    swatch under = {};

    /* The letters, and the names of colour settings. */
    pen p = { text, 0, 0, 0, font, em };
    size_t pos = 0;
    ie_hlsl_token t;
    while (p.line <= last && ie_hlsl_next(text, len, &pos, &t)) {
        p.move(t.start);
        const ImU32 col = t.kind == IE_HLSL_NAME ? plain : kind_colour(t.kind);
        const ie_shader_param *setting = NULL;
        if (shader && t.kind == IE_HLSL_NAME)
            for (int i = 0; i < shader->param_count; i++) {
                const ie_shader_param *q = &shader->params[i];
                if (q->type == IE_PARAM_COLOUR && strlen(q->name) == t.len && !memcmp(q->name, text + t.start, t.len))
                    setting = q;
            }
        const size_t end = t.start + t.len;
        while (p.at < end) { /* a comment can have several lines */
            const char *nl = (const char *)memchr(text + p.at, '\n', end - p.at);
            const size_t stop = nl ? (size_t)(nl - text) : end;
            if (p.line >= first && p.line <= last) {
                const ImVec2 at(origin.x + p.x, origin.y + (float)p.line * em);
                dl->AddText(font, em, at, col, text + p.at, text + stop);
                if (setting) {
                    const ImVec2 to(at.x + p.width(p.at, stop), at.y + em);
                    swatch s = { true,
                                 false,
                                 false,
                                 { setting->value[0], setting->value[1], setting->value[2], 1 },
                                 setting->label };
                    dl->AddRectFilled(ImVec2(at.x, to.y - ImMax(2.0f, em * 0.14f)), to,
                                      ImGui::ColorConvertFloat4ToU32(on_screen(s)));
                    if (hovering && ImRect(at, to).Contains(mouse)) under = s;
                }
            }
            p.move(stop);
            if (nl) p.move(stop + 1);
        }
    }

    /* A bar of its own colour under every colour written in numbers. */
    pen q = { text, 0, 0, 0, font, em };
    ie_hlsl_colour c;
    for (pos = 0; q.line <= last && ie_hlsl_next_colour(text, len, &pos, &c);) {
        q.move(c.start);
        const size_t end = c.start + c.len;
        swatch s = { true, c.has_alpha, c.srgb, { c.rgba[0], c.rgba[1], c.rgba[2], c.rgba[3] }, NULL };
        ImVec4 bar = on_screen(s);
        bar.w = 1;
        while (q.at < end) {
            const char *nl = (const char *)memchr(text + q.at, '\n', end - q.at);
            const size_t stop = nl ? (size_t)(nl - text) : end;
            if (q.line >= first && q.line <= last) {
                const ImVec2 at(origin.x + q.x, origin.y + (float)q.line * em);
                const ImVec2 to(at.x + q.width(q.at, stop), at.y + em);
                dl->AddRectFilled(ImVec2(at.x, to.y - ImMax(2.0f, em * 0.14f)), to,
                                  ImGui::ColorConvertFloat4ToU32(bar));
                if (hovering && ImRect(at, to).Contains(mouse)) under = s;
            }
            q.move(stop);
            if (nl) q.move(stop + 1);
        }
    }
    dl->PopClipRect();

    /* Line numbers, beside the box, moving with it. */
    ImDrawList *out = parent->DrawList;
    out->PushClipRect(ImVec2(left, clip.Min.y), ImVec2(left + gutter, clip.Max.y), true);
    for (int i = first; i < lines && i <= last; i++) {
        char n[16];
        ImFormatString(n, sizeof n, "%d", i + 1);
        out->AddText(ImVec2(left + gutter - em * 0.35f - ImGui::CalcTextSize(n).x, origin.y + (float)i * em),
                     i + 1 == error_line ? IM_COL32(255, 128, 115, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled), n);
    }
    out->PopClipRect();

    if (under.set) tooltip(under);
    return changed;
}

/* ---- the list ---- */

#define LISTED 64

struct listed {
    swatch s;
    int line, uses;
};

static int line_of(const char *text, size_t at) {
    int line = 1;
    for (size_t i = 0; i < at; i++) line += text[i] == '\n';
    return line;
}

/* The line where a setting is declared: the first time its name shows. */
static int line_of_name(const char *text, size_t len, const char *name) {
    size_t pos = 0;
    ie_hlsl_token t;
    while (ie_hlsl_next(text, len, &pos, &t))
        if (t.kind == IE_HLSL_NAME && strlen(name) == t.len && !memcmp(name, text + t.start, t.len))
            return line_of(text, t.start);
    return 0;
}

void code_colours(const char *text, const ie_shader *shader, code_mark *mark) {
    const size_t len = strlen(text);
    listed list[LISTED];
    int n = 0, left_out = 0;
    for (int i = 0; shader && i < shader->param_count && n < LISTED; i++) {
        const ie_shader_param *q = &shader->params[i];
        if (q->type != IE_PARAM_COLOUR) continue;
        const swatch s = { true, false, false, { q->value[0], q->value[1], q->value[2], 1 }, q->label };
        list[n++] = { s, line_of_name(text, len, q->name), 1 };
    }
    const int settings = n;
    ie_hlsl_colour c;
    size_t counted = 0;
    int line = 1;
    for (size_t pos = 0; ie_hlsl_next_colour(text, len, &pos, &c);) {
        for (; counted < c.start; counted++) line += text[counted] == '\n';
        if (c.setting) continue; /* listed above, with its value now */
        int k = settings;
        while (k < n && !(list[k].s.has_alpha == c.has_alpha && list[k].s.srgb == c.srgb &&
                          !memcmp(list[k].s.rgba, c.rgba, sizeof c.rgba)))
            k++;
        if (k < n)
            list[k].uses++;
        else if (n < LISTED) {
            const swatch s = { true, c.has_alpha, c.srgb, { c.rgba[0], c.rgba[1], c.rgba[2], c.rgba[3] }, NULL };
            list[n++] = { s, line, 1 };
        } else
            left_out++;
    }

    char title[48];
    ImFormatString(title, sizeof title, "Colours (%d)###colours", n + left_out);
    if (!ImGui::TreeNode(title)) return;
    const float em = ImGui::GetFontSize();
    if (!n) ImGui::TextDisabled("None yet. float3(1, 0.5, 0) is one.");
    for (int i = 0; i < n; i++) {
        const listed &e = list[i];
        const ImVec4 col = on_screen(e.s);
        char label[160], more[32] = "";
        if (e.uses > 1) ImFormatString(more, sizeof more, ", %d times", e.uses);
        ImFormatString(label, sizeof label, "#%02X%02X%02X  %s%sline %d%s", (int)(col.x * 255 + 0.5f),
                       (int)(col.y * 255 + 0.5f), (int)(col.z * 255 + 0.5f), e.s.name ? e.s.name : "",
                       e.s.name ? ", " : "", e.line, more);
        ImGui::PushID(i);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##pick", false, 0, ImVec2(0, em * 1.2f))) *mark = { e.line, true };
        if (ImGui::IsItemHovered()) tooltip(e.s);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(at, ImVec2(at.x + em * 2, at.y + em * 1.2f), ImGui::ColorConvertFloat4ToU32(col), em * 0.2f);
        dl->AddRect(at, ImVec2(at.x + em * 2, at.y + em * 1.2f), ImGui::GetColorU32(ImGuiCol_Border), em * 0.2f);
        dl->AddText(ImVec2(at.x + em * 2.5f, at.y + em * 0.1f), ImGui::GetColorU32(ImGuiCol_Text), label);
        ImGui::PopID();
    }
    if (left_out) ImGui::TextDisabled("and %d more", left_out);
    ImGui::TreePop();
}
