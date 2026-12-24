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
 *   POSTERIZE   steps per channel, 2..64 */
typedef enum ie_adjust_type {
    IE_ADJUST_BRIGHTNESS = 0,
    IE_ADJUST_LEVELS,
    IE_ADJUST_CURVES,
    IE_ADJUST_HUE,
    IE_ADJUST_INVERT,
    IE_ADJUST_THRESHOLD,
    IE_ADJUST_POSTERIZE,
    IE_ADJUST_COUNT
} ie_adjust_type;

#define IE_CURVE_MAX 8

typedef struct ie_adjust {
    int32_t type;
    float   v[5];
    int32_t npts;
    float   px[IE_CURVE_MAX], py[IE_CURVE_MAX];
} ie_adjust;

/* Settings that leave the picture as it is (where the type has any). */
ie_adjust ie_adjust_default(ie_adjust_type type);
/* Out-of-range and NaN values become valid; unused fields become zero, so
 * equal settings compare equal with memcmp. */
ie_adjust ie_adjust_clean(const ie_adjust *a);

/* A prepared adjustment. NULL when memory runs out. */
typedef struct ie_adjust_prog ie_adjust_prog;
ie_adjust_prog *ie_adjust_prepare(const ie_adjust *a);
void            ie_adjust_free(ie_adjust_prog *p);
/* Adjust premultiplied linear RGBA32F in place. The result is mixed in with
 * `blend` at `opacity`, times weight[i] when weight is not NULL. */
void            ie_adjust_span(const ie_adjust_prog *p, float *px, size_t n,
                               const float *weight, float opacity, ie_blend blend);

#ifdef __cplusplus
}
#endif
#endif
