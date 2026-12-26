/* SPDX-License-Identifier: MIT */
/* Pictures whose numbers are in proportion to light, and may go beyond white:
 * OpenEXR, through TinyEXR, and Radiance RGBE. Reading the latter is stb's work;
 * writing follows Greg Ward's description of the format ("Real Pixels", Graphics
 * Gems II, and the file format notes that come with Radiance). */
#include "ie/ie_platform.h"
#include "formats.h"

#include "exr_vendor.h"
#include "ie/ie_composite.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

/* ---- light and the numbers of a document ---- */

static float kept(float v) { /* a NaN fails both comparisons */
    return v > -IE_F32_MOST ? (v < IE_F32_MOST ? v : IE_F32_MOST) : v < 0.0f ? -IE_F32_MOST : 0.0f;
}

/* A picture of floats a piece at a time, on every core. */
#define LIGHT_PIECE 65536
typedef struct light_job {
    float *px;
    size_t n;
} light_job;

static size_t light_piece(const light_job *j, int i, float **px) {
    const size_t from = (size_t)i * LIGHT_PIECE;
    *px = j->px + from * 4;
    return j->n - from < LIGHT_PIECE ? j->n - from : LIGHT_PIECE;
}

static void light_all(float *px, size_t n, ie_parallel_fn work) {
    light_job j = { px, n };
    ie_parallel((int)((n + LIGHT_PIECE - 1) / LIGHT_PIECE), work, &j);
}

static void from_piece(void *user, int i) {
    float *px;
    for (size_t k = light_piece((const light_job *)user, i, &px); k; k--, px += 4) {
        px[3] = px[3] > 0.0f ? (px[3] < 1.0f ? px[3] : 1.0f) : 0.0f;
        for (int c = 0; c < 3; c++) px[c] = px[3] > 0.0f ? kept(ie_linear_to_srgb_quick(px[c])) : 0.0f;
    }
}

static void to_piece(void *user, int i) {
    float *px;
    for (size_t k = light_piece((const light_job *)user, i, &px); k; k--, px += 4)
        for (int c = 0; c < 3; c++) px[c] = ie_srgb_to_linear_quick(px[c]);
}

void fmt_from_light(float *px, size_t n) { light_all(px, n, from_piece); }

bool fmt_light_open(fmt_light *l, const ie_profile *p) {
    memset(l, 0, sizeof *l);
    l->icc = ie_profile_with_curve(p, true);
    if (!l->icc) l->icc = ie_profile_with_curve(NULL, true);
    if (l->icc && p) l->c = ie_convert_new(p, IE_FMT_RGBA32F, l->icc, IE_FMT_RGBA32F, IE_INTENT_RELATIVE, false);
    if (l->icc && (l->c || !p)) return true;
    fmt_light_close(l);
    return false;
}

void fmt_light_rows(const fmt_light *l, float *px, size_t n) {
    float line[256 * 4];
    for (size_t k; l->c && n; n -= k, px += k * 4) {
        k = n < 256 ? n : 256;
        memcpy(line, px, k * 16);
        ie_convert_row(l->c, px, line, k);
    }
    if (!l->c && n) light_all(px, n, to_piece);
}

void fmt_light_close(fmt_light *l) {
    ie_convert_free(l->c);
    ie_profile_unref(l->icc);
    memset(l, 0, sizeof *l);
}

/* ---- OpenEXR ---- */

bool exr_is(const uint8_t *d, size_t n) { return n >= 8 && !memcmp(d, "\x76\x2f\x31\x01", 4); }

bool exr_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e) {
    static const float SRGB[8] = { 0.64f, 0.33f, 0.30f, 0.60f, 0.15f, 0.06f, 0.3127f, 0.3290f };
    exr_picture p;
    if (!exr_load(data, len, IE_DOC_MAX_SIDE, IE_DOC_MAX_PIXELS, &p, e.text, e.len)) return false;
    const size_t n = (size_t)p.w * (size_t)p.h;
    for (size_t i = 0; p.alpha && i < n; i++) {
        float *q = p.px + i * 4;
        if (q[3] > 0.0f && q[3] < 1.0f)
            for (int c = 0; c < 3; c++) q[c] /= q[3];
    }
    fmt_from_light(p.px, n);
    float off = 0;
    for (int i = 0; p.primaries && i < 8; i++) off = fmaxf(off, fabsf(p.xy[i] - SRGB[i]));
    if (off > 0.001f) {
        ie_profile *own = ie_profile_from_primaries(p.xy, false, "Primaries of the EXR file");
        if (own && !ie_profile_is_srgb(own))
            im->profile = own;
        else
            ie_profile_unref(own);
    }
    im->px = (uint8_t *)p.px;
    im->fmt = IE_FMT_RGBA32F;
    im->w = p.w;
    im->h = p.h;
    if (p.more) {
        im->simplified = true;
        fmt_note(im, "Only its picture was opened. It holds other channels or layers too.");
    }
    return true;
}

