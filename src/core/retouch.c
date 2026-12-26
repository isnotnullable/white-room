/* SPDX-License-Identifier: MIT */
/* Dodge, burn, smudge and heal.
 *
 * Dodge and burn move the tone of a pixel by a weight that depends on that tone.
 *
 * Smudge keeps a patch of picture under the brush. At each step the patch moves
 * along, mixes with what it meets and is written back.
 *
 * Heal copies texture from another place and adds a smooth correction, so that
 * the copy meets the surroundings without a seam: the correction is the
 * harmonic function that equals the difference between picture and copy along
 * the rim (P. Perez, M. Gangnet, A. Blake, "Poisson Image Editing", 2003). It is
 * found on a pyramid of grids, coarse to fine, with Gauss-Seidel steps on each.
 * The place to copy from is the one shift whose surroundings fit best, found by
 * trying a grid of shifts and refining the best few.
 *
 * Tones are square roots of linear light, close enough to how even steps look,
 * and quick both ways. Everything is computed in float, whatever the layer
 * stores. Written from first principles and that paper. */
#include "retouch.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T IE_TILE_SIZE

static float unit(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }

/* ---- blending into the layer ---- */

/* With a third as the strongest effect, lighter stays lighter in every range. */
static float dodge_tone(const ie_brush *b, float v, float a) {
    const float u = 1.0f - v;
    const float k = b->tones == IE_TONES_SHADOWS ? u * u : b->tones == IE_TONES_HIGHLIGHTS ? v * v : 4.0f * v * u;
    a *= k / 3.0f;
    return b->mode == IE_BRUSH_DODGE ? v + u * a : v - v * a;
}

/* p is premultiplied and linear, unless `plain`. */
static void dodge_pixel(const ie_brush *b, float *p, float a, bool plain) {
    if (p[3] <= 0.0f) return;
    /* What is brighter than white is scaled down to it meanwhile. */
    const float peak = fmaxf(1.0f, fmaxf(p[0], fmaxf(p[1], p[2])) / p[3]);
    float v[3];
    for (int c = 0; c < 3; c++) {
        v[c] = unit(p[c] / p[3] / peak);
        if (!plain) v[c] = sqrtf(v[c]);
    }
    if (b->keep_colour) {
        const float l = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2], to = dodge_tone(b, l, a);
        float top = 0.0f;
        for (int c = 0; c < 3; c++) {
            v[c] = l > 0.0f ? v[c] * to / l : to;
            if (v[c] > top) top = v[c];
        }
        /* Too bright to show: move towards grey of the same tone. */
        if (top > 1.0f)
            for (int c = 0; c < 3; c++) v[c] = to + (v[c] - to) * (1.0f - to) / (top - to);
    } else
        for (int c = 0; c < 3; c++) v[c] = dodge_tone(b, v[c], a);
    for (int c = 0; c < 3; c++) p[c] = (plain ? v[c] : v[c] * v[c]) * peak * p[3];
}

void retouch_blend(const paint_in *in, uint8_t *out, const uint8_t *base, int x0, int y0, int x1, int y1) {
    const ie_brush *br = in->brush;
    const bool tones = br->mode == IE_BRUSH_DODGE || br->mode == IE_BRUSH_BURN;
    const bool plain = !ie_channel_is_colour(in->ch);
    /* A smudge has its strength in the work pixels already. Only finer tiles
     * of an infinite document, which get it enlarged, need the brush's edge. */
    const bool whole = br->mode == IE_BRUSH_SMUDGE && in->k == 0;
    const float scale = (br->mode == IE_BRUSH_SMUDGE ? 1.0f : br->opacity) / 65535.0f;
    const size_t bpp = ie_format_bpp(in->fmt), n = (size_t)(x1 - x0);
    float a[T], f[T * 4], to[T * 4];
    _Alignas(8) uint8_t line[T * 16];
    for (int y = y0; y < y1; y++) {
        const size_t row = (size_t)(in->cy + (y >> in->k)) * T + (size_t)in->cx, at = (size_t)y * T + (size_t)x0;
        bool any = false;
        for (size_t i = 0; i < n; i++) {
            const uint16_t cov = in->cov[row + (size_t)((x0 + (int)i) >> in->k)];
            a[i] = whole ? (cov ? 1.0f : 0.0f) : (float)cov * scale;
            if (in->sel) a[i] *= (float)in->sel[at + i] / 255.0f;
            any = any || a[i] > 0.0f;
        }
        if (!any) continue;
        if (in->mask) {
            for (size_t i = 0; i < n; i++) {
                if (a[i] <= 0.0f) continue;
                const float was = (float)base[at + i];
                float now;
                if (tones)
                    now = 255.0f * (1.0f - dodge_tone(br, 1.0f - was / 255.0f, a[i])); /* it stores what is hidden */
                else
                    now = was + ((float)in->colour[(row + (size_t)((x0 + (int)i) >> in->k)) * 4] - was) * a[i];
                out[at + i] = (uint8_t)lrintf(now);
            }
            continue;
        }
        ie_channel_load(in->ch, in->fmt, f, base + at * bpp, n);
        if (tones)
            for (size_t i = 0; i < n; i++) {
                if (a[i] > 0.0f) dodge_pixel(br, f + i * 4, a[i], plain);
            }
        else {
            const uint8_t *w = in->colour + (row + (size_t)(x0 >> in->k)) * bpp;
            if (in->k) {
                for (size_t i = 0; i < n; i++)
                    memcpy(line + i * bpp, in->colour + (row + (size_t)((x0 + (int)i) >> in->k)) * bpp, bpp);
                w = line;
            }
            ie_channel_load(in->ch, in->fmt, to, w, n);
            for (size_t i = 0; i < n; i++)
                for (int c = 0; c < 4; c++) f[i * 4 + c] += (to[i * 4 + c] - f[i * 4 + c]) * a[i];
        }
        ie_channel_store(in->ch, in->fmt, line, f, n);
        for (size_t i = 0; i < n; i++)
            if (a[i] > 0.0f) memcpy(out + (at + i) * bpp, line + i * bpp, bpp);
    }
}

