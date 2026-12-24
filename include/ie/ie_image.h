/* SPDX-License-Identifier: MIT */
/* Whole-image helpers used around inference models. Images are RGBA8, sRGB,
 * straight alpha, rows without padding. Masks are one byte per pixel. */
#ifndef IE_IMAGE_H
#define IE_IMAGE_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ie_image {
    int      w, h;
    uint8_t *px;                /* malloc'd, w * h * 4 bytes */
} ie_image;

bool ie_image_alloc(ie_image *im, int w, int h);            /* zero-filled; false on bad size or memory */
void ie_image_free(ie_image *im);
bool ie_image_copy(ie_image *dst, const ie_image *src);

/* Copy a window that may reach outside the source: wrapped around, or with
 * the edge pixels repeated. */
bool ie_image_window(ie_image *dst, const ie_image *src, int x, int y, int w, int h, bool wrap);
bool ie_mask_window(uint8_t *dst, const uint8_t *src, int sw, int sh, int x, int y, int w, int h, bool wrap);

/* Catmull-Rom resampling, widened when shrinking so nothing aliases. */
bool ie_image_resize(ie_image *dst, const ie_image *src, int w, int h, bool wrap);
bool ie_mask_resize(uint8_t *dst, int w, int h, const uint8_t *src, int sw, int sh);

/* Give every pixel that is a hole (mask >= 128, when there is a mask) or is
 * transparent a smooth colour taken from its surroundings. The result is
 * opaque. */
bool ie_image_fill_holes(ie_image *im, const uint8_t *hole);

/* Softens the edge of a mask inwards: out is never larger than the mask. */
bool ie_mask_feather(uint8_t *out, const uint8_t *mask, int w, int h, int radius);

/* Shift with wrap-around: the pixel at (0, 0) moves to (dx, dy). */
bool ie_image_roll(ie_image *dst, const ie_image *src, int dx, int dy);

#ifdef __cplusplus
}
#endif
#endif
