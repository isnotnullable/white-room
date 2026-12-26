/* SPDX-License-Identifier: MIT */
/* Recorded actions: the list, its text form, making the steps again, and the
 * names of the files of a batch. */
#include "action_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static const char *const BLENDS[] = {
    "normal",       "multiply",     "screen",         "overlay",     "darken",    "lighten",       "colour-dodge",
    "colour-burn",  "hard-light",   "soft-light",     "difference",  "exclusion", "hue",           "saturation",
    "colour",       "luminosity",   "dissolve",       "linear-burn", "add",       "darker-colour", "lighter-colour",
    "vivid-light",  "linear-light", "pin-light",      "hard-mix",    "subtract",  "divide",        "soft-darken",
    "soft-lighten", "exposure",     "local-contrast", "shade",       "tint",      "tone",
};
static const char *const ADJUSTS[] = { "brightness", "levels",  "curves",    "hue",      "invert", "threshold",
                                       "posterize",  "balance", "vibrance",  "exposure", "white",  "mono",
                                       "filter",     "mixer",   "selective", "gradient" };
static const char *const PROFILES[] = { "srgb",     "display-p3",  "adobe-rgb", "rec2020",
                                        "prophoto", "cmyk-europe", "cmyk-us",   "lab" };
_Static_assert(sizeof BLENDS / sizeof *BLENDS == IE_BLEND_COUNT, "every blend mode has a word");
_Static_assert(sizeof ADJUSTS / sizeof *ADJUSTS == IE_ADJUST_COUNT, "every adjustment has a word");
_Static_assert(sizeof PROFILES / sizeof *PROFILES == IE_PROFILE_ID_COUNT, "every profile has a word");

const char *action_blend_word(int b) { return BLENDS[b >= 0 && b < IE_BLEND_COUNT ? b : 0]; }
const char *action_adjust_word(int t) { return ADJUSTS[t >= 0 && t < IE_ADJUST_COUNT ? t : 0]; }
const char *action_profile_word(int i) { return PROFILES[i >= 0 && i < IE_PROFILE_ID_COUNT ? i : 0]; }

static int word_at(const char *const *words, int n, const char *w) {
    for (int i = 0; w && i < n; i++)
        if (!strcmp(words[i], w)) return i;
    return -1;
}

/* ---- the list ---- */

char *action_copy(const char *s) {
    const size_t n = strlen(s) + 1;
    char *c = (char *)malloc(n);
    if (c) memcpy(c, s, n);
    return c;
}

action_step *action_add(ie_action *a, const char *title) {
    if (a->count >= IE_ACTION_MAX_STEPS) return NULL;
    if (a->count == a->cap) {
        const int cap = a->cap ? a->cap * 2 : 16;
        action_step *s = (action_step *)realloc(a->steps, (size_t)cap * sizeof *s);
        if (!s) return NULL;
        a->steps = s;
        a->cap = cap;
    }
    action_step *s = &a->steps[a->count];
    memset(s, 0, sizeof *s);
    s->title = action_copy(title && title[0] ? title : "Change");
    if (!s->title) return NULL;
    a->count++;
    return s;
}

void action_step_clear(action_step *s) {
    free(s->op);
    free(s->title);
    ie_buf_free(&s->args);
    memset(s, 0, sizeof *s);
}

void ie_action_free(ie_action *a) {
    for (int i = 0; a && i < a->count; i++) action_step_clear(&a->steps[i]);
    if (a) free(a->steps);
    free(a);
}

int ie_action_count(const ie_action *a) { return a ? a->count : 0; }
const char *ie_action_title(const ie_action *a, int i) { return a && i >= 0 && i < a->count ? a->steps[i].title : ""; }

void ie_action_remove(ie_action *a, int i) {
    if (i < 0 || i >= a->count) return;
    action_step_clear(&a->steps[i]);
    memmove(a->steps + i, a->steps + i + 1, (size_t)(a->count - i - 1) * sizeof *a->steps);
    a->count--;
}

/* "key = value" on a line of its own; line breaks in a value become spaces. */
void action_put(ie_buf *b, const char *key, const char *fmt, ...) {
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    const int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *v = n < 0 ? NULL : (char *)malloc((size_t)n + 1);
    if (v) vsnprintf(v, (size_t)n + 1, fmt, again);
    va_end(again);
    if (!v) {
        b->failed = true;
        return;
    }
    for (char *p = v; *p; p++)
        if (*p == '\n' || *p == '\r') *p = ' ';
    ie_buf_append(b, key, strlen(key));
    ie_buf_append(b, " = ", 3);
    ie_buf_append(b, v, (size_t)n);
    ie_buf_append(b, "\n", 1);
    free(v);
}

