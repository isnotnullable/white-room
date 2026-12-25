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
bool      space_clone(ie_space *to, const ie_space *from);   /* false = no memory */
int32_t   space_parent(ie_space *sp, int32_t n);          /* these create nodes; -1 = no memory */
int32_t   space_child(ie_space *sp, int32_t n, int q);
int32_t   space_step(ie_space *sp, int32_t n, int64_t dx, int64_t dy);
void      space_touch(ie_space *sp, int32_t n);           /* a layer's tile here changed */
void      space_mark(ie_space *sp, int32_t n);            /* some store has a tile here */
ie_tile_key space_key(const ie_space *sp, int32_t n);

/* ---- pixels in the tree (infinite.c) ----
 * Layers have the document's format; masks and selections are A8, and where they have no tile
 * at or above a node they hold layer_px.outside. */

/* What a store shows at a node: its tile, or a coarser one enlarged into buf
 * (IE_TILE_PIXELS pixels). NULL where nothing was ever stored. */
const uint8_t *space_tile(const ie_doc *d, const layer_px *p, int32_t node, uint8_t *buf);
/* Bring the coarser tiles of a new store in line with these nodes, which must
 * be sorted finest first and not lie inside one another. */
bool space_build_up(ie_doc *d, layer_px *s, const int32_t *nodes, size_t n);
/* w x h pixels at (x, y), counted from the corner of `node` at its level;
 * p = NULL reads all layers. Fills the whole rectangle. `to` is A8 for an A8
 * store, and otherwise RGBA8 or RGBA16. */
bool space_read(ie_doc *d, const layer_px *p, int32_t node, int64_t x, int64_t y, int w, int h, ie_format to, void *out);
/* ie_node_render as RGBA8 or RGBA16. */
bool space_render(const ie_doc *d, int32_t node, ie_format fmt, void *px);
/* The opposite, relative to the frame, into a new store. */
bool space_fill_store(ie_doc *d, layer_px *s, int x, int y, int w, int h, ie_format from, const void *px);
bool space_merge(ie_doc *d, const layer_item *lower, const layer_item *upper, ie_tile_store *out);
bool space_pick(ie_doc *d, int x, int y, uint8_t rgba[4]);

/* ---- painting (infinite.c, for paint.c) ----
 * A paint holds the coverage and the pixels from before the stroke. Coverage
 * lives at the view's level; resolve carries it to the finer tiles underneath
 * and averages the result into the coarser ones. The selection limits it. */
typedef struct space_paint space_paint;
/* keep: hold on to the pixels from before the stroke, for a clone, smudge or heal. */
space_paint *space_paint_new(ie_doc *d, layer_px *px, bool keep);
void         space_paint_free(space_paint *p);
void         space_paint_shade(space_paint *p, doc_shade_fn shade, void *user);
/* A16 coverage of the tile at (tx, ty) from the anchor. Marks [x0,x1) x [y0,y1) dirty. */
uint16_t    *space_paint_cover(space_paint *p, int64_t tx, int64_t ty, int x0, int y0, int x1, int y1);
void         space_paint_resolve(space_paint *p, const ie_brush *b);
/* For retouch.c, see there. After space_paint_works the colours to paint with are
 * the work tiles, and everything covered so far is painted again. */
void         space_paint_works(space_paint *p);
uint8_t     *space_paint_work(space_paint *p, int64_t tx, int64_t ty);
const uint8_t *space_paint_before(space_paint *p, int64_t tx, int64_t ty, uint8_t *buf);
void         space_paint_covered(space_paint *p, int64_t tx, int64_t ty, uint8_t *in);

/* In paint.c: paint out[x0,x1) x [y0,y1) over `base`, whole tiles. Pixel (x, y)
 * uses coverage pixel (cx + (x >> k), cy + (y >> k)). */
typedef struct paint_in {
    const ie_brush *brush;
    bool            mask;        /* A8, how much is hidden */
    const uint16_t *cov;
    int             k, cx, cy;
    const uint8_t  *colour;      /* in fmt, instead of the brush's colour, or NULL */
    bool            own_colour;  /* laid out like out[], not like cov[] */
    const uint8_t  *sel;         /* A8 like out[], or NULL for everything */
    ie_format       fmt;         /* of out[], base[] and colour[]; RGBA8 for a mask */
    ie_channel      ch;          /* brushes with a mode: of the layer */
} paint_in;
void paint_blend(const paint_in *in, uint8_t *out, const uint8_t *base, int x0, int y0, int x1, int y1);

/* In doc.c: put a finished layer on top, without history. Takes over the store
 * on success. */
bool doc_push_layer(ie_doc *d, const ie_layer_props *p, ie_tile_store *take);

/* ---- editing (infinite_edit.c) ----
 * The same operations as in select.c, layers.c and geometry.c. Positions are
 * relative to the frame. New stores keep detail wherever a source has it. */
typedef struct space_rect { double x0, y0, x1, y1; } space_rect;
/* False when empty, without limit or too far away to measure from the frame. */
bool      space_bounds(ie_doc *d, const layer_px *p, space_rect *r);
layer_px *space_inverse(ie_doc *d, const layer_px *a8);
layer_px *space_selected(ie_doc *d, const layer_px *px, const layer_px *sel, bool rest);
layer_px *space_over(ie_doc *d, const layer_px *below, const layer_px *above);
layer_px *space_hide(ie_doc *d, const layer_px *mask, const layer_px *sel);      /* sel = NULL hides all */
layer_px *space_alpha(ie_doc *d, const layer_px *px);
layer_px *space_join(ie_doc *d, const layer_px *a, const layer_px *b, ie_sel_op op);
layer_px *space_transform(ie_doc *d, const layer_px *px, const double m[6], ie_filter f);
bool      space_view_rect(const ie_doc *d, int *x, int *y, int *w, int *h);      /* what is visible, whole pixels */

#endif
