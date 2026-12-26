/* SPDX-License-Identifier: MIT */
#include "ie/ie_undo.h"

#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef enum { ENTRY_TILE, ENTRY_COMMAND } entry_kind;

typedef struct entry {
    entry_kind kind;
    union {
        struct {
            ie_tile_store *store;
            ie_tile_key key;
            ie_tile *tile;
        } t; /* tile = the other state */
        struct {
            ie_undo_command cmd;
            void *data;
        } c;
    } u;
} entry;

typedef struct txn {
    char *label;
    entry *entries;
    size_t count, cap;
    size_t bytes; /* pixel memory held by tile entries, counted at commit */
    uint64_t id;  /* unique per committed step */
} txn;

struct ie_undo {
    txn *steps; /* [0, done) can be undone; [done, count) can be redone */
    size_t count, done, cap, max_steps;
    txn open;
    bool in_txn;
    size_t max_bytes; /* 0 = no limit */
    uint64_t next_id; /* ids handed out so far */
    uint64_t base_id; /* state before steps[0] */
    ie_undo_tile_fn on_tile;
    ie_undo_fn on_step;
    void *on_step_user;
    uint64_t commits;
    void *on_tile_user;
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
        if (e->kind == ENTRY_TILE)
            ie_tile_unref(e->u.t.tile);
        else if (e->u.c.cmd.free)
            e->u.c.cmd.free(e->u.c.data);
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
        t->entries = e;
        t->cap = cap;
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

static void swap_tile(ie_undo *u, entry *e) {
    /* Put the stored state back and keep the current one for the reverse. */
    e->u.t.tile = ie_tile_store_swap(e->u.t.store, e->u.t.key, e->u.t.tile);
    if (u->on_tile) u->on_tile(e->u.t.store, e->u.t.key, u->on_tile_user);
}

static void revert_txn(ie_undo *u, txn *t) {
    for (size_t i = t->count; i-- > 0;) {
        entry *e = &t->entries[i];
        if (e->kind == ENTRY_TILE)
            swap_tile(u, e);
        else
            e->u.c.cmd.revert(e->u.c.data);
    }
}

static void drop_oldest(ie_undo *u) {
    u->base_id = u->steps[0].id;
    txn_free(&u->steps[0]);
    memmove(u->steps, u->steps + 1, (u->count - 1) * sizeof(txn));
    u->count--;
    u->done--;
}

/* Tiles that only the history holds cost memory; the live document's own
 * tiles are counted by nobody here. */
static size_t txn_bytes(const txn *t) {
    size_t n = 0;
    for (size_t i = 0; i < t->count; i++)
        if (t->entries[i].kind == ENTRY_TILE && t->entries[i].u.t.tile) n += ie_tile_bytes(t->entries[i].u.t.tile);
    return n;
}

/* Keep the pixel memory of the undo side within budget, but always keep the
 * newest step. */
static void trim(ie_undo *u) {
    if (!u->max_bytes) return;
    size_t total = 0;
    for (size_t i = 0; i < u->count; i++) total += u->steps[i].bytes;
    while (total > u->max_bytes && u->done > 1) {
        total -= u->steps[0].bytes;
        drop_oldest(u);
    }
}

static void end_with(ie_undo *u, uint64_t id) {
    assert(u->in_txn);
    u->in_txn = false;
    if (u->open.count == 0) {
        txn_free(&u->open);
        return;
    }
    /* A new edit discards the redo branch. */
    for (size_t i = u->done; i < u->count; i++) txn_free(&u->steps[i]);
    u->count = u->done;
    if (u->count == u->max_steps) drop_oldest(u);
    if (u->count == u->cap) {
        size_t cap = u->cap ? u->cap * 2 : 32;
        txn *s = (txn *)realloc(u->steps, cap * sizeof(txn));
        if (s) {
            u->steps = s;
            u->cap = cap;
        } else if (u->count)
            drop_oldest(u); /* reuse the oldest slot */
        else {
            u->base_id = id;
            txn_free(&u->open);
            return;
        }
    }
    u->open.id = id;
    u->open.bytes = txn_bytes(&u->open);
    u->steps[u->count++] = u->open;
    u->done = u->count;
    memset(&u->open, 0, sizeof u->open);
    u->commits++;
    trim(u);
    if (u->on_step) u->on_step(IE_UNDO_RECORDED, u->steps[u->done - 1].label, u->on_step_user);
}

void ie_undo_end(ie_undo *u) { end_with(u, ++u->next_id); }
void ie_undo_end_neutral(ie_undo *u) { end_with(u, ie_undo_state_id(u)); }

void ie_undo_set_budget(ie_undo *u, size_t max_bytes) {
    u->max_bytes = max_bytes;
    if (!u->in_txn) trim(u);
}

void ie_undo_cancel(ie_undo *u) {
    assert(u->in_txn);
    u->in_txn = false;
    revert_txn(u, &u->open);
    txn_free(&u->open);
}

void ie_undo_set_tile_listener(ie_undo *u, ie_undo_tile_fn fn, void *user) {
    u->on_tile = fn;
    u->on_tile_user = user;
}

uint64_t ie_undo_state_id(const ie_undo *u) { return u->done ? u->steps[u->done - 1].id : u->base_id; }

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

bool ie_undo_record_command(ie_undo *u, const ie_undo_command *cmd, void *data) {
    assert(u->in_txn);
    entry *e = txn_push(&u->open);
    if (!e) {
        if (cmd->free) cmd->free(data);
        return false;
    }
    e->kind = ENTRY_COMMAND;
    e->u.c.cmd = *cmd;
    e->u.c.data = data;
    return true;
}

bool ie_undo_undo(ie_undo *u) {
    if (u->in_txn || u->done == 0) return false;
    revert_txn(u, &u->steps[--u->done]);
    if (u->on_step) u->on_step(IE_UNDO_UNDONE, NULL, u->on_step_user);
    return true;
}

bool ie_undo_redo(ie_undo *u) {
    if (u->in_txn || u->done == u->count) return false;
    txn *t = &u->steps[u->done++];
    for (size_t i = 0; i < t->count; i++) {
        entry *e = &t->entries[i];
        if (e->kind == ENTRY_TILE)
            swap_tile(u, e);
        else
            e->u.c.cmd.apply(e->u.c.data);
    }
    if (u->on_step) u->on_step(IE_UNDO_REDONE, NULL, u->on_step_user);
    return true;
}

size_t ie_undo_depth(const ie_undo *u) { return u->done; }
size_t ie_undo_redo_depth(const ie_undo *u) { return u->count - u->done; }
const char *ie_undo_label(const ie_undo *u) { return u->done ? u->steps[u->done - 1].label : NULL; }

uint64_t ie_undo_commits(const ie_undo *u) { return u->commits; }

void ie_undo_set_listener(ie_undo *u, ie_undo_fn fn, void *user) {
    u->on_step = fn;
    u->on_step_user = user;
}

/* Reverting goes through the entries backwards and redoing forwards, so the
 * entries of several steps in a row work as those of one. */
void ie_undo_group(ie_undo *u, size_t n, const char *label) {
    if (n > u->done) n = u->done;
    if (u->in_txn || !n) return;
    const size_t first = u->done - n;
    txn *into = &u->steps[first];
    size_t total = 0;
    for (size_t i = first; i < u->done; i++) total += u->steps[i].count;
    entry *e = (entry *)realloc(into->entries, (total ? total : 1) * sizeof *e);
    if (!e) return; /* they stay separate */
    into->entries = e;
    into->cap = total;
    for (size_t i = first + 1; i < u->done; i++) {
        txn *t = &u->steps[i];
        memcpy(into->entries + into->count, t->entries, t->count * sizeof *e);
        into->count += t->count;
        into->bytes += t->bytes;
        into->id = t->id;
        free(t->entries);
        free(t->label);
    }
    char *name = dup_str(label);
    if (name) {
        free(into->label);
        into->label = name;
    }
    memmove(u->steps + first + 1, u->steps + u->done, (u->count - u->done) * sizeof *into);
    u->count -= n - 1;
    u->done = first + 1;
}
