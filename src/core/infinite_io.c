/* SPDX-License-Identifier: MIT */
/* The .iem file: an infinite document. All numbers are little endian.
 *
 *   8 bytes  magic, u32 format version (1 to 6), u32 CRC-32 of everything after it
 *   u32 node count, i32 level of node 0, u32 start node (level 0)
 *   u32 view node, 3 x f64 x and y of the view's middle and zoom, 4 bytes paper colour (RGBA)
 *   u32 layer count, u32 active layer
 *   from version 3 on: u8 bits per channel (8 or 16, in version 4 also 32), u8
 *     flags (1 = layers are blended as plain sRGB values, not in linear light)
 *   only in version 4: u32 size of the ICC profile of the colours, 0 = sRGB, and
 *     that profile
 *   per node but the first: u32 parent (an earlier node), u8 quadrant
 *   per layer, bottom first: u16 name length, name (UTF-8), u32 opacity in
 *     millionths, u8 visible, u8 blend mode (ie_blend), u32 tile count
 *     per tile: u32 node, u32 size, zlib stream of 256 x 256 RGBA pixels
 *       (with 32 bits, floats: row by row the four bytes of all numbers of the row,
 *       lowest byte first, each kind of byte together, as the change from the
 *       byte before)
 *     from version 2 on: u8 kind (ie_layer_kind), u8 depth, u8 flags (1 has a
 *       mask, 2 the mask is off, 4 pass through, 8 clipped, from version 3 on), then
 *       adjustment: u32 type, 5 x f32, u32 point count, 8 x f32 x, 8 x f32 y,
 *       and from version 5 on, for the types after posterize, 35 more f32
 *       text: u32 node that x and y count from, 2 x f64 x and y, f32 size,
 *         f32 line distance, u32 align, 3 bytes colour, u16 length and font
 *         name, u16 length and text, and from version 6 on u16 length and the
 *         rest of the text's settings (ie_text_write), 0 = none
 *       mask: u8 value where there is no tile, u32 tile count, tiles as above
 *         with 256 x 256 bytes that say how much is hidden
 *
 * Node 0 is the coarsest one. Only nodes that lead to a tile, the view or the
 * start are written. The lowest version that can hold everything is
 * written, so that older versions of the editor can open the file. */
#include "infinite.h"
#include "infinite_io.h"
#include "formats.h"
#include "ie/ie_composite.h"
#include "deflate.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

static const char MAGIC[8] = { 'I', 'E', 'M', 'D', 'O', 'C', 0x1A, '\n' };

enum { HAS_MASK = 1, MASK_OFF = 2, PASS_THROUGH = 4, CLIPPED = 8 };
enum { SRGB_BLENDING = 1 };

static size_t tile_bytes(const ie_tile_store *s) {
    return IE_TILE_PIXELS * (size_t)ie_format_bpp(ie_tile_store_format(s));
}

bool iem_is(const uint8_t *data, size_t len) { return len >= 16 && memcmp(data, MAGIC, 8) == 0; }

/* ---- writing ---- */

static void put(ie_buf *b, uint64_t v, int bytes) {
    uint8_t p[8];
    for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i));
    ie_buf_append(b, p, (size_t)bytes);
}
static void put_f32(ie_buf *b, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    put(b, u, 4);
}
static void put_str(ie_buf *b, const char *s) {
    const size_t n = strlen(s);
    put(b, n, 2);
    ie_buf_append(b, s, n);
}
static void put_f64(ie_buf *b, double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    put(b, u, 8);
}

typedef struct save {
    const ie_space *sp;
    int32_t *index; /* 0 = not needed, else 1 + place in the file */
    ie_buf *out;
    size_t bytes; /* per tile */
    uint8_t *mix; /* room for a tile of floats, or NULL */
    bool ok;
    uint32_t version; /* of the file being written */
} save;

