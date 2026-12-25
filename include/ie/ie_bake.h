/* SPDX-License-Identifier: MIT */
#ifndef IE_BAKE_H
#define IE_BAKE_H

#include "ie_core.h"
#include "ie_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A tangent-space normal map (OpenGL convention, green up) from the brightness
 * of an image. `strength` is the height of white over black in pixels. With
 * `wrap` the image is treated as a repeating tile. */
void ie_bake_normal_from_height(const uint8_t *rgba, int w, int h, float strength, bool wrap, uint8_t *out);
/* The same with both images in `fmt`: IE_FMT_RGBA8 or IE_FMT_RGBA16. */
void ie_bake_normal_from_height_px(ie_format fmt, const void *px, int w, int h, float strength, bool wrap, void *out);

typedef enum ie_bake_kind {
    IE_BAKE_NORMAL = 0,       /* needs a detailed model */
    IE_BAKE_AO,
    IE_BAKE_CURVATURE         /* grey: flat, light: edges, dark: creases */
} ie_bake_kind;

typedef struct ie_bake_desc {
    ie_bake_kind   kind;
    const ie_mesh *low;       /* the model that gets the texture; needs UVs */
    const ie_mesh *high;      /* detailed version in the same place, or NULL */
    const ie_bvh  *low_bvh, *high_bvh;
    int            width, height;
    float          distance;  /* how far apart the two models may be, as part of the model's size */
    float          reach;     /* AO: how far away things still darken, same unit */
    int            samples;   /* AO rays per pixel */
} ie_bake_desc;

/* Bakes run in rows, so that the caller can use several threads: call
 * ie_bake_rows for disjoint ranges, then ie_bake_finish once. */
typedef struct ie_bake ie_bake;
ie_bake       *ie_bake_new(const ie_bake_desc *desc);
void           ie_bake_rows(ie_bake *b, int y0, int y1);
/* Spreads colour past the island borders. The pixels stay valid until free;
 * areas that no part of the model uses are transparent. */
const uint8_t *ie_bake_finish(ie_bake *b);
void           ie_bake_free(ie_bake *b);

#ifdef __cplusplus
}
#endif
#endif
