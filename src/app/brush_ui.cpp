/* SPDX-License-Identifier: MIT */
#include "brush_ui.h"

#include "brush_presets.h"
#include "files.h"
#include "imgui.h"

namespace {

enum { SAMPLE_W = 320, SAMPLE_H = 72 };

struct State {
    int preset = 0; /* last chosen, for the list's title */
    char name[BRUSH_NAME_MAX] = "";
    char error[256] = "";
    SDL_Texture *sample = nullptr;
    brush_preset drawn = {}; /* what the sample shows */
    bool fresh = false;
} g;

/* A short stroke with the brush itself, thick in the middle, black on white. */
void draw_sample(SDL_Renderer *ren, const ie_brush *b, float smoothing) {
    brush_preset now;
    SDL_zero(now);
    brushes_capture(b, smoothing, &now);
    now.smoothing = 0; /* does not change the sample */
    if (now.size > SAMPLE_H * 0.6f) now.size = SAMPLE_H * 0.6f;
    if (g.fresh && !SDL_memcmp(&now, &g.drawn, sizeof now)) return;
    static const uint8_t white[4] = { 255, 255, 255, 255 };
    ie_doc *d = ie_doc_new(SAMPLE_W, SAMPLE_H);
    uint8_t *px = (uint8_t *)SDL_malloc(SAMPLE_W * SAMPLE_H * 4);
    if (d && px && ie_doc_load_solid_layer(d, "Sample", white)) {
        ie_brush s = *b;
        s.size = now.size;
        s.erase = s.clone = false;
        s.rgb[0] = s.rgb[1] = s.rgb[2] = 20;
        s.smoothing = 0;
        s.pressure_size = true; /* shows the thinning */
        const float x0 = 24, wide = SAMPLE_W - 48;
        for (int i = 0; i <= 32; i++) {
            const float t = (float)i / 32, x = x0 + wide * t;
            const float y = SAMPLE_H * 0.5f - SDL_sinf(t * 6.2831853f) * SAMPLE_H * 0.18f;
            const float p = b->pressure_size ? 0.25f + 0.75f * SDL_sinf(t * 3.14159265f) : 1.0f;
            if (!i)
                ie_doc_stroke_begin(d, &s, x, y, p);
            else
                ie_doc_stroke_to(d, x, y, p);
        }
        ie_doc_stroke_end(d);
        if (!g.sample) {
            g.sample = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, SAMPLE_W, SAMPLE_H);
        }
        if (g.sample && ie_doc_flatten(d, px)) {
            SDL_UpdateTexture(g.sample, nullptr, px, SAMPLE_W * 4);
            g.drawn = now;
            g.fresh = true;
        }
    }
    SDL_free(px);
    ie_doc_free(d);
}

void choose(int i, ie_brush *b, float *smoothing) {
    const brush_preset *p = brushes_at(i);
    if (!p) return;
    g.preset = i;
    brushes_apply(p, b, smoothing);
}

