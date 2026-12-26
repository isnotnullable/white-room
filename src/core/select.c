/* SPDX-License-Identifier: MIT */
/* Selections. Shapes are turned into coverage with exact horizontal and
 * 8-fold vertical antialiasing. Growing uses the exact Euclidean distance
 * (Felzenszwalb and Huttenlocher, 2012); feathering is three box blurs, which
 * come close to a Gaussian. */
#include "infinite.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SUB 8 /* sample lines per pixel row */

bool ie_doc_has_selection(const ie_doc *d) { return d->sel != NULL; }
const ie_tile_store *ie_doc_selection(const ie_doc *d) { return d->sel ? d->sel->store : NULL; }
uint32_t ie_doc_selection_version(const ie_doc *d) { return d->sel_version; }

const uint8_t *doc_sel_tile(const ie_doc *d, int64_t tx, int64_t ty) {
    const ie_tile *t = ie_tile_store_get(d->sel->store, ie_key(0, tx, ty));
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

bool ie_doc_selection_bounds(const ie_doc *d, int *x0, int *y0, int *x1, int *y1) {
    doc_rect r;
    if (d->space) {
        space_rect q;
        if (!d->sel || !space_bounds((ie_doc *)(uintptr_t)d, d->sel, &q) ||
            !(q.x0 > -1e8 && q.y0 > -1e8 && q.x1 < 1e8 && q.y1 < 1e8))
            return false;
        *x0 = (int)floor(q.x0);
        *y0 = (int)floor(q.y0);
        *x1 = (int)ceil(q.x1);
        *y1 = (int)ceil(q.y1);
        return true;
    }
    if (!d->sel || !doc_px_bounds(d->sel, &r)) return false;
    *x0 = (int)r.x0;
    *y0 = (int)r.y0;
    *x1 = (int)r.x1;
    *y1 = (int)r.y1;
    return true;
}

/* ---- history ---- */

typedef struct sel_cmd {
    ie_doc *doc;
    layer_px *other;
} sel_cmd;

static void sel_mark(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    space_touch((ie_space *)user, (int32_t)k.tx);
}

static void sel_cmd_swap(void *p) {
    sel_cmd *c = (sel_cmd *)p;
    layer_px *t = c->doc->sel;
    c->doc->sel = c->other;
    c->other = t;
    c->doc->sel_version++;
    if (c->doc->space && c->doc->sel) ie_tile_store_foreach(c->doc->sel->store, sel_mark, c->doc->space);
}
static void sel_cmd_free(void *p) {
    doc_px_unref(((sel_cmd *)p)->other);
    free(p);
}

bool doc_sel_record(ie_doc *d, layer_px *sel) {
    static const ie_undo_command SEL_CMD = { sel_cmd_swap, sel_cmd_swap, sel_cmd_free };
    sel_cmd *c = (sel_cmd *)malloc(sizeof *c);
    if (!c) {
        doc_px_unref(sel);
        return false;
    }
    c->doc = d;
    c->other = sel;
    if (!ie_undo_record_command(d->undo, &SEL_CMD, c)) return false;
    sel_cmd_swap(c);
    return true;
}

/* Make this the selection; NULL or empty = none. Takes it over. */
static bool put_selection(ie_doc *d, layer_px *s, const char *label) {
    if (s && !s->outside && ie_tile_store_count(s->store) == 0) {
        doc_px_unref(s);
        s = NULL;
    }
    if (!s && !d->sel) return true;
    ie_undo_begin(d->undo, label);
    if (!doc_sel_record(d, s)) {
        ie_undo_cancel(d->undo);
        return false;
    }
    ie_undo_end_neutral(d->undo);
    return true;
}

/* Make these w*h bytes the selection. Frees them. */
static bool set_selection(ie_doc *d, uint8_t *cov, const char *label) {
    layer_px *s = cov ? doc_px_new(IE_FMT_A8) : NULL;
    if (cov && (!s || !doc_px_fill(d, s, 0, 0, d->w, d->h, IE_FMT_A8, cov))) {
        doc_px_unref(s);
        free(cov);
        return false;
    }
    free(cov);
    return put_selection(d, s, label);
}

static uint8_t *new_cover(const ie_doc *d) { return (uint8_t *)calloc((size_t)d->w, (size_t)d->h); }

void doc_sel_flat(const ie_doc *d, uint8_t *cov) {
    for (int y = 0; y < d->h; y++)
        for (int tx = 0; tx < d->nx; tx++) {
            const uint8_t *s = doc_sel_tile(d, tx, y / IE_TILE_SIZE);
            const int ox = tx * IE_TILE_SIZE, w = d->w - ox < IE_TILE_SIZE ? d->w - ox : IE_TILE_SIZE;
            uint8_t *o = cov + (size_t)y * (size_t)d->w + (size_t)ox;
            if (s)
                memcpy(o, s + (size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE, (size_t)w);
            else
                memset(o, 0, (size_t)w);
        }
}

/* Combine new coverage with the selection there is. Frees cov. */
static bool combine(ie_doc *d, uint8_t *cov, ie_sel_op op, const char *label) {
    if (!cov) return false;
    if (op != IE_SEL_REPLACE && d->sel) {
        const size_t n = (size_t)d->w * (size_t)d->h;
        uint8_t *old = (uint8_t *)malloc(n);
        if (!old) {
            free(cov);
            return false;
        }
        doc_sel_flat(d, old);
        for (size_t i = 0; i < n; i++) {
            const uint8_t a = old[i], b = cov[i];
            cov[i] = op == IE_SEL_ADD        ? (a > b ? a : b)
                     : op == IE_SEL_SUBTRACT ? (uint8_t)((a * (255 - b) + 127) / 255)
                                             : (a < b ? a : b);
        }
        free(old);
    } else if (op == IE_SEL_SUBTRACT) { /* without a selection, everything is selected */
        const size_t n = (size_t)d->w * (size_t)d->h;
        for (size_t i = 0; i < n; i++) cov[i] = (uint8_t)(255 - cov[i]);
    }
    return set_selection(d, cov, label);
}

static bool ready(ie_doc *d) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    return true;
}

/* ---- infinite documents ----
 * Coverage is made in a small bounded document that covers the area in
 * question, by the same code as everywhere else, and then put in its place. */

static bool space_combine(ie_doc *d, layer_px *s, ie_sel_op op, const char *label) {
    if (!s) return false;
    if (op == IE_SEL_REPLACE) return put_selection(d, s, label);
    layer_px *was = d->sel, *all = NULL;
    if (!was) { /* without a selection, everything is selected */
        if (op != IE_SEL_SUBTRACT) return put_selection(d, s, label);
        if (!(all = doc_px_new(IE_FMT_A8))) {
            doc_px_unref(s);
            return false;
        }
        all->outside = 255;
        was = all;
    }
    layer_px *r = space_join(d, was, s, op);
    doc_px_unref(s);
    doc_px_unref(all);
    return r && put_selection(d, r, label);
}

/* Whole pixels around the area, or false when it is too large to work on. */
static bool window_open(double x0, double y0, double x1, double y1, ie_doc **t, int *ox, int *oy) {
    if (!(x0 > -1e8 && y0 > -1e8 && x1 < 1e8 && y1 < 1e8)) return false;
    *ox = (int)floor(x0);
    *oy = (int)floor(y0);
    const int w = (int)ceil(x1) - *ox, h = (int)ceil(y1) - *oy;
    return (*t = ie_doc_new(w < 1 ? 1 : w, h < 1 ? 1 : h)) != NULL;
}

/* The selection of t at (ox, oy) in d. Frees t. */
static layer_px *window_close(ie_doc *d, ie_doc *t, bool ok, int ox, int oy) {
    const int w = ie_doc_width(t), h = ie_doc_height(t);
    layer_px *s = ok ? doc_px_new(IE_FMT_A8) : NULL;
    uint8_t *cov = s && t->sel ? (uint8_t *)malloc((size_t)w * (size_t)h) : NULL;
    if (cov) doc_sel_flat(t, cov);
    if (s && t->sel && (!cov || !space_fill_store(d, s, ox, oy, w, h, IE_FMT_A8, cov))) {
        doc_px_unref(s);
        s = NULL;
    }
    free(cov);
    ie_doc_free(t);
    return s;
}

/* Grow (by > 0), shrink or feather (radius > 0) what is selected. Where the
 * selection has no limit, work on what is not selected instead. */
static bool space_reshape(ie_doc *d, int by, float radius, const char *label) {
    const bool flip = d->sel->outside != 0;
    layer_px *in = d->sel, *out = NULL;
    if (flip && !(in = space_inverse(d, d->sel))) return false;
    space_rect r;
    ie_doc *t = NULL;
    int ox, oy;
    const double pad = by ? abs(by) + 2.0 : (double)radius * 2 + 4;
    if (ie_tile_store_count(in->store) == 0) {
        if (flip) doc_px_unref(in);
        return true;
    } /* all of it, without an edge */
    if (space_bounds(d, in, &r) && window_open(r.x0 - pad, r.y0 - pad, r.x1 + pad, r.y1 + pad, &t, &ox, &oy)) {
        const int w = ie_doc_width(t), h = ie_doc_height(t);
        uint8_t *cov = (uint8_t *)malloc((size_t)w * (size_t)h);
        bool ok = cov && space_read(d, in, doc_frame(d), ox, oy, w, h, IE_FMT_A8, cov);
        if (ok) {
            ok = set_selection(t, cov, "");
            cov = NULL;
        }
        free(cov);
        if (ok && t->sel) ok = by ? ie_doc_select_grow(t, flip ? -by : by) : ie_doc_select_feather(t, radius);
        out = window_close(d, t, ok, ox, oy);
    }
    if (flip) {
        layer_px *back = out ? space_inverse(d, out) : NULL;
        doc_px_unref(out);
        doc_px_unref(in);
        out = back;
    }
    return out && put_selection(d, out, label);
}

/* ---- shapes ---- */

/* Add the part [a, b) of one sample line to a row of coverage sums. */
static void add_span(float *acc, int w, double a, double b) {
    if (!(a > 0)) a = 0;
    if (b > w) b = w;
    if (!(b > a)) return;
    const int ia = (int)a, ib = (int)b;
    if (ia == ib) {
        acc[ia] += (float)(b - a);
        return;
    }
    acc[ia] += (float)(ia + 1 - a);
    for (int x = ia + 1; x < ib; x++) acc[x] += 1.0f;
    if (ib < w) acc[ib] += (float)(b - ib);
}

/* The same, coming back in on the other side when the edges join up. */
static void add_run(const ie_doc *d, float *acc, double a, double b) {
    if (!d->wrap) {
        add_span(acc, d->w, a, b);
        return;
    }
    if (b - a >= d->w) {
        add_span(acc, d->w, 0, d->w);
        return;
    }
    const double at = floor(a / d->w) * d->w;
    add_span(acc, d->w, a - at, b - at);
    add_span(acc, d->w, a - at - d->w, b - at - d->w);
}

/* Row y may lie in another repeat of a wrapped canvas. */
static void store_row(const ie_doc *d, uint8_t *cov, float *acc, int y) {
    uint8_t *o = cov + (size_t)ie_floormod(y, d->h) * (size_t)d->w;
    for (int x = 0; x < d->w; x++) {
        const float v = acc[x] * (255.0f / SUB) + 0.5f;
        const uint8_t c = (uint8_t)(v < 255.0f ? v : 255.0f);
        if (c > o[x]) o[x] = c;
        acc[x] = 0;
    }
}

static int row_from(const ie_doc *d, double v) {
    return d->wrap ? (int)floor(v) : v > 0 ? (v < d->h ? (int)floor(v) : d->h) : 0;
}
static int row_to(const ie_doc *d, double v) {
    return d->wrap ? (int)ceil(v) : v > 0 ? (v < d->h ? (int)ceil(v) : d->h) : 0;
}

bool ie_doc_select_rect(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op) {
    const double p[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };
    return ie_doc_select_polygon(d, p, 4, op);
}

bool doc_do_select_ellipse(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op) {
    if (!ready(d)) return false;
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = fabs(x1 - x0) / 2, ry = fabs(y1 - y0) / 2;
    if (!(rx < 1e7 && ry < 1e7 && fabs(cx) < 1e7 && fabs(cy) < 1e7)) return false;
    if (d->space) {
        ie_doc *t;
        int ox, oy;
        if (!window_open(cx - rx, cy - ry, cx + rx, cy + ry, &t, &ox, &oy)) return false;
        const bool ok = ie_doc_select_ellipse(t, x0 - ox, y0 - oy, x1 - ox, y1 - oy, IE_SEL_REPLACE);
        return space_combine(d, window_close(d, t, ok, ox, oy), op, "Select ellipse");
    }
    uint8_t *cov = new_cover(d);
    float *acc = (float *)calloc((size_t)d->w, sizeof *acc);
    if (!cov || !acc) {
        free(cov);
        free(acc);
        return false;
    }
    for (int y = row_from(d, cy - ry), end = row_to(d, cy + ry); y < end; y++) {
        for (int s = 0; s < SUB; s++) {
            const double t = (y + (s + 0.5) / SUB - cy) / ry, q = 1 - t * t;
            if (q > 0) add_run(d, acc, cx - rx * sqrt(q), cx + rx * sqrt(q));
        }
        store_row(d, cov, acc, y);
    }
    free(acc);
    return combine(d, cov, op, "Select ellipse");
}

typedef struct cross {
    double x;
    int dir;
} cross;
static int by_x(const void *a, const void *b) {
    const double p = ((const cross *)a)->x, q = ((const cross *)b)->x;
    return (p > q) - (p < q);
}

typedef struct edge {
    double x0, y0, x1, y1;
    int dir;
} edge;
static int by_top(const void *a, const void *b) {
    const double p = ((const edge *)a)->y0, q = ((const edge *)b)->y0;
    return (p > q) - (p < q);
}

/* Areas the outline goes around at least once count as inside. */
bool doc_do_select_polygon(ie_doc *d, const double *xy, int n, ie_sel_op op) {
    if (n < 3 || !ready(d)) return false;
    for (int i = 0; i < n * 2; i++)
        if (!(fabs(xy[i]) < 1e7)) return false;
    if (d->space) {
        double b[4] = { xy[0], xy[1], xy[0], xy[1] };
        for (int i = 1; i < n; i++) {
            b[0] = fmin(b[0], xy[i * 2]);
            b[1] = fmin(b[1], xy[i * 2 + 1]);
            b[2] = fmax(b[2], xy[i * 2]);
            b[3] = fmax(b[3], xy[i * 2 + 1]);
        }
        ie_doc *t;
        int ox, oy;
        if (!window_open(b[0], b[1], b[2], b[3], &t, &ox, &oy)) return false;
        double *q = (double *)malloc((size_t)n * 2 * sizeof *q);
        for (int i = 0; q && i < n; i++) {
            q[i * 2] = xy[i * 2] - ox;
            q[i * 2 + 1] = xy[i * 2 + 1] - oy;
        }
        const bool ok = q && ie_doc_select_polygon(t, q, n, IE_SEL_REPLACE);
        free(q);
        return space_combine(d, window_close(d, t, ok, ox, oy), op, "Select area");
    }
    uint8_t *cov = new_cover(d);
    float *acc = (float *)calloc((size_t)d->w, sizeof *acc);
    cross *cr = (cross *)malloc((size_t)n * sizeof *cr);
    edge *e = (edge *)malloc((size_t)n * sizeof *e);
    int *live = (int *)malloc((size_t)n * sizeof *live);
    bool ok = cov && acc && cr && e && live;
    if (ok) {
        double lo = xy[1], hi = xy[1];
        int ne = 0, next = 0, nl = 0;
        for (int i = 0; i < n; i++) {
            const double *a = xy + i * 2, *b = xy + (i + 1) % n * 2;
            if (a[1] < lo) lo = a[1];
            if (a[1] > hi) hi = a[1];
            if (a[1] == b[1]) continue;
            e[ne++] = a[1] < b[1] ? (edge){ a[0], a[1], b[0], b[1], 1 } : (edge){ b[0], b[1], a[0], a[1], -1 };
        }
        qsort(e, (size_t)ne, sizeof *e, by_top);
        for (int y = row_from(d, lo), end = row_to(d, hi); y < end; y++) {
            while (next < ne && e[next].y0 < y + 1) live[nl++] = next++;
            for (int s = 0; s < SUB; s++) {
                const double sy = y + (s + 0.5) / SUB;
                int nc = 0, keep = 0, wind = 0;
                for (int i = 0; i < nl; i++) {
                    const edge *g = &e[live[i]];
                    if (g->y1 <= sy) continue; /* finished */
                    live[keep++] = live[i];
                    if (g->y0 > sy) continue;
                    cr[nc++] = (cross){ g->x0 + (sy - g->y0) * (g->x1 - g->x0) / (g->y1 - g->y0), g->dir };
                }
                nl = keep;
                qsort(cr, (size_t)nc, sizeof *cr, by_x);
                for (int i = 0; i + 1 < nc; i++) {
                    wind += cr[i].dir;
                    if (wind) add_run(d, acc, cr[i].x, cr[i + 1].x);
                }
            }
            store_row(d, cov, acc, y);
        }
    }
    free(acc);
    free(cr);
    free(e);
    free(live);
    if (!ok) {
        free(cov);
        return false;
    }
    return combine(d, cov, op, "Select area");
}

/* ---- by content ---- */

static uint8_t *layer_flat(const ie_doc *d, int i) {
    uint8_t *img = (uint8_t *)malloc((size_t)d->w * (size_t)d->h * 4);
    for (int ty = 0; img && ty < d->ny; ty++)
        for (int tx = 0; tx < d->nx; tx++)
            doc_copy_tile_out(d, ie_tile_store_get(d->list.items[i].px->store, ie_key(0, tx, ty)), tx, ty, IE_FMT_RGBA8,
                              img);
    return img;
}

static uint8_t *picture_flat(ie_doc *d) {
    uint8_t *img = (uint8_t *)malloc((size_t)d->w * (size_t)d->h * 4);
    if (img && !ie_doc_flatten_px(d, IE_FMT_RGBA8, img)) {
        free(img);
        img = NULL;
    }
    return img;
}

/* Within what is in view; the canvas has no end to stop at. */
static bool space_similar(ie_doc *d, int x, int y, int tolerance, bool connected, bool whole_picture, ie_sel_op op) {
    int x0, y0, w, h;
    if (d->list.active < 0 || !ready(d) || !space_view_rect(d, &x0, &y0, &w, &h) || x < x0 || y < y0 || x >= x0 + w ||
        y >= y0 + h)
        return false;
    const size_t n = (size_t)w * (size_t)h;
    const int32_t held = d->held;
    d->held = 0; /* x and y count from the view */
    uint8_t *img = (uint8_t *)malloc(n * 4), *hit = (uint8_t *)calloc(n, 1);
    layer_px *s = NULL;
    if (img && hit &&
        space_read(d, whole_picture ? NULL : d->list.items[d->list.active].px, d->cam.node, x0, y0, w, h, IE_FMT_RGBA8,
                   img)) {
        bool ok = true;
        if (connected)
            ok = doc_flood(w, h, img, x - x0, y - y0, tolerance, false, hit);
        else {
            const uint8_t *seed = img + ((size_t)(y - y0) * (size_t)w + (size_t)(x - x0)) * 4;
            for (size_t i = 0; i < n; i++) hit[i] = doc_similar(img + i * 4, seed, tolerance);
        }
        for (size_t i = 0; i < n; i++)
            if (hit[i]) hit[i] = 255;
        s = ok ? doc_px_new(IE_FMT_A8) : NULL;
        if (s && !space_fill_store(d, s, x0, y0, w, h, IE_FMT_A8, hit)) {
            doc_px_unref(s);
            s = NULL;
        }
    }
    free(img);
    free(hit);
    d->held = held;
    return space_combine(d, s, op, "Select similar");
}

bool doc_do_select_similar(ie_doc *d, int x, int y, int tolerance, bool connected, bool whole_picture, ie_sel_op op) {
    if (d->space) return space_similar(d, x, y, tolerance, connected, whole_picture, op);
    if (d->wrap) {
        x = (int)ie_floormod(x, d->w);
        y = (int)ie_floormod(y, d->h);
    }
    if (x < 0 || y < 0 || x >= d->w || y >= d->h || d->list.active < 0 || !ready(d)) return false;
    const size_t n = (size_t)d->w * (size_t)d->h;
    uint8_t *cov = new_cover(d), *img = whole_picture ? picture_flat(d) : layer_flat(d, d->list.active);
    bool ok = cov && img;
    if (ok && connected)
        ok = doc_flood(d->w, d->h, img, x, y, tolerance, d->wrap, cov);
    else if (ok) {
        uint8_t seed[4];
        memcpy(seed, img + ((size_t)y * (size_t)d->w + (size_t)x) * 4, 4);
        for (size_t i = 0; i < n; i++) cov[i] = doc_similar(img + i * 4, seed, tolerance);
    }
    free(img);
    if (!ok) {
        free(cov);
        return false;
    }
    for (size_t i = 0; i < n; i++) cov[i] = cov[i] ? 255 : 0;
    return combine(d, cov, op, "Select similar");
}

bool ie_doc_select_mask(ie_doc *d, const uint8_t *cover, ie_sel_op op) {
    if (d->space || !ready(d)) return false;
    uint8_t *cov = new_cover(d);
    if (cov) memcpy(cov, cover, (size_t)d->w * (size_t)d->h);
    return combine(d, cov, op, "Select object");
}

bool ie_doc_selection_flat(const ie_doc *d, uint8_t *cover) {
    if (d->space || !d->sel) return false;
    doc_sel_flat(d, cover);
    return true;
}

bool doc_do_select_layer(ie_doc *d, int i, ie_sel_op op) {
    if (i < 0 || i >= d->list.count || !ready(d)) return false;
    if (d->space) return space_combine(d, space_alpha(d, d->list.items[i].px), op, "Select layer");
    uint8_t *cov = new_cover(d);
    for (int y = 0; cov && y < d->h; y++)
        for (int x = 0; x < d->w; x += IE_TILE_SIZE) {
            const ie_tile *t = ie_tile_store_get(d->list.items[i].px->store,
                                                 ie_key(0, x / IE_TILE_SIZE, y / IE_TILE_SIZE));
            const int n = d->w - x < IE_TILE_SIZE ? d->w - x : IE_TILE_SIZE;
            uint8_t line[IE_TILE_SIZE * 4];
            if (!t) continue;
            ie_rgba_convert(IE_FMT_RGBA8, line, d->fmt,
                            (const uint8_t *)ie_tile_data(t) +
                                (size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE * ie_format_bpp(d->fmt),
                            (size_t)n);
            for (int k = 0; k < n; k++) cov[(size_t)y * (size_t)d->w + (size_t)(x + k)] = line[k * 4 + 3];
        }
    return combine(d, cov, op, "Select layer");
}

/* ---- changing the selection ---- */

bool doc_do_select_all(ie_doc *d) {
    if (d->space) {
        layer_px *s = ready(d) ? doc_px_new(IE_FMT_A8) : NULL;
        if (!s) return false;
        s->outside = 255;
        return put_selection(d, s, "Select all");
    }
    uint8_t *cov = ready(d) ? new_cover(d) : NULL;
    if (!cov) return false;
    memset(cov, 255, (size_t)d->w * (size_t)d->h);
    return set_selection(d, cov, "Select all");
}

bool doc_do_select_none(ie_doc *d) { return ready(d) && set_selection(d, NULL, "Select none"); }

bool doc_do_select_invert(ie_doc *d) {
    if (!d->sel) return ie_doc_select_all(d);
    if (d->space) {
        layer_px *s = ready(d) ? space_inverse(d, d->sel) : NULL;
        return s && put_selection(d, s, "Invert selection");
    }
    uint8_t *cov = ready(d) ? new_cover(d) : NULL;
    if (!cov) return false;
    doc_sel_flat(d, cov);
    const size_t n = (size_t)d->w * (size_t)d->h;
    for (size_t i = 0; i < n; i++) cov[i] = (uint8_t)(255 - cov[i]);
    return set_selection(d, cov, "Invert selection");
}

/* The selection's surroundings: a box that holds it and `pad` more pixels.
 * With joined edges it is the whole canvas, and lines are read as cycles. */
static uint8_t *read_box(const ie_doc *d, int pad, doc_rect *r) {
    if (!doc_px_bounds(d->sel, r)) return NULL;
    if (d->wrap) {
        *r = (doc_rect){ 0, 0, d->w, d->h };
        return new_cover(d);
    }
    r->x0 = r->x0 > pad ? r->x0 - pad : 0;
    r->y0 = r->y0 > pad ? r->y0 - pad : 0;
    r->x1 = r->x1 + pad < d->w ? r->x1 + pad : d->w;
    r->y1 = r->y1 + pad < d->h ? r->y1 + pad : d->h;
    return new_cover(d);
}

/* Squared distance to the nearest zero of f along a line, where f holds
 * squared distances from the other direction. Lower envelope of parabolas. */
static void edt_line(const float *f, float *out, int n, int *v, float *z) {
    int k = -1;
    for (int q = 0; q < n; q++) {
        if (f[q] >= 1e12f) continue;
        float s = -1e20f;
        while (k >= 0) {
            const float fq = f[q] + (float)q * (float)q, fv = f[v[k]] + (float)v[k] * (float)v[k];
            s = (fq - fv) / (float)(2 * (q - v[k]));
            if (s > z[k]) break;
            k--;
        }
        v[++k] = q;
        z[k] = k ? s : -1e20f;
    }
    if (k < 0) {
        for (int q = 0; q < n; q++) out[q] = 1e12f;
        return;
    }
    for (int q = 0, i = 0; q < n; q++) {
        while (i < k && z[i + 1] < (float)q) i++;
        out[q] = (float)(q - v[i]) * (float)(q - v[i]) + f[v[i]];
    }
}

/* The line as a cycle: the nearest zero is at most half a turn away, so three
 * turns are enough. The buffers hold three lines. */
static void edt_cycle(float *f, float *out, int n, int *v, float *z, bool wrap) {
    if (!wrap) {
        edt_line(f, out, n, v, z);
        return;
    }
    memcpy(f + n, f, (size_t)n * sizeof *f);
    memcpy(f + n * 2, f, (size_t)n * sizeof *f);
    edt_line(f, out, n * 3, v, z);
    memmove(out, out + n, (size_t)n * sizeof *out);
}

bool doc_do_select_grow(ie_doc *d, int px) {
    if (!d->sel || px == 0 || !ready(d)) return false;
    const bool grow = px > 0;
    const int r = abs(px) > 2000 ? 2000 : abs(px);
    if (d->space) return space_reshape(d, grow ? r : -r, 0, grow ? "Grow selection" : "Shrink selection");
    doc_rect b;
    uint8_t *cov = read_box(d, r + 1, &b);
    if (!cov) return false;
    doc_sel_flat(d, cov);
    const int w = (int)(b.x1 - b.x0), h = (int)(b.y1 - b.y0), m = (w > h ? w : h) * (d->wrap ? 3 : 1);
    float *f = (float *)malloc((size_t)w * (size_t)h * sizeof *f);
    float *in = (float *)malloc((size_t)m * sizeof *in), *out = (float *)malloc((size_t)m * sizeof *out);
    float *z = (float *)malloc((size_t)m * sizeof *z);
    int *v = (int *)malloc((size_t)m * sizeof *v);
    const bool ok = f && in && out && z && v;
    if (ok) {
        /* Distance to the selected pixels when growing, to the others when
         * shrinking. The canvas edge does not count as "other". */
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++)
                in[x] = (cov[(size_t)(b.y0 + y) * (size_t)d->w + (size_t)(b.x0 + x)] >= 128) == grow ? 0.0f : 1e12f;
            edt_cycle(in, out, w, v, z, d->wrap);
            memcpy(f + (size_t)y * (size_t)w, out, (size_t)w * sizeof *f);
        }
        for (int x = 0; x < w; x++) {
            for (int y = 0; y < h; y++) in[y] = f[(size_t)y * (size_t)w + (size_t)x];
            edt_cycle(in, out, h, v, z, d->wrap);
            for (int y = 0; y < h; y++) {
                float k = (float)r + 0.5f - sqrtf(out[y]); /* one antialiased pixel */
                k = k < 0 ? 0 : k > 1 ? 1 : k;
                cov[(size_t)(b.y0 + y) * (size_t)d->w + (size_t)(b.x0 + x)] = (uint8_t)lrintf((grow ? k : 1 - k) *
                                                                                              255.0f);
            }
        }
    }
    free(f);
    free(in);
    free(out);
    free(z);
    free(v);
    if (!ok) {
        free(cov);
        return false;
    }
    return set_selection(d, cov, grow ? "Grow selection" : "Shrink selection");
}

