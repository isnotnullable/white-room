/* SPDX-License-Identifier: MIT */
/* Sources: Catmull-Rom cubic (Mitchell and Netravali, 1988, with B=0, C=1/2);
 * pull-push interpolation (Gortler et al., "The Lumigraph", 1996). */
#include "ie/ie_image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIDE 65536

static uint8_t to_byte(float v) { return (uint8_t)(v <= 0.0f ? 0 : v >= 255.0f ? 255 : (int)(v + 0.5f)); }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int place(int v, int n, bool wrap) {
    if (!wrap) return clampi(v, 0, n - 1);
    v %= n;
    return v < 0 ? v + n : v;
}

bool ie_image_alloc(ie_image *im, int w, int h) {
    memset(im, 0, sizeof *im);
    if (w < 1 || h < 1 || w > MAX_SIDE || h > MAX_SIDE) return false;
    im->px = (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    if (!im->px) return false;
    im->w = w;
    im->h = h;
    return true;
}

void ie_image_free(ie_image *im) {
    free(im->px);
    memset(im, 0, sizeof *im);
}

bool ie_image_copy(ie_image *dst, const ie_image *src) {
    if (!ie_image_alloc(dst, src->w, src->h)) return false;
    memcpy(dst->px, src->px, (size_t)src->w * (size_t)src->h * 4);
    return true;
}

bool ie_image_window(ie_image *dst, const ie_image *src, int x, int y, int w, int h, bool wrap) {
    if (!ie_image_alloc(dst, w, h)) return false;
    for (int j = 0; j < h; j++) {
        const uint8_t *s = src->px + (size_t)place(y + j, src->h, wrap) * (size_t)src->w * 4;
        uint8_t *d = dst->px + (size_t)j * (size_t)w * 4;
        for (int i = 0; i < w; i++) memcpy(d + i * 4, s + (size_t)place(x + i, src->w, wrap) * 4, 4);
    }
    return true;
}

bool ie_mask_window(uint8_t *dst, const uint8_t *src, int sw, int sh, int x, int y, int w, int h, bool wrap) {
    for (int j = 0; j < h; j++) {
        const uint8_t *s = src + (size_t)place(y + j, sh, wrap) * (size_t)sw;
        for (int i = 0; i < w; i++) dst[(size_t)j * (size_t)w + (size_t)i] = s[place(x + i, sw, wrap)];
    }
    return true;
}

/* ---- resampling ---- */

typedef struct axis { /* for each output position: first input and weights */
    int n, taps;
    int *first;
    float *weight;
} axis;

static float catmull_rom(float x) {
    x = fabsf(x);
    if (x < 1.0f) return 1.0f + x * x * (1.5f * x - 2.5f);
    if (x < 2.0f) return 2.0f + x * (-4.0f + x * (2.5f - 0.5f * x));
    return 0.0f;
}

static void axis_free(axis *a) {
    free(a->first);
    free(a->weight);
}

static bool axis_make(axis *a, int out, int in) {
    const double ratio = (double)in / out, wide = ratio > 1.0 ? ratio : 1.0;
    a->n = out;
    a->taps = (int)ceil(2.0 * wide) * 2 + 1;
    a->first = (int *)malloc((size_t)out * sizeof(int));
    a->weight = (float *)malloc((size_t)out * (size_t)a->taps * sizeof(float));
    if (!a->first || !a->weight) {
        axis_free(a);
        return false;
    }
    for (int i = 0; i < out; i++) {
        const double centre = (i + 0.5) * ratio - 0.5;
        const int first = (int)floor(centre) - a->taps / 2 + 1;
        float *w = a->weight + (size_t)i * (size_t)a->taps, sum = 0.0f;
        for (int t = 0; t < a->taps; t++) {
            w[t] = catmull_rom((float)((first + t - centre) / wide));
            sum += w[t];
        }
        for (int t = 0; t < a->taps; t++) w[t] /= sum;
        a->first[i] = first;
    }
    return true;
}

/* One input row, filtered horizontally into premultiplied floats. */
static void filter_row(float *out, const uint8_t *in, int in_w, int ch, const axis *ax, bool wrap) {
    for (int x = 0; x < ax->n; x++) {
        const float *w = ax->weight + (size_t)x * (size_t)ax->taps;
        float s[4] = { 0, 0, 0, 0 };
        for (int t = 0; t < ax->taps; t++) {
            if (w[t] == 0.0f) continue;
            const uint8_t *p = in + (size_t)place(ax->first[x] + t, in_w, wrap) * (size_t)ch;
            if (ch == 1) {
                s[0] += w[t] * p[0];
                continue;
            }
            const float a = w[t] * (float)p[3] / 255.0f;
            s[0] += a * p[0];
            s[1] += a * p[1];
            s[2] += a * p[2];
            s[3] += a * 255.0f;
        }
        memcpy(out + (size_t)x * (size_t)ch, s, (size_t)ch * sizeof(float));
    }
}

static bool resample(uint8_t *dst, int w, int h, const uint8_t *src, int sw, int sh, int ch, bool wrap) {
    axis ax, ay;
    if (!axis_make(&ax, w, sw)) return false;
    if (!axis_make(&ay, h, sh)) {
        axis_free(&ax);
        return false;
    }
    const size_t row = (size_t)w * (size_t)ch;
    /* Only the input rows that the current output row needs are kept. */
    float *ring = (float *)malloc(row * (size_t)ay.taps * sizeof(float)), *acc = (float *)malloc(row * sizeof(float));
    int *held = (int *)malloc((size_t)ay.taps * sizeof(int));
    const bool ok = ring && acc && held;
    for (int t = 0; ok && t < ay.taps; t++) held[t] = INT32_MIN;
    for (int y = 0; ok && y < h; y++) {
        const float *wt = ay.weight + (size_t)y * (size_t)ay.taps;
        memset(acc, 0, row * sizeof(float));
        for (int t = 0; t < ay.taps; t++) {
            if (wt[t] == 0.0f) continue;
            const int line = ay.first[y] + t, slot = place(line, ay.taps, true);
            float *r = ring + (size_t)slot * row;
            if (held[slot] != line) {
                filter_row(r, src + (size_t)place(line, sh, wrap) * (size_t)sw * (size_t)ch, sw, ch, &ax, wrap);
                held[slot] = line;
            }
            for (size_t i = 0; i < row; i++) acc[i] += wt[t] * r[i];
        }
        uint8_t *o = dst + (size_t)y * row;
        if (ch == 1) {
            for (size_t i = 0; i < row; i++) o[i] = to_byte(acc[i]);
            continue;
        }
        for (size_t i = 0; i < row; i += 4) {
            const float a = acc[i + 3];
            if (a < 0.5f) {
                memset(o + i, 0, 4);
                continue;
            }
            for (size_t c = 0; c < 3; c++) o[i + c] = to_byte(acc[i + c] * 255.0f / a);
            o[i + 3] = to_byte(a);
        }
    }
    free(ring);
    free(acc);
    free(held);
    axis_free(&ax);
    axis_free(&ay);
    return ok;
}

bool ie_image_resize(ie_image *dst, const ie_image *src, int w, int h, bool wrap) {
    if (w == src->w && h == src->h) return ie_image_copy(dst, src);
    if (!ie_image_alloc(dst, w, h)) return false;
    if (resample(dst->px, w, h, src->px, src->w, src->h, 4, wrap)) return true;
    ie_image_free(dst);
    return false;
}

bool ie_mask_resize(uint8_t *dst, int w, int h, const uint8_t *src, int sw, int sh) {
    if (w == sw && h == sh) {
        memcpy(dst, src, (size_t)w * (size_t)h);
        return true;
    }
    return resample(dst, w, h, src, sw, sh, 1, false);
}

/* ---- hole filling ---- */

/* px holds premultiplied colour and weight. Averages known pixels into ever
 * smaller images, then fills unknown ones from the smaller image. */
static bool pull_push(float *px, int w, int h) {
    if (w == 1 && h == 1) return true;
    const int hw = (w + 1) / 2, hh = (h + 1) / 2;
    float *half = (float *)calloc((size_t)hw * (size_t)hh * 4, sizeof(float));
    if (!half) return false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float *d = half + ((size_t)(y / 2) * (size_t)hw + (size_t)(x / 2)) * 4;
            const float *s = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            for (int c = 0; c < 4; c++) d[c] += s[c];
        }
    for (size_t i = 0; i < (size_t)hw * (size_t)hh; i++) {
        float *d = half + i * 4;
        if (d[3] > 1.0f) {
            for (int c = 0; c < 3; c++) d[c] /= d[3];
            d[3] = 1.0f;
        }
    }
    if (!pull_push(half, hw, hh)) {
        free(half);
        return false;
    }
    for (int y = 0; y < h; y++) {
        const float fy = (float)y * 0.5f - 0.25f;
        const int y0 = clampi((int)floorf(fy), 0, hh - 1), y1 = clampi((int)floorf(fy) + 1, 0, hh - 1);
        const float ty = fy - floorf(fy);
        for (int x = 0; x < w; x++) {
            float *d = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            if (d[3] >= 1.0f) continue;
            const float fx = (float)x * 0.5f - 0.25f, tx = fx - floorf(fx), rest = 1.0f - d[3];
            const int x0 = clampi((int)floorf(fx), 0, hw - 1), x1 = clampi((int)floorf(fx) + 1, 0, hw - 1);
            for (size_t c = 0; c < 4; c++) {
                const float a = half[((size_t)y0 * (size_t)hw + (size_t)x0) * 4 + c],
                            b = half[((size_t)y0 * (size_t)hw + (size_t)x1) * 4 + c];
                const float e = half[((size_t)y1 * (size_t)hw + (size_t)x0) * 4 + c],
                            f = half[((size_t)y1 * (size_t)hw + (size_t)x1) * 4 + c];
                d[c] += rest * ((a + (b - a) * tx) * (1.0f - ty) + (e + (f - e) * tx) * ty);
            }
        }
    }
    free(half);
    return true;
}

