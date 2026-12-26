/* SPDX-License-Identifier: MIT */
/* The recorder, and the public functions that change a document in a way that
 * an action can make again: each does the work by calling the doc_do_ function
 * of the same name, and then notes down what was done. Every change that goes
 * into the history without such a note is listed as one that cannot be
 * repeated, so nothing gets lost without the user hearing of it. */
#include "action_internal.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>

struct ie_recorder {
    ie_doc *d; /* NULL once the document is gone */
    ie_action a;
    int cursor; /* steps that are not undone; below 0 after undoing past the start */
    int start_active;
};

static void heard(ie_undo_event e, const char *label, void *user) {
    ie_recorder *r = (ie_recorder *)user;
    if (e == IE_UNDO_UNDONE) {
        r->cursor--;
        return;
    }
    if (e == IE_UNDO_REDONE) {
        r->cursor++;
        return;
    }
    if (r->cursor < 0) r->cursor = 0;
    while (r->a.count > r->cursor) action_step_clear(&r->a.steps[--r->a.count]);
    action_step *s = action_add(&r->a, label);
    if (!s) return;
    s->after = r->d->list.active;
    r->cursor++;
}

ie_recorder *ie_record_start(ie_doc *d) {
    if (d->recorder) return NULL;
    ie_doc_commit_preview(d, NULL);
    ie_recorder *r = (ie_recorder *)calloc(1, sizeof *r);
    if (!r) return NULL;
    r->d = d;
    r->start_active = d->list.active;
    d->recorder = r;
    ie_undo_set_listener(d->undo, heard, r);
    return r;
}

void doc_record_forget(ie_doc *d) {
    if (!d->recorder) return;
    ie_undo_set_listener(d->undo, NULL, NULL);
    d->recorder->d = NULL;
    d->recorder = NULL;
}

static int live(const ie_recorder *r) { return r->cursor < 0 ? 0 : r->cursor < r->a.count ? r->cursor : r->a.count; }
int ie_record_count(const ie_recorder *r) { return live(r); }
const char *ie_record_title(const ie_recorder *r, int i) { return i >= 0 && i < live(r) ? r->a.steps[i].title : ""; }
bool ie_record_can_replay(const ie_recorder *r, int i) { return i >= 0 && i < live(r) && r->a.steps[i].op; }

ie_action *ie_record_stop(ie_recorder *r, int *left_out) {
    if (r->d) {
        ie_doc_commit_preview(r->d, NULL); /* a slider still held is part of it */
        doc_record_forget(r->d);
    }
    ie_action *a = (ie_action *)calloc(1, sizeof *a);
    int others = 0;
    const int n = live(r);
    if (a) a->steps = (action_step *)calloc((size_t)n + 1, sizeof *a->steps);
    if (a && !a->steps) {
        free(a);
        a = NULL;
    }
    for (int i = 0; i < r->a.count; i++) {
        if (a && i < n && r->a.steps[i].op)
            a->steps[a->count++] = r->a.steps[i];
        else {
            others += i < n;
            action_step_clear(&r->a.steps[i]);
        }
    }
    if (a) a->cap = n + 1;
    free(r->a.steps);
    free(r);
    if (left_out) *left_out = others;
    return a;
}

/* ---- noting down ---- */

typedef struct mark {
    uint64_t commits;
    int layer; /* the one that the change is about */
    bool mask; /* and whether painting went to its mask */
    char name[IE_LAYER_NAME_MAX];
} mark;

/* Before a change: layer i, or the active one when i < 0. */
static mark before(const ie_doc *d, int i) {
    mark m;
    memset(&m, 0, sizeof m);
    m.layer = i < 0 ? d->list.active : i;
    if (!d->recorder) return m;
    m.commits = ie_undo_commits(d->undo);
    if (m.layer >= 0 && m.layer < d->list.count) {
        memcpy(m.name, d->list.items[m.layer].props.name, sizeof m.name);
        m.mask = m.layer == d->list.active && ie_doc_target(d) == IE_TARGET_MASK;
    }
    return m;
}

/* The step that the change just made, if it is waiting to be described. */
static action_step *fresh(ie_doc *d, const mark *m, bool ok) {
    ie_recorder *r = d->recorder;
    if (!ok || !r || ie_undo_commits(d->undo) == m->commits || r->cursor < 1 || r->cursor > r->a.count) return NULL;
    action_step *s = &r->a.steps[r->cursor - 1];
    return s->op ? NULL : s; /* a function called on the way has described it */
}

