/* SPDX-License-Identifier: MIT */
#include "ie/ie_tile.h"

#include <stdlib.h>
#include <string.h>
#include <assert.h>

#if defined(_MSC_VER)
#  include <intrin.h>
#  define IE_ATOMIC_INC32(p)       ((uint32_t)_InterlockedIncrement((volatile long *)(p)))
#  define IE_ATOMIC_DEC32(p)       ((uint32_t)_InterlockedDecrement((volatile long *)(p)))
#  define IE_ATOMIC_LOAD32(p)      ((uint32_t)_InterlockedOr((volatile long *)(p), 0))
#  define IE_ATOMIC_ADD_LIVE(p, v) _InterlockedExchangeAdd((volatile long *)(p), (v))
typedef long live_count; /* the 64-bit intrinsic is missing on 32-bit x86 */
#else
typedef int64_t live_count;
#  define IE_ATOMIC_INC32(p)       __atomic_add_fetch((p), 1u, __ATOMIC_RELAXED)
#  define IE_ATOMIC_DEC32(p)       __atomic_sub_fetch((p), 1u, __ATOMIC_ACQ_REL)
#  define IE_ATOMIC_LOAD32(p)      __atomic_load_n((p), __ATOMIC_ACQUIRE)
#  define IE_ATOMIC_ADD_LIVE(p, v) __atomic_fetch_add((p), (v), __ATOMIC_RELAXED)
#endif

struct ie_tile {
    uint32_t refcount;
    ie_format fmt;
    /* pixel data follows, 16-byte aligned by the allocation below */
};

#define IE_TILE_HEADER 16u

static live_count g_live_tiles = 0;

size_t ie_format_bpp(ie_format fmt) {
    switch (fmt) {
    case IE_FMT_RGBA8: return 4;
    case IE_FMT_RGBA16: return 8;
    case IE_FMT_RGBA16F: return 8;
    case IE_FMT_RGBA32F: return 16;
    case IE_FMT_A8: return 1;
    case IE_FMT_A16: return 2;
    default: return 0;
    }
}

static void *tile_pixels(const ie_tile *t) { return (uint8_t *)t + IE_TILE_HEADER; }

ie_tile *ie_tile_new(ie_format fmt) {
    size_t bytes = ie_format_bpp(fmt) * IE_TILE_PIXELS;
    assert(bytes != 0);
    ie_tile *t = (ie_tile *)calloc(1, IE_TILE_HEADER + bytes);
    if (!t) return NULL;
    t->refcount = 1;
    t->fmt = fmt;
    IE_ATOMIC_ADD_LIVE(&g_live_tiles, 1);
    return t;
}

ie_tile *ie_tile_clone(const ie_tile *src) {
    ie_tile *t = ie_tile_new(src->fmt);
    if (t) memcpy(tile_pixels(t), tile_pixels(src), ie_tile_bytes(src));
    return t;
}

ie_tile *ie_tile_ref(ie_tile *t) {
    if (t) IE_ATOMIC_INC32(&t->refcount);
    return t;
}

void ie_tile_unref(ie_tile *t) {
    if (t && IE_ATOMIC_DEC32(&t->refcount) == 0) {
        IE_ATOMIC_ADD_LIVE(&g_live_tiles, -1);
        free(t);
    }
}

uint32_t ie_tile_refcount(const ie_tile *t) { return IE_ATOMIC_LOAD32((uint32_t *)&t->refcount); }
ie_format ie_tile_format(const ie_tile *t) { return t->fmt; }
const void *ie_tile_data(const ie_tile *t) { return tile_pixels(t); }
size_t ie_tile_bytes(const ie_tile *t) { return ie_format_bpp(t->fmt) * IE_TILE_PIXELS; }
int64_t ie_tile_live_count(void) { return g_live_tiles; }

/* ---- sparse store: open addressing, linear probing, backward-shift delete ---- */

typedef struct slot {
    ie_tile_key key;
    ie_tile *tile; /* NULL = empty slot */
} slot;

struct ie_tile_store {
    ie_format fmt;
    size_t count;
    size_t cap; /* power of two */
    slot *slots;
};

static uint64_t hash_key(ie_tile_key k) {
    /* 64-bit mix (splitmix64 finaliser) over the three fields. */
    uint64_t h = (uint64_t)k.tx * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t)k.ty + 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
    h ^= (uint64_t)(uint32_t)k.level * 0x165667B19E3779F9ull;
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 31;
    return h;
}

