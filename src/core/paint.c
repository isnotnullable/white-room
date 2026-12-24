/* SPDX-License-Identifier: MIT */
/* Brush, eraser and flood fill.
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

typedef struct before {         /* one per document tile and painted layer */
    ie_tile *base;              /* pixels before the stroke, NULL = empty */
    bool     used;              /* recorded in the undo transaction */
} before;

typedef struct target {         /* a layer the stroke paints on */
    ie_tile_store *store;
    ie_channel     channel;
    uint8_t        rgb[3];
    before        *tiles;
} target;

typedef struct touched {        /* one per document tile */
    ie_tile *cover;             /* A16 coverage */
    int      x0, y0, x1, y1;    /* dirty rectangle in the tile; x0 >= x1 = clean */
} touched;

typedef struct pt { double x, y; float p; } pt;

struct stroke {
    ie_brush       brush;
    target         on[IE_CH_COUNT + 1];
    int            count;       /* layers in on[] */
    bool           covered;     /* the caller supplies the coverage */
    touched       *tiles;
    pt             prev, mid;   /* last input point, end of the drawn curve */
    pt             last_dab;
    double         carry;       /* distance travelled since the last dab */
    int            points;
};

static float clamp01(float v) { return v >= 0.0f ? (v > 1.0f ? 1.0f : v) : 0.0f; }

bool ie_doc_in_stroke(const ie_doc *d) { return d->stroke != NULL; }

static void grow(touched *t, int x0, int y0, int x1, int y1) {
    if (t->x0 >= t->x1) { t->x0 = x0; t->y0 = y0; t->x1 = x1; t->y1 = y1; return; }
    if (x0 < t->x0) t->x0 = x0;
    if (y0 < t->y0) t->y0 = y0;
    if (x1 > t->x1) t->x1 = x1;
    if (y1 > t->y1) t->y1 = y1;
}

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
            grow(t, ax, ay, bx, by);
        }
    }
}

