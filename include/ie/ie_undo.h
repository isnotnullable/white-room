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
    void (*apply)(void *data);  /* redo */
    void (*revert)(void *data); /* undo */
    void (*free)(void *data);   /* optional */
} ie_undo_command;

ie_undo *ie_undo_new(size_t max_steps);
void ie_undo_free(ie_undo *u);

void ie_undo_begin(ie_undo *u, const char *label);
void ie_undo_end(ie_undo *u); /* empty transactions are dropped */
/* The same for a step that does not change what a file would hold: the state id
 * stays as it was. */
void ie_undo_end_neutral(ie_undo *u);
void ie_undo_cancel(ie_undo *u); /* revert and forget the open transaction */
bool ie_undo_in_transaction(const ie_undo *u);

/* Write access to a tile, recorded in the open transaction the first time a
 * key is touched. Use this instead of ie_tile_store_write for undoable edits. */
void *ie_undo_write_tile(ie_undo *u, ie_tile_store *s, ie_tile_key k);

/* Record a structural edit. On failure `data` is freed and nothing is recorded,
 * so call this before changing anything. */
bool ie_undo_record_command(ie_undo *u, const ie_undo_command *cmd, void *data);

bool ie_undo_undo(ie_undo *u);
bool ie_undo_redo(ie_undo *u);
size_t ie_undo_depth(const ie_undo *u); /* steps available to undo */
size_t ie_undo_redo_depth(const ie_undo *u);
/* Drop the oldest steps while the tiles they hold exceed max_bytes (0 = no
 * limit). The newest step is always kept. */
void ie_undo_set_budget(ie_undo *u, size_t max_bytes);
/* How many steps were ever recorded. It only grows. */
uint64_t ie_undo_commits(const ie_undo *u);
/* Make the newest n steps that can be undone into one. */
void ie_undo_group(ie_undo *u, size_t n, const char *label);
/* Told about every step that is recorded, undone or redone. */
typedef enum ie_undo_event { IE_UNDO_RECORDED, IE_UNDO_UNDONE, IE_UNDO_REDONE } ie_undo_event;
typedef void (*ie_undo_fn)(ie_undo_event e, const char *label, void *user);
void ie_undo_set_listener(ie_undo *u, ie_undo_fn fn, void *user); /* NULL to stop */
/* Identifies the current state: equal ids mean equal content. */
uint64_t ie_undo_state_id(const ie_undo *u);
/* Called for each tile that undo, redo or cancel replaced. */
typedef void (*ie_undo_tile_fn)(ie_tile_store *s, ie_tile_key k, void *user);
void ie_undo_set_tile_listener(ie_undo *u, ie_undo_tile_fn fn, void *user);
const char *ie_undo_label(const ie_undo *u); /* label of next undo, or NULL */

#ifdef __cplusplus
}
#endif
#endif
