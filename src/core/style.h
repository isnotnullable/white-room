/* SPDX-License-Identifier: MIT */
/* The arithmetic of layer effects, apart from documents. */
#ifndef IE_CORE_STYLE_H
#define IE_CORE_STYLE_H

#include "ie/ie_style.h"

/* What the effects cover, each value 0..1. */
enum {
    STYLE_DROP = 0,   /* under the layer */
    STYLE_GLOW,       /* under */
    STYLE_STROKE_OUT, /* under */
    STYLE_SHADOW_IN,  /* on the layer, within its shape */
    STYLE_GLOW_IN,
    STYLE_STROKE_IN,
    STYLE_LIGHT, /* bevel: highlight and shadow side */
    STYLE_DARK,
    STYLE_PLANES
};

typedef struct style_planes {
    float *p[STYLE_PLANES]; /* w * h each, or NULL */
    float *under;           /* how much of the bevel also lies under the layer, outside its shape */
    int w, h;
} style_planes;

/* The planes of a w * h window, from the shape `alpha`, which has `margin`
 * pixels more on every side: (w + 2 margin) * (h + 2 margin) values. `margin`
 * is at least ie_style_reach. False when out of memory. */
bool style_render(const ie_style *s, const float *alpha, int w, int h, int margin, style_planes *out);
void style_planes_free(style_planes *p);

#endif
