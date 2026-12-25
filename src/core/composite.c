/* SPDX-License-Identifier: MIT */
/* Blend formulas follow the W3C "Compositing and Blending Level 1"
 * specification, applied to premultiplied colour:
 *   co = cs*(1 - ab) + cb*(1 - as) + as*ab*B(Cb, Cs)
 *   ao = as + ab*(1 - as)
 * where Cb, Cs are the un-premultiplied colours. */
#include "ie/ie_composite.h"

#include <math.h>
#include <string.h>

float ie_srgb_to_linear(float v) {
    return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

float ie_linear_to_srgb(float v) {
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

/* Lookup tables, filled on first use. The first call must not race with
 * another; ie_doc_new makes it before any document exists. The 65536-entry
 * inverse is fine enough to return every 8-bit value unchanged. */
const float *ie_srgb8_to_linear_table(void) {
    static float lut[256];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 256; i++) lut[i] = ie_srgb_to_linear((float)i / 255.0f);
        ready = true;
    }
    return lut;
}

const uint8_t *ie_linear_to_srgb8_table(void) {
    static uint8_t lut[65536];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 65536; i++)
            lut[i] = (uint8_t)lrintf(ie_linear_to_srgb((float)i / 65535.0f) * 255.0f);
        ready = true;
    }
    return lut;
}

void ie_rgba8_to_f32(float *dst, const uint8_t *src, size_t npix) {
    const float *lut = ie_srgb8_to_linear_table();
    for (size_t i = 0; i < npix; i++) {
        float a = (float)src[i * 4 + 3] / 255.0f;
        dst[i * 4 + 0] = lut[src[i * 4 + 0]] * a;
        dst[i * 4 + 1] = lut[src[i * 4 + 1]] * a;
        dst[i * 4 + 2] = lut[src[i * 4 + 2]] * a;
        dst[i * 4 + 3] = a;
    }
}

void ie_f32_to_rgba8(uint8_t *dst, const float *src, size_t npix) {
    const uint8_t *enc = ie_linear_to_srgb8_table();
    for (size_t i = 0; i < npix; i++) {
        float a = clamp01(src[i * 4 + 3]);
        for (int c = 0; c < 3; c++) {
            float v = a > 0.0f ? clamp01(src[i * 4 + (size_t)c] / a) : 0.0f;
            dst[i * 4 + (size_t)c] = enc[(int)(v * 65535.0f + 0.5f)];
        }
        dst[i * 4 + 3] = (uint8_t)lrintf(a * 255.0f);
    }
}

const float *ie_srgb16_to_linear_table(void) {
    static float lut[65536];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 65536; i++) lut[i] = ie_srgb_to_linear((float)i / 65535.0f);
        ready = true;
    }
    return lut;
}

/* Straight lines between points spaced like floats are: 256 to each doubling,
 * from 2^-9 up. That is within 0.05 of a step of the exact curve; what is
 * darker lies on the curve's own straight part. */
#define ENC_SEGS (9 * 256)
uint16_t ie_linear_to_srgb16(float v) {
    static float lut[ENC_SEGS + 1];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i <= ENC_SEGS; i++)
            lut[i] = ie_linear_to_srgb(ldexpf(1.0f + (float)(i & 255) / 256.0f, (i >> 8) - 9)) * 65535.0f + 0.5f;
        ready = true;
    }
    if (!(v > 0.0031308f)) return v > 0.0f ? (uint16_t)(v * (12.92f * 65535.0f) + 0.5f) : 0;
    if (v >= 1.0f) return 65535;
    uint32_t bits;
    memcpy(&bits, &v, 4);
    const uint32_t at = bits - (118u << 23);                 /* 118 is the exponent of 2^-9 */
    const uint32_t i = at >> 15;
    return (uint16_t)(lut[i] + (lut[i + 1] - lut[i]) * ((float)(at & 0x7FFF) / 32768.0f));
}

void ie_rgba_convert(ie_format to, void *dst, ie_format from, const void *src, size_t npix) {
    if (to == from) { memcpy(dst, src, npix * ie_format_bpp(to)); return; }
    if (to == IE_FMT_RGBA16) {
        const uint8_t *s = (const uint8_t *)src;
        uint16_t *o = (uint16_t *)dst;
        for (size_t i = 0; i < npix * 4; i++) o[i] = ie_to16(s[i]);
    } else {
        const uint16_t *s = (const uint16_t *)src;
        uint8_t *o = (uint8_t *)dst;
        for (size_t i = 0; i < npix * 4; i++) o[i] = ie_to8(s[i]);
    }
}

void ie_rgba16_dither(uint8_t *dst, const uint16_t *src, size_t npix, int x, int y) {
    for (size_t i = 0; i < npix; i++, dst += 4, src += 4) {
        const uint32_t r = (uint32_t)(ie_noise(x + (int)i, y) * 257.0f);      /* 0 to 256 */
        for (int c = 0; c < 4; c++) dst[c] = (uint8_t)((src[c] + r) / 257u);
    }
}

static float blend_channel(ie_blend mode, float cb, float cs) {
    switch (mode) {
    case IE_BLEND_MULTIPLY: return cb * cs;
    case IE_BLEND_SCREEN:   return cb + cs - cb * cs;
    case IE_BLEND_OVERLAY:  /* HardLight with the layers swapped */
        return cb <= 0.5f ? cs * 2.0f * cb
                          : cs + (2.0f * cb - 1.0f) - cs * (2.0f * cb - 1.0f);
    case IE_BLEND_DARKEN:   return cb < cs ? cb : cs;
    case IE_BLEND_LIGHTEN:  return cb > cs ? cb : cs;
    case IE_BLEND_NORMAL:
    default:                return cs;
    }
}

void ie_composite_span(float *dst, const float *src, size_t npix,
                       ie_blend mode, float opacity) {
    for (size_t i = 0; i < npix; i++) {
        float *d = dst + i * 4;
        const float *s = src + i * 4;
        const float as = s[3] * opacity, ab = d[3];
        if (as <= 0.0f) continue;
        if (mode == IE_BLEND_NORMAL) {
            const float k = 1.0f - as;
            for (int c = 0; c < 3; c++) d[c] = s[c] * opacity + d[c] * k;
        } else {
            for (int c = 0; c < 3; c++) {
                const float cs = s[c] * opacity, cb = d[c];
                const float Cs = cs / as;
                const float Cb = ab > 0.0f ? cb / ab : 0.0f;
                d[c] = cs * (1.0f - ab) + cb * (1.0f - as) + as * ab * blend_channel(mode, Cb, Cs);
            }
        }
        d[3] = as + ab * (1.0f - as);
    }
}

bool ie_rgba8_on_white(uint8_t *px, size_t npix) {
    bool any = false;
    for (size_t i = 0; i < npix; i++) {
        if (px[i * 4 + 3] == 255) continue;
        any = true;
        float a[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, b[4];
        ie_rgba8_to_f32(b, px + i * 4, 1);
        ie_composite_span(a, b, 1, IE_BLEND_NORMAL, 1.0f);
        ie_f32_to_rgba8(px + i * 4, a, 1);
    }
    return any;
}