/* Floats pack far better when bytes of equal weight are together. */
enum { MIX_ROW = IE_TILE_SIZE * 16 };
static void mix_tile(uint8_t *o, const uint8_t *s) {
    for (int y = 0; y < IE_TILE_SIZE; y++, o += MIX_ROW, s += MIX_ROW) {
        for (int i = 0; i < MIX_ROW; i++) o[i % 4 * (MIX_ROW / 4) + i / 4] = s[i];
        for (int i = MIX_ROW - 1; i > 0; i--) o[i] = (uint8_t)(o[i] - o[i - 1]);
    }
}
static void unmix_tile(uint8_t *o, uint8_t *s) {
    for (int y = 0; y < IE_TILE_SIZE; y++, o += MIX_ROW, s += MIX_ROW) {
        for (int i = 1; i < MIX_ROW; i++) s[i] = (uint8_t)(s[i] + s[i - 1]);
        for (int i = 0; i < MIX_ROW; i++) o[i] = s[i % 4 * (MIX_ROW / 4) + i / 4];
    }
    /* What is no number, or beyond the limits of a layer, is not from here. */
    float *f = (float *)(void *)(o - (size_t)MIX_ROW * IE_TILE_SIZE);
    for (size_t i = 0; i < IE_TILE_PIXELS * 4; i++) {
        const float low = i % 4 == 3 ? 0.0f : -IE_F32_MOST, high = i % 4 == 3 ? 1.0f : IE_F32_MOST;
        f[i] = f[i] > low ? (f[i] < high ? f[i] : high) : f[i] <= low ? low : 0.0f;
    }
}

static void need(save *s, int32_t n) {
    for (; n >= 0 && !s->index[n]; n = s->sp->v[n].parent) s->index[n] = 1;
}
static void need_visit(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    need((save *)user, (int32_t)k.tx);
}

static void tile_visit(ie_tile_key k, const ie_tile *t, void *user) {
    save *s = (save *)user;
    int n = 0;
    if (!s->ok) return;
    const uint8_t *px = (const uint8_t *)ie_tile_data(t);
    if (s->bytes == (size_t)MIX_ROW * IE_TILE_SIZE) {
        mix_tile(s->mix, px);
        px = s->mix;
    }
    unsigned char *z = ie_zlib_compress((unsigned char *)(uintptr_t)px, (int)s->bytes, &n, 4);
    if (!z) {
        s->ok = false;
        return;
    }
    put(s->out, (uint32_t)(s->index[k.tx] - 1), 4);
    put(s->out, (uint32_t)n, 4);
    ie_buf_append(s->out, z, (size_t)n);
    free(z);
    s->ok = !s->out->failed;
}

static void put_tiles(save *s, const ie_tile_store *store) {
    s->bytes = tile_bytes(store);
    put(s->out, ie_tile_store_count(store), 4);
    ie_tile_store_foreach(store, tile_visit, s);
}

static bool item_plain(const layer_item *it) { return it->kind == IE_LAYER_RASTER && !it->depth && !it->mask; }

static void put_extra(save *s, const layer_item *it) {
    ie_buf *b = s->out;
    put(b, (uint32_t)it->kind, 1);
    put(b, (uint32_t)it->depth, 1);
    put(b,
        (it->mask ? HAS_MASK : 0u) | (it->props.mask_off ? MASK_OFF : 0u) |
            (it->props.pass_through ? PASS_THROUGH : 0u) | (it->props.clip ? CLIPPED : 0u),
        1);
    if (it->kind == IE_LAYER_ADJUST) {
        const ie_adjust *a = &it->props.adjust;
        put(b, (uint32_t)a->type, 4);
        for (int i = 0; i < 5; i++) put_f32(b, a->v[i]);
        put(b, (uint32_t)a->npts, 4);
        for (int i = 0; i < IE_CURVE_MAX; i++) put_f32(b, a->px[i]);
        for (int i = 0; i < IE_CURVE_MAX; i++) put_f32(b, a->py[i]);
        if (a->type > IE_ADJUST_POSTERIZE)
            for (int i = 5; i < IE_ADJUST_VALUES; i++) put_f32(b, a->v[i]);
    }
    if (it->text) {
        const ie_text *t = &it->text->t;
        put(b, (uint32_t)(s->index[it->text->node] - 1), 4);
        put_f64(b, t->x);
        put_f64(b, t->y);
        put_f32(b, t->size);
        put_f32(b, t->line);
        put(b, (uint32_t)t->align, 4);
        ie_buf_append(b, t->rgb, 3);
        put_str(b, t->font);
        put_str(b, t->text);
        if (s->version >= 6) {
            char *rich = ie_text_write(t, &b->failed);
            put_str(b, rich ? rich : "");
            free(rich);
        }
    }
    if (it->mask) {
        put(b, it->mask->outside, 1);
        put_tiles(s, it->mask->store);
    }
}

