/* SPDX-License-Identifier: MIT */
#include "guides_ui.h"

#include "ie/ie_canvas.h"
#include "settings.h"

#if defined(__APPLE__)
#  define KEY_CTRL "Cmd"
#else
#  define KEY_CTRL "Ctrl"
#endif

static const ImU32 GUIDE = IM_COL32(0, 180, 255, 230), SNAP = IM_COL32(255, 40, 190, 255);

void guides_toggle(bool *setting) {
    *setting = !*setting;
    settings_save();
}

float guides_ruler_size(void) { return settings()->show_rulers ? SDL_roundf(ImGui::GetFontSize() * 1.35f) : 0.0f; }

bool guides_on_ruler(const GuideMap &m, float x, float y, bool *across_top) {
    const float r = guides_ruler_size();
    if (r <= 0) return false;
    const bool top = x >= m.area.x && x < m.area.x + m.area.w && y >= m.area.y - r && y < m.area.y;
    const bool side = y >= m.area.y && y < m.area.y + m.area.h && x >= m.area.x - r && x < m.area.x;
    if (across_top) *across_top = top;
    return top || side;
}

static float at_x(const GuideMap &m, double x) { return (float)(m.x + x * m.z); }
static float at_y(const GuideMap &m, double y) { return (float)(m.y + y * m.z); }

int guides_at(const GuideMap &m, const ie_guide *g, int n, float x, float y) {
    float best = ImGui::GetFontSize() * 0.35f;
    int found = -1;
    for (int i = 0; i < n; i++) {
        const float d = SDL_fabsf(g[i].vertical ? x - at_x(m, g[i].at) : y - at_y(m, g[i].at));
        if (d <= best) best = d, found = i;
    }
    return found;
}

/* A line one pixel wide across the whole canvas area. */
static void line(const GuideMap &m, ImDrawList *dl, bool vertical, double at, ImU32 colour) {
    const float p = SDL_floorf(vertical ? at_x(m, at) : at_y(m, at));
    if (vertical && p >= m.area.x && p < m.area.x + m.area.w)
        dl->AddRectFilled(ImVec2(p, m.area.y), ImVec2(p + 1, m.area.y + m.area.h), colour);
    if (!vertical && p >= m.area.y && p < m.area.y + m.area.h)
        dl->AddRectFilled(ImVec2(m.area.x, p), ImVec2(m.area.x + m.area.w, p + 1), colour);
}

void guides_draw_grid(const GuideMap &m, ImDrawList *dl) {
    const app_settings *s = settings();
    if (!s->show_grid || m.z <= 0) return;
    /* Only on the picture, and only what is in view. */
    const float x0 = SDL_max(m.area.x, at_x(m, 0)), x1 = SDL_min(m.area.x + m.area.w, at_x(m, m.w));
    const float y0 = SDL_max(m.area.y, at_y(m, 0)), y1 = SDL_min(m.area.y + m.area.h, at_y(m, m.h));
    if (x0 >= x1 || y0 >= y1) return;
    const float closest = 6.0f;
    double step = s->grid_size;
    int parts = s->grid_parts;
    if (step / parts * m.z < closest) parts = 1; /* too fine: main lines only */
    while (step * m.z < closest * 2) step *= 2;  /* and those not too close together */
    for (int vertical = 0; vertical < 2; vertical++) {
        const double from = ((vertical ? x0 : y0) - (vertical ? m.x : m.y)) / m.z,
                     to = ((vertical ? x1 : y1) - (vertical ? m.x : m.y)) / m.z, small = step / parts;
        for (double i = SDL_ceil(from / small); i * small <= to; i++) {
            const bool main = SDL_fmod(i, (double)parts) == 0;
            const float p = SDL_floorf(vertical ? at_x(m, i * small) : at_y(m, i * small));
            const ImU32 col = IM_COL32(128, 128, 128, main ? 140 : 65);
            if (vertical)
                dl->AddRectFilled(ImVec2(p, y0), ImVec2(p + 1, y1), col);
            else
                dl->AddRectFilled(ImVec2(x0, p), ImVec2(x1, p + 1), col);
        }
    }
}

void guides_draw_lines(const GuideMap &m, ImDrawList *dl, const ie_guide *g, int n, int moving) {
    for (int i = 0; i < n; i++)
        if (i != moving) line(m, dl, g[i].vertical, g[i].at, GUIDE);
}

void guides_draw_guide(const GuideMap &m, ImDrawList *dl, const ie_guide &g) {
    line(m, dl, g.vertical, g.at, GUIDE);
    char text[32];
    SDL_snprintf(text, sizeof text, "%c %g px", g.vertical ? 'X' : 'Y', g.at);
    const ImVec2 at = ImGui::GetMousePos(), size = ImGui::CalcTextSize(text);
    const ImVec2 p(at.x + 16, at.y + 16);
    dl->AddRectFilled(ImVec2(p.x - 4, p.y - 2), ImVec2(p.x + size.x + 4, p.y + size.y + 2), IM_COL32(0, 0, 0, 200), 3);
    dl->AddText(p, IM_COL32_WHITE, text);
}

void guides_draw_snap(const GuideMap &m, ImDrawList *dl, bool vertical, double at) { line(m, dl, vertical, at, SNAP); }

/* The distance in document pixels between numbers on a ruler: 1, 2 or 5 times a
 * power of ten, far enough apart to be read. */
static double ruler_step(double z, double apart) {
    double p = 1;
    while (p * 10 * z < apart) p *= 10;
    static const double by[] = { 1, 2, 5 };
    for (int i = 0; i < 3; i++)
        if (p * by[i] * z >= apart) return p * by[i];
    return p * 10;
}

