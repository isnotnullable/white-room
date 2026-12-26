/* SPDX-License-Identifier: MIT */
/* Filters, each as a function that makes any rectangle of its result from a
 * source. Rectangles are independent of one another, so threads can share the
 * work, and positions count from the document, so their edges cannot be seen.
 *
 * Everything is computed in float on premultiplied pixels. Blurs and distortions
 * mix light and work on linear values. Sharpening, noise and medians are about
 * what the eye sees and work on the stored, sRGB-encoded numbers.
 *
 * Written from textbook definitions (Gonzalez and Woods, "Digital Image
 * Processing") and these papers: Keys 1981 (cubic convolution), Huang et al.
 * 1979 (running median), Tomasi and Manduchi 1998 (bilateral weights) and
 * Dammertz et al. 2010 (repeating them with growing gaps). */
#include "effects.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T  IE_TILE_SIZE
#define PI 3.14159265358979323846

/* ---- the list ---- */

#define CENTRE                                                                                                         \
    { "Centre, across", IE_PARAM_CENTRE, 0, 100, 50, "%.1f%%", NULL }, {                                               \
        "Centre, down", IE_PARAM_CENTRE, 0, 100, 50, "%.1f%%", NULL                                                    \
    }

static const ie_effect_info INFO[IE_EFFECT_COUNT] = {
    [IE_EFFECT_GAUSSIAN] = { "Gaussian blur",
                             IE_EFFECTS_BLUR,
                             "Softens everything evenly.",
                             { { "Radius", IE_PARAM_LOG, 0.1f, 250, 4, "%.1f px", NULL } } },
    [IE_EFFECT_BOX] = { "Box blur",
                        IE_EFFECTS_BLUR,
                        "Averages a square around each pixel.",
                        { { "Radius", IE_PARAM_WHOLE, 1, 250, 4, "%.0f px", NULL } } },
    [IE_EFFECT_MOTION] = { "Motion blur",
                           IE_EFFECTS_BLUR,
                           "Smears along a straight line, like a moving camera.",
                           { { "Length", IE_PARAM_LOG, 1, 500, 30, "%.0f px", NULL },
                             { "Direction", IE_PARAM_SLIDER, -90, 90, 0, "%.0f deg", NULL } } },
    [IE_EFFECT_SPIN] = { "Spin blur",
                         IE_EFFECTS_BLUR,
                         "Smears around a point.",
                         { { "Angle", IE_PARAM_LOG, 0.1f, 180, 10, "%.1f deg", NULL }, CENTRE } },
    [IE_EFFECT_ZOOM] = { "Zoom blur",
                         IE_EFFECTS_BLUR,
                         "Smears towards a point.",
                         { { "Strength", IE_PARAM_SLIDER, 1, 90, 20, "%.0f%%", NULL }, CENTRE } },
    [IE_EFFECT_LENS] = { "Lens blur",
                         IE_EFFECTS_BLUR,
                         "Turns points into discs, like a lens out of focus.",
                         { { "Radius", IE_PARAM_LOG, 0.5f, 100, 10, "%.1f px", NULL },
                           { "Highlights", IE_PARAM_SLIDER, 0, 100, 0, "%.0f%%", NULL } } },
    [IE_EFFECT_SURFACE] = { "Smooth surfaces",
                            IE_EFFECTS_BLUR,
                            "Evens out areas and keeps their edges.",
                            { { "Size", IE_PARAM_WHOLE, 1, 6, 3, "%.0f", NULL },
                              { "Edge limit", IE_PARAM_LOG, 1, 100, 12, "%.0f%%", NULL } } },
    [IE_EFFECT_SHARPEN] = { "Sharpen",
                            IE_EFFECTS_SHARPEN,
                            "Raises the contrast of edges.",
                            { { "Amount", IE_PARAM_LOG, 1, 500, 100, "%.0f%%", NULL },
                              { "Radius", IE_PARAM_LOG, 0.3f, 100, 1.5f, "%.1f px", NULL },
                              { "Leave alone below", IE_PARAM_SLIDER, 0, 25, 0, "%.1f%%", NULL } } },
    [IE_EFFECT_HIGH_PASS] = { "High pass",
                              IE_EFFECTS_SHARPEN,
                              "Keeps only fine detail, on grey. With the blend mode Overlay it sharpens what is below.",
                              { { "Radius", IE_PARAM_LOG, 0.3f, 250, 5, "%.1f px", NULL },
                                { "Without colour", IE_PARAM_CHECK, 0, 1, 0, NULL, NULL } } },
    [IE_EFFECT_ADD_NOISE] = { "Add noise",
                              IE_EFFECTS_NOISE,
                              "Adds random grain.",
                              { { "Amount", IE_PARAM_LOG, 0.5f, 100, 10, "%.1f%%", NULL },
                                { "Kind", IE_PARAM_CHOICE, 0, 1, 0, NULL, "Film-like\0Even\0" },
                                { "Without colour", IE_PARAM_CHECK, 0, 1, 0, NULL, NULL },
                                { "Pattern", IE_PARAM_WHOLE, 1, 999, 1, "%.0f", NULL } } },
    [IE_EFFECT_REDUCE_NOISE] = { "Reduce noise",
                                 IE_EFFECTS_NOISE,
                                 "Removes grain and keeps edges.",
                                 { { "Brightness", IE_PARAM_SLIDER, 0, 100, 30, "%.0f%%", NULL },
                                   { "Colour", IE_PARAM_SLIDER, 0, 100, 50, "%.0f%%", NULL } } },
    [IE_EFFECT_MEDIAN] = { "Remove specks",
                           IE_EFFECTS_NOISE,
                           "Replaces dust and scratches by what is around them.",
                           { { "Radius", IE_PARAM_WHOLE, 1, 16, 2, "%.0f px", NULL },
                             { "Leave alone below", IE_PARAM_SLIDER, 0, 50, 0, "%.1f%%", NULL } } },
    [IE_EFFECT_TWIRL] = { "Twirl",
                          IE_EFFECTS_DISTORT,
                          "Turns the middle more than the rim.",
                          { { "Angle", IE_PARAM_SLIDER, -720, 720, 120, "%.0f deg", NULL },
                            { "Size", IE_PARAM_SLIDER, 1, 200, 100, "%.0f%%", NULL },
                            CENTRE } },
    [IE_EFFECT_BULGE] = { "Bulge or pinch",
                          IE_EFFECTS_DISTORT,
                          "Swells the middle, or draws it together below zero.",
                          { { "Strength", IE_PARAM_SLIDER, -100, 100, 50, "%.0f%%", NULL },
                            { "Size", IE_PARAM_SLIDER, 1, 200, 100, "%.0f%%", NULL },
                            CENTRE } },
    [IE_EFFECT_RIPPLE] = { "Ripples",
                           IE_EFFECTS_DISTORT,
                           "Rings, as from a stone in water.",
                           { { "Height", IE_PARAM_LOG, 0.5f, 200, 10, "%.1f px", NULL },
                             { "Distance", IE_PARAM_LOG, 4, 1000, 60, "%.0f px", NULL },
                             { "Size", IE_PARAM_SLIDER, 1, 200, 100, "%.0f%%", NULL },
                             CENTRE } },
    [IE_EFFECT_WAVES] = { "Waves",
                          IE_EFFECTS_DISTORT,
                          "Bends straight lines into waves.",
                          { { "Height", IE_PARAM_LOG, 0.5f, 200, 10, "%.1f px", NULL },
                            { "Distance", IE_PARAM_LOG, 4, 2000, 120, "%.0f px", NULL },
                            { "Direction", IE_PARAM_SLIDER, -90, 90, 0, "%.0f deg", NULL },
                            { "Start", IE_PARAM_SLIDER, 0, 360, 0, "%.0f deg", NULL } } },
    [IE_EFFECT_POLAR] = { "Polar coordinates",
                          IE_EFFECTS_DISTORT,
                          "Bends the picture into a ring, or a ring back into a strip.",
                          { { "Turn", IE_PARAM_CHOICE, 0, 1, 0, NULL, "Strip into ring\0Ring into strip\0" } } },
    [IE_EFFECT_PIXELATE] = { "Pixelate",
                             IE_EFFECTS_DISTORT,
                             "Turns the picture into large squares.",
                             { { "Size", IE_PARAM_WHOLE, 2, 256, 12, "%.0f px", NULL } } },
};

