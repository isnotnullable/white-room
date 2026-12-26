/* SPDX-License-Identifier: MIT */
#ifndef IE_COMPOSITE_H
#define IE_COMPOSITE_H

#include "ie_tile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How a layer's colour combines with what is below it. The formulas are in
 * composite.c. Project files store the numbers and names of these modes, so
 * add new ones at the end and never change an existing one. */
typedef enum ie_blend {
    IE_BLEND_NORMAL = 0,
    IE_BLEND_MULTIPLY,
    IE_BLEND_SCREEN,
    IE_BLEND_OVERLAY,
    IE_BLEND_DARKEN,
    IE_BLEND_LIGHTEN,
    /* W3C "Compositing and Blending Level 1" */
    IE_BLEND_COLOUR_DODGE,
    IE_BLEND_COLOUR_BURN,
    IE_BLEND_HARD_LIGHT,
    IE_BLEND_SOFT_LIGHT,
    IE_BLEND_DIFFERENCE,
    IE_BLEND_EXCLUSION,
    IE_BLEND_HUE,
    IE_BLEND_SATURATION,
    IE_BLEND_COLOUR,
    IE_BLEND_LUMINOSITY,
    /* In common use, from their published maths */
    IE_BLEND_DISSOLVE,
    IE_BLEND_LINEAR_BURN,
    IE_BLEND_ADD,
    IE_BLEND_DARKER_COLOUR,
    IE_BLEND_LIGHTER_COLOUR,
    IE_BLEND_VIVID_LIGHT,
    IE_BLEND_LINEAR_LIGHT,
    IE_BLEND_PIN_LIGHT,
    IE_BLEND_HARD_MIX,
    IE_BLEND_SUBTRACT,
    IE_BLEND_DIVIDE,
    /* Designed for this editor */
    IE_BLEND_SOFT_DARKEN,
    IE_BLEND_SOFT_LIGHTEN,
    IE_BLEND_EXPOSURE,
    IE_BLEND_CONTRAST,
    IE_BLEND_SHADE,
    IE_BLEND_TINT,
    IE_BLEND_TONE,
    IE_BLEND_COUNT
} ie_blend;

/* sRGB transfer functions (IEC 61966-2-1). */
float ie_srgb_to_linear(float v);
float ie_linear_to_srgb(float v);
/* The same curves to within 2e-6 and several times faster, for whole pictures
 * of floats. */
float ie_srgb_to_linear_quick(float v);
float ie_linear_to_srgb_quick(float v);

/* The same as tables: [256] sRGB byte to linear, and [65536] linear * 65535
 * to sRGB byte. */
const float *ie_srgb8_to_linear_table(void);
const uint8_t *ie_linear_to_srgb8_table(void);

/* Convert straight-alpha sRGB RGBA8 to premultiplied linear RGBA32F and back. */
void ie_rgba8_to_f32(float *dst, const uint8_t *src, size_t npix);
void ie_f32_to_rgba8(uint8_t *dst, const float *src, size_t npix);

/* ---- 16 bits per channel ----
 * IE_FMT_RGBA16 is RGBA8 with finer steps: sRGB-encoded, straight alpha, 0 to
 * 65535. Every byte v has an exact counterpart, v * 257. */
const float *ie_srgb16_to_linear_table(void); /* [65536] */
uint16_t ie_linear_to_srgb16(float v);        /* gives back every value of the table */
static inline uint8_t ie_to8(uint16_t v) { return (uint8_t)((v * 255u + 32895u) >> 16); } /* nearest */
static inline uint16_t ie_to16(uint8_t v) { return (uint16_t)(v * 257u); }

/* ---- 32 bits per channel ----
 * IE_FMT_RGBA32F holds the same values as floats, from 0 to 1 for what a screen
 * can show. Colours may be brighter than white or, outside the gamut, negative:
 * the sRGB curve simply goes on. Alpha stays within 0..1. There are never NaNs
 * or infinities in a document. */
#define IE_F32_MOST 4096.0f /* far brighter than any file format needs */

/* Straight sRGB pixels of 32 bits to premultiplied linear ones and back, as
 * exact as the two functions for single values but several times faster. */
void ie_rgba32f_to_linear(float *dst, const float *src, size_t npix);
void ie_linear_to_rgba32f(float *dst, const float *src, size_t npix);

/* Fill all lookup tables, so that several threads may use what is in here. */
void ie_composite_prepare(void);

/* Between RGBA8, RGBA16 and RGBA32F, any way or none. dst and src must not overlap. */
void ie_rgba_convert(ie_format to, void *dst, ie_format from, const void *src, size_t npix);

/* RGBA16 to RGBA8 for pixels (x, y) and on. Less than one step of noise that
 * depends on the place hides the bands that rounding would show. Colours that
 * have an exact byte keep it. */
void ie_rgba16_dither(uint8_t *dst, const uint16_t *src, size_t npix, int x, int y);
/* The same from any of the three formats. */
void ie_rgba_dither(uint8_t *dst, ie_format from, const void *src, size_t npix, int x, int y);
/* That noise: 0 up to 1. */
static inline float ie_noise(int x, int y) {
    uint32_t r = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u;
    r ^= r >> 15;
    r *= 0x2C1B3C6Du;
    r ^= r >> 12;
    return (float)(r >> 8) / 16777216.0f;
}

/* Put straight-alpha pixels on white, in linear light. Says whether any changed. */
bool ie_rgba8_on_white(uint8_t *px, size_t npix);

/* dst = blend(src over dst) on premultiplied linear RGBA32F pixels.
 * Scalar reference; SIMD versions must match it within 1e-5. */
void ie_composite_span(float *dst, const float *src, size_t npix, ie_blend mode, float opacity);

/* The same for one row of a picture. `encoded` says that the colours are plain
 * sRGB values instead of linear light. `y` is the row's number, which the grain
 * of IE_BLEND_DISSOLVE depends on; its columns count from the first pixel. */
void ie_composite_row(float *dst, const float *src, size_t npix, ie_blend mode, float opacity, bool encoded, int y);

/* The same for colours that may be brighter than white. Modes whose formula has
 * a meaning there use it as it is. The others blend the part up to white and
 * keep what the backdrop has above it. Equal to ie_composite_row within 0..1,
 * but sums are not cut off. */
void ie_composite_row_hdr(float *dst, const float *src, size_t npix, ie_blend mode, float opacity, bool encoded, int y);

#ifdef __cplusplus
}
#endif
#endif
