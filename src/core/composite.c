/* SPDX-License-Identifier: MIT */
/* The common blend formulas follow the W3C "Compositing and Blending Level 1"
 * specification and Adobe's published "PDF Blend Modes: Addendum". The ones
 * marked as designed for this editor are our own. All are applied to
 * premultiplied colour:
 *   co = cs*(1 - ab) + cb*(1 - as) + as*ab*B(Cb, Cs)
 *   ao = as + ab*(1 - as)
 * where Cb, Cs are the un-premultiplied colours. */
#include "ie/ie_composite.h"

#include <math.h>
#include <string.h>

float ie_srgb_to_linear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }

float ie_linear_to_srgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f; }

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
        for (int i = 0; i < 65536; i++) lut[i] = (uint8_t)lrintf(ie_linear_to_srgb((float)i / 65535.0f) * 255.0f);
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

/* ---- blend functions ----
 * Straight colours from 0 to 1: b is what is below, s the layer on top. */

static float dodge(float b, float s) { return b <= 0.0f ? 0.0f : b >= 1.0f - s ? 1.0f : b / (1.0f - s); }
static float burn(float b, float s) { return b >= 1.0f ? 1.0f : 1.0f - b >= s ? 0.0f : 1.0f - (1.0f - b) / s; }
static float hard_light(float b, float s) {
    return s <= 0.5f ? b * 2.0f * s : b + (2.0f * s - 1.0f) - b * (2.0f * s - 1.0f);
}
static float soft_light(float b, float s) {
    if (s <= 0.5f) return b - (1.0f - 2.0f * s) * b * (1.0f - b);
    const float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : sqrtf(b);
    return b + (2.0f * s - 1.0f) * (d - b);
}

/* The next three were designed for this editor. */

/* Length of (a, b) in the 3-norm: like the larger of the two, but without the
 * hard edge where they cross. Black changes nothing. */
static float soft_max(float a, float b) { return cbrtf(a * a * a + b * b * b); }

/* Up to two stops darker or brighter around middle grey. Brightening works on
 * the distance to white, so highlights are compressed and never cut off. */
static float exposure(float b, float s) {
    const float gain = exp2f(4.0f * s - 2.0f);
    return gain <= 1.0f ? b * gain : 1.0f - powf(1.0f - b, gain);
}

/* An S-curve through black, middle and white; its slope in the middle runs from
 * 1/4 to 4 around middle grey. */
static float contrast(float b, float s) {
    const float k = exp2f(4.0f * s - 2.0f), p = powf(b, k), q = powf(1.0f - b, k);
    return p / (p + q);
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
    const uint32_t at = bits - (118u << 23); /* 118 is the exponent of 2^-9 */
    const uint32_t i = at >> 15;
    return (uint16_t)(lut[i] + (lut[i + 1] - lut[i]) * ((float)(at & 0x7FFF) / 32768.0f));
}

/* x to a fixed power: 2^e and the middle of one of 128 pieces of 1..2 come from
 * tables, and four terms of the series for (1 + r)^p, |r| < 1/256, do the rest. */
typedef struct power {
    float e[256], m[128], k1, k2, k3;
} power;
static power g_decode, g_encode;
static float g_middle[128]; /* 1 / the middle of each piece */

static void power_make(power *t, double p) {
    for (int i = 0; i < 256; i++) t->e[i] = (float)pow(2.0, (i - 127) * p);
    for (int i = 0; i < 128; i++) t->m[i] = (float)pow(1.0 + (i + 0.5) / 128.0, p);
    t->k1 = (float)p;
    t->k2 = (float)(p * (p - 1.0) / 2.0);
    t->k3 = (float)(p * (p - 1.0) * (p - 2.0) / 6.0);
}

static inline float power_of(const power *t, float x) { /* x > 0 */
    uint32_t bits;
    memcpy(&bits, &x, 4);
    const uint32_t at = bits >> 16 & 127, one = (bits & 0x7FFFFF) | 0x3F800000;
    float m;
    memcpy(&m, &one, 4);
    const float r = (m - (1.0f + ((float)at + 0.5f) / 128.0f)) * g_middle[at];
    const float s = t->m[at] * t->e[bits >> 23 & 255];
    return s + s * (r * (t->k1 + r * (t->k2 + r * t->k3)));
}