/* ---- pixels by position ---- */

/* The run of at most n positions from p that lies in one tile. Sets the tile and
 * the place in it; false when it lies outside the canvas. */
static bool run_at(int64_t p, int n, int size, bool wrap, int64_t *tile, int *in, int *run) {
    if (size && wrap)
        p = ie_floormod(p, size);
    else if (size && p < 0) {
        *run = -p < n ? (int)-p : n;
        return false;
    } else if (size && p >= size) {
        *run = n;
        return false;
    }
    *tile = ie_floordiv(p, T);
    *in = (int)(p - *tile * T);
    *run = T - *in < n ? T - *in : n;
    if (size && size - p < *run) *run = (int)(size - p);
    return true;
}

/* ---- smudge ---- */

struct smudge {
    int r, side;  /* the patch has (2r + 1)^2 pixels */
    float *patch; /* premultiplied; alpha < 0 = off the canvas */
    float *row;
    float strength;
    bool down;
    double x, y;
};

smudge *smudge_new(float size, float strength) {
    smudge *s = (smudge *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->r = (int)ceilf(size * 0.5f) + 1;
    s->side = 2 * s->r + 1;
    s->strength = strength;
    s->patch = (float *)malloc((size_t)s->side * (size_t)s->side * 4 * sizeof(float));
    s->row = (float *)malloc((size_t)s->side * 4 * sizeof(float));
    if (s->patch && s->row) return s;
    smudge_free(s);
    return NULL;
}

void smudge_free(smudge *s) {
    if (!s) return;
    free(s->patch);
    free(s->row);
    free(s);
}

/* Each step moves the patch along with the brush and mixes a share of it in. So
 * the picture follows at that share of the brush's speed, however long the
 * steps are, until the brush has left it behind. */
bool smudge_dab(const retouch_host *h, smudge *s, const dab *b) {
    if (s->down && b->x == s->x && b->y == s->y) return true;
    const size_t bpp = ie_format_bpp(h->fmt);
    const int64_t x0 = (int64_t)floor(b->x) - s->r, y0 = (int64_t)floor(b->y) - s->r;
    for (int j = 0; j < s->side; j++) {
        float *patch = s->patch + (size_t)j * (size_t)s->side * 4;
        const float dy = (float)(j - s->r);
        int64_t ty = 0;
        int ly = 0, one;
        const bool there = run_at(y0 + j, 1, h->h, h->wrap, &ty, &ly, &one);
        for (int i = 0, n; i < s->side; i += n) {
            int64_t tx = 0;
            int lx = 0;
            n = s->side - i;
            if (!there || !run_at(x0 + i, n, h->w, h->wrap, &tx, &lx, &n)) {
                for (int k = 0; k < n; k++) patch[(i + k) * 4 + 3] = -1.0f;
                continue;
            }
            uint8_t *px = h->work(h->user, tx, ty);
            if (!px) return false;
            px += ((size_t)ly * T + (size_t)lx) * bpp;
            ie_channel_load(h->ch, h->fmt, s->row, px, (size_t)n);
            int first = n, last = 0;
            for (int k = 0; k < n; k++) {
                float *p = patch + (i + k) * 4;
                const float *c = s->row + k * 4, dx = (float)(i + k - s->r);
                const float w = s->down && p[3] >= 0.0f ? dab_weight(b, dx * dx + dy * dy) : 0.0f;
                if (w <= 0.0f) {
                    memcpy(p, c, 4 * sizeof(float));
                    continue;
                }
                const float f = w * s->strength;
                for (int q = 0; q < 4; q++) p[q] = c[q] + (p[q] - c[q]) * f;
                if (k < first) first = k;
                last = k + 1;
            }
            if (first < last)
                ie_channel_store(h->ch, h->fmt, px + (size_t)first * bpp, patch + (i + first) * 4,
                                 (size_t)(last - first));
        }
    }
    s->down = true;
    s->x = b->x;
    s->y = b->y;
    return true;
}

/* ---- heal ---- */

enum { NOTHING, KNOWN, TODO, DONE }; /* clear or off the canvas; picture; covered; healed */

typedef struct area { /* a piece of the picture */
    int x, y, w, h;
    float *px; /* tones and alpha, not premultiplied */
    uint8_t *is;
} area;

typedef struct healer {
    const retouch_host *h;
    int x0, y0, w, h_, cell, nx, ny; /* the box, cut into cells */
    uint8_t *state;                  /* cells: 0 empty, TODO, DONE */
    uint8_t *tile, *in;              /* scratch */
    /* With several cells: a smooth fill of all that is covered, one value for
     * `f` x `f` pixels. It keeps the pieces from drifting off in tone. */
    float *guide;
    uint8_t *guide_is;
    int gw, gh, f;
} healer;

static void area_free(area *a) {
    free(a->px);
    free(a->is);
}

/* Tones of a premultiplied linear row, in place. */
static void to_tones(const retouch_host *h, float *p, size_t n) {
    const bool plain = !ie_channel_is_colour(h->ch);
    for (size_t i = 0; i < n; i++, p += 4) {
        if (p[3] <= 0.0f) continue;
        for (int c = 0; c < 3; c++) {
            p[c] /= p[3];
            if (!plain) p[c] = sqrtf(fmaxf(p[c], 0.0f));
        }
    }
}

/* Read the work pixels, or those from before the stroke. */
static bool area_read(healer *q, area *a, int x, int y, int w, int h, bool before) {
    const retouch_host *o = q->h;
    const size_t bpp = ie_format_bpp(o->fmt), n = (size_t)w * (size_t)h;
    *a = (area){ x, y, w, h, (float *)malloc(n * 4 * sizeof(float)), (uint8_t *)calloc(n, 1) };
    if (!a->px || !a->is) {
        area_free(a);
        return false;
    }
    for (int j = 0, nj; j < h; j += nj) {
        int64_t ty = 0;
        int ly = 0;
        nj = h - j;
        if (!run_at((int64_t)y + j, nj, o->h, o->wrap, &ty, &ly, &nj)) continue;
        for (int i = 0, ni; i < w; i += ni) {
            int64_t tx = 0;
            int lx = 0;
            ni = w - i;
            if (!run_at((int64_t)x + i, ni, o->w, o->wrap, &tx, &lx, &ni)) continue;
            const uint8_t *px;
            if (before) {
                if (!(px = o->before(o->user, tx, ty, q->tile))) continue;
            } else {
                if (!(px = o->work(o->user, tx, ty))) {
                    area_free(a);
                    return false;
                }
                memset(q->in, 0, T * T);
                o->covered(o->user, tx, ty, q->in);
            }
            for (int r = 0; r < nj; r++) {
                const size_t from = (size_t)(ly + r) * T + (size_t)lx, at = (size_t)(j + r) * (size_t)w + (size_t)i;
                float *f = a->px + at * 4;
                ie_channel_load(o->ch, o->fmt, f, px + from * bpp, (size_t)ni);
                to_tones(o, f, (size_t)ni);
                for (int k = 0; k < ni; k++) {
                    uint8_t is = f[k * 4 + 3] > 0.0f ? KNOWN : NOTHING;
                    if (!before && q->in[from + (size_t)k]) {
                        /* In the box's repeat of a seamless canvas. */
                        int64_t bx = (int64_t)x + i + k - q->x0, by = (int64_t)y + j + r - q->y0;
                        if (o->wrap) {
                            bx = ie_floormod(bx, o->w);
                            by = ie_floormod(by, o->h);
                        }
                        const bool inside = bx >= 0 && by >= 0 && bx < q->w && by < q->h_;
                        const uint8_t s = inside ? q->state[(by / q->cell) * q->nx + bx / q->cell] : TODO;
                        is = s == DONE ? (is ? DONE : NOTHING) : TODO;
                    }
                    a->is[at + (size_t)k] = is;
                }
            }
        }
    }
    return true;
}

static bool area_write(healer *q, const area *a, const uint8_t *hole) {
    const retouch_host *o = q->h;
    const size_t bpp = ie_format_bpp(o->fmt);
    const bool plain = !ie_channel_is_colour(o->ch);
    for (int j = 0; j < a->h; j++)
        for (int i = 0, n; i < a->w; i += n) {
            int64_t tx = 0, ty = 0;
            int lx = 0, ly = 0, one;
            n = a->w - i;
            if (!run_at((int64_t)a->y + j, 1, o->h, o->wrap, &ty, &ly, &one) ||
                !run_at((int64_t)a->x + i, n, o->w, o->wrap, &tx, &lx, &n))
                continue;
            uint8_t *px = NULL;
            for (int k = 0; k < n; k++) {
                const size_t at = (size_t)j * (size_t)a->w + (size_t)(i + k);
                if (!hole[at]) continue;
                if (!px && !(px = o->work(o->user, tx, ty))) return false;
                const float *f = a->px + at * 4;
                float p[4] = { 0, 0, 0, unit(f[3]) };
                for (int c = 0; c < 3; c++) {
                    const float v = o->fmt == IE_FMT_RGBA32F ? fminf(fmaxf(f[c], 0.0f), 64.0f) : unit(f[c]);
                    p[c] = (plain ? v : v * v) * p[3];
                }
                ie_channel_store(o->ch, o->fmt, px + ((size_t)ly * T + (size_t)(lx + k)) * bpp, p, 1);
            }
        }
    return true;
}

/* Fill v (4 floats a pixel) where is[] == 2 with the smooth function that has
 * the given values where is[] == 1. Pixels with 0 are not part of the area. */
static bool smooth(float *v, uint8_t *is, int w, int h) {
    const size_t W = (size_t)w, n = W * (size_t)h;
    if (w > 1 || h > 1) {
        const int cw = (w + 1) / 2, ch = (h + 1) / 2;
        const size_t m = (size_t)cw * (size_t)ch;
        float *cv = (float *)calloc(m * 4, sizeof(float));
        uint8_t *ci = (uint8_t *)malloc(m);
        bool ok = cv && ci;
        bool open = false;
        for (int y = 0; ok && y < ch; y++)
            for (int x = 0; x < cw; x++) {
                float sum[4] = { 0, 0, 0, 0 };
                int k = 0;
                for (int j = y * 2; j < y * 2 + 2 && j < h; j++)
                    for (int i = x * 2; i < x * 2 + 2 && i < w; i++) {
                        const size_t at = (size_t)j * W + (size_t)i;
                        if (is[at] != 1) continue;
                        for (int c = 0; c < 4; c++) sum[c] += v[at * 4 + (size_t)c];
                        k++;
                    }
                const size_t at = (size_t)y * (size_t)cw + (size_t)x;
                ci[at] = k ? 1 : 2; /* all else counts as open, so that the coarse grids hang together */
                open = open || !k;
                for (int c = 0; k && c < 4; c++) cv[at * 4 + (size_t)c] = sum[c] / (float)k;
            }
        if (ok && open && (cw < w || ch < h)) ok = smooth(cv, ci, cw, ch);
        for (int y = 0; ok && y < h; y++)
            for (int x = 0; x < w; x++) {
                const size_t at = (size_t)y * W + (size_t)x;
                if (is[at] != 2) continue;
                const float fx = (float)x * 0.5f - 0.25f, fy = (float)y * 0.5f - 0.25f;
                int ax = (int)floorf(fx), ay = (int)floorf(fy);
                const float kx = fx - (float)ax, ky = fy - (float)ay;
                const int bx = ax + 1 < cw ? ax + 1 : cw - 1, by = ay + 1 < ch ? ay + 1 : ch - 1;
                if (ax < 0) ax = 0;
                if (ay < 0) ay = 0;
                const float *p = cv + ((size_t)ay * (size_t)cw + (size_t)ax) * 4,
                            *r = cv + ((size_t)ay * (size_t)cw + (size_t)bx) * 4;
                const float *s = cv + ((size_t)by * (size_t)cw + (size_t)ax) * 4,
                            *t = cv + ((size_t)by * (size_t)cw + (size_t)bx) * 4;
                for (int c = 0; c < 4; c++)
                    v[at * 4 + (size_t)c] = (p[c] * (1 - kx) + r[c] * kx) * (1 - ky) +
                                            (s[c] * (1 - kx) + t[c] * kx) * ky;
            }
        free(cv);
        free(ci);
        if (!ok) return false;
    }
    for (int pass = 0; pass < 10 && n > 1; pass++)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const size_t at = (size_t)y * W + (size_t)x;
                if (is[at] != 2) continue;
                float sum[4] = { 0, 0, 0, 0 };
                int k = 0;
#define ADD(cond, o)                                                                                                   \
    if ((cond) && is[o]) {                                                                                             \
        const float *f = v + (o) * 4;                                                                                  \
        sum[0] += f[0];                                                                                                \
        sum[1] += f[1];                                                                                                \
        sum[2] += f[2];                                                                                                \
        sum[3] += f[3];                                                                                                \
        k++;                                                                                                           \
    }
                ADD(x > 0, at - 1)
                ADD(x + 1 < w, at + 1)
                ADD(y > 0, at - W)
                ADD(y + 1 < h, at + W)
#undef ADD
                    for (int c = 0; k && c < 4; c++) v[at * 4 + (size_t)c] = sum[c] / (float)k;
            }
    return true;
}

