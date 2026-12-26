/* SPDX-License-Identifier: MIT */
/* Layer effects. Each one is a coverage made from the shape of the layer:
 * moved, grown and blurred for shadows and glows, measured from the edge for
 * the stroke, and lit as a height field for the bevel.
 *
 * Distances come from the linear-time transform of P. Felzenszwalb and D.
 * Huttenlocher, "Distance Transforms of Sampled Functions" (2012). Blurs are
 * three box averages, which come close to a Gaussian at a cost that does not
 * grow with the size. */
#include "style.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FAR_AWAY 1e20f
#define TINY     0.004f /* alpha below this is empty */

static const char *const NAMES[IE_STYLE_COUNT] = { "Drop shadow",    "Outer glow",       "Inner shadow", "Inner glow",
                                                   "Colour overlay", "Bevel and emboss", "Stroke" };

const char *ie_style_name(ie_style_kind k) { return (unsigned)k < IE_STYLE_COUNT ? NAMES[k] : ""; }

ie_style_item ie_style_default(ie_style_kind k) {
    ie_style_item t;
    memset(&t, 0, sizeof t);
    t.opacity = 0.75f;
    t.angle = 120.0f;
    switch (k) {
    case IE_STYLE_DROP_SHADOW:
    case IE_STYLE_INNER_SHADOW:
        t.blend = IE_BLEND_MULTIPLY;
        t.distance = 8;
        t.size = 10;
        break;
    case IE_STYLE_OUTER_GLOW:
    case IE_STYLE_INNER_GLOW:
        t.blend = IE_BLEND_SCREEN;
        t.size = 16;
        t.rgb[0] = 255;
        t.rgb[1] = 236;
        t.rgb[2] = 160;
        break;
    case IE_STYLE_OVERLAY:
        t.opacity = 1;
        t.rgb[0] = 220;
        t.rgb[1] = 50;
        t.rgb[2] = 47;
        break;
    case IE_STYLE_BEVEL:
        t.blend = IE_BLEND_SCREEN;
        t.shade_blend = IE_BLEND_MULTIPLY;
        t.shade_opacity = 0.75f;
        t.size = 8;
        t.distance = 30; /* height of the light */
        t.spread = 1;    /* depth */
        t.rgb[0] = t.rgb[1] = t.rgb[2] = 255;
        break;
    case IE_STYLE_STROKE:
        t.opacity = 1;
        t.size = 4;
        break;
    default: break;
    }
    return t;
}

static float within(float v, float lo, float hi) { return !(v >= lo) ? lo : v > hi ? hi : v; }

ie_style ie_style_clean(const ie_style *s) {
    ie_style c = *s;
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        ie_style_item *t = &c.item[k];
        t->on = t->on != 0;
        if ((unsigned)t->blend >= IE_BLEND_COUNT) t->blend = IE_BLEND_NORMAL;
        if ((unsigned)t->shade_blend >= IE_BLEND_COUNT) t->shade_blend = IE_BLEND_NORMAL;
        if ((unsigned)t->where > 2) t->where = 0;
        t->opacity = within(t->opacity, 0, 1);
        t->shade_opacity = within(t->shade_opacity, 0, 1);
        t->size = within(t->size, 0, IE_STYLE_MAX_SIZE);
        t->distance = within(t->distance, 0, k == IE_STYLE_BEVEL ? 90.0f : IE_STYLE_MAX_DISTANCE);
        t->angle = within(t->angle, -360, 360);
        t->spread = within(t->spread, 0, k == IE_STYLE_BEVEL ? 10.0f : 1.0f);
        t->soften = within(t->soften, 0, 32);
        t->rgb[3] = t->shade[3] = 0;
    }
    return c;
}

static bool shows(const ie_style *s, int k) {
    const ie_style_item *t = &s->item[k];
    if (!t->on) return false;
    if (k == IE_STYLE_STROKE || k == IE_STYLE_BEVEL) {
        if (!(t->size > 0)) return false;
        if (k == IE_STYLE_BEVEL) return t->opacity > 0 || t->shade_opacity > 0;
    }
    return t->opacity > 0;
}

