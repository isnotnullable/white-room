/* SPDX-License-Identifier: MIT */
/* Colour adjustments. Written from their textbook definitions: levels as a
 * linear remap with a power curve, curves as monotone cubic interpolation
 * (Fritsch and Carlson, 1980), hue and saturation in the HSL model. */
#include "ie/ie_adjust.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LUT_N 65536
#define DEC_N 4096

struct ie_adjust_prog {
    ie_adjust a;
    float lut[LUT_N]; /* linear in, linear out; the per-channel types */
};

static float clampf(float v, float lo, float hi) { return v >= lo ? (v <= hi ? v : hi) : lo; } /* NaN gives lo */

ie_adjust ie_adjust_default(ie_adjust_type type) {
    ie_adjust a;
    memset(&a, 0, sizeof a);
    a.type = type;
    switch (type) {
    case IE_ADJUST_LEVELS: a.v[1] = a.v[2] = a.v[4] = 1.0f; break;
    case IE_ADJUST_CURVES:
        a.npts = 2;
        a.px[1] = a.py[1] = 1.0f;
        break;
    case IE_ADJUST_THRESHOLD: a.v[0] = 0.5f; break;
    case IE_ADJUST_POSTERIZE: a.v[0] = 6.0f; break;
    default: break;
    }
    return a;
}

ie_adjust ie_adjust_clean(const ie_adjust *in) {
    ie_adjust a;
    memset(&a, 0, sizeof a);
    a.type = in->type >= 0 && in->type < IE_ADJUST_COUNT ? in->type : 0;
    switch (a.type) {
    case IE_ADJUST_BRIGHTNESS:
        a.v[0] = clampf(in->v[0], -1, 1);
        a.v[1] = clampf(in->v[1], -1, 1);
        break;
    case IE_ADJUST_LEVELS:
        a.v[0] = clampf(in->v[0], 0, 0.998f);
        a.v[1] = clampf(in->v[1], a.v[0] + 0.002f, 1);
        a.v[2] = clampf(in->v[2], 0.1f, 10);
        a.v[3] = clampf(in->v[3], 0, 1);
        a.v[4] = clampf(in->v[4], 0, 1);
        break;
    case IE_ADJUST_CURVES: {
        const int n = in->npts < 0 ? 0 : in->npts > IE_CURVE_MAX ? IE_CURVE_MAX : in->npts;
        for (int i = 0; i < n; i++) { /* insertion sort, dropping equal positions */
            const float x = clampf(in->px[i], 0, 1), y = clampf(in->py[i], 0, 1);
            int k = a.npts;
            while (k > 0 && a.px[k - 1] > x) k--;
            if (k > 0 && x - a.px[k - 1] < 1e-4f) continue;
            if (k < a.npts && a.px[k] - x < 1e-4f) continue;
            memmove(a.px + k + 1, a.px + k, (size_t)(a.npts - k) * sizeof a.px[0]);
            memmove(a.py + k + 1, a.py + k, (size_t)(a.npts - k) * sizeof a.py[0]);
            a.px[k] = x;
            a.py[k] = y;
            a.npts++;
        }
        if (a.npts < 2) a = ie_adjust_default(IE_ADJUST_CURVES);
        break;
    }
    case IE_ADJUST_HUE:
        a.v[0] = clampf(in->v[0], -180, 180);
        a.v[1] = clampf(in->v[1], -1, 1);
        a.v[2] = clampf(in->v[2], -1, 1);
        break;
    case IE_ADJUST_THRESHOLD: a.v[0] = clampf(in->v[0], 0, 1); break;
    case IE_ADJUST_POSTERIZE: a.v[0] = floorf(clampf(in->v[0], 2, 64) + 0.5f); break;
    default: break;
    }
    return a;
}

/* Tables between linear light and sRGB for the types that mix channels. */
static float g_enc[LUT_N], g_dec[DEC_N + 1];
static void tables(void) {
    static bool ready = false;
    if (ready) return;
    for (int i = 0; i < LUT_N; i++) g_enc[i] = ie_linear_to_srgb((float)i / (LUT_N - 1));
    for (int i = 0; i <= DEC_N; i++) g_dec[i] = ie_srgb_to_linear((float)i / DEC_N);
    ready = true;
}
static float dec(float v) {
    const float f = clampf(v, 0, 1) * DEC_N;
    const int i = f < DEC_N ? (int)f : DEC_N - 1;
    return g_dec[i] + (g_dec[i + 1] - g_dec[i]) * (f - (float)i);
}
static int lut_at(float v) { return (int)(clampf(v, 0, 1) * (LUT_N - 1) + 0.5f); }

typedef struct curve {
    int n;
    float x[IE_CURVE_MAX], y[IE_CURVE_MAX], m[IE_CURVE_MAX];
} curve;

static void curve_make(curve *c, const ie_adjust *a) {
    float s[IE_CURVE_MAX] = { 0 };
    c->n = a->npts;
    memcpy(c->x, a->px, sizeof c->x);
    memcpy(c->y, a->py, sizeof c->y);
    for (int i = 0; i + 1 < c->n; i++) s[i] = (c->y[i + 1] - c->y[i]) / (c->x[i + 1] - c->x[i]);
    c->m[0] = s[0];
    c->m[c->n - 1] = s[c->n - 2];
    for (int i = 1; i + 1 < c->n; i++) c->m[i] = s[i - 1] * s[i] <= 0 ? 0 : (s[i - 1] + s[i]) * 0.5f;
    for (int i = 0; i + 1 < c->n; i++) { /* keep each piece from overshooting */
        if (s[i] == 0) {
            c->m[i] = c->m[i + 1] = 0;
            continue;
        }
        const float p = c->m[i] / s[i], q = c->m[i + 1] / s[i], r = p * p + q * q;
        if (r > 9) {
            const float t = 3 / sqrtf(r);
            c->m[i] = t * p * s[i];
            c->m[i + 1] = t * q * s[i];
        }
    }
}