/* Names the step and says which layer it is about. */
static void name_step(ie_doc *d, const mark *m, action_step *s, const char *op) {
    const ie_recorder *r = d->recorder;
    const int was = r->cursor > 1 ? r->a.steps[r->cursor - 2].after : r->start_active;
    s->after = d->list.active;
    s->op = action_copy(op);
    if (m->layer != was) {
        action_put(&s->args, "layer", "%d", m->layer - was);
        action_put(&s->args, "layer-name", "%s", m->name);
    }
    if (m->mask) action_put(&s->args, "mask", "yes");
}

/* A step with no more than the layer. */
static bool plain(ie_doc *d, const mark *m, bool ok, const char *op) {
    action_step *s = fresh(d, m, ok);
    if (s) name_step(d, m, s, op);
    return ok;
}

static bool with_text(ie_doc *d, const mark *m, bool ok, const char *op, const char *key, const char *value) {
    action_step *s = fresh(d, m, ok);
    if (!s) return ok;
    name_step(d, m, s, op);
    action_put(&s->args, key, "%s", value);
    return ok;
}

static bool with_int(ie_doc *d, const mark *m, bool ok, const char *op, const char *key, int value) {
    action_step *s = fresh(d, m, ok);
    if (!s) return ok;
    name_step(d, m, s, op);
    action_put(&s->args, key, "%d", value);
    return ok;
}

static void put_floats(ie_buf *b, const char *key, const float *v, int n) {
    while (n > 0 && v[n - 1] == 0.0f) n--;
    char line[1200];
    size_t at = 0;
    line[0] = 0;
    for (int i = 0; i < n && at < sizeof line - 24; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, i ? " %.9g" : "%.9g", (double)v[i]);
    action_put(b, key, "%s", line);
}

static void put_adjust(ie_buf *b, const ie_adjust *a) {
    action_put(b, "adjust", "%s", action_adjust_word(a->type));
    put_floats(b, "values", a->v, IE_ADJUST_VALUES);
    if (a->npts > 0) {
        float p[IE_CURVE_MAX * 2];
        for (int i = 0; i < a->npts; i++) p[2 * i] = a->px[i], p[2 * i + 1] = a->py[i];
        action_put(b, "points", "%d", (int)a->npts);
        put_floats(b, "curve", p, a->npts * 2);
    }
}

static void put_effect(ie_buf *b, const char *key, const ie_effect *e, bool off) {
    char line[400];
    size_t at = (size_t)snprintf(line, sizeof line, "%s|%d|", ie_effect_about((ie_effect_type)e->type)->name, off);
    for (int i = 0; i < IE_EFFECT_PARAMS; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, i ? " %.9g" : "%.9g", (double)e->v[i]);
    action_put(b, key, "%s", line);
}

/* What differs between two sets of layer properties. */
static void put_props(ie_buf *b, const ie_layer_props *a, const ie_layer_props *p) {
    if (strcmp(a->name, p->name)) action_put(b, "name", "%s", p->name);
    if (a->opacity != p->opacity) action_put(b, "opacity", "%.9g", (double)p->opacity);
    if (a->visible != p->visible) action_put(b, "visible", "%s", p->visible ? "yes" : "no");
    if (a->blend != p->blend) action_put(b, "blend", "%s", action_blend_word(p->blend));
    if (a->mask_off != p->mask_off) action_put(b, "mask-off", "%s", p->mask_off ? "yes" : "no");
    if (a->pass_through != p->pass_through) action_put(b, "pass-through", "%s", p->pass_through ? "yes" : "no");
    if (a->clip != p->clip) action_put(b, "clip", "%s", p->clip ? "yes" : "no");
    if (memcmp(&a->adjust, &p->adjust, sizeof a->adjust)) put_adjust(b, &p->adjust);
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        const ie_style_item *t = &p->style.item[k];
        if (!memcmp(&a->style.item[k], t, sizeof *t)) continue;
        action_put(b, ie_style_name((ie_style_kind)k),
                   "%d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %d %d", (int)t->on, (int)t->blend,
                   (int)t->where, (double)t->opacity, (double)t->size, (double)t->distance, (double)t->angle,
                   (double)t->spread, (double)t->soften, (double)t->shade_opacity, (int)t->shade_blend, t->rgb[0],
                   t->rgb[1], t->rgb[2], t->shade[0], t->shade[1], t->shade[2]);
    }
    if (memcmp(&a->filters, &p->filters, sizeof a->filters)) {
        const ie_filters *f = &p->filters;
        /* One more at the end is added to whatever the other picture has. */
        const bool added = f->count == a->filters.count + 1 &&
                           !memcmp(f->item, a->filters.item, (size_t)a->filters.count * sizeof f->item[0]);
        if (added)
            put_effect(b, "add-filter", &f->item[f->count - 1].effect, f->item[f->count - 1].off);
        else {
            action_put(b, "filters", "%d", (int)f->count);
            for (int k = 0; k < f->count; k++) {
                char key[24];
                snprintf(key, sizeof key, "filter.%d", k + 1);
                put_effect(b, key, &f->item[k].effect, f->item[k].off);
            }
        }
    }
}