static void curves_ready(void) {
    static bool ready = false;
    if (ready) return;
    for (int i = 0; i < 128; i++) g_middle[i] = (float)(1.0 / (1.0 + (i + 0.5) / 128.0));
    power_make(&g_decode, 2.4);
    power_make(&g_encode, 1.0 / 2.4);
    ready = true;
}

void ie_rgba32f_to_linear(float *dst, const float *src, size_t npix) {
    curves_ready();
    for (size_t i = 0; i < npix; i++, dst += 4, src += 4) {
        const float a = src[3];
        for (int c = 0; c < 3; c++) {
            const float v = src[c];
            dst[c] = !(a > 0.0f)     ? 0.0f
                     : v <= 0.04045f ? v / 12.92f * a
                                     : power_of(&g_decode, (v + 0.055f) / 1.055f) * a;
        }
        dst[3] = a;
    }
}

void ie_linear_to_rgba32f(float *dst, const float *src, size_t npix) {
    curves_ready();
    for (size_t i = 0; i < npix; i++, dst += 4, src += 4) {
        const float a = src[3];
        if (!(a > 0.0f)) {
            memset(dst, 0, 4 * sizeof *dst);
            continue;
        }
        for (int c = 0; c < 3; c++) {
            const float u = src[c] / a;
            /* A NaN fails every comparison and becomes 0. */
            const float v = u > 0.0031308f ? 1.055f * power_of(&g_encode, u) - 0.055f : u * 12.92f;
            dst[c] = v > -IE_F32_MOST ? (v < IE_F32_MOST ? v : IE_F32_MOST) : v < 0.0f ? -IE_F32_MOST : 0.0f;
        }
        dst[3] = a < 1.0f ? a : 1.0f;
    }
}

float ie_srgb_to_linear_quick(float v) {
    if (!(v > 0.04045f && v < 1e6f)) return ie_srgb_to_linear(v);
    curves_ready();
    return power_of(&g_decode, (v + 0.055f) / 1.055f);
}

float ie_linear_to_srgb_quick(float v) {
    if (!(v > 0.0031308f && v < 1e6f)) return ie_linear_to_srgb(v);
    curves_ready();
    return 1.055f * power_of(&g_encode, v) - 0.055f;
}

void ie_composite_prepare(void) {
    (void)ie_srgb8_to_linear_table();
    (void)ie_linear_to_srgb8_table();
    (void)ie_srgb16_to_linear_table();
    (void)ie_linear_to_srgb16(0.5f);
    curves_ready();
}

void ie_rgba_convert(ie_format to, void *dst, ie_format from, const void *src, size_t npix) {
    if (to == from) {
        memcpy(dst, src, npix * ie_format_bpp(to));
        return;
    }
    if (to == IE_FMT_RGBA32F) {
        float *o = (float *)dst;
        if (from == IE_FMT_RGBA16)
            for (size_t i = 0; i < npix * 4; i++) o[i] = (float)((const uint16_t *)src)[i] / 65535.0f;
        else
            for (size_t i = 0; i < npix * 4; i++) o[i] = (float)((const uint8_t *)src)[i] / 255.0f;
        return;
    }
    if (from == IE_FMT_RGBA32F) {
        const float *s = (const float *)src, top = to == IE_FMT_RGBA16 ? 65535.0f : 255.0f;
        for (size_t i = 0; i < npix * 4; i++) {
            const float v = (s[i] > 0.0f ? (s[i] < 1.0f ? s[i] : 1.0f) : 0.0f) * top + 0.5f;
            if (to == IE_FMT_RGBA16)
                ((uint16_t *)dst)[i] = (uint16_t)v;
            else
                ((uint8_t *)dst)[i] = (uint8_t)v;
        }
        return;
    }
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
        const uint32_t r = (uint32_t)(ie_noise(x + (int)i, y) * 257.0f); /* 0 to 256 */
        for (int c = 0; c < 4; c++) dst[c] = (uint8_t)((src[c] + r) / 257u);
    }
}

