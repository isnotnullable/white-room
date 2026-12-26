/* SPDX-License-Identifier: MIT */
#ifndef IE_ADJUST_H
#define IE_ADJUST_H

#include "ie_composite.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Colour adjustments. They work on sRGB-encoded values, where equal steps
 * look about equal, and never change alpha. Meaning of v[]:
 *   BRIGHTNESS  brightness -1..1, contrast -1..1
 *   LEVELS      black in 0..1, white in 0..1, gamma 0.1..10, black out, white out
 *   CURVES      npts points (px, py) in 0..1, px rising; smooth and monotone
 *               between points, flat outside them
 *   HUE         hue shift -180..180 degrees, saturation -1..1, lightness -1..1
 *   INVERT      none
 *   THRESHOLD   level 0..1 of the luminance
 *   POSTERIZE   steps per channel, 2..64
 *   BALANCE     red, green, blue shift -1..1 for shadows, then for midtones,
 *               then for highlights; keep brightness 0 or 1
 *   VIBRANCE    vibrance -1..1 (acts most on dull colours), saturation -1..1
 *   EXPOSURE    stops -10..10, offset -0.5..0.5 and gamma 0.1..10, all in
 *               linear light
 *   WHITE       temperature -1..1 (warmer), tint -1..1 (towards magenta)
 *   MONO        how bright reds, yellows, greens, cyans, blues and magentas
 *               become, -2..3; tint hue 0..360 degrees; tint amount 0..1
 *   FILTER      filter red, green, blue 0..1; density 0..1; keep brightness
 *   MIXER       3 by 3 matrix -2..2 (rows are red, green, blue out), then one
 *               constant -1..1 per row; monochrome 0 or 1 uses the first row
 *   SELECTIVE   cyan, magenta, yellow, black -1..1 for each of reds, yellows,
 *               greens, cyans, blues, magentas, whites, neutrals and blacks;
 *               then 1 for absolute amounts, 0 for amounts relative to the ink
 *   GRADIENT    npts stops at px from 0 to 1 with colours v[3 i .. 3 i + 2],
 *               chosen by luminance; v[24] is 1 to reverse it
 *
 * In pictures of 32 bits, EXPOSURE, WHITE and FILTER also act on light brighter
 * than white, see ie_adjust_span_hdr. */
typedef enum ie_adjust_type {
    IE_ADJUST_BRIGHTNESS = 0,
    IE_ADJUST_LEVELS,
    IE_ADJUST_CURVES,
    IE_ADJUST_HUE,
    IE_ADJUST_INVERT,
    IE_ADJUST_THRESHOLD,
    IE_ADJUST_POSTERIZE,
    /* Files store these numbers: add new ones here, at the end. */
    IE_ADJUST_BALANCE,
    IE_ADJUST_VIBRANCE,
    IE_ADJUST_EXPOSURE,
    IE_ADJUST_WHITE,
    IE_ADJUST_MONO,
    IE_ADJUST_FILTER,
    IE_ADJUST_MIXER,
    IE_ADJUST_SELECTIVE,
    IE_ADJUST_GRADIENT,
    IE_ADJUST_COUNT
} ie_adjust_type;

#define IE_CURVE_MAX     8 /* curve points, gradient stops */
#define IE_ADJUST_VALUES 40

typedef struct ie_adjust {
    int32_t type;
    float v[IE_ADJUST_VALUES];
    int32_t npts;
    float px[IE_CURVE_MAX], py[IE_CURVE_MAX];
} ie_adjust;

/* Settings that leave the picture as it is (where the type has any). */
ie_adjust ie_adjust_default(ie_adjust_type type);
/* Out-of-range and NaN values become valid; unused fields become zero, so
 * equal settings compare equal with memcmp. */
ie_adjust ie_adjust_clean(const ie_adjust *a);

/* A prepared adjustment. NULL when memory runs out. */
typedef struct ie_adjust_prog ie_adjust_prog;
ie_adjust_prog *ie_adjust_prepare(const ie_adjust *a);
void ie_adjust_free(ie_adjust_prog *p);
/* Adjust premultiplied linear RGBA32F in place. The result is mixed in with
 * `blend` at `opacity`, times weight[i] when weight is not NULL. */
void ie_adjust_span(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity, ie_blend blend);
/* True for the types that have a meaning above white. */
bool ie_adjust_unbounded(const ie_adjust *a);
/* The same as ie_adjust_span for those types, without cutting off at white. */
void ie_adjust_span_hdr(const ie_adjust_prog *p, float *px, size_t n, const float *weight, float opacity,
                        ie_blend blend);

#ifdef __cplusplus
}
#endif
#endif
