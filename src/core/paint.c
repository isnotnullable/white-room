/* SPDX-License-Identifier: MIT */
/* Brush, eraser, clone and flood fill, on pixels or on a layer mask.
 *
 * A stroke keeps a coverage buffer: each dab raises coverage to at least its
 * own value (max, not add), so overlapping dabs keep the brush profile and
 * the stroke opacity is a true limit. The layer is always recomputed from the
 * pixels before the stroke plus the coverage, never painted twice.
 * Paths are smoothed with quadratic Beziers through segment midpoints.
 * Written from first principles. */
#include "doc_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct touched {        /* one per document tile */
    ie_tile *base;              /* pixels before the stroke, NULL = empty */
    ie_tile *cover;             /* A16 coverage */
    bool     used;              /* recorded in the undo transaction */
    int      x0, y0, x1, y1;    /* dirty rectangle in the tile; x0 >= x1 = clean */
} touched;

typedef struct pt { double x, y; float p; } pt;

struct stroke {
    ie_brush       brush;
    ie_tile_store *store;
    bool           mask;        /* the store is a mask: A8, how much is hidden */
    touched       *tiles;
    pt             prev, mid;   /* last input point, end of the drawn curve */
    pt             last_dab;
    double         carry;       /* distance travelled since the last dab */
    int            points;
};

static float clamp01(float v) { return v >= 0.0f ? (v > 1.0f ? 1.0f : v) : 0.0f; }

bool ie_doc_in_stroke(const ie_doc *d) { return d->stroke != NULL; }

static void stamp(ie_doc *d, stroke *s, pt c) {
    const float pr = clamp01(c.p);
    float size = s->brush.size * (s->brush.pressure_size ? pr : 1.0f);
    float peak = s->brush.pressure_opacity ? pr : 1.0f;
    if (size < 1.0f) { peak *= size * size; size = 1.0f; }   /* thinner than a pixel = fainter */
    const float r = size * 0.5f;
    const float outer = r + 0.5f;
    float inner = r * s->brush.hardness;
    if (inner > r - 0.5f) inner = r - 0.5f;                  /* always one antialiased pixel */
    const uint16_t top = (uint16_t)lrintf(peak * 65535.0f);
    if (top == 0) return;

    /* Pixel centres are at +0.5. Compare as double first: the point may be
     * far outside the canvas. */
    double fx0 = floor(c.x - outer), fy0 = floor(c.y - outer);
    double fx1 = ceil(c.x + outer), fy1 = ceil(c.y + outer);
    if (!(fx1 > 0 && fy1 > 0 && fx0 < d->w && fy0 < d->h)) return;
    const int x0 = fx0 > 0 ? (int)fx0 : 0, y0 = fy0 > 0 ? (int)fy0 : 0;
    const int x1 = fx1 < d->w ? (int)fx1 : d->w, y1 = fy1 < d->h ? (int)fy1 : d->h;
    const float inner2 = inner * inner, outer2 = outer * outer, band = 1.0f / (outer - inner);

    for (int ty = y0 / IE_TILE_SIZE; ty * IE_TILE_SIZE < y1; ty++) {
        for (int tx = x0 / IE_TILE_SIZE; tx * IE_TILE_SIZE < x1; tx++) {
            touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
            if (!t->cover && !(t->cover = ie_tile_new(IE_FMT_A16))) continue;
            uint16_t *cov = (uint16_t *)(uintptr_t)ie_tile_data(t->cover);
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int ax = x0 > ox ? x0 - ox : 0, ay = y0 > oy ? y0 - oy : 0;
            const int bx = x1 - ox < IE_TILE_SIZE ? x1 - ox : IE_TILE_SIZE;
            const int by = y1 - oy < IE_TILE_SIZE ? y1 - oy : IE_TILE_SIZE;
            for (int y = ay; y < by; y++) {
                const float dy = (float)((double)(oy + y) + 0.5 - c.y);
                uint16_t *row = cov + (size_t)y * IE_TILE_SIZE;
                for (int x = ax; x < bx; x++) {
                    const float dx = (float)((double)(ox + x) + 0.5 - c.x);
                    const float q = dx * dx + dy * dy;
                    if (q >= outer2) continue;
                    uint16_t v = top;
                    if (q > inner2) {
                        float k = (outer - sqrtf(q)) * band;          /* 0 at the rim */
                        k = k * k * (3.0f - 2.0f * k);
                        v = (uint16_t)(k * peak * 65535.0f + 0.5f);
                    }
                    if (v > row[x]) row[x] = v;
                }
            }
            if (t->x0 >= t->x1) { t->x0 = ax; t->y0 = ay; t->x1 = bx; t->y1 = by; }
            else {
                if (ax < t->x0) t->x0 = ax;
                if (ay < t->y0) t->y0 = ay;
                if (bx > t->x1) t->x1 = bx;
                if (by > t->y1) t->y1 = by;
            }
        }
    }
}