/* ---- as text ---- */

static void put(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }

bool ie_action_write(const ie_action *a, ie_buf *out) {
    put(out, "; A White Room action. One part for each step, made in this order.\n"
             "[action]\nformat = 1\n");
    for (int i = 0; i < a->count; i++) {
        const action_step *s = &a->steps[i];
        char head[32];
        snprintf(head, sizeof head, "\n[step %d]\n", i + 1);
        put(out, head);
        action_put(out, "do", "%s", s->op ? s->op : "");
        action_put(out, "title", "%s", s->title);
        if (s->args.failed) return false;
        ie_buf_append(out, s->args.data, s->args.len);
    }
    return !out->failed;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = 0;
    return s;
}

ie_action *ie_action_read(const char *text, size_t len, char *err, size_t errlen) {
    ie_action *a = (ie_action *)calloc(1, sizeof *a);
    char *copy = len <= IE_ACTION_MAX_BYTES ? (char *)malloc(len + 1) : NULL;
    const char *why = len > IE_ACTION_MAX_BYTES ? "The file is too large to be an action." : "Out of memory.";
    if (!a || !copy) goto fail;
    memcpy(copy, text, len);
    copy[len] = 0;
    action_step *s = NULL;
    bool header = false, format = false;
    char *line = copy;
    if (!strncmp(line, "\xef\xbb\xbf", 3)) line += 3; /* Notepad's mark */
    for (char *next; line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *t = trim(line);
        if (!*t || *t == ';' || *t == '#') continue;
        if (*t == '[') {
            if (!strcmp(t, "[action]")) {
                header = true;
                continue;
            }
            why = "This is not a White Room action.";
            if (!format || strncmp(t, "[step", 5)) goto fail;
            why = "The action has too many steps.";
            if (!(s = action_add(a, "Step"))) goto fail;
            continue;
        }
        char *eq = strchr(t, '=');
        why = "This is not a White Room action.";
        if (!eq || !header) goto fail;
        *eq = 0;
        const char *key = trim(t), *value = trim(eq + 1);
        if (!s) {
            why = "The action is of a newer format than this version reads.";
            if (!strcmp(key, "format") && strcmp(value, "1")) goto fail;
            format = format || !strcmp(key, "format");
        } else if (!strcmp(key, "do")) {
            free(s->op);
            why = "Out of memory.";
            if (!(s->op = action_copy(value))) goto fail;
        } else if (!strcmp(key, "title")) {
            char *c = action_copy(value);
            why = "Out of memory.";
            if (!c) goto fail;
            free(s->title);
            s->title = c;
        } else
            action_put(&s->args, key, "%s", value);
    }
    why = "This is not a White Room action.";
    if (!format) goto fail;
    why = "A step of the action does not say what to do.";
    for (int i = 0; i < a->count; i++)
        if (!a->steps[i].op || a->steps[i].args.failed) goto fail;
    free(copy);
    return a;
fail:
    snprintf(err, errlen, "%s", why);
    free(copy);
    ie_action_free(a);
    return NULL;
}

/* ---- reading the values of a step ---- */

typedef struct args {
    char *text; /* lines cut apart */
    size_t len;
    bool bad; /* a value was missing or not what it should be */
} args;

static const char *find(const args *g, const char *key) {
    const size_t k = strlen(key);
    for (size_t at = 0; at < g->len; at += strlen(g->text + at) + 1) {
        const char *l = g->text + at;
        if (!strncmp(l, key, k) && !strncmp(l + k, " = ", 3)) return l + k + 3;
        if (!strncmp(l, key, k) && !strcmp(l + k, " =")) return "";
    }
    return NULL;
}

static const char *str(args *g, const char *key) {
    const char *v = find(g, key);
    if (!v) g->bad = true;
    return v ? v : "";
}

/* Up to n numbers; returns how many. */
static int numbers(const char *v, double *out, int n) {
    int k = 0;
    for (; v && k < n; k++) {
        char *end;
        const double x = strtod(v, &end);
        if (end == v) break;
        out[k] = x > 1e12 ? 1e12 : x >= -1e12 ? x : -1e12; /* NaN too */
        v = end;
    }
    return k;
}