void ie_rgba_dither(uint8_t *dst, ie_format from, const void *src, size_t npix, int x, int y) {
    if (from == IE_FMT_RGBA16) {
        ie_rgba16_dither(dst, (const uint16_t *)src, npix, x, y);
        return;
    }
    if (from == IE_FMT_RGBA8) {
        memcpy(dst, src, npix * 4);
        return;
    }
    uint16_t fine[64 * 4];
    for (size_t n; npix; npix -= n, x += (int)n, dst += n * 4, src = (const float *)src + n * 4) {
        n = npix < 64 ? npix : 64;
        ie_rgba_convert(IE_FMT_RGBA16, fine, from, src, n);
        ie_rgba16_dither(dst, fine, n, x, y);
    }
}

static float blend_channel(ie_blend mode, float cb, float cs) {
    switch (mode) {
    case IE_BLEND_MULTIPLY: return cb * cs;
    case IE_BLEND_SCREEN: return cb + cs - cb * cs;
    case IE_BLEND_OVERLAY: return hard_light(cs, cb);
    case IE_BLEND_DARKEN: return cb < cs ? cb : cs;
    case IE_BLEND_LIGHTEN: return cb > cs ? cb : cs;
    case IE_BLEND_COLOUR_DODGE: return dodge(cb, cs);
    case IE_BLEND_COLOUR_BURN: return burn(cb, cs);
    case IE_BLEND_HARD_LIGHT: return hard_light(cb, cs);
    case IE_BLEND_SOFT_LIGHT: return soft_light(cb, cs);
    case IE_BLEND_DIFFERENCE: return fabsf(cb - cs);
    case IE_BLEND_EXCLUSION: return cb + cs - 2.0f * cb * cs;
    case IE_BLEND_LINEAR_BURN: return clamp01(cb + cs - 1.0f);
    case IE_BLEND_ADD: return clamp01(cb + cs);
    case IE_BLEND_VIVID_LIGHT: return cs <= 0.5f ? burn(cb, 2.0f * cs) : dodge(cb, 2.0f * cs - 1.0f);
    case IE_BLEND_LINEAR_LIGHT: return clamp01(cb + 2.0f * cs - 1.0f);
    case IE_BLEND_PIN_LIGHT: return cs <= 0.5f ? fminf(cb, 2.0f * cs) : fmaxf(cb, 2.0f * cs - 1.0f);
    case IE_BLEND_HARD_MIX: return cb + cs >= 1.0f - 1e-5f ? 1.0f : 0.0f;
    case IE_BLEND_SUBTRACT: return clamp01(cb - cs);
    case IE_BLEND_DIVIDE: return cb <= 0.0f ? 0.0f : cb >= cs ? 1.0f : cb / cs;
    case IE_BLEND_SOFT_DARKEN: return clamp01(1.0f - soft_max(1.0f - cb, 1.0f - cs));
    case IE_BLEND_SOFT_LIGHTEN: return clamp01(soft_max(cb, cs));
    case IE_BLEND_EXPOSURE: return exposure(cb, cs);
    case IE_BLEND_CONTRAST: return contrast(cb, cs);
    case IE_BLEND_NORMAL:
    default: return cs;
    }
}

/* ---- blend functions that look at the whole colour ---- */

static float lum(const float c[3]) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }
static float sat(const float c[3]) { return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2])); }

/* Move c towards the grey g until every channel is within 0..1. */
static void into_range(float c[3], float g) {
    const float lo = fminf(c[0], fminf(c[1], c[2])), hi = fmaxf(c[0], fmaxf(c[1], c[2]));
    float k = 1.0f;
    if (lo < 0.0f) k = g / (g - lo);
    if (hi > 1.0f) k = fminf(k, (1.0f - g) / (hi - g));
    for (int i = 0; i < 3; i++) c[i] = clamp01(g + (c[i] - g) * k);
}
static void set_lum(float c[3], float l) {
    const float d = l - lum(c);
    for (int i = 0; i < 3; i++) c[i] += d;
    into_range(c, l);
}
static void set_sat(float c[3], float s) {
    const float lo = fminf(c[0], fminf(c[1], c[2])), range = sat(c);
    for (int i = 0; i < 3; i++) c[i] = range > 0.0f ? (c[i] - lo) * s / range : 0.0f;
}