bool ie_style_any(const ie_style *s) {
    for (int k = 0; k < IE_STYLE_COUNT; k++)
        if (shows(s, k)) return true;
    return false;
}

static float outer_width(const ie_style *s) {
    const ie_style_item *t = &s->item[IE_STYLE_STROKE];
    if (!shows(s, IE_STYLE_STROKE) || t->where == IE_STROKE_INSIDE) return 0;
    return t->where == IE_STROKE_CENTRE ? t->size / 2 : t->size;
}

int ie_style_reach(const ie_style *s) {
    int most = 0;
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        if (!shows(s, k) || k == IE_STYLE_OVERLAY) continue;
        const ie_style_item *t = &s->item[k];
        float r = t->size;
        if (k == IE_STYLE_DROP_SHADOW || k == IE_STYLE_INNER_SHADOW) r += t->distance;
        if (k == IE_STYLE_DROP_SHADOW || k == IE_STYLE_OUTER_GLOW) r += outer_width(s);
        if (k == IE_STYLE_BEVEL) r += t->soften + 1;
        const int n = (int)ceilf(r) + 3;
        if (n > most) most = n;
    }
    return most;
}

/* ---- distances ---- */

/* d[q] = min over p of (q - p)^2 + f[p], and at[q] the p that gives it, or -1.
 * v and z are room for n and n + 1. */
static void transform_line(const float *f, int n, float *d, int *at, int *v, float *z) {
    int k = -1;
    for (int q = 0; q < n; q++) {
        if (f[q] >= FAR_AWAY) continue;
        float x = -FAR_AWAY;
        while (k >= 0) {
            const int p = v[k];
            x = (float)(((double)f[q] - f[p] + (double)q * q - (double)p * p) / (2.0 * (q - p)));
            if (x > z[k]) break;
            k--;
        }
        if (k < 0) x = -FAR_AWAY;
        v[++k] = q;
        z[k] = x;
        z[k + 1] = FAR_AWAY;
    }
    if (k < 0) {
        for (int q = 0; q < n; q++) {
            d[q] = FAR_AWAY;
            at[q] = -1;
        }
        return;
    }
    for (int q = 0, j = 0; q < n; q++) {
        while (z[j + 1] < (float)q) j++;
        const int p = v[j];
        d[q] = (float)(q - p) * (float)(q - p) + f[p];
        at[q] = p;
    }
}

/* For each pixel of the window [m, W - m) x [m, H - m): how far outside the
 * shape it is, in pixels from the edge. Zero or less inside. With `invert` the
 * shape is what `a` leaves empty, which gives the depth within `a`. */
static bool edge_distance(const float *a, int W, int H, int m, bool invert, float *out) {
    const int w = W - 2 * m, h = H - 2 * m, n = W > H ? W : H;
    float *g = (float *)malloc((size_t)W * (size_t)H * sizeof *g);
    int *gy = (int *)malloc((size_t)W * (size_t)H * sizeof *gy);
    float *f = (float *)malloc((size_t)n * sizeof *f), *d = (float *)malloc((size_t)n * sizeof *d);
    float *z = (float *)malloc(((size_t)n + 1) * sizeof *z);
    int *at = (int *)malloc((size_t)n * sizeof *at), *v = (int *)malloc((size_t)n * sizeof *v);
    const bool ok = g && gy && f && d && z && at && v;
    for (int x = 0; ok && x < W; x++) {
        for (int y = 0; y < H; y++) {
            const float s = invert ? 1.0f - a[(size_t)y * W + x] : a[(size_t)y * W + x];
            f[y] = s > TINY ? (1.0f - s) * (1.0f - s) : FAR_AWAY;
        }
        transform_line(f, H, d, at, v, z);
        for (int y = 0; y < H; y++) {
            g[(size_t)y * W + x] = d[y];
            gy[(size_t)y * W + x] = at[y];
        }
    }
    for (int y = 0; ok && y < h; y++) {
        const size_t row = (size_t)(y + m) * W;
        transform_line(g + row, W, d, at, v, z);
        for (int x = 0; x < w; x++) {
            const int qx = at[x + m];
            float e = 1e9f;
            if (qx >= 0) {
                const int qy = gy[row + qx];
                const float dx = (float)(x + m - qx), dy = (float)(y + m - qy);
                const float s = a[(size_t)qy * W + qx];
                e = sqrtf(dx * dx + dy * dy) + 0.5f - (invert ? 1.0f - s : s);
            }
            out[(size_t)y * w + x] = e;
        }
    }
    free(g);
    free(gy);
    free(f);
    free(d);
    free(z);
    free(at);
    free(v);
    return ok;
}