void guides_draw_rulers(const GuideMap &m, ImDrawList *dl, float mx, float my) {
    const float r = guides_ruler_size();
    if (r <= 0 || m.z <= 0) return;
    const ImU32 back = ImGui::GetColorU32(ImGuiCol_WindowBg, 1.0f), ink = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float size = ImGui::GetFontSize() * 0.75f, em = ImGui::GetFontSize();
    const SDL_FRect &a = m.area;
    const double step = ruler_step(m.z, em * 3.5);
    dl->AddRectFilled(ImVec2(a.x - r, a.y - r), ImVec2(a.x + a.w, a.y), back);
    dl->AddRectFilled(ImVec2(a.x - r, a.y), ImVec2(a.x, a.y + a.h), back);
    for (int side = 0; side < 2; side++) { /* 0 = along the top */
        const double zero = side ? m.y : m.x, lo = side ? a.y : a.x, hi = lo + (side ? a.h : a.w);
        const double tick = step / (step >= 10 || step == 5 ? 5 : 1);
        dl->PushClipRect(side ? ImVec2(a.x - r, a.y) : ImVec2(a.x, a.y - r),
                         side ? ImVec2(a.x, a.y + a.h) : ImVec2(a.x + a.w, a.y), true);
        /* From one numbered mark before the start, so that its number shows. */
        for (double v = SDL_floor((lo - zero) / m.z / step) * step; zero + v * m.z <= hi; v += tick) {
            const float p = SDL_floorf((float)(zero + v * m.z));
            const bool main = SDL_fabs(v / step - SDL_round(v / step)) < 1e-6;
            const float len = main ? r : r * 0.3f;
            if (side)
                dl->AddRectFilled(ImVec2(a.x - len, p), ImVec2(a.x, p + 1), ink);
            else
                dl->AddRectFilled(ImVec2(p, a.y - len), ImVec2(p + 1, a.y), ink);
            if (!main) continue;
            char text[24];
            SDL_snprintf(text, sizeof text, "%.0f", SDL_round(v));
            if (!side)
                dl->AddText(ImGui::GetFont(), size, ImVec2(p + 3, a.y - r), ink, text);
            else /* one digit under the other */
                for (int i = 0; text[i]; i++)
                    dl->AddText(ImGui::GetFont(), size, ImVec2(a.x - r + 2, p + 1 + (float)i * size * 0.85f), ink,
                                text + i, text + i + 1);
        }
        dl->PopClipRect();
    }
    /* Where the pointer is. */
    if (mx >= a.x && mx < a.x + a.w) dl->AddRectFilled(ImVec2(mx, a.y - r), ImVec2(mx + 1, a.y), SNAP);
    if (my >= a.y && my < a.y + a.h) dl->AddRectFilled(ImVec2(a.x - r, my), ImVec2(a.x, my + 1), SNAP);
}

static void item(const char *name, const char *keys, bool *setting, bool enabled = true) {
    if (ImGui::MenuItem(name, keys, *setting, enabled)) guides_toggle(setting);
}

void guides_menu(ie_doc *doc) {
    app_settings *s = settings();
    const bool sized = ie_doc_mode(doc) != IE_CANVAS_INFINITE;
    item("Rulers", KEY_CTRL "+R", &s->show_rulers, sized);
    item("Grid", KEY_CTRL "+'", &s->show_grid, sized);
    item("Guides", KEY_CTRL "+;", &s->show_guides, sized);
    item("Snap", KEY_CTRL "+Shift+;", &s->snap, sized);
    if (!ImGui::BeginMenu("Guides, grid and snapping", sized)) return;
    static int at = 0;
    ie_guide g[IE_MAX_GUIDES];
    int n = ie_doc_guides(doc, g, IE_MAX_GUIDES);
    ImGui::SeparatorText("New guide");
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    ImGui::InputInt("Pixels from the left or top", &at);
    for (int k = 0; k < 2; k++) {
        if (k) ImGui::SameLine();
        if (ImGui::Button(k ? "Add horizontal" : "Add vertical") && n < IE_MAX_GUIDES && at >= 0 &&
            at <= (k ? ie_doc_height(doc) : ie_doc_width(doc))) {
            g[n] = ie_guide{ k == 0, (double)at };
            if (ie_doc_set_guides(doc, g, n + 1, "Add guide") && !s->show_guides) guides_toggle(&s->show_guides);
        }
    }
    if (ImGui::MenuItem("Clear guides", NULL, false, n > 0)) ie_doc_set_guides(doc, NULL, 0, "Clear guides");
    item("Lock guides", NULL, &s->lock_guides);
    ImGui::SeparatorText("Grid");
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    changed |= ImGui::InputInt("Line every (px)", &s->grid_size);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    changed |= ImGui::InputInt("Parts between lines", &s->grid_parts);
    if (changed) {
        s->grid_size = SDL_clamp(s->grid_size, 2, 4096);
        s->grid_parts = SDL_clamp(s->grid_parts, 1, 32);
        settings_save();
    }
    ImGui::SeparatorText("Snap to");
    item("Guides##snap", NULL, &s->snap_guides, s->snap);
    item("Grid##snap", NULL, &s->snap_grid, s->snap);
    item("Canvas edges and centre", NULL, &s->snap_canvas, s->snap);
    item("Other layers", NULL, &s->snap_layers, s->snap);
    ImGui::TextDisabled("Hold " KEY_CTRL " while dragging to place freely.");
    ImGui::EndMenu();
}
