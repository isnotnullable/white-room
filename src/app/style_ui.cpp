/* SPDX-License-Identifier: MIT */
/* The window of layer effects. A change shows at once as a preview of the
 * layer's properties, and becomes one undo step when the control is let go. */
#include "style_ui.h"

#include "imgui.h"

typedef struct style_state {
    bool open, pending; /* pending: a preview that is ours to commit */
    ie_doc *doc;
    SDL_FRect rect;
} style_state;

static style_state g;

/* The blend modes that make sense for light and shade, the usual ones first. */
static const struct {
    ie_blend mode;
    const char *name;
} MODES[] = { { IE_BLEND_NORMAL, "Normal" },
              { IE_BLEND_MULTIPLY, "Multiply" },
              { IE_BLEND_SCREEN, "Screen" },
              { IE_BLEND_OVERLAY, "Overlay" },
              { IE_BLEND_SOFT_LIGHT, "Soft light" },
              { IE_BLEND_HARD_LIGHT, "Hard light" },
              { IE_BLEND_DARKEN, "Darken" },
              { IE_BLEND_LIGHTEN, "Lighten" },
              { IE_BLEND_COLOUR_DODGE, "Colour dodge" },
              { IE_BLEND_COLOUR_BURN, "Colour burn" },
              { IE_BLEND_LINEAR_BURN, "Linear burn" },
              { IE_BLEND_ADD, "Add" },
              { IE_BLEND_DIFFERENCE, "Difference" },
              { IE_BLEND_COLOUR, "Colour" } };

bool style_ui_possible(const ie_doc *d) {
    const int i = ie_doc_active(d);
    if (i < 0 || ie_doc_mode(d) == IE_CANVAS_INFINITE) return false;
    const ie_layer_kind k = ie_doc_layer_kind(d, i);
    return k == IE_LAYER_RASTER || k == IE_LAYER_TEXT || k == IE_LAYER_SHAPE;
}

void style_ui_open(void) { g.open = true; }

bool style_ui_covers(float x, float y) {
    return g.open && x >= g.rect.x && y >= g.rect.y && x < g.rect.x + g.rect.w && y < g.rect.y + g.rect.h;
}