/* Cells that are covered or beside one that is. */
static bool cell_near(const healer *q, int cx, int cy) {
    for (int y = cy - 1; y <= cy + 1; y++)
        for (int x = cx - 1; x <= cx + 1; x++)
            if (x >= 0 && y >= 0 && x < q->nx && y < q->ny && q->state[y * q->nx + x]) return true;
    return false;
}

static bool guide_make(healer *q) {
    q->f = ((q->w > q->h_ ? q->w : q->h_) + 1023) / 1024;
    q->gw = (q->w + q->f - 1) / q->f;
    q->gh = (q->h_ + q->f - 1) / q->f;
    const size_t n = (size_t)q->gw * (size_t)q->gh;
    uint32_t *count = (uint32_t *)calloc(n, sizeof *count);
    q->guide = (float *)calloc(n * 4, sizeof(float));
    q->guide_is = (uint8_t *)calloc(n, 1);
    bool ok = count && q->guide && q->guide_is;
    for (int cy = 0; ok && cy < q->ny; cy++)
        for (int cx = 0; ok && cx < q->nx; cx++) {
            if (!cell_near(q, cx, cy)) continue;
            const int x0 = cx * q->cell, y0 = cy * q->cell;
            const int w = q->w - x0 < q->cell ? q->w - x0 : q->cell, h = q->h_ - y0 < q->cell ? q->h_ - y0 : q->cell;
            area a;
            if (!area_read(q, &a, q->x0 + x0, q->y0 + y0, w, h, false)) {
                ok = false;
                break;
            }
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const size_t i = (size_t)y * (size_t)w + (size_t)x,
                                 g = (size_t)((y0 + y) / q->f) * (size_t)q->gw + (size_t)((x0 + x) / q->f);
                    if (a.is[i] == TODO && !q->guide_is[g]) q->guide_is[g] = 2;
                    if (a.is[i] != KNOWN) continue;
                    q->guide_is[g] = 1;
                    count[g]++;
                    for (int c = 0; c < 4; c++) q->guide[g * 4 + (size_t)c] += a.px[i * 4 + (size_t)c];
                }
            area_free(&a);
        }
    for (size_t i = 0; ok && i < n; i++)
        for (int c = 0; count[i] && c < 4; c++) q->guide[i * 4 + (size_t)c] /= (float)count[i];
    free(count);
    return ok && smooth(q->guide, q->guide_is, q->gw, q->gh);
}