const ie_effect_info *ie_effect_about(ie_effect_type t) { return (int)t >= 0 && t < IE_EFFECT_COUNT ? &INFO[t] : NULL; }

ie_effect ie_effect_default(ie_effect_type t) {
    ie_effect e;
    memset(&e, 0, sizeof e);
    e.type = ie_effect_about(t) ? (int32_t)t : 0;
    for (int i = 0; i < IE_EFFECT_PARAMS; i++) e.v[i] = INFO[e.type].param[i].start;
    return e;
}

ie_effect ie_effect_clean(const ie_effect *in) {
    ie_effect e = ie_effect_default((ie_effect_type)in->type);
    if (in->type != e.type) return e;
    for (int i = 0; i < IE_EFFECT_PARAMS; i++) {
        const ie_effect_param *p = &INFO[e.type].param[i];
        if (p->kind == IE_PARAM_NONE) {
            e.v[i] = 0;
            continue;
        }
        const float v = in->v[i];
        if (v != v) continue; /* NaN: the default */
        e.v[i] = v < p->min ? p->min : v > p->max ? p->max : v;
        if (p->kind == IE_PARAM_WHOLE || p->kind == IE_PARAM_CHECK || p->kind == IE_PARAM_CHOICE)
            e.v[i] = floorf(e.v[i] + 0.5f);
    }
    return e;
}

/* ---- reading the source ---- */

static int64_t at_edge(int64_t v, int64_t lo, int64_t hi, bool wrap) {
    if (v >= lo && v < hi) return v;
    return wrap ? lo + ie_floormod(v - lo, hi - lo) : v < lo ? lo : hi - 1;
}

