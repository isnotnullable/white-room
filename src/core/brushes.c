/* SPDX-License-Identifier: MIT */
/* Brush tips and grain textures. The built-in ones are made here from noise and
 * simple shapes, so that there are no picture files to license. */
#include "ie/ie_brush.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum { LEVELS = 11 };

struct ie_tip {
    int refs, levels;
    int w[LEVELS], h[LEVELS];
    uint8_t *px[LEVELS];
};

static float clamp01(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }

/* Half the size, each amount the mean of those it stands for. */
static uint8_t *halve(const uint8_t *s, int w, int h, int nw, int nh) {
    uint8_t *o = (uint8_t *)malloc((size_t)nw * (size_t)nh);
    if (!o) return NULL;
    for (int y = 0; y < nh; y++) {
        const int y0 = y * h / nh, y1 = (y + 1) * h / nh;
        for (int x = 0; x < nw; x++) {
            const int x0 = x * w / nw, x1 = (x + 1) * w / nw;
            unsigned sum = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++) sum += s[(size_t)j * (size_t)w + (size_t)i];
            const unsigned n = (unsigned)((x1 - x0) * (y1 - y0));
            o[(size_t)y * (size_t)nw + (size_t)x] = (uint8_t)((sum + n / 2) / n);
        }
    }
    return o;
}

ie_tip *ie_tip_new(int w, int h, const uint8_t *amount) {
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || !amount) return NULL;
    ie_tip *t = (ie_tip *)calloc(1, sizeof *t);
    if (!t) return NULL;
    t->refs = 1;
    const int big = w > h ? w : h;
    if (big > IE_TIP_MAX) {
        const int nw = w * IE_TIP_MAX / big, nh = h * IE_TIP_MAX / big;
        t->w[0] = nw > 0 ? nw : 1;
        t->h[0] = nh > 0 ? nh : 1;
        t->px[0] = halve(amount, w, h, t->w[0], t->h[0]);
    } else {
        t->w[0] = w;
        t->h[0] = h;
        if ((t->px[0] = (uint8_t *)malloc((size_t)w * (size_t)h))) memcpy(t->px[0], amount, (size_t)w * (size_t)h);
    }
    if (!t->px[0]) {
        free(t);
        return NULL;
    }
    t->levels = 1;
    while (t->levels < LEVELS) {
        const int l = t->levels - 1;
        if (t->w[l] <= 1 && t->h[l] <= 1) break;
        const int nw = t->w[l] > 1 ? t->w[l] / 2 : 1, nh = t->h[l] > 1 ? t->h[l] / 2 : 1;
        if (!(t->px[l + 1] = halve(t->px[l], t->w[l], t->h[l], nw, nh))) break;
        t->w[l + 1] = nw;
        t->h[l + 1] = nh;
        t->levels++;
    }
    return t;
}

ie_tip *ie_tip_ref(ie_tip *t) {
    if (t) t->refs++;
    return t;
}

void ie_tip_unref(ie_tip *t) {
    if (!t || --t->refs > 0) return;
    for (int i = 0; i < t->levels; i++) free(t->px[i]);
    free(t);
}

int ie_tip_width(const ie_tip *t) { return t->w[0]; }
int ie_tip_height(const ie_tip *t) { return t->h[0]; }
const uint8_t *ie_tip_amounts(const ie_tip *t) { return t->px[0]; }

int ie_tip_level(const ie_tip *t, float step) {
    int l = 0;
    while (l + 1 < t->levels && step >= 2.0f) {
        step *= 0.5f;
        l++;
    }
    return l;
}

float ie_tip_sample(const ie_tip *t, int level, float x, float y, int wrap) {
    const int w = t->w[level], h = t->h[level];
    const float fx = x * (float)w / (float)t->w[0] - 0.5f, fy = y * (float)h / (float)t->h[0] - 0.5f;
    const float gx = floorf(fx), gy = floorf(fy);
    const float ax = fx - gx, ay = fy - gy;
    int x0 = (int)gx, y0 = (int)gy, x1 = x0 + 1, y1 = y0 + 1;
    const uint8_t *p = t->px[level];
    float v00, v10, v01, v11;
    if (wrap) {
        x0 %= w;
        y0 %= h;
        if (x0 < 0) x0 += w;
        if (y0 < 0) y0 += h;
        x1 = x0 + 1 < w ? x0 + 1 : 0;
        y1 = y0 + 1 < h ? y0 + 1 : 0;
        v00 = p[(size_t)y0 * (size_t)w + (size_t)x0];
        v10 = p[(size_t)y0 * (size_t)w + (size_t)x1];
        v01 = p[(size_t)y1 * (size_t)w + (size_t)x0];
        v11 = p[(size_t)y1 * (size_t)w + (size_t)x1];
    } else {
        v00 = x0 >= 0 && y0 >= 0 && x0 < w && y0 < h ? p[(size_t)y0 * (size_t)w + (size_t)x0] : 0;
        v10 = x1 >= 0 && y0 >= 0 && x1 < w && y0 < h ? p[(size_t)y0 * (size_t)w + (size_t)x1] : 0;
        v01 = x0 >= 0 && y1 >= 0 && x0 < w && y1 < h ? p[(size_t)y1 * (size_t)w + (size_t)x0] : 0;
        v11 = x1 >= 0 && y1 >= 0 && x1 < w && y1 < h ? p[(size_t)y1 * (size_t)w + (size_t)x1] : 0;
    }
    const float top = v00 + (v10 - v00) * ax, low = v01 + (v11 - v01) * ax;
    return (top + (low - top) * ay) * (1.0f / 255.0f);
}

