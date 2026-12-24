/* SPDX-License-Identifier: MIT */
#include "ie/ie_undo.h"

#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef enum { ENTRY_TILE, ENTRY_COMMAND } entry_kind;

typedef struct entry {
    entry_kind kind;
    union {
        struct { ie_tile_store *store; ie_tile_key key; ie_tile *tile; } t; /* tile = the other state */
        struct { ie_undo_command cmd; void *data; } c;
    } u;
} entry;

typedef struct txn {
    char  *label;
    entry *entries;
    size_t count, cap;
} txn;

struct ie_undo {
    txn   *steps;      /* [0, done) can be undone; [done, count) can be redone */
    size_t count, done, cap, max_steps;
    txn    open;
    bool   in_txn;
};

static char *dup_str(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

static void txn_free(txn *t) {
    for (size_t i = 0; i < t->count; i++) {
        entry *e = &t->entries[i];
        if (e->kind == ENTRY_TILE) ie_tile_unref(e->u.t.tile);
        else if (e->u.c.cmd.free) e->u.c.cmd.free(e->u.c.data);
    }
    free(t->entries);
    free(t->label);
    memset(t, 0, sizeof *t);
}

static entry *txn_push(txn *t) {
    if (t->count == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 16;
        entry *e = (entry *)realloc(t->entries, cap * sizeof(entry));
        if (!e) return NULL;
        t->entries = e; t->cap = cap;
    }
    return &t->entries[t->count++];
}

ie_undo *ie_undo_new(size_t max_steps) {
    ie_undo *u = (ie_undo *)calloc(1, sizeof *u);
    if (u) u->max_steps = max_steps ? max_steps : 1;
    return u;
}

void ie_undo_free(ie_undo *u) {
    if (!u) return;
    for (size_t i = 0; i < u->count; i++) txn_free(&u->steps[i]);
    free(u->steps);
    txn_free(&u->open);
    free(u);
}

void ie_undo_begin(ie_undo *u, const char *label) {
    assert(!u->in_txn && "nested undo transactions are not supported");
    memset(&u->open, 0, sizeof u->open);
    u->open.label = dup_str(label ? label : "");
    u->in_txn = true;
}

bool ie_undo_in_transaction(const ie_undo *u) { return u->in_txn; }

void ie_undo_end(ie_undo *u) {
    assert(u->in_txn);
    u->in_txn = false;
    if (u->open.count == 0) { txn_free(&u->open); return; }
    /* A new edit discards the redo branch. */
    for (size_t i = u->done; i < u->count; i++) txn_free(&u->steps[i]);
    u->count = u->done;
    if (u->count == u->max_steps) {
        txn_free(&u->steps[0]);
        memmove(u->steps, u->steps + 1, (u->count - 1) * sizeof(txn));
        u->count--;
    }
    if (u->count == u->cap) {
        size_t cap = u->cap ? u->cap * 2 : 32;
        txn *s = (txn *)realloc(u->steps, cap * sizeof(txn));
        if (!s) { txn_free(&u->open); return; }
        u->steps = s; u->cap = cap;
    }
    u->steps[u->count++] = u->open;
    u->done = u->count;
    memset(&u->open, 0, sizeof u->open);
}

void *ie_undo_write_tile(ie_undo *u, ie_tile_store *s, ie_tile_key k) {
    if (u && u->in_txn) {
        bool seen = false;
        /* Linear scan is fine for the scaffold; a stroke-sized hash set
         * replaces it when strokes touch thousands of tiles. */
        for (size_t i = 0; i < u->open.count && !seen; i++) {
            const entry *e = &u->open.entries[i];
            seen = e->kind == ENTRY_TILE && e->u.t.store == s && ie_key_eq(e->u.t.key, k);
        }
        if (!seen) {
            entry *e = txn_push(&u->open);
            if (!e) return NULL;
            e->kind = ENTRY_TILE;
            e->u.t.store = s;
            e->u.t.key = k;
            /* Keep a reference to the pre-edit tile (may be NULL = absent).
             * Holding it makes the store clone on the write below. */
            e->u.t.tile = ie_tile_ref((ie_tile *)ie_tile_store_get(s, k));
        }
    }
    return ie_tile_store_write(s, k);
}

void ie_undo_record_command(ie_undo *u, const ie_undo_command *cmd, void *data) {
    assert(u->in_txn);
    entry *e = txn_push(&u->open);
    if (!e) { if (cmd->free) cmd->free(data); return; }
    e->kind = ENTRY_COMMAND;
    e->u.c.cmd = *cmd;
    e->u.c.data = data;
}

static void swap_tile(entry *e) {
    /* Put the stored state back and keep the current one for the reverse. */
    e->u.t.tile = ie_tile_store_swap(e->u.t.store, e->u.t.key, e->u.t.tile);
}

bool ie_undo_undo(ie_undo *u) {
    if (u->in_txn || u->done == 0) return false;
    txn *t = &u->steps[--u->done];
    for (size_t i = t->count; i-- > 0;) {
        entry *e = &t->entries[i];
        if (e->kind == ENTRY_TILE) swap_tile(e);
        else e->u.c.cmd.revert(e->u.c.data);
    }
    return true;
}

bool ie_undo_redo(ie_undo *u) {
    if (u->in_txn || u->done == u->count) return false;
    txn *t = &u->steps[u->done++];
    for (size_t i = 0; i < t->count; i++) {
        entry *e = &t->entries[i];
        if (e->kind == ENTRY_TILE) swap_tile(e);
        else e->u.c.cmd.apply(e->u.c.data);
    }
    return true;
}

size_t ie_undo_depth(const ie_undo *u)      { return u->done; }
size_t ie_undo_redo_depth(const ie_undo *u) { return u->count - u->done; }
const char *ie_undo_label(const ie_undo *u) { return u->done ? u->steps[u->done - 1].label : NULL; }
