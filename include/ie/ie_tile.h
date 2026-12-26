/* SPDX-License-Identifier: MIT */
#ifndef IE_TILE_H
#define IE_TILE_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A tile is a reference-counted block of IE_TILE_SIZE^2 pixels.
 * A tile with refcount > 1 is shared and must not be written; the store
 * clones it on write (copy-on-write). This is what makes undo snapshots
 * cost one pointer per tile instead of a pixel copy. */
typedef struct ie_tile ie_tile;

ie_tile *ie_tile_new(ie_format fmt);      /* zero-filled, refcount 1 */
ie_tile *ie_tile_clone(const ie_tile *t); /* deep copy, refcount 1   */
ie_tile *ie_tile_ref(ie_tile *t);         /* NULL-safe               */
void ie_tile_unref(ie_tile *t);           /* NULL-safe               */
uint32_t ie_tile_refcount(const ie_tile *t);
ie_format ie_tile_format(const ie_tile *t);
const void *ie_tile_data(const ie_tile *t);
size_t ie_tile_bytes(const ie_tile *t);

/* Live tile allocations, for leak tests. */
int64_t ie_tile_live_count(void);

/* Sparse map from ie_tile_key to tile. A missing key means "transparent" in
 * bounded mode, or "inherit from the coarser level" in infinite mode. */
typedef struct ie_tile_store ie_tile_store;

ie_tile_store *ie_tile_store_new(ie_format fmt);
void ie_tile_store_free(ie_tile_store *s);
ie_format ie_tile_store_format(const ie_tile_store *s);
size_t ie_tile_store_count(const ie_tile_store *s);

/* Read access; NULL when the tile does not exist. The pointer stays valid
 * until the next mutation of that key. */
const ie_tile *ie_tile_store_get(const ie_tile_store *s, ie_tile_key k);

/* Write access with copy-on-write. Creates a zeroed tile if missing and
 * clones a shared tile first. Returns a pointer to the pixel data. */
void *ie_tile_store_write(ie_tile_store *s, ie_tile_key k);

/* Replace the tile at k with t (ownership of one reference moves into the
 * store; t may be NULL to remove). Returns the previous tile, whose reference
 * moves to the caller (may be NULL). Used by undo to swap snapshots. */
ie_tile *ie_tile_store_swap(ie_tile_store *s, ie_tile_key k, ie_tile *t);

typedef void (*ie_tile_visit_fn)(ie_tile_key k, const ie_tile *t, void *user);
void ie_tile_store_foreach(const ie_tile_store *s, ie_tile_visit_fn fn, void *user);

/* Level of detail: rebuild the tile at `parent` (level L) from its four
 * children at level L+1 with a 2x2 box filter. Missing children count as
 * transparent. Removes the parent if all four children are missing.
 * Supported formats: RGBA8, RGBA32F, A8. Returns false for others. */
bool ie_tile_store_build_parent(ie_tile_store *s, ie_tile_key parent);
/* The same when only the children of [x0, x1) x [y0, y1) have changed. */
bool ie_tile_store_build_part(ie_tile_store *s, ie_tile_key parent, int x0, int y0, int x1, int y1);

#ifdef __cplusplus
}
#endif
#endif
