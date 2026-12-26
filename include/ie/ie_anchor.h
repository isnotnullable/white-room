/* SPDX-License-Identifier: MIT */
/* The points of a path, as shape layers and text on a path use them. Apart from
 * ie_shape.h, so that whoever only needs the points does not also get the names
 * of the vector shapes, which ie_mesh.h uses for its 3D ones. */
#ifndef IE_ANCHOR_H
#define IE_ANCHOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif
#endif
