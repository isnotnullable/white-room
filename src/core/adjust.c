/* SPDX-License-Identifier: MIT */
/* Colour adjustments. Written from their textbook definitions: levels as a
 * linear remap with a power curve, curves as monotone cubic interpolation
 * (Fritsch and Carlson, 1980), hue and saturation in the HSL model. Colours are
 * also split the textbook hexcone way, into a grey (the smallest channel), a
 * secondary colour (middle minus smallest) and a primary one (largest minus
 * middle). Colours pushed out of range are brought back with ClipColor of the
 * W3C Compositing and Blending specification. */
#include "ie/ie_adjust.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LUT_N 65536
#define DEC_N 4096

struct ie_adjust_prog {
    ie_adjust a;
    bool neutral;     /* leaves every colour exactly as it is */
    float gain[3];    /* WHITE: factors in linear light. FILTER: the filter there */
    float lut[LUT_N]; /* linear in, linear out; the per-channel types. GRADIENT: GRAD_N colours */
};
#define GRAD_N 4096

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
    case IE_ADJUST_BALANCE: a.v[9] = 1.0f; break;
    case IE_ADJUST_EXPOSURE: a.v[2] = 1.0f; break;
    case IE_ADJUST_MONO: /* these give the Rec. 709 luminance */
        a.v[0] = 0.21f;
        a.v[1] = 0.93f;
        a.v[2] = 0.72f;
        a.v[3] = 0.79f;
        a.v[4] = 0.07f;
        a.v[5] = 0.28f;
        a.v[6] = 35.0f;
        break;
    case IE_ADJUST_FILTER: /* a warm orange */
        a.v[0] = 0.92f;
        a.v[1] = 0.56f;
        a.v[2] = 0.16f;
        a.v[3] = 0.25f;
        a.v[4] = 1.0f;
        break;
    case IE_ADJUST_MIXER: a.v[0] = a.v[4] = a.v[8] = 1.0f; break;
    case IE_ADJUST_GRADIENT:
        a.npts = 2;
        a.px[1] = 1.0f;
        a.v[3] = a.v[4] = a.v[5] = 1.0f;
        break;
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
    case IE_ADJUST_BALANCE:
        for (int i = 0; i < 9; i++) a.v[i] = clampf(in->v[i], -1, 1);
        a.v[9] = in->v[9] > 0.5f;
        break;
    case IE_ADJUST_VIBRANCE:
    case IE_ADJUST_WHITE:
        a.v[0] = clampf(in->v[0], -1, 1);
        a.v[1] = clampf(in->v[1], -1, 1);
        break;
    case IE_ADJUST_EXPOSURE:
        a.v[0] = clampf(in->v[0], -10, 10);
        a.v[1] = clampf(in->v[1], -0.5f, 0.5f);
        a.v[2] = clampf(in->v[2], 0.1f, 10);
        break;
    case IE_ADJUST_MONO:
        for (int i = 0; i < 6; i++) a.v[i] = clampf(in->v[i], -2, 3);
        a.v[6] = clampf(in->v[6], 0, 360);
        a.v[7] = clampf(in->v[7], 0, 1);
        break;
    case IE_ADJUST_FILTER:
        for (int i = 0; i < 4; i++) a.v[i] = clampf(in->v[i], 0, 1);
        a.v[4] = in->v[4] > 0.5f;
        break;
    case IE_ADJUST_MIXER:
        for (int i = 0; i < 9; i++) a.v[i] = clampf(in->v[i], -2, 2);
        for (int i = 9; i < 12; i++) a.v[i] = clampf(in->v[i], -1, 1);
        a.v[12] = in->v[12] > 0.5f;
        break;
    case IE_ADJUST_SELECTIVE:
        for (int i = 0; i < 36; i++) a.v[i] = clampf(in->v[i], -1, 1);
        a.v[36] = in->v[36] > 0.5f;
        break;
    case IE_ADJUST_GRADIENT: {
        const int n = in->npts < 0 ? 0 : in->npts > IE_CURVE_MAX ? IE_CURVE_MAX : in->npts;
        for (int i = 0; i < n; i++) { /* insertion sort; equal positions make a hard edge */
            const float x = clampf(in->px[i], 0, 1);
            int k = a.npts;
            while (k > 0 && a.px[k - 1] > x) k--;
            memmove(a.px + k + 1, a.px + k, (size_t)(a.npts - k) * sizeof a.px[0]);
            memmove(a.v + k * 3 + 3, a.v + k * 3, (size_t)(a.npts - k) * 3 * sizeof a.v[0]);
            a.px[k] = x;
            for (int c = 0; c < 3; c++) a.v[k * 3 + c] = clampf(in->v[i * 3 + c], 0, 1);
            a.npts++;
        }
        if (a.npts < 2) a = ie_adjust_default(IE_ADJUST_GRADIENT);
        a.v[24] = in->v[24] > 0.5f;
        break;
    }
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

