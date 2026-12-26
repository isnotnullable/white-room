/* SPDX-License-Identifier: MIT */
#ifndef IE_LAYOUT_H
#define IE_LAYOUT_H

#include "ie_edit.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Laying things out: guides, snapping, and several layers picked at once. */

/* ---- guides ----
 * Straight lines across the canvas that help to place things. A vertical guide
 * is the line x = at, a horizontal one y = at, in document pixels. They are
 * undo steps of their own, follow cropping, resizing, turning and flipping, and
 * are saved in .ora projects and PSD files. Infinite documents have none. */
#define IE_MAX_GUIDES        200
#define IE_GUIDES_ATTACHMENT "guides"

typedef struct ie_guide {
    bool vertical;
    double at;
} ie_guide;

/* Writes up to `cap` guides and returns how many there are. */
int ie_doc_guides(const ie_doc *d, ie_guide *out, int cap);
/* One undo step that replaces all guides; n = 0 removes them. */
bool ie_doc_set_guides(ie_doc *d, const ie_guide *g, int n, const char *label);
bool ie_doc_load_guides(ie_doc *d, const ie_guide *g, int n); /* without history, for file loaders */

/* Attachments other than the guides: a model, a shader and their settings,
 * which make a document more than a picture. */
int ie_doc_extras_besides_guides(const ie_doc *d);

/* ---- snapping ----
 * The lines that a dragged edge, centre or point can stick to. */
#define IE_SNAP_MAX 1024
typedef struct ie_snap {
    double x[IE_SNAP_MAX], y[IE_SNAP_MAX]; /* vertical and horizontal lines */
    int nx, ny;
    double grid; /* distance between grid lines, from 0; 0 = no grid */
} ie_snap;

void ie_snap_clear(ie_snap *s);
void ie_snap_line(ie_snap *s, bool vertical, double at);
/* The left, centre and right of a box as vertical lines, and so on. */
void ie_snap_box(ie_snap *s, double x0, double y0, double x1, double y1);
/* Of the n values v along one axis (x when `vertical`), the one nearest to a
 * line, at most `reach` away: *shift is what takes it there and *line is where
 * that is. The grid counts only when no other line is near enough. False, with
 * *shift 0, when nothing is. */
bool ie_snap_find(const ie_snap *s, bool vertical, const double *v, int n, double reach, double *shift, double *line);

/* The rectangle around the pixels of entry i, for a group around all of its
 * children. False when there are none. */
bool ie_doc_layer_bounds(const ie_doc *d, int i, int *x0, int *y0, int *x1, int *y1);

/* ---- several layers ----
 * Besides the active layer more can be picked. Moving and transforming then
 * take all of them (with their children); whole layers move, a selection stays
 * where it is. Painting and settings still go to the active layer only.
 * ie_doc_set_active and adding a layer drop the picks. Picking is not an undo
 * step and is not saved. */
bool ie_doc_layer_picked(const ie_doc *d, int i); /* the active one counts */
int ie_doc_picked_count(const ie_doc *d);
/* Picking makes i the active layer. The last picked one cannot be dropped. */
void ie_doc_pick_layer(ie_doc *d, int i, bool on);
void ie_doc_pick_range(ie_doc *d, int i); /* from the active layer to i, which becomes active */
/* Is entry i moved along when the picked ones are: picked, or inside a picked group? */
bool ie_doc_layer_moves(const ie_doc *d, int i);

/* One undo step each, on all picked layers. */
bool ie_doc_delete_picked(ie_doc *d); /* one layer has to stay */
bool ie_doc_duplicate_picked(ie_doc *d);
bool ie_doc_group_picked(ie_doc *d, const char *name); /* into a new group where the topmost one is */
bool ie_doc_show_picked(ie_doc *d, bool visible);

/* The topmost visible layer with a pixel at (x, y) that is at all opaque, or -1. */
int ie_doc_layer_at(const ie_doc *d, int x, int y);

#ifdef __cplusplus
}
#endif
#endif
