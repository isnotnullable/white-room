/* SPDX-License-Identifier: MIT */
#include "effects_ui.h"
#include "effect_job.h"
#include "theme.h"

#include "imgui.h"

static struct {
    ie_fx *fx;
    ie_doc *doc;
    effect_job *job;
    int pieces, shown; /* of the running job */
    bool dirty;        /* the settings changed since it started */
    bool accept, quiet, compare, failed;
    ie_effect e;
    ie_effect kept[IE_EFFECT_COUNT]; /* the settings used last */
    bool have[IE_EFFECT_COUNT];
    int last; /* type + 1 */
    SDL_FRect rect;
    Uint32 wake;
} g;

static const ie_effect_info *about(void) { return ie_effect_about((ie_effect_type)g.e.type); }
static void begin_work(double x, double y);
static void say(EdHost *h, const char *text) { SDL_strlcpy(h->status, text, h->status_cap); }

int fx_ui_last(void) { return g.last - 1; }
bool fx_ui_is_open(void) { return g.fx != NULL; }

bool fx_ui_menu(int *type, bool *again) {
    static const char *const GROUPS[IE_EFFECTS_GROUPS] = { "Blur", "Sharpen", "Noise", "Distort" };
    bool picked = false;
    *again = false;
    if (!ImGui::BeginMenu("Filters")) return false;
    char label[96] = "Repeat last";
    if (g.last) SDL_snprintf(label, sizeof label, "Repeat %s", ie_effect_about((ie_effect_type)fx_ui_last())->name);
    if (ImGui::MenuItem(label, KEY_CTRL "+F", false, g.last > 0)) {
        *type = fx_ui_last();
        *again = picked = true;
    }
    ImGui::SetItemTooltip("With the same settings, at once");
    ImGui::Separator();
    for (int k = 0; k < IE_EFFECTS_GROUPS; k++) {
        if (!ImGui::BeginMenu(GROUPS[k])) continue;
        for (int i = 0; i < IE_EFFECT_COUNT; i++) {
            const ie_effect_info *in = ie_effect_about((ie_effect_type)i);
            if (in->group != k) continue;
            SDL_snprintf(label, sizeof label, "%s...", in->name);
            if (ImGui::MenuItem(label)) {
                *type = i;
                picked = true;
            }
            ImGui::SetItemTooltip("%s", in->about);
        }
        ImGui::EndMenu();
    }
    ImGui::EndMenu();
    return picked;
}

/* ---- the session ---- */

static void close_all(void) {
    effect_job_free(g.job);
    g.job = NULL;
    if (ie_fx_live(g.fx)) ie_doc_hold(g.doc, -1);
    ie_fx_cancel(g.fx);
    g.fx = NULL;
    g.doc = NULL;
}

void fx_ui_open(EdHost *h, int type, bool again, double x, double y) {
    if (g.fx) fx_ui_settle(h);
    if (const char *why = ed_paint_problem(h->doc)) {
        say(h, why);
        return;
    }
    /* Positions stay valid while the view of an infinite canvas moves. */
    const bool endless = ie_doc_mode(h->doc) == IE_CANVAS_INFINITE;
    if (endless) ie_doc_hold(h->doc, ie_doc_frame(h->doc));
    g.fx = ie_fx_begin(h->doc);
    if (!g.fx) {
        if (endless) ie_doc_hold(h->doc, -1);
        say(h, endless ? "The area is too large for a filter at this zoom. Zoom out and try again."
                       : "The filter failed: out of memory.");
        return;
    }
    if (!g.wake) g.wake = SDL_RegisterEvents(1);
    g.doc = h->doc;
    g.e = g.have[type] ? g.kept[type] : ie_effect_default((ie_effect_type)type);
    g.dirty = true;
    g.accept = g.quiet = again;
    g.compare = g.failed = false;
    g.pieces = g.shown = 0;
    if (again) say(h, "Working...");
    begin_work(x, y);
}

