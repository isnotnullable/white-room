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
    /* Keeping the filter editable: it is in the layer's list, as a preview of
     * the layer's properties, and the pixels are not touched. */
    EdHost *host;
    bool live, editing, forever; /* forever: the user wants filters applied for good */
    int layer, index;
    ie_layer_props before;
} g;

static const ie_effect_info *about(void) { return ie_effect_about((ie_effect_type)g.e.type); }
static void begin_work(double x, double y);
static void live_show(void);
static void say(EdHost *h, const char *text) { SDL_strlcpy(h->status, text, h->status_cap); }

int fx_ui_last(void) { return g.last - 1; }
bool fx_ui_is_open(void) { return g.fx != NULL || g.live; }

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

/* ---- keeping it editable ---- */

/* Whether a filter can be added to the active layer's list. Not with a selection:
 * the list filters the whole layer. */
static bool can_keep(const ie_doc *d) {
    const int a = ie_doc_active(d);
    const ie_layer_props *p = ie_doc_layer(d, a);
    return p && p->visible && ie_doc_can_filter(d, a) && !ie_doc_has_selection(d) &&
           p->filters.count < IE_LAYER_FILTERS &&
           (ie_doc_layer_kind(d, a) == IE_LAYER_TEXT || ie_doc_layer_kind(d, a) == IE_LAYER_SHAPE ||
            ie_doc_target(d) == IE_TARGET_PIXELS);
}

/* The document of the open filter, unless it has been closed or left. */
static ie_doc *live_doc(void) { return g.live && g.host->doc == g.doc ? g.doc : NULL; }

/* Put the settings as they are into the layer. */
static void live_show(void) {
    ie_doc *d = live_doc();
    if (!d || !g.dirty) return;
    g.dirty = false;
    ie_layer_props p = *ie_doc_layer(d, g.layer);
    p.filters.item[g.index].effect = g.e;
    p.filters.item[g.index].off = g.compare ? 1 : g.editing ? g.before.filters.item[g.index].off : 0;
    if (!ie_doc_preview_props(d, g.layer, &p)) g.failed = true;
}

static void remember(void) {
    g.kept[g.e.type] = g.e;
    g.have[g.e.type] = true;
    g.last = g.e.type + 1;
}

static void live_close(bool keep) {
    ie_doc *d = live_doc();
    if (d) {
        if (!keep) {
            ie_doc_preview_props(d, g.layer, &g.before);
        } else {
            g.accept = true;
            g.compare = false; /* what was only hidden to compare comes back */
            g.dirty = true;
            live_show();
        }
        ie_doc_commit_preview(d, g.editing ? "Edit filter" : about()->name);
    }
    remember();
    g.live = false;
}

static void live_begin(EdHost *h, int layer, int index, bool editing) {
    g.host = h;
    g.doc = h->doc;
    g.live = true;
    g.editing = editing;
    g.layer = layer;
    g.index = index;
    g.before = *ie_doc_layer(g.doc, layer);
    g.accept = g.quiet = g.compare = g.failed = false;
}

/* A new filter at the top of the active layer's list. */
static void live_add(EdHost *h) {
    const int a = ie_doc_active(h->doc);
    ie_doc_commit_preview(h->doc, NULL);
    const int index = ie_doc_layer(h->doc, a)->filters.count;
    live_begin(h, a, index, false);
    ie_layer_props p = g.before;
    p.filters.item[index].effect = g.e;
    p.filters.count++;
    g.dirty = false;
    if (!ie_doc_preview_props(g.doc, a, &p)) g.failed = true;
}

void fx_ui_edit(EdHost *h, int layer, int index) {
    if (fx_ui_is_open()) fx_ui_settle(h);
    ie_doc_commit_preview(h->doc, NULL);
    const ie_layer_props *p = ie_doc_layer(h->doc, layer);
    if (!p || !ie_doc_can_filter(h->doc, layer) || index < 0 || index >= p->filters.count) return;
    g.e = p->filters.item[index].effect;
    g.dirty = false;
    ie_doc_set_active(h->doc, layer);
    live_begin(h, layer, index, true);
}

/* ---- the session ---- */

static void close_all(void) {
    if (g.live) live_close(false);
    if (!g.fx) return;
    effect_job_free(g.job);
    g.job = NULL;
    if (ie_fx_live(g.fx)) ie_doc_hold(g.doc, -1);
    ie_fx_cancel(g.fx);
    g.fx = NULL;
    g.doc = NULL;
}