void percent(const char *label, float *v, float lo, float hi) {
    float p = *v * 100.0f;
    if (ImGui::SliderFloat(label, &p, lo, hi, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) *v = SDL_roundf(p) / 100.0f;
}

void preset_list(ie_brush *b, float *smoothing) {
    const brush_preset *at = brushes_at(g.preset);
    if (ImGui::BeginCombo("Preset", at ? at->name : "", ImGuiComboFlags_HeightLargest)) {
        for (int i = 0; i < brushes_count(); i++) {
            if (i == brushes_builtin_count()) ImGui::SeparatorText("Yours");
            ImGui::PushID(i);
            if (ImGui::Selectable(brushes_at(i)->name, i == g.preset)) choose(i, b, smoothing);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Save brush...")) {
        const brush_preset *p = brushes_at(g.preset);
        SDL_strlcpy(g.name, p && g.preset >= brushes_builtin_count() ? p->name : "", sizeof g.name);
        g.error[0] = 0;
        ImGui::OpenPopup("save brush");
    }
    if (g.preset >= brushes_builtin_count()) {
        ImGui::SameLine();
        if (ImGui::Button("Remove")) ImGui::OpenPopup("remove brush");
    }
    if (ImGui::BeginPopup("save brush")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("Name", g.name, sizeof g.name, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Save") || enter) {
            brush_preset p;
            SDL_zero(p);
            brushes_capture(b, *smoothing, &p);
            SDL_strlcpy(p.name, g.name, sizeof p.name);
            const int i = brushes_save(&p, g.error, sizeof g.error);
            if (i >= 0) {
                g.preset = i;
                ImGui::CloseCurrentPopup();
            }
        }
        if (g.error[0]) ImGui::TextUnformatted(g.error);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("remove brush")) {
        const brush_preset *p = brushes_at(g.preset);
        ImGui::Text("Remove \"%s\"?", p ? p->name : "");
        if (ImGui::Button("Remove it")) {
            brushes_remove(g.preset);
            g.preset = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

/* A list of tips or textures. Returns true to ask for a picture file. */
bool image_list(const char *label, bool texture, const ie_tip **chosen, ie_brush *b) {
    const char *none = texture ? "None" : "Round", *now = none;
    int at = -1;
    for (int i = 0; *chosen && i < brushes_image_count(texture); i++) {
        if (brushes_image(texture, brushes_image_name(texture, i)) != *chosen) continue;
        now = brushes_image_name(texture, i);
        at = i;
        break;
    }
    bool ask = false;
    ImGui::PushID(label);
    if (ImGui::BeginCombo(label, now, ImGuiComboFlags_HeightLargest)) {
        if (ImGui::Selectable(none, !*chosen)) *chosen = nullptr;
        for (int i = 0; i < brushes_image_count(texture); i++) {
            const char *name = brushes_image_name(texture, i);
            ImGui::PushID(i);
            if (ImGui::Selectable(name, i == at)) {
                *chosen = brushes_image(texture, name);
                if (texture && *chosen && !(b->texture_depth > 0)) b->texture_depth = 0.6f;
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable("From a picture...")) ask = true;
        ImGui::EndCombo();
    }
    if (at >= 0 && !brushes_image_builtin(texture, at)) {
        if (ImGui::SmallButton("Forget this picture")) {
            const ie_tip *was = *chosen;
            *chosen = nullptr;
            if (!brushes_remove_image(texture, now)) *chosen = was;
        }
    }
    ImGui::PopID();
    return ask;
}

} // namespace

void brush_ui_init(ie_brush *b, float *smoothing) { choose(0, b, smoothing); }

BrushAsk brush_ui(SDL_Renderer *ren, ie_brush *b, float *smoothing) {
    BrushAsk ask = BRUSH_ASK_NOTHING;
    preset_list(b, smoothing);
    draw_sample(ren, b, *smoothing);
    if (g.sample) {
        const float w = SDL_min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 18.0f);
        ImGui::Image((ImTextureID)(intptr_t)g.sample, ImVec2(w, w * SAMPLE_H / SAMPLE_W));
    }
    ImGui::SliderFloat("Size", &b->size, 1.0f, 1000.0f, "%.0f px",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::BeginDisabled(b->tip != nullptr);
    percent("Hardness", &b->hardness, 0, 100);
    ImGui::EndDisabled();
    percent("Smoothing", smoothing, 0, 100);
    ImGui::SetItemTooltip("Steadies a shaky line: the paint trails the pointer, and catches up when you let go");
    ImGui::Checkbox("Pen pressure: size", &b->pressure_size);
    ImGui::Checkbox("Pen pressure: opacity", &b->pressure_opacity);

    if (ImGui::CollapsingHeader("Shape")) {
        if (image_list("Tip", false, &b->tip, b)) ask = BRUSH_ASK_TIP;
        percent("Spacing", &b->spacing, 1, 300);
        percent("Roundness", &b->roundness, 5, 100);
        ImGui::SliderFloat("Angle", &b->angle, -180.0f, 180.0f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Turn with the stroke", &b->follow);
    }
    if (ImGui::CollapsingHeader("Texture")) {
        if (image_list("Grain", true, &b->texture, b)) ask = BRUSH_ASK_TEXTURE;
        ImGui::BeginDisabled(!b->texture);
        percent("Depth", &b->texture_depth, 0, 100);
        ImGui::SliderFloat("Scale", &b->texture_scale, 0.25f, 8.0f, "%.2fx",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("Scatter and variation")) {
        percent("Scatter", &b->scatter, 0, 300);
        percent("Size", &b->size_jitter, 0, 100);
        percent("Angle##vary", &b->angle_jitter, 0, 100);
        percent("Opacity", &b->opacity_jitter, 0, 100);
    }
    return ask;
}

bool brush_ui_add(bool texture, const char *path, ie_brush *b, char *err, size_t errlen) {
    size_t n = 0;
    void *data = app_read_file(path, &n, err, errlen);
    if (!data) return false;
    char name[BRUSH_NAME_MAX];
    const bool ok = brushes_add_image(texture, path, data, n, name, sizeof name, err, errlen);
    SDL_free(data);
    if (!ok) return false;
    if (texture) {
        b->texture = brushes_image(true, name);
        if (!(b->texture_depth > 0)) b->texture_depth = 0.6f;
    } else {
        b->tip = brushes_image(false, name);
    }
    return true;
}

void brush_ui_textures_lost(void) {
    g.sample = nullptr; /* went with the renderer */
    g.fresh = false;
}

void brush_ui_shutdown(void) {
    if (g.sample) SDL_DestroyTexture(g.sample);
    g.sample = nullptr;
}