/* The pixels before the stroke, wherever they are now. */
static const uint8_t *before_tile(const ie_doc *d, const stroke *s, int64_t tx, int64_t ty) {
    const ie_tile *t;
    if (tx >= 0 && ty >= 0 && tx < d->nx && ty < d->ny && s->tiles[ty * d->nx + tx].used) t = s->tiles[ty * d->nx + tx].base;
    else t = ie_tile_store_get(s->store, ie_key(0, tx, ty));
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

/* How much is hidden where paint of this colour ends up: light shows, dark hides. */
static float hides(const uint8_t rgb[3]) { return 255.0f - (0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2]); }

/* Recompute the layer inside each dirty rectangle. */
static void resolve(ie_doc *d, stroke *s) {
    const float *lin = ie_srgb8_to_linear_table();
    const uint8_t *enc = ie_linear_to_srgb8_table();
    const float cr = lin[s->brush.rgb[0]], cg = lin[s->brush.rgb[1]], cb = lin[s->brush.rgb[2]];
    const float scale = s->brush.opacity / 65535.0f;
    const float to_hide = s->brush.erase ? 255.0f : hides(s->brush.rgb);
    for (int ty = 0; ty < d->ny; ty++) {
        for (int tx = 0; tx < d->nx; tx++) {
            touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
            if (t->x0 >= t->x1) continue;
            const ie_tile_key k = ie_key(0, tx, ty);
            const int x0 = t->x0, y0 = t->y0, x1 = t->x1, y1 = t->y1;
            t->x0 = t->x1 = 0;
            const uint16_t *cov = (const uint16_t *)ie_tile_data(t->cover);
            const uint8_t *sel = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (d->sel && !sel) continue;                          /* nothing selected here */
            if (!t->used) {
                const ie_tile *cur = ie_tile_store_get(s->store, k);
                bool any = false;
                for (int y = y0; y < y1 && !any; y++)
                    for (int x = x0; x < x1 && !any; x++) any = cov[y * IE_TILE_SIZE + x] != 0;
                if (!any || (!cur && s->brush.erase && !s->mask)) continue;    /* nothing changes here */
                ie_tile *base = ie_tile_ref((ie_tile *)(uintptr_t)cur);
                if (!ie_undo_write_tile(d->undo, s->store, k)) { ie_tile_unref(base); continue; }
                t->base = base;
                t->used = true;
            }
            uint8_t *out = (uint8_t *)ie_tile_store_write(s->store, k);
            if (!out) continue;
            const uint8_t *base = t->base ? (const uint8_t *)ie_tile_data(t->base) : NULL;
            int64_t from_tx = INT64_MIN, from_ty = 0;              /* clone: the tile `from` belongs to */
            const uint8_t *from = NULL;
            for (int y = y0; y < y1; y++) {
                for (int x = x0; x < x1; x++) {
                    const size_t i = (size_t)y * IE_TILE_SIZE + (size_t)x;
                    if (cov[i] == 0) continue;
                    const float a = (float)cov[i] * scale * (sel ? (float)sel[i] / 255.0f : 1.0f);
                    if (s->mask) {
                        const float v = base ? base[i] : 0.0f;
                        out[i] = (uint8_t)lrintf(v + (to_hide - v) * a);
                        continue;
                    }
                    uint8_t *o = out + i * 4;
                    uint8_t b[4] = { 0, 0, 0, 0 };
                    if (base) memcpy(b, base + i * 4, 4);
                    const float ab = (float)b[3] / 255.0f;
                    if (s->brush.erase) {
                        o[3] = (uint8_t)lrintf((float)b[3] * (1.0f - a));
                        if (o[3]) memcpy(o, b, 3); else memset(o, 0, 3);
                        continue;
                    }
                    float pr = cr, pg = cg, pb = cb, pa = a;
                    if (s->brush.clone) {
                        const int64_t sx = (int64_t)tx * IE_TILE_SIZE + x + s->brush.clone_dx;
                        const int64_t sy = (int64_t)ty * IE_TILE_SIZE + y + s->brush.clone_dy;
                        const int64_t qx = ie_floordiv(sx, IE_TILE_SIZE), qy = ie_floordiv(sy, IE_TILE_SIZE);
                        if (qx != from_tx || qy != from_ty) { from = before_tile(d, s, qx, qy); from_tx = qx; from_ty = qy; }
                        const uint8_t *c = from ? from + ((sy - qy * IE_TILE_SIZE) * IE_TILE_SIZE + (sx - qx * IE_TILE_SIZE)) * 4 : NULL;
                        if (!c || !c[3]) { memcpy(o, b, 4); continue; }
                        pr = lin[c[0]]; pg = lin[c[1]]; pb = lin[c[2]];
                        pa = a * (float)c[3] / 255.0f;
                    }
                    const float kb = ab * (1.0f - pa), ao = pa + kb;
                    const uint8_t oa = (uint8_t)lrintf(ao * 255.0f);
                    if (oa == 0) { memcpy(o, b, 4); continue; }
                    const float inv = 65535.0f / ao;
                    o[0] = enc[(int)fminf((pr * pa + lin[b[0]] * kb) * inv + 0.5f, 65535.0f)];
                    o[1] = enc[(int)fminf((pg * pa + lin[b[1]] * kb) * inv + 0.5f, 65535.0f)];
                    o[2] = enc[(int)fminf((pb * pa + lin[b[2]] * kb) * inv + 0.5f, 65535.0f)];
                    o[3] = oa;
                }
            }
            doc_invalidate_tile(d, tx, ty);
        }
    }
}

