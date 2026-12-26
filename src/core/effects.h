/* SPDX-License-Identifier: MIT */
/* The arithmetic of filters, apart from documents. */
#ifndef IE_CORE_EFFECTS_H
#define IE_CORE_EFFECTS_H

#include "ie/ie_effects.h"

/* A picture in tiles that nobody changes, so any thread can read it. What lies
 * outside [x0,x1) x [y0,y1) repeats the edge, or the picture if `wrap`. */
typedef struct fx_source {
    int64_t    x0, y0, x1, y1;
    bool       wrap;
    bool       mask;            /* A8, read as grey */
    ie_format  fmt;
    ie_channel ch;
    int64_t    tx0, ty0;        /* tile of tiles[0] */
    int        nx, ny;
    ie_tile  **tiles;           /* nx * ny; NULL = empty */
} fx_source;

typedef struct fx_plan {
    const fx_source *src;
    ie_effect        e;         /* cleaned */
    bool             plain;     /* works on stored numbers, not on linear light */
    int64_t          reach;     /* how far a pixel looks, -1 = anywhere */
    double           ax0, ay0, ax1, ay1;    /* the area that centres and sizes refer to */
    bool             tileable;  /* the area is all of a picture whose edges join up */
} fx_plan;

void fx_plan_make(fx_plan *p, const fx_source *s, const ie_effect *e, const double area[4]);
/* Premultiplied RGBA32F, w * h. False when out of memory. */
bool fx_render(const fx_plan *p, int64_t x, int64_t y, int w, int h, float *out);
/* n pixels from (x, y) on, edges included. */
void fx_row(const fx_source *s, bool plain, int64_t x, int64_t y, int n, float *out);

/* Channel to load and store with: a data channel keeps numbers as they are. */
static inline ie_channel fx_channel(const fx_source *s, bool plain) { return plain ? IE_CH_HEIGHT : s->ch; }

#endif