static const uint8_t *tile_at(const fx_source *s, int64_t tx, int64_t ty) {
    tx -= s->tx0;
    ty -= s->ty0;
    const ie_tile *t = tx >= 0 && ty >= 0 && tx < s->nx && ty < s->ny ? s->tiles[ty * s->nx + tx] : NULL;
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

/* Part of a row of one tile, (ox, oy) counted from its corner. */
static void tile_span(const fx_source *s, bool plain, const uint8_t *t, int ox, int oy, int n, float *out) {
    const size_t at = (size_t)oy * T + (size_t)ox;
    if (s->mask) {
        for (int i = 0; i < n; i++, out += 4) {
            out[0] = out[1] = out[2] = t ? (float)t[at + (size_t)i] / 255.0f : 0.0f;
            out[3] = 1.0f;
        }
    } else if (t)
        ie_channel_load(fx_channel(s, plain), s->fmt, out, t + at * ie_format_bpp(s->fmt), (size_t)n);
    else
        memset(out, 0, (size_t)n * 4 * sizeof *out);
}

void fx_row(const fx_source *s, bool plain, int64_t x, int64_t y, int n, float *out) {
    y = at_edge(y, s->y0, s->y1, s->wrap);
    const int64_t ty = ie_floordiv(y, T);
    for (int i = 0; i < n;) {
        const int64_t p = x + i, q = at_edge(p, s->x0, s->x1, s->wrap);
        const int64_t tx = ie_floordiv(q, T);
        int64_t run = tx * T + T < s->x1 ? tx * T + T - q : s->x1 - q;
        if (run > n - i) run = n - i;
        if (!s->wrap && q != p) run = 1;
        tile_span(s, plain, tile_at(s, tx, ty), (int)(q - tx * T), (int)(y - ty * T), (int)run, out + (size_t)i * 4);
        i += (int)run;
        if (s->wrap || q == p) continue;
        const int64_t more = p < s->x0 ? s->x0 - p : (int64_t)n - i + 1; /* the edge pixel again and again */
        for (int64_t k = 1; k < more && i < n; k++, i++)
            memcpy(out + (size_t)i * 4, out + (size_t)(i - 1) * 4, 4 * sizeof *out);
    }
}

static float *pixels(int64_t w, int64_t h) { return (float *)malloc((size_t)w * (size_t)h * 4 * sizeof(float)); }

static float *patch(const fx_plan *p, int64_t x, int64_t y, int w, int h) {
    float *b = pixels(w, h);
    for (int r = 0; b && r < h; r++) fx_row(p->src, p->plain, x, y + r, w, b + (size_t)r * (size_t)w * 4);
    return b;
}

/* The same at 1/k of the size: pixel (x, y) is the mean of k * k pixels from
 * (x * k, y * k) on. */
static float *patch_small(const fx_plan *p, int64_t x, int64_t y, int w, int h, int k) {
    if (k == 1) return patch(p, x, y, w, h);
    float *b = pixels(w, h), *line = pixels((int64_t)w * k, 1);
    if (!b || !line) {
        free(b);
        free(line);
        return NULL;
    }
    memset(b, 0, (size_t)w * (size_t)h * 4 * sizeof *b);
    const float scale = 1.0f / (float)(k * k);
    for (int r = 0; r < h * k; r++) {
        float *o = b + (size_t)(r / k) * (size_t)w * 4;
        fx_row(p->src, p->plain, x * k, y * k + r, w * k, line);
        const float *in = line;
        for (int c = 0; c < w; c++, o += 4) {
            float s[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < k; i++, in += 4)
                for (int q = 0; q < 4; q++) s[q] += in[q];
            for (int q = 0; q < 4; q++) o[q] += s[q] * scale;
        }
    }
    free(line);
    return b;
}

static void cubic_weights(float t, float w[4]) { /* Keys, a = -0.5 */
    const float t2 = t * t, t3 = t2 * t;
    w[0] = -0.5f * t3 + t2 - 0.5f * t;
    w[1] = 1.5f * t3 - 2.5f * t2 + 1.0f;
    w[2] = -1.5f * t3 + 2.0f * t2 + 0.5f * t;
    w[3] = 0.5f * t3 - 0.5f * t2;
}

static void tidy(float *o) { /* cubic weights can overshoot */
    if (o[3] < 0) o[3] = 0;
    for (int c = 0; c < 3; c++)
        if (o[c] < 0) o[c] = 0;
}

/* Bring a reduced picture back to full size. Its pixel (0, 0) is (gx, gy). */
static bool enlarge(const float *in, int64_t gx, int64_t gy, int gw, int k, int64_t x, int64_t y, int w, int h,
                    float *out) {
    if (k == 1) {
        for (int r = 0; r < h; r++)
            memcpy(out + (size_t)r * (size_t)w * 4, in + ((size_t)(y + r - gy) * (size_t)gw + (size_t)(x - gx)) * 4,
                   (size_t)w * 4 * sizeof *out);
        return true;
    }
    float *lines = pixels(w, 4);
    if (!lines) return false;
    int64_t have[4] = { -1, -1, -1, -1 };
    for (int r = 0; r < h; r++) {
        const double v = ((double)(y + r) + 0.5) / k - 0.5;
        const int64_t v0 = (int64_t)floor(v);
        float wy[4];
        cubic_weights((float)(v - (double)v0), wy);
        const float *row[4];
        for (int i = 0; i < 4; i++) {
            const int64_t g = v0 - 1 + i - gy;
            const int slot = (int)(g & 3);
            float *l = lines + (size_t)slot * (size_t)w * 4;
            row[i] = l;
            if (have[slot] == g) continue;
            have[slot] = g;
            const float *from = in + (size_t)g * (size_t)gw * 4;
            for (int c = 0; c < w; c++) {
                const double u = ((double)(x + c) + 0.5) / k - 0.5;
                const int64_t u0 = (int64_t)floor(u);
                float wx[4];
                cubic_weights((float)(u - (double)u0), wx);
                const float *f = from + (u0 - 1 - gx) * 4;
                for (int q = 0; q < 4; q++)
                    l[(size_t)c * 4 + (size_t)q] = f[q] * wx[0] + f[4 + q] * wx[1] + f[8 + q] * wx[2] +
                                                   f[12 + q] * wx[3];
            }
        }
        float *o = out + (size_t)r * (size_t)w * 4;
        for (size_t i = 0; i < (size_t)w * 4; i++)
            o[i] = row[0][i] * wy[0] + row[1][i] * wy[1] + row[2][i] * wy[2] + row[3][i] * wy[3];
        for (int c = 0; c < w; c++) tidy(o + c * 4);
    }
    free(lines);
    return true;
}

/* The reduced pixels that enlarge needs. */
typedef struct grid {
    int64_t x, y;
    int w, h;
} grid;
static grid grid_for(int64_t x, int64_t y, int w, int h, int k) {
    if (k == 1) return (grid){ x, y, w, h };
    grid g = { ie_floordiv(x, k) - 2, ie_floordiv(y, k) - 2, 0, 0 };
    g.w = (int)(ie_floordiv(x + w - 1, k) + 3 - g.x);
    g.h = (int)(ie_floordiv(y + h - 1, k) + 3 - g.y);
    return g;
}

/* ---- blurs ---- */

/* Wide blurs run on a reduced picture, where nothing is lost that the blur
 * would not remove anyway. */
static bool gaussian(const fx_plan *p, double sigma, int64_t x, int64_t y, int w, int h, float *out) {
    int k = 1;
    while (sigma / k >= 8) k *= 2;
    const double s = sqrt(sigma * sigma / ((double)k * k) -
                          (1 - 1.0 / ((double)k * k)) / 12); /* reducing blurs a little, too */
    const int r = (int)ceil(3.3 * s);
    float kern[64];
    double sum = 0;
    for (int i = -r; i <= r; i++) sum += exp(-i * i / (2 * s * s));
    for (int i = 0; i <= r; i++) kern[i] = (float)(exp(-i * i / (2 * s * s)) / sum);
    const grid g = grid_for(x, y, w, h, k);
    const int pw = g.w + 2 * r, ph = g.h + 2 * r;
    float *in = patch_small(p, g.x - r, g.y - r, pw, ph, k), *mid = pixels(g.w, ph),
          *done = k == 1 ? out : pixels(g.w, g.h);
    bool ok = in && mid && done;
    const size_t line = (size_t)g.w * 4;
    for (int v = 0; ok && v < ph; v++) {
        const float *f = in + ((size_t)v * (size_t)pw + (size_t)r) * 4;
        float *o = mid + (size_t)v * line;
        for (size_t i = 0; i < line; i++) o[i] = f[i] * kern[0];
        for (int q = 1; q <= r; q++) {
            const float *a = f - q * 4, *b = f + q * 4;
            for (size_t i = 0; i < line; i++) o[i] += (a[i] + b[i]) * kern[q];
        }
    }
    for (int v = 0; ok && v < g.h; v++) {
        const float *f = mid + (size_t)(v + r) * line;
        float *o = done + (size_t)v * line;
        for (size_t i = 0; i < line; i++) o[i] = f[i] * kern[0];
        for (int q = 1; q <= r; q++) {
            const float *a = f - (size_t)q * line, *b = f + (size_t)q * line;
            for (size_t i = 0; i < line; i++) o[i] += (a[i] + b[i]) * kern[q];
        }
    }
    if (ok && k > 1) ok = enlarge(done, g.x, g.y, g.w, k, x, y, w, h, out);
    free(in);
    free(mid);
    if (done != out) free(done);
    return ok;
}

static bool box(const fx_plan *p, int r, int64_t x, int64_t y, int w, int h, float *out) {
    const int pw = w + 2 * r;
    const size_t line = (size_t)w * 4;
    const double k = 1.0 / (2 * r + 1);
    float *row = pixels(pw, 1), *mid = pixels(w, h + 2 * r);
    double *sum = (double *)calloc(line, sizeof *sum);
    const bool ok = row && mid && sum;
    for (int v = 0; ok && v < h + 2 * r; v++) {
        float *o = mid + (size_t)v * line;
        double s[4] = { 0, 0, 0, 0 };
        fx_row(p->src, p->plain, x - r, y - r + v, pw, row);
        for (int i = 0; i < 2 * r; i++)
            for (int q = 0; q < 4; q++) s[q] += row[i * 4 + q];
        for (int i = 0; i < w; i++)
            for (int q = 0; q < 4; q++) {
                s[q] += row[(i + 2 * r) * 4 + q];
                o[i * 4 + q] = (float)(s[q] * k);
                s[q] -= row[i * 4 + q];
            }
    }
    for (int v = 0; ok && v < h + 2 * r; v++) {
        const float *f = mid + (size_t)v * line;
        for (size_t i = 0; i < line; i++) sum[i] += f[i];
        if (v < 2 * r) continue;
        float *o = out + (size_t)(v - 2 * r) * line;
        const float *old = mid + (size_t)(v - 2 * r) * line;
        for (size_t i = 0; i < line; i++) {
            o[i] = (float)(sum[i] * k);
            sum[i] -= old[i];
        }
    }
    free(row);
    free(mid);
    free(sum);
    return ok;
}

/* The sum of line[0..n) from position a to b, where pixel i covers i to i + 1.
 * pre[i] holds the sum of the first i. */
static void between(const double *pre, int n, double a, double b, double out[4]) {
    double lo[4] = { 0, 0, 0, 0 };
    for (int side = 0; side < 2; side++) {
        double v = side ? b : a;
        v = v > 0 ? (v < n ? v : n) : 0;
        int i = (int)v;
        if (i >= n) i = n - 1;
        const double t = v - i;
        for (int q = 0; q < 4; q++) {
            const double s = pre[i * 4 + q] + (pre[(i + 1) * 4 + q] - pre[i * 4 + q]) * t;
            if (side)
                out[q] = s - lo[q];
            else
                lo[q] = s;
        }
    }
}

static void sums(const float *line, int n, double *pre) {
    for (int q = 0; q < 4; q++) pre[q] = 0;
    for (int i = 0; i < n * 4; i++) pre[i + 4] = pre[i] + line[i];
}

static void cubic_line(const float *a, ptrdiff_t step, float t, float *o) { /* between a and a + step */
    float w[4];
    cubic_weights(t, w);
    for (int q = 0; q < 4; q++) o[q] = a[q - step] * w[0] + a[q] * w[1] + a[q + step] * w[2] + a[q + 2 * step] * w[3];
}

/* Slide a window along slanted lines v = j + slope * u, where u is the axis
 * closer to the direction. The time does not depend on the length. */
static bool motion(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const double a = p->e.v[1] * PI / 180, c = cos(a), s = -sin(a); /* counted anticlockwise */
    const bool steep = fabs(s) > fabs(c);
    const double slope = steep ? c / s : s / c;
    const double half = fmax(p->e.v[0] * (steep ? fabs(s) : fabs(c)), 1) / 2;
    const int pad = (int)ceil(half) + 1;
    const int64_t u0 = (steep ? y : x) - pad, v0 = steep ? x : y;
    const int nu = steep ? h : w, nv = steep ? w : h, len = nu + 2 * pad;
    /* Lines that pass through the rectangle, and the rows that they cross. */
    const double e0 = slope * (double)(u0 + pad), e1 = slope * (double)(u0 + pad + nu - 1);
    const double f0 = slope * (double)u0, f1 = slope * (double)(u0 + len - 1);
    const int64_t j0 = (int64_t)floor((double)v0 - fmax(e0, e1)) - 1,
                  j1 = (int64_t)floor((double)(v0 + nv - 1) - fmin(e0, e1)) + 3;
    const int64_t r0 = (int64_t)floor((double)j0 + fmin(f0, f1)) - 1,
                  r1 = (int64_t)floor((double)j1 + fmax(f0, f1)) + 3;
    const int nj = (int)(j1 - j0), nr = (int)(r1 - r0);
    float *in = steep ? patch(p, r0, u0, nr, len) : patch(p, u0, r0, len, nr);
    float *line = pixels(len, 1), *mid = pixels(nu, nj);
    double *pre = (double *)malloc((size_t)(len + 1) * 4 * sizeof *pre);
    const bool ok = in && line && mid && pre;
    const ptrdiff_t su = steep ? (ptrdiff_t)nr * 4 : 4, sv = steep ? 4 : (ptrdiff_t)len * 4;
    for (int j = 0; ok && j < nj; j++) {
        for (int u = 0; u < len; u++) {
            const double v = (double)(j0 + j) + slope * (double)(u0 + u) - (double)r0;
            const int i = (int)v;
            cubic_line(in + u * su + i * sv, sv, (float)(v - i), line + u * 4);
        }
        sums(line, len, pre);
        for (int u = 0; u < nu; u++) {
            double r[4];
            const double m = u + pad + 0.5;
            between(pre, len, m - half, m + half, r);
            for (int q = 0; q < 4; q++)
                mid[((size_t)j * (size_t)nu + (size_t)u) * 4 + (size_t)q] = (float)(r[q] / (2 * half));
        }
    }
    for (int r = 0; ok && r < h; r++)
        for (int q = 0; q < w; q++) {
            const int u = steep ? r : q, v = steep ? q : r;
            const double j = (double)(v0 + v) - slope * (double)(u0 + pad + u) - (double)j0;
            const int i = (int)j;
            float *o = out + ((size_t)r * (size_t)w + (size_t)q) * 4;
            cubic_line(mid + ((size_t)i * (size_t)nu + (size_t)u) * 4, (ptrdiff_t)nu * 4, (float)(j - i), o);
            tidy(o);
        }
    free(in);
    free(line);
    free(mid);
    free(pre);
    return ok;
}

static double brightness(const float *c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

static bool lens(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    int k = 1;
    while (p->e.v[0] / (float)k > 24) k *= 2;
    const double R = (double)p->e.v[0] / k;
    const float boost = p->e.v[1] / 100 * 8;
    const int r = (int)ceil(R + 0.5);
    const grid g = grid_for(x, y, w, h, k);
    const int pw = g.w + 2 * r, ph = g.h + 2 * r;
    float *in = patch_small(p, g.x - r, g.y - r, pw, ph, k), *done = k == 1 ? out : pixels(g.w, g.h);
    double *pre = (double *)malloc((size_t)(pw + 1) * 4 * sizeof *pre),
           *acc = (double *)calloc((size_t)g.w * (size_t)g.h * 4, sizeof *acc);
    bool ok = in && done && pre && acc;
    /* How wide the disc is in each row: the mean over the row's height. */
    double half[64], area = 0;
    for (int i = 0; i <= r; i++) {
        half[i] = 0;
        for (int q = 0; q < 16; q++) {
            const double v = i + (q + 0.5) / 16 - 0.5;
            if (fabs(v) < R) half[i] += sqrt(R * R - v * v) / 16;
        }
        area += (i ? 2 : 1) * 2 * half[i];
    }
    for (int v = 0; ok && v < ph; v++) {
        float *f = in + (size_t)v * (size_t)pw * 4;
        for (int i = 0; boost > 0 && i < pw; i++) {
            const float a = f[i * 4 + 3], b = a > 0 ? (float)brightness(f + i * 4) / a : 0;
            const float t = b > 0.6f ? (b < 1 ? (b - 0.6f) / 0.4f : 1) : 0, m = 1 + boost * t * t;
            for (int q = 0; q < 3; q++) f[i * 4 + q] *= m;
        }
        sums(f, pw, pre);
        for (int d = -r; d <= r; d++) {
            const int o = v - r + d;
            const double t = half[abs(d)];
            if (o < 0 || o >= g.h || t <= 0) continue;
            /* The row's ends lie at the same fractions of a pixel everywhere. */
            const double lo = r + 0.5 - t, hi = r + 0.5 + t;
            const int li = (int)lo, hi_i = (int)hi;
            const double lt = lo - li, ht = hi - hi_i;
            const double *L = pre + li * 4, *H = pre + hi_i * 4;
            double *to = acc + (size_t)o * (size_t)g.w * 4;
            for (int i = 0; i < g.w * 4; i++) to[i] += H[i] + (H[i + 4] - H[i]) * ht - L[i] - (L[i + 4] - L[i]) * lt;
        }
    }
    for (size_t i = 0; ok && i < (size_t)g.w * (size_t)g.h * 4; i++) done[i] = (float)(acc[i] / area);
    if (ok && k > 1) ok = enlarge(done, g.x, g.y, g.w, k, x, y, w, h, out);
    free(in);
    free(pre);
    free(acc);
    if (done != out) free(done);
    return ok;
}

/* ---- reading anywhere ---- */

/* The tiles read last, ready to use. */
#define SLOTS 8
typedef struct sampler {
    const fx_plan *p;
    struct {
        int64_t tx, ty;
        bool used;
        float *px;
    } slot[SLOTS * SLOTS];
    bool failed;
} sampler;

static sampler *sampler_new(const fx_plan *p) {
    sampler *s = (sampler *)calloc(1, sizeof *s);
    if (s) s->p = p;
    return s;
}
static void sampler_free(sampler *s) {
    for (int i = 0; s && i < SLOTS * SLOTS; i++) free(s->slot[i].px);
    free(s);
}

static const float ZERO[4] = { 0, 0, 0, 0 };
static const float *decoded(sampler *s, int64_t tx, int64_t ty) {
    const int i = (int)(ty & (SLOTS - 1)) * SLOTS + (int)(tx & (SLOTS - 1));
    if (s->slot[i].used && s->slot[i].tx == tx && s->slot[i].ty == ty) return s->slot[i].px;
    if (!s->slot[i].px && !(s->slot[i].px = pixels(T, T))) {
        s->failed = true;
        return NULL;
    }
    s->slot[i].used = true;
    s->slot[i].tx = tx;
    s->slot[i].ty = ty;
    const uint8_t *t = tile_at(s->p->src, tx, ty);
    for (int y = 0; y < T; y++) tile_span(s->p->src, s->p->plain, t, 0, y, T, s->slot[i].px + (size_t)y * T * 4);
    return s->slot[i].px;
}
static const float *pixel(sampler *s, int64_t x, int64_t y) {
    const fx_source *f = s->p->src;
    x = at_edge(x, f->x0, f->x1, f->wrap);
    y = at_edge(y, f->y0, f->y1, f->wrap);
    const int64_t tx = ie_floordiv(x, T), ty = ie_floordiv(y, T);
    const float *t = decoded(s, tx, ty);
    return t ? t + ((y - ty * T) * T + (x - tx * T)) * 4 : ZERO;
}

/* At a point, where pixel (0, 0) has its middle at (0.5, 0.5). */
static void sample(sampler *s, double x, double y, bool sharp, float *o) {
    const fx_source *f = s->p->src;
    /* Far outside, only the edge counts. */
    if (!f->wrap) {
        x = fmin(fmax(x, (double)f->x0 - 4), (double)f->x1 + 4);
        y = fmin(fmax(y, (double)f->y0 - 4), (double)f->y1 + 4);
    }
    x -= 0.5;
    y -= 0.5;
    const int64_t x0 = (int64_t)floor(x), y0 = (int64_t)floor(y);
    const float tx = (float)(x - (double)x0), ty = (float)(y - (double)y0);
    float wx[4] = { 0, 1 - tx, tx, 0 }, wy[4] = { 0, 1 - ty, ty, 0 };
    int lo = 1, hi = 2;
    if (sharp) {
        cubic_weights(tx, wx);
        cubic_weights(ty, wy);
        lo = 0;
        hi = 3;
    }
    o[0] = o[1] = o[2] = o[3] = 0;
    const int64_t ox = x0 - 1, oy = y0 - 1, t0 = ie_floordiv(ox, T), t1 = ie_floordiv(oy, T);
    const bool inside = ox >= f->x0 && oy >= f->y0 && ox + 4 <= f->x1 && oy + 4 <= f->y1 && ox - t0 * T <= T - 4 &&
                        oy - t1 * T <= T - 4;
    const float *t = inside ? decoded(s, t0, t1) : NULL;
    for (int r = lo; r <= hi; r++) {
        float l[4] = { 0, 0, 0, 0 };
        const float *row = t ? t + ((oy - t1 * T + r) * T + (ox - t0 * T)) * 4 : NULL;
        for (int c = lo; c <= hi; c++) {
            const float *q = row ? row + c * 4 : pixel(s, ox + c, oy + r);
            for (int i = 0; i < 4; i++) l[i] += q[i] * wx[c];
        }
        for (int i = 0; i < 4; i++) o[i] += l[i] * wy[r];
    }
    if (sharp) tidy(o);
}

/* ---- blurs about a centre ----
 * Around a point, a turn is a move along one axis and a zoom along the other,
 * so both are a window that slides along a line of a polar picture. */
static bool radial(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const bool spin = p->e.type == IE_EFFECT_SPIN;
    const double cx = p->ax0 + (p->ax1 - p->ax0) * p->e.v[1] / 100, cy = p->ay0 + (p->ay1 - p->ay0) * p->e.v[2] / 100;
    const double X0 = (double)x - cx, Y0 = (double)y - cy, X1 = X0 + w, Y1 = Y0 + h;
    const double nx = X0 > 0 ? X0 : X1 < 0 ? -X1 : 0, ny = Y0 > 0 ? Y0 : Y1 < 0 ? -Y1 : 0;
    const double rmin = hypot(nx, ny), rmax = hypot(fmax(fabs(X0), fabs(X1)), fmax(fabs(Y0), fabs(Y1)));
    const double amount = spin ? p->e.v[0] * PI / 180 : p->e.v[0] / 100;
    /* Along the smear, 400 steps are enough. Steps are halves of a turn and
     * doubles of a pixel, so that neighbouring rectangles use the same ones. */
    const double da = 2 * PI / exp2(ceil(log2(2 * PI * rmax / (spin ? fmax(1, amount * rmax / 400) : 1))));
    const double dr = spin ? 1 : exp2(floor(log2(fmax(1, amount * rmin / 400))));
    double mid_a = atan2((Y0 + Y1) / 2, (X0 + X1) / 2), a0 = 0, a1 = 0;
    const bool around = rmin < 2;
    if (around) {
        a0 = -PI;
        a1 = PI;
    } else
        for (int i = 0; i < 4; i++) {
            double a = atan2(i & 2 ? Y1 : Y0, i & 1 ? X1 : X0) - mid_a;
            a -= 2 * PI * rint(a / (2 * PI));
            a0 = fmin(a0, a);
            a1 = fmax(a1, a);
        }
    if (around) mid_a = 0;
    const double pad = spin ? amount / 2 : 0, r_from = spin ? rmin : rmin * (1 - amount);
    /* Steps count from fixed places, for any rectangle. */
    const int64_t i0 = (int64_t)floor((mid_a + a0 - pad) / da) - 2, i1 = (int64_t)ceil((mid_a + a1 + pad) / da) + 3;
    const int64_t r0 = (int64_t)fmax(floor(r_from / dr) - 2, 0), r1 = (int64_t)ceil(rmax / dr) + 3;
    const int na = (int)(i1 - i0), nr = (int)(r1 - r0), most = na > nr ? na : nr;
    float *polar = pixels(na, nr), *line = pixels(most, 1);
    double *pre = (double *)malloc((size_t)(most + 1) * 4 * sizeof *pre);
    double *turn = (double *)malloc((size_t)na * 2 * sizeof *turn);
    sampler *s = sampler_new(p);
    bool ok = polar && line && pre && turn && s;
    for (int i = 0; ok && i < na; i++) {
        turn[i * 2] = cos((double)(i0 + i) * da);
        turn[i * 2 + 1] = sin((double)(i0 + i) * da);
    }
    for (int r = 0; ok && r < nr; r++) {
        const double d = (double)(r0 + r) * dr;
        for (int i = 0; i < na; i++)
            sample(s, cx + d * turn[i * 2], cy + d * turn[i * 2 + 1], true,
                   polar + ((size_t)r * (size_t)na + (size_t)i) * 4);
    }
    ok = ok && !s->failed;
    if (spin)
        for (int r = 0; ok && r < nr; r++) {
            float *l = polar + (size_t)r * (size_t)na * 4;
            const double half = fmax(amount / da, 1) / 2;
            sums(l, na, pre);
            for (int i = 0; i < na; i++) {
                double v[4];
                const double lo = fmax(i + 0.5 - half, 0), hi = fmin(i + 0.5 + half, na);
                between(pre, na, lo, hi, v);
                for (int q = 0; q < 4; q++) l[i * 4 + q] = (float)(v[q] / (hi - lo));
            }
        }
    else
        for (int i = 0; ok && i < na; i++) {
            for (int r = 0; r < nr; r++)
                memcpy(line + r * 4, polar + ((size_t)r * (size_t)na + (size_t)i) * 4, 4 * sizeof *line);
            sums(line, nr, pre);
            for (int r = 0; r < nr; r++) {
                const double at = (double)(r0 + r);
                double v[4], lo = fmax(at * (1 - amount) - (double)r0 + 0.5, 0), hi = r + 0.5;
                if (hi - lo < 1) {
                    lo -= 0.5 - (hi - lo) / 2;
                    hi = lo + 1;
                } /* no less than a pixel */
                lo = fmax(lo, 0);
                hi = fmin(hi, nr);
                between(pre, nr, lo, hi, v);
                for (int q = 0; q < 4; q++)
                    polar[((size_t)r * (size_t)na + (size_t)i) * 4 + (size_t)q] = (float)(v[q] / (hi - lo));
            }
        }
    for (int v = 0; ok && v < h; v++)
        for (int u = 0; u < w; u++) {
            const double dx = X0 + u + 0.5, dy = Y0 + v + 0.5;
            double a = atan2(dy, dx) - mid_a;
            a -= 2 * PI * rint(a / (2 * PI));
            const double ia = (mid_a + a) / da - (double)i0, ir = hypot(dx, dy) / dr - (double)r0;
            const int ai = (int)ia, ri = (int)ir;
            const float *f = polar + ((size_t)ri * (size_t)na + (size_t)ai) * 4;
            float *o = out + ((size_t)v * (size_t)w + (size_t)u) * 4;
            const ptrdiff_t row = (ptrdiff_t)na * 4;
            float wx[4], wy[4], ta = (float)(ia - ai), tr = (float)(ir - ri);
            cubic_weights(ta, wx);
            cubic_weights(tr, wy);
            for (int q = 0; q < 4; q++) {
                float sum = 0;
                for (int j = 0; j < 4; j++) {
                    const float *l = f + (ri + j < 1 ? 0 : j - 1) * row + q; /* nothing lies below radius 0 */
                    sum += (l[-4] * wx[0] + l[0] * wx[1] + l[4] * wx[2] + l[8] * wx[3]) * wy[j];
                }
                o[q] = sum;
            }
            tidy(o);
        }
    free(polar);
    free(line);
    free(pre);
    free(turn);
    sampler_free(s);
    return ok;
}

/* ---- distortions ---- */

typedef struct mapping {
    const fx_plan *p;
    double cx, cy, radius, w, h; /* the area's centre, a size in pixels, and the area's own size */
    double ux, uy, vx, vy;       /* waves: turns per pixel, and the way they push */
} mapping;

/* Where the pixel at (x, y) comes from. */
static void map_back(const mapping *m, double x, double y, double *ox, double *oy) {
    const ie_effect *e = &m->p->e;
    *ox = x;
    *oy = y;
    if (e->type == IE_EFFECT_WAVES) {
        const double s = e->v[0] *
                         sin(2 * PI * ((x - m->p->ax0) * m->ux + (y - m->p->ay0) * m->uy) + e->v[3] * PI / 180);
        *ox += m->vx * s;
        *oy += m->vy * s;
        return;
    }
    if (e->type == IE_EFFECT_POLAR && e->v[0] > 0) { /* the strip: angle to the right, distance down */
        const double a = (x - m->p->ax0) / m->w * 2 * PI, r = (y - m->p->ay0) / m->h;
        *ox = m->cx + sin(a) * r * m->w / 2;
        *oy = m->cy - cos(a) * r * m->h / 2;
        return;
    }
    double dx = x - m->cx, dy = y - m->cy;
    if (e->type == IE_EFFECT_POLAR) {
        const double qx = dx / (m->w / 2), qy = dy / (m->h / 2);
        double a = atan2(qx, -qy) / (2 * PI);
        if (a < 0) a += 1;
        *ox = m->p->ax0 + a * m->w;
        *oy = m->p->ay0 + hypot(qx, qy) * m->h;
        return;
    }
    if (m->p->tileable) {
        dx -= rint(dx / m->w) * m->w;
        dy -= rint(dy / m->h) * m->h;
    } /* the nearest repeat */
    const double r = hypot(dx, dy), t = r / m->radius;
    if (t >= 1 || r < 1e-9) return;
    double nx = dx, ny = dy;
    if (e->type == IE_EFFECT_TWIRL) {
        const double a = -e->v[0] * PI / 180 * (1 - t) * (1 - t), c = cos(a), s = sin(a);
        nx = dx * c - dy * s;
        ny = dx * s + dy * c;
    } else if (e->type == IE_EFFECT_BULGE) {
        /* In the middle up to 4 times as large, or half as large. Between
         * there and the rim nothing folds over. */
        const double q = e->v[0] / 100, u = 1 - t * t, k = 1 - (q > 0 ? 0.75 : 1) * q * u * u;
        nx *= k;
        ny *= k;
    } else {
        const double k = (r + e->v[0] * (1 - t) * (1 - t) * sin(2 * PI * r / e->v[1])) / r;
        nx *= k;
        ny *= k;
    }
    *ox = x + nx - dx;
    *oy = y + ny - dy;
}

static bool distort(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    mapping m;
    memset(&m, 0, sizeof m);
    m.p = p;
    m.w = p->ax1 - p->ax0;
    m.h = p->ay1 - p->ay0;
    const ie_effect *e = &p->e;
    const int at = e->type == IE_EFFECT_RIPPLE ? 3 : 2;
    const bool centred = e->type == IE_EFFECT_TWIRL || e->type == IE_EFFECT_BULGE || e->type == IE_EFFECT_RIPPLE;
    m.cx = p->ax0 + m.w * (centred ? e->v[at] / 100 : 0.5);
    m.cy = p->ay0 + m.h * (centred ? e->v[at + 1] / 100 : 0.5);
    m.radius = fmin(m.w, m.h) / 2 * (centred ? e->v[at - 1] / 100 : 1);
    if (p->tileable) m.radius = fmin(m.radius, fmin(m.w, m.h) / 2); /* more would cut into the next repeat */
    if (e->type == IE_EFFECT_WAVES) {
        const double a = e->v[2] * PI / 180;
        m.ux = cos(a) / e->v[1];
        m.uy = -sin(a) / e->v[1];
        if (p->tileable) { /* whole waves, so that the edges still join up */
            double nx = rint(m.ux * m.w), ny = rint(m.uy * m.h);
            if (nx == 0 && ny == 0) {
                if (fabs(m.ux) >= fabs(m.uy))
                    nx = 1;
                else
                    ny = 1;
            }
            m.ux = nx / m.w;
            m.uy = ny / m.h;
        }
        const double l = hypot(m.ux, m.uy);
        m.vx = -m.uy / l;
        m.vy = m.ux / l;
    }
    sampler *s = sampler_new(p);
    if (!s) return false;
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++) {
            const double px = (double)(x + c) + 0.5, py = (double)(y + r) + 0.5;
            float *o = out + ((size_t)r * (size_t)w + (size_t)c) * 4;
            double u, v, u1, v1, u2, v2;
            map_back(&m, px, py, &u, &v);
            if (u == px && v == py) {
                memcpy(o, pixel(s, x + c, y + r), 4 * sizeof *o);
                continue;
            }
            /* Where the picture is squeezed, one point would skip over pixels. */
            map_back(&m, px + 0.5, py, &u1, &v1);
            map_back(&m, px, py + 0.5, &u2, &v2);
            const double squeeze = 2 * fmax(hypot(u1 - u, v1 - v), hypot(u2 - u, v2 - v));
            const int n = squeeze > 1.25 ? (squeeze < 6 ? (int)ceil(squeeze) : 6) : 1;
            if (n == 1) {
                sample(s, u, v, true, o);
                continue;
            }
            float sum[4] = { 0, 0, 0, 0 };
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    float q[4];
                    map_back(&m, px + (i + 0.5) / n - 0.5, py + (j + 0.5) / n - 0.5, &u, &v);
                    sample(s, u, v, false, q);
                    for (int k = 0; k < 4; k++) sum[k] += q[k];
                }
            for (int k = 0; k < 4; k++) o[k] = sum[k] / (float)(n * n);
        }
    const bool ok = !s->failed;
    sampler_free(s);
    return ok;
}