bool exr_encode(const float *px, int w, int h, ie_buf *out) {
    const size_t n = (size_t)w * (size_t)h;
    float *all = (float *)malloc(n * 16), *plane[4];
    if (!all) return false;
    for (int c = 0; c < 4; c++) plane[c] = all + n * (size_t)c;
    for (size_t i = 0; i < n; i++) {
        const float a = px[i * 4 + 3];
        for (int c = 0; c < 3; c++) plane[c][i] = px[i * 4 + (size_t)c] * a;
        plane[3][i] = a;
    }
    size_t len = 0;
    unsigned char *b = exr_save(plane, w, h, &len);
    free(all);
    if (b) ie_buf_append(out, b, len);
    free(b);
    return b != NULL && !out->failed;
}

/* ---- Radiance ---- */

bool hdr_is(const uint8_t *d, size_t n) {
    return n >= 11 && (!memcmp(d, "#?RADIANCE\n", 11) || !memcmp(d, "#?RGBE\n", 7));
}

bool hdr_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e) {
    int comp;
    if (len > INT_MAX || !stbi_info_from_memory(data, (int)len, &im->w, &im->h, &comp))
        return fmt_fail(e, "The HDR image is damaged, or of a kind that is not supported.");
    if (!fmt_size_ok(im->w, im->h, e)) return false;
    if ((size_t)im->w * (size_t)im->h / 64 > len) /* no more than 127 equal values become two bytes */
        return fmt_fail(e, "The image is damaged: most of it is missing.");
    float *px = stbi_loadf_from_memory(data, (int)len, &im->w, &im->h, &comp, 4);
    if (!px) return fmt_fail(e, "The HDR image is damaged.");
    fmt_from_light(px, (size_t)im->w * (size_t)im->h);
    im->px = (uint8_t *)px;
    im->fmt = IE_FMT_RGBA32F;
    return true;
}

/* Runs of equal bytes, or up to 128 different ones. */
static size_t pack(const uint8_t *s, size_t n, uint8_t *o) {
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        size_t run = 1;
        while (i + run < n && run < 127 && s[i + run] == s[i]) run++;
        if (run >= 3) {
            o[k++] = (uint8_t)(128 + run);
            o[k++] = s[i];
            i += run;
            continue;
        }
        const size_t from = i;
        while (i < n && i - from < 128 && !(i + 2 < n && s[i] == s[i + 1] && s[i] == s[i + 2])) i++;
        o[k++] = (uint8_t)(i - from);
        memcpy(o + k, s + from, i - from);
        k += i - from;
    }
    return k;
}

bool hdr_encode(const float *px, int w, int h, ie_buf *out) {
    char head[96];
    const int hn = snprintf(head, sizeof head, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n", h, w);
    ie_buf_append(out, head, (size_t)hn);
    const size_t n = (size_t)w;
    uint8_t *plane = (uint8_t *)malloc(n * 4), *line = (uint8_t *)malloc(n * 8 + 16);
    for (int y = 0; plane && line && y < h; y++) {
        for (size_t x = 0; x < n; x++, px += 4) {
            float c[3], most = 0;
            for (int k = 0; k < 3; k++) {
                c[k] = px[k] * px[3] + (1.0f - px[3]); /* no alpha in these: on white */
                c[k] = c[k] > 0.0f ? c[k] : 0.0f;
                most = fmaxf(most, c[k]);
            }
            int exponent = 0;
            const float scale = most > 1e-32f ? frexpf(most, &exponent) * 256.0f / most : 0.0f;
            for (size_t k = 0; k < 3; k++) plane[k * n + x] = (uint8_t)(c[k] * scale);
            plane[3 * n + x] = scale > 0.0f ? (uint8_t)(exponent + 128) : 0;
        }
        if (w < 8 || w > 32767) { /* too narrow or wide for run lengths */
            for (size_t x = 0; x < n * 4; x++) line[x] = plane[x % 4 * n + x / 4];
            ie_buf_append(out, line, n * 4);
            continue;
        }
        const uint8_t start[4] = { 2, 2, (uint8_t)(w >> 8), (uint8_t)w };
        ie_buf_append(out, start, 4);
        for (size_t k = 0; k < 4; k++) ie_buf_append(out, line, pack(plane + k * n, n, line));
    }
    const bool ok = plane && line && !out->failed;
    free(plane);
    free(line);
    return ok;
}