bool iem_encode(const ie_doc *d, ie_buf *out) {
    const ie_space *sp = d->space;
    save s = { sp, (int32_t *)calloc((size_t)sp->n, sizeof(int32_t)), out, 0, NULL, true, 0 };
    if (d->fmt == IE_FMT_RGBA32F) s.mix = (uint8_t *)malloc((size_t)MIX_ROW * IE_TILE_SIZE);
    int32_t *order = (int32_t *)malloc((size_t)sp->n * sizeof(int32_t));
    if (!s.index || !order || (d->fmt == IE_FMT_RGBA32F && !s.mix)) {
        free(s.index);
        free(s.mix);
        free(order);
        return false;
    }
    need(&s, sp->home);
    need(&s, d->cam.node);
    bool plain = true;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        ie_tile_store_foreach(it->px->store, need_visit, &s);
        if (it->mask) ie_tile_store_foreach(it->mask->store, need_visit, &s);
        if (it->text) need(&s, it->text->node);
        plain = plain && item_plain(it);
    }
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

    size_t iccn = 0;
    const void *icc = ie_profile_bytes(ie_doc_profile(d), &iccn);
    bool newer = false; /* an adjustment that older versions do not have */
    for (int i = 0; i < d->list.count; i++)
        newer = newer ||
                (d->list.items[i].kind == IE_LAYER_ADJUST && d->list.items[i].props.adjust.type > IE_ADJUST_POSTERIZE);
    bool rich = false; /* a text with more than a name, a size and a colour */
    for (int i = 0; i < d->list.count && !rich; i++) {
        bool failed = false;
        char *more = d->list.items[i].text ? ie_text_write(&d->list.items[i].text->t, &failed) : NULL;
        rich = more || failed;
        free(more);
    }
    const uint32_t version = rich                                                         ? 6
                             : newer                                                      ? 5
                             : d->fmt == IE_FMT_RGBA32F || icc                            ? 4
                             : d->fmt == IE_FMT_RGBA16 || d->srgb_mix || doc_has_clips(d) ? 3
                             : plain                                                      ? 1
                                                                                          : 2;
    const size_t start = out->len;
    ie_buf_append(out, MAGIC, 8);
    put(out, version, 4);
    s.version = version;
    put(out, 0, 4); /* CRC, filled in below */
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
    if (version >= 3) {
        put(out, d->fmt == IE_FMT_RGBA32F ? 32 : d->fmt == IE_FMT_RGBA16 ? 16 : 8, 1);
        put(out, d->srgb_mix ? SRGB_BLENDING : 0, 1);
    }
    if (version >= 4) {
        put(out, icc ? iccn : 0, 4);
        if (icc) ie_buf_append(out, icc, iccn);
    }
    for (int32_t i = 1; i < count; i++) {
        put(out, (uint32_t)(s.index[sp->v[order[i]].parent] - 1), 4);
        put(out, sp->v[order[i]].q, 1);
    }
    for (int i = 0; i < d->list.count && s.ok; i++) {
        const layer_item *it = &d->list.items[i];
        put_str(out, it->props.name);
        put(out, (uint32_t)lrintf(it->props.opacity * 1000000.0f), 4);
        put(out, it->props.visible, 1);
        put(out, (uint32_t)it->props.blend, 1);
        put_tiles(&s, it->px->store);
        if (version >= 2) put_extra(&s, it);
    }
    free(s.index);
    free(s.mix);
    free(order);
    if (!s.ok || out->failed) return false;
    const uint32_t crc = ie_io_crc32(out->data + start + 16, out->len - start - 16);
    for (int i = 0; i < 4; i++) out->data[start + 12 + (size_t)i] = (uint8_t)(crc >> (8 * i));
    return true;
}

/* ---- reading ---- */

typedef struct reader {
    const uint8_t *p, *end;
    bool bad;
} reader;