static double dab_spacing(const stroke *s, float p) {
    double size = s->brush.size * (s->brush.pressure_size ? clamp01(p) : 1.0f);
    double gap = size * 0.05;
    return gap > 0.5 ? gap : 0.5;
}

/* Walk a straight piece from last_dab's track end to `to`, placing dabs. */
static void walk(ie_doc *d, stroke *s, pt from, pt to) {
    const double dx = to.x - from.x, dy = to.y - from.y;
    const double len = sqrt(dx * dx + dy * dy);
    double at = 0.0;
    while (len > 0.0) {
        double step = dab_spacing(s, s->last_dab.p) - s->carry;
        if (step < 0.0) step = 0.0;
        if (at + step > len) break;
        at += step;
        const double f = at / len;
        pt c = { from.x + dx * f, from.y + dy * f, from.p + (to.p - from.p) * (float)f };
        stamp(d, s, c);
        s->last_dab = c;
        s->carry = 0.0;
    }
    s->carry += len - at;
}

static void curve(ie_doc *d, stroke *s, pt a, pt ctrl, pt b) {
    const double len = hypot(ctrl.x - a.x, ctrl.y - a.y) + hypot(b.x - ctrl.x, b.y - ctrl.y);
    int n = (int)(len / 4.0) + 1;
    if (n > 64) n = 64;
    pt prev = a;
    for (int i = 1; i <= n; i++) {
        const double t = (double)i / n, u = 1.0 - t;
        pt q = { u * u * a.x + 2 * u * t * ctrl.x + t * t * b.x,
                 u * u * a.y + 2 * u * t * ctrl.y + t * t * b.y,
                 (float)(u * u * a.p + 2 * u * t * ctrl.p + t * t * b.p) };
        walk(d, s, prev, q);
        prev = q;
    }
}

