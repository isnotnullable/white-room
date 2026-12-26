/* SPDX-License-Identifier: MIT */
/* Moving, transforming and resizing.
 *
 * Whole-pixel moves and quarter turns copy pixels. Scaling is a separable
 * Catmull-Rom filter (Keys, 1981), widened when shrinking so that every source
 * pixel counts. Any other matrix is split into that scaling, when it shrinks,
 * and a rest that bicubic sampling handles. All of it runs on premultiplied
 * linear light. Beyond the pixels' bounding box the edge pixels repeat, and
 * the box's own outline is antialiased exactly, so photo edges stay clean. */
#include "infinite.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- reading pixel stores ---- */

static const uint8_t *tile_px(const ie_tile_store *s, int64_t tx, int64_t ty) {
    const ie_tile *t = ie_tile_store_get(s, ie_key(0, tx, ty));
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

typedef struct bounds_ctx {
    doc_rect r;
    size_t bpp;
} bounds_ctx;

static void bounds_visit(ie_tile_key k, const ie_tile *t, void *user) {
    bounds_ctx *c = (bounds_ctx *)user;
    const int64_t ox = k.tx * IE_TILE_SIZE, oy = k.ty * IE_TILE_SIZE;
    if (ox >= c->r.x0 && oy >= c->r.y0 && ox + IE_TILE_SIZE <= c->r.x1 && oy + IE_TILE_SIZE <= c->r.y1) return;
    const size_t bpp = c->bpp;
    const uint8_t *p = (const uint8_t *)ie_tile_data(t);
    for (int y = 0; y < IE_TILE_SIZE; y++, p += IE_TILE_SIZE * bpp) {
        int a = 0, b = IE_TILE_SIZE;
        while (a < b && !px_filled(p + (size_t)a * bpp, bpp)) a++;
        if (a == b) continue;
        while (!px_filled(p + (size_t)(b - 1) * bpp, bpp)) b--;
        if (ox + a < c->r.x0) c->r.x0 = ox + a;
        if (ox + b > c->r.x1) c->r.x1 = ox + b;
        if (oy + y < c->r.y0) c->r.y0 = oy + y;
        if (oy + y + 1 > c->r.y1) c->r.y1 = oy + y + 1;
    }
}

bool doc_px_bounds(const layer_px *p, doc_rect *r) {
    bounds_ctx c = { { INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN }, ie_format_bpp(ie_tile_store_format(p->store)) };
    ie_tile_store_foreach(p->store, bounds_visit, &c);
    *r = c.r;
    return c.r.x0 < c.r.x1;
}

bool doc_px_outside(const ie_doc *d, const layer_px *p) {
    doc_rect r;
    return doc_px_bounds(p, &r) && (r.x0 < 0 || r.y0 < 0 || r.x1 > d->w || r.y1 > d->h);
}

/* n pixels from (x0, y) as floats, repeating the edge of `box` outside it. */
void doc_px_fetch(const ie_tile_store *s, const doc_rect *box, int64_t x0, int64_t y, int n, float *out) {
    const ie_format fmt = ie_tile_store_format(s);
    const bool a8 = fmt == IE_FMT_A8;
    const size_t bpp = ie_format_bpp(fmt);
    const float *lin = ie_srgb8_to_linear_table();
    if (y < box->y0) y = box->y0;
    if (y >= box->y1) y = box->y1 - 1;
    const int64_t ty = ie_floordiv(y, IE_TILE_SIZE);
    const size_t row = (size_t)(y - ty * IE_TILE_SIZE) * IE_TILE_SIZE;
    int64_t have = INT64_MIN;
    const uint8_t *t = NULL;
    for (int i = 0; i < n; i++) {
        int64_t x = x0 + i;
        if (x < box->x0) x = box->x0;
        if (x >= box->x1) x = box->x1 - 1;
        const int64_t tx = ie_floordiv(x, IE_TILE_SIZE);
        if (tx != have) {
            t = tile_px(s, tx, ty);
            have = tx;
        }
        const size_t p = row + (size_t)(x - tx * IE_TILE_SIZE);
        if (a8) {
            out[i] = t ? (float)t[p] / 255.0f : 0.0f;
            continue;
        }
        float *o = out + i * 4;
        if (t && fmt != IE_FMT_RGBA8) {
            ie_channel_load(IE_CH_COLOUR, fmt, o, t + p * bpp, 1);
            continue;
        }
        if (!t || !t[p * 4 + 3]) {
            o[0] = o[1] = o[2] = o[3] = 0;
            continue;
        }
        const float a = (float)t[p * 4 + 3] / 255.0f;
        o[0] = lin[t[p * 4]] * a;
        o[1] = lin[t[p * 4 + 1]] * a;
        o[2] = lin[t[p * 4 + 2]] * a;
        o[3] = a;
    }
}

/* One finished tile, or NULL with *ok when nothing is in it. `k` is a coverage
 * factor per pixel. */
ie_tile *doc_px_tile(ie_format fmt, const float *px, const float *k, bool *ok) {
    *ok = true;
    const bool a8 = fmt == IE_FMT_A8;
    const size_t bpp = ie_format_bpp(fmt);
    const float most = fmt == IE_FMT_RGBA32F ? 1e9f : 1.0f; /* times alpha */
    ie_tile *t = ie_tile_new(fmt);
    if (!t) {
        *ok = false;
        return NULL;
    }
    uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(t);
    bool any = false;
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        if (k[i] <= 0) continue;
        if (a8) {
            const float v = px[i] * k[i];
            o[i] = (uint8_t)lrintf((v < 0 ? 0 : v > 1 ? 1 : v) * 255.0f);
            any |= o[i] != 0;
            continue;
        }
        float v[4];
        const float a = px[i * 4 + 3] < 0 ? 0 : px[i * 4 + 3] > 1 ? 1 : px[i * 4 + 3];
        if (a <= 0) continue;
        for (int c = 0; c < 3; c++) { /* overshoot must not exceed alpha */
            const float q = px[i * 4 + c];
            v[c] = (q < 0 ? 0 : q > a * most ? a * most : q) * k[i];
        }
        v[3] = a * k[i];
        uint8_t *to = o + (size_t)i * bpp;
        ie_channel_store(IE_CH_COLOUR, fmt, to, v, 1);
        if (px_filled(to, bpp))
            any = true;
        else
            memset(to, 0, bpp);
    }
    if (!any) {
        ie_tile_unref(t);
        return NULL;
    }
    return t;
}

/* Put such a tile, which may be NULL, into the store. */
bool doc_px_place(layer_px *out, int64_t tx, int64_t ty, ie_tile *t) {
    if (!t) return true;
    ie_tile_unref(ie_tile_store_swap(out->store, ie_key(0, tx, ty), t));
    return ie_tile_store_get(out->store, ie_key(0, tx, ty)) != NULL;
}

bool doc_px_put(layer_px *out, int64_t tx, int64_t ty, const float *px, const float *k) {
    bool ok;
    ie_tile *t = doc_px_tile(ie_tile_store_format(out->store), px, k, &ok);
    return ok && doc_px_place(out, tx, ty, t);
}

/* ---- copying: whole-pixel moves, flips and quarter turns ---- */

typedef struct imat {
    int a, b, c, d;
    int64_t x, y;
} imat; /* old = (a b; c d) * new + (x, y), on pixel indices */

