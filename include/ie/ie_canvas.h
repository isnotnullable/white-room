/* SPDX-License-Identifier: MIT */
#ifndef IE_CANVAS_H
#define IE_CANVAS_H

#include "ie_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Canvas modes. A document is one of:
 *  - bounded:  W x H pixels, everything outside is cut off;
 *  - wrap:     W x H pixels whose edges join up. Painting and filling carry
 *              on across the seam, and coordinates may lie in any repeat;
 *  - infinite: no size and no zoom limit in either direction.
 *
 * An infinite document is a quadtree of 256 x 256 tiles. A node's four
 * children show the same square at twice the resolution. Nodes are linked,
 * not numbered, so depth is limited by memory and not by integer or float
 * range. Layers store the tile of node n under ie_key(level, n, 0). A layer
 * without a tile at some node shows the nearest coarser tile enlarged.
 * Every edit also updates the tiles above and below it.
 *
 * ie_doc_width and ie_doc_height are 0 for infinite documents, and the
 * functions in ie_doc.h that take x and y read them as pixels at the view's
 * level, relative to the corner of the view's anchor node. */
typedef enum ie_canvas_mode { IE_CANVAS_BOUNDED = 0, IE_CANVAS_WRAP, IE_CANVAS_INFINITE } ie_canvas_mode;

ie_canvas_mode ie_doc_mode(const ie_doc *d);
/* Bounded <-> wrap. One undo step, or none before the first layer. False for infinite documents. */
bool           ie_doc_set_wrap(ie_doc *d, bool on);

/* No layers. `paper` is the sRGB colour shown behind the layers, alpha 0 or 255. */
ie_doc        *ie_doc_new_infinite(const uint8_t paper[4]);
/* A new infinite document with the layers of a bounded one at level 0. Shares
 * pixels, so it is cheap. The history is not copied. */
ie_doc        *ie_doc_to_infinite(ie_doc *src);
const uint8_t *ie_doc_paper(const ie_doc *d);

/* ---- the view of an infinite document; saved with it ---- */
typedef struct ie_view {
    int32_t node;      /* anchor */
    double  x, y;      /* top left corner of the view, in pixels of the anchor's level */
    double  zoom;      /* screen pixels per pixel at that level, in (0.5, 1] */
    double  w, h;      /* size in screen pixels */
} ie_view;

const ie_view *ie_doc_view(const ie_doc *d);
int32_t        ie_doc_view_level(const ie_doc *d);          /* 0 = original scale, +1 = 2x closer */
/* None of these may be called during a stroke. */
void           ie_view_resize(ie_doc *d, double w, double h);         /* keeps the middle */
void           ie_view_pan(ie_doc *d, double dx, double dy);          /* screen pixels */
void           ie_view_zoom(ie_doc *d, double factor, double sx, double sy);  /* keeps (sx, sy) */
void           ie_view_actual_size(ie_doc *d);                        /* level 0, zoom 1 */
bool           ie_view_fit(ie_doc *d);                                /* false when nothing is painted */
void           ie_view_home(ie_doc *d);                               /* where the document started */

/* ---- the frame ----
 * The functions in ie_edit.h count positions from the frame: normally the
 * view's anchor, which changes as the view moves. Hold a node to keep
 * positions valid while a longer piece of work (a transform, a text) goes on;
 * -1 follows the view again. Painting, filling and picking always count from
 * the view. */
void           ie_doc_hold(ie_doc *d, int32_t node);
int32_t        ie_doc_frame(const ie_doc *d);
/* A position p of `node` is at p * scale + (x, y) of the frame. False when the
 * two are too far apart for doubles. */
bool           ie_view_from(const ie_doc *d, int32_t node, double *scale, double *x, double *y);
/* Where a text layer's positions count from, or -1. */
int32_t        ie_doc_text_node(const ie_doc *d, int i);
/* The visible text layer from the top with pixels within `pad` of (x, y), or -1. */
int            ie_doc_text_at(ie_doc *d, double x, double y, double pad);
/* The selection as w*h bytes at (x, y), counted from the view's anchor. */
bool           ie_doc_read_selection(ie_doc *d, int64_t x, int64_t y, int w, int h, uint8_t *out);

/* Node `tx`, `ty` tiles from `node` at the same level; -1 without memory. */
int32_t        ie_node_step(ie_doc *d, int32_t node, int64_t tx, int64_t ty);
/* -1 when it was never needed so far. */
int32_t        ie_node_find_parent(const ie_doc *d, int32_t node, int *quadrant);
int32_t        ie_node_find_child(const ie_doc *d, int32_t node, int quadrant);
/* Changes whenever the node's picture may have changed. Never 0. */
uint32_t       ie_node_version(const ie_doc *d, int32_t node);
/* All layers as RGBA8 straight alpha, without the paper. False = transparent
 * and `rgba` untouched. */
bool           ie_node_render(const ie_doc *d, int32_t node, uint8_t *rgba);
/* What the view shows, with the paper, as a new bounded single-layer document. */
ie_doc        *ie_doc_view_snapshot(ie_doc *d);

#ifdef __cplusplus
}
#endif
#endif