/* The first pixel of square i along one side. On a picture whose edges join up
 * the squares are fitted to its size. */
typedef struct cells {
    int64_t from, size, len;
    int64_t n;
} cells;
static cells cells_make(const fx_plan *p, bool down) {
    cells c = { (int64_t)floor(down ? p->ay0 : p->ax0), (int64_t)p->e.v[0], 0, 0 };
    if (p->tileable) {
        c.len = down ? p->src->y1 - p->src->y0 : p->src->x1 - p->src->x0;
        c.n = (c.len + c.size / 2) / c.size;
        if (c.n < 1) c.n = 1;
    }
    return c;
}
static int64_t cell_start(const cells *c, int64_t i) {
    return c->from + (c->n ? ie_floordiv(i * c->len, c->n) : i * c->size);
}
static int64_t cell_at(const cells *c, int64_t v) {
    int64_t i = c->n ? ie_floordiv((v - c->from) * c->n, c->len) : ie_floordiv(v - c->from, c->size);
    while (cell_start(c, i + 1) <= v) i++;
    while (cell_start(c, i) > v) i--;
    return i;
}

static bool pixelate(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const fx_source *s = p->src;
    const cells cx = cells_make(p, false), cy = cells_make(p, true);
    const int64_t i0 = cell_at(&cx, x), i1 = cell_at(&cx, x + w - 1), j1 = cell_at(&cy, y + h - 1);
    const int64_t left = cell_start(&cx, i0), right = cell_start(&cx, i1 + 1);
    float *row = pixels(right - left, 1);
    double(*sum)[5] = (double(*)[5])malloc((size_t)(i1 - i0 + 1) * sizeof *sum);
    const bool ok = row && sum;
    for (int64_t j = cell_at(&cy, y); ok && j <= j1; j++) {
        const int64_t top = cell_start(&cy, j), bottom = cell_start(&cy, j + 1);
        memset(sum, 0, (size_t)(i1 - i0 + 1) * sizeof *sum);
        for (int64_t v = top; v < bottom; v++) {
            if (!s->wrap && (v < s->y0 || v >= s->y1)) continue;
            fx_row(s, p->plain, left, v, (int)(right - left), row);
            for (int64_t i = i0; i <= i1; i++) {
                const int64_t end = cell_start(&cx, i + 1);
                for (int64_t u = cell_start(&cx, i); u < end; u++) {
                    if (!s->wrap && (u < s->x0 || u >= s->x1)) continue;
                    for (int q = 0; q < 4; q++) sum[i - i0][q] += row[(u - left) * 4 + q];
                    sum[i - i0][4]++;
                }
            }
        }
        for (int64_t i = i0; i <= i1; i++) {
            const int64_t a = cell_start(&cx, i) > x ? cell_start(&cx, i) : x,
                          b = cell_start(&cx, i + 1) < x + w ? cell_start(&cx, i + 1) : x + w;
            for (int64_t v = top > y ? top : y; v < bottom && v < y + h; v++)
                for (int64_t u = a; u < b; u++)
                    for (int q = 0; q < 4; q++)
                        out[((v - y) * w + (u - x)) * 4 + q] = sum[i - i0][4] > 0
                                                                   ? (float)(sum[i - i0][q] / sum[i - i0][4])
                                                                   : 0;
        }
    }
    free(row);
    free(sum);
    return ok;
}