static void note_props(ie_doc *d, const mark *m, bool ok, const ie_layer_props *was) {
    action_step *s = fresh(d, m, ok);
    if (!s || m->layer < 0 || m->layer >= d->list.count) return;
    name_step(d, m, s, "set");
    put_props(&s->args, was, &d->list.items[m->layer].props);
}

/* ---- layers ---- */

bool ie_doc_set_format(ie_doc *d, ie_format fmt) {
    const mark m = before(d, -1);
    return with_int(d, &m, doc_do_set_format(d, fmt), "depth", "bits",
                    fmt == IE_FMT_RGBA32F  ? 32
                    : fmt == IE_FMT_RGBA16 ? 16
                                           : 8);
}

bool ie_doc_set_wrap(ie_doc *d, bool on) {
    const mark m = before(d, -1);
    return with_text(d, &m, doc_do_set_wrap(d, on), "seamless", "on", on ? "yes" : "no");
}

bool ie_doc_add_layer(ie_doc *d, const char *name) {
    const mark m = before(d, -1);
    return with_text(d, &m, doc_do_add_layer(d, name), "new-layer", "name", name);
}

bool ie_doc_delete_layer(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_delete_layer(d, i), "delete-layer");
}

bool ie_doc_duplicate_layer(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_duplicate_layer(d, i), "duplicate-layer");
}

bool ie_doc_move_layer(ie_doc *d, int from, int to) {
    const mark m = before(d, from);
    return with_int(d, &m, doc_do_move_layer(d, from, to), "move-layer", "by", to - from);
}

bool ie_doc_merge_down(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_merge_down(d, i), "merge-down");
}

bool ie_doc_set_props(ie_doc *d, int i, const ie_layer_props *p, const char *label) {
    const mark m = before(d, i);
    ie_layer_props was;
    memset(&was, 0, sizeof was);
    if (d->recorder && i >= 0 && i < d->list.count) was = d->list.items[i].props;
    const bool ok = doc_do_set_props(d, i, p, label);
    note_props(d, &m, ok, &was);
    return ok;
}

void ie_doc_commit_preview(ie_doc *d, const char *label) {
    /* A slider was let go: it changed the properties of one layer. Anything
     * else, such as typing text, cannot be made again. */
    int changed = -1, n = 0;
    ie_layer_props was;
    memset(&was, 0, sizeof was);
    if (d->recorder && d->preview_open && !d->fx && d->preview_before.count == d->list.count)
        for (int i = 0; i < d->list.count; i++) {
            const layer_item *a = &d->preview_before.items[i], *b = &d->list.items[i];
            if (a->px != b->px || a->mask != b->mask) n += 2;
            if (!memcmp(&a->props, &b->props, sizeof a->props)) continue;
            changed = i;
            was = a->props;
            n++;
        }
    const mark m = before(d, changed);
    doc_do_commit_preview(d, label);
    if (n == 1) note_props(d, &m, true, &was);
}

bool ie_doc_add_group(ie_doc *d, const char *name) {
    const mark m = before(d, -1);
    return with_text(d, &m, doc_do_add_group(d, name), "new-group", "name", name);
}

bool ie_doc_group_layer(ie_doc *d, int i, const char *name) {
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_group_layer(d, i, name), "group", "name", name);
}

bool ie_doc_ungroup(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_ungroup(d, i), "ungroup");
}

bool ie_doc_add_adjustment(ie_doc *d, const char *name, const ie_adjust *a) {
    const mark m = before(d, -1);
    const bool ok = doc_do_add_adjustment(d, name, a);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "adjustment");
    action_put(&s->args, "name", "%s", name);
    const ie_adjust clean = ie_adjust_clean(a);
    put_adjust(&s->args, &clean);
    return ok;
}

