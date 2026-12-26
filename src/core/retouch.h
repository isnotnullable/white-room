/* SPDX-License-Identifier: MIT */
/* Dodge, burn, smudge and heal, for the stroke code in paint.c only. */
#ifndef IE_RETOUCH_H
#define IE_RETOUCH_H

#include "infinite.h"

#include <math.h>

/* What makes a stamp other than a plain circle, see ie_brush. */
typedef struct dab_shape {
    float cos, sin;    /* of the angle */
    float size, round; /* width, and height against width */
    float hx, hy;      /* half the box around the stamp */
    float inner;       /* circle: radius that is fully covered */
    float band;        /* circle: 1 / width of the falloff */
    const ie_tip *tip;
    int tip_level;
    const ie_tip *tex;
    int tex_level;
    float tex_x, tex_y; /* amounts of the texture for each document pixel */
    float depth;
} dab_shape;

/* One stamp of the brush. */
typedef struct dab {
    double x, y;
    float inner2, outer, outer2, band, peak;
    uint16_t top;
    const dab_shape *shape; /* NULL = plain circle */
} dab;

/* 0..1 at the squared distance q from the centre. */
static inline float dab_weight(const dab *b, float q) {
    if (q >= b->outer2) return 0.0f;
    if (q <= b->inner2) return b->peak;
    const float k = (b->outer - sqrtf(q)) * b->band; /* 0 at the rim */
    return k * k * (3.0f - 2.0f * k) * b->peak;
}

/* Where the pixels are. Tiles count from the canvas corner, or from the view's
 * anchor in an infinite document. "Work" is a copy of the layer that the tools
 * change; the stroke code blends it into the layer. A mask is worked on as
 * opaque grey RGBA8. */
typedef struct retouch_host {
    void *user;
    int w, h; /* canvas size, 0 = without limit */
    bool wrap;
    ie_format fmt; /* of work and before */
    ie_channel ch;
    uint8_t *(*work)(void *user, int64_t tx, int64_t ty);                       /* NULL = no memory */
    const uint8_t *(*before)(void *user, int64_t tx, int64_t ty, uint8_t *buf); /* NULL = empty */
    /* Set in[] (a byte for each pixel) to what the stroke covers and may change. */
    void (*covered)(void *user, int64_t tx, int64_t ty, uint8_t *in);
} retouch_host;

/* Like paint_blend, for brushes with a mode. */
void retouch_blend(const paint_in *in, uint8_t *out, const uint8_t *base, int x0, int y0, int x1, int y1);

typedef struct smudge smudge;
#define SMUDGE_MAX_SIZE 2048.0f
smudge *smudge_new(float size, float strength);
void smudge_free(smudge *s);
/* Move the brush to b, whose centre is a pixel centre. */
bool smudge_dab(const retouch_host *h, smudge *s, const dab *b);

/* Replace what the stroke covers inside [x0,x1) x [y0,y1). With `from` the new
 * pixels come from (dx, dy) away, otherwise from a place that is looked for. */
bool heal_area(const retouch_host *h, int x0, int y0, int x1, int y1, float size, bool from, int dx, int dy);

#endif