/* One box blur along a line; the ends repeat outwards, or join up. */
static void box_line(const uint8_t *in, uint8_t *out, int n, int r, bool wrap) {
    int64_t sum = 0;
    if (wrap) {
        const int64_t div = 2 * r + 1;
        for (int i = -r; i <= r; i++) sum += in[ie_floormod(i, n)];
        int add = (int)ie_floormod(r + 1, n), drop = (int)ie_floormod(-r, n);
        for (int i = 0; i < n; i++) {
            out[i] = (uint8_t)((sum + r) / div);
            sum += in[add] - in[drop];
            if (++add == n) add = 0;
            if (++drop == n) drop = 0;
        }
        return;
    }
    for (int i = -r; i <= r; i++) sum += in[i < 0 ? 0 : i < n ? i : n - 1];
    const int64_t div = 2 * r + 1;
    for (int i = 0; i < n; i++) {
        out[i] = (uint8_t)((sum + r) / div);
        sum += in[i + r + 1 < n ? i + r + 1 : n - 1] - in[i - r > 0 ? i - r : 0];
    }
}

bool doc_do_select_feather(ie_doc *d, float radius) {
    if (!d->sel || !(radius >= 0.5f) || !ready(d)) return false;
    if (radius > 1000) radius = 1000;
    if (d->space) return space_reshape(d, 0, radius, "Feather selection");
    /* Three boxes of half width r have variance r(r+1); sigma is half the radius. */
    const double sigma = radius * 0.5;
    int r = (int)lrint((sqrt(1 + 4 * sigma * sigma) - 1) / 2);
    if (r < 1) r = 1;
    doc_rect b;
    uint8_t *cov = read_box(d, 3 * r + 1, &b);
    if (!cov) return false;
    doc_sel_flat(d, cov);
    const int w = (int)(b.x1 - b.x0), h = (int)(b.y1 - b.y0), m = w > h ? w : h;
    uint8_t *p = (uint8_t *)malloc((size_t)m), *q = (uint8_t *)malloc((size_t)m);
    if (!p || !q) {
        free(p);
        free(q);
        free(cov);
        return false;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *row = cov + (size_t)(b.y0 + y) * (size_t)d->w + (size_t)b.x0;
        box_line(row, p, w, r, d->wrap);
        box_line(p, q, w, r, d->wrap);
        box_line(q, row, w, r, d->wrap);
    }
    for (int x = 0; x < w; x++) {
        uint8_t *col = cov + (size_t)b.y0 * (size_t)d->w + (size_t)(b.x0 + x);
        for (int y = 0; y < h; y++) p[y] = col[(size_t)y * (size_t)d->w];
        box_line(p, q, h, r, d->wrap);
        box_line(q, p, h, r, d->wrap);
        box_line(p, q, h, r, d->wrap);
        for (int y = 0; y < h; y++) col[(size_t)y * (size_t)d->w] = q[y];
    }
    free(p);
    free(q);
    return set_selection(d, cov, "Feather selection");
}