static bool mixes_channels(int type) {
    return type != IE_ADJUST_BRIGHTNESS && type != IE_ADJUST_LEVELS && type != IE_ADJUST_CURVES &&
           type != IE_ADJUST_INVERT && type != IE_ADJUST_POSTERIZE && type != IE_ADJUST_EXPOSURE;
}

bool ie_adjust_unbounded(const ie_adjust *a) {
    return a->type == IE_ADJUST_EXPOSURE || a->type == IE_ADJUST_WHITE || a->type == IE_ADJUST_FILTER;
}

/* Exposure on one value in linear light. */
static float expose(const ie_adjust *a, float scale, float v) {
    const float t = v * scale + a->v[1];
    return t > 0 ? powf(t, 1 / a->v[2]) : 0;
}

static bool is_neutral(const ie_adjust *a) {
    if (a->type != IE_ADJUST_BALANCE && a->type != IE_ADJUST_VIBRANCE && a->type != IE_ADJUST_EXPOSURE &&
        a->type != IE_ADJUST_WHITE && a->type != IE_ADJUST_MIXER && a->type != IE_ADJUST_SELECTIVE &&
        a->type != IE_ADJUST_FILTER)
        return false;
    if (a->type == IE_ADJUST_FILTER) return a->v[3] == 0;
    ie_adjust d = ie_adjust_default((ie_adjust_type)a->type);
    if (a->type == IE_ADJUST_BALANCE) d.v[9] = a->v[9];
    if (a->type == IE_ADJUST_SELECTIVE) d.v[36] = a->v[36];
    return memcmp(&d, a, sizeof d) == 0;
}

ie_adjust_prog *ie_adjust_prepare(const ie_adjust *in) {
    ie_adjust_prog *p = (ie_adjust_prog *)malloc(sizeof *p);
    if (!p) return NULL;
    tables();
    p->a = ie_adjust_clean(in);
    p->neutral = is_neutral(&p->a);
    p->gain[0] = p->gain[1] = p->gain[2] = 1;
    if (p->a.type == IE_ADJUST_WHITE) {
        const float t = p->a.v[0], tint = p->a.v[1];
        p->gain[0] = powf(2, 0.5f * t);
        p->gain[1] = powf(2, -0.5f * tint);
        p->gain[2] = powf(2, -0.5f * t);
        /* White stays as bright as it was. */
        const float y = 0.2126f * p->gain[0] + 0.7152f * p->gain[1] + 0.0722f * p->gain[2];
        for (int c = 0; c < 3; c++) p->gain[c] /= y;
    } else if (p->a.type == IE_ADJUST_FILTER) {
        for (int c = 0; c < 3; c++) p->gain[c] = ie_srgb_to_linear(p->a.v[c]);
    } else if (p->a.type == IE_ADJUST_EXPOSURE) {
        const float scale = powf(2, p->a.v[0]);
        for (int i = 0; i < LUT_N; i++) p->lut[i] = expose(&p->a, scale, (float)i / (LUT_N - 1));
    } else if (p->a.type == IE_ADJUST_GRADIENT) {
        const ie_adjust *a = &p->a;
        for (int i = 0; i < GRAD_N; i++) {
            float x = (float)i / (GRAD_N - 1);
            if (a->v[24] > 0.5f) x = 1 - x;
            int k = 0;
            while (k < a->npts - 1 && x > a->px[k + 1]) k++;
            const int j = k < a->npts - 1 ? k + 1 : k;
            const float w = a->px[j] - a->px[k], t = w > 0 ? clampf((x - a->px[k]) / w, 0, 1) : x >= a->px[j] ? 1 : 0;
            for (int c = 0; c < 3; c++)
                p->lut[i * 3 + c] = ie_srgb_to_linear(a->v[k * 3 + c] + (a->v[j * 3 + c] - a->v[k * 3 + c]) * t);
        }
    }
    if (mixes_channels(p->a.type) || p->a.type == IE_ADJUST_EXPOSURE) return p;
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

static float luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; } /* Rec. 709 */