bool ie_doc_move_layer_step(ie_doc *d, int i, bool up) {
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_move_layer_step(d, i, up), "step-layer", "way", up ? "up" : "down");
}

bool ie_doc_merge_group(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_merge_group(d, i), "merge-group");
}

bool ie_doc_flatten_layers(ie_doc *d) {
    const mark m = before(d, -1);
    return plain(d, &m, doc_do_flatten_layers(d), "flatten");
}

bool ie_doc_rasterize(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_rasterize(d, i), "rasterize");
}

bool ie_doc_set_clip(ie_doc *d, int i, bool on) {
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_set_clip(d, i, on), "clip", "on", on ? "yes" : "no");
}

bool ie_doc_add_mask(ie_doc *d, int i, ie_mask_init init) {
    static const char *const FROM[] = { "show-all", "hide-all", "selection" };
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_add_mask(d, i, init), "add-mask", "from", FROM[init]);
}

bool ie_doc_invert_mask(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_invert_mask(d, i), "invert-mask");
}

bool ie_doc_remove_mask(ie_doc *d, int i, bool apply) {
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_remove_mask(d, i, apply), "remove-mask", "apply", apply ? "yes" : "no");
}

bool ie_doc_apply_filters(ie_doc *d, int i) {
    const mark m = before(d, i);
    return plain(d, &m, doc_do_apply_filters(d, i), "apply-filters");
}

/* ---- geometry ---- */

/* Moving several picked layers at once is not something that an action can make
 * again: it would move the active one only. Such a step stays without a note. */
static bool several(const ie_doc *d) {
    uint8_t moved[IE_DOC_MAX_LAYERS];
    return doc_moving(d, moved) > 1;
}

bool ie_doc_transform(ie_doc *d, const double m6[6], ie_filter f) {
    const mark m = before(d, -1);
    double cx = 0, cy = 0;
    const bool middle = d->recorder && action_middle(d, &cx, &cy);
    const bool many = several(d);
    const bool ok = doc_do_transform(d, m6, f);
    action_step *s = fresh(d, &m, ok);
    if (!s || many) return ok;
    name_step(d, &m, s, "transform");
    /* Where the middle goes, so that turning and scaling stay about the middle
     * in a picture of another size. */
    const double tx = m6[2] + m6[0] * cx + m6[1] * cy - cx, ty = m6[5] + m6[3] * cx + m6[4] * cy - cy;
    action_put(&s->args, "matrix", "%.17g %.17g %.17g %.17g %.17g %.17g", m6[0], m6[1], middle ? tx : m6[2], m6[3],
               m6[4], middle ? ty : m6[5]);
    action_put(&s->args, "about", "%s", middle ? "middle" : "corner");
    action_put(&s->args, "smooth", "%s", f == IE_FILTER_SMOOTH ? "yes" : "no");
    return ok;
}

bool ie_doc_warp(ie_doc *d, const ie_warp *w, ie_filter f) {
    const mark m = before(d, -1);
    double cx = 0, cy = 0;
    const bool middle = d->recorder && action_middle(d, &cx, &cy);
    const bool many = several(d);
    const bool ok = doc_do_warp(d, w, f);
    action_step *s = fresh(d, &m, ok);
    if (!s || many) return ok;
    name_step(d, &m, s, "warp");
    const int n = w->curved ? 16 : 4;
    char line[1200];
    size_t at = 0;
    for (int i = 0; i < n; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, "%.12g %.12g ", w->p[i][0] - cx, w->p[i][1] - cy);
    action_put(&s->args, "box", "%.12g %.12g %.12g %.12g", w->box[0] - cx, w->box[1] - cy, w->box[2] - cx,
               w->box[3] - cy);
    action_put(&s->args, "curved", "%s", w->curved ? "yes" : "no");
    action_put(&s->args, "points", "%s", line);
    action_put(&s->args, "about", "%s", middle ? "middle" : "corner");
    action_put(&s->args, "smooth", "%s", f == IE_FILTER_SMOOTH ? "yes" : "no");
    return ok;
}