/* ---- using it ---- */

typedef struct clear_ctx {
    ie_doc *d;
    ie_tile_store *s;
    bool mask, ok;
    ie_tile_key *keys;
    size_t n;
} clear_ctx;
static void key_visit(ie_tile_key k, const ie_tile *t, void *user) {
    clear_ctx *c = (clear_ctx *)user;
    (void)t;
    c->keys[c->n++] = k;
}

/* Remove the selected part of px's tiles inside the open transaction. */
static bool clear_px(ie_doc *d, layer_px *px, bool mask) {
    clear_ctx c = { d, px->store, mask, true, NULL, 0 };
    if (mask) { /* hide: also where there is no tile yet */
        for (int ty = 0; ty < d->ny; ty++)
            for (int tx = 0; tx < d->nx; tx++) {
                const uint8_t *s = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
                if (d->sel && !s) continue;
                uint8_t *o = (uint8_t *)ie_undo_write_tile(d->undo, px->store, ie_key(0, tx, ty));
                if (!o) return false;
                for (int i = 0; i < IE_TILE_PIXELS; i++) {
                    const int k = s ? s[i] : 255;
                    if (k > o[i]) o[i] = (uint8_t)k;
                }
                doc_invalidate_tile(d, tx, ty);
            }
        return true;
    }
    c.keys = (ie_tile_key *)malloc((ie_tile_store_count(px->store) + 1) * sizeof *c.keys);
    if (!c.keys) return false;
    ie_tile_store_foreach(px->store, key_visit, &c);
    const size_t bpp = ie_format_bpp(d->fmt);
    for (size_t t = 0; c.ok && t < c.n; t++) {
        const uint8_t *s = d->sel ? doc_sel_tile(d, c.keys[t].tx, c.keys[t].ty) : NULL;
        if (d->sel && !s) continue;
        uint8_t *o = (uint8_t *)ie_undo_write_tile(d->undo, px->store, c.keys[t]);
        if (!o) {
            c.ok = false;
            break;
        }
        if (!s)
            memset(o, 0, IE_TILE_PIXELS * bpp);
        else
            for (size_t i = 0; i < IE_TILE_PIXELS; i++)
                if (s[i]) (void)px_scaled(bpp, o + i * bpp, o + i * bpp, 255u - s[i]);
        doc_invalidate_tile(d, c.keys[t].tx, c.keys[t].ty);
    }
    free(c.keys);
    return c.ok;
}