bool ie_image_fill_holes(ie_image *im, const uint8_t *hole) {
    const size_t n = (size_t)im->w * (size_t)im->h;
    bool any = false;
    for (size_t i = 0; i < n && !any; i++) any = im->px[i * 4 + 3] != 255 || (hole && hole[i] >= 128);
    if (!any) return true;
    float *f = (float *)malloc(n * 4 * sizeof(float));
    if (!f) return false;
    bool known = false;
    for (size_t i = 0; i < n; i++) {
        const float a = hole && hole[i] >= 128 ? 0.0f : (float)im->px[i * 4 + 3] / 255.0f;
        for (size_t c = 0; c < 3; c++) f[i * 4 + c] = a * im->px[i * 4 + c];
        f[i * 4 + 3] = a;
        known = known || a > 0.0f;
    }
    const bool ok = known ? pull_push(f, im->w, im->h) : true;
    for (size_t i = 0; ok && i < n; i++) {
        for (size_t c = 0; c < 3; c++)
            im->px[i * 4 + c] = known ? to_byte(f[i * 4 + c] / (f[i * 4 + 3] > 0.0f ? f[i * 4 + 3] : 1.0f)) : 128;
        im->px[i * 4 + 3] = 255;
    }
    free(f);
    return ok;
}

/* ---- masks and shifting ---- */

