/* SPDX-License-Identifier: MIT */
#include "colour_panel.h"

#include "colour_ui.h"

#include <SDL3/SDL.h>

#include "imgui.h"
#include "imgui_internal.h" /* RenderColorRectWithAlphaCheckerboard */

enum { GRAB_NONE, GRAB_RING, GRAB_TONE };

static const float PI = 3.14159265f;

static ImU32 rgba(const float c[3], float alpha) { return ImGui::GetColorU32(ImVec4(c[0], c[1], c[2], alpha)); }
/* Black or white, whichever shows on this colour. */
static ImU32 contrast(const float c[3], float alpha) {
    const float v = 0.30f * c[0] + 0.59f * c[1] + 0.11f * c[2] > 0.55f ? 0.0f : 1.0f;
    return ImGui::GetColorU32(ImVec4(v, v, v, alpha));
}
static void vtx(ImDrawList *dl, ImVec2 p, ImU32 c) { dl->PrimWriteVtx(p, ImGui::GetFontTexUvWhitePixel(), c); }
static void tri(ImDrawList *dl, unsigned a, unsigned b, unsigned c) {
    dl->PrimWriteIdx((ImDrawIdx)a);
    dl->PrimWriteIdx((ImDrawIdx)b);
    dl->PrimWriteIdx((ImDrawIdx)c);
}

/* ---- the wheel ---- */

/* Hue is linear between the six corner hues, and STEPS is a multiple of six,
 * so the blend between vertices is exact. The outermost and innermost of the
 * four circles are transparent, for smooth edges. */
static void draw_ring(ImDrawList *dl, ImVec2 mid, float r0, float r1) {
    enum { STEPS = 120 };
    const float r[4] = { r0 - 0.5f, r0 + 0.5f, r1 - 0.5f, r1 + 0.5f };
    dl->PrimReserve(STEPS * 18, (STEPS + 1) * 4);
    const unsigned base = dl->_VtxCurrentIdx;
    for (int i = 0; i <= STEPS; i++) {
        const float hue = 360.0f * (float)i / STEPS;
        float x, y, c[3];
        ie_wheel_hue_pos(hue, &x, &y);
        ie_wheel_mix(hue, 1, 0, c);
        for (int k = 0; k < 4; k++)
            vtx(dl, ImVec2(mid.x + x * r[k], mid.y + y * r[k]), rgba(c, k == 0 || k == 3 ? 0.0f : 1.0f));
        for (unsigned k = 0; k < 3 && i < STEPS; k++) {
            const unsigned v = base + (unsigned)i * 4 + k;
            tri(dl, v, v + 1, v + 5);
            tri(dl, v, v + 5, v + 4);
        }
    }
}

/* The triangle with corners at radius r, grown by `round` on all sides, which
 * makes its corners round. The rim repeats the nearest colour, so every colour
 * of the triangle still has its place. */
static void draw_tones(ImDrawList *dl, ImVec2 mid, float r, float round, float hue) {
    enum { ARC = 8, N = 3 * (ARC + 1) };
    static const float PART[3][2] = { { 1, 0 }, { 0, 0 }, { 0, 1 } }; /* pure, white: clockwise from the top */
    dl->PrimReserve(3 + N * 12, 3 + N * 2);
    const unsigned base = dl->_VtxCurrentIdx, rim = base + 3;
    ImVec2 at[3];
    float col[3][3];
    for (int k = 0; k < 3; k++) {
        float x, y;
        ie_wheel_tone_pos(PART[k][0], PART[k][1], &x, &y);
        ie_wheel_mix(hue, PART[k][0], PART[k][1], col[k]);
        at[k] = ImVec2(mid.x + x * r, mid.y + y * r);
        vtx(dl, at[k], rgba(col[k], 1));
    }
    tri(dl, base, base + 1, base + 2);
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i <= ARC; i++) {
            /* Each corner turns by a third of a circle, around the direction it points in. */
            const float a = PI * 2 / 3 * ((float)k + (float)i / ARC - 0.5f) - PI / 2, x = SDL_cosf(a), y = SDL_sinf(a);
            vtx(dl, ImVec2(at[k].x + x * (round - 0.5f), at[k].y + y * (round - 0.5f)), rgba(col[k], 1));
            vtx(dl, ImVec2(at[k].x + x * (round + 0.5f), at[k].y + y * (round + 0.5f)), rgba(col[k], 0));
            const unsigned n = (unsigned)(k * (ARC + 1) + i), v = rim + n * 2, w = rim + (n + 1) % N * 2;
            const unsigned own = base + (unsigned)k, next = base + (unsigned)(i == ARC ? (k + 1) % 3 : k);
            tri(dl, own, v, w);
            tri(dl, own, w, next); /* empty but for the straight sides */
            tri(dl, v, v + 1, w + 1);
            tri(dl, v, w + 1, w);
        }
    }
}

