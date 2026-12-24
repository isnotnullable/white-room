/* SPDX-License-Identifier: MIT */
#ifndef IE_COMPOSITE_H
#define IE_COMPOSITE_H

#include "ie_tile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Separable blend modes, formulas from the W3C "Compositing and Blending
 * Level 1" specification. More modes are added from their published maths. */
typedef enum ie_blend {
    IE_BLEND_NORMAL = 0,
    IE_BLEND_MULTIPLY,
    IE_BLEND_SCREEN,
    IE_BLEND_OVERLAY,
    IE_BLEND_DARKEN,
    IE_BLEND_LIGHTEN,
    IE_BLEND_COUNT
} ie_blend;

/* sRGB transfer functions (IEC 61966-2-1). */
float ie_srgb_to_linear(float v);
float ie_linear_to_srgb(float v);

/* The same as tables: [256] sRGB byte to linear, and [65536] linear * 65535
 * to sRGB byte. */
const float   *ie_srgb8_to_linear_table(void);
const uint8_t *ie_linear_to_srgb8_table(void);

/* Convert straight-alpha sRGB RGBA8 to premultiplied linear RGBA32F and back. */
void  ie_rgba8_to_f32(float *dst, const uint8_t *src, size_t npix);
void  ie_f32_to_rgba8(uint8_t *dst, const float *src, size_t npix);

/* Put straight-alpha pixels on white, in linear light. Says whether any changed. */
bool  ie_rgba8_on_white(uint8_t *px, size_t npix);

/* dst = blend(src over dst) on premultiplied linear RGBA32F pixels.
 * Scalar reference; SIMD versions must match it within 1e-5. */
void  ie_composite_span(float *dst, const float *src, size_t npix,
                        ie_blend mode, float opacity);

#ifdef __cplusplus
}
#endif
#endif
