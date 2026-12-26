/* SPDX-License-Identifier: MIT */
#ifndef IE_HISTOGRAM_H
#define IE_HISTOGRAM_H

#include "ie_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How often each level of red, green, blue and luminance occurs in what the
 * view shows. It is counted a few tiles at a time so that a frame is never
 * held up, on a reduced copy of large pictures. Start from all zeros. */
typedef struct ie_histogram {
    uint32_t r[256], g[256], b[256], l[256]; /* the last complete count */
    uint32_t serial;                         /* goes up with every new count */

    /* The count in progress. */
    const ie_doc *doc;
    int level, next, width, height;
    bool counting, have;
    uint64_t stamp, counting_stamp;
    uint32_t work[4][256];
} ie_histogram;

/* Carry the count on, spending at most `budget` tile composites. Returns true
 * when the counts match the picture. A picture that keeps changing still gets
 * a new count each time one is finished. Infinite canvases are not counted. */
bool ie_histogram_step(ie_histogram *h, ie_doc *d, int budget);

#ifdef __cplusplus
}
#endif
#endif