/* Oklab, a colour space where equal steps look equal, from Bjorn Ottosson's
 * published definition. Takes and gives linear light. */
static void to_oklab(const float c[3], float lab[3]) {
    const float l = cbrtf(0.4122214708f * c[0] + 0.5363325363f * c[1] + 0.0514459929f * c[2]);
    const float m = cbrtf(0.2119034982f * c[0] + 0.6806995451f * c[1] + 0.1073969566f * c[2]);
    const float s = cbrtf(0.0883024619f * c[0] + 0.2817188376f * c[1] + 0.6299787005f * c[2]);
    lab[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    lab[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    lab[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}
static void from_oklab(const float lab[3], float c[3]) {
    float l = lab[0] + 0.3963377774f * lab[1] + 0.2158037573f * lab[2];
    float m = lab[0] - 0.1055613458f * lab[1] - 0.0638541728f * lab[2];
    float s = lab[0] - 0.0894841775f * lab[1] - 1.2914855480f * lab[2];
    l = l * l * l;
    m = m * m * m;
    s = s * s * s;
    c[0] = 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    c[1] = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    c[2] = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

/* Also designed for this editor: the same ideas as Multiply, Colour and
 * Luminosity, but with the lightness the eye sees. */
static void perceptual(ie_blend mode, const float cb[3], const float cs[3], float out[3]) {
    float b[3], s[3];
    to_oklab(cb, b);
    to_oklab(cs, s);
    if (mode == IE_BLEND_SHADE) { /* scaling all of Oklab is a plain factor in linear light */
        const float k = clamp01(s[0]);
        for (int i = 0; i < 3; i++) out[i] = cb[i] * k * k * k;
        return;
    }
    const float mix[3] = { mode == IE_BLEND_TINT ? b[0] : s[0], mode == IE_BLEND_TINT ? s[1] : b[1],
                           mode == IE_BLEND_TINT ? s[2] : b[2] };
    const float grey = clamp01(mix[0]);
    from_oklab(mix, out);
    into_range(out, grey * grey * grey);
}

static void blend_colour(ie_blend mode, bool encoded, const float cb[3], const float cs[3], float out[3]) {
    float t[3];
    switch (mode) {
    case IE_BLEND_HUE:
        memcpy(out, cs, sizeof t);
        set_sat(out, sat(cb));
        set_lum(out, lum(cb));
        break;
    case IE_BLEND_SATURATION:
        memcpy(out, cb, sizeof t);
        set_sat(out, sat(cs));
        set_lum(out, lum(cb));
        break;
    case IE_BLEND_COLOUR:
        memcpy(out, cs, sizeof t);
        set_lum(out, lum(cb));
        break;
    case IE_BLEND_LUMINOSITY:
        memcpy(out, cb, sizeof t);
        set_lum(out, lum(cs));
        break;
    case IE_BLEND_DARKER_COLOUR: memcpy(out, lum(cs) < lum(cb) ? cs : cb, sizeof t); break;
    case IE_BLEND_LIGHTER_COLOUR: memcpy(out, lum(cs) > lum(cb) ? cs : cb, sizeof t); break;
    default:
        if (!encoded) {
            perceptual(mode, cb, cs, out);
            break;
        }
        for (int i = 0; i < 3; i++) {
            t[i] = ie_srgb_to_linear(cb[i]);
            out[i] = ie_srgb_to_linear(cs[i]);
        }
        float r[3];
        perceptual(mode, t, out, r);
        for (int i = 0; i < 3; i++) out[i] = ie_linear_to_srgb(r[i]);
        break;
    }
}

static bool whole_colour(ie_blend mode) {
    switch (mode) {
    case IE_BLEND_HUE:
    case IE_BLEND_SATURATION:
    case IE_BLEND_COLOUR:
    case IE_BLEND_LUMINOSITY:
    case IE_BLEND_DARKER_COLOUR:
    case IE_BLEND_LIGHTER_COLOUR:
    case IE_BLEND_SHADE:
    case IE_BLEND_TINT:
    case IE_BLEND_TONE: return true;
    default: return false;
    }
}

/* Evenly spread over 0 <= v < 1 and always the same for a place. */
static float grain(uint32_t x, uint32_t y) {
    uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u;
    h = (h ^ h >> 15) * 0x2C1B3C6Du;
    h = (h ^ h >> 12) * 0x297A2D39u;
    h ^= h >> 15;
    return (float)(h >> 8) / 16777216.0f;
}

/* Modes that work the same above white. */
static bool unlimited(ie_blend mode) {
    switch (mode) {
    case IE_BLEND_MULTIPLY:
    case IE_BLEND_DARKEN:
    case IE_BLEND_LIGHTEN:
    case IE_BLEND_DIFFERENCE:
    case IE_BLEND_ADD:
    case IE_BLEND_SUBTRACT:
    case IE_BLEND_DARKER_COLOUR:
    case IE_BLEND_LIGHTER_COLOUR: return true;
    default: return false;
    }
}

static void composite(float *dst, const float *src, size_t npix, ie_blend mode, float opacity, bool encoded, int y,
                      bool hdr) {
    const bool open = hdr && unlimited(mode);
    const bool whole = whole_colour(mode);
    for (size_t i = 0; i < npix; i++) {
        float *d = dst + i * 4;
        const float *s = src + i * 4;
        const float as = s[3] * opacity, ab = d[3];
        if (as <= 0.0f) continue;
        if (mode == IE_BLEND_NORMAL) {
            const float k = 1.0f - as;
            for (int c = 0; c < 3; c++) d[c] = s[c] * opacity + d[c] * k;
        } else if (mode == IE_BLEND_DISSOLVE) { /* all of the pixel or nothing */
            if (as <= grain((uint32_t)i, (uint32_t)y)) continue;
            for (int c = 0; c < 3; c++) d[c] = s[c] / s[3];
            d[3] = 1.0f;
            continue;
        } else {
            float Cs[3], Cb[3], B[3], over[3] = { 0.0f, 0.0f, 0.0f };
            for (int c = 0; c < 3; c++) {
                Cs[c] = s[c] / s[3];
                Cb[c] = ab > 0.0f ? d[c] / ab : 0.0f;
                if (open) {
                    Cs[c] = fmaxf(Cs[c], 0.0f);
                    Cb[c] = fmaxf(Cb[c], 0.0f);
                    continue;
                }
                if (hdr) over[c] = fmaxf(Cb[c] - 1.0f, 0.0f);
                Cs[c] = clamp01(Cs[c]);
                Cb[c] = clamp01(Cb[c]);
            }
            if (open && mode == IE_BLEND_ADD)
                for (int c = 0; c < 3; c++) B[c] = Cb[c] + Cs[c];
            else if (open && mode == IE_BLEND_SUBTRACT)
                for (int c = 0; c < 3; c++) B[c] = fmaxf(Cb[c] - Cs[c], 0.0f);
            else if (whole)
                blend_colour(mode, encoded, Cb, Cs, B);
            else
                for (int c = 0; c < 3; c++) B[c] = blend_channel(mode, Cb[c], Cs[c]);
            for (int c = 0; c < 3; c++) B[c] += over[c];
            for (int c = 0; c < 3; c++) d[c] = s[c] * opacity * (1.0f - ab) + d[c] * (1.0f - as) + as * ab * B[c];
        }
        d[3] = as + ab * (1.0f - as);
    }
}

void ie_composite_row(float *dst, const float *src, size_t npix, ie_blend mode, float opacity, bool encoded, int y) {
    composite(dst, src, npix, mode, opacity, encoded, y, false);
}

void ie_composite_row_hdr(float *dst, const float *src, size_t npix, ie_blend mode, float opacity, bool encoded,
                          int y) {
    composite(dst, src, npix, mode, opacity, encoded, y, true);
}

void ie_composite_span(float *dst, const float *src, size_t npix, ie_blend mode, float opacity) {
    ie_composite_row(dst, src, npix, mode, opacity, false, 0);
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