bool doc_do_clear_selected(ie_doc *d) {
    if (!ready(d)) return false;
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px) return false;
    if (d->space) {
        const bool mask = target == IE_TARGET_MASK;
        layer_px *n = mask     ? space_hide(d, px, d->sel)
                      : d->sel ? space_selected(d, px, d->sel, true)
                               : doc_px_new(d->fmt);
        if (!n || !doc_edit_begin(d, mask ? "Hide selected" : "Clear")) {
            doc_px_unref(n);
            return false;
        }
        layer_item *it = &d->list.items[d->list.active];
        doc_invalidate_entry(d, d->list.active);
        doc_px_unref(px);
        *(mask ? &it->mask : &it->px) = n;
        doc_invalidate_entry(d, d->list.active);
        return doc_edit_commit(d);
    }
    ie_undo_begin(d->undo, target == IE_TARGET_MASK ? "Hide selected" : "Clear");
    if (!clear_px(d, px, target == IE_TARGET_MASK)) {
        ie_undo_cancel(d->undo);
        return false;
    }
    ie_undo_end(d->undo);
    return true;
}

static void narrow(space_rect *r, const space_rect *q) {
    r->x0 = fmax(r->x0, q->x0);
    r->y0 = fmax(r->y0, q->y0);
    r->x1 = fmin(r->x1, q->x1);
    r->y1 = fmin(r->y1, q->y1);
}