/* The guide at a pixel of the box, NULL outside or where nothing is known. */
static const float *guide_at(const healer *q, int x, int y) {
    if (!q->guide || x < 0 || y < 0 || x >= q->w || y >= q->h_) return NULL;
    const size_t g = (size_t)(y / q->f) * (size_t)q->gw + (size_t)(x / q->f);
    return q->guide_is[g] ? q->guide + g * 4 : NULL;
}

#define SAMPLES 600
typedef struct samples {
    int x[SAMPLES], y[SAMPLES], n;
} samples;

static uint32_t scatter(uint32_t v) {
    v *= 0x9E3779B1u;
    v ^= v >> 15;
    v *= 0x2C1B3C6Du;
    return v ^ v >> 13;
}

/* Spread at most SAMPLES picks over the marked pixels. */
static void pick_samples(const uint8_t *mark, uint8_t what, int w, int h, samples *s) {
    size_t total = 0;
    s->n = 0;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) total += mark[i] == what;
    const uint32_t part = total <= SAMPLES ? UINT32_MAX
                                           : (uint32_t)((double)SAMPLES * 0.9 / (double)total * 4294967295.0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)x;
            if (mark[i] != what || s->n == SAMPLES || scatter((uint32_t)i + 1) > part) continue;
            s->x[s->n] = x;
            s->y[s->n++] = y;
        }
}