/* A session that changes the pixels for good. */
static bool fx_begin(EdHost *h) {
    if (const char *why = ed_paint_problem(h->doc)) {
        say(h, why);
        return false;
    }
    /* Positions stay valid while the view of an infinite canvas moves. */
    const bool endless = ie_doc_mode(h->doc) == IE_CANVAS_INFINITE;
    if (endless) ie_doc_hold(h->doc, ie_doc_frame(h->doc));
    g.fx = ie_fx_begin(h->doc);
    if (!g.fx) {
        if (endless) ie_doc_hold(h->doc, -1);
        say(h, endless ? "The area is too large for a filter at this zoom. Zoom out and try again."
                       : "The filter failed: out of memory.");
        return false;
    }
    if (!g.wake) g.wake = SDL_RegisterEvents(1);
    g.host = h;
    g.doc = h->doc;
    g.dirty = true;
    g.compare = g.failed = false;
    g.pieces = g.shown = 0;
    return true;
}

void fx_ui_open(EdHost *h, int type, bool again, double x, double y) {
    if (fx_ui_is_open()) fx_ui_settle(h);
    g.e = g.have[type] ? g.kept[type] : ie_effect_default((ie_effect_type)type);
    if (!g.forever && can_keep(h->doc)) {
        live_add(h);
        if (again || g.failed) {
            const bool ok = !g.failed;
            live_close(ok);
            if (ok)
                SDL_snprintf(h->status, h->status_cap, "%s added to the layer", about()->name);
            else
                say(h, "The filter failed: out of memory.");
        }
        return;
    }
    if (!fx_begin(h)) return;
    g.accept = g.quiet = again;
    if (again) say(h, "Working...");
    begin_work(x, y);
}

/* The "Keep editable" box was clicked while a filter is open. */
static void change_keep(EdHost *h) {
    close_all();
    if (!g.forever && can_keep(h->doc))
        live_add(h);
    else if (fx_begin(h))
        g.accept = g.quiet = false;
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
    if (fx_ui_is_open()) g.accept = true;
}

void fx_ui_settle(EdHost *h) {
    if (g.live) live_close(true);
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
    if (g.live) {
        live_close(false);
        return true;
    }
    if (!g.fx) return false;
    g.kept[g.e.type] = g.e; /* found again when it is opened next */
    g.have[g.e.type] = true;
    close_all();
    return true;
}

/* ---- the centre ---- */

static void centre_area(double *x0, double *y0, double *x1, double *y1) {
    if (g.fx) {
        ie_fx_area(g.fx, x0, y0, x1, y1);
        return;
    }
    *x0 = *y0 = 0;
    *x1 = ie_doc_width(g.doc);
    *y1 = ie_doc_height(g.doc);
}

static int centre_at(void) {
    for (int i = 0; fx_ui_is_open() && i < IE_EFFECT_PARAMS; i++)
        if (about()->param[i].kind == IE_PARAM_CENTRE) return i;
    return -1;
}

bool fx_ui_centre(double *x, double *y) {
    const int i = centre_at();
    if (i < 0 || g.quiet) return false;
    double x0, y0, x1, y1;
    centre_area(&x0, &y0, &x1, &y1);
    *x = x0 + (x1 - x0) * (double)g.e.v[i] / 100;
    *y = y0 + (y1 - y0) * (double)g.e.v[i + 1] / 100;
    return true;
}

void fx_ui_set_centre(double x, double y) {
    const int i = centre_at();
    if (i < 0 || g.accept) return;
    double x0, y0, x1, y1;
    centre_area(&x0, &y0, &x1, &y1);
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
    return fx_ui_is_open() && !g.quiet && x >= g.rect.x && y >= g.rect.y && x < g.rect.x + g.rect.w &&
           y < g.rect.y + g.rect.h;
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
        bool recheck = false;
        if (!g.editing || !g.live) {
            bool keep_it = g.live;
            ImGui::BeginDisabled(!g.live && !can_keep(g.doc) && !g.forever);
            if (ImGui::Checkbox("Keep editable", &keep_it)) {
                g.forever = !keep_it;
                recheck = true;
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", ie_doc_has_selection(g.doc)
                                            ? "Not with a selection: a kept filter works on the whole layer"
                                            : "The filter stays in the layer list, where it can be changed, "
                                              "moved, hidden or removed");
        }
        if (ie_doc_mode(g.doc) == IE_CANVAS_INFINITE)
            ImGui::TextWrapped("On an infinite canvas this changes %s, as detailed as you see it now.",
                               ie_doc_has_selection(g.doc) ? "the selection" : "what is in view");
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        bool preview = !g.compare;
        if (ImGui::Checkbox("Show the result", &preview)) {
            g.compare = !preview;
            if (g.live)
                g.dirty = true;
            else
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
        const float part = g.live || finished() ? 1.0f : g.dirty || !g.pieces ? 0.0f : (float)g.shown / (float)g.pieces;
        ImGui::ProgressBar(part, ImVec2(-1, em * 0.4f), "");
        ImGui::BeginDisabled(g.accept);
        if (theme_primary(g.accept ? "Working..." : "Apply", ImVec2(em * 7.0f, 0))) g.accept = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(em * 7.0f, 0))) keep = false;
        if (recheck && keep) {
            const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
            g.rect = SDL_FRect{ at.x, at.y, size.x, size.y };
            ImGui::End();
            change_keep(h);
            return;
        }
    }
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    g.rect = SDL_FRect{ at.x, at.y, size.x, size.y };
    ImGui::End();
    if (!keep) fx_ui_abort();
}