/* ---- blur and growth ---- */

/* The average of 2r + 1 values along n of them, `step` apart. */
static void box_line(const float *in, float *out, int n, int step, int r) {
    const float k = 1.0f / (float)(2 * r + 1);
    double sum = (double)in[0] * r;
    for (int i = 0; i <= r; i++) sum += in[(i < n ? i : n - 1) * (size_t)step];
    for (int i = 0; i < n; i++) {
        out[i * (size_t)step] = (float)sum * k;
        const int add = i + r + 1 < n ? i + r + 1 : n - 1, drop = i - r > 0 ? i - r : 0;
        sum += in[add * (size_t)step];
        sum -= in[drop * (size_t)step];
    }
}

/* Spreads what is in `a` by at most `size` pixels each way. */
static bool blur(float *a, int W, int H, float size) {
    const int total = (int)lroundf(size);
    if (total < 1) return true;
    float *b = (float *)malloc((size_t)W * (size_t)H * sizeof *b);
    if (!b) return false;
    for (int pass = 0; pass < 3; pass++) {
        const int r = (total + 2 - pass) / 3;
        if (r < 1) continue;
        for (int y = 0; y < H; y++) box_line(a + (size_t)y * W, b + (size_t)y * W, W, 1, r);
        for (int x = 0; x < W; x++) box_line(b + x, a + x, H, W, r);
    }
    free(b);
    return true;
}

/* Widens the shape by r pixels. */
static bool grow(float *a, int W, int H, float r) {
    if (!(r > 0)) return true;
    float *e = (float *)malloc((size_t)W * (size_t)H * sizeof *e);
    if (!e || !edge_distance(a, W, H, 0, false, e)) {
        free(e);
        return false;
    }
    for (size_t i = 0; i < (size_t)W * (size_t)H; i++) {
        const float c = within(r - e[i] + 0.5f, 0, 1);
        if (c > a[i]) a[i] = c;
    }
    free(e);
    return true;
}

/* The shape moved by (dx, dy); `beyond` is what lies outside it. */
static void moved(const float *a, float *out, int W, int H, float dx, float dy, float beyond, bool invert) {
    const int ix = (int)floorf(dx), iy = (int)floorf(dy);
    const float fx = dx - (float)ix, fy = dy - (float)iy;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float v[4];
            for (int i = 0; i < 4; i++) {
                const int sx = x - ix - (i & 1), sy = y - iy - (i >> 1);
                v[i] = sx < 0 || sy < 0 || sx >= W || sy >= H ? beyond
                       : invert                               ? 1.0f - a[(size_t)sy * W + sx]
                                                              : a[(size_t)sy * W + sx];
            }
            const float top = v[0] + (v[1] - v[0]) * fx, low = v[2] + (v[3] - v[2]) * fx;
            out[(size_t)y * W + x] = top + (low - top) * fy;
        }
}

/* ---- the effects ---- */

typedef struct shape {
    const float *a;
    int W, H, m, w, h;
} shape;

static float *window_new(const shape *s) { return (float *)malloc((size_t)s->w * (size_t)s->h * sizeof(float)); }