static bool wheel(ColourPanel *p, float size) {
    ie_wheel *w = &p->wheel;
    const float em = ImGui::GetFontSize();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##wheel", ImVec2(size, size));
    const float grow = em * 0.18f; /* the hue handle sticks out this far */
    const float outer = size * 0.5f - grow - 1, inner = outer * 0.84f, round = em * 0.35f;
    const float reach = inner - em * 0.3f - round; /* corners of the triangle */
    const ImVec2 mid(o.x + size * 0.5f, o.y + size * 0.5f), mouse = ImGui::GetIO().MousePos;
    const float mx = mouse.x - mid.x, my = mouse.y - mid.y, dist = SDL_sqrtf(mx * mx + my * my);

    bool changed = false;
    if (ImGui::IsItemActivated()) /* the space outside the ring does nothing */
        p->grabbed = dist > outer + grow ? GRAB_NONE : dist > (inner + reach + round) * 0.5f ? GRAB_RING : GRAB_TONE;
    if (!ImGui::IsItemActive()) p->grabbed = GRAB_NONE;
    if (p->grabbed == GRAB_RING && dist > 1) {
        ie_wheel_set_hue(w, ie_wheel_hue_at(mx, my));
        changed = true;
    } else if (p->grabbed == GRAB_TONE) {
        float pure, white;
        ie_wheel_tone_at(mx / reach, my / reach, &pure, &white);
        ie_wheel_set_tone(w, pure, white);
        changed = true;
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();
    draw_ring(dl, mid, inner, outer);
    draw_tones(dl, mid, reach, round, w->hue);

    /* Hue handle: a rounded bar across the ring, turned with it. */
    const ImU32 white = ImGui::GetColorU32(IM_COL32_WHITE), shade = ImGui::GetColorU32(IM_COL32(0, 0, 0, 130));
    float x, y, pure_rgb[3];
    ie_wheel_hue_pos(w->hue, &x, &y);
    ie_wheel_mix(w->hue, 1, 0, pure_rgb);
    const float half = em * 0.36f, edge = SDL_max(1.5f, em * 0.13f);
    const ImVec2 a(mid.x + x * (inner - grow + half), mid.y + y * (inner - grow + half));
    const ImVec2 b(mid.x + x * (outer + grow - half), mid.y + y * (outer + grow - half));
    const struct {
        float r;
        ImU32 c;
    } bars[3] = { { half + 1, shade }, { half, white }, { half - edge, rgba(pure_rgb, 1) } };
    for (int i = 0; i < 3; i++) {
        const float turn = SDL_atan2f(y, x);
        dl->PathArcTo(b, bars[i].r, turn - PI / 2, turn + PI / 2);
        dl->PathArcTo(a, bars[i].r, turn + PI / 2, turn + PI * 1.5f);
        dl->PathFillConvex(bars[i].c);
    }
    /* Tone handle: a ring filled with the colour itself. */
    const float lo = SDL_min(w->rgb[0], SDL_min(w->rgb[1], w->rgb[2])),
                hi = SDL_max(w->rgb[0], SDL_max(w->rgb[1], w->rgb[2]));
    ie_wheel_tone_pos(hi - lo, lo, &x, &y);
    const ImVec2 t(mid.x + x * reach, mid.y + y * reach);
    const float tr = p->grabbed == GRAB_TONE ? em * 0.62f : em * 0.48f;
    dl->AddCircleFilled(t, tr + 1, shade);
    dl->AddCircleFilled(t, tr, white);
    dl->AddCircleFilled(t, tr - edge, rgba(w->rgb, 1));
    return changed;
}

/* ---- the rows below it ---- */

static bool swatch(const char *id, const float c[3], ImVec2 size, const char *tip) {
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, size);
    const float round = SDL_min(size.x, size.y) * 0.5f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), rgba(c, 1), round);
    dl->AddRect(o, ImVec2(o.x + size.x, o.y + size.y),
                ImGui::IsItemHovered() ? ImGui::GetColorU32(ImGuiCol_Text) : contrast(c, 0.35f), round);
    if (tip) ImGui::SetItemTooltip("%s", tip);
    return hit;
}