/* How badly the picture `o` away fits: rim against rim, apart from an even
 * difference, which the correction takes care of. */
static float misfit(const area *a, const samples *rim, const samples *hole, float rim_var, int ox, int oy, float far) {
    float sum[3] = { 0, 0, 0 }, sq = 0;
#define AT(X, Y) ((size_t)(Y) * (size_t)a->w + (size_t)(X))
    for (int i = 0; i < hole->n; i++) {
        const int x = hole->x[i] + ox, y = hole->y[i] + oy;
        if (x < 0 || y < 0 || x >= a->w || y >= a->h || a->is[AT(x, y)] != KNOWN) return INFINITY;
        const float *p = a->px + AT(x, y) * 4;
        for (int c = 0; c < 3; c++) {
            sum[c] += p[c];
            sq += p[c] * p[c];
        }
    }
    /* Something stands out inside, such as another blemish. */
    const float hn = (float)hole->n;
    float extra = (sq - (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]) / hn) / hn - 1.5f * rim_var;
    if (extra < 0) extra = 0;
    sum[0] = sum[1] = sum[2] = sq = 0;
    int n = 0;
    for (int i = 0; i < rim->n; i++) {
        const int x = rim->x[i] + ox, y = rim->y[i] + oy;
        if (x < 0 || y < 0 || x >= a->w || y >= a->h || a->is[AT(x, y)] != KNOWN) continue;
        const float *p = a->px + AT(x, y) * 4, *q = a->px + AT(rim->x[i], rim->y[i]) * 4;
        for (int c = 0; c < 3; c++) {
            const float d = p[c] - q[c];
            sum[c] += d;
            sq += d * d;
        }
        n++;
    }