/* Recompute one layer inside a dirty rectangle of one tile. */
static void resolve_tile(ie_doc *d, const stroke *s, target *on, const touched *t, int tx, int ty) {
    const float *lin = ie_channel_decode_table(on->channel);
    const uint8_t *enc = ie_channel_encode_table(on->channel);
    const float cr = lin[on->rgb[0]], cg = lin[on->rgb[1]], cb = lin[on->rgb[2]];
    const float scale = s->brush.opacity / 65535.0f;
    const ie_tile_key k = ie_key(0, tx, ty);
    const uint16_t *cov = (const uint16_t *)ie_tile_data(t->cover);
    before *was = &on->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
    if (!was->used) {
        const ie_tile *cur = ie_tile_store_get(on->store, k);
        bool any = false;
        for (int y = t->y0; y < t->y1 && !any; y++)
            for (int x = t->x0; x < t->x1 && !any; x++) any = cov[y * IE_TILE_SIZE + x] != 0;
        if (!any || (!cur && s->brush.erase)) return;    /* nothing changes here */
        ie_tile *base = ie_tile_ref((ie_tile *)(uintptr_t)cur);
        if (!ie_undo_write_tile(d->undo, on->store, k)) { ie_tile_unref(base); return; }
        was->base = base;
        was->used = true;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(on->store, k);
    if (!out) return;
    const uint8_t *base = was->base ? (const uint8_t *)ie_tile_data(was->base) : NULL;
    for (int y = t->y0; y < t->y1; y++) {
        for (int x = t->x0; x < t->x1; x++) {
            const size_t i = (size_t)y * IE_TILE_SIZE + (size_t)x;
            if (cov[i] == 0) continue;
            const float a = (float)cov[i] * scale;
            uint8_t *o = out + i * 4;
            uint8_t b[4] = { 0, 0, 0, 0 };
            if (base) memcpy(b, base + i * 4, 4);
            const float ab = (float)b[3] / 255.0f;
            if (s->brush.erase) {
                o[3] = (uint8_t)lrintf((float)b[3] * (1.0f - a));
                if (o[3]) memcpy(o, b, 3); else memset(o, 0, 3);
                continue;
            }
            const float kb = ab * (1.0f - a), ao = a + kb;
            const uint8_t oa = (uint8_t)lrintf(ao * 255.0f);
            if (oa == 0) { memcpy(o, b, 4); continue; }
            const float inv = 65535.0f / ao;
            o[0] = enc[(int)fminf((cr * a + lin[b[0]] * kb) * inv + 0.5f, 65535.0f)];
            o[1] = enc[(int)fminf((cg * a + lin[b[1]] * kb) * inv + 0.5f, 65535.0f)];
            o[2] = enc[(int)fminf((cb * a + lin[b[2]] * kb) * inv + 0.5f, 65535.0f)];
            o[3] = oa;
        }
    }
}

/* Recompute every painted layer inside each dirty rectangle. */
static void resolve(ie_doc *d, stroke *s) {
    for (int ty = 0; ty < d->ny; ty++) {
        for (int tx = 0; tx < d->nx; tx++) {
            touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
            if (t->x0 >= t->x1) continue;
            for (int i = 0; i < s->count; i++) resolve_tile(d, s, &s->on[i], t, tx, ty);
            t->x0 = t->x1 = 0;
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

static void free_stroke(ie_doc *d, stroke *s) {
    const size_t n = (size_t)d->nx * (size_t)d->ny;
    for (int l = 0; l < s->count; l++) {
        for (size_t i = 0; i < n; i++) ie_tile_unref(s->on[l].tiles[i].base);
        free(s->on[l].tiles);
    }
    for (size_t i = 0; s->tiles && i < n; i++) ie_tile_unref(s->tiles[i].cover);
    free(s->tiles);
    free(s);
}

static bool add_target(ie_doc *d, stroke *s, int layer, const uint8_t rgb[3]) {
    layer_item *it = &d->list.items[layer];
    for (int i = 0; i < s->count; i++) if (s->on[i].store == it->px->store) return true;
    target *on = &s->on[s->count];
    on->tiles = (before *)calloc((size_t)d->nx * (size_t)d->ny, sizeof(before));
    if (!on->tiles) return false;
    on->store = it->px->store;
    on->channel = ie_channel_of_layer(it->props.name);
    memcpy(on->rgb, rgb, 3);
    s->count++;
    return true;
}

static bool open_stroke(ie_doc *d, const ie_brush *b, const char *label) {
    const int also = d->nalso;
    d->nalso = 0;
    if (d->stroke || d->list.active < 0) return false;
    ie_doc_commit_preview(d, NULL);
    stroke *s = (stroke *)calloc(1, sizeof *s);
    if (!s) return false;
    s->brush = *b;
    s->brush.size = b->size >= 1.0f ? (b->size > 4096.0f ? 4096.0f : b->size) : 1.0f;
    s->brush.hardness = clamp01(b->hardness);
    s->brush.opacity = clamp01(b->opacity);
    s->tiles = (touched *)calloc((size_t)d->nx * (size_t)d->ny, sizeof(touched));
    bool ok = s->tiles && add_target(d, s, d->list.active, b->rgb);
    for (int i = 0; ok && i < also; i++)
        if (d->also[i].layer >= 0 && d->also[i].layer < d->list.count) ok = add_target(d, s, d->also[i].layer, d->also[i].rgb);
    if (!ok) { free_stroke(d, s); return false; }
    d->stroke = s;
    ie_undo_begin(d->undo, label);
    return true;
}

void ie_doc_stroke_also(ie_doc *d, const ie_stroke_target *t, int count) {
    if (count < 0) count = 0;
    if (count > IE_CH_COUNT) count = IE_CH_COUNT;
    if (count) memcpy(d->also, t, (size_t)count * sizeof *t);
    d->nalso = count;
}

bool ie_doc_stroke_begin(ie_doc *d, const ie_brush *b, double x, double y, float pressure) {
    if (!open_stroke(d, b, b->erase ? "Erase" : "Brush stroke")) return false;
    stroke *s = d->stroke;
    s->prev = s->mid = s->last_dab = limit(d, s, x, y, pressure);
    s->points = 1;
    stamp(d, s, s->prev);
    resolve(d, s);
    return true;
}

bool ie_doc_cover_begin(ie_doc *d, const ie_brush *b, const char *label) {
    if (!open_stroke(d, b, label)) return false;
    d->stroke->covered = true;
    return true;
}

void ie_doc_cover_span(ie_doc *d, int x, int y, int n, const uint16_t *cover) {
    stroke *s = d->stroke;
    if (!s || !s->covered || y < 0 || y >= d->h) return;
    if (x < 0) { cover -= x; n += x; x = 0; }
    if (n > d->w - x) n = d->w - x;
    while (n > 0) {
        const int tx = x / IE_TILE_SIZE, ty = y / IE_TILE_SIZE, lx = x % IE_TILE_SIZE, ly = y % IE_TILE_SIZE;
        const int run = n < IE_TILE_SIZE - lx ? n : IE_TILE_SIZE - lx;
        touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
        if (t->cover || (t->cover = ie_tile_new(IE_FMT_A16))) {
            uint16_t *row = (uint16_t *)(uintptr_t)ie_tile_data(t->cover) + (size_t)ly * IE_TILE_SIZE + (size_t)lx;
            for (int i = 0; i < run; i++) if (cover[i] > row[i]) row[i] = cover[i];
            grow(t, lx, ly, lx + run, ly + 1);
        }
        x += run; cover += run; n -= run;
    }
}

void ie_doc_cover_flush(ie_doc *d) { if (d->stroke && d->stroke->covered) resolve(d, d->stroke); }

void ie_doc_stroke_to(ie_doc *d, double x, double y, float pressure) {
    stroke *s = d->stroke;
    if (!s || s->covered) return;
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
    if (d->stroke) free_stroke(d, d->stroke);
    d->stroke = NULL;
}

void ie_doc_stroke_end(ie_doc *d) {
    stroke *s = d->stroke;
    if (!s) return;
    if (s->covered) resolve(d, s);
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

static bool similar(const uint8_t *a, const uint8_t *b, int tol) {
    if (a[3] == 0 && b[3] == 0) return true;     /* colour of clear pixels is meaningless */
    for (int c = 0; c < 4; c++) if (abs((int)a[c] - (int)b[c]) > tol) return false;
    return true;
}

bool ie_doc_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance) {
    if (d->stroke || d->list.active < 0 || x < 0 || y < 0 || x >= d->w || y >= d->h) return false;
    if (rgba[3] == 0) return true;
    ie_doc_commit_preview(d, NULL);
    ie_tile_store *store = d->list.items[d->list.active].px->store;
    const ie_channel ch = ie_channel_of_layer(d->list.items[d->list.active].props.name);
    const size_t W = (size_t)d->w;
    uint8_t *img = (uint8_t *)malloc(W * (size_t)d->h * 4);
    uint8_t *hit = (uint8_t *)calloc(W, (size_t)d->h);
    span_stack st;
    memset(&st, 0, sizeof st);
    if (!img || !hit) { free(img); free(hit); return false; }
    for (int ty = 0; ty < d->ny; ty++)
        for (int tx = 0; tx < d->nx; tx++)
            doc_copy_tile_out(d, ie_tile_store_get(store, ie_key(0, tx, ty)), tx, ty, img);
    uint8_t seed[4];
    memcpy(seed, img + ((size_t)y * W + (size_t)x) * 4, 4);

#define OPEN(px, py) (!hit[(size_t)(py) * W + (size_t)(px)] && \
                      similar(img + ((size_t)(py) * W + (size_t)(px)) * 4, seed, tolerance))
    /* Scanline fill: each popped range is searched for unfilled runs, each
     * run is extended both ways and its neighbours above and below queued. */
    push(&st, x, x + 1, y);
    while (st.n && !st.failed) {
        const span s = st.v[--st.n];
        for (int i = s.x0; i < s.x1;) {
            if (!OPEN(i, s.y)) { i++; continue; }
            int a = i, b = i + 1;
            while (a > 0 && OPEN(a - 1, s.y)) a--;
            while (b < d->w && OPEN(b, s.y)) b++;
            memset(hit + (size_t)s.y * W + (size_t)a, 1, (size_t)(b - a));
            if (s.y > 0)        push(&st, a, b, s.y - 1);
            if (s.y + 1 < d->h) push(&st, a, b, s.y + 1);
            i = b;
        }
    }
#undef OPEN
    free(st.v);
    bool ok = !st.failed;
    if (ok) {
        ie_undo_begin(d->undo, "Fill");
        for (int ty = 0; ok && ty < d->ny; ty++) {
            for (int tx = 0; ok && tx < d->nx; tx++) {
                const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
                uint8_t *out = NULL;
                for (int py = oy; ok && py < oy + IE_TILE_SIZE && py < d->h; py++) {
                    for (int px = ox; px < ox + IE_TILE_SIZE && px < d->w; px++) {
                        if (!hit[(size_t)py * W + (size_t)px]) continue;
                        if (!out) {
                            out = (uint8_t *)ie_undo_write_tile(d->undo, store, ie_key(0, tx, ty));
                            if (!out) { ok = false; break; }
                        }
                        uint8_t *o = out + ((size_t)(py - oy) * IE_TILE_SIZE + (size_t)(px - ox)) * 4;
                        if (rgba[3] == 255) memcpy(o, rgba, 4);
                        else {
                            float dst[4], src[4];
                            ie_channel_to_f32(ch, dst, o, 1);
                            ie_channel_to_f32(ch, src, rgba, 1);
                            ie_composite_span(dst, src, 1, IE_BLEND_NORMAL, 1.0f);
                            ie_channel_from_f32(ch, o, dst, 1);
                        }
                    }
                }
                if (out) doc_invalidate_tile(d, tx, ty);
            }
        }
        if (ok) ie_undo_end(d->undo); else ie_undo_cancel(d->undo);
    }
    free(img);
    free(hit);
    return ok;
}