ie_tip *ie_tip_from_rgba(int w, int h, const uint8_t *rgba, int texture) {
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || !rgba) return NULL;
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *a = (uint8_t *)malloc(n);
    if (!a) return NULL;
    bool clear = false;
    for (size_t i = 0; i < n && !clear; i++) clear = rgba[i * 4 + 3] != 255;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = rgba + i * 4;
        const unsigned light = (54u * p[0] + 183u * p[1] + 19u * p[2] + 128u) >> 8;
        a[i] = (uint8_t)(clear ? p[3] : texture ? light : 255u - light);
    }
    ie_tip *t = ie_tip_new(w, h, a);
    free(a);
    return t;
}

/* ---- the built-in ones ---- */

enum { SIDE = 256 };

static uint32_t hash(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    return h ^ (h >> 15);
}

static float rnd(uint32_t x, uint32_t y, uint32_t seed) { return (float)(hash(x, y, seed) >> 8) * (1.0f / 16777216.0f); }

/* Smooth noise with `cells` cells across the picture, which repeats. */
static float noise(int x, int y, int cells, uint32_t seed) {
    const float fx = (float)x * (float)cells / SIDE, fy = (float)y * (float)cells / SIDE;
    const int ix = (int)fx, iy = (int)fy;
    float ax = fx - (float)ix, ay = fy - (float)iy;
    ax = ax * ax * (3.0f - 2.0f * ax);
    ay = ay * ay * (3.0f - 2.0f * ay);
    const uint32_t x0 = (uint32_t)(ix % cells), x1 = (uint32_t)((ix + 1) % cells);
    const uint32_t y0 = (uint32_t)(iy % cells), y1 = (uint32_t)((iy + 1) % cells);
    const float top = rnd(x0, y0, seed) + (rnd(x1, y0, seed) - rnd(x0, y0, seed)) * ax;
    const float low = rnd(x0, y1, seed) + (rnd(x1, y1, seed) - rnd(x0, y1, seed)) * ax;
    return top + (low - top) * ay;
}

/* 1 inside radius r of the middle, falling to 0 over `soft`. Radius 1 touches
 * the sides of the picture. */
static float disc(int x, int y, float r, float soft) {
    const float u = ((float)x + 0.5f) / (SIDE * 0.5f) - 1.0f, v = ((float)y + 0.5f) / (SIDE * 0.5f) - 1.0f;
    return clamp01((r - sqrtf(u * u + v * v)) / soft);
}

static void add_dot(float *p, float cx, float cy, float r, float amount) {
    for (int y = (int)floorf(cy - r - 1); y <= (int)ceilf(cy + r + 1); y++) {
        for (int x = (int)floorf(cx - r - 1); x <= (int)ceilf(cx + r + 1); x++) {
            if (x < 0 || y < 0 || x >= SIDE || y >= SIDE) continue;
            const float v = clamp01(r + 0.5f - hypotf((float)x + 0.5f - cx, (float)y + 0.5f - cy)) * amount;
            if (v > p[y * SIDE + x]) p[y * SIDE + x] = v;
        }
    }
}

/* `n` dots inside the circle, denser towards the middle. */
static void dots(float *p, int n, float small, float large, float faint, uint32_t seed) {
    for (int i = 0; i < n; i++) {
        const uint32_t k = (uint32_t)i;
        const float a = rnd(k, 1, seed) * 6.2831853f, d = rnd(k, 2, seed) * (SIDE * 0.5f - large - 1.0f);
        const float r = small + rnd(k, 3, seed) * (large - small);
        add_dot(p, SIDE * 0.5f + cosf(a) * d, SIDE * 0.5f + sinf(a) * d, r, faint + rnd(k, 4, seed) * (1.0f - faint));
    }
}

static const char *const TIPS[] = { "Square", "Chalk", "Charcoal", "Bristles", "Spray", "Spatter", "Sponge", "Star" };