static bool many(args *g, const char *key, double *out, int n) {
    if (numbers(find(g, key), out, n) == n) return true;
    g->bad = true;
    memset(out, 0, (size_t)n * sizeof *out);
    return false;
}

static double num(args *g, const char *key) {
    double v;
    many(g, key, &v, 1);
    return v;
}

static int whole(args *g, const char *key) {
    const double v = num(g, key);
    return v > 1e7 ? 10000000 : v < -1e7 ? -10000000 : (int)lround(v);
}

static bool yes(args *g, const char *key) { return !strcmp(str(g, key), "yes"); }

static int one_of(args *g, const char *key, const char *const *words, int n) {
    const int i = word_at(words, n, str(g, key));
    if (i < 0) g->bad = true;
    return i < 0 ? 0 : i;
}

static void floats(const char *v, float *out, int n) {
    double x[IE_ADJUST_VALUES];
    const int got = numbers(v, x, n);
    for (int i = 0; i < n; i++) out[i] = i < got ? (float)x[i] : 0.0f;
}

static ie_adjust adjust(args *g) {
    ie_adjust a = ie_adjust_default((ie_adjust_type)one_of(g, "adjust", ADJUSTS, IE_ADJUST_COUNT));
    const char *v = find(g, "values");
    if (v) floats(v, a.v, IE_ADJUST_VALUES);
    if (find(g, "points")) {
        float p[IE_CURVE_MAX * 2];
        const int n = whole(g, "points");
        a.npts = n < 0 ? 0 : n > IE_CURVE_MAX ? IE_CURVE_MAX : n;
        floats(find(g, "curve"), p, IE_CURVE_MAX * 2);
        for (int i = 0; i < IE_CURVE_MAX; i++) {
            a.px[i] = i < a.npts ? p[2 * i] : 0;
            a.py[i] = i < a.npts ? p[2 * i + 1] : 0;
        }
    }
    return ie_adjust_clean(&a);
}

/* "Name|off|values" */
static ie_layer_filter effect(args *g, const char *key) {
    ie_layer_filter f;
    memset(&f, 0, sizeof f);
    const char *v = str(g, key), *bar = strchr(v, '|'), *bar2 = bar ? strchr(bar + 1, '|') : NULL;
    int type = -1;
    for (int i = 0; bar && i < IE_EFFECT_COUNT; i++) {
        const char *name = ie_effect_about((ie_effect_type)i)->name;
        if (strlen(name) == (size_t)(bar - v) && !strncmp(name, v, strlen(name))) type = i;
    }
    if (type < 0 || !bar2) {
        g->bad = true;
        return f;
    }
    f.off = bar[1] == '1';
    f.effect = ie_effect_default((ie_effect_type)type);
    floats(bar2 + 1, f.effect.v, IE_EFFECT_PARAMS);
    f.effect = ie_effect_clean(&f.effect);
    return f;
}

static void colour(args *g, const char *key, uint8_t out[4]) {
    double v[4];
    many(g, key, v, 4);
    for (int i = 0; i < 4; i++) out[i] = (uint8_t)(v[i] < 0 ? 0 : v[i] > 255 ? 255 : v[i]);
}

/* ---- making the steps again ---- */

bool action_middle(const ie_doc *d, double *x, double *y) {
    const int a = d->list.active;
    if (d->space || a < 0) return false;
    doc_rect all = { 0, 0, 0, 0 }, r;
    bool any = false;
    int x0, y0, x1, y1;
    if (d->list.items[a].kind == IE_LAYER_RASTER && ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1)) {
        all = (doc_rect){ x0, y0, x1, y1 };
        any = true;
    } else
        for (int i = ie_doc_layer_first(d, a); i <= a; i++) {
            if (!doc_px_bounds(d->list.items[i].px, &r)) continue;
            if (!any) all = r;
            all.x0 = r.x0 < all.x0 ? r.x0 : all.x0;
            all.y0 = r.y0 < all.y0 ? r.y0 : all.y0;
            all.x1 = r.x1 > all.x1 ? r.x1 : all.x1;
            all.y1 = r.y1 > all.y1 ? r.y1 : all.y1;
            any = true;
        }
    if (!any) return false;
    *x = (double)(all.x0 + all.x1) / 2;
    *y = (double)(all.y0 + all.y1) / 2;
    return true;
}