static void show_finished(void) {
    for (int i; g.job && !g.dirty && (i = effect_job_take(g.job)) >= 0;) {
        if (ie_fx_show(g.fx, i))
            g.shown++;
        else
            g.failed = true;
    }
    if (g.job && effect_job_failed(g.job)) g.failed = true;
}

/* Threads that still work on older settings finish their piece first. */
static void begin_work(double x, double y) {
    if (!g.dirty || g.failed) return;
    if (g.job) {
        effect_job_stop(g.job);
        if (!effect_job_ended(g.job)) return;
        effect_job_free(g.job);
        g.job = NULL;
    }
    g.dirty = false;
    g.shown = 0;
    if (!ie_fx_start(g.fx, &g.e, x, y) || !(g.job = effect_job_start(g.fx, g.wake))) g.failed = true;
    g.pieces = ie_fx_pieces(g.fx);
}

static bool finished(void) { return !g.dirty && !g.failed && g.job && g.shown == g.pieces && effect_job_ended(g.job); }

static void apply_now(EdHost *h) {
    effect_job_free(g.job);
    g.job = NULL;
    g.kept[g.e.type] = g.e;
    g.have[g.e.type] = true;
    g.last = g.e.type + 1;
    const bool ok = ie_fx_apply(g.fx);
    ie_doc_hold(g.doc, -1);
    g.fx = NULL;
    g.doc = NULL;
    if (!ok)
        say(h, "The filter failed: out of memory.");
    else
        SDL_snprintf(h->status, h->status_cap, "%s applied", about()->name);
}

static void give_up(EdHost *h) {
    close_all();
    say(h, "The filter failed: out of memory.");
}

void fx_ui_accept(void) {
    if (g.fx) g.accept = true;
}

void fx_ui_settle(EdHost *h) {
    if (!g.fx) return;
    if (!ie_fx_live(g.fx)) {
        close_all();
        return;
    }
    if (g.dirty && g.job) {
        effect_job_free(g.job);
        g.job = NULL;
    }
    begin_work(0, 0);
    if (g.job) effect_job_wait(g.job);
    show_finished();
    if (finished())
        apply_now(h);
    else
        give_up(h);
}

bool fx_ui_abort(void) {
    if (!g.fx) return false;
    g.kept[g.e.type] = g.e; /* found again when it is opened next */
    g.have[g.e.type] = true;
    close_all();
    return true;
}

/* ---- the centre ---- */

static int centre_at(void) {
    for (int i = 0; g.fx && i < IE_EFFECT_PARAMS; i++)
        if (about()->param[i].kind == IE_PARAM_CENTRE) return i;
    return -1;
}

bool fx_ui_centre(double *x, double *y) {
    const int i = centre_at();
    if (i < 0 || g.quiet) return false;
    double x0, y0, x1, y1;
    ie_fx_area(g.fx, &x0, &y0, &x1, &y1);
    *x = x0 + (x1 - x0) * (double)g.e.v[i] / 100;
    *y = y0 + (y1 - y0) * (double)g.e.v[i + 1] / 100;
    return true;
}

void fx_ui_set_centre(double x, double y) {
    const int i = centre_at();
    if (i < 0 || g.accept) return;
    double x0, y0, x1, y1;
    ie_fx_area(g.fx, &x0, &y0, &x1, &y1);
    const double u = SDL_clamp((x - x0) / (x1 - x0) * 100, 0.0, 100.0),
                 v = SDL_clamp((y - y0) / (y1 - y0) * 100, 0.0, 100.0);
    if ((float)u == g.e.v[i] && (float)v == g.e.v[i + 1]) return;
    g.e.v[i] = (float)u;
    g.e.v[i + 1] = (float)v;
    g.dirty = true;
}

/* ---- the window ---- */