static void make_tip(int which, float *p) {
    memset(p, 0, sizeof *p * SIDE * SIDE);
    switch (which) {
    case 3: dots(p, 110, 3.0f, 8.0f, 0.35f, 31); return;
    case 4: dots(p, 700, 0.8f, 2.6f, 0.4f, 41); return;
    case 5: dots(p, 45, 2.0f, 22.0f, 0.8f, 51); return;
    default: break;
    }
    for (int y = 0; y < SIDE; y++) {
        for (int x = 0; x < SIDE; x++) {
            float v = 0.0f;
            switch (which) {
            case 0: v = 1.0f; break;
            case 1: /* a rough stick end with holes in it */
                v = disc(x, y, 0.86f + 0.14f * noise(x, y, 17, 11), 0.08f) *
                    clamp01((0.6f * noise(x, y, 61, 12) + 0.4f * noise(x, y, 29, 13) - 0.30f) * 4.0f);
                break;
            case 2: /* soft, with a coarse grain */
                v = disc(x, y, 0.98f, 0.55f) * clamp01(0.2f + (noise(x, y, 43, 21) * noise(x, y, 97, 22)) * 2.2f);
                break;
            case 6: v = disc(x, y, 0.98f, 0.2f) * clamp01((noise(x, y, 13, 61) * 0.7f + noise(x, y, 31, 62) * 0.3f - 0.38f) * 5.0f); break;
            default: { /* five points */
                const float u = ((float)x + 0.5f) / (SIDE * 0.5f) - 1.0f, w = ((float)y + 0.5f) / (SIDE * 0.5f) - 1.0f;
                const float a = atan2f(u, -w), r = hypotf(u, w);
                const float wedge = 6.2831853f / 5.0f;
                const float f = fabsf(a - floorf(a / wedge + 0.5f) * wedge);
                /* the edge from a point (radius 1) to the inner corner (0.42) */
                const float ex = 0.42f * cosf(wedge / 2) - 1.0f, ey = 0.42f * sinf(wedge / 2);
                const float px = r * cosf(f) - 1.0f, py = r * sinf(f);
                v = clamp01(0.5f + (ex * py - ey * px) / hypotf(ex, ey) * (SIDE * 0.5f));
                break;
            }
            }
            p[y * SIDE + x] = v;
        }
    }
}

static const char *const TEXTURES[] = { "Paper", "Canvas", "Grain", "Speckle" };

static void make_texture(int which, float *p) {
    for (int y = 0; y < SIDE; y++) {
        for (int x = 0; x < SIDE; x++) {
            float v;
            switch (which) {
            case 0: v = 0.55f * noise(x, y, 64, 71) + 0.3f * noise(x, y, 128, 72) + 0.15f * noise(x, y, 16, 73); break;
            case 1: { /* threads over and under, 8 amounts apart */
                const float a = sinf(((float)x + 0.5f) * 3.14159265f / 8.0f), b = sinf(((float)y + 0.5f) * 3.14159265f / 8.0f);
                v = ((x / 8 + y / 8) & 1 ? fabsf(a) : fabsf(b)) * 0.8f + 0.2f * noise(x, y, 128, 81);
                break;
            }
            case 2: v = rnd((uint32_t)x, (uint32_t)y, 91); break;
            default: v = noise(x, y, 48, 101) > 0.68f ? 0.05f : 0.95f; break;
            }
            /* spread around the middle, so that depth has something to work with */
            p[y * SIDE + x] = clamp01((v - 0.5f) * (which == 0 ? 2.2f : 1.0f) + 0.5f);
        }
    }
}

#define COUNT(a) ((int)(sizeof(a) / sizeof(a)[0]))

int ie_tip_builtin_count(void) { return COUNT(TIPS); }
const char *ie_tip_builtin_name(int i) { return i >= 0 && i < COUNT(TIPS) ? TIPS[i] : NULL; }
int ie_texture_builtin_count(void) { return COUNT(TEXTURES); }
const char *ie_texture_builtin_name(int i) { return i >= 0 && i < COUNT(TEXTURES) ? TEXTURES[i] : NULL; }

static ie_tip *build(void (*make)(int, float *), int which) {
    float *p = (float *)malloc(sizeof *p * SIDE * SIDE);
    uint8_t *a = (uint8_t *)malloc(SIDE * SIDE);
    ie_tip *t = NULL;
    if (p && a) {
        make(which, p);
        for (int i = 0; i < SIDE * SIDE; i++) a[i] = (uint8_t)lrintf(p[i] * 255.0f);
        t = ie_tip_new(SIDE, SIDE, a);
    }
    free(p);
    free(a);
    return t;
}

/* Kept once made. */
ie_tip *ie_tip_builtin(int i) {
    static ie_tip *made[COUNT(TIPS)];
    if (i < 0 || i >= COUNT(TIPS)) return NULL;
    if (!made[i]) made[i] = build(make_tip, i);
    return ie_tip_ref(made[i]);
}

ie_tip *ie_texture_builtin(int i) {
    static ie_tip *made[COUNT(TEXTURES)];
    if (i < 0 || i >= COUNT(TEXTURES)) return NULL;
    if (!made[i]) made[i] = build(make_texture, i);
    return ie_tip_ref(made[i]);
}