/* ---- detail ---- */

static bool detail(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const bool sharpen = p->e.type == IE_EFFECT_SHARPEN, grey = !sharpen && p->e.v[1] > 0;
    const float amount = p->e.v[0] / 100, limit = p->e.v[2] / 100;
    float *in = patch(p, x, y, w, h);
    if (!in || !gaussian(p, p->e.v[sharpen ? 1 : 0], x, y, w, h, out)) {
        free(in);
        return false;
    }
    const float most = p->src->fmt == IE_FMT_RGBA32F ? IE_F32_MOST : 1;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        float *o = out + i * 4, d[3];
        const float *c = in + i * 4, a = c[3], b = o[3];
        if (!(a > 0)) {
            memset(o, 0, 4 * sizeof *o);
            continue;
        }
        for (int q = 0; q < 3; q++) d[q] = b > 0 ? c[q] / a - o[q] / b : 0;
        if (grey) d[0] = d[1] = d[2] = (float)brightness(d);
        if (sharpen && limit > 0) { /* fades in above the limit, without a step */
            const float m = fmaxf(fabsf(d[0]), fmaxf(fabsf(d[1]), fabsf(d[2]))), k = m > limit ? (m - limit) / m : 0;
            for (int q = 0; q < 3; q++) d[q] *= k;
        }
        for (int q = 0; q < 3; q++) {
            const float v = sharpen ? c[q] / a + d[q] * amount : 0.5f + d[q];
            o[q] = (v > 0 ? (v < most ? v : most) : 0) * a;
        }
        o[3] = a;
    }
    free(in);
    return true;
}