/* `cut`, when given, is all that is kept. */
static layer_px *copy_px(const layer_px *src, const imat *m, const doc_rect *cut) {
    const ie_format fmt = ie_tile_store_format(src->store);
    const size_t bpp = ie_format_bpp(fmt);
    layer_px *out = doc_px_new(fmt);
    doc_rect s, r;
    if (!out || !doc_px_bounds(src, &s)) return out;
    /* The inverse of a turn or flip is its transpose. */
    const int64_t ax = s.x0 - m->x, ay = s.y0 - m->y, bx = s.x1 - 1 - m->x, by = s.y1 - 1 - m->y;
    const int64_t px = m->a * ax + m->c * ay, py = m->b * ax + m->d * ay, qx = m->a * bx + m->c * by,
                  qy = m->b * bx + m->d * by;
    r.x0 = px < qx ? px : qx;
    r.x1 = (px > qx ? px : qx) + 1;
    r.y0 = py < qy ? py : qy;
    r.y1 = (py > qy ? py : qy) + 1;
    if (cut) {
        if (r.x0 < cut->x0) r.x0 = cut->x0;
        if (r.y0 < cut->y0) r.y0 = cut->y0;
        if (r.x1 > cut->x1) r.x1 = cut->x1;
        if (r.y1 > cut->y1) r.y1 = cut->y1;
        if (r.x0 >= r.x1 || r.y0 >= r.y1) return out;
    }
    const bool plain = m->a == 1 && m->d == 1;
    const bool whole = plain && ie_floormod(m->x, IE_TILE_SIZE) == 0 && ie_floormod(m->y, IE_TILE_SIZE) == 0;
    for (int64_t ty = ie_floordiv(r.y0, IE_TILE_SIZE); ty * IE_TILE_SIZE < r.y1; ty++) {
        for (int64_t tx = ie_floordiv(r.x0, IE_TILE_SIZE); tx * IE_TILE_SIZE < r.x1; tx++) {
            const int64_t ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int x0 = r.x0 > ox ? (int)(r.x0 - ox) : 0,
                      x1 = r.x1 - ox < IE_TILE_SIZE ? (int)(r.x1 - ox) : IE_TILE_SIZE;
            const int y0 = r.y0 > oy ? (int)(r.y0 - oy) : 0,
                      y1 = r.y1 - oy < IE_TILE_SIZE ? (int)(r.y1 - oy) : IE_TILE_SIZE;
            const ie_tile_key k = ie_key(0, tx, ty);
            const bool full = x0 == 0 && y0 == 0 && x1 == IE_TILE_SIZE && y1 == IE_TILE_SIZE;
            if (whole && (!cut || full)) {
                const ie_tile *t = ie_tile_store_get(src->store,
                                                     ie_key(0, tx + m->x / IE_TILE_SIZE, ty + m->y / IE_TILE_SIZE));
                if (!t) continue;
                ie_tile_unref(ie_tile_store_swap(out->store, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
                if (!ie_tile_store_get(out->store, k)) {
                    doc_px_unref(out);
                    return NULL;
                }
                continue;
            }
            uint8_t *o = NULL;
            int64_t hx = INT64_MIN, hy = 0;
            const uint8_t *t = NULL;
            for (int y = y0; y < y1; y++) {
                for (int x = x0; x < x1;) {
                    const int64_t nx = ox + x, ny = oy + y;
                    const int64_t sx = m->a * nx + m->b * ny + m->x, sy = m->c * nx + m->d * ny + m->y;
                    const int64_t qtx = ie_floordiv(sx, IE_TILE_SIZE), qty = ie_floordiv(sy, IE_TILE_SIZE);
                    if (qtx != hx || qty != hy) {
                        t = tile_px(src->store, qtx, qty);
                        hx = qtx;
                        hy = qty;
                    }
                    const int lx = (int)(sx - qtx * IE_TILE_SIZE), ly = (int)(sy - qty * IE_TILE_SIZE);
                    int run = 1; /* a plain move copies up to the source tile's edge */
                    if (plain) {
                        run = IE_TILE_SIZE - lx;
                        if (run > x1 - x) run = x1 - x;
                    }
                    if (t) {
                        if (!o && !(o = (uint8_t *)ie_tile_store_write(out->store, k))) {
                            doc_px_unref(out);
                            return NULL;
                        }
                        memcpy(o + ((size_t)y * IE_TILE_SIZE + (size_t)x) * bpp,
                               t + ((size_t)ly * IE_TILE_SIZE + (size_t)lx) * bpp, (size_t)run * bpp);
                    }
                    x += run;
                }
            }
        }
    }
    return out;
}

/* ---- scaling ---- */

static float cubic(float x) { /* Catmull-Rom */
    x = fabsf(x);
    if (x < 1) return (1.5f * x - 2.5f) * x * x + 1;
    if (x < 2) return ((-0.5f * x + 2.5f) * x - 4) * x + 2;
    return 0;
}

typedef struct taps {
    int64_t first[IE_TILE_SIZE];
    int n;
    float *w;
} taps; /* w[256][n] */

/* new = old * f + t, for 256 new pixels from n0. */
static bool taps_make(taps *k, int64_t n0, double f, double t, ie_filter filter) {
    const double s = fabs(f) < 1 ? 1 / fabs(f) : 1;
    k->n = filter == IE_FILTER_NEAREST ? 1 : (int)ceil(4 * s) + 1;
    k->w = (float *)malloc((size_t)k->n * IE_TILE_SIZE * sizeof(float));
    if (!k->w) return false;
    for (int i = 0; i < IE_TILE_SIZE; i++) {
        const double c = ((double)(n0 + i) + 0.5 - t) / f; /* the centre in the old image */
        float *w = k->w + i * k->n, sum = 0;
        if (filter == IE_FILTER_NEAREST) {
            k->first[i] = (int64_t)floor(c);
            w[0] = 1;
            continue;
        }
        k->first[i] = (int64_t)floor(c - 2 * s);
        for (int j = 0; j < k->n; j++) {
            w[j] = cubic((float)(((double)(k->first[i] + j) + 0.5 - c) / s));
            sum += w[j];
        }
        for (int j = 0; j < k->n; j++) w[j] /= sum;
    }
    return true;
}

/* How much of the pixel [p, p+1) lies in [a, b). */
static float overlap(double p, double a, double b) {
    const double lo = p > a ? p : a, hi = p + 1 < b ? p + 1 : b;
    return hi > lo ? (float)(hi - lo) : 0.0f;
}

static layer_px *scale_px(const layer_px *src, const doc_rect *box, double fx, double tx0, double fy, double ty0,
                          ie_filter filter, const doc_rect *cut) {
    const ie_format fmt = ie_tile_store_format(src->store);
    const int ch = fmt == IE_FMT_A8 ? 1 : 4;
    layer_px *out = doc_px_new(fmt);
    double ax = (double)box->x0 * fx + tx0, bx = (double)box->x1 * fx + tx0;
    double ay = (double)box->y0 * fy + ty0, by = (double)box->y1 * fy + ty0;
    if (ax > bx) {
        const double t = ax;
        ax = bx;
        bx = t;
    }
    if (ay > by) {
        const double t = ay;
        ay = by;
        by = t;
    }
    /* Rounding noise must not make a faint extra row. */
    if (fabs(ax - rint(ax)) < 1e-6) ax = rint(ax);
    if (fabs(bx - rint(bx)) < 1e-6) bx = rint(bx);
    if (fabs(ay - rint(ay)) < 1e-6) ay = rint(ay);
    if (fabs(by - rint(by)) < 1e-6) by = rint(by);
    doc_rect r = { (int64_t)floor(ax), (int64_t)floor(ay), (int64_t)ceil(bx), (int64_t)ceil(by) };
    if (cut) {
        if (r.x0 < cut->x0) r.x0 = cut->x0;
        if (r.y0 < cut->y0) r.y0 = cut->y0;
        if (r.x1 > cut->x1) r.x1 = cut->x1;
        if (r.y1 > cut->y1) r.y1 = cut->y1;
    }
    float *acc = (float *)malloc((size_t)IE_TILE_PIXELS * (size_t)ch * sizeof(float));
    float *cover = (float *)malloc((size_t)IE_TILE_PIXELS * sizeof(float));
    float *line = (float *)malloc((size_t)IE_TILE_SIZE * (size_t)ch * sizeof(float)), *in = NULL;
    size_t in_cap = 0;
    bool ok = out && acc && cover && line;
    for (int64_t ty = ie_floordiv(r.y0, IE_TILE_SIZE); ok && ty * IE_TILE_SIZE < r.y1; ty++) {
        const int64_t oy = ty * IE_TILE_SIZE;
        taps v;
        if (!taps_make(&v, oy, fy, ty0, filter)) {
            ok = false;
            break;
        }
        for (int64_t tx = ie_floordiv(r.x0, IE_TILE_SIZE); ok && tx * IE_TILE_SIZE < r.x1; tx++) {
            const int64_t ox = tx * IE_TILE_SIZE;
            taps h;
            if (!taps_make(&h, ox, fx, tx0, filter)) {
                ok = false;
                break;
            }
            int64_t sx0 = h.first[0], sx1 = h.first[0], sy0 = v.first[0], sy1 = v.first[0];
            for (int i = 0; i < IE_TILE_SIZE; i++) {
                if (h.first[i] < sx0) sx0 = h.first[i];
                if (h.first[i] > sx1) sx1 = h.first[i];
                if (v.first[i] < sy0) sy0 = v.first[i];
                if (v.first[i] > sy1) sy1 = v.first[i];
            }
            sx1 += h.n;
            sy1 += v.n;
            /* Outside the box every row and column is a copy of the edge, so
             * reading a little past it is enough only for the weights. */
            if ((size_t)(sx1 - sx0) > in_cap) {
                free(in);
                in_cap = (size_t)(sx1 - sx0);
                in = (float *)malloc(in_cap * (size_t)ch * sizeof(float));
                if (!in) {
                    ok = false;
                    free(h.w);
                    break;
                }
            }
            memset(acc, 0, (size_t)IE_TILE_PIXELS * (size_t)ch * sizeof(float));
            for (int64_t sy = sy0; sy < sy1; sy++) {
                bool ready = false;
                for (int y = 0; y < IE_TILE_SIZE; y++) {
                    const int64_t j = sy - v.first[y];
                    if (j < 0 || j >= v.n) continue;
                    const float wy = v.w[y * v.n + j];
                    if (wy == 0) continue;
                    if (!ready) { /* this source row, scaled sideways */
                        doc_px_fetch(src->store, box, sx0, sy, (int)(sx1 - sx0), in);
                        memset(line, 0, (size_t)IE_TILE_SIZE * (size_t)ch * sizeof(float));
                        for (int x = 0; x < IE_TILE_SIZE; x++) {
                            const float *w = h.w + x * h.n, *p = in + (h.first[x] - sx0) * ch;
                            for (int q = 0; q < h.n; q++, p += ch)
                                for (int c = 0; c < ch; c++) line[x * ch + c] += w[q] * p[c];
                        }
                        ready = true;
                    }
                    float *o = acc + (size_t)y * IE_TILE_SIZE * (size_t)ch;
                    for (int x = 0; x < IE_TILE_SIZE * ch; x++) o[x] += wy * line[x];
                }
            }
            for (int y = 0; y < IE_TILE_SIZE; y++) {
                const int64_t py = oy + y;
                const float cy = py < r.y0 || py >= r.y1 ? 0 : overlap((double)py, ay, by);
                for (int x = 0; x < IE_TILE_SIZE; x++) {
                    const int64_t px = ox + x;
                    float c = px < r.x0 || px >= r.x1 ? 0 : cy * overlap((double)px, ax, bx);
                    if (filter == IE_FILTER_NEAREST) c = c >= 0.5f ? 1.0f : 0.0f;
                    cover[y * IE_TILE_SIZE + x] = c;
                }
            }
            ok = doc_px_put(out, tx, ty, acc, cover);
            free(h.w);
        }
        free(v.w);
    }
    free(acc);
    free(cover);
    free(line);
    free(in);
    if (ok) return out;
    doc_px_unref(out);
    return NULL;
}

layer_px *doc_px_scale(const layer_px *src, const doc_rect *box, double fx, double tx, double fy, double ty,
                       ie_filter filter) {
    return scale_px(src, box, fx, tx, fy, ty, filter, NULL);
}

/* ---- any matrix ---- */

static bool invert(const double m[6], double q[6]) {
    const double det = m[0] * m[4] - m[1] * m[3];
    if (!(fabs(det) > 1e-9 && fabs(det) < 1e9)) return false;
    q[0] = m[4] / det;
    q[1] = -m[1] / det;
    q[3] = -m[3] / det;
    q[4] = m[0] / det;
    q[2] = -(q[0] * m[2] + q[1] * m[5]);
    q[5] = -(q[3] * m[2] + q[4] * m[5]);
    return true;
}

static layer_px *sample_px(const layer_px *src, const doc_rect *box, const double m[6], ie_filter filter) {
    const ie_format fmt = ie_tile_store_format(src->store);
    const int ch = fmt == IE_FMT_A8 ? 1 : 4;
    double q[6];
    if (!invert(m, q)) return NULL;
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int i = 0; i < 4; i++) {
        const double sx = (double)(i & 1 ? box->x1 : box->x0), sy = (double)(i & 2 ? box->y1 : box->y0);
        const double x = m[0] * sx + m[1] * sy + m[2], y = m[3] * sx + m[4] * sy + m[5];
        x0 = fmin(x0, x);
        x1 = fmax(x1, x);
        y0 = fmin(y0, y);
        y1 = fmax(y1, y);
    }
    /* Distance to an edge of the box, in new pixels, is the distance in old
     * pixels divided by how fast that coordinate changes. */
    const double nx = 1 / hypot(q[0], q[1]), ny = 1 / hypot(q[3], q[4]);
    layer_px *out = doc_px_new(fmt);
    float *acc = (float *)malloc((size_t)IE_TILE_PIXELS * (size_t)ch * sizeof(float));
    float *cover = (float *)malloc((size_t)IE_TILE_PIXELS * sizeof(float)), *in = NULL;
    size_t in_cap = 0;
    bool ok = out && acc && cover;
    for (int64_t ty = (int64_t)floor(y0 / IE_TILE_SIZE); ok && (double)ty * IE_TILE_SIZE < y1; ty++) {
        for (int64_t tx = (int64_t)floor(x0 / IE_TILE_SIZE); ok && (double)tx * IE_TILE_SIZE < x1; tx++) {
            const double ox = (double)tx * IE_TILE_SIZE, oy = (double)ty * IE_TILE_SIZE;
            double lx = 1e30, ly = 1e30, hx = -1e30, hy = -1e30; /* what this tile reads */
            for (int i = 0; i < 4; i++) {
                const double x = ox + (i & 1 ? IE_TILE_SIZE : 0), y = oy + (i & 2 ? IE_TILE_SIZE : 0);
                const double sx = q[0] * x + q[1] * y + q[2], sy = q[3] * x + q[4] * y + q[5];
                lx = fmin(lx, sx);
                hx = fmax(hx, sx);
                ly = fmin(ly, sy);
                hy = fmax(hy, sy);
            }
            if (hx < (double)box->x0 - 2 || hy < (double)box->y0 - 2 || lx > (double)box->x1 + 2 ||
                ly > (double)box->y1 + 2)
                continue;
            lx = fmax(lx, (double)box->x0 - 4);
            ly = fmax(ly, (double)box->y0 - 4);
            hx = fmin(hx, (double)box->x1 + 4);
            hy = fmin(hy, (double)box->y1 + 4);
            const int64_t rx = (int64_t)floor(lx) - 3, ry = (int64_t)floor(ly) - 3;
            const int rw = (int)((int64_t)ceil(hx) + 3 - rx), rh = (int)((int64_t)ceil(hy) + 3 - ry);
            if ((size_t)rw * (size_t)rh > in_cap) {
                free(in);
                in_cap = (size_t)rw * (size_t)rh;
                in = (float *)malloc(in_cap * (size_t)ch * sizeof(float));
                if (!in) {
                    ok = false;
                    break;
                }
            }
            for (int y = 0; y < rh; y++)
                doc_px_fetch(src->store, box, rx, ry + y, rw, in + (size_t)y * (size_t)rw * (size_t)ch);
            for (int y = 0; y < IE_TILE_SIZE; y++)
                for (int x = 0; x < IE_TILE_SIZE; x++) {
                    const int i = y * IE_TILE_SIZE + x;
                    float *o = acc + i * ch;
                    const double dx = ox + x + 0.5, dy = oy + y + 0.5;
                    const double sx = q[0] * dx + q[1] * dy + q[2], sy = q[3] * dx + q[4] * dy + q[5];
                    const double ex = fmin(sx - (double)box->x0, (double)box->x1 - sx) * nx,
                                 ey = fmin(sy - (double)box->y0, (double)box->y1 - sy) * ny;
                    const float cx = (float)fmax(0, fmin(1, ex + 0.5)), cy = (float)fmax(0, fmin(1, ey + 0.5));
                    cover[i] = cx * cy;
                    if (filter == IE_FILTER_NEAREST) cover[i] = ex >= 0 && ey >= 0 ? 1.0f : 0.0f;
                    if (cover[i] <= 0) continue;
                    if (filter == IE_FILTER_NEAREST) {
                        int px = (int)((int64_t)floor(sx) - rx), py = (int)((int64_t)floor(sy) - ry);
                        px = px < 0 ? 0 : px >= rw ? rw - 1 : px;
                        py = py < 0 ? 0 : py >= rh ? rh - 1 : py;
                        memcpy(o, in + ((size_t)py * (size_t)rw + (size_t)px) * (size_t)ch, (size_t)ch * sizeof(float));
                        continue;
                    }
                    const double bx = floor(sx - 0.5), by = floor(sy - 0.5);
                    const float fx = (float)(sx - 0.5 - bx), fy = (float)(sy - 0.5 - by);
                    int px = (int)((int64_t)bx - 1 - rx), py = (int)((int64_t)by - 1 - ry);
                    px = px < 0 ? 0 : px > rw - 4 ? rw - 4 : px;
                    py = py < 0 ? 0 : py > rh - 4 ? rh - 4 : py;
                    const float wx[4] = { cubic(1 + fx), cubic(fx), cubic(1 - fx), cubic(2 - fx) };
                    const float wy[4] = { cubic(1 + fy), cubic(fy), cubic(1 - fy), cubic(2 - fy) };
                    for (int c = 0; c < ch; c++) {
                        float s = 0;
                        for (int j = 0; j < 4; j++) {
                            const float *p = in + ((size_t)(py + j) * (size_t)rw + (size_t)px) * (size_t)ch + c;
                            s += wy[j] * (wx[0] * p[0] + wx[1] * p[ch] + wx[2] * p[ch * 2] + wx[3] * p[ch * 3]);
                        }
                        o[c] = s;
                    }
                }
            ok = doc_px_put(out, tx, ty, acc, cover);
        }
    }
    free(acc);
    free(cover);
    free(in);
    if (ok) return out;
    doc_px_unref(out);
    return NULL;
}

static bool near_int(double v) { return fabs(v - rint(v)) < 1e-6; }
static bool unit(double v) { return fabs(v) < 1e-9 || fabs(fabs(v) - 1) < 1e-9; }

/* Whole-pixel move, flip or quarter turn? Then new pixels map to old exactly. */
static bool exact(const double m[6], imat *out) {
    double q[6];
    if (!unit(m[0]) || !unit(m[1]) || !unit(m[3]) || !unit(m[4]) || !near_int(m[2]) || !near_int(m[5]) || !invert(m, q))
        return false;
    out->a = (int)rint(q[0]);
    out->b = (int)rint(q[1]);
    out->c = (int)rint(q[3]);
    out->d = (int)rint(q[4]);
    /* Pixel centres map to centres; turn that into a rule for indices. */
    out->x = (int64_t)rint(q[2] + (out->a + out->b - 1) * 0.5);
    out->y = (int64_t)rint(q[5] + (out->c + out->d - 1) * 0.5);
    return true;
}

static layer_px *transform_px(const layer_px *src, const double m[6], ie_filter filter) {
    imat im;
    doc_rect box;
    if (exact(m, &im)) return copy_px(src, &im, NULL);
    if (!doc_px_bounds(src, &box)) return doc_px_new(ie_tile_store_format(src->store));
    if (fabs(m[1]) < 1e-12 && fabs(m[3]) < 1e-12) return scale_px(src, &box, m[0], m[2], m[4], m[5], filter, NULL);
    double fx = hypot(m[0], m[3]), fy = hypot(m[1], m[4]);
    if (filter == IE_FILTER_NEAREST || (fx > 0.999 && fy > 0.999)) return sample_px(src, &box, m, filter);
    if (fx > 1) fx = 1;
    if (fy > 1) fy = 1;
    /* Shrink so that the box lands on whole pixels, then do the rest. */
    const double w = (double)(box.x1 - box.x0), h = (double)(box.y1 - box.y0);
    fx = fmax(1, ceil(w * fx)) / w;
    fy = fmax(1, ceil(h * fy)) / h;
    const double tx = -(double)box.x0 * fx, ty = -(double)box.y0 * fy;
    layer_px *small = scale_px(src, &box, fx, tx, fy, ty, filter, NULL);
    if (!small) return NULL;
    const doc_rect sb = { 0, 0, (int64_t)rint(w * fx), (int64_t)rint(h * fy) };
    const double r[6] = { m[0] / fx, m[1] / fy, m[2] - m[0] * tx / fx - m[1] * ty / fy,
                          m[3] / fx, m[4] / fy, m[5] - m[3] * tx / fx - m[4] * ty / fy };
    layer_px *out = sample_px(small, &sb, r, filter);
    doc_px_unref(small);
    return out;
}

/* What a transform does: a matrix, or else a warp. */
typedef struct mapping {
    const double *m;
    const ie_warp *w;
} mapping;

static layer_px *map_px(const layer_px *src, const mapping *map, ie_filter f) {
    return map->w ? doc_px_warp(src, map->w, f) : transform_px(src, map->m, f);
}

/* Keep pixel positions sane: tiles far from the canvas help nobody. */
static bool sane(const double m[6], const doc_rect *box) {
    double q[6], x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
    for (int i = 0; i < 6; i++)
        if (!(fabs(m[i]) < 1e9)) return false;
    for (int i = 0; i < 4; i++) {
        const double sx = (double)(i & 1 ? box->x1 : box->x0), sy = (double)(i & 2 ? box->y1 : box->y0);
        const double x = m[0] * sx + m[1] * sy + m[2], y = m[3] * sx + m[4] * sy + m[5];
        x0 = fmin(x0, x);
        x1 = fmax(x1, x);
        y0 = fmin(y0, y);
        y1 = fmax(y1, y);
    }
    const double far = 4.0 * IE_DOC_MAX_SIDE;
    return invert(m, q) && x0 > -far && y0 > -far && x1 < far && y1 < far &&
           (x1 - x0) * (y1 - y0) <= 2.0 * IE_DOC_MAX_PIXELS;
}

static bool sane_map(const mapping *map, const doc_rect *box) {
    if (!map->w) return sane(map->m, box);
    const ie_warp *w = map->w;
    const double far = 4.0 * IE_DOC_MAX_SIDE;
    double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
    for (int i = 0; i < (w->curved ? 16 : 4); i++) {
        x0 = fmin(x0, w->p[i][0]);
        x1 = fmax(x1, w->p[i][0]);
        y0 = fmin(y0, w->p[i][1]);
        y1 = fmax(y1, w->p[i][1]);
    }
    return x0 > -far && y0 > -far && x1 < far && y1 < far && (x1 - x0) * (y1 - y0) <= 2.0 * IE_DOC_MAX_PIXELS;
}

/* Can the text object follow the matrix? Straight text follows any that keeps
 * an area; text on a path only what keeps the path's shape. */
static layer_text *move_text(const layer_text *t, const double m[6]) {
    const double det = m[0] * m[4] - m[1] * m[3];
    if (!(fabs(det) > 1e-9)) return NULL;
    const bool even = fabs(m[1]) <= 1e-9 && fabs(m[3]) <= 1e-9 && m[0] > 0 && fabs(m[0] - m[4]) <= 1e-3 * m[0];
    const bool similar = det > 0 && fabs(m[0] - m[4]) <= 1e-6 * sqrt(det) && fabs(m[1] + m[3]) <= 1e-6 * sqrt(det);
    if (t->t.path_n && !even && !similar) return NULL;
    layer_text *n = (layer_text *)malloc(sizeof *n);
    if (!n) return NULL;
    *n = *t;
    n->refs = 1;
    ie_text *o = &n->t;
    o->x = m[0] * t->t.x + m[1] * t->t.y + m[2];
    o->y = m[3] * t->t.x + m[4] * t->t.y + m[5];
    if (even || t->t.path_n) { /* the sizes can say it */
        const float k = (float)(even ? m[0] : sqrt(det));
        o->size *= k;
        o->spacing = t->t.spacing; /* counts in ems */
        o->baseline *= k;
        o->paragraph *= k;
        o->box_w *= k;
        o->box_h *= k;
        o->path_offset *= k;
        for (int i = 0; i < o->nruns; i++) {
            o->runs[i].style.size *= k;
            o->runs[i].style.baseline *= k;
        }
        for (int i = 0; i < o->path_n; i++) {
            ie_anchor *a = &o->path[i];
            double *p[3] = { &a->x, &a->in_x, &a->out_x };
            for (int j = 0; j < 3; j++) { /* each x is followed by its y */
                const double x = p[j][0], y = p[j][1];
                p[j][0] = m[0] * x + m[1] * y + m[2];
                p[j][1] = m[3] * x + m[4] * y + m[5];
            }
        }
        return n;
    }
    const bool plain = !o->m[0] && !o->m[1] && !o->m[2] && !o->m[3];
    const double a = plain ? 1 : o->m[0], b = plain ? 0 : o->m[1], c = plain ? 0 : o->m[2], d = plain ? 1 : o->m[3];
    o->m[0] = (float)(m[0] * a + m[1] * c);
    o->m[1] = (float)(m[0] * b + m[1] * d);
    o->m[2] = (float)(m[3] * a + m[4] * c);
    o->m[3] = (float)(m[3] * b + m[4] * d);
    for (int i = 0; i < 4; i++)
        if (!(fabsf(o->m[i]) < 1000.0f)) {
            free(n);
            return NULL;
        }
    return n;
}

/* m, given in the frame's positions, for something that counts from `node`. */
static bool from_node(const ie_doc *d, int32_t node, const double m[6], double q[6]) {
    double s, x, y;
    if (!ie_view_from(d, node, &s, &x, &y)) return false;
    memcpy(q, m, 6 * sizeof *q);
    q[2] = (m[0] * x + m[1] * y + m[2] - x) / s;
    q[5] = (m[3] * x + m[4] * y + m[5] - y) / s;
    return true;
}

/* Replace an entry's pixels, mask and text by transformed ones. Any of the new
 * parts may equal the old one. */
static void set_parts(layer_item *it, layer_px *px, layer_px *mask, layer_text *text, layer_shape *shape) {
    doc_px_unref(it->px);
    doc_px_unref(it->mask);
    if ((it->text && !text) || (it->shape && !shape)) it->kind = IE_LAYER_RASTER;
    doc_text_unref(it->text);
    doc_shape_unref(it->shape);
    it->shape = shape;
    it->px = px;
    it->mask = mask;
    it->text = text;
}

/* ---- moving the active entry ---- */

/* The entries that a move takes along, lowest first, into at[]. */
static int moving(const ie_doc *d, int at[IE_DOC_MAX_LAYERS]) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    doc_moving(d, mark);
    int n = 0;
    for (int i = 0; i < d->list.count; i++)
        if (mark[i]) at[n++] = i;
    return n;
}

