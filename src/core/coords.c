/* SPDX-License-Identifier: MIT */
#include "ie/ie_coords.h"

#include <math.h>

void ie_wpos_normalize(ie_wpos *p) {
    const float T = (float)IE_TILE_SIZE;
    if (p->fx < 0.0f || p->fx >= T) {
        double f = floor((double)p->fx / T);
        p->tx += (int64_t)f;
        p->fx = (float)((double)p->fx - f * T);
        if (p->fx >= T) {
            p->fx -= T;
            p->tx++;
        } /* float rounding guard */
    }
    if (p->fy < 0.0f || p->fy >= T) {
        double f = floor((double)p->fy / T);
        p->ty += (int64_t)f;
        p->fy = (float)((double)p->fy - f * T);
        if (p->fy >= T) {
            p->fy -= T;
            p->ty++;
        }
    }
}

static void finer(int64_t *t, float *f) {
    /* pixel' = 2 * pixel */
    float f2 = *f * 2.0f;
    int64_t carry = f2 >= (float)IE_TILE_SIZE ? 1 : 0;
    *t = *t * 2 + carry;
    *f = f2 - (float)(carry * IE_TILE_SIZE);
}

static void coarser(int64_t *t, float *f) {
    /* pixel' = pixel / 2 */
    int64_t odd = ie_floormod(*t, 2);
    *t = ie_floordiv(*t, 2);
    *f = ((float)(odd * IE_TILE_SIZE) + *f) * 0.5f;
}

ie_wpos ie_wpos_to_level(ie_wpos p, int32_t level) {
    ie_wpos_normalize(&p);
    while (p.level < level) {
        finer(&p.tx, &p.fx);
        finer(&p.ty, &p.fy);
        p.level++;
    }
    while (p.level > level) {
        coarser(&p.tx, &p.fx);
        coarser(&p.ty, &p.fy);
        p.level--;
    }
    return p;
}

void ie_wpos_delta(ie_wpos a, ie_wpos b, double *dx, double *dy) {
    ie_wpos_normalize(&a);
    b = ie_wpos_to_level(b, a.level);
    /* Tile difference first (exact integer), then the small float parts. */
    *dx = (double)(b.tx - a.tx) * IE_TILE_SIZE + ((double)b.fx - (double)a.fx);
    *dy = (double)(b.ty - a.ty) * IE_TILE_SIZE + ((double)b.fy - (double)a.fy);
}

ie_wpos ie_wpos_offset(ie_wpos a, double dx, double dy) {
    ie_wpos_normalize(&a);
    double fx = (double)a.fx + dx, fy = (double)a.fy + dy;
    double tx = floor(fx / IE_TILE_SIZE), ty = floor(fy / IE_TILE_SIZE);
    a.tx += (int64_t)tx;
    a.ty += (int64_t)ty;
    a.fx = (float)(fx - tx * IE_TILE_SIZE);
    a.fy = (float)(fy - ty * IE_TILE_SIZE);
    ie_wpos_normalize(&a);
    return a;
}
