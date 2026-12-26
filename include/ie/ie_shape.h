/* SPDX-License-Identifier: MIT */
#ifndef IE_SHAPE_H
#define IE_SHAPE_H

#include "ie_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Vector shapes. A shape layer keeps a path and how it is filled and outlined;
 * its pixels are made from that, at the document's depth, whenever either
 * changes. Moving, scaling, turning and skewing change the path, so the shape
 * stays sharp and editable. Not for infinite documents yet. */

#define IE_SHAPE_MAX_ANCHORS 2048

enum {
    IE_ANCHOR_MOVE = 1,   /* starts a new part of the path; the first anchor always does */
    IE_ANCHOR_CLOSED = 2, /* on the first anchor of a part: it runs back to it */
    IE_ANCHOR_SMOOTH = 4  /* the two handles stay in line when one is dragged */
};

/* A point of a path. The curve to the next one is a cubic Bezier through this
 * anchor, its out handle, the next in handle and the next anchor. Handles are
 * positions in the document; one that sits on its anchor makes a corner. */
typedef struct ie_anchor {
    double x, y, in_x, in_y, out_x, out_y;
    uint8_t flags;
} ie_anchor;

typedef enum ie_cap { IE_CAP_BUTT = 0, IE_CAP_ROUND, IE_CAP_SQUARE } ie_cap;
typedef enum ie_join { IE_JOIN_MITRE = 0, IE_JOIN_ROUND, IE_JOIN_BEVEL } ie_join;

typedef struct ie_shape_style {
    bool fill, stroke;
    bool even_odd;                        /* parts inside parts make holes */
    uint8_t fill_rgba[4], stroke_rgba[4]; /* sRGB, straight alpha */
    float width;                          /* of the outline, in pixels */
    float dash, gap;                      /* 0 = a solid line */
    int32_t cap, join;                    /* ie_cap, ie_join */
} ie_shape_style;

typedef struct ie_shape {
    ie_shape_style style;
    int n;
    const ie_anchor *anchors;
} ie_shape;

/* ---- ready-made paths ----
 * Each writes at most `cap` anchors and returns how many, 0 if they do not fit. */
int ie_path_rect(ie_anchor *out, int cap, double x0, double y0, double x1, double y1, double radius);
int ie_path_ellipse(ie_anchor *out, int cap, double x0, double y0, double x1, double y1);
/* A polygon with `sides` corners in the box's ellipse, the first at the top.
 * With 0 < inner < 1 it is a star whose inner corners are that far out. */
int ie_path_polygon(ie_anchor *out, int cap, double x0, double y0, double x1, double y1, int sides, double inner);
int ie_path_line(ie_anchor *out, int cap, double x0, double y0, double x1, double y1);

/* Split the curve from anchor i to the next one of its part at t (0..1), so
 * that the path keeps its look. a[] has room for one more. False when there is
 * no curve there. */
bool ie_path_split(ie_anchor *a, int *n, int i, double t);
/* The place on the path nearest to (x, y): the curve starting at anchor *i, at
 * *t. Returns the distance, or a huge number for a path without curves. */
double ie_path_nearest(const ie_anchor *a, int n, double x, double y, int *i, double *t);
/* The index of the anchor at the end of the curve from i, or -1. */
int ie_path_next(const ie_anchor *a, int n, int i);
void ie_path_remove(ie_anchor *a, int *n, int i);

/* ---- shape layers ---- */
/* The shape of layer i, NULL for other layers. Valid until the next edit. */
const ie_shape *ie_doc_shape(const ie_doc *d, int i);
/* Show the shape on layer i, or on a new layer above the active one when i < 0.
 * Works like ie_doc_preview_props: call it on each movement and end with
 * ie_doc_commit_preview. */
bool ie_doc_preview_shape(ie_doc *d, int i, const ie_shape *s);
/* For loaders: make the top entry a shape layer. Its pixels stay as loaded. */
bool ie_doc_load_shape(ie_doc *d, const ie_shape *s);
/* The topmost visible shape layer with pixels at (x, y), or -1. */
int ie_doc_shape_at(const ie_doc *d, int x, int y);

/* A shape as text, for files. malloc'd, NULL without memory. */
char *ie_shape_write(const ie_shape *s);
/* Back again. The anchors are malloc'd and are the caller's to free. */
bool ie_shape_read(const char *text, ie_shape *s, ie_anchor **anchors);

#ifdef __cplusplus
}
#endif
#endif