/* Input far outside the canvas adds nothing but would cost time. */
static pt limit(const ie_doc *d, const stroke *s, double x, double y, float p) {
    const double m = 2.0 * s->brush.size + 4096.0;
    pt c = { x, y, p };
    if (!(c.x > -m)) c.x = -m;
    if (!(c.y > -m)) c.y = -m;
    if (c.x > d->w + m) c.x = d->w + m;
    if (c.y > d->h + m) c.y = d->h + m;
    return c;
}

bool ie_doc_stroke_begin(ie_doc *d, const ie_brush *b, double x, double y, float pressure) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px || (b->clone && target != IE_TARGET_PIXELS)) return false;
    stroke *s = (stroke *)calloc(1, sizeof *s);
    if (!s) return false;
    s->tiles = (touched *)calloc((size_t)d->nx * (size_t)d->ny, sizeof(touched));
    if (!s->tiles) { free(s); return false; }
    s->brush = *b;
    s->brush.size = b->size >= 1.0f ? (b->size > 4096.0f ? 4096.0f : b->size) : 1.0f;
    s->brush.hardness = clamp01(b->hardness);
    s->brush.opacity = clamp01(b->opacity);
    if (b->erase) s->brush.clone = false;
    s->store = px->store;
    s->mask = target == IE_TARGET_MASK;
    s->prev = s->mid = s->last_dab = limit(d, s, x, y, pressure);
    s->points = 1;
    d->stroke = s;
    ie_undo_begin(d->undo, s->mask ? "Paint mask" : b->erase ? "Erase" : b->clone ? "Clone" : "Brush stroke");
    stamp(d, s, s->prev);
    resolve(d, s);
    return true;
}

void ie_doc_stroke_to(ie_doc *d, double x, double y, float pressure) {
    stroke *s = d->stroke;
    if (!s) return;
    const pt c = limit(d, s, x, y, pressure);
    if (c.x == s->prev.x && c.y == s->prev.y) return;
    const pt m = { (s->prev.x + c.x) * 0.5, (s->prev.y + c.y) * 0.5, (s->prev.p + c.p) * 0.5f };
    curve(d, s, s->mid, s->prev, m);
    s->mid = m;
    s->prev = c;
    s->points++;
    resolve(d, s);
}

void doc_stroke_free(ie_doc *d) {
    stroke *s = d->stroke;
    if (!s) return;
    for (size_t i = 0; i < (size_t)d->nx * (size_t)d->ny; i++) {
        ie_tile_unref(s->tiles[i].base);
        ie_tile_unref(s->tiles[i].cover);
    }
    free(s->tiles);
    free(s);
    d->stroke = NULL;
}

void ie_doc_stroke_end(ie_doc *d) {
    stroke *s = d->stroke;
    if (!s) return;
    if (s->points > 1) {
        walk(d, s, s->mid, s->prev);
        stamp(d, s, s->prev);
        resolve(d, s);
    }
    doc_stroke_free(d);
    ie_undo_end(d->undo);
}

void ie_doc_stroke_cancel(ie_doc *d) {
    if (!d->stroke) return;
    doc_stroke_free(d);
    ie_undo_cancel(d->undo);
}

/* ---- flood fill ---- */

typedef struct span { int x0, x1, y; } span;     /* [x0, x1) */
typedef struct span_stack { span *v; size_t n, cap; bool failed; } span_stack;

static void push(span_stack *st, int x0, int x1, int y) {
    if (st->n == st->cap) {
        size_t cap = st->cap ? st->cap * 2 : 1024;
        span *v = (span *)realloc(st->v, cap * sizeof *v);
        if (!v) { st->failed = true; return; }
        st->v = v; st->cap = cap;
    }
    st->v[st->n++] = (span){ x0, x1, y };
}

bool doc_similar(const uint8_t *a, const uint8_t *b, int tol) {
    if (a[3] == 0 && b[3] == 0) return true;     /* colour of clear pixels is meaningless */
    for (int c = 0; c < 4; c++) if (abs((int)a[c] - (int)b[c]) > tol) return false;
    return true;
}

/* Scanline fill: each popped range is searched for unfilled runs, each run is
 * extended both ways and its neighbours above and below queued. */