/* A round button; the caller draws the icon around its middle. */
static bool round_button(const char *id, bool on, const char *tip, ImVec2 *mid) {
    const float h = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::Button(id, ImVec2(h, h));
    if (on) ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("%s", tip);
    *mid = ImVec2(o.x + h * 0.5f, o.y + h * 0.5f);
    return hit;
}

static void swap_icon(ImVec2 m, float u, float line) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 c = ImGui::GetColorU32(ImGuiCol_Text);
    for (int i = 0; i < 2; i++) {
        const float s = i ? -1.0f : 1.0f, y = m.y - s * u * 0.38f;
        dl->AddLine(ImVec2(m.x - s * u, y), ImVec2(m.x + s * u, y), c, line);
        dl->AddLine(ImVec2(m.x + s * u, y), ImVec2(m.x + s * u * 0.45f, y - s * u * 0.5f), c, line);
    }
}

static void dropper_icon(ImVec2 m, float u, float line) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 c = ImGui::GetColorU32(ImGuiCol_Text);
/* Along the diagonal: s runs from the tip to the bulb, d across. */
#define AT(s, d) ImVec2(m.x + ((s) - (d)) * u * 0.7071f, m.y - ((s) + (d)) * u * 0.7071f)
    const ImVec2 glass[4] = { AT(0.25f, 0.3f), AT(-0.75f, 0.3f), AT(-0.75f, -0.3f), AT(0.25f, -0.3f) };
    dl->AddPolyline(glass, 4, c, line);
    dl->AddLine(AT(-0.75f, 0), AT(-1.25f, 0), c, line);
    dl->AddLine(AT(0.25f, 0.62f), AT(0.25f, -0.62f), c, line * 1.3f);
    dl->AddLine(AT(0.55f, 0), AT(0.95f, 0), c, u * 0.62f);
    dl->AddCircleFilled(AT(0.95f, 0), u * 0.31f, c);
#undef AT
}