/* As it looks at the view's level. Areas beyond the largest image size are cut
 * down to what is in view. */
static uint8_t *space_copy(ie_doc *d, bool whole_picture, ie_format fmt, int *x, int *y, int *w, int *h) {
    space_rect r = { 1e18, 1e18, -1e18, -1e18 }, q;
    for (int i = 0; i < d->list.count; i++) {
        if ((!whole_picture && i != d->list.active) || !space_bounds(d, d->list.items[i].px, &q)) continue;
        r.x0 = fmin(r.x0, q.x0);
        r.y0 = fmin(r.y0, q.y0);
        r.x1 = fmax(r.x1, q.x1);
        r.y1 = fmax(r.y1, q.y1);
    }
    if (d->sel && !d->sel->outside) {
        if (!space_bounds(d, d->sel, &q)) return NULL;
        narrow(&r, &q);
    }
    if (!(r.x0 < r.x1 && r.y0 < r.y1)) return NULL;
    if (r.x1 - r.x0 > IE_DOC_MAX_SIDE - 1 || r.y1 - r.y0 > IE_DOC_MAX_SIDE - 1 ||
        (r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1) > IE_DOC_MAX_PIXELS) {
        int v[4];
        if (!space_view_rect(d, &v[0], &v[1], &v[2], &v[3])) return NULL;
        q = (space_rect){ v[0], v[1], (double)v[0] + v[2], (double)v[1] + v[3] };
        narrow(&r, &q);
        if (!(r.x0 < r.x1 && r.y0 < r.y1)) return NULL;
    }
    if (!(r.x0 > -1e8 && r.y0 > -1e8 && r.x1 < 1e8 && r.y1 < 1e8)) return NULL;
    *x = (int)floor(r.x0);
    *y = (int)floor(r.y0);
    *w = (int)ceil(r.x1) - *x;
    *h = (int)ceil(r.y1) - *y;
    const size_t n = (size_t)*w * (size_t)*h;
    const size_t bpp = ie_format_bpp(fmt);
    uint8_t *out = (uint8_t *)malloc(n * bpp), *s = d->sel ? (uint8_t *)malloc(n) : NULL;
    bool ok = out &&
              space_read(d, whole_picture ? NULL : d->list.items[d->list.active].px, doc_frame(d), *x, *y, *w, *h, fmt,
                         out) &&
              (!d->sel || (s && space_read(d, d->sel, doc_frame(d), *x, *y, *w, *h, IE_FMT_A8, s)));
    bool any = false;
    for (size_t i = 0; ok && i < n; i++) any |= px_scaled(bpp, out + i * bpp, out + i * bpp, s ? s[i] : 255u);
    free(s);
    if (any) return out;
    free(out);
    return NULL;
}