bool doc_flood(int w, int h, const uint8_t *img, int x, int y, int tolerance, uint8_t *hit) {
    const size_t W = (size_t)w;
    span_stack st;
    memset(&st, 0, sizeof st);
    uint8_t seed[4];
    memcpy(seed, img + ((size_t)y * W + (size_t)x) * 4, 4);
#define OPEN(px, py) (!hit[(size_t)(py) * W + (size_t)(px)] && \
                      doc_similar(img + ((size_t)(py) * W + (size_t)(px)) * 4, seed, tolerance))
    push(&st, x, x + 1, y);
    while (st.n && !st.failed) {
        const span s = st.v[--st.n];
        for (int i = s.x0; i < s.x1;) {
            if (!OPEN(i, s.y)) { i++; continue; }
            int a = i, b = i + 1;
            while (a > 0 && OPEN(a - 1, s.y)) a--;
            while (b < w && OPEN(b, s.y)) b++;
            memset(hit + (size_t)s.y * W + (size_t)a, 1, (size_t)(b - a));
            if (s.y > 0)     push(&st, a, b, s.y - 1);
            if (s.y + 1 < h) push(&st, a, b, s.y + 1);
            i = b;
        }
    }
#undef OPEN
    free(st.v);
    return !st.failed;
}

/* ---- painting an area ---- */

bool doc_paint(ie_doc *d, const char *label, const uint8_t *cover, doc_shade_fn shade, void *user) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px) return false;
    const size_t bpp = target == IE_TARGET_MASK ? 1 : 4;
    bool ok = true;
    ie_undo_begin(d->undo, label);
    for (int ty = 0; ok && ty < d->ny; ty++) {
        for (int tx = 0; ok && tx < d->nx; tx++) {
            const uint8_t *sel = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (d->sel && !sel) continue;
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int w = d->w - ox < IE_TILE_SIZE ? d->w - ox : IE_TILE_SIZE;
            const int h = d->h - oy < IE_TILE_SIZE ? d->h - oy : IE_TILE_SIZE;
            uint8_t *out = NULL, line[IE_TILE_SIZE * 4];
            for (int y = 0; ok && y < h; y++) {
                const uint8_t *cv = cover ? cover + (size_t)(oy + y) * (size_t)d->w + (size_t)ox : NULL;
                const uint8_t *sl = sel ? sel + (size_t)y * IE_TILE_SIZE : NULL;
                int a = 0, b = w;
                while (a < b && ((cv && !cv[a]) || (sl && !sl[a]))) a++;
                while (b > a && ((cv && !cv[b - 1]) || (sl && !sl[b - 1]))) b--;
                if (a == b) continue;
                if (!out && !(out = (uint8_t *)ie_undo_write_tile(d->undo, px->store, ie_key(0, tx, ty)))) { ok = false; break; }
                shade(user, ox + a, oy + y, b - a, line);
                for (int x = a; x < b; x++) {
                    const uint8_t *c = line + (x - a) * 4;
                    const float k = (cv ? (float)cv[x] / 255.0f : 1.0f) * (sl ? (float)sl[x] / 255.0f : 1.0f);
                    uint8_t *o = out + ((size_t)y * IE_TILE_SIZE + (size_t)x) * bpp;
                    if (k <= 0.0f || c[3] == 0) continue;
                    if (target == IE_TARGET_MASK)
                        *o = (uint8_t)lrintf((float)*o + (hides(c) - (float)*o) * k * (float)c[3] / 255.0f);
                    else if (k >= 1.0f && c[3] == 255) memcpy(o, c, 4);
                    else {
                        float dst[4], src[4];
                        ie_rgba8_to_f32(dst, o, 1);
                        ie_rgba8_to_f32(src, c, 1);
                        ie_composite_span(dst, src, 1, IE_BLEND_NORMAL, k);
                        ie_f32_to_rgba8(o, dst, 1);
                    }
                }
            }
            if (out) doc_invalidate_tile(d, tx, ty);
        }
    }
    if (ok) ie_undo_end(d->undo); else ie_undo_cancel(d->undo);
    return ok;
}

static void shade_solid(void *user, int x, int y, int n, uint8_t *rgba) {
    (void)x; (void)y;
    for (int i = 0; i < n; i++) memcpy(rgba + i * 4, user, 4);
}

