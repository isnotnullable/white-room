/* SPDX-License-Identifier: MIT */
/* The .iem file: an infinite document. All numbers are little endian.
 *
 *   8 bytes  magic, u32 format version (1), u32 CRC-32 of everything after it
 *   u32 node count, i32 level of node 0, u32 start node (level 0)
 *   u32 view node, 3 x f64 x and y of the view's middle and zoom, 4 bytes paper colour (RGBA)
 *   u32 layer count, u32 active layer
 *   per node but the first: u32 parent (an earlier node), u8 quadrant
 *   per layer, bottom first: u16 name length, name (UTF-8), u32 opacity in
 *     millionths, u8 visible, u8 blend mode (ie_blend), u32 tile count
 *     per tile: u32 node, u32 size, zlib stream of 256 x 256 RGBA8 pixels
 *
 * Node 0 is the coarsest one. Only nodes that lead to a tile, the view or the
 * start are written. */
#include "infinite.h"
#include "infinite_io.h"
#include "deflate.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

static const char MAGIC[8] = { 'I', 'E', 'M', 'D', 'O', 'C', 0x1A, '\n' };
#define TILE_BYTES (IE_TILE_PIXELS * 4)

bool iem_is(const uint8_t *data, size_t len) { return len >= 16 && memcmp(data, MAGIC, 8) == 0; }

/* ---- writing ---- */

static void put(ie_buf *b, uint64_t v, int bytes) {
    uint8_t p[8];
    for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i));
    ie_buf_append(b, p, (size_t)bytes);
}
static void put_f64(ie_buf *b, double v) { uint64_t u; memcpy(&u, &v, 8); put(b, u, 8); }

typedef struct save {
    const ie_space *sp;
    int32_t        *index;      /* 0 = not needed, else 1 + place in the file */
    ie_buf         *out;
    bool            ok;
} save;

static void need(save *s, int32_t n) {
    for (; n >= 0 && !s->index[n]; n = s->sp->v[n].parent) s->index[n] = 1;
}
static void need_visit(ie_tile_key k, const ie_tile *t, void *user) { (void)t; need((save *)user, (int32_t)k.tx); }

static void tile_visit(ie_tile_key k, const ie_tile *t, void *user) {
    save *s = (save *)user;
    int n = 0;
    if (!s->ok) return;
    unsigned char *z = ie_zlib_compress((unsigned char *)(uintptr_t)ie_tile_data(t), TILE_BYTES, &n, 4);
    if (!z) { s->ok = false; return; }
    put(s->out, (uint32_t)(s->index[k.tx] - 1), 4);
    put(s->out, (uint32_t)n, 4);
    ie_buf_append(s->out, z, (size_t)n);
    free(z);
    s->ok = !s->out->failed;
}

bool iem_encode(const ie_doc *d, ie_buf *out) {
    const ie_space *sp = d->space;
    save s = { sp, (int32_t *)calloc((size_t)sp->n, sizeof(int32_t)), out, true };
    int32_t *order = (int32_t *)malloc((size_t)sp->n * sizeof(int32_t));
    if (!s.index || !order) { free(s.index); free(order); return false; }
    need(&s, sp->home);
    need(&s, d->cam.node);
    for (int i = 0; i < d->list.count; i++) ie_tile_store_foreach(d->list.items[i].px->store, need_visit, &s);
    /* Breadth first from the root, so that parents come before children. */
    int32_t count = 0;
    order[count++] = sp->root;
    s.index[sp->root] = 1;
    for (int32_t i = 0; i < count; i++)
        for (int q = 0; q < 4; q++) {
            const int32_t c = sp->v[order[i]].child[q];
            if (c < 0 || !s.index[c]) continue;
            order[count++] = c;
            s.index[c] = count;
        }

    const size_t start = out->len;
    ie_buf_append(out, MAGIC, 8);
    put(out, 1, 4);
    put(out, 0, 4);                      /* CRC, filled in below */
    put(out, (uint32_t)count, 4);
    put(out, (uint32_t)sp->v[sp->root].level, 4);
    put(out, (uint32_t)(s.index[sp->home] - 1), 4);
    put(out, (uint32_t)(s.index[d->cam.node] - 1), 4);
    put_f64(out, d->cam.x + d->cam.w * 0.5 / d->cam.zoom);
    put_f64(out, d->cam.y + d->cam.h * 0.5 / d->cam.zoom);
    put_f64(out, d->cam.zoom);
    ie_buf_append(out, d->paper, 4);
    put(out, (uint32_t)d->list.count, 4);
    put(out, (uint32_t)(d->list.active < 0 ? 0 : d->list.active), 4);
    for (int32_t i = 1; i < count; i++) {
        put(out, (uint32_t)(s.index[sp->v[order[i]].parent] - 1), 4);
        put(out, sp->v[order[i]].q, 1);
    }
    for (int i = 0; i < d->list.count && s.ok; i++) {
        const layer_item *it = &d->list.items[i];
        const size_t nl = strlen(it->props.name);
        put(out, nl, 2);
        ie_buf_append(out, it->props.name, nl);
        put(out, (uint32_t)lrintf(it->props.opacity * 1000000.0f), 4);
        put(out, it->props.visible, 1);
        put(out, (uint32_t)it->props.blend, 1);
        put(out, ie_tile_store_count(it->px->store), 4);
        ie_tile_store_foreach(it->px->store, tile_visit, &s);
    }
    free(s.index);
    free(order);
    if (!s.ok || out->failed) return false;
    const uint32_t crc = ie_io_crc32(out->data + start + 16, out->len - start - 16);
    for (int i = 0; i < 4; i++) out->data[start + 12 + (size_t)i] = (uint8_t)(crc >> (8 * i));
    return true;
}