static bool partial(const ie_doc *d) { /* move selected pixels only? */
    const layer_item *it = &d->list.items[d->list.active];
    uint8_t mark[IE_DOC_MAX_LAYERS];
    return d->sel && doc_moving(d, mark) == 1 &&
           (it->kind == IE_LAYER_RASTER || it->kind == IE_LAYER_TEXT || it->kind == IE_LAYER_SHAPE);
}

typedef struct split {
    const ie_doc *d;
    ie_tile_store *in, *rest;
    bool ok;
} split;

static bool scaled_tile(ie_tile_store *s, ie_tile_key k, const uint8_t *p, const uint8_t *sel, bool inv) {
    uint8_t *o = NULL, one[PX_MOST];
    const size_t bpp = ie_format_bpp(ie_tile_store_format(s));
    for (size_t i = 0; i < IE_TILE_PIXELS; i++) {
        const unsigned w = sel ? sel[i] : 0;
        if (!px_scaled(bpp, one, p + i * bpp, inv ? 255 - w : w)) continue;
        if (!o && !(o = (uint8_t *)ie_tile_store_write(s, k))) return false;
        memcpy(o + i * bpp, one, bpp);
    }
    return true;
}

static void split_visit(ie_tile_key k, const ie_tile *t, void *user) {
    split *s = (split *)user;
    const uint8_t *sel = doc_sel_tile(s->d, k.tx, k.ty), *p = (const uint8_t *)ie_tile_data(t);
    if (!s->ok) return;
    if (sel)
        s->ok = scaled_tile(s->in, k, p, sel, false) && (!s->rest || scaled_tile(s->rest, k, p, sel, true));
    else if (s->rest) {
        ie_tile_unref(ie_tile_store_swap(s->rest, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
        s->ok = ie_tile_store_get(s->rest, k) != NULL;
    }
}

/* Selected pixels of px, and what stays behind (rest may be NULL). */
static layer_px *selected_px(const ie_doc *d, const layer_px *px, layer_px **rest) {
    layer_px *in = doc_px_new(d->fmt), *out = rest ? doc_px_new(d->fmt) : NULL;
    if (in && (!rest || out)) {
        split s = { d, in->store, out ? out->store : NULL, true };
        ie_tile_store_foreach(px->store, split_visit, &s);
        if (s.ok) {
            if (rest) *rest = out;
            return in;
        }
    }
    doc_px_unref(in);
    doc_px_unref(out);
    return NULL;
}

typedef struct over {
    ie_tile_store *base;
    bool ok;
} over;
static void over_visit(ie_tile_key k, const ie_tile *t, void *user) {
    over *c = (over *)user;
    if (!c->ok) return;
    if (!ie_tile_store_get(c->base, k)) {
        ie_tile_unref(ie_tile_store_swap(c->base, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
        c->ok = ie_tile_store_get(c->base, k) != NULL;
        return;
    }
    uint8_t *o = (uint8_t *)ie_tile_store_write(c->base, k);
    if (!o) {
        c->ok = false;
        return;
    }
    px_over(ie_tile_format(t), o, (const uint8_t *)ie_tile_data(t), IE_TILE_PIXELS);
}

/* Like the smooth filters, but for the selection: it must stay on the canvas. */
static layer_px *move_selection(const ie_doc *d, const mapping *map, ie_filter f) {
    layer_px *t = map_px(d->sel, map, f);
    if (!t || !doc_px_outside(d, t)) return t;
    const imat same = { 1, 0, 0, 1, 0, 0 };
    const doc_rect canvas = { 0, 0, d->w, d->h };
    layer_px *cut = copy_px(t, &same, &canvas);
    doc_px_unref(t);
    return cut;
}

static layer_px *empty_to_null(layer_px *sel) {
    if (sel && ie_tile_store_count(sel->store) == 0) {
        doc_px_unref(sel);
        return NULL;
    }
    return sel;
}

static bool transform_infinite(ie_doc *d, const double m[6], ie_filter f, const char *label) {
    const int a = d->list.active;
    int at[IE_DOC_MAX_LAYERS];
    const int n = moving(d, at);
    double inv[6];
    for (int i = 0; i < 6; i++)
        if (!(fabs(m[i]) < 1e12)) return false;
    if (!invert(m, inv)) return false;
    if (partial(d)) {
        layer_item *it = &d->list.items[a];
        layer_px *in = space_selected(d, it->px, d->sel, false), *rest = space_selected(d, it->px, d->sel, true);
        layer_px *moved = in && rest && ie_tile_store_count(in->store) ? space_transform(d, in, m, f) : NULL;
        layer_px *px = moved ? space_over(d, rest, moved) : NULL, *sel = px ? space_transform(d, d->sel, m, f) : NULL;
        doc_px_unref(in);
        doc_px_unref(rest);
        doc_px_unref(moved);
        if (!sel || !doc_edit_begin(d, label)) {
            doc_px_unref(px);
            doc_px_unref(sel);
            return false;
        }
        it = &d->list.items[a];
        doc_invalidate_entry(d, a);
        if (it->mask) it->mask->refs++;
        set_parts(it, px, it->mask, NULL, NULL);
        doc_invalidate_entry(d, a);
        if (!sel->outside) sel = empty_to_null(sel);
        if (!doc_sel_record(d, sel)) return doc_edit_abort(d);
        return doc_edit_commit(d);
    }
    struct part {
        layer_px *px, *mask;
        layer_text *text;
        layer_shape *shape;
    } *p = calloc((size_t)n, sizeof *p);
    if (!p) return false;
    bool ok = true, any = false;
    for (int i = 0; ok && i < n; i++) {
        const layer_item *it = &d->list.items[at[i]];
        double q[6];
        any = any || ie_tile_store_count(it->px->store) || (it->mask && ie_tile_store_count(it->mask->store));
        p[i].px = space_transform(d, it->px, m, f);
        p[i].mask = it->mask && p[i].px ? space_transform(d, it->mask, m, f) : NULL;
        p[i].text = it->text && from_node(d, it->text->node, m, q) ? move_text(it->text, q) : NULL;
        ok = p[i].px && (!it->mask || p[i].mask);
    }
    ok = ok && any && doc_edit_begin(d, label);
    if (ok) {
        doc_invalidate_entry(d, a);
        for (int i = 0; i < n; i++) set_parts(&d->list.items[at[i]], p[i].px, p[i].mask, p[i].text, p[i].shape);
        doc_invalidate_all(d);
        doc_edit_commit(d);
    } else
        for (int i = 0; i < n; i++) {
            doc_px_unref(p[i].px);
            doc_px_unref(p[i].mask);
            doc_text_unref(p[i].text);
            doc_shape_unref(p[i].shape);
        }
    free(p);
    return ok;
}

/* On a finite canvas, once the document is ready for it. */
static bool apply_map(ie_doc *d, const mapping *map, ie_filter f, const char *label) {
    const int a = d->list.active;
    int at[IE_DOC_MAX_LAYERS];
    const int n = moving(d, at);
    if (partial(d)) {
        layer_px *rest = NULL, *in = selected_px(d, d->list.items[a].px, &rest), *moved = NULL, *sel = NULL;
        doc_rect r;
        bool ok = in && doc_px_bounds(in, &r) && sane_map(map, &r);
        ok = ok && (moved = map_px(in, map, f)) != NULL && (sel = move_selection(d, map, f)) != NULL;
        if (ok) {
            over o = { rest->store, true };
            ie_tile_store_foreach(moved->store, over_visit, &o);
            rest->wide = doc_px_outside(d, rest);
            ok = o.ok && doc_edit_begin(d, label);
        }
        doc_px_unref(in);
        doc_px_unref(moved);
        if (!ok) {
            doc_px_unref(rest);
            doc_px_unref(sel);
            return false;
        }
        layer_item *it = &d->list.items[a];
        doc_invalidate_entry(d, a);
        if (it->mask) it->mask->refs++;
        set_parts(it, rest, it->mask, NULL, NULL);
        doc_invalidate_entry(d, a);
        if (!doc_sel_record(d, empty_to_null(sel))) return doc_edit_abort(d);
        return doc_edit_commit(d);
    }
    struct part {
        layer_px *px, *mask;
        layer_text *text;
        layer_shape *shape;
    } *p = calloc((size_t)n, sizeof *p);
    if (!p) return false;
    bool ok = true, any = false;
    for (int i = 0; ok && i < n; i++) {
        const layer_item *it = &d->list.items[at[i]];
        doc_rect r;
        if (doc_px_bounds(it->px, &r)) {
            any = true;
            ok = sane_map(map, &r);
        }
        if (ok && it->mask && doc_px_bounds(it->mask, &r)) {
            any = true;
            ok = sane_map(map, &r);
        }
        if (!ok) break;
        /* A shape that can follow is drawn afresh from its path, which stays sharp. */
        p[i].shape = it->shape && map->m ? doc_shape_move(it->shape, map->m) : NULL;
        p[i].px = p[i].shape ? doc_shape_render(d, &p[i].shape->s) : map_px(it->px, map, f);
        p[i].mask = it->mask ? map_px(it->mask, map, f) : NULL;
        p[i].text = it->text && map->m ? move_text(it->text, map->m) : NULL;
        ok = p[i].px && (!it->mask || p[i].mask);
        if (ok) p[i].px->wide = doc_px_outside(d, p[i].px);
    }
    ok = ok && any && doc_edit_begin(d, label);
    if (ok) {
        /* Where the entries were, and where they are now. */
        for (int i = 0; i < n; i++) doc_invalidate_entry(d, at[i]);
        for (int i = 0; i < n; i++) set_parts(&d->list.items[at[i]], p[i].px, p[i].mask, p[i].text, p[i].shape);
        for (int i = 0; i < n; i++) doc_invalidate_entry(d, at[i]);
        doc_edit_commit(d);
    } else
        for (int i = 0; i < n; i++) {
            doc_px_unref(p[i].px);
            doc_px_unref(p[i].mask);
            doc_text_unref(p[i].text);
            doc_shape_unref(p[i].shape);
        }
    free(p);
    return ok;
}

bool doc_do_transform(ie_doc *d, const double m[6], ie_filter f) {
    const int a = d->list.active;
    if (a < 0 || doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    const bool move = unit(m[0]) && m[0] > 0 && unit(m[4]) && m[4] > 0 && fabs(m[1]) < 1e-9 && fabs(m[3]) < 1e-9;
    const char *label = move ? "Move" : "Transform";
    if (d->space) return transform_infinite(d, m, f, label);
    const mapping map = { m, NULL };
    return apply_map(d, &map, f, label);
}

bool doc_do_warp(ie_doc *d, const ie_warp *w, ie_filter f) {
    if (!ie_warp_valid(w)) return false;
    const double x0 = w->box[0], y0 = w->box[1], bw = w->box[2] - x0, bh = w->box[3] - y0;
    if (!w->curved) { /* a parallelogram is a matrix */
        const double(*p)[2] = w->p;
        const double slack = 1e-7 * (bw + bh);
        if (fabs(p[0][0] + p[2][0] - p[1][0] - p[3][0]) < slack &&
            fabs(p[0][1] + p[2][1] - p[1][1] - p[3][1]) < slack) {
            double m[6] = { (p[1][0] - p[0][0]) / bw, (p[3][0] - p[0][0]) / bh, 0,
                            (p[1][1] - p[0][1]) / bw, (p[3][1] - p[0][1]) / bh, 0 };
            m[2] = p[0][0] - m[0] * x0 - m[1] * y0;
            m[5] = p[0][1] - m[3] * x0 - m[4] * y0;
            return ie_doc_transform(d, m, f);
        }
    }
    if (d->list.active < 0 || doc_busy(d) || d->space) return false;
    ie_doc_commit_preview(d, NULL);
    const mapping map = { NULL, w };
    return apply_map(d, &map, f, "Transform");
}

/* ---- live preview ---- */

bool ie_doc_lifted(const ie_doc *d) { return d->lift_on; }

/* Redraw what the lifted entries show in. */
static void lift_changed(ie_doc *d) {
    for (int i = d->lift_lo; i <= d->lift_hi; i++)
        if (d->lifted[i]) doc_invalidate_entry(d, i);
}

bool ie_doc_lift_begin(ie_doc *d) {
    if (d->list.active < 0 || doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    d->lift_sel = partial(d);
    int at[IE_DOC_MAX_LAYERS];
    const int n = moving(d, at);
    memset(d->lifted, 0, sizeof d->lifted);
    for (int i = 0; i < n; i++) d->lifted[at[i]] = 1;
    d->lift_lo = at[0];
    d->lift_hi = at[n - 1];
    int b[4];
    doc_px_unref(d->lift_px);
    d->lift_px = d->space && d->lift_sel ? space_selected(d, d->list.items[d->lift_hi].px, d->sel, false) : NULL;
    if (!ie_doc_lift_bounds(d, &b[0], &b[1], &b[2], &b[3])) return false;
    d->lift_on = true;
    lift_changed(d);
    return true;
}

void ie_doc_lift_end(ie_doc *d) {
    if (!d->lift_on) return;
    d->lift_on = false;
    doc_px_unref(d->lift_px);
    d->lift_px = NULL;
    lift_changed(d);
}

static void join(doc_rect *r, const doc_rect *q) {
    if (q->x0 < r->x0) r->x0 = q->x0;
    if (q->y0 < r->y0) r->y0 = q->y0;
    if (q->x1 > r->x1) r->x1 = q->x1;
    if (q->y1 > r->y1) r->y1 = q->y1;
}

bool ie_doc_lift_bounds(const ie_doc *d, int *x0, int *y0, int *x1, int *y1) {
    doc_rect r = { INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN }, q;
    if (d->space) {
        space_rect s, t = { 1e18, 1e18, -1e18, -1e18 };
        for (int i = d->lift_sel ? d->lift_hi : d->lift_lo; i <= d->lift_hi; i++) {
            if (!d->lifted[i]) continue;
            const layer_px *px = d->lift_sel ? d->lift_px : d->list.items[i].px;
            if (!px || !space_bounds((ie_doc *)(uintptr_t)d, px, &s)) continue;
            t.x0 = fmin(t.x0, s.x0);
            t.y0 = fmin(t.y0, s.y0);
            t.x1 = fmax(t.x1, s.x1);
            t.y1 = fmax(t.y1, s.y1);
        }
        if (!(t.x0 < t.x1 && t.x0 > -1e8 && t.y0 > -1e8 && t.x1 < 1e8 && t.y1 < 1e8)) return false;
        *x0 = (int)floor(t.x0);
        *y0 = (int)floor(t.y0);
        *x1 = (int)ceil(t.x1);
        *y1 = (int)ceil(t.y1);
        return true;
    }
    if (d->lift_sel) {
        layer_px *in = selected_px(d, d->list.items[d->lift_hi].px, NULL);
        if (in && doc_px_bounds(in, &q)) join(&r, &q);
        doc_px_unref(in);
    } else
        for (int i = d->lift_lo; i <= d->lift_hi; i++) {
            if (d->lifted[i] && doc_px_bounds(d->list.items[i].px, &q)) join(&r, &q);
        }
    if (r.x0 >= r.x1) return false;
    *x0 = (int)r.x0;
    *y0 = (int)r.y0;
    *x1 = (int)r.x1;
    *y1 = (int)r.y1;
    return true;
}

/* RGBA8 of the document as the view shows it. */
static void show_tile(ie_doc *d, ie_channel ch, uint8_t *tile) {
    if (doc_plain_view(d, ch)) return;
    uint8_t line[IE_TILE_SIZE * 4];
    for (int y = 0; y < IE_TILE_SIZE; y++, tile += sizeof line) {
        memcpy(line, tile, sizeof line);
        doc_show(d, ch, tile, IE_FMT_RGBA8, line, IE_TILE_SIZE, 0, y);
    }
}

/* From the coarsest level that is fine enough. */
static uint8_t *lift_infinite(ie_doc *d, const int b[4], int max_side, int *w, int *h, int *k) {
    int32_t node = doc_frame(d);
    int s = 1;
    double ox = 0, oy = 0; /* the node's corner, in the frame's pixels */
    while ((b[2] - b[0]) / s >= max_side || (b[3] - b[1]) / s >= max_side) {
        const int32_t up = space_parent(d->space, node); /* may only now decide the quadrant */
        if (up < 0) return NULL;
        ox -= (d->space->v[node].q & 1) * (double)IE_TILE_SIZE * s;
        oy -= (d->space->v[node].q >> 1) * (double)IE_TILE_SIZE * s;
        node = up;
        s *= 2;
    }
    *k = s;
    *w = (b[2] - b[0] + s - 1) / s;
    *h = (b[3] - b[1] + s - 1) / s;
    const int64_t x0 = (int64_t)floor((b[0] - ox) / s), y0 = (int64_t)floor((b[1] - oy) / s);
    uint8_t *out = (uint8_t *)calloc((size_t)*w * (size_t)*h, 4), *tile = (uint8_t *)malloc(IE_TILE_PIXELS * 4),
            *sb = (uint8_t *)malloc(IE_TILE_PIXELS);
    bool ok = out && tile && sb;
    d->lift_on = false; /* compose them as if they were still there */
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ok && ty * IE_TILE_SIZE < y0 + *h; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); ok && tx * IE_TILE_SIZE < x0 + *w; tx++) {
            const int32_t n = space_step(d->space, node, tx, ty);
            if (n < 0) {
                ok = false;
                break;
            }
            if (!doc_compose(d, d->lift_lo, d->lift_hi + 1, space_key(d->space, n), false, IE_CH_COLOUR, false,
                             IE_FMT_RGBA8, tile))
                continue;
            show_tile(d, IE_CH_COLOUR, tile);
            const uint8_t *sel = d->lift_sel ? space_tile(d, d->sel, n, sb) : NULL;
            if (d->lift_sel && !sel && !d->sel->outside) continue;
            for (int y = 0; y < IE_TILE_SIZE; y++)
                for (int x = 0; x < IE_TILE_SIZE; x++) {
                    const int64_t px = tx * IE_TILE_SIZE + x - x0, py = ty * IE_TILE_SIZE + y - y0;
                    if (px < 0 || py < 0 || px >= *w || py >= *h) continue;
                    const size_t i = (size_t)y * IE_TILE_SIZE + (size_t)x;
                    uint8_t *o = out + ((size_t)py * (size_t)*w + (size_t)px) * 4;
                    memcpy(o, tile + i * 4, 4);
                    if (sel) o[3] = (uint8_t)((o[3] * sel[i] + 127) / 255);
                }
        }
    }
    d->lift_on = true;
    free(tile);
    free(sb);
    if (ok) return out;
    free(out);
    return NULL;
}

static uint8_t *lift_picture(ie_doc *d, int max_side, int *w, int *h, int *k) {
    int x0, y0, x1, y1;
    if (!d->lift_on || max_side < 1 || !ie_doc_lift_bounds(d, &x0, &y0, &x1, &y1)) return NULL;
    if (d->space) {
        const int b[4] = { x0, y0, x1, y1 };
        return lift_infinite(d, b, max_side, w, h, k);
    }
    const int side = x1 - x0 > y1 - y0 ? x1 - x0 : y1 - y0, s = (side + max_side - 1) / max_side;
    *k = s;
    *w = (x1 - x0 + s - 1) / s;
    *h = (y1 - y0 + s - 1) / s;
    uint8_t *out = (uint8_t *)calloc((size_t)*w * (size_t)*h, 4), *tile = (uint8_t *)malloc(IE_TILE_PIXELS * 4);
    if (!out || !tile) {
        free(out);
        free(tile);
        return NULL;
    }
    d->lift_on = false; /* compose them as if they were still there */
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ty * IE_TILE_SIZE < y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); tx * IE_TILE_SIZE < x1; tx++) {
            const ie_tile_key key = ie_key(0, tx, ty);
            if (!doc_compose(d, d->lift_lo, d->lift_hi + 1, key, false, d->channel, false, IE_FMT_RGBA8, tile))
                continue;
            show_tile(d, d->channel, tile);
            const uint8_t *sel = d->lift_sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (d->lift_sel && !sel) continue;
            const int64_t ox = tx * IE_TILE_SIZE - x0, oy = ty * IE_TILE_SIZE - y0;
            /* Every s-th pixel is good enough while dragging. */
            for (int64_t y = ie_floormod(-oy, s); y < IE_TILE_SIZE; y += s) {
                if (oy + y < 0 || (oy + y) / s >= *h) continue;
                for (int64_t x = ie_floormod(-ox, s); x < IE_TILE_SIZE; x += s) {
                    if (ox + x < 0 || (ox + x) / s >= *w) continue;
                    const size_t i = (size_t)(y * IE_TILE_SIZE + x);
                    uint8_t *o = out + ((size_t)((oy + y) / s) * (size_t)*w + (size_t)((ox + x) / s)) * 4;
                    memcpy(o, tile + i * 4, 4);
                    if (sel) o[3] = (uint8_t)((o[3] * sel[i] + 127) / 255);
                }
            }
        }
    }
    d->lift_on = true;
    free(tile);
    return out;
}