/* The ramp follows the distance to the mask's edge. Where the mask is thin,
 * such as a scratch, the ramp gets shorter so that the middle stays solid. The
 * largest distance nearby tells how thick the mask is there. */
bool ie_mask_feather(uint8_t *out, const uint8_t *mask, int w, int h, int radius) {
    const size_t n = (size_t)w * (size_t)h;
    if (radius > 32) radius = 32;
    if (radius <= 0) {
        memcpy(out, mask, n);
        return true;
    }
    const int far_off = radius * 2;
    uint8_t *dist = (uint8_t *)calloc(n, 1), *row = (uint8_t *)malloc(n), *thick = (uint8_t *)malloc(n);
    const bool ok = dist && row && thick;
    if (ok) {
        /* City-block distance in two sweeps, capped. The image border is not an edge. */
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const size_t i = (size_t)y * (size_t)w + (size_t)x;
                int d = mask[i] ? far_off : 0;
                if (x > 0 && dist[i - 1] + 1 < d) d = dist[i - 1] + 1;
                if (y > 0 && dist[i - (size_t)w] + 1 < d) d = dist[i - (size_t)w] + 1;
                dist[i] = (uint8_t)d;
            }
        for (int y = h - 1; y >= 0; y--)
            for (int x = w - 1; x >= 0; x--) {
                const size_t i = (size_t)y * (size_t)w + (size_t)x;
                int d = dist[i];
                if (x < w - 1 && dist[i + 1] + 1 < d) d = dist[i + 1] + 1;
                if (y < h - 1 && dist[i + (size_t)w] + 1 < d) d = dist[i + (size_t)w] + 1;
                dist[i] = (uint8_t)d;
            }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t *line = dist + (size_t)y * (size_t)w;
                const int from = x > radius ? x - radius : 0, to = x + radius < w ? x + radius : w - 1;
                uint8_t most = 0;
                for (int j = from; j <= to && line[x]; j++)
                    if (line[j] > most) most = line[j];
                row[(size_t)y * (size_t)w + (size_t)x] = most;
            }
        for (int y = 0; y < h; y++) {
            const int from = y > radius ? y - radius : 0, to = y + radius < h ? y + radius : h - 1;
            uint8_t *line = thick + (size_t)y * (size_t)w;
            memset(line, 0, (size_t)w);
            for (int j = from; j <= to; j++) {
                const uint8_t *other = row + (size_t)j * (size_t)w;
                for (int x = 0; x < w; x++)
                    if (other[x] > line[x]) line[x] = other[x];
            }
        }
        for (size_t i = 0; i < n; i++) {
            const int ramp = 1 + thick[i] / 2 < radius ? 1 + thick[i] / 2 : radius;
            out[i] = (uint8_t)(mask[i] * (dist[i] < ramp ? dist[i] : ramp) / ramp);
        }
    }
    free(dist);
    free(row);
    free(thick);
    return ok;
}

bool ie_image_roll(ie_image *dst, const ie_image *src, int dx, int dy) {
    return ie_image_window(dst, src, -dx, -dy, src->w, src->h, true);
}