static void take_window(const shape *s, const float *big, float *out) {
    for (int y = 0; y < s->h; y++)
        memcpy(out + (size_t)y * s->w, big + (size_t)(y + s->m) * s->W + s->m, (size_t)s->w * sizeof(float));
}

/* How solidly a pixel lies within the shape: the least of it and its eight
 * neighbours, so that soft edges do not count. */
static float deep(const shape *s, int x, int y) {
    const float *p = s->a + (size_t)(y + s->m) * s->W + x + s->m;
    float least = 1;
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            const float v = p[(ptrdiff_t)j * s->W + i];
            if (v < least) least = v;
        }
    return least;
}

/* A shadow or a glow. `inner` ones are made from what the shape leaves empty. */
static float *soft(const shape *s, const float *from, const ie_style_item *t, bool offset, bool inner) {
    const size_t big = (size_t)s->W * (size_t)s->H;
    float *a = (float *)malloc(big * sizeof *a), *out = window_new(s);
    const double rad = t->angle * (3.14159265358979323846 / 180.0);
    const float far = offset ? t->distance : 0;
    if (a && out) {
        moved(from, a, s->W, s->H, (float)(-cos(rad)) * far, (float)sin(rad) * far, inner ? 1.0f : 0.0f, inner);
        const float solid = t->size * t->spread;
        if (grow(a, s->W, s->H, solid) && blur(a, s->W, s->H, t->size - solid)) {
            take_window(s, a, out);
            free(a);
            return out;
        }
    }
    free(a);
    free(out);
    return NULL;
}

/* Under the layer, what it covers solidly is left out. */
static void knock_out(const shape *s, float *plane) {
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            if (plane[(size_t)y * s->w + x] > 0) plane[(size_t)y * s->w + x] *= 1.0f - deep(s, x, y);
}

static bool stroke(const shape *s, const ie_style_item *t, style_planes *out) {
    const float width = t->where == IE_STROKE_CENTRE ? t->size / 2 : t->size;
    for (int inside = 0; inside < 2; inside++) {
        if (t->where == (inside ? IE_STROKE_OUTSIDE : IE_STROKE_INSIDE)) continue;
        float *p = out->p[inside ? STYLE_STROKE_IN : STYLE_STROKE_OUT] = window_new(s);
        if (!p || !edge_distance(s->a, s->W, s->H, s->m, inside != 0, p)) return false;
        for (size_t i = 0; i < (size_t)s->w * (size_t)s->h; i++) p[i] = within(width - p[i] + 0.5f, 0, 1);
        if (!inside) knock_out(s, p);
    }
    return true;
}

