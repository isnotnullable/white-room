/* SPDX-License-Identifier: MIT */
/* The print window: paper, size on the page and a preview. */
#include "print_ui.h"

#include "imgui.h"
#include "imgui_internal.h" /* PushItemFlag */

#include "ie/ie_canvas.h"
#include "print_job.h"
#include "theme.h"

static struct {
    bool want, open, go;
    int wait; /* frames until printing starts */
    SDL_Renderer *ren;
    SDL_Texture *tex; /* the picture, small */
    bool tex_tried;
    ie_doc *shot; /* infinite canvases: what the view showed */
    char title[200];
    int paper = -1;
    int turn; /* 0 = as the picture, 1 = portrait, 2 = landscape */
    int fit;
    float percent = 100, margin = 10;
    bool hard;
    int copies = 1, printer, printers;
    char names[8192];
    char printer_name[256];
} g;

int paper_usual(void) {
    static int found = -1;
    if (found >= 0) return found;
    static const char *const LETTER[] = { "US", "CA", "MX", "CL", "CO", "CR", "GT", "PA", "PH", "PR", "SV", "VE" };
    found = ie_paper_find("A4");
    int n = 0;
    SDL_Locale **l = SDL_GetPreferredLocales(&n);
    if (l && n > 0 && l[0]->country)
        for (size_t i = 0; i < SDL_arraysize(LETTER); i++)
            if (!SDL_strcmp(l[0]->country, LETTER[i])) found = ie_paper_find("Letter");
    SDL_free(l);
    return found;
}

void paper_label(int paper, char *out, size_t cap) {
    const ie_paper *p = ie_paper_at(paper);
    if (!p)
        SDL_strlcpy(out, "Pixels", cap);
    else if (SDL_strstr(p->name, " in"))
        SDL_strlcpy(out, p->name, cap);
    else if (p->w == SDL_floorf(p->w))
        SDL_snprintf(out, cap, "%s (%.0f x %.0f mm)", p->name, p->w, p->h);
    else
        SDL_snprintf(out, cap, "%s (%g x %g in)", p->name, SDL_round(p->w / 2.54) / 10, SDL_round(p->h / 2.54) / 10);
}

void paper_size_text(double w, double h, char *out, size_t cap) {
    SDL_snprintf(out, cap, "%.0f x %.0f mm (%.2f x %.2f in)", w, h, w / 25.4, h / 25.4);
}

bool dpi_input(const char *label, int *dpi) {
    static const struct {
        int dpi;
        const char *name;
    } LIST[] = { { 72, "72 DPI (screen)" },  { 96, "96 DPI (screen)" },       { 150, "150 DPI (draft)" },
                 { 300, "300 DPI (print)" }, { 600, "600 DPI (fine print)" }, { 1200, "1200 DPI (line art)" } };
    char now[32];
    SDL_snprintf(now, sizeof now, "%d DPI", *dpi);
    const char *shown = now;
    for (size_t i = 0; i < SDL_arraysize(LIST); i++)
        if (LIST[i].dpi == *dpi) shown = LIST[i].name;
    const int before = *dpi;
    ImGui::PushID(label);
    if (ImGui::BeginCombo(label, *dpi > 0 ? shown : "Not set")) {
        for (size_t i = 0; i < SDL_arraysize(LIST); i++)
            if (ImGui::Selectable(LIST[i].name, LIST[i].dpi == *dpi)) *dpi = LIST[i].dpi;
        ImGui::Separator();
        ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        int v = *dpi;
        if (ImGui::InputInt("Other", &v, 0)) *dpi = SDL_clamp(v, 0, IE_DOC_MAX_DPI);
        ImGui::PopItemFlag();
        ImGui::EndCombo();
    }
    ImGui::PopID();
    return *dpi != before;
}

static ie_doc *source(ie_doc *d) { return g.shot ? g.shot : d; }