/* ---- reading ---- */

typedef struct reader { const uint8_t *p, *end; bool bad; } reader;

static const uint8_t *take(reader *r, size_t n) {
    if (r->bad || (size_t)(r->end - r->p) < n) { r->bad = true; return NULL; }
    const uint8_t *p = r->p;
    r->p += n;
    return p;
}
static uint64_t get(reader *r, int bytes) {
    const uint8_t *p = take(r, (size_t)bytes);
    uint64_t v = 0;
    for (int i = 0; p && i < bytes; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}
static double get_f64(reader *r) { const uint64_t u = get(r, 8); double v; memcpy(&v, &u, 8); return v; }

static ie_doc *fail(ie_doc *d, char *err, size_t errlen, const char *why) {
    if (err && errlen) snprintf(err, errlen, "%s", why);
    ie_doc_free(d);
    return NULL;
}

ie_doc *iem_decode(const uint8_t *data, size_t len, bool *simplified, char *err, size_t errlen) {
    static const char DAMAGED[] = "The project file is damaged.", MEMORY[] = "Out of memory.";
    reader r = { data + 8, data + len, false };
    if (get(&r, 4) != 1) return fail(NULL, err, errlen, "This project was made by a newer version of the editor.");
    if (get(&r, 4) != ie_io_crc32(data + 16, len - 16)) return fail(NULL, err, errlen, DAMAGED);
    const uint32_t nodes = (uint32_t)get(&r, 4);
    const int32_t root_level = (int32_t)(uint32_t)get(&r, 4);
    const uint32_t home = (uint32_t)get(&r, 4), cam = (uint32_t)get(&r, 4);
    ie_view v;
    memset(&v, 0, sizeof v);
    v.x = get_f64(&r); v.y = get_f64(&r); v.zoom = get_f64(&r);
    const uint8_t *paper = take(&r, 4);
    const uint32_t layers = (uint32_t)get(&r, 4), active = (uint32_t)get(&r, 4);
    if (r.bad || nodes < 1 || nodes > INT32_MAX || (nodes - 1) > (size_t)(r.end - r.p) / 5 || home >= nodes || cam >= nodes ||
        layers < 1 || layers > IE_DOC_MAX_LAYERS || active >= layers ||
        !(v.zoom > 0.5 && v.zoom <= 1.0) || !(fabs(v.x) < 1e6) || !(fabs(v.y) < 1e6))
        return fail(NULL, err, errlen, DAMAGED);
    ie_doc *d = ie_doc_new_infinite(paper);
    if (!d) return fail(NULL, err, errlen, MEMORY);
    ie_space *sp = d->space;
    sp->v[0].level = root_level;
    for (uint32_t i = 1; i < nodes; i++) {
        const uint32_t parent = (uint32_t)get(&r, 4), q = (uint32_t)get(&r, 1);
        if (r.bad || parent >= i || q > 3 || sp->v[parent].child[q] >= 0) return fail(d, err, errlen, DAMAGED);
        if (space_child(sp, (int32_t)parent, (int)q) != (int32_t)i) return fail(d, err, errlen, MEMORY);
    }
    if (sp->v[home].level != 0) return fail(d, err, errlen, DAMAGED);
    sp->home = (int32_t)home;
    v.node = (int32_t)cam;
    d->cam = v;                          /* no size yet; the first resize keeps the middle */
    for (uint32_t i = 0; i < layers; i++) {
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        const size_t nl = (size_t)get(&r, 2);
        const uint8_t *name = take(&r, nl);
        if (name) memcpy(p.name, name, nl < sizeof p.name ? nl : sizeof p.name - 1);
        p.opacity = (float)get(&r, 4) / 1000000.0f;
        p.visible = get(&r, 1) != 0;
        const uint32_t blend = (uint32_t)get(&r, 1), tiles = (uint32_t)get(&r, 4);
        if (blend < IE_BLEND_COUNT) p.blend = (ie_blend)blend;
        else *simplified = true;
        if (r.bad) return fail(d, err, errlen, DAMAGED);
        ie_tile_store *s = ie_tile_store_new(IE_FMT_RGBA8);
        const char *why = s ? NULL : MEMORY;
        for (uint32_t k = 0; !why && k < tiles; k++) {
            const uint32_t n = (uint32_t)get(&r, 4), size = (uint32_t)get(&r, 4);
            const uint8_t *z = take(&r, size);
            if (!z || n >= nodes || size > INT32_MAX || ie_tile_store_get(s, space_key(sp, (int32_t)n))) { why = DAMAGED; break; }
            uint8_t *px = (uint8_t *)ie_tile_store_write(s, space_key(sp, (int32_t)n));
            if (!px) why = MEMORY;
            else if (stbi_zlib_decode_buffer((char *)px, TILE_BYTES, (const char *)z, (int)size) != TILE_BYTES) why = DAMAGED;
        }
        if (!why && !doc_push_layer(d, &p, s)) why = MEMORY;
        if (why) { ie_tile_store_free(s); return fail(d, err, errlen, why); }
    }
    d->list.active = (int)active;
    ie_doc_mark_saved(d);
    return d;
}