bool ie_doc_set_canvas(ie_doc *d, int x, int y, int w, int h, bool cut, const char *label) {
    const mark m = before(d, -1);
    const int was_w = d->w, was_h = d->h;
    const bool ok = doc_do_set_canvas(d, x, y, w, h, cut, label);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    const bool crop = label && !strcmp(label, "Crop");
    name_step(d, &m, s, crop ? "crop" : "canvas-size");
    action_put(&s->args, "x", "%d", x);
    action_put(&s->args, "y", "%d", y);
    action_put(&s->args, "width", "%d", w);
    action_put(&s->args, "height", "%d", h);
    if (crop) {
        action_put(&s->args, "delete-outside", "%s", cut ? "yes" : "no");
    } else { /* which part of the picture stays in place: 0 left or top, 1 right or bottom */
        action_put(&s->args, "anchor-x", "%.9g", w == was_w ? 0.5 : (double)-x / (w - was_w));
        action_put(&s->args, "anchor-y", "%.9g", h == was_h ? 0.5 : (double)-y / (h - was_h));
    }
    return ok;
}

bool ie_doc_scale_image(ie_doc *d, int w, int h, ie_filter f) {
    const mark m = before(d, -1);
    const int was_w = d->w, was_h = d->h;
    const bool ok = doc_do_scale_image(d, w, h, f);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "resize");
    action_put(&s->args, "width", "%d", w);
    action_put(&s->args, "height", "%d", h);
    /* Same shape as before, give or take rounding: keep the other picture's. */
    const double slack = fabs((double)w * was_h - (double)h * was_w);
    action_put(&s->args, "keep-shape", "%s", slack <= (was_w > was_h ? was_w : was_h) ? "yes" : "no");
    action_put(&s->args, "smooth", "%s", f == IE_FILTER_SMOOTH ? "yes" : "no");
    return ok;
}

bool ie_doc_turn_image(ie_doc *d, ie_turn t) {
    static const char *const WAYS[] = { "left", "right", "half", "flip-x", "flip-y" };
    const mark m = before(d, -1);
    return with_text(d, &m, doc_do_turn_image(d, t), "turn-image", "way", WAYS[t]);
}

/* ---- selection ---- */

static const char *const OPS[] = { "replace", "add", "subtract", "intersect" };

bool ie_doc_select_polygon(ie_doc *d, const double *xy, int n, ie_sel_op op) {
    const mark m = before(d, -1);
    const bool ok = doc_do_select_polygon(d, xy, n, op);
    action_step *s = fresh(d, &m, ok);
    if (!s || n > 2000) return ok; /* too long a path to write down */
    ie_buf line = { 0 };
    for (int i = 0; i < n * 2; i++) {
        char one[32];
        const int len = snprintf(one, sizeof one, i ? " %.9g" : "%.9g", xy[i]);
        ie_buf_append(&line, one, (size_t)len);
    }
    ie_buf_append(&line, "", 1);
    if (!line.failed) {
        name_step(d, &m, s, "select-shape");
        action_put(&s->args, "points", "%s", (const char *)line.data);
        action_put(&s->args, "how", "%s", OPS[op]);
    }
    ie_buf_free(&line);
    return ok;
}

bool ie_doc_select_ellipse(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op) {
    const mark m = before(d, -1);
    const bool ok = doc_do_select_ellipse(d, x0, y0, x1, y1, op);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "select-ellipse");
    action_put(&s->args, "box", "%.9g %.9g %.9g %.9g", x0, y0, x1, y1);
    action_put(&s->args, "how", "%s", OPS[op]);
    return ok;
}

bool ie_doc_select_similar(ie_doc *d, int x, int y, int tolerance, bool connected, bool whole_picture, ie_sel_op op) {
    const mark m = before(d, -1);
    const bool ok = doc_do_select_similar(d, x, y, tolerance, connected, whole_picture, op);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "select-similar");
    action_put(&s->args, "x", "%d", x);
    action_put(&s->args, "y", "%d", y);
    action_put(&s->args, "tolerance", "%d", tolerance);
    action_put(&s->args, "connected", "%s", connected ? "yes" : "no");
    action_put(&s->args, "whole-picture", "%s", whole_picture ? "yes" : "no");
    action_put(&s->args, "how", "%s", OPS[op]);
    return ok;
}

bool ie_doc_select_layer(ie_doc *d, int i, ie_sel_op op) {
    const mark m = before(d, i);
    return with_text(d, &m, doc_do_select_layer(d, i, op), "select-layer", "how", OPS[op]);
}

bool ie_doc_select_all(ie_doc *d) {
    const mark m = before(d, -1);
    return plain(d, &m, doc_do_select_all(d), "select-all");
}

bool ie_doc_select_none(ie_doc *d) {
    const mark m = before(d, -1);
    return plain(d, &m, doc_do_select_none(d), "select-none");
}

