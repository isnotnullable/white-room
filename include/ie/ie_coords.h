/* SPDX-License-Identifier: MIT */
#ifndef IE_COORDS_H
#define IE_COORDS_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A position on an infinite, multi-level canvas without any global float:
 * integer tile indices plus a float offset inside the tile. The pixel
 * position at `level` is tx * IE_TILE_SIZE + fx, which fits no float type
 * once tx is large, so code works with differences between nearby positions
 * (ie_wpos_delta) instead. */
typedef struct ie_wpos {
    int32_t level;
    int64_t tx, ty;
    float   fx, fy;   /* in [0, IE_TILE_SIZE) after normalising */
} ie_wpos;

void    ie_wpos_normalize(ie_wpos *p);

/* Same point expressed at another level (each level up is 2x finer). */
ie_wpos ie_wpos_to_level(ie_wpos p, int32_t level);

/* b - a in pixels at a's level. Exact in double while the two points are
 * within ~2^43 pixels of each other, which covers any visible viewport. */
void    ie_wpos_delta(ie_wpos a, ie_wpos b, double *dx, double *dy);

/* a moved by (dx, dy) pixels at a's level. */
ie_wpos ie_wpos_offset(ie_wpos a, double dx, double dy);

#ifdef __cplusplus
}
#endif
#endif