bool ie_doc_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance) {
    if (doc_busy(d) || x < 0 || y < 0 || x >= d->w || y >= d->h) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px) return false;
    if (rgba[3] == 0) return true;
    const size_t W = (size_t)d->w, H = (size_t)d->h;
    uint8_t *img = (uint8_t *)malloc(W * H * 4);
    uint8_t *hit = (uint8_t *)calloc(W, H);
    if (!img || !hit) { free(img); free(hit); return false; }
    if (target == IE_TARGET_PIXELS) {
        for (int ty = 0; ty < d->ny; ty++)
            for (int tx = 0; tx < d->nx; tx++)
                doc_copy_tile_out(d, ie_tile_store_get(px->store, ie_key(0, tx, ty)), tx, ty, img);
    } else {
        for (int py = 0; py < d->h; py++) for (int qx = 0; qx < d->w; qx += IE_TILE_SIZE) {
            const ie_tile *t = ie_tile_store_get(px->store, ie_key(0, qx / IE_TILE_SIZE, py / IE_TILE_SIZE));
            const uint8_t *m = t ? (const uint8_t *)ie_tile_data(t) + (size_t)(py % IE_TILE_SIZE) * IE_TILE_SIZE : NULL;
            for (int i = 0; i < IE_TILE_SIZE && qx + i < d->w; i++) {
                uint8_t *o = img + ((size_t)py * W + (size_t)(qx + i)) * 4;
                o[0] = o[1] = o[2] = m ? m[i] : 0;
                o[3] = 255;
            }
        }
    }
    bool ok = doc_flood(d->w, d->h, img, x, y, tolerance, hit);
    free(img);
    for (size_t i = 0; ok && i < W * H; i++) if (hit[i]) hit[i] = 255;
    uint8_t c[4];
    memcpy(c, rgba, 4);
    ok = ok && doc_paint(d, "Fill", hit, shade_solid, c);
    free(hit);
    return ok;
}

/* ---- gradient ---- */

typedef struct grad { ie_gradient g; double dx, dy, inv; } grad;

static void shade_gradient(void *user, int x, int y, int n, uint8_t *rgba) {
    const grad *q = (const grad *)user;
    const ie_gradient *g = &q->g;
    /* Colours mix premultiplied, so fading to clear does not turn grey. They
     * mix as sRGB values because equal steps there look even. */
    const float af = (float)g->from[3] * g->opacity, at = (float)g->to[3] * g->opacity;
    for (int i = 0; i < n; i++) {
        const double px = x + i + 0.5 - g->x0, py = y + 0.5 - g->y0;
        double t = g->shape == IE_GRADIENT_RADIAL ? sqrt((px * px + py * py) * q->inv) : (px * q->dx + py * q->dy) * q->inv;
        if (g->shape == IE_GRADIENT_MIRROR) t = fabs(t);
        const float k = clamp01((float)t), a = af + (at - af) * k;
        /* Less than one step of noise hides the bands of 8-bit colour. */
        uint32_t r = (uint32_t)(x + i) * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u;
        r ^= r >> 15; r *= 0x2C1B3C6Du; r ^= r >> 12;
        const float noise = (float)(r >> 8) / 16777216.0f;
        for (int c = 0; c < 3; c++) {
            const float v = a > 0 ? (g->from[c] * af * (1 - k) + g->to[c] * at * k) / a : 0;
            rgba[i * 4 + c] = (uint8_t)fminf(v + noise, 255.0f);
        }
        rgba[i * 4 + 3] = (uint8_t)fminf(a + noise, 255.0f);
    }
}

bool ie_doc_gradient(ie_doc *d, const ie_gradient *g) {
    grad q;
    q.g = *g;
    q.g.opacity = clamp01(g->opacity);
    q.dx = g->x1 - g->x0; q.dy = g->y1 - g->y0;
    const double len2 = q.dx * q.dx + q.dy * q.dy;
    if (!(len2 >= 1e-6 && len2 < 1e18)) return false;
    q.inv = 1.0 / len2;
    return doc_paint(d, "Gradient", NULL, shade_gradient, &q);
}