static bool blend_choice(const char *label, int32_t *mode) {
    const char *now = "Other";
    for (const auto &m : MODES)
        if (m.mode == *mode) now = m.name;
    bool changed = false;
    if (ImGui::BeginCombo(label, now)) {
        for (const auto &m : MODES)
            if (ImGui::Selectable(m.name, m.mode == *mode)) {
                *mode = m.mode;
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

static bool colour_choice(const char *label, uint8_t rgb[4]) {
    float c[3] = { rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f };
    if (!ImGui::ColorEdit3(label, c, ImGuiColorEditFlags_NoInputs)) return false;
    for (int i = 0; i < 3; i++) rgb[i] = (uint8_t)(c[i] * 255.0f + 0.5f);
    return true;
}

static bool amount(const char *label, float *v, float lo, float hi, const char *format, ImGuiSliderFlags flags = 0) {
    return ImGui::SliderFloat(label, v, lo, hi, format, flags | ImGuiSliderFlags_AlwaysClamp);
}

static bool percent(const char *label, float *v) {
    float p = *v * 100.0f;
    if (!amount(label, &p, 0, 100, "%.0f%%")) return false;
    *v = SDL_roundf(p) / 100.0f;
    return true;
}

static bool pixels(const char *label, float *v, float hi) {
    return amount(label, v, 0, hi, "%.0f px", ImGuiSliderFlags_Logarithmic);
}

static bool settings(ie_style_kind k, ie_style_item *t) {
    bool changed = false;
    switch (k) {
    case IE_STYLE_DROP_SHADOW:
    case IE_STYLE_INNER_SHADOW:
        changed |= colour_choice("Colour", t->rgb);
        changed |= blend_choice("Blend", &t->blend);
        changed |= percent("Opacity", &t->opacity);
        changed |= amount("Light from", &t->angle, 0, 360, "%.0f deg");
        changed |= pixels("Distance", &t->distance, IE_STYLE_MAX_DISTANCE);
        changed |= pixels("Blur", &t->size, IE_STYLE_MAX_SIZE);
        changed |= percent("Spread", &t->spread);
        break;
    case IE_STYLE_OUTER_GLOW:
    case IE_STYLE_INNER_GLOW:
        changed |= colour_choice("Colour", t->rgb);
        changed |= blend_choice("Blend", &t->blend);
        changed |= percent("Opacity", &t->opacity);
        changed |= pixels("Size", &t->size, IE_STYLE_MAX_SIZE);
        changed |= percent("Spread", &t->spread);
        break;
    case IE_STYLE_OVERLAY:
        changed |= colour_choice("Colour", t->rgb);
        changed |= blend_choice("Blend", &t->blend);
        changed |= percent("Opacity", &t->opacity);
        break;
    case IE_STYLE_STROKE: {
        changed |= colour_choice("Colour", t->rgb);
        int where = t->where;
        if (ImGui::Combo("Position", &where, "Outside\0Inside\0Centre\0")) {
            t->where = where;
            changed = true;
        }
        changed |= pixels("Width", &t->size, IE_STYLE_MAX_SIZE);
        changed |= blend_choice("Blend", &t->blend);
        changed |= percent("Opacity", &t->opacity);
        break;
    }
    case IE_STYLE_BEVEL: {
        int where = t->where;
        if (ImGui::Combo("Kind", &where, "Inner bevel\0Outer bevel\0Emboss\0")) {
            t->where = where;
            changed = true;
        }
        changed |= pixels("Width", &t->size, IE_STYLE_MAX_SIZE);
        changed |= amount("Depth", &t->spread, 0, 10, "%.1f", ImGuiSliderFlags_Logarithmic);
        changed |= amount("Soften", &t->soften, 0, 32, "%.0f px");
        changed |= amount("Light from", &t->angle, 0, 360, "%.0f deg");
        changed |= amount("Light height", &t->distance, 0, 90, "%.0f deg");
        changed |= colour_choice("Highlight", t->rgb);
        changed |= blend_choice("Highlight blend", &t->blend);
        changed |= percent("Highlight opacity", &t->opacity);
        changed |= colour_choice("Shadow", t->shade);
        changed |= blend_choice("Shadow blend", &t->shade_blend);
        changed |= percent("Shadow opacity", &t->shade_opacity);
        break;
    }
    default: break;
    }
    return changed;
}

/* One undo step for what the window has changed, unless something else has
 * done that already. */
static void settle(ie_doc *d) {
    if (g.pending && d == g.doc) ie_doc_commit_preview(d, "Layer effects");
    g.pending = false;
}

void style_ui_frame(ie_doc *d, SDL_FRect area) {
    if (d != g.doc) g.pending = false; /* it was committed on leaving, or is gone */
    g.doc = d;
    if (!g.open) return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(area.x + area.w - em, area.y + em), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(area.w, area.h - em * 2));
    ImGui::SetNextWindowSize(ImVec2(SDL_min(em * 23.0f, area.w - em), 0));
    bool busy = false;
    if (ImGui::Begin("Layer effects", &g.open,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!style_ui_possible(d))
            ImGui::TextWrapped(ie_doc_mode(d) == IE_CANVAS_INFINITE
                                   ? "Layer effects need a canvas with a size."
                                   : "Select a layer with pixels or text to give it effects.");
        else {
            const int act = ie_doc_active(d);
            ie_layer_props p = *ie_doc_layer(d, act);
            ImGui::TextDisabled("%s", p.name);
            ImGui::BeginDisabled(ie_doc_in_stroke(d));
            bool changed = false;
            ImGui::PushItemWidth(em * 10.0f);
            for (int k = 0; k < IE_STYLE_COUNT; k++) {
                ie_style_item *t = &p.style.item[k];
                ImGui::PushID(k);
                bool on = t->on != 0;
                if (ImGui::Checkbox("##on", &on)) {
                    static const ie_style_item NONE = {};
                    if (on && !SDL_memcmp(t, &NONE, sizeof NONE)) *t = ie_style_default((ie_style_kind)k);
                    t->on = on;
                    ie_doc_set_props(d, act, &p, on ? "Add layer effect" : "Remove layer effect");
                    p = *ie_doc_layer(d, act);
                    ImGui::SetNextItemOpen(on);
                }
                ImGui::SameLine();
                if (ImGui::TreeNodeEx(ie_style_name((ie_style_kind)k), ImGuiTreeNodeFlags_SpanAvailWidth)) {
                    ImGui::BeginDisabled(!t->on);
                    changed |= settings((ie_style_kind)k, t);
                    busy |= ImGui::IsAnyItemActive();
                    ImGui::EndDisabled();
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::PopItemWidth();
            if (changed && ie_doc_preview_props(d, act, &p)) g.pending = true;
            ImGui::EndDisabled();
        }
        const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        g.rect = SDL_FRect{ at.x, at.y, size.x, size.y };
        busy |= ImGui::IsAnyItemActive();
    }
    ImGui::End();
    if (g.pending && !busy) settle(d);
}