/* W3C ClipColor: back into 0..1 towards the grey of the same luminance. */
static void clip_colour(float c[3]) {
    const float l = clampf(luma(c), 0, 1), lo = fminf(c[0], fminf(c[1], c[2])), hi = fmaxf(c[0], fmaxf(c[1], c[2]));
    if (lo < 0 && l - lo > 1e-6f)
        for (int i = 0; i < 3; i++) c[i] = l + (c[i] - l) * l / (l - lo);
    if (hi > 1 && hi - l > 1e-6f)
        for (int i = 0; i < 3; i++) c[i] = l + (c[i] - l) * (1 - l) / (hi - l);
    for (int i = 0; i < 3; i++) c[i] = clampf(c[i], 0, 1);
}

static void balance(const ie_adjust *a, float c[3]) {
    const float l = luma(c), dark = (1 - l) * (1 - l), mid = 4 * l * (1 - l), light = l * l;
    for (int i = 0; i < 3; i++) c[i] += 0.3f * (a->v[i] * dark + a->v[3 + i] * mid + a->v[6 + i] * light);
    if (a->v[9] > 0.5f) {
        const float d = l - luma(c);
        for (int i = 0; i < 3; i++) c[i] += d;
    }
    clip_colour(c);
}

static void vibrance(const ie_adjust *a, float c[3]) {
    const float l = luma(c), chroma = fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2]));
    const float k = fmaxf(0, 1 + a->v[1]) * fmaxf(0, 1 + a->v[0] * (1 - chroma));
    for (int i = 0; i < 3; i++) c[i] = l + (c[i] - l) * k;
    clip_colour(c);
}

/* The channels from the largest to the smallest. */
static void order(const float c[3], int *hi, int *mid, int *lo) {
    *hi = c[0] >= c[1] ? (c[0] >= c[2] ? 0 : 2) : (c[1] >= c[2] ? 1 : 2);
    *lo = c[2] <= c[1] ? (c[2] <= c[0] ? 2 : 0) : (c[1] <= c[0] ? 1 : 0);
    if (*hi == *lo) *lo = (*hi + 1) % 3; /* grey */
    *mid = 3 - *hi - *lo;
}
/* Reds, yellows, greens, cyans, blues, magentas are 0..5. A primary is named
 * by its largest channel, a secondary by the channel it lacks. */
static const int PRIMARY[3] = { 0, 2, 4 }, SECONDARY[3] = { 3, 5, 1 };

static void monochrome(const ie_adjust *a, float c[3]) {
    int hi, mid, lo;
    order(c, &hi, &mid, &lo);
    const float y = clampf(c[lo] + (c[hi] - c[mid]) * a->v[PRIMARY[hi]] + (c[mid] - c[lo]) * a->v[SECONDARY[lo]], 0, 1);
    c[0] = c[1] = c[2] = y;
    if (a->v[7] <= 0) return;
    const float h = a->v[6] / 360;
    const float tint[3] = { hue_part(0, 1, h + 1.0f / 3), hue_part(0, 1, h), hue_part(0, 1, h - 1.0f / 3) };
    const float ty = luma(tint);
    for (int i = 0; i < 3; i++) c[i] = y + (tint[i] - ty) * a->v[7] * 0.5f;
    clip_colour(c);
}

static void mixer(const ie_adjust *a, float c[3]) {
    const float in[3] = { c[0], c[1], c[2] };
    const bool mono = a->v[12] > 0.5f;
    for (int i = 0; i < 3; i++) {
        const int row = mono ? 0 : i;
        c[i] = clampf(a->v[row * 3] * in[0] + a->v[row * 3 + 1] * in[1] + a->v[row * 3 + 2] * in[2] + a->v[9 + row], 0,
                      1);
    }
}