/* The layer that the step is about: so many places from the active one, with
 * the recorded name helping out when the layers differ. */
static int target(const ie_doc *d, args *g) {
    const int at = d->list.active;
    if (!find(g, "layer")) return at;
    const int i = at + whole(g, "layer");
    const char *name = find(g, "layer-name");
    const bool in = i >= 0 && i < d->list.count;
    if (!name || (in && !strcmp(d->list.items[i].props.name, name))) return in ? i : -1;
    int found = -1, n = 0;
    for (int k = 0; k < d->list.count; k++)
        if (!strcmp(d->list.items[k].props.name, name)) found = k, n++;
    return n == 1 ? found : in ? i : -1;
}

static bool set_step(ie_doc *d, int i, args *g) {
    const ie_layer_props *now = ie_doc_layer(d, i);
    if (!now) return false;
    ie_layer_props p = *now;
    const char *v;
    if ((v = find(g, "name")) != NULL) snprintf(p.name, sizeof p.name, "%s", v);
    if (find(g, "opacity")) p.opacity = (float)num(g, "opacity");
    if (find(g, "visible")) p.visible = yes(g, "visible");
    if (find(g, "blend")) p.blend = (ie_blend)one_of(g, "blend", BLENDS, IE_BLEND_COUNT);
    if (find(g, "mask-off")) p.mask_off = yes(g, "mask-off");
    if (find(g, "pass-through")) p.pass_through = yes(g, "pass-through");
    if (find(g, "clip")) p.clip = yes(g, "clip");
    if (find(g, "adjust")) {
        if (ie_doc_layer_kind(d, i) != IE_LAYER_ADJUST) return false;
        p.adjust = adjust(g);
    }
    bool filtered = false;
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        double s[17];
        if (!find(g, ie_style_name((ie_style_kind)k)) || !many(g, ie_style_name((ie_style_kind)k), s, 17)) continue;
        ie_style_item *t = &p.style.item[k];
        t->on = s[0] != 0;
        t->blend = s[1] >= 0 && s[1] < IE_BLEND_COUNT ? (int32_t)s[1] : 0;
        t->where = s[2] >= 0 && s[2] < 3 ? (int32_t)s[2] : 0;
        t->opacity = (float)s[3];
        t->size = (float)s[4];
        t->distance = (float)s[5];
        t->angle = (float)s[6];
        t->spread = (float)s[7];
        t->soften = (float)s[8];
        t->shade_opacity = (float)s[9];
        t->shade_blend = s[10] >= 0 && s[10] < IE_BLEND_COUNT ? (int32_t)s[10] : 0;
        for (int c = 0; c < 3; c++) {
            t->rgb[c] = (uint8_t)(s[11 + c] < 0 ? 0 : s[11 + c] > 255 ? 255 : s[11 + c]);
            t->shade[c] = (uint8_t)(s[14 + c] < 0 ? 0 : s[14 + c] > 255 ? 255 : s[14 + c]);
        }
    }
    if (find(g, "add-filter")) {
        if (!ie_doc_can_filter(d, i) || p.filters.count >= IE_LAYER_FILTERS) return false;
        p.filters.item[p.filters.count++] = effect(g, "add-filter");
        filtered = true;
    } else if (find(g, "filters")) {
        const int n = whole(g, "filters");
        if (n < 0 || n > IE_LAYER_FILTERS || (n && !ie_doc_can_filter(d, i))) return false;
        memset(&p.filters, 0, sizeof p.filters);
        p.filters.count = n;
        for (int k = 0; k < n; k++) {
            char key[24];
            snprintf(key, sizeof key, "filter.%d", k + 1);
            p.filters.item[k] = effect(g, key);
        }
        filtered = true;
    }
    return !g->bad && ie_doc_set_props(d, i, &p, filtered ? "Filter" : NULL);
}

