/* SPDX-License-Identifier: MIT */
/* Shared by doc.c and paint.c only. */
#ifndef IE_DOC_INTERNAL_H
#define IE_DOC_INTERNAL_H

#include "ie/ie_canvas.h"

typedef struct layer_px {       /* pixels, shared between list snapshots */
    int            refs;
    ie_tile_store *store;
} layer_px;

typedef struct layer_item {
    layer_px      *px;
    ie_layer_props props;
} layer_item;

typedef struct layer_list {
    layer_item *items;
    int         count, cap, active;
} layer_list;

typedef struct view_level {
    int       nx, ny;           /* size in tiles */
    uint8_t  *valid;
    uint32_t *version;
} view_level;

typedef struct stroke stroke;
typedef struct ie_space ie_space;    /* infinite.h */

struct ie_doc {
    int            w, h;        /* pixels */
    int            nx, ny;      /* level-0 tiles */
    layer_list     list;
    ie_undo       *undo;
    uint64_t       saved_id;
    ie_tile_store *view;        /* composite: level 0 and mips */
    view_level     levels[8];   /* [l] is level -l; 16384 px needs 7 */
    int            nlevels;
    layer_list     preview_before;
    bool           preview_open;
    stroke        *stroke;
    bool           wrap;        /* the edges join up */
    ie_space      *space;       /* infinite documents only; w, h and levels are 0 then */
    ie_view        cam;
    uint8_t        paper[4];
};

void doc_invalidate_tile(ie_doc *d, int64_t tx, int64_t ty);
void doc_copy_tile_out(const ie_doc *d, const ie_tile *t, int tx, int ty, uint8_t *rgba);
void doc_stroke_free(ie_doc *d);

#endif