/* A small copy of the picture, from the levels that the canvas keeps anyway. */
static void make_preview(ie_doc *d) {
    g.tex_tried = true;
    int level = 0, w = ie_doc_width(d), h = ie_doc_height(d);
    while (SDL_max(w, h) > 1024 && level > ie_doc_min_level(d)) {
        level--;
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    SDL_ClearSurface(s, 1, 1, 1, 0);
    for (int ty = 0; ty * IE_TILE_SIZE < h; ty++)
        for (int tx = 0; tx * IE_TILE_SIZE < w; tx++) {
            int budget = SDL_MAX_SINT32;
            if (!ie_doc_view_prepare(d, level, tx, ty, &budget)) continue;
            const uint8_t *px = ie_doc_view_tile(d, level, tx, ty);
            const int x0 = tx * IE_TILE_SIZE, y0 = ty * IE_TILE_SIZE, n = SDL_min(IE_TILE_SIZE, w - x0);
            for (int y = 0; px && y < IE_TILE_SIZE && y0 + y < h; y++)
                SDL_memcpy((uint8_t *)s->pixels + (y0 + y) * s->pitch + x0 * 4, px + y * IE_TILE_SIZE * 4,
                           (size_t)n * 4);
        }
    /* On paper, as the print will be. */
    for (int y = 0; y < h; y++) ie_rgba8_on_white((uint8_t *)s->pixels + y * s->pitch, (size_t)w);
    g.tex = SDL_CreateTextureFromSurface(g.ren, s);
    SDL_DestroySurface(s);
}

static void close_window(void) {
    SDL_DestroyTexture(g.tex);
    g.tex = NULL;
    g.tex_tried = false;
    ie_doc_free(g.shot);
    g.shot = NULL;
    g.open = g.go = false;
}

void print_ui_textures_lost(SDL_Renderer *ren) {
    g.ren = ren;
    SDL_DestroyTexture(g.tex);
    g.tex = NULL;
    g.tex_tried = false;
}
void print_ui_shutdown(void) { close_window(); }

static const char *printer_at(int i) {
    const char *p = g.names;
    while (i-- > 0) p += SDL_strlen(p) + 1;
    return p;
}

void print_ui_open(SDL_Renderer *ren, ie_doc *d, const char *title) {
    close_window();
    g.ren = ren;
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE) g.shot = ie_doc_view_snapshot(d);
    SDL_strlcpy(g.title, title, sizeof g.title);
    ie_doc *s = source(d);
    const double dpi = ie_doc_dpi(s);
    if (g.paper < 0) g.paper = paper_usual();
    g.turn = 0;
    g.percent = 100;
    g.copies = 1;
    /* An image made for paper prints at its size. Others would come out at a
     * size nobody chose, so they fill the page. */
    const int match = ie_paper_match(ie_doc_width(s), ie_doc_height(s), dpi, NULL);
    g.fit = match >= 0 ? IE_PRINT_ACTUAL : IE_PRINT_PAGE;
    if (match >= 0) g.paper = match;
    if (!print_has_dialog()) {
        int first = 0;
        g.printers = print_list(g.names, sizeof g.names, &first);
        g.printer = first;
        for (int i = 0; i < g.printers; i++)
            if (!SDL_strcmp(printer_at(i), g.printer_name)) g.printer = i; /* the last one used */
    }
    g.want = true;
}

static bool lying(const ie_doc *d) { return g.turn == 0 ? ie_doc_width(d) > ie_doc_height(d) : g.turn == 2; }
static ie_print_setup setup(void) {
    ie_print_setup s;
    s.fit = (ie_print_fit)g.fit;
    s.percent = g.percent;
    s.margin = g.margin;
    return s;
}

static void preview(const ie_print_page *page, const ie_print_place *at) {
    const float side = ImGui::GetFontSize() * 20.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    const float k = (side - 8) / (float)SDL_max(page->w, page->h);
    const ImVec2 a(o.x + (side - (float)page->w * k) / 2, o.y + (side - (float)page->h * k) / 2);
    const ImVec2 b(a.x + (float)page->w * k, a.y + (float)page->h * k);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(a.x + 4, a.y + 4), ImVec2(b.x + 4, b.y + 4), IM_COL32(0, 0, 0, 90));
    dl->AddRectFilled(a, b, IM_COL32_WHITE);
    dl->PushClipRect(a, b, true);
    if (g.tex)
        dl->AddImage((ImTextureID)(intptr_t)g.tex, ImVec2(a.x + (float)at->x * k, a.y + (float)at->y * k),
                     ImVec2(a.x + (float)(at->x + at->w) * k, a.y + (float)(at->y + at->h) * k));
    if (g.fit == IE_PRINT_PAGE && g.margin > 0)
        dl->AddRect(ImVec2(a.x + g.margin * k, a.y + g.margin * k), ImVec2(b.x - g.margin * k, b.y - g.margin * k),
                    IM_COL32(90, 140, 220, 140));
    dl->PopClipRect();
    dl->AddRect(a, b, IM_COL32(120, 120, 120, 255));
}