static bool resize_step(ie_doc *d, args *g) {
    int w = whole(g, "width"), h = whole(g, "height");
    const int W = ie_doc_width(d), H = ie_doc_height(d);
    if (yes(g, "keep-shape") && W > 0 && H > 0 && w > 0 && h > 0) {
        const int longest = w > h ? w : h;
        const double k = (double)longest / (W > H ? W : H);
        /* A picture of the recorded shape gets exactly the recorded size. */
        if (fabs((double)W * h - (double)H * w) > (W > H ? W : H)) {
            w = (int)lround(W * k);
            h = (int)lround(H * k);
            w = w < 1 ? 1 : w;
            h = h < 1 ? 1 : h;
        }
    }
    const ie_filter f = yes(g, "smooth") ? IE_FILTER_SMOOTH : IE_FILTER_NEAREST;
    if (g->bad) return false;
    return (w == W && h == H) || ie_doc_scale_image(d, w, h, f);
}

static bool run(ie_doc *d, const char *op, args *g) {
    static const char *const HOW[] = { "replace", "add", "subtract", "intersect" };
    static const char *const WAYS[] = { "left", "right", "half", "flip-x", "flip-y" };
    static const char *const SHAPES[] = { "linear", "radial", "mirror" };
    static const char *const FROM[] = { "show-all", "hide-all", "selection" };
    const int i = target(d, g);
    if (i < 0 && d->list.count) return false;
    ie_doc_set_active(d, i);
    ie_doc_edit_mask(d, find(g, "mask") != NULL);
    if (find(g, "mask") && ie_doc_target(d) != IE_TARGET_MASK) return false;
#define IS(name) (!strcmp(op, name))
#define OK(call) (!g->bad && (call))
    if (IS("set")) return set_step(d, i, g);
    if (IS("depth")) {
        const int bits = whole(g, "bits");
        const ie_format f = bits == 32 ? IE_FMT_RGBA32F : bits == 16 ? IE_FMT_RGBA16 : IE_FMT_RGBA8;
        return OK(f == ie_doc_format(d) || ie_doc_set_format(d, f));
    }
    if (IS("seamless")) {
        const bool on = yes(g, "on");
        return OK(ie_doc_set_wrap(d, on));
    }
    if (IS("new-layer") || IS("new-group") || IS("group")) {
        const char *name = str(g, "name");
        return OK(IS("new-layer")   ? ie_doc_add_layer(d, name)
                  : IS("new-group") ? ie_doc_add_group(d, name)
                                    : ie_doc_group_layer(d, i, name));
    }
    if (IS("delete-layer")) return ie_doc_delete_layer(d, i);
    if (IS("duplicate-layer")) return ie_doc_duplicate_layer(d, i);
    if (IS("move-layer")) {
        const int by = whole(g, "by");
        return OK(ie_doc_move_layer(d, i, i + by));
    }
    if (IS("step-layer")) {
        const bool up = !strcmp(str(g, "way"), "up");
        return OK(ie_doc_move_layer_step(d, i, up));
    }
    if (IS("merge-down")) return ie_doc_merge_down(d, i);
    if (IS("merge-group")) return ie_doc_merge_group(d, i);
    if (IS("ungroup")) return ie_doc_ungroup(d, i);
    if (IS("flatten")) return ie_doc_flatten_layers(d);
    if (IS("rasterize")) return ie_doc_rasterize(d, i);
    if (IS("adjustment")) {
        const ie_adjust a = adjust(g);
        const char *name = str(g, "name");
        return OK(ie_doc_add_adjustment(d, name, &a));
    }
    if (IS("clip")) {
        const bool on = yes(g, "on");
        return OK(ie_doc_set_clip(d, i, on));
    }
    if (IS("add-mask")) {
        const ie_mask_init from = (ie_mask_init)one_of(g, "from", FROM, 3);
        return OK(ie_doc_add_mask(d, i, from));
    }
    if (IS("invert-mask")) return ie_doc_invert_mask(d, i);
    if (IS("remove-mask")) {
        const bool apply = yes(g, "apply");
        return OK(ie_doc_remove_mask(d, i, apply));
    }
    if (IS("apply-filters")) return ie_doc_apply_filters(d, i);
    if (IS("filter")) {
        const ie_layer_filter f = effect(g, "filter");
        return OK(ie_doc_effect(d, &f.effect));
    }
    if (IS("transform")) {
        double m[6], cx = 0, cy = 0;
        many(g, "matrix", m, 6);
        if (!strcmp(str(g, "about"), "middle")) {
            if (!action_middle(d, &cx, &cy)) return false;
            m[2] += cx - m[0] * cx - m[1] * cy;
            m[5] += cy - m[3] * cx - m[4] * cy;
        }
        const ie_filter f = yes(g, "smooth") ? IE_FILTER_SMOOTH : IE_FILTER_NEAREST;
        return OK(ie_doc_transform(d, m, f));
    }
    if (IS("warp")) {
        ie_warp w;
        memset(&w, 0, sizeof w);
        double p[32] = { 0 }, cx = 0, cy = 0;
        w.curved = yes(g, "curved");
        many(g, "box", w.box, 4);
        many(g, "points", p, w.curved ? 32 : 8);
        if (!strcmp(str(g, "about"), "middle") && !action_middle(d, &cx, &cy)) return false;
        for (int k = 0; k < 4; k++) w.box[k] += k & 1 ? cy : cx;
        for (int k = 0; k < (w.curved ? 16 : 4); k++) w.p[k][0] = p[2 * k] + cx, w.p[k][1] = p[2 * k + 1] + cy;
        const ie_filter f = yes(g, "smooth") ? IE_FILTER_SMOOTH : IE_FILTER_NEAREST;
        return OK(ie_warp_valid(&w) && ie_doc_warp(d, &w, f));
    }
    if (IS("crop")) {
        const int x = whole(g, "x"), y = whole(g, "y"), w = whole(g, "width"), h = whole(g, "height");
        const bool cut = yes(g, "delete-outside");
        return OK(ie_doc_set_canvas(d, x, y, w, h, cut, "Crop"));
    }
    if (IS("canvas-size")) {
        const int w = whole(g, "width"), h = whole(g, "height");
        const double ax = num(g, "anchor-x"), ay = num(g, "anchor-y");
        const double x = -ax * (w - ie_doc_width(d)), y = -ay * (h - ie_doc_height(d));
        return OK(fabs(x) < 1e7 && fabs(y) < 1e7 &&
                  ie_doc_set_canvas(d, (int)lround(x), (int)lround(y), w, h, false, "Canvas size"));
    }
    if (IS("resize")) return resize_step(d, g);
    if (IS("turn-image")) {
        const ie_turn t = (ie_turn)one_of(g, "way", WAYS, 5);
        return OK(ie_doc_turn_image(d, t));
    }
    if (IS("select-shape")) {
        const ie_sel_op how = (ie_sel_op)one_of(g, "how", HOW, 4);
        const char *v = str(g, "points");
        double *xy = (double *)malloc(4000 * sizeof *xy);
        const int n = xy ? numbers(v, xy, 4000) / 2 : 0;
        const bool ok = OK(n >= 3 && ie_doc_select_polygon(d, xy, n, how));
        free(xy);
        return ok;
    }
    if (IS("select-ellipse")) {
        const ie_sel_op how = (ie_sel_op)one_of(g, "how", HOW, 4);
        double b[4];
        many(g, "box", b, 4);
        return OK(ie_doc_select_ellipse(d, b[0], b[1], b[2], b[3], how));
    }
    if (IS("select-similar")) {
        const int x = whole(g, "x"), y = whole(g, "y"), tol = whole(g, "tolerance");
        const bool connected = yes(g, "connected"), all = yes(g, "whole-picture");
        const ie_sel_op how = (ie_sel_op)one_of(g, "how", HOW, 4);
        return OK(ie_doc_select_similar(d, x, y, tol, connected, all, how));
    }
    if (IS("select-layer")) {
        const ie_sel_op how = (ie_sel_op)one_of(g, "how", HOW, 4);
        return OK(ie_doc_select_layer(d, i, how));
    }
    if (IS("select-all")) return ie_doc_select_all(d);
    if (IS("select-none")) return ie_doc_select_none(d);
    if (IS("select-invert")) return ie_doc_select_invert(d);
    if (IS("select-grow")) {
        const int px = whole(g, "pixels");
        return OK(ie_doc_select_grow(d, px));
    }
    if (IS("select-feather")) {
        const float r = (float)num(g, "radius");
        return OK(ie_doc_select_feather(d, r));
    }
    if (IS("clear")) return ie_doc_clear_selected(d);
    if (IS("layer-from-selection")) {
        const bool cut = yes(g, "cut");
        return OK(ie_doc_layer_from_selected(d, cut));
    }
    if (IS("fill")) {
        uint8_t c[4];
        colour(g, "colour", c);
        const int x = whole(g, "x"), y = whole(g, "y"), tol = whole(g, "tolerance");
        return OK(ie_doc_fill(d, x, y, c, tol));
    }
    if (IS("gradient")) {
        ie_gradient q;
        memset(&q, 0, sizeof q);
        double line[4];
        q.shape = (ie_gradient_shape)one_of(g, "shape", SHAPES, 3);
        many(g, "line", line, 4);
        q.x0 = line[0], q.y0 = line[1], q.x1 = line[2], q.y1 = line[3];
        colour(g, "from", q.from);
        colour(g, "to", q.to);
        q.opacity = (float)num(g, "opacity");
        return OK(ie_doc_gradient(d, &q));
    }
    if (IS("assign-profile") || IS("convert-profile")) {
        const int id = one_of(g, "profile", PROFILES, IE_PROFILE_ID_COUNT);
        ie_profile *p = id > 0 ? ie_profile_builtin((ie_profile_id)id) : NULL;
        bool ok = false;
        if (id > 0 && !p) return false;
        if (IS("assign-profile"))
            ok = OK(ie_doc_assign_profile(d, p));
        else {
            const int intent = whole(g, "intent");
            const bool black = yes(g, "black-point");
            ok = OK(intent >= 0 && intent < IE_INTENT_COUNT && ie_doc_convert_profile(d, p, (ie_intent)intent, black));
        }
        ie_profile_unref(p);
        return ok;
    }
#undef IS
#undef OK
    g->bad = true; /* a step this version does not know */
    return false;
}