/* ---- noise ---- */

static uint32_t mix(uint32_t h) { /* every input bit changes about half of the output */
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    return h ^ (h >> 16);
}

static bool add_noise(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const bool even = p->e.v[1] > 0, grey = p->e.v[2] > 0;
    const float amount = p->e.v[0] / 100;
    const uint32_t seed = mix((uint32_t)p->e.v[3] * 0x9e3779b9u);
    for (int r = 0; r < h; r++) {
        float *o = out + (size_t)r * (size_t)w * 4;
        fx_row(p->src, p->plain, x, y + r, w, o);
        const uint32_t hy = mix(seed ^ (uint32_t)(y + r));
        for (int c = 0; c < w; c++, o += 4) {
            float n[3];
            uint32_t v = mix(hy + (uint32_t)(x + c) * 0x9e3779b9u);
            for (int q = 0; q < (grey ? 1 : 3); q++) {
                const float a = ((float)(v >> 8) + 0.5f) / 16777216.0f;
                v = mix(v + 0x6d2b79f5u);
                if (even) {
                    n[q] = (a * 2 - 1);
                    continue;
                }
                const float b = (float)(v >> 8) / 16777216.0f; /* Box and Muller, 1958 */
                v = mix(v + 0x6d2b79f5u);
                n[q] = sqrtf(-2 * logf(a)) * cosf(b * (float)(2 * PI)) * 0.5f;
            }
            if (grey) n[1] = n[2] = n[0];
            for (int q = 0; q < 3; q++) {
                const float t = o[q] + n[q] * amount * o[3];
                o[q] = t > 0 ? (t < o[3] ? t : o[3]) : 0;
            }
        }
    }
    return true;
}