uint8_t *ie_doc_copy_selected(ie_doc *d, bool whole_picture, int *x, int *y, int *w, int *h) {
    const ie_channel ch = whole_picture ? d->channel : ie_doc_layer_channel(d, d->list.active < 0 ? 0 : d->list.active);
    if (d->list.active < 0 || !doc_managed(d, ch))
        return (uint8_t *)ie_doc_copy_selected_px(d, whole_picture, IE_FMT_RGBA8, x, y, w, h);
    const size_t bpp = ie_format_bpp(d->fmt);
    uint8_t *own = (uint8_t *)ie_doc_copy_selected_px(d, whole_picture, d->fmt, x, y, w, h);
    uint8_t *out = own ? (uint8_t *)malloc((size_t)*w * (size_t)*h * 4) : NULL;
    for (int r = 0; out && r < *h; r++)
        doc_out_srgb(d, ch, IE_FMT_RGBA8, out + (size_t)r * (size_t)*w * 4, d->fmt, own + (size_t)r * (size_t)*w * bpp,
                     (size_t)*w, 0, r);
    free(own);
    return out;
}

void *ie_doc_copy_selected_px(ie_doc *d, bool whole_picture, ie_format fmt, int *x, int *y, int *w, int *h) {
    if (!colour_format(fmt) || d->list.active < 0 || !ready(d)) return NULL;
    if (d->space) return space_copy(d, whole_picture, fmt, x, y, w, h);
    int x0 = 0, y0 = 0, x1 = d->w, y1 = d->h;
    if (d->sel && !ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1)) return NULL;
    const ie_tile_store *src = d->list.items[d->list.active].px->store;
    if (!whole_picture && ie_tile_store_count(src) == 0) return NULL;
    const size_t bpp = ie_format_bpp(fmt), W = (size_t)(x1 - x0);
    /* The view has 8 bits, so more than that has to be made again. */
    const bool again = whole_picture &&
                       ((fmt != IE_FMT_RGBA8 && d->fmt != IE_FMT_RGBA8) || !doc_plain_view(d, d->channel));
    ie_tile *own = again ? ie_tile_new(fmt) : NULL;
    if (again && !own) return NULL;
    uint8_t *out = (uint8_t *)calloc(W * (size_t)(y1 - y0), bpp);
    bool any = false;
    for (int ty = y0 / IE_TILE_SIZE; out && ty * IE_TILE_SIZE < y1; ty++)
        for (int tx = x0 / IE_TILE_SIZE; tx * IE_TILE_SIZE < x1; tx++) {
            const uint8_t *p = NULL, *s = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (d->sel && !s) continue;
            ie_format from = IE_FMT_RGBA8;
            if (own) {
                from = fmt;
                if (doc_compose(d, 0, d->list.count, ie_key(0, tx, ty), true, d->channel, false, fmt,
                                (void *)(uintptr_t)ie_tile_data(own)))
                    p = (const uint8_t *)ie_tile_data(own);
            } else if (whole_picture) {
                int budget = 1;
                if (!ie_doc_view_prepare(d, 0, tx, ty, &budget)) {
                    free(out);
                    return NULL;
                }
                p = ie_doc_view_tile(d, 0, tx, ty);
            } else {
                const ie_tile *t = ie_tile_store_get(src, ie_key(0, tx, ty));
                if (t) {
                    p = (const uint8_t *)ie_tile_data(t);
                    from = d->fmt;
                }
            }
            if (!p) continue;
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int ax = ox > x0 ? ox : x0, bx = x1 < ox + IE_TILE_SIZE ? x1 : ox + IE_TILE_SIZE;
            for (int py = oy > y0 ? oy : y0; py < y1 && py < oy + IE_TILE_SIZE; py++) {
                const size_t i = (size_t)(py - oy) * IE_TILE_SIZE + (size_t)(ax - ox);
                uint8_t *o = out + ((size_t)(py - y0) * W + (size_t)(ax - x0)) * bpp;
                px_to(fmt, o, from, p + i * ie_format_bpp(from), (size_t)(bx - ax), ax - ox, py - oy);
                for (size_t k = 0; k < (size_t)(bx - ax); k++, o += bpp)
                    any |= px_scaled(bpp, o, o, s ? s[i + k] : 255u);
            }
        }
    ie_tile_unref(own);
    if (!any) {
        free(out);
        return NULL;
    }
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return out;
}