static void live_frame(EdHost *h) {
    /* Another edit, such as an undo, keeps what is there and ends the window. */
    ie_doc *d = live_doc();
    const bool gone = !d || g.layer >= ie_doc_layer_count(d) || ie_doc_active(d) != g.layer ||
                      g.index >= ie_doc_layer(d, g.layer)->filters.count || (!g.editing && !ie_doc_previewing(d));
    if (gone) {
        g.live = false;
        return;
    }
    live_show();
    if (g.failed) {
        live_close(false);
        say(h, "The filter failed: out of memory.");
        return;
    }
    if (!g.accept) window(h);
    if (g.live && g.accept) live_close(true);
}

void fx_ui_frame(EdHost *h, double x, double y) {
    if (g.live) live_frame(h);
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

void fx_ui_rows(EdHost *h, int layer) {
    ie_doc *d = h->doc;
    const ie_layer_props *at = ie_doc_layer(d, layer);
    if (!at || !at->filters.count || !ie_doc_can_filter(d, layer)) return;
    ie_layer_props p = *at;
    const char *label = NULL;
    int edit = -1;
    bool apply = false;
    ImGui::Indent(ImGui::GetFontSize() * 1.6f);
    /* As the layers are listed: what is applied last is on top. */
    for (int k = p.filters.count - 1; k >= 0 && !label; k--) {
        ImGui::PushID(1000 + k);
        ie_layer_filter *f = &p.filters.item[k];
        bool on = !f->off;
        if (ImGui::Checkbox("##on", &on)) {
            f->off = !on;
            label = on ? "Show filter" : "Hide filter";
        }
        ImGui::SetItemTooltip("Show or hide this filter");
        ImGui::SameLine();
        const float tool = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
        const float wide = ImGui::GetContentRegionAvail().x - (tool + gap) * 3.0f;
        const bool open = g.live && g.doc == d && g.layer == layer && g.index == k;
        ImGui::AlignTextToFramePadding();
        if (ImGui::Selectable(ie_effect_about((ie_effect_type)f->effect.type)->name, open, 0,
                              ImVec2(SDL_max(wide, tool), 0)))
            edit = k;
        ImGui::SetItemTooltip("Click to change its settings. Right click for more.");
        if (ImGui::BeginPopupContextItem("filter")) {
            if (ImGui::MenuItem("Settings...")) edit = k;
            if (ImGui::MenuItem("Apply all filters for good")) apply = true;
            if (ImGui::MenuItem("Remove all filters")) {
                p.filters.count = 0;
                label = "Remove filters";
            }
            ImGui::EndPopup();
        }
        for (int way = 1; way >= -1 && !label; way -= 2) {
            ImGui::SameLine();
            ImGui::BeginDisabled(k + way < 0 || k + way >= p.filters.count);
            if (ImGui::ArrowButton(way > 0 ? "up" : "down", way > 0 ? ImGuiDir_Up : ImGuiDir_Down)) {
                const ie_layer_filter other = p.filters.item[k + way];
                p.filters.item[k + way] = *f;
                *f = other;
                label = "Move filter";
            }
            ImGui::SetItemTooltip(way > 0 ? "Apply it later" : "Apply it earlier");
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        if (ImGui::Button("x", ImVec2(tool, 0)) && !label) {
            for (int j = k; j + 1 < p.filters.count; j++) p.filters.item[j] = p.filters.item[j + 1];
            p.filters.count--;
            label = "Remove filter";
        }
        ImGui::SetItemTooltip("Remove this filter");
        ImGui::PopID();
    }
    ImGui::Unindent(ImGui::GetFontSize() * 1.6f);
    if (label) {
        if (g.live) live_close(true);
        ie_doc_set_props(d, layer, &p, label);
    } else if (apply) {
        if (fx_ui_is_open()) fx_ui_settle(h);
        if (!ie_doc_apply_filters(d, layer)) say(h, "The filters could not be applied: out of memory.");
    } else if (edit >= 0)
        fx_ui_edit(h, layer, edit);
}