#undef AT
    if (n * 4 < rim->n * 3 || !n) return INFINITY;
    const float k = 1.0f / (float)n, mean = (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]) * k * k;
    return (sq * k - mean + 0.1f * mean + 0.5f * extra) * (1.0f + 0.2f * far) + 1e-6f * far;
}

/* Look for the best shift no longer than `reach` each way. hole[] marks what to
 * replace with 1 and its known surroundings with 2, laid out like a. */
static bool find_shift(const area *a, const uint8_t *hole, int reach, int *ox, int *oy) {
    enum { BEST = 12 };
    struct {
        float cost;
        int x, y;
    } best[BEST];
    samples *s = (samples *)malloc(2 * sizeof *s);
    if (!s) return false;
    pick_samples(hole, 1, a->w, a->h, &s[0]);
    pick_samples(hole, 2, a->w, a->h, &s[1]);
    if (!s[0].n || !s[1].n) {
        free(s);
        return false;
    }
    float sum[3] = { 0, 0, 0 }, sq = 0;
    for (int i = 0; i < s[1].n; i++) {
        const float *p = a->px + ((size_t)s[1].y[i] * (size_t)a->w + (size_t)s[1].x[i]) * 4;
        for (int c = 0; c < 3; c++) {
            sum[c] += p[c];
            sq += p[c] * p[c];
        }
    }
    const float rn = (float)s[1].n, var = (sq - (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]) / rn) / rn;
#define COST(X, Y) misfit(a, &s[1], &s[0], var, X, Y, sqrtf((float)((X) * (X) + (Y) * (Y))) / (float)reach)
    int step = reach / 24;
    if (step < 1) step = 1;
    for (int i = 0; i < BEST; i++) best[i].cost = INFINITY;
    for (int y = -reach; y <= reach; y += step)
        for (int x = -reach; x <= reach; x += step) {
            const float c = COST(x, y);
            if (!(c < best[BEST - 1].cost)) continue;
            int i = BEST - 1;
            for (; i > 0 && c < best[i - 1].cost; i--) best[i] = best[i - 1];
            best[i].cost = c;
            best[i].x = x;
            best[i].y = y;
        }
    for (int i = 0; i < BEST && best[i].cost < INFINITY; i++) {
        for (int k = (step + 1) / 2;; k = (k + 1) / 2) {
            const int cx = best[i].x, cy = best[i].y;
            for (int y = -k; y <= k; y += k)
                for (int x = -k; x <= k; x += k) {
                    const float c = (x || y) ? COST(cx + x, cy + y) : INFINITY;
                    if (c < best[i].cost) {
                        best[i].cost = c;
                        best[i].x = cx + x;
                        best[i].y = cy + y;
                    }
                }
            if (k == 1) break;
        }
    }
#undef COST
    /* The samples may have missed a covered pixel, so look at all of them. */
    bool found = false;
    for (;;) {
        int b = -1;
        for (int i = 0; i < BEST; i++)
            if (best[i].cost < INFINITY && (b < 0 || best[i].cost < best[b].cost)) b = i;
        if (b < 0) break;
        bool ok = true;
        for (int y = 0; ok && y < a->h; y++)
            for (int x = 0; ok && x < a->w; x++) {
                if (hole[(size_t)y * (size_t)a->w + (size_t)x] != 1) continue;
                const int u = x + best[b].x, v = y + best[b].y;
                ok = u >= 0 && v >= 0 && u < a->w && v < a->h && a->is[(size_t)v * (size_t)a->w + (size_t)u] == KNOWN;
            }
        if (ok) {
            *ox = best[b].x;
            *oy = best[b].y;
            found = true;
            break;
        }
        best[b].cost = INFINITY;
    }
    free(s);
    return found;
}

/* Mark the known pixels no further than r from the hole with 2. */
static bool mark_rim(const area *a, uint8_t *hole, int r) {
    const int w = a->w, h = a->h;
    uint8_t *close_by = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    if (!close_by) return false;
    for (int y = 0; y < h; y++) {
        const uint8_t *in = hole + (size_t)y * (size_t)w;
        uint8_t *out = close_by + (size_t)y * (size_t)w;
        for (int x = 0, last = -r - 1; x < w; x++) {
            if (in[x] == 1) last = x;
            if (x - last <= r) out[x] = 1;
        }
        for (int x = w - 1, last = w + r; x >= 0; x--) {
            if (in[x] == 1) last = x;
            if (last - x <= r) out[x] = 1;
        }
    }
    for (int x = 0; x < w; x++) {
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0, last = -r - 1; i < h; i++) {
                const size_t at = (size_t)(pass ? h - 1 - i : i) * (size_t)w + (size_t)x;
                if (close_by[at]) last = i;
                if (i - last <= r && !hole[at] && (a->is[at] == KNOWN || a->is[at] == DONE)) hole[at] = 2;
            }
        }
    }
    free(close_by);
    return true;
}