bool ie_action_step(const ie_action *a, int i, ie_doc *d, char *err, size_t errlen) {
    if (i < 0 || i >= a->count) return false;
    const action_step *s = &a->steps[i];
    args g = { (char *)malloc(s->args.len + 1), s->args.len, false };
    bool ok = g.text != NULL && s->op != NULL && !s->args.failed;
    if (ok) {
        if (g.len) memcpy(g.text, s->args.data, g.len);
        for (size_t k = 0; k < g.len; k++)
            if (g.text[k] == '\n') g.text[k] = 0;
        g.text[g.len] = 0;
        ok = run(d, s->op, &g);
    }
    if (!ok)
        snprintf(err, errlen,
                 g.bad ? "Step %d (%s) of the action has a value that is missing or wrong."
                       : "Step %d (%s) cannot be done on this picture.",
                 i + 1, s->title);
    free(g.text);
    return ok;
}

uint64_t ie_action_mark(const ie_doc *d) { return ie_undo_commits(d->undo); }

void ie_action_group(ie_doc *d, uint64_t mark, const char *label) {
    ie_doc_commit_preview(d, NULL);
    /* A recorder counts steps one by one. */
    if (!d->recorder) ie_undo_group(d->undo, (size_t)(ie_undo_commits(d->undo) - mark), label);
}

