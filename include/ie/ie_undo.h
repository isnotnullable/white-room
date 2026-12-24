/* SPDX-License-Identifier: MIT */
#ifndef IE_UNDO_H
#define IE_UNDO_H

#include "ie_tile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Linear undo history built from transactions. A transaction holds
 *  - tile snapshots: the tile pointer that was in place before the first write
 *    in this transaction (copy-on-write makes this a refcount, not a copy);
 *  - commands: structural edits with apply/revert callbacks.
 * Undo and redo both swap the stored tile with the current one, so a single
 * entry serves both directions. */
typedef struct ie_undo ie_undo;

typedef struct ie_undo_command {
    void (*apply)(void *data);   /* redo */
    void (*revert)(void *data);  /* undo */
    void (*free)(void *data);    /* optional */
} ie_undo_command;

ie_undo    *ie_undo_new(size_t max_steps);
void        ie_undo_free(ie_undo *u);

void        ie_undo_begin(ie_undo *u, const char *label);
void        ie_undo_end(ie_undo *u);            /* empty transactions are dropped */
bool        ie_undo_in_transaction(const ie_undo *u);

/* Write access to a tile, recorded in the open transaction the first time a
 * key is touched. Use this instead of ie_tile_store_write for undoable edits. */
void       *ie_undo_write_tile(ie_undo *u, ie_tile_store *s, ie_tile_key k);

/* Record a structural edit that has already been applied. */
void        ie_undo_record_command(ie_undo *u, const ie_undo_command *cmd, void *data);

bool        ie_undo_undo(ie_undo *u);
bool        ie_undo_redo(ie_undo *u);
size_t      ie_undo_depth(const ie_undo *u);     /* steps available to undo */
size_t      ie_undo_redo_depth(const ie_undo *u);
const char *ie_undo_label(const ie_undo *u);     /* label of next undo, or NULL */

#ifdef __cplusplus
}
#endif
#endif