static bool settings(void) {
    bool changed = false;
    for (int i = 0; i < IE_EFFECT_PARAMS; i++) {
        const ie_effect_param *p = &about()->param[i];
        float *v = &g.e.v[i];
        ImGui::PushID(i);
        switch (p->kind) {
        case IE_PARAM_SLIDER:
            changed |= ImGui::SliderFloat(p->name, v, p->min, p->max, p->format, ImGuiSliderFlags_AlwaysClamp);
            break;
        case IE_PARAM_LOG:
            changed |= ImGui::SliderFloat(p->name, v, p->min, p->max, p->format,
                                          ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            break;
        case IE_PARAM_WHOLE: {
            const ImGuiSliderFlags log = p->max > 100 ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
            if (ImGui::SliderFloat(p->name, v, p->min, p->max, p->format, log | ImGuiSliderFlags_AlwaysClamp)) {
                *v = SDL_roundf(*v);
                changed = true;
            }
            break;
        }
        case IE_PARAM_CHECK: {
            bool on = *v > 0;
            if (ImGui::Checkbox(p->name, &on)) {
                *v = on ? 1.0f : 0.0f;
                changed = true;
            }
            break;
        }
        case IE_PARAM_CHOICE: {
            int k = (int)*v;
            if (ImGui::Combo(p->name, &k, p->choices)) {
                *v = (float)k;
                changed = true;
            }
            break;
        }
        case IE_PARAM_CENTRE:
            changed |= ImGui::SliderFloat(p->name, v, p->min, p->max, p->format, ImGuiSliderFlags_AlwaysClamp);
            break;
        case IE_PARAM_NONE: break;
        }
        ImGui::PopID();
    }
    return changed;
}

bool fx_ui_covers(float x, float y) {
    return g.fx && !g.quiet && x >= g.rect.x && y >= g.rect.y && x < g.rect.x + g.rect.w && y < g.rect.y + g.rect.h;
}

static void window(EdHost *h) {
    const float em = ImGui::GetFontSize();
    char title[96];
    SDL_snprintf(title, sizeof title, "%s###filter", about()->name);
    ImGui::SetNextWindowPos(ImVec2(h->area.x + h->area.w - em, h->area.y + em), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(SDL_min(em * 24.0f, h->area.w - em), 0));
    bool keep = true;
    if (ImGui::Begin(title, &keep,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s", about()->about);
        ImGui::BeginDisabled(g.accept);
        ImGui::PushItemWidth(em * 12.0f);
        if (settings()) g.dirty = true;
        ImGui::PopItemWidth();
        if (centre_at() >= 0) ImGui::TextDisabled("Click the picture to move the centre.");
        if (ie_doc_mode(g.doc) == IE_CANVAS_INFINITE)
            ImGui::TextWrapped("On an infinite canvas this changes %s, as detailed as you see it now.",
                               ie_doc_has_selection(g.doc) ? "the selection" : "what is in view");
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        bool preview = !g.compare;
        if (ImGui::Checkbox("Show the result", &preview)) {
            g.compare = !preview;
            ie_fx_compare(g.fx, g.compare);
        }
        ImGui::SetItemTooltip("Switch off to compare with the picture before");
        ImGui::SameLine(right - ImGui::CalcTextSize("Defaults").x - ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button("Defaults")) {
            g.e = ie_effect_default((ie_effect_type)g.e.type);
            g.dirty = true;
        }
        ImGui::EndDisabled();
        /* Always there, so that the window keeps its size. */
        const float part = finished() ? 1.0f : g.dirty || !g.pieces ? 0.0f : (float)g.shown / (float)g.pieces;
        ImGui::ProgressBar(part, ImVec2(-1, em * 0.4f), "");
        ImGui::BeginDisabled(g.accept);
        if (theme_primary(g.accept ? "Working..." : "Apply", ImVec2(em * 7.0f, 0))) g.accept = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(em * 7.0f, 0))) keep = false;
    }
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    g.rect = SDL_FRect{ at.x, at.y, size.x, size.y };
    ImGui::End();
    if (!keep) fx_ui_abort();
}

void fx_ui_frame(EdHost *h, double x, double y) {
    if (!g.fx) return;
    if (!ie_fx_live(g.fx)) {
        close_all();
        return;
    } /* another edit ended it */
    show_finished();
    begin_work(x, y);
    if (g.failed) {
        give_up(h);
        return;
    }
    if (g.accept && finished()) {
        apply_now(h);
        return;
    }
    if (!g.quiet) window(h);
}