static bool bevel(const shape *s, const ie_style_item *t, style_planes *out) {
    const size_t big = (size_t)s->W * (size_t)s->H, small = (size_t)s->w * (size_t)s->h;
    float *height = (float *)malloc(big * sizeof *height), *in = (float *)malloc(big * sizeof *in);
    float *away = (float *)malloc(big * sizeof *away);
    float *light = out->p[STYLE_LIGHT] = window_new(s), *dark = out->p[STYLE_DARK] = window_new(s);
    bool ok = height && in && away && light && dark;
    const int where = t->where;
    if (ok && where != IE_BEVEL_OUTER) ok = edge_distance(s->a, s->W, s->H, 0, true, in);
    if (ok && where != IE_BEVEL_INNER) ok = edge_distance(s->a, s->W, s->H, 0, false, away);
    if (ok) {
        const float run = where == IE_BEVEL_EMBOSS ? fmaxf(t->size / 2, 0.5f) : t->size;
        for (size_t i = 0; i < big; i++) { /* 0 at the bottom of the slope, 1 at its top */
            float v;
            if (where == IE_BEVEL_INNER)
                v = within(in[i] / run, 0, 1) * (s->a[i] > TINY ? 1.0f : 0.0f);
            else if (where == IE_BEVEL_OUTER)
                v = 1.0f - within(away[i] / run, 0, 1);
            else
                v = s->a[i] >= 0.5f ? 0.5f + 0.5f * within(in[i] / run, 0, 1)
                                    : 0.5f - 0.5f * within(away[i] / run, 0, 1);
            height[i] = v;
        }
        ok = blur(height, s->W, s->H, t->soften + 1);
    }
    if (ok) {
        const double az = t->angle * (3.14159265358979323846 / 180.0),
                     up = t->distance * (3.14159265358979323846 / 180.0);
        const float lx = (float)(cos(az) * cos(up)), ly = (float)(-sin(az) * cos(up)), lz = (float)sin(up);
        const float rise = t->size * t->spread / 2; /* per two pixels */
        for (int y = 0; y < s->h; y++)
            for (int x = 0; x < s->w; x++) {
                const float *p = height + (size_t)(y + s->m) * s->W + x + s->m;
                const float gx = (p[1] - p[-1]) * rise, gy = (p[s->W] - p[-s->W]) * rise;
                const float lit = (lz - gx * lx - gy * ly) / sqrtf(gx * gx + gy * gy + 1) - lz;
                const size_t i = (size_t)y * s->w + x;
                light[i] = within(lit / fmaxf(1 - lz, 0.05f), 0, 1);
                dark[i] = within(-lit / fmaxf(lz, 0.05f), 0, 1);
            }
        if (where != IE_BEVEL_INNER) {
            out->under = window_new(s);
            ok = out->under != NULL;
            for (size_t i = 0; ok && i < small; i++) out->under[i] = 1.0f - deep(s, (int)(i % s->w), (int)(i / s->w));
        }
    }
    free(height);
    free(in);
    free(away);
    return ok;
}

void style_planes_free(style_planes *p) {
    for (int i = 0; i < STYLE_PLANES; i++) free(p->p[i]);
    free(p->under);
    memset(p, 0, sizeof *p);
}

bool style_render(const ie_style *s, const float *alpha, int w, int h, int margin, style_planes *out) {
    const shape sh = { alpha, w + 2 * margin, h + 2 * margin, margin, w, h };
    memset(out, 0, sizeof *out);
    out->w = w;
    out->h = h;
    bool ok = true;
    /* Shadows and glows behind the layer are cast by its outline stroke too. */
    float *wide = NULL;
    const float *cast = alpha;
    if (outer_width(s) > 0 && (shows(s, IE_STYLE_DROP_SHADOW) || shows(s, IE_STYLE_OUTER_GLOW))) {
        const size_t big = (size_t)sh.W * (size_t)sh.H;
        wide = (float *)malloc(big * sizeof *wide);
        if (wide) memcpy(wide, alpha, big * sizeof *wide);
        ok = wide && grow(wide, sh.W, sh.H, outer_width(s));
        cast = wide;
    }
    static const struct {
        int kind, plane;
        bool offset, inner;
    } SOFT[] = { { IE_STYLE_DROP_SHADOW, STYLE_DROP, true, false },
                 { IE_STYLE_OUTER_GLOW, STYLE_GLOW, false, false },
                 { IE_STYLE_INNER_SHADOW, STYLE_SHADOW_IN, true, true },
                 { IE_STYLE_INNER_GLOW, STYLE_GLOW_IN, false, true } };
    for (int i = 0; ok && i < 4; i++) {
        if (!shows(s, SOFT[i].kind)) continue;
        float *p = out->p[SOFT[i].plane] = soft(&sh, SOFT[i].inner ? alpha : cast, &s->item[SOFT[i].kind],
                                                SOFT[i].offset, SOFT[i].inner);
        ok = p != NULL;
        if (ok && !SOFT[i].inner) knock_out(&sh, p);
    }
    free(wide);
    if (ok && shows(s, IE_STYLE_STROKE)) ok = stroke(&sh, &s->item[IE_STYLE_STROKE], out);
    if (ok && shows(s, IE_STYLE_BEVEL)) ok = bevel(&sh, &s->item[IE_STYLE_BEVEL], out);
    if (!ok) style_planes_free(out);
    return ok;
}