static bool heal_cell(healer *q, int cx, int cy, float size, bool from, int dx, int dy) {
    const int x0 = q->x0 + cx * q->cell, y0 = q->y0 + cy * q->cell;
    const int w = q->x0 + q->w - x0 < q->cell ? q->x0 + q->w - x0 : q->cell,
              h = q->y0 + q->h_ - y0 < q->cell ? q->y0 + q->h_ - y0 : q->cell;
    const int rim = size > 72 ? 12 : size < 18 ? 3 : (int)(size / 6);
    int reach = 0;
    if (!from) {
        /* Far enough to get past what the brush covers. */
        reach = q->cell * 3 / 2;
        if (reach < q->cell / 2 + (int)size) reach = q->cell / 2 + (int)size;
        if (reach > 768) reach = 768;
    }
    const int m = reach + rim; /* the margin around the cell */
    area a, src = { 0, 0, 0, 0, NULL, NULL };
    if (!area_read(q, &a, x0 - m, y0 - m, w + 2 * m, h + 2 * m, false)) return false;
    const size_t W = (size_t)a.w, n = W * (size_t)a.h;
    uint8_t *hole = (uint8_t *)calloc(n, 1);
    bool ok = hole && (!from || area_read(q, &src, a.x + dx, a.y + dy, a.w, a.h, true));
    int ox = 0, oy = 0;
    bool copy = from;
    if (ok) {
        for (int y = m; y < m + h; y++)
            for (int x = m; x < m + w; x++) {
                const size_t at = (size_t)y * W + (size_t)x;
                if (a.is[at] == TODO && (!from || src.is[at])) hole[at] = 1;
            }
        ok = mark_rim(&a, hole, rim);
    }
    if (ok && !from) copy = find_shift(&a, hole, reach, &ox, &oy);

    /* From here on only the cell and one pixel around it. */
    const int gw = w + 2, gh = h + 2;
    area g = { x0 - 1, y0 - 1, gw, gh, NULL, NULL };
    float *v = NULL;
    uint8_t *mark = NULL;
    int fixed = 0;
    if (ok) {
        g.px = (float *)calloc((size_t)gw * (size_t)gh * 4, sizeof(float));
        g.is = (uint8_t *)calloc((size_t)gw * (size_t)gh, 1);
        v = (float *)calloc((size_t)gw * (size_t)gh * 4, sizeof(float));
        mark = (uint8_t *)calloc((size_t)gw * (size_t)gh, 1);
        ok = g.px && g.is && v && mark;
    }
#define COPY(X, Y)                                                                                                     \
    (from    ? (src.is[(size_t)(Y) * W + (size_t)(X)] ? src.px + ((size_t)(Y) * W + (size_t)(X)) * 4 : NULL)           \
     : !copy ? ZERO                                                                                                    \
     : (X) + ox >= 0 && (Y) + oy >= 0 && (X) + ox < a.w && (Y) + oy < a.h &&                                           \
             a.is[(size_t)((Y) + oy) * W + (size_t)((X) + ox)] == KNOWN                                                \
         ? a.px + ((size_t)((Y) + oy) * W + (size_t)((X) + ox)) * 4                                                    \
         : NULL)
    static const float ZERO[4] = { 0, 0, 0, 0 };
    for (int y = 0; ok && y < gh; y++)
        for (int x = 0; x < gw; x++) {
            const int X = x + m - 1, Y = y + m - 1;
            const size_t at = (size_t)y * (size_t)gw + (size_t)x, big = (size_t)Y * W + (size_t)X;
            if (hole[big] == 1) {
                const float *c = COPY(X, Y);
                mark[at] = 2;
                g.is[at] = 1;
                if (c) memcpy(g.px + at * 4, c, 4 * sizeof(float));
                continue;
            }
            const bool open = !hole[big] && a.is[big] == TODO; /* a piece that is still to come */
            if (hole[big] != 2 && !open) continue;
            bool touches = false;
            for (int j = Y - 1; j <= Y + 1; j++)
                for (int i = X - 1; i <= X + 1; i++) touches = touches || hole[(size_t)j * W + (size_t)i] == 1;
            if (!touches) continue;
            if (open) {
                /* Meet the guide, but keep the texture: compare averages. */
                const float *to = guide_at(q, x0 - q->x0 + x - 1, y0 - q->y0 + y - 1);
                float mean[4] = { 0, 0, 0, 0 };
                int k = 0;
                for (int j = Y - 4; to && j <= Y + 4; j += 2)
                    for (int i = X - 4; i <= X + 4; i += 2) {
                        if (i < 0 || j < 0 || i >= a.w || j >= a.h) continue;
                        const float *c = COPY(i, j);
                        for (int z = 0; c && z < 4; z++) mean[z] += c[z];
                        k += c != NULL;
                    }
                if (!k) continue;
                for (int z = 0; z < 4; z++) v[at * 4 + (size_t)z] = to[z] - mean[z] / (float)k;
                mark[at] = 1;
                fixed++;
                continue;
            }
            /* The mean of a few pixels, or single grains would draw streaks. */
            float sum[4] = { 0, 0, 0, 0 };
            int k = 0;
            for (int j = Y - 1; j <= Y + 1; j++)
                for (int i = X - 1; i <= X + 1; i++) {
                    const float *p = a.px + ((size_t)j * W + (size_t)i) * 4,
                                *c = hole[(size_t)j * W + (size_t)i] == 2 ? COPY(i, j) : NULL;
                    if (!c) continue;
                    for (int z = 0; z < 4; z++) sum[z] += p[z] - c[z];
                    k++;
                }
            if (!k) continue;
            for (int z = 0; z < 4; z++) v[at * 4 + (size_t)z] = sum[z] / (float)k;
            mark[at] = 1;
            fixed++;
        }
#undef COPY
    if (ok && fixed) ok = smooth(v, mark, gw, gh);
    if (ok && (fixed || copy)) {
        for (size_t i = 0; i < (size_t)gw * (size_t)gh; i++)
            if (mark[i] == 2)
                for (int c = 0; c < 4; c++) g.px[i * 4 + (size_t)c] += v[i * 4 + (size_t)c];
        ok = area_write(q, &g, g.is);
    }
    area_free(&g);
    area_free(&a);
    area_free(&src);
    free(hole);
    free(v);
    free(mark);
    return ok;
}

