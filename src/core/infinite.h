/* SPDX-License-Identifier: MIT */
/* Infinite documents, shared by the core's own files only. */
#ifndef IE_INFINITE_H
#define IE_INFINITE_H

#include "doc_internal.h"

typedef struct ie_node {
    int32_t  parent, child[4];   /* -1 = none yet */
    int32_t  level;
    uint32_t version;
    int32_t  slot;               /* index + 1 in the running stroke, 0 = none */
    uint8_t  q;                  /* quadrant in the parent: x + 2 * y */
    /* May stay set after the tiles are gone, never the other way round. */
    uint8_t  here, below;        /* some layer has a tile here; further down */
} ie_node;

struct ie_space {
    ie_node *v;
    int32_t  n, cap, root;
    int32_t  home;               /* where the document started, level 0 */
    uint8_t *path;               /* scratch for space_step */
    size_t   path_cap;
};

ie_space *space_new(int32_t root_level);
void      space_free(ie_space *sp);
int32_t   space_parent(ie_space *sp, int32_t n);          /* these create nodes; -1 = no memory */
int32_t   space_child(ie_space *sp, int32_t n, int q);
int32_t   space_step(ie_space *sp, int32_t n, int64_t dx, int64_t dy);
void      space_touch(ie_space *sp, int32_t n);           /* a layer's tile here changed */
ie_tile_key space_key(const ie_space *sp, int32_t n);

/* Hooks for doc.c */
bool space_fill_store(ie_doc *d, ie_tile_store *s, int x, int y, int w, int h, const uint8_t *rgba);
bool space_merge(ie_doc *d, const layer_item *lower, const layer_item *upper, ie_tile_store *out);
bool space_pick(ie_doc *d, int x, int y, uint8_t rgba[4]);

/* Hooks for paint.c. A paint holds the coverage and the pixels from before
 * the stroke. Coverage lives at the view's level; resolve carries it to the
 * finer tiles underneath and averages the result into the coarser ones. */
typedef struct space_paint space_paint;
space_paint *space_paint_new(ie_doc *d, ie_tile_store *s);
void         space_paint_free(space_paint *p);
/* A16 coverage of the tile at (tx, ty) from the anchor. Marks [x0,x1) x [y0,y1) dirty. */
uint16_t    *space_paint_cover(space_paint *p, int64_t tx, int64_t ty, int x0, int y0, int x1, int y1);
void         space_paint_resolve(space_paint *p, const ie_brush *b);
/* The layer's pixels in a rectangle, for the flood fill. */
bool         space_read(ie_doc *d, const ie_tile_store *s, int64_t x, int64_t y, int w, int h, uint8_t *rgba);

/* In paint.c: blend the brush colour into out[x0,x1) x [y0,y1) over `base`
 * (NULL = clear). Pixel (x, y) uses coverage pixel (cx + (x >> k), cy + (y >> k)). */
void paint_blend(const ie_brush *b, uint8_t *out, const uint8_t *base, const uint16_t *cov,
                 int k, int cx, int cy, int x0, int y0, int x1, int y1);

/* In doc.c: put a finished layer on top, without history. Takes over the store
 * on success. */
bool doc_push_layer(ie_doc *d, const ie_layer_props *p, ie_tile_store *take);

#endif