uint8_t *ie_doc_lift_image(ie_doc *d, int max_side, int *w, int *h, int *k) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    if (!d->lift_on || doc_moving(d, mark) <= 1) return lift_picture(d, max_side, w, h, k);
    /* Several picked layers need not be neighbours: compose a list of only them,
     * each as if it were at the top level. */
    layer_item *only = (layer_item *)malloc((size_t)d->list.count * sizeof *only);
    if (!only) return NULL;
    int n = 0, root = 0;
    for (int i = d->list.count - 1; i >= 0; i--) {
        if (!mark[i]) continue;
        if (!(i + 1 < d->list.count && mark[i + 1] && d->list.items[i].depth > root)) root = d->list.items[i].depth;
        only[n] = d->list.items[i];
        only[n].depth -= root;
        const int base = ie_doc_clip_base(d, i);
        if (base < 0 || !mark[base]) only[n].props.clip = false;
        n++;
    }
    for (int i = 0; i < n / 2; i++) { /* bottom first again */
        const layer_item t = only[i];
        only[i] = only[n - 1 - i];
        only[n - 1 - i] = t;
    }
    /* The bounds come from the real list; compose from the short one. */
    int b[4];
    uint8_t *out = NULL;
    if (ie_doc_lift_bounds(d, &b[0], &b[1], &b[2], &b[3])) {
        const layer_list was = d->list;
        const int lo = d->lift_lo, hi = d->lift_hi;
        uint8_t lifted[IE_DOC_MAX_LAYERS];
        memcpy(lifted, d->lifted, sizeof lifted);
        d->list.items = only;
        d->list.count = d->list.cap = n;
        d->list.active = n - 1;
        d->lift_lo = 0;
        d->lift_hi = n - 1;
        memset(d->lifted, 1, (size_t)n);
        out = lift_picture(d, max_side, w, h, k);
        d->list = was;
        d->lift_lo = lo;
        d->lift_hi = hi;
        memcpy(d->lifted, lifted, sizeof lifted);
    }
    free(only);
    return out;
}