void print_ui_frame(ie_doc *doc) {
    if (g.wait > 0) g.wait--;
    if (g.want) {
        ImGui::OpenPopup("Print");
        g.want = false;
        g.open = true;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Print", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ie_doc *d = source(doc);
    const bool ready = ie_doc_mode(d) != IE_CANVAS_INFINITE; /* else the view could not be copied */
    if (ready && !g.tex_tried) make_preview(d);
    const ie_paper *p = ie_paper_at(g.paper);
    const bool wide = lying(d);
    ie_print_page page;
    page.w = wide ? p->h : p->w;
    page.h = wide ? p->w : p->h;
    page.x0 = page.y0 = 0;
    page.x1 = page.w;
    page.y1 = page.h;
    const ie_print_setup su = setup();
    const ie_print_place at = ie_print_layout(&page, ie_doc_width(d), ie_doc_height(d), ie_doc_dpi(d), &su);
    preview(&page, &at);
    ImGui::SameLine();
    ImGui::BeginGroup();
    const float em = ImGui::GetFontSize();
    ImGui::PushItemWidth(em * 14.0f);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 20.0f);
    if (!print_has_dialog()) {
        if (g.printers) {
            if (ImGui::BeginCombo("Printer", printer_at(g.printer))) {
                for (int i = 0; i < g.printers; i++) {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(printer_at(i), i == g.printer)) g.printer = i;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (ImGui::InputInt("Copies", &g.copies)) g.copies = SDL_clamp(g.copies, 1, 999);
        } else
            ImGui::TextUnformatted("No printer was found. Printers are set up in the system's settings and need CUPS.");
    }
    char text[96];
    paper_label(g.paper, text, sizeof text);
    if (ImGui::BeginCombo("Paper", text)) {
        for (int i = 0; i < ie_paper_count(); i++) {
            paper_label(i, text, sizeof text);
            if (ImGui::Selectable(text, i == g.paper)) g.paper = i;
        }
        ImGui::EndCombo();
    }
    ImGui::Combo("Orientation", &g.turn, "Automatic\0Portrait\0Landscape\0");
    ImGui::Combo("Size", &g.fit, "Actual size\0Fit to page\0Scale\0");
    ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true);
    if (g.fit == IE_PRINT_SCALE && ImGui::InputFloat("Percent", &g.percent, 0, 0, "%.1f"))
        g.percent = SDL_clamp(g.percent, 1.0f, 10000.0f);
    if (g.fit == IE_PRINT_PAGE && ImGui::InputFloat("Margin (mm)", &g.margin, 0, 0, "%.1f"))
        g.margin = SDL_clamp(g.margin, 0.0f, 100.0f);
    ImGui::PopItemFlag();
    ImGui::Checkbox("Hard pixels (for pixel art)", &g.hard);
    ImGui::Spacing();
    paper_size_text(at.w, at.h, text, sizeof text);
    ImGui::Text("Prints at %s, %.0f DPI.", text, at.dpi);
    if (g.fit != IE_PRINT_PAGE && !(ie_doc_dpi(d) > 0))
        ImGui::Text("The image has no resolution, so %d DPI is used. Image > Image size sets it.", IE_PRINT_DPI);
    if (at.cut)
        ImGui::TextUnformatted("The image is larger than the paper. Its edges will be cut off.");
    else if (at.dpi < 100 && !g.hard)
        ImGui::TextUnformatted("At this size the print may look soft.");
    if (print_has_dialog()) ImGui::TextUnformatted("The printer and the number of copies come next.");
    if (!ready) ImGui::TextUnformatted("This view is too large to print.");
    ImGui::PopTextWrapPos();
    ImGui::PopItemWidth();
    ImGui::Spacing();
    const bool can = ready && at.sw > 0 && (print_has_dialog() || g.printers > 0);
    ImGui::BeginDisabled(!can);
    if (theme_primary(print_has_dialog() ? "Print..." : "Print", ImVec2(em * 7.0f, 0))) {
        g.go = true;
        g.wait = 3; /* let the window close and the status show */
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(em * 7.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ImGui::CloseCurrentPopup();
        close_window();
    }
    ImGui::EndGroup();
    ImGui::EndPopup();
}

bool print_ui_waiting(void) { return g.go && g.wait > 0; }
bool print_ui_ready(void) { return g.go && g.wait == 0; }

bool print_ui_run(SDL_Window *win, ie_doc *doc, char *status, size_t cap) {
    ie_doc *d = source(doc);
    print_job job;
    SDL_zero(job);
    job.dpi = ie_doc_dpi(d);
    job.title = g.title;
    job.paper = g.paper;
    job.landscape = lying(d);
    job.setup = setup();
    job.hard = g.hard;
    job.copies = g.copies;
    if (g.printers) SDL_strlcpy(g.printer_name, printer_at(g.printer), sizeof g.printer_name);
    job.printer = g.printer_name;
    char note[400] = "There is not enough memory to print this image.";
    print_result res = PRINT_FAILED;
    if (ie_image_alloc(&job.im, ie_doc_width(d), ie_doc_height(d)) && ie_doc_flatten(d, job.im.px)) {
        ie_rgba8_on_white(job.im.px, (size_t)job.im.w * (size_t)job.im.h);
        res = print_run(win, &job, note, sizeof note);
    }
    ie_image_free(&job.im);
    close_window();
    if (res == PRINT_SENT)
        SDL_snprintf(status, cap, "Sent to %s", note);
    else
        SDL_strlcpy(status, res == PRINT_CANCELLED ? "Printing cancelled" : note, cap);
    return res != PRINT_FAILED;
}