/* A see-through track that fills up with the colour. */
static bool opacity_slider(const float c[3], float *v, float width) {
    const float h = ImGui::GetFrameHeight(), track = h * 0.55f, r = h * 0.5f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##opacity", ImVec2(width, h));
    bool changed = false;
    const float x0 = o.x + r, x1 = o.x + width - r;
    if (ImGui::IsItemActive() && x1 > x0) {
        const float t = SDL_clamp((ImGui::GetIO().MousePos.x - x0) / (x1 - x0), 0.01f, 1.0f);
        const float n = SDL_roundf(t * 100.0f) / 100.0f;
        changed = n != *v;
        *v = n;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p0(o.x, o.y + (h - track) * 0.5f), p1(o.x + width, o.y + (h + track) * 0.5f);
    ImGui::RenderColorRectWithAlphaCheckerboard(dl, p0, p1, 0, ImGui::GetStyle().Alpha, track * 0.5f, ImVec2(0, 0),
                                                track * 0.5f);
    const int first = dl->VtxBuffer.Size;
    dl->AddRectFilled(p0, p1, rgba(c, 1), track * 0.5f);
    for (int i = first; i < dl->VtxBuffer.Size; i++) {
        ImDrawVert *q = &dl->VtxBuffer[i];
        const float t = SDL_clamp((q->pos.x - p0.x) / width, 0.0f, 1.0f); /* linear, so exact between vertices too */
        const ImU32 alpha = (ImU32)((float)(q->col >> IM_COL32_A_SHIFT & 255) * t + 0.5f);
        q->col = (q->col & ~IM_COL32_A_MASK) | alpha << IM_COL32_A_SHIFT;
    }
    const ImVec2 g(x0 + (x1 - x0) * SDL_clamp(*v, 0.0f, 1.0f), o.y + r);
    const float gr = r * 0.82f, edge = SDL_max(1.5f, ImGui::GetFontSize() * 0.13f);
    dl->AddCircleFilled(g, gr + 1, ImGui::GetColorU32(IM_COL32(0, 0, 0, 130)));
    dl->AddCircleFilled(g, gr, ImGui::GetColorU32(IM_COL32_WHITE));
    dl->AddCircleFilled(g, gr - edge, rgba(c, 1));
    return changed;
}

/* The colour in numbers. The button in front changes the kind of numbers. */
static bool values(ColourPanel *p, float wide) {
    enum { HSL, RGB, CMYK, LAB, MODES };
    static const struct {
        const char *name, *tip, *text[4];
        float lo[4], hi[4];
    } M[MODES] = {
        { "HSL###mode",
          "Hue, saturation, lightness. Click for red, green, blue",
          { "H %.0f\xC2\xB0", "S %.0f%%", "L %.0f%%", NULL },
          { 0, 0, 0, 0 },
          { 360, 100, 100, 0 } },
        { "RGB###mode",
          "Red, green, blue. Click for printing inks",
          { "R %.0f", "G %.0f", "B %.0f", NULL },
          { 0, 0, 0, 0 },
          { 255, 255, 255, 0 } },
        { "CMYK###mode",
          "Cyan, magenta, yellow and black ink in percent, for the paper of the soft proof\nor else coated paper in Europe. Click for Lab",
          { "%.0f", "%.0f", "%.0f", "%.0f" },
          { 0, 0, 0, 0 },
          { 100, 100, 100, 100 } },
        { "Lab###mode",
          "Lightness, green to red, blue to yellow. Click for hue, saturation, lightness",
          { "L %.0f", "a %.0f", "b %.0f", NULL },
          { 0, -128, -128, 0 },
          { 100, 127, 127, 0 } },
    };
    ie_wheel *w = &p->wheel;
    const float em = ImGui::GetFontSize(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float button = em * 3.0f;
    if (ImGui::Button(M[p->mode].name, ImVec2(button, 0))) p->mode = (p->mode + 1) % MODES;
    ImGui::SetItemTooltip("%s", M[p->mode].tip);
    const int mode = p->mode, count = mode == CMYK ? 4 : 3;
    const float field = (wide - button - gap * (float)count) / (float)count;
    float v[4] = { 0, 0, 0, 0 };
    if (mode == HSL) {
        v[0] = w->hue;
        v[1] = w->sat * 100;
        v[2] = ie_wheel_light(w) * 100;
    } else if (mode == RGB)
        for (int i = 0; i < 3; i++) v[i] = SDL_roundf(w->rgb[i] * 255);
    else {
        const ie_profile_kind kind = mode == CMYK ? IE_PROFILE_CMYK : IE_PROFILE_LAB;
        if (p->ink_mode != mode || p->ink_version != colour_ui_ink_version() ||
            SDL_memcmp(p->ink_rgb, w->rgb, sizeof p->ink_rgb)) {
            colour_ui_from_rgb(kind, w->rgb, p->ink);
            SDL_memcpy(p->ink_rgb, w->rgb, sizeof p->ink_rgb);
            p->ink_mode = mode;
            p->ink_version = colour_ui_ink_version();
        }
        SDL_memcpy(v, p->ink, sizeof v);
    }
    bool changed = false;
    for (int i = 0; i < count; i++) {
        ImGui::SameLine(0, gap);
        ImGui::SetNextItemWidth(field);
        ImGui::PushID(i);
        const float lo = M[mode].lo[i], hi = M[mode].hi[i];
        if (ImGui::DragFloat("##value", &v[i], (hi - lo) / 300, lo, hi, M[mode].text[i],
                             ImGuiSliderFlags_AlwaysClamp)) {
            if (mode == HSL)
                ie_wheel_set_hsl(w, v[0], v[1] / 100, v[2] / 100);
            else if (mode == RGB) {
                const float c[3] = { v[0] / 255, v[1] / 255, v[2] / 255 };
                ie_wheel_sync(w, c);
            } else {
                float c[3];
                colour_ui_to_rgb(mode == CMYK ? IE_PROFILE_CMYK : IE_PROFILE_LAB, v, c);
                ie_wheel_sync(w, c);
                SDL_memcpy(p->ink, v, sizeof v);
                SDL_memcpy(p->ink_rgb, w->rgb, sizeof p->ink_rgb);
            }
            changed = true;
        }
        static const char *const INK[4] = { "Cyan", "Magenta", "Yellow", "Black" };
        if (mode == CMYK)
            ImGui::SetItemTooltip("%s. Drag, or double-click to type", INK[i]);
        else
            ImGui::SetItemTooltip("Drag, or double-click to type");
        ImGui::PopID();
    }
    return changed;
}

void colour_panel_init(ColourPanel *p) {
    SDL_zerop(p);
    p->wheel.rgb[0] = -1; /* no colour yet: the first sync counts */
    p->spare[0] = p->spare[1] = p->spare[2] = 1;
}

bool colour_panel(ColourPanel *p, float colour[3], float *opacity, bool opacity_used, bool sampling) {
    ie_wheel *w = &p->wheel;
    const ImGuiStyle &st = ImGui::GetStyle();
    const float em = ImGui::GetFontSize(), h = ImGui::GetFrameHeight(), gap = st.ItemInnerSpacing.x;
    const float wide = ImGui::GetContentRegionAvail().x, left = ImGui::GetCursorPosX();
    bool changed = false;
    ImGui::PushID("colour");
    ie_wheel_sync(w, colour);

    const float size = SDL_max(em * 7.0f, SDL_min(wide, ImGui::GetMainViewport()->Size.y * 0.29f));
    ImGui::SetCursorPosX(left + SDL_max(0.0f, (wide - size) * 0.5f));
    changed |= wheel(p, size);

    /* Current and spare colour, swap, black and white, eyedropper, hex. */
    ImVec2 m;
    const float line = SDL_max(1.0f, em * 0.1f), dot = h * 0.62f;
    swatch("##now", w->rgb, ImVec2(h * 1.7f, h), "The colour you paint with");
    ImGui::SameLine(0, gap);
    bool swap = round_button("##swap", false, "Swap the two colours", &m);
    swap_icon(m, h * 0.24f, line);
    ImGui::SameLine(0, gap);
    swap |= swatch("##spare", p->spare, ImVec2(h, h), "Spare colour. Click to swap");
    if (swap) {
        float old[3];
        SDL_memcpy(old, w->rgb, sizeof old);
        ie_wheel_sync(w, p->spare);
        SDL_memcpy(p->spare, old, sizeof old);
        changed = true;
    }
    static const float BLACK[3] = { 0, 0, 0 }, WHITE[3] = { 1, 1, 1 };
    const float row = ImGui::GetCursorPosY();
    ImGui::SameLine(0, gap * 2);
    const float line_y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(line_y + (h - dot) * 0.5f);
    if (swatch("##black", BLACK, ImVec2(dot, dot), "Black")) {
        ie_wheel_sync(w, BLACK);
        changed = true;
    }
    ImGui::SameLine(0, gap);
    ImGui::SetCursorPosY(line_y + (h - dot) * 0.5f);
    if (swatch("##white", WHITE, ImVec2(dot, dot), "White")) {
        ie_wheel_sync(w, WHITE);
        changed = true;
    }
    ImGui::SameLine(0, gap * 2);
    ImGui::SetCursorPosY(line_y);
    const bool sample = round_button("##sample", sampling, "Take one colour from the image, then go back to this tool",
                                     &m);
    dropper_icon(m, h * 0.26f, line);
    ImGui::SameLine(0, gap);
    /* On a line of its own where buttons are made for fingers in a narrow panel. */
    if (wide - (ImGui::GetCursorPosX() - left) < ImGui::CalcTextSize("#FFFFFF").x + st.FramePadding.x * 2)
        ImGui::NewLine();
    ImGui::SetNextItemWidth(SDL_max(em * 3.0f, wide - (ImGui::GetCursorPosX() - left)));
    const ImGuiID hex_id = ImGui::GetID("##hex");
    if (ImGui::GetActiveID() != hex_id) {
        p->hex[0] = '#';
        ie_colour_to_hex(w->rgb, p->hex + 1);
    }
    ImGui::InputText("##hex", p->hex, sizeof p->hex, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        float c[3];
        if (ie_colour_from_hex(p->hex, c)) {
            ie_wheel_sync(w, c);
            changed = true;
        }
    }
    ImGui::SetItemTooltip("The colour as a hex code");
    ImGui::SetCursorPosY(SDL_max(row, ImGui::GetCursorPosY()));

    /* Exact values. */
    changed |= values(p, wide);

    ImGui::BeginDisabled(!opacity_used);
    const float number = em * 3.4f;
    opacity_slider(w->rgb, opacity, SDL_max(h * 2, wide - number - gap));
    ImGui::SetItemTooltip("Opacity of the paint");
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(number);
    float percent = *opacity * 100;
    if (ImGui::DragFloat("##percent", &percent, 0.4f, 1, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
        *opacity = percent / 100;
    ImGui::EndDisabled();
    if (!opacity_used && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("The active tool has no opacity");

    if (changed) SDL_memcpy(colour, w->rgb, sizeof w->rgb);
    ImGui::PopID();
    return sample;
}