/* A smooth blur whose weights fall to zero where colours differ, repeated with
 * wider and wider gaps between the 5 x 5 pixels it reads. */
static float near_enough(float d2, float limit2) {
    float t = 1 - d2 / limit2;
    t = t > 0 ? t : 0;
    return t * t;
}

static bool keep_edges(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    static const float K[5] = { 1 / 16.0f, 4 / 16.0f, 6 / 16.0f, 4 / 16.0f, 1 / 16.0f };
    const bool noise = p->e.type == IE_EFFECT_REDUCE_NOISE;
    const int levels = noise ? 4 : (int)p->e.v[0];
    int pad = 2 * ((1 << levels) - 1), pw = w + 2 * pad, ph = h + 2 * pad;
    /* For noise, brightness and colour each have their own limit. */
    float ly = noise ? p->e.v[0] / 100 * 0.5f : p->e.v[1] / 100 * 1.5f, lc = noise ? p->e.v[1] / 100 * 0.7f : ly;
    float *a = patch(p, x - pad, y - pad, pw, ph), *b = pixels(pw, ph);
    if (!a || !b) {
        free(a);
        free(b);
        return false;
    }
    for (size_t i = 0; i < (size_t)pw * (size_t)ph; i++) { /* brightness, two colour differences, alpha */
        float *c = a + i * 4;
        const float l = 0.25f * c[0] + 0.5f * c[1] + 0.25f * c[2];
        c[0] -= l;
        c[1] = l;
        c[2] -= l;
    }
    int in = 0; /* the border that is no longer valid */
    for (int level = 0; level < levels; level++) {
        const int gap = 1 << level;
        const float ly2 = ly * ly + 1e-9f, lc2 = lc * lc + 1e-9f;
        in += 2 * gap;
        for (int r = in; r < ph - in; r++)
            for (int c = in; c < pw - in; c++) {
                const size_t at = ((size_t)r * (size_t)pw + (size_t)c) * 4;
                const float *m = a + at;
                float sy = 0, wy = 0, sc[2] = { 0, 0 }, wc = 0, sa = 0;
                for (int j = -2; j <= 2; j++) {
                    const float *n = m + ((ptrdiff_t)j * pw - 2) * gap * 4;
                    for (int i = 0; i < 5; i++, n += gap * 4) {
                        const float dy = n[1] - m[1], d0 = n[0] - m[0], d2 = n[2] - m[2], da = n[3] - m[3];
                        const float k = K[j + 2] * K[i];
                        const float dl = dy * dy + da * da, dc = (d0 * d0 + d2 * d2) * 2;
                        const float ky = k * (noise ? near_enough(dl, ly2) : near_enough(dl + dc, ly2));
                        const float kc = noise ? k * near_enough(dc + da * da + dl * 0.25f, lc2) : ky;
                        wy += ky;
                        sy += n[1] * ky;
                        sa += n[3] * ky;
                        wc += kc;
                        sc[0] += n[0] * kc;
                        sc[1] += n[2] * kc;
                    }
                }
                float *o = b + at;
                o[0] = sc[0] / wc;
                o[1] = sy / wy;
                o[2] = sc[1] / wc;
                o[3] = sa / wy;
            }
        float *t = a;
        a = b;
        b = t;
        if (noise) {
            ly *= 0.6f;
            lc *= 0.8f;
        } /* what is left of the noise is weaker each time */
    }
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++) {
            const float *f = a + ((size_t)(r + pad) * (size_t)pw + (size_t)(c + pad)) * 4;
            float *o = out + ((size_t)r * (size_t)w + (size_t)c) * 4;
            const float g = f[1] - (f[0] + f[2]) * 0.5f; /* undoes l = r/4 + g/2 + b/4 */
            o[0] = f[0] + f[1];
            o[1] = g;
            o[2] = f[2] + f[1];
            o[3] = f[3];
            for (int q = 0; q < 3; q++) o[q] = o[q] > 0 ? (o[q] < o[3] ? o[q] : o[3]) : 0;
        }
    free(a);
    free(b);
    return true;
}