static void selective(const ie_adjust *a, float c[3]) {
    int hi, mid, lo;
    order(c, &hi, &mid, &lo);
    float w[9] = { 0 };
    w[PRIMARY[hi]] = c[hi] - c[mid];
    w[SECONDARY[lo]] = c[mid] - c[lo];
    w[6] = clampf(2 * c[lo] - 1, 0, 1);                     /* whites */
    w[8] = clampf(1 - 2 * c[hi], 0, 1);                     /* blacks */
    w[7] = clampf(1 - (c[hi] - c[lo]) - w[6] - w[8], 0, 1); /* neutrals */
    float ink[3] = { 0, 0, 0 };
    for (int r = 0; r < 9; r++)
        if (w[r] > 0)
            for (int i = 0; i < 3; i++) ink[i] += w[r] * (a->v[r * 4 + i] + a->v[r * 4 + 3]);
    const bool absolute = a->v[36] > 0.5f;
    for (int i = 0; i < 3; i++) c[i] = clampf(c[i] - ink[i] * (absolute ? 1 : 1 - c[i]), 0, 1);
}

/* One colour in linear light. */
static void mixed(const ie_adjust_prog *p, float c[3]) {
    const ie_adjust *a = &p->a;
    switch (a->type) {
    case IE_ADJUST_HUE: hue_sat(a, c); return;
    case IE_ADJUST_THRESHOLD: {
        const float y = luma(c);
        c[0] = c[1] = c[2] = g_enc[lut_at(y)] >= a->v[0] ? 1.0f : 0.0f;
        return;
    }
    case IE_ADJUST_WHITE:
        for (int i = 0; i < 3; i++) c[i] *= p->gain[i];
        return;
    case IE_ADJUST_FILTER: {
        const float was = luma(c);
        for (int i = 0; i < 3; i++) c[i] *= 1 - a->v[3] + a->v[3] * p->gain[i];
        const float now = luma(c);
        if (a->v[4] > 0.5f && now > 1e-9f)
            for (int i = 0; i < 3; i++) c[i] *= was / now;
        return;
    }
    default: break;
    }
    float e[3];
    for (int i = 0; i < 3; i++) e[i] = g_enc[lut_at(c[i])];
    if (a->type == IE_ADJUST_GRADIENT) {
        const int k = (int)(clampf(luma(e), 0, 1) * (GRAD_N - 1) + 0.5f);
        for (int i = 0; i < 3; i++) c[i] = p->lut[k * 3 + i];
        return;
    }
    switch (a->type) {
    case IE_ADJUST_BALANCE: balance(a, e); break;
    case IE_ADJUST_VIBRANCE: vibrance(a, e); break;
    case IE_ADJUST_MONO: monochrome(a, e); break;
    case IE_ADJUST_MIXER: mixer(a, e); break;
    case IE_ADJUST_SELECTIVE: selective(a, e); break;
    default: break;
    }
    for (int i = 0; i < 3; i++) c[i] = dec(e[i]);
}

static void span(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity, ie_blend blend,
                 float most) {
    const ie_adjust *a = &p->a;
    const bool mix = mixes_channels(a->type), exposure = a->type == IE_ADJUST_EXPOSURE;
    const float scale = exposure ? powf(2, a->v[0]) : 1;
    for (size_t i = 0; i < n; i++, px += 4) {
        const float k = weight ? weight[i] * opacity : opacity, al = px[3];
        if (k <= 0 || al <= 0) continue;
        float old[4], now[4];
        for (int c = 0; c < 3; c++) old[c] = now[c] = clampf(px[c] / al, 0, most);
        old[3] = now[3] = 1;
        if (p->neutral) {
        } else if (exposure) {
            for (int c = 0; c < 3; c++)
                now[c] = now[c] <= 1 ? p->lut[(int)(now[c] * (LUT_N - 1) + 0.5f)] : expose(a, scale, now[c]);
        } else if (mix)
            mixed(p, now);
        else
            for (int c = 0; c < 3; c++) now[c] = p->lut[(int)(now[c] * (LUT_N - 1) + 0.5f)];
        for (int c = 0; c < 3; c++) now[c] = clampf(now[c], 0, most);
        if (most > 1)
            ie_composite_row_hdr(old, now, 1, blend, k, false, 0);
        else
            ie_composite_span(old, now, 1, blend, k);
        for (int c = 0; c < 3; c++) px[c] = old[c] * al;
    }
}

void ie_adjust_span(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity, ie_blend blend) {
    span(p, px, n, weight, opacity, blend, 1.0f);
}

void ie_adjust_span_hdr(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity,
                        ie_blend blend) {
    span(p, px, n, weight, opacity, blend, IE_F32_MOST);
}