static const uint8_t *take(reader *r, size_t n) {
    if (r->bad || (size_t)(r->end - r->p) < n) {
        r->bad = true;
        return NULL;
    }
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
static float get_f32(reader *r) {
    const uint32_t u = (uint32_t)get(r, 4);
    float v;
    memcpy(&v, &u, 4);
    return v;
}
static void get_str(reader *r, char *out, size_t size) {
    const size_t n = (size_t)get(r, 2);
    const uint8_t *p = take(r, n);
    const size_t keep = n < size ? n : size - 1;
    if (p) memcpy(out, p, keep);
    out[p ? keep : 0] = 0;
}
static double get_f64(reader *r) {
    const uint64_t u = get(r, 8);
    double v;
    memcpy(&v, &u, 8);
    return v;
}

static ie_doc *fail(ie_doc *d, char *err, size_t errlen, const char *why) {
    if (err && errlen) snprintf(err, errlen, "%s", why);
    ie_doc_free(d);
    return NULL;
}

static const char DAMAGED[] = "The project file is damaged.", MEMORY[] = "Out of memory.";

/* NULL, or what went wrong. */
static const char *get_tiles(reader *r, const ie_space *sp, uint32_t nodes, ie_tile_store *s) {
    const size_t bytes = tile_bytes(s);
    const uint32_t tiles = (uint32_t)get(r, 4);
    if (r->bad) return DAMAGED;
    const bool mixed = bytes == (size_t)MIX_ROW * IE_TILE_SIZE;
    uint8_t *mix = mixed ? (uint8_t *)malloc(bytes) : NULL;
    const char *why = mixed && !mix ? MEMORY : NULL;
    for (uint32_t k = 0; !why && k < tiles; k++) {
        const uint32_t n = (uint32_t)get(r, 4), size = (uint32_t)get(r, 4);
        const uint8_t *z = take(r, size);
        if (!z || n >= nodes || size > INT32_MAX || ie_tile_store_get(s, space_key(sp, (int32_t)n))) {
            why = DAMAGED;
            break;
        }
        uint8_t *px = (uint8_t *)ie_tile_store_write(s, space_key(sp, (int32_t)n));
        if (!px)
            why = MEMORY;
        else if (stbi_zlib_decode_buffer((char *)(mix ? mix : px), (int)bytes, (const char *)z, (int)size) !=
                 (int)bytes)
            why = DAMAGED;
        else if (mix)
            unmix_tile(px, mix);
    }
    free(mix);
    return why;
}

/* What version 2 and later add to the layer that was just loaded. */
static const char *get_extra(reader *r, ie_doc *d, uint32_t nodes, uint32_t version) {
    layer_item *it = &d->list.items[d->list.count - 1];
    const uint32_t kind = (uint32_t)get(r, 1), depth = (uint32_t)get(r, 1), flags = (uint32_t)get(r, 1);
    if (r->bad || kind > IE_LAYER_TEXT || depth > IE_DOC_MAX_DEPTH) return DAMAGED;
    /* What is deeper than this one must be a group's children right below it. */
    if (it > d->list.items && it[-1].depth > (int)depth && !(kind == IE_LAYER_GROUP && it[-1].depth == (int)depth + 1))
        return DAMAGED;
    if ((kind == IE_LAYER_GROUP || kind == IE_LAYER_ADJUST) && ie_tile_store_count(it->px->store)) return DAMAGED;
    it->depth = (int)depth;
    it->props.mask_off = (flags & MASK_OFF) != 0;
    it->props.pass_through = (flags & PASS_THROUGH) != 0;
    it->props.clip = version >= 3 && (flags & CLIPPED) != 0;
    if (kind == IE_LAYER_ADJUST) {
        ie_adjust a;
        memset(&a, 0, sizeof a);
        a.type = (int32_t)(uint32_t)get(r, 4);
        for (int i = 0; i < 5; i++) a.v[i] = get_f32(r);
        a.npts = (int32_t)(uint32_t)get(r, 4);
        for (int i = 0; i < IE_CURVE_MAX; i++) a.px[i] = get_f32(r);
        for (int i = 0; i < IE_CURVE_MAX; i++) a.py[i] = get_f32(r);
        if (version >= 5 && a.type > IE_ADJUST_POSTERIZE)
            for (int i = 5; i < IE_ADJUST_VALUES; i++) a.v[i] = get_f32(r);
        it->props.adjust = ie_adjust_clean(&a);
    }
    if (kind == IE_LAYER_TEXT) {
        ie_text *t = (ie_text *)calloc(1, sizeof *t);
        if (!t) return MEMORY;
        const uint32_t node = (uint32_t)get(r, 4);
        t->x = get_f64(r);
        t->y = get_f64(r);
        t->size = get_f32(r);
        t->line = get_f32(r);
        t->align = (int32_t)(uint32_t)get(r, 4);
        const uint8_t *rgb = take(r, 3);
        if (rgb) memcpy(t->rgb, rgb, 3);
        get_str(r, t->font, sizeof t->font);
        get_str(r, t->text, sizeof t->text);
        if (version >= 6) {
            const size_t n = (size_t)get(r, 2);
            const uint8_t *raw = take(r, n);
            char *rich = n && raw ? (char *)malloc(n + 1) : NULL;
            if (rich) {
                memcpy(rich, raw, n);
                rich[n] = 0;
                if (!ie_text_read(rich, t)) r->bad = true;
                free(rich);
            } else if (n && raw) {
                free(t);
                return MEMORY;
            }
        }
        const char *why = r->bad || node >= nodes ? DAMAGED : NULL;
        if (!why) {
            ie_doc_hold(d, (int32_t)node);
            if (!ie_doc_load_text(d, t)) why = DAMAGED;
            ie_doc_hold(d, -1);
        }
        free(t);
        if (why) return why;
    } else
        it->kind = (ie_layer_kind)kind;
    if (flags & HAS_MASK) {
        const uint32_t outside = (uint32_t)get(r, 1);
        if (r->bad || (outside != 0 && outside != 255)) return DAMAGED;
        if (!(it->mask = doc_px_new(IE_FMT_A8))) return MEMORY;
        it->mask->outside = (uint8_t)outside;
        return get_tiles(r, d->space, nodes, it->mask->store);
    }
    return r->bad ? DAMAGED : NULL;
}

ie_doc *iem_decode(const uint8_t *data, size_t len, bool *simplified, char *err, size_t errlen) {
    reader r = { data + 8, data + len, false };
    const uint32_t version = (uint32_t)get(&r, 4);
    if (version < 1 || version > 6)
        return fail(NULL, err, errlen, "This project was made by a newer version of the editor.");
    if (get(&r, 4) != ie_io_crc32(data + 16, len - 16)) return fail(NULL, err, errlen, DAMAGED);
    const uint32_t nodes = (uint32_t)get(&r, 4);
    const int32_t root_level = (int32_t)(uint32_t)get(&r, 4);
    const uint32_t home = (uint32_t)get(&r, 4), cam = (uint32_t)get(&r, 4);
    ie_view v;
    memset(&v, 0, sizeof v);
    v.x = get_f64(&r);
    v.y = get_f64(&r);
    v.zoom = get_f64(&r);
    const uint8_t *paper = take(&r, 4);
    const uint32_t layers = (uint32_t)get(&r, 4), active = (uint32_t)get(&r, 4);
    const uint32_t bits = version >= 3 ? (uint32_t)get(&r, 1) : 8, how = version >= 3 ? (uint32_t)get(&r, 1) : 0;
    if (r.bad || nodes < 1 || nodes > INT32_MAX || (nodes - 1) > (size_t)(r.end - r.p) / 5 || home >= nodes ||
        cam >= nodes || layers < 1 || layers > IE_DOC_MAX_LAYERS || active >= layers ||
        (bits != 8 && bits != 16 && !(bits == 32 && version >= 4)) || (how & ~(uint32_t)SRGB_BLENDING) ||
        !(v.zoom > 0.5 && v.zoom <= 1.0) || !(fabs(v.x) < 1e6) || !(fabs(v.y) < 1e6))
        return fail(NULL, err, errlen, DAMAGED);
    const uint32_t iccn = version >= 4 ? (uint32_t)get(&r, 4) : 0;
    const uint8_t *icc = take(&r, iccn);
    ie_profile *profile = iccn && icc ? fmt_rgb_profile(icc, iccn) : NULL;
    if (r.bad) return fail(NULL, err, errlen, DAMAGED);
    if (iccn && !profile) *simplified = true;
    ie_doc *d = ie_doc_new_infinite(paper);
    if (!d) return fail(NULL, err, errlen, MEMORY);
    if (!ie_doc_load_format(d, bits == 32   ? IE_FMT_RGBA32F
                               : bits == 16 ? IE_FMT_RGBA16
                                            : IE_FMT_RGBA8) ||
        !ie_doc_load_profile(d, profile)) {
        ie_profile_unref(profile);
        return fail(d, err, errlen, MEMORY);
    }
    ie_profile_unref(profile);
    d->srgb_mix = (how & SRGB_BLENDING) != 0;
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
    d->cam = v; /* no size yet; the first resize keeps the middle */
    for (uint32_t i = 0; i < layers; i++) {
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        get_str(&r, p.name, sizeof p.name);
        p.opacity = (float)get(&r, 4) / 1000000.0f;
        p.visible = get(&r, 1) != 0;
        const uint32_t blend = (uint32_t)get(&r, 1);
        if (blend < IE_BLEND_COUNT)
            p.blend = (ie_blend)blend;
        else
            *simplified = true;
        if (r.bad) return fail(d, err, errlen, DAMAGED);
        ie_tile_store *s = ie_tile_store_new(d->fmt);
        const char *why = s ? get_tiles(&r, sp, nodes, s) : MEMORY;
        if (!why && !doc_push_layer(d, &p, s)) why = MEMORY;
        if (why) {
            ie_tile_store_free(s);
            return fail(d, err, errlen, why);
        }
        if (version >= 2 && (why = get_extra(&r, d, nodes, version)) != NULL) return fail(d, err, errlen, why);
    }
    if (d->list.items[d->list.count - 1].depth) return fail(d, err, errlen, DAMAGED);
    doc_invalidate_all(d);
    d->list.active = (int)active;
    ie_doc_mark_saved(d);
    return d;
}