/* Counts of 16-bit values in steps of 16. The sums give back the exact value
 * where a step holds one value only, as all steps do for 8-bit pixels. */
typedef struct histogram {
    uint32_t sum[4096];
    uint16_t n[4096], coarse[64];
} histogram;
static void count(histogram *h, uint16_t v, int by) {
    h->n[v >> 4] = (uint16_t)(h->n[v >> 4] + by);
    h->coarse[v >> 10] = (uint16_t)(h->coarse[v >> 10] + by);
    h->sum[v >> 4] += by > 0 ? (uint32_t)v : 0u - (uint32_t)v;
}
static float middle(const histogram *h, int half) {
    int i = 0, seen = 0;
    while (seen + h->coarse[i] <= half) seen += h->coarse[i++];
    i *= 64;
    while (seen + h->n[i] <= half) seen += h->n[i++];
    return (float)h->sum[i] / (float)h->n[i] / 65535.0f;
}

static bool median(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    const int r = (int)p->e.v[0], pw = w + 2 * r, ph = h + 2 * r, half = (2 * r + 1) * (2 * r + 1) / 2;
    const float limit = p->e.v[1] / 100;
    float *in = patch(p, x - r, y - r, pw, ph);
    uint16_t *v = (uint16_t *)malloc((size_t)pw * (size_t)ph * 4 * sizeof *v);
    histogram *hist = (histogram *)malloc(4 * sizeof *hist);
    const bool ok = in && v && hist;
    /* The histogram has steps, which spread out if something is brighter than white. */
    float peak = 1;
    for (size_t i = 0; ok && p->src->fmt == IE_FMT_RGBA32F && i < (size_t)pw * (size_t)ph * 4; i++)
        peak = fmaxf(peak, in[i]);
    for (size_t i = 0; ok && i < (size_t)pw * (size_t)ph * 4; i++) {
        const float u = in[i] / peak;
        v[i] = (uint16_t)((u > 0 ? (u < 1 ? u : 1) : 0) * 65535.0f + 0.5f);
    }
    for (int row = 0; ok && row < h; row++) {
        const uint16_t *top = v + (size_t)row * (size_t)pw * 4;
        memset(hist, 0, 4 * sizeof *hist);
        for (int j = 0; j <= 2 * r; j++)
            for (int i = 0; i < 2 * r; i++)
                for (int q = 0; q < 4; q++) count(&hist[q], top[(j * pw + i) * 4 + q], 1);
        for (int c = 0; c < w; c++) {
            const float *was = in + ((size_t)(row + r) * (size_t)pw + (size_t)(c + r)) * 4;
            float *o = out + ((size_t)row * (size_t)w + (size_t)c) * 4, off = 0;
            for (int j = 0; j <= 2 * r; j++)
                for (int q = 0; q < 4; q++) count(&hist[q], top[(j * pw + c + 2 * r) * 4 + q], 1);
            for (int q = 0; q < 4; q++) {
                o[q] = middle(&hist[q], half) * peak;
                off = fmaxf(off, fabsf(o[q] - was[q]));
            }
            for (int q = 0; q < 3; q++) o[q] = fminf(o[q], o[3] * peak);
            if (off <= limit) memcpy(o, was, 4 * sizeof *o);
            for (int j = 0; j <= 2 * r; j++)
                for (int q = 0; q < 4; q++) count(&hist[q], top[(j * pw + c) * 4 + q], -1);
        }
    }
    free(in);
    free(v);
    free(hist);
    return ok;
}

/* ---- all of them ---- */

void fx_plan_make(fx_plan *p, const fx_source *s, const ie_effect *e, const double area[4]) {
    memset(p, 0, sizeof *p);
    p->src = s;
    p->e = ie_effect_clean(e);
    p->ax0 = area[0];
    p->ay0 = area[1];
    p->ax1 = area[2];
    p->ay1 = area[3];
    p->tileable = s->wrap && area[0] == (double)s->x0 && area[1] == (double)s->y0 && area[2] == (double)s->x1 &&
                  area[3] == (double)s->y1;
    const float *v = p->e.v;
    p->reach = -1;
    switch (p->e.type) {
    case IE_EFFECT_GAUSSIAN: p->reach = (int64_t)(v[0] * 4.2f) + 4; break;
    case IE_EFFECT_BOX: p->reach = (int64_t)v[0]; break;
    case IE_EFFECT_MOTION: p->reach = (int64_t)(v[0] / 2) + 6; break;
    case IE_EFFECT_LENS: p->reach = (int64_t)(v[0] * 1.2f) + 12; break;
    case IE_EFFECT_SURFACE: p->reach = 2 * ((1 << (int)v[0]) - 1); break;
    case IE_EFFECT_SHARPEN: p->reach = (int64_t)(v[1] * 4.2f) + 4; break;
    case IE_EFFECT_HIGH_PASS: p->reach = (int64_t)(v[0] * 4.2f) + 4; break;
    case IE_EFFECT_ADD_NOISE: p->reach = 0; break;
    case IE_EFFECT_REDUCE_NOISE: p->reach = 30; break;
    case IE_EFFECT_MEDIAN:
    case IE_EFFECT_PIXELATE: p->reach = (int64_t)v[0] * 2; break;
    default: break;
    }
    switch (p->e.type) {
    case IE_EFFECT_SURFACE:
    case IE_EFFECT_SHARPEN:
    case IE_EFFECT_HIGH_PASS:
    case IE_EFFECT_ADD_NOISE:
    case IE_EFFECT_REDUCE_NOISE:
    case IE_EFFECT_MEDIAN: p->plain = true; break;
    default: break;
    }
}

bool fx_render(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out) {
    switch (p->e.type) {
    case IE_EFFECT_GAUSSIAN: return gaussian(p, p->e.v[0], x, y, w, h, out);
    case IE_EFFECT_BOX: return box(p, (int)p->e.v[0], x, y, w, h, out);
    case IE_EFFECT_MOTION: return motion(p, x, y, w, h, out);
    case IE_EFFECT_SPIN:
    case IE_EFFECT_ZOOM: return radial(p, x, y, w, h, out);
    case IE_EFFECT_LENS: return lens(p, x, y, w, h, out);
    case IE_EFFECT_SURFACE:
    case IE_EFFECT_REDUCE_NOISE: return keep_edges(p, x, y, w, h, out);
    case IE_EFFECT_SHARPEN:
    case IE_EFFECT_HIGH_PASS: return detail(p, x, y, w, h, out);
    case IE_EFFECT_ADD_NOISE: return add_noise(p, x, y, w, h, out);
    case IE_EFFECT_MEDIAN: return median(p, x, y, w, h, out);
    case IE_EFFECT_PIXELATE: return pixelate(p, x, y, w, h, out);
    default: return distort(p, x, y, w, h, out);
    }
}