/* ---- the whole canvas ---- */

typedef layer_px *(*map_fn)(const layer_px *src, const void *how);

/* The settings of a filter that are lengths, in pixels. */
static void scale_filter(ie_effect *e, float by) {
    switch (e->type) {
    case IE_EFFECT_SHARPEN: e->v[1] *= by; break;
    case IE_EFFECT_RIPPLE:
    case IE_EFFECT_WAVES: e->v[1] *= by; /* fall through */
    case IE_EFFECT_GAUSSIAN:
    case IE_EFFECT_BOX:
    case IE_EFFECT_MOTION:
    case IE_EFFECT_LENS:
    case IE_EFFECT_HIGH_PASS:
    case IE_EFFECT_MEDIAN:
    case IE_EFFECT_PIXELATE: e->v[0] *= by; break;
    default: break;
    }
}

/* Give the document a new size and run every pixel store through `map`.
 * `m` says where positions go, for text and shapes; NULL turns them into pixels.
 * `effects` is what the sizes of layer effects are multiplied by. */
static bool change_canvas(ie_doc *d, int w, int h, const char *label, map_fn map, const void *how, const double *m,
                          float effects) {
    if (doc_unfit(d)) return false;
    ie_doc_commit_preview(d, NULL);
    view_size size;
    if (!doc_size_make(&size, w, h)) return false;
    const int n = d->list.count;
    struct part {
        layer_px *px, *mask;
        layer_text *text;
        layer_shape *shape;
    } *p = calloc((size_t)n + 1, sizeof *p);
    layer_px *sel = NULL;
    bool ok = p != NULL;
    for (int i = 0; ok && i < n; i++) {
        const layer_item *it = &d->list.items[i];
        p[i].px = map(it->px, how);
        p[i].mask = it->mask ? map(it->mask, how) : NULL;
        p[i].text = it->text && m ? move_text(it->text, m) : NULL;
        p[i].shape = it->shape && m ? doc_shape_move(it->shape, m) : NULL;
        ok = p[i].px && (!it->mask || p[i].mask);
    }
    if (ok && d->sel) {
        const imat same = { 1, 0, 0, 1, 0, 0 };
        const doc_rect canvas = { 0, 0, w, h };
        layer_px *t = map(d->sel, how);
        sel = t ? copy_px(t, &same, &canvas) : NULL;
        doc_px_unref(t);
        ok = sel != NULL;
        sel = empty_to_null(sel);
    }
    if (!ok || !doc_edit_begin(d, label)) {
        for (int i = 0; p && i < n; i++) {
            doc_px_unref(p[i].px);
            doc_px_unref(p[i].mask);
            doc_text_unref(p[i].text);
            doc_shape_unref(p[i].shape);
        }
        free(p);
        doc_px_unref(sel);
        doc_size_free(&size);
        return false;
    }
    for (int i = 0; i < n; i++) set_parts(&d->list.items[i], p[i].px, p[i].mask, p[i].text, p[i].shape);
    free(p);
    for (int i = 0; effects != 1 && i < n; i++) { /* effects keep their size next to the picture */
        ie_style *q = &d->list.items[i].props.style;
        for (int e = 0; e < IE_STYLE_COUNT; e++) {
            q->item[e].size *= effects;
            q->item[e].soften *= effects;
            if (e != IE_STYLE_BEVEL) q->item[e].distance *= effects; /* the bevel's is an angle */
        }
        *q = ie_style_clean(q);
        ie_filters *fl = &d->list.items[i].props.filters;
        for (int k = 0; k < fl->count; k++) scale_filter(&fl->item[k].effect, effects);
        *fl = ie_filters_clean(fl);
    }
    if (!doc_size_change(d, &size)) {
        doc_px_unref(sel);
        return doc_edit_abort(d);
    }
    for (int i = 0; i < n; i++) { /* shapes are drawn afresh for the new canvas */
        layer_item *it = &d->list.items[i];
        layer_px *px = it->shape ? doc_shape_render(d, &it->shape->s) : NULL;
        if (!px) continue; /* without memory the moved pixels stay */
        doc_px_unref(it->px);
        it->px = px;
    }
    doc_invalidate_all(d);
    for (int i = 0; i < n; i++) d->list.items[i].px->wide = doc_px_outside(d, d->list.items[i].px);
    if (m && !doc_guides_follow(d, m, w, h)) {
        doc_px_unref(sel);
        return doc_edit_abort(d);
    }
    if (d->sel && !doc_sel_record(d, sel)) return doc_edit_abort(d);
    return doc_edit_commit(d);
}