ie_tile_store *ie_tile_store_new(ie_format fmt) {
    ie_tile_store *s = (ie_tile_store *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->fmt = fmt;
    s->cap = 64;
    s->slots = (slot *)calloc(s->cap, sizeof(slot));
    if (!s->slots) {
        free(s);
        return NULL;
    }
    return s;
}

void ie_tile_store_free(ie_tile_store *s) {
    if (!s) return;
    for (size_t i = 0; i < s->cap; i++) ie_tile_unref(s->slots[i].tile);
    free(s->slots);
    free(s);
}

ie_format ie_tile_store_format(const ie_tile_store *s) { return s->fmt; }
size_t ie_tile_store_count(const ie_tile_store *s) { return s->count; }

static size_t find_slot(const ie_tile_store *s, ie_tile_key k) {
    size_t mask = s->cap - 1, i = (size_t)hash_key(k) & mask;
    while (s->slots[i].tile && !ie_key_eq(s->slots[i].key, k)) i = (i + 1) & mask;
    return i; /* either the key's slot or the empty slot where it would go */
}

static bool grow(ie_tile_store *s) {
    size_t old_cap = s->cap;
    slot *old = s->slots;
    s->cap = old_cap * 2;
    s->slots = (slot *)calloc(s->cap, sizeof(slot));
    if (!s->slots) {
        s->slots = old;
        s->cap = old_cap;
        return false;
    }
    for (size_t i = 0; i < old_cap; i++) {
        if (old[i].tile) s->slots[find_slot(s, old[i].key)] = old[i];
    }
    free(old);
    return true;
}

const ie_tile *ie_tile_store_get(const ie_tile_store *s, ie_tile_key k) { return s->slots[find_slot(s, k)].tile; }

static void remove_at(ie_tile_store *s, size_t i) {
    size_t mask = s->cap - 1;
    s->slots[i].tile = NULL;
    s->count--;
    /* Backward-shift: move later entries of the probe run into the hole. */
    size_t j = i;
    for (;;) {
        j = (j + 1) & mask;
        if (!s->slots[j].tile) break;
        size_t home = (size_t)hash_key(s->slots[j].key) & mask;
        bool movable = (i <= j) ? (home <= i || home > j) : (home <= i && home > j);
        if (movable) {
            s->slots[i] = s->slots[j];
            s->slots[j].tile = NULL;
            i = j;
        }
    }
}

ie_tile *ie_tile_store_swap(ie_tile_store *s, ie_tile_key k, ie_tile *t) {
    assert(!t || t->fmt == s->fmt);
    size_t i = find_slot(s, k);
    ie_tile *prev = s->slots[i].tile;
    if (prev) {
        if (t)
            s->slots[i].tile = t;
        else
            remove_at(s, i);
        return prev;
    }
    if (!t) return NULL;
    if ((s->count + 1) * 10 > s->cap * 7) {
        /* If growing fails, carry on in the current table as long as one slot
         * stays empty, which lookups need to terminate. */
        if (!grow(s) && s->count + 2 > s->cap) {
            ie_tile_unref(t);
            return NULL;
        }
        i = find_slot(s, k);
    }
    s->slots[i].key = k;
    s->slots[i].tile = t;
    s->count++;
    return NULL;
}

void *ie_tile_store_write(ie_tile_store *s, ie_tile_key k) {
    size_t i = find_slot(s, k);
    ie_tile *t = s->slots[i].tile;
    if (!t) {
        t = ie_tile_new(s->fmt);
        if (!t) return NULL;
        ie_tile_store_swap(s, k, t);
        return ie_tile_store_get(s, k) ? tile_pixels(t) : NULL;
    }
    if (ie_tile_refcount(t) > 1) { /* shared: copy on write */
        ie_tile *c = ie_tile_clone(t);
        if (!c) return NULL;
        s->slots[i].tile = c;
        ie_tile_unref(t);
        t = c;
    }
    return tile_pixels(t);
}

void ie_tile_store_foreach(const ie_tile_store *s, ie_tile_visit_fn fn, void *user) {
    for (size_t i = 0; i < s->cap; i++)
        if (s->slots[i].tile) fn(s->slots[i].key, s->slots[i].tile, user);
}

/* ---- level of detail ---- */

/* The part [x0, x1) x [y0, y1) of a parent from its four children. */
static void shrink(ie_format fmt, uint8_t *out, const ie_tile *const kids[4], int x0, int y0, int x1, int y1) {
    const int half = IE_TILE_SIZE / 2;
    const size_t bpp = ie_format_bpp(fmt);
    for (int q = 0; q < 4; q++) {
        const int ox = (q & 1) * half, oy = (q >> 1) * half;
        const int ax = x0 > ox ? x0 : ox, bx = x1 < ox + half ? x1 : ox + half;
        const int ay = y0 > oy ? y0 : oy, by = y1 < oy + half ? y1 : oy + half;
        if (ax >= bx) continue;
        for (int y = ay; y < by; y++) {
            uint8_t *o = out + ((size_t)y * IE_TILE_SIZE + (size_t)ax) * bpp;
            if (!kids[q]) { /* transparent */
                memset(o, 0, (size_t)(bx - ax) * bpp);
                continue;
            }
            const uint8_t *p = (const uint8_t *)ie_tile_data(kids[q]) +
                               ((size_t)(y - oy) * 2 * IE_TILE_SIZE + (size_t)(ax - ox) * 2) * bpp;
            const size_t line = IE_TILE_SIZE * bpp;
            for (int x = ax; x < bx; x++, o += bpp, p += bpp * 2) {
                if (fmt == IE_FMT_RGBA32F) {
                    const float *a = (const float *)p, *b = (const float *)(p + line);
                    for (size_t c = 0; c < 4; c++) ((float *)o)[c] = 0.25f * (a[c] + a[c + 4] + b[c] + b[c + 4]);
                } else if (fmt == IE_FMT_A8)
                    *o = (uint8_t)((p[0] + p[1] + p[line] + p[line + 1] + 2) / 4);
                else {
                    /* Box filter with rounding. RGBA8 is straight alpha, so
                     * colour is weighted by alpha to avoid dark fringes. */
                    const uint8_t *k[4] = { p, p + 4, p + line, p + line + 4 };
                    unsigned a = 0, s[3] = { 0, 0, 0 };
                    for (int i = 0; i < 4; i++) {
                        a += k[i][3];
                        for (int c = 0; c < 3; c++) s[c] += (unsigned)k[i][c] * k[i][3];
                    }
                    if (a == 4 * 255) /* the usual case, without a slow division */
                        for (int c = 0; c < 3; c++) o[c] = (uint8_t)((k[0][c] + k[1][c] + k[2][c] + k[3][c] + 2) / 4);
                    else
                        for (int c = 0; c < 3; c++) o[c] = (uint8_t)(a ? (s[c] + a / 2) / a : 0u);
                    o[3] = (uint8_t)((a + 2) / 4);
                }
            }
        }
    }
}

static bool kids_of(ie_tile_store *s, ie_tile_key parent, const ie_tile *kids[4]) {
    bool any = false;
    for (int q = 0; q < 4; q++) {
        kids[q] = ie_tile_store_get(s, ie_key(parent.level + 1, parent.tx * 2 + (q & 1), parent.ty * 2 + (q >> 1)));
        any |= kids[q] != NULL;
    }
    return any;
}

bool ie_tile_store_build_parent(ie_tile_store *s, ie_tile_key parent) {
    if (s->fmt != IE_FMT_RGBA8 && s->fmt != IE_FMT_RGBA32F && s->fmt != IE_FMT_A8) return false;
    const ie_tile *kids[4];
    ie_tile *out = NULL;
    if (kids_of(s, parent, kids)) {
        if (!(out = ie_tile_new(s->fmt))) return false;
        shrink(s->fmt, (uint8_t *)tile_pixels(out), kids, 0, 0, IE_TILE_SIZE, IE_TILE_SIZE);
    }
    ie_tile_unref(ie_tile_store_swap(s, parent, out));
    return true;
}

bool ie_tile_store_build_part(ie_tile_store *s, ie_tile_key parent, int x0, int y0, int x1, int y1) {
    const ie_tile *kids[4];
    if (!ie_tile_store_get(s, parent) || !kids_of(s, parent, kids)) return ie_tile_store_build_parent(s, parent);
    if (s->fmt != IE_FMT_RGBA8 && s->fmt != IE_FMT_RGBA32F && s->fmt != IE_FMT_A8) return false;
    uint8_t *out = (uint8_t *)ie_tile_store_write(s, parent);
    if (!out) return false;
    /* Writing may have moved the list of tiles, but not the tiles. */
    shrink(s->fmt, out, kids, x0, y0, x1, y1);
    return true;
}