bool ie_doc_select_invert(ie_doc *d) {
    const mark m = before(d, -1);
    return plain(d, &m, doc_do_select_invert(d), "select-invert");
}

bool ie_doc_select_grow(ie_doc *d, int px) {
    const mark m = before(d, -1);
    return with_int(d, &m, doc_do_select_grow(d, px), "select-grow", "pixels", px);
}

bool ie_doc_select_feather(ie_doc *d, float radius) {
    const mark m = before(d, -1);
    const bool ok = doc_do_select_feather(d, radius);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "select-feather");
    action_put(&s->args, "radius", "%.9g", (double)radius);
    return ok;
}

bool ie_doc_clear_selected(ie_doc *d) {
    const mark m = before(d, -1);
    return plain(d, &m, doc_do_clear_selected(d), "clear");
}

bool ie_doc_layer_from_selected(ie_doc *d, bool cut) {
    const mark m = before(d, -1);
    return with_text(d, &m, doc_do_layer_from_selected(d, cut), "layer-from-selection", "cut", cut ? "yes" : "no");
}

/* ---- painting and filters ---- */

bool ie_doc_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance) {
    const mark m = before(d, -1);
    const bool ok = doc_do_fill(d, x, y, rgba, tolerance);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "fill");
    action_put(&s->args, "x", "%d", x);
    action_put(&s->args, "y", "%d", y);
    action_put(&s->args, "colour", "%d %d %d %d", rgba[0], rgba[1], rgba[2], rgba[3]);
    action_put(&s->args, "tolerance", "%d", tolerance);
    return ok;
}

bool ie_doc_gradient(ie_doc *d, const ie_gradient *g) {
    static const char *const SHAPES[] = { "linear", "radial", "mirror" };
    const mark m = before(d, -1);
    const bool ok = doc_do_gradient(d, g);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "gradient");
    action_put(&s->args, "shape", "%s", SHAPES[g->shape]);
    action_put(&s->args, "line", "%.9g %.9g %.9g %.9g", g->x0, g->y0, g->x1, g->y1);
    action_put(&s->args, "from", "%d %d %d %d", g->from[0], g->from[1], g->from[2], g->from[3]);
    action_put(&s->args, "to", "%d %d %d %d", g->to[0], g->to[1], g->to[2], g->to[3]);
    action_put(&s->args, "opacity", "%.9g", (double)g->opacity);
    return ok;
}

bool ie_fx_apply(ie_fx *session) {
    ie_doc *d;
    ie_effect e;
    if (!doc_fx_about(session, &d, &e)) return doc_do_fx_apply(session);
    const mark m = before(d, -1);
    const bool ok = doc_do_fx_apply(session);
    action_step *s = fresh(d, &m, ok);
    if (!s) return ok;
    name_step(d, &m, s, "filter");
    put_effect(&s->args, "filter", &e, false);
    return ok;
}

/* ---- colour profiles ---- */

/* The built-in profile that this is, or -1: a file cannot hold others. */
static int builtin(const ie_profile *p) {
    if (!p) return IE_PROFILE_SRGB;
    for (int i = 1; i < IE_PROFILE_ID_COUNT; i++) {
        ie_profile *q = ie_profile_builtin((ie_profile_id)i);
        const bool same = q && ie_profile_same(p, q);
        ie_profile_unref(q);
        if (same) return i;
    }
    return -1;
}

static bool note_profile(ie_doc *d, const mark *m, bool ok, const ie_profile *p, const char *op, int intent,
                         bool black) {
    action_step *s = fresh(d, m, ok);
    const int id = s ? builtin(p) : -1;
    if (id < 0) return ok;
    name_step(d, m, s, op);
    action_put(&s->args, "profile", "%s", action_profile_word(id));
    if (intent >= 0) {
        action_put(&s->args, "intent", "%d", intent);
        action_put(&s->args, "black-point", "%s", black ? "yes" : "no");
    }
    return ok;
}

bool ie_doc_assign_profile(ie_doc *d, const ie_profile *p) {
    const mark m = before(d, -1);
    return note_profile(d, &m, doc_do_assign_profile(d, p), p, "assign-profile", -1, false);
}

bool ie_doc_convert_profile(ie_doc *d, const ie_profile *p, ie_intent intent, bool black_point) {
    const mark m = before(d, -1);
    return note_profile(d, &m, doc_do_convert_profile(d, p, intent, black_point), p, "convert-profile", (int)intent,
                        black_point);
}