typedef struct copy_how {
    imat m;
    doc_rect cut;
    bool use_cut;
} copy_how;
static layer_px *map_copy(const layer_px *src, const void *how) {
    const copy_how *c = (const copy_how *)how;
    return copy_px(src, &c->m, c->use_cut ? &c->cut : NULL);
}

bool doc_do_set_canvas(ie_doc *d, int x, int y, int w, int h, bool cut, const char *label) {
    if (!ie_doc_size_ok(w, h) || abs(x) > IE_DOC_MAX_SIDE * 2 || abs(y) > IE_DOC_MAX_SIDE * 2) return false;
    if (x == 0 && y == 0 && w == d->w && h == d->h) return false;
    const copy_how how = { { 1, 0, 0, 1, x, y }, { 0, 0, w, h }, cut };
    const double m[6] = { 1, 0, -x, 0, 1, -y };
    return change_canvas(d, w, h, label ? label : "Canvas size", map_copy, &how, m, 1);
}

bool doc_do_turn_image(ie_doc *d, ie_turn t) {
    copy_how how;
    memset(&how, 0, sizeof how);
    int w = d->w, h = d->h;
    switch (t) { /* old = f(new) */
    case IE_TURN_RIGHT:
        how.m = (imat){ 0, 1, -1, 0, 0, d->h - 1 };
        w = d->h;
        h = d->w;
        break;
    case IE_TURN_LEFT:
        how.m = (imat){ 0, -1, 1, 0, d->w - 1, 0 };
        w = d->h;
        h = d->w;
        break;
    case IE_TURN_HALF: how.m = (imat){ -1, 0, 0, -1, d->w - 1, d->h - 1 }; break;
    case IE_FLIP_X: how.m = (imat){ -1, 0, 0, 1, d->w - 1, 0 }; break;
    case IE_FLIP_Y: how.m = (imat){ 1, 0, 0, -1, 0, d->h - 1 }; break;
    default: return false;
    }
    /* Where positions go, for shapes. Text cannot follow and becomes pixels. */
    const double W = d->w, H = d->h;
    const double to[5][6] = { { 0, 1, 0, -1, 0, W },  /* left */
                              { 0, -1, H, 1, 0, 0 },  /* right */
                              { -1, 0, W, 0, -1, H }, /* half */
                              { -1, 0, W, 0, 1, 0 },  /* flip x */
                              { 1, 0, 0, 0, -1, H } };
    return change_canvas(d, w, h, t >= IE_FLIP_X ? "Flip image" : "Rotate image", map_copy, &how, to[t], 1);
}

typedef struct scale_how {
    double fx, fy;
    ie_filter f;
} scale_how;
static layer_px *map_scale(const layer_px *src, const void *how) {
    const scale_how *c = (const scale_how *)how;
    doc_rect box;
    if (!doc_px_bounds(src, &box)) return doc_px_new(ie_tile_store_format(src->store));
    return scale_px(src, &box, c->fx, 0, c->fy, 0, c->f, NULL);
}

bool doc_do_scale_image(ie_doc *d, int w, int h, ie_filter f) {
    if (!ie_doc_size_ok(w, h) || (w == d->w && h == d->h)) return false;
    const scale_how how = { (double)w / d->w, (double)h / d->h, f };
    const double m[6] = { how.fx, 0, 0, 0, how.fy, 0 };
    return change_canvas(d, w, h, "Image size", map_scale, &how, m, (float)sqrt(how.fx * how.fy));
}