void ie_action_revert(ie_doc *d, uint64_t mark) {
    ie_doc_commit_preview(d, NULL);
    for (uint64_t n = ie_undo_commits(d->undo) - mark; n > 0 && ie_doc_undo(d); n--) {}
}

bool ie_action_play(const ie_action *a, ie_doc *d, char *err, size_t errlen) {
    ie_doc_commit_preview(d, NULL);
    const uint64_t mark = ie_action_mark(d);
    for (int i = 0; i < a->count; i++)
        if (!ie_action_step(a, i, d, err, errlen)) {
            ie_action_revert(d, mark);
            return false;
        }
    ie_action_group(d, mark, "Play action");
    return true;
}

/* ---- names for a batch ---- */

static bool separator(char c) {
#if defined(_WIN32)
    if (c == '\\' || c == ':') return true;
#endif
    return c == '/';
}

bool ie_batch_name(const char *input, const char *folder, const char *ext, int number, char *out, size_t cap) {
    size_t at = strlen(input);
    while (at > 0 && !separator(input[at - 1])) at--;
    const char *name = input + at, *dot = strrchr(name, '.');
    const int stem = (int)(dot && dot != name ? (size_t)(dot - name) : strlen(name));
    char again[24] = "";
    if (number > 1) snprintf(again, sizeof again, " (%d)", number);
    const size_t f = folder ? strlen(folder) : 0;
    const int n = folder ? snprintf(out, cap, "%s%s%.*s%s%s", folder, f && separator(folder[f - 1]) ? "" : "/", stem,
                                    name, again, ext)
                         : snprintf(out, cap, "%.*s%.*s%s%s", (int)at, input, stem, name, again, ext);
    return n > 0 && (size_t)n < cap;
}