bool doc_do_layer_from_selected(ie_doc *d, bool cut) {
    int x, y, w, h;
    const int a = d->list.active, base = ie_doc_clip_base(d, a);
    const int at = a < 0 ? 0 : doc_clip_top(d, base < 0 ? a : base) + 1; /* above what is clipped */
    if (a < 0 || (cut && d->list.items[a].kind != IE_LAYER_RASTER)) return false;
    if (d->space) { /* with all detail, not just what this level shows */
        layer_px *from = d->list.items[a].px, *all = NULL, *rest = NULL;
        if (!ready(d)) return false;
        if (!d->sel) {
            if (!(all = doc_px_new(IE_FMT_A8))) return false;
            all->outside = 255;
        }
        layer_px *px = space_selected(d, from, d->sel ? d->sel : all, false);
        if (px && cut) rest = space_selected(d, from, d->sel ? d->sel : all, true);
        doc_px_unref(all);
        if (!px || (cut && !rest) || ie_tile_store_count(px->store) == 0 ||
            !doc_edit_begin(d, cut ? "Cut to new layer" : "Copy to new layer")) {
            doc_px_unref(px);
            doc_px_unref(rest);
            return false;
        }
        layer_item it = doc_item_new(px, IE_LAYER_RASTER, cut ? "Cut" : "Copy");
        it.depth = d->list.items[a].depth;
        if (cut) {
            doc_px_unref(from);
            d->list.items[a].px = rest;
        }
        if (!doc_list_insert(&d->list, at, &it)) {
            doc_px_unref(px);
            return doc_edit_abort(d);
        }
        d->list.active = at;
        d->edit_mask = false;
        doc_invalidate_all(d);
        return doc_edit_commit(d);
    }
    void *p = ie_doc_copy_selected_px(d, false, d->fmt, &x, &y, &w, &h);
    layer_px *px = p ? doc_px_new(d->fmt) : NULL;
    if (!px || !doc_px_fill(d, px, x, y, w, h, d->fmt, p) ||
        !doc_edit_begin(d, cut ? "Cut to new layer" : "Copy to new layer")) {
        free(p);
        doc_px_unref(px);
        return false;
    }
    free(p);
    layer_item it = doc_item_new(px, IE_LAYER_RASTER, cut ? "Cut" : "Copy");
    it.depth = d->list.items[a].depth;
    if (cut && !clear_px(d, d->list.items[a].px, false)) {
        doc_px_unref(px);
        return doc_edit_abort(d);
    }
    if (!doc_list_insert(&d->list, at, &it)) {
        doc_px_unref(px);
        return doc_edit_abort(d);
    }
    d->list.active = at;
    d->edit_mask = false;
    doc_invalidate_entry(d, at);
    return doc_edit_commit(d);
}