/* Long strokes are healed piece by piece. A finished piece counts as picture for
 * the next one, so that no seams show between them. */
bool heal_area(const retouch_host *h, int x0, int y0, int x1, int y1, float size, bool from, int dx, int dy) {
    healer q;
    memset(&q, 0, sizeof q);
    q.h = h;
    if (h->w && !h->wrap) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > h->w) x1 = h->w;
        if (y1 > h->h) y1 = h->h;
    } else if (h->w) {
        if (x1 - x0 > h->w) x1 = x0 + h->w;
        if (y1 - y0 > h->h) y1 = y0 + h->h;
    }
    if (x1 <= x0 || y1 <= y0) return true;
    q.x0 = x0;
    q.y0 = y0;
    q.w = x1 - x0;
    q.h_ = y1 - y0;
    q.cell = from ? 1024 : size < 32 ? 128 : size > 128 ? 512 : (int)(size * 4);
    /* Small pictures have no room for large pieces of texture. */
    const int room = !h->w ? 512 : (h->w < h->h ? h->w : h->h) / 4;
    if (!from && q.cell > room) q.cell = room > 64 ? room : 64;
    q.nx = (q.w + q.cell - 1) / q.cell;
    q.ny = (q.h_ + q.cell - 1) / q.cell;
    q.state = (uint8_t *)calloc((size_t)q.nx * (size_t)q.ny, 1);
    uint8_t *edge = (uint8_t *)calloc((size_t)q.nx * (size_t)q.ny, 1); /* has known pixels inside */
    q.tile = (uint8_t *)malloc(T * T * 16);
    q.in = (uint8_t *)malloc(T * T);
    bool ok = q.state && edge && q.tile && q.in;
    for (int j = 0, nj; ok && j < q.h_; j += nj)
        for (int i = 0, ni; i < q.w; i += ni) {
            int64_t tx = 0, ty = 0;
            int lx = 0, ly = 0;
            ni = q.w - i;
            nj = q.h_ - j;
            (void)run_at((int64_t)y0 + j, nj, h->h, h->wrap, &ty, &ly, &nj);
            (void)run_at((int64_t)x0 + i, ni, h->w, h->wrap, &tx, &lx, &ni);
            memset(q.in, 0, T * T);
            h->covered(h->user, tx, ty, q.in);
            for (int r = 0; r < nj; r++)
                for (int k = 0; k < ni; k++) {
                    const size_t c = (size_t)((j + r) / q.cell) * (size_t)q.nx + (size_t)((i + k) / q.cell);
                    if (q.in[(size_t)(ly + r) * T + (size_t)(lx + k)])
                        q.state[c] = TODO;
                    else
                        edge[c] = 1;
                }
        }
    if (ok && q.nx * q.ny > 1) ok = guide_make(&q);
    /* From the outside in: first the pieces with picture in them, then those
     * beside a finished one. */
    for (bool more = true, first = true; ok && more; first = false) {
        more = false;
        for (int y = 0; ok && y < q.ny; y++)
            for (int x = 0; ok && x < q.nx; x++) {
                uint8_t *s = &q.state[y * q.nx + x];
                if (*s != TODO) continue;
                const bool beside = (x > 0 && s[-1] == DONE) || (x + 1 < q.nx && s[1] == DONE) ||
                                    (y > 0 && s[-q.nx] == DONE) || (y + 1 < q.ny && s[q.nx] == DONE);
                if (first ? !edge[y * q.nx + x] : !beside) {
                    more = more || first;
                    continue;
                }
                ok = heal_cell(&q, x, y, size, from, dx, dy);
                *s = DONE;
                more = true;
            }
    }
    free(q.state);
    free(edge);
    free(q.tile);
    free(q.in);
    free(q.guide);
    free(q.guide_is);
    return ok;
}