static float curve_at(const curve *c, float x) {
    if (x <= c->x[0]) return c->y[0];
    if (x >= c->x[c->n - 1]) return c->y[c->n - 1];
    int i = 0;
    while (x > c->x[i + 1]) i++;
    const float h = c->x[i + 1] - c->x[i], t = (x - c->x[i]) / h, u = 1 - t;
    return (1 + 2 * t) * u * u * c->y[i] + t * u * u * h * c->m[i] + t * t * (3 - 2 * t) * c->y[i + 1] -
           t * t * u * h * c->m[i + 1];
}

static float channel(const ie_adjust *a, const curve *c, float v) {
    switch (a->type) {
    case IE_ADJUST_BRIGHTNESS: {
        /* Contrast turns the line about middle grey, up to vertical at 1. */
        const float k = a->v[1] < 0 ? 1 + a->v[1] : 1 / (1 - a->v[1] * 0.996f);
        return (v - 0.5f) * k + 0.5f + a->v[0];
    }
    case IE_ADJUST_LEVELS: {
        const float t = clampf((v - a->v[0]) / (a->v[1] - a->v[0]), 0, 1);
        return a->v[3] + (a->v[4] - a->v[3]) * powf(t, 1 / a->v[2]);
    }
    case IE_ADJUST_CURVES: return curve_at(c, v);
    case IE_ADJUST_INVERT: return 1 - v;
    case IE_ADJUST_POSTERIZE: return clampf(floorf(v * a->v[0]), 0, a->v[0] - 1) / (a->v[0] - 1);
    default: return v;
    }
}

static bool mixes_channels(int type) { return type == IE_ADJUST_HUE || type == IE_ADJUST_THRESHOLD; }

ie_adjust_prog *ie_adjust_prepare(const ie_adjust *in) {
    ie_adjust_prog *p = (ie_adjust_prog *)malloc(sizeof *p);
    if (!p) return NULL;
    tables();
    p->a = ie_adjust_clean(in);
    if (mixes_channels(p->a.type)) return p;
    curve c;
    memset(&c, 0, sizeof c);
    if (p->a.type == IE_ADJUST_CURVES) curve_make(&c, &p->a);
    for (int i = 0; i < LUT_N; i++) p->lut[i] = ie_srgb_to_linear(clampf(channel(&p->a, &c, g_enc[i]), 0, 1));
    return p;
}

void ie_adjust_free(ie_adjust_prog *p) { free(p); }

static float hue_part(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t >= 1) t -= 1;
    if (t < 1.0f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
    return p;
}

static void hue_sat(const ie_adjust *a, float c[3]) {
    const float r = g_enc[lut_at(c[0])], g = g_enc[lut_at(c[1])], b = g_enc[lut_at(c[2])];
    const float hi = fmaxf(r, fmaxf(g, b)), lo = fminf(r, fminf(g, b)), d = hi - lo;
    float l = (hi + lo) * 0.5f, h = 0, s = 0;
    if (d > 1e-6f) {
        s = d / (1 - fabsf(2 * l - 1));
        if (hi == r)
            h = (g - b) / d + (g < b ? 6.0f : 0.0f);
        else if (hi == g)
            h = (b - r) / d + 2;
        else
            h = (r - g) / d + 4;
        h /= 6;
    }
    h += a->v[0] / 360;
    h -= floorf(h);
    s = clampf(a->v[1] <= 0 ? s * (1 + a->v[1]) : s / fmaxf(1 - a->v[1], 1e-3f), 0, 1);
    l = a->v[2] <= 0 ? l * (1 + a->v[2]) : l + (1 - l) * a->v[2];
    const float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    c[0] = dec(hue_part(p, q, h + 1.0f / 3));
    c[1] = dec(hue_part(p, q, h));
    c[2] = dec(hue_part(p, q, h - 1.0f / 3));
}

void ie_adjust_span(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity, ie_blend blend) {
    const ie_adjust *a = &p->a;
    const bool mix = mixes_channels(a->type);
    for (size_t i = 0; i < n; i++, px += 4) {
        const float k = weight ? weight[i] * opacity : opacity, al = px[3];
        if (k <= 0 || al <= 0) continue;
        float old[4], now[4];
        for (int c = 0; c < 3; c++) old[c] = now[c] = clampf(px[c] / al, 0, 1);
        old[3] = now[3] = 1;
        if (!mix)
            for (int c = 0; c < 3; c++) now[c] = p->lut[(int)(now[c] * (LUT_N - 1) + 0.5f)];
        else if (a->type == IE_ADJUST_HUE)
            hue_sat(a, now);
        else {
            const float y = 0.2126f * now[0] + 0.7152f * now[1] + 0.0722f * now[2]; /* Rec. 709 */
            now[0] = now[1] = now[2] = g_enc[lut_at(y)] >= a->v[0] ? 1.0f : 0.0f;
        }
        ie_composite_span(old, now, 1, blend, k);
        for (int c = 0; c < 3; c++) px[c] = old[c] * al;
    }
}
