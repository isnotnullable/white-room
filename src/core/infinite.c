/* SPDX-License-Identifier: MIT */
/* The infinite canvas: a linked quadtree instead of coordinates.
 *
 * No position is ever measured from a global origin. The view and the brush
 * use small offsets from a nearby node, and neighbours are found by walking
 * up to a common ancestor, so precision is the same at any depth.
 *
 * Tiles are nearest-neighbour enlarged when finer pixels are needed and box
 * filtered for coarser ones. Averaging an enlarged tile gives back exactly
 * the original, so painting a detail never disturbs its surroundings.
 * Written from first principles. */
#include "infinite.h"
#include "ie/ie_canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T IE_TILE_SIZE

/* ---- nodes ---- */

static int32_t node_new(ie_space *sp, int32_t level) {
    if (sp->n == sp->cap) {
        if (sp->cap > INT32_MAX / 2) return -1;
        const int32_t cap = sp->cap ? sp->cap * 2 : 256;
        ie_node *v = (ie_node *)realloc(sp->v, (size_t)cap * sizeof *v);
        if (!v) return -1;
        sp->v = v;
        sp->cap = cap;
    }
    ie_node *e = &sp->v[sp->n];
    memset(e, 0, sizeof *e);
    e->parent = e->child[0] = e->child[1] = e->child[2] = e->child[3] = -1;
    e->level = level;
    e->version = 1;
    return sp->n++;
}

ie_space *space_new(int32_t root_level) {
    ie_space *sp = (ie_space *)calloc(1, sizeof *sp);
    if (!sp) return NULL;
    sp->root = node_new(sp, root_level);
    if (sp->root < 0) {
        free(sp);
        return NULL;
    }
    return sp;
}

void space_free(ie_space *sp) {
    if (!sp) return;
    free(sp->v);
    free(sp->path);
    free(sp);
}

bool space_clone(ie_space *to, const ie_space *from) {
    ie_node *v = (ie_node *)malloc((size_t)from->n * sizeof *v);
    if (!v) return false;
    memcpy(v, from->v, (size_t)from->n * sizeof *v);
    free(to->v);
    to->v = v;
    to->n = to->cap = from->n;
    to->root = from->root;
    to->home = from->home;
    return true;
}

int32_t space_parent(ie_space *sp, int32_t n) {
    if (sp->v[n].parent >= 0) return sp->v[n].parent;
    if (sp->v[n].level == INT32_MIN) return -1;
    const int32_t p = node_new(sp, sp->v[n].level - 1);
    if (p < 0) return -1;
    /* Alternate the corner, so that the tree grows in every direction. */
    const int q = sp->v[n].level & 1 ? 3 : 0;
    sp->v[p].child[q] = n;
    sp->v[p].below = sp->v[n].below | sp->v[n].here;
    sp->v[n].parent = p;
    sp->v[n].q = (uint8_t)q;
    sp->root = p;
    return p;
}

int32_t space_child(ie_space *sp, int32_t n, int q) {
    if (sp->v[n].child[q] >= 0) return sp->v[n].child[q];
    if (sp->v[n].level == INT32_MAX) return -1;
    const int32_t c = node_new(sp, sp->v[n].level + 1);
    if (c < 0) return -1;
    sp->v[c].parent = n;
    sp->v[c].q = (uint8_t)q;
    sp->v[n].child[q] = c;
    return c;
}

int32_t space_step(ie_space *sp, int32_t n, int64_t dx, int64_t dy) {
    size_t depth = 0;
    while (dx || dy) {
        const int32_t p = space_parent(sp, n);
        if (p < 0) return -1;
        const int64_t x = (sp->v[n].q & 1) + dx, y = (sp->v[n].q >> 1) + dy;
        if (depth == sp->path_cap) {
            const size_t cap = depth ? depth * 2 : 64;
            uint8_t *path = (uint8_t *)realloc(sp->path, cap);
            if (!path) return -1;
            sp->path = path;
            sp->path_cap = cap;
        }
        sp->path[depth++] = (uint8_t)(ie_floormod(x, 2) | ie_floormod(y, 2) << 1);
        dx = ie_floordiv(x, 2);
        dy = ie_floordiv(y, 2);
        n = p;
    }
    while (depth > 0 && n >= 0) n = space_child(sp, n, sp->path[--depth]);
    return n;
}

void space_mark(ie_space *sp, int32_t n) {
    sp->v[n].here = 1;
    for (n = sp->v[n].parent; n >= 0 && !sp->v[n].below; n = sp->v[n].parent) sp->v[n].below = 1;
}

void space_touch(ie_space *sp, int32_t n) {
    sp->v[n].version++;
    space_mark(sp, n);
}

ie_tile_key space_key(const ie_space *sp, int32_t n) { return ie_key(sp->v[n].level, n, 0); }

int32_t ie_node_step(ie_doc *d, int32_t node, int64_t tx, int64_t ty) { return space_step(d->space, node, tx, ty); }
int32_t ie_node_find_parent(const ie_doc *d, int32_t n, int *q) {
    *q = d->space->v[n].q;
    return d->space->v[n].parent;
}
int32_t ie_node_find_child(const ie_doc *d, int32_t n, int q) { return d->space->v[n].child[q]; }

/* ---- what a layer shows at a node ---- */

typedef struct source {
    const uint8_t *px; /* NULL = nothing */
    int32_t node;
    int k;    /* enlarged 2^k times; 8 stands for 8 and more */
    int x, y; /* where the node's corner falls in px */
    int bpp;  /* 4, 8 or 16, or 1 for masks and selections */
} source;

static int px_bpp(const layer_px *p) { return (int)ie_format_bpp(ie_tile_store_format(p->store)); }

static source find_source(const ie_space *sp, const layer_px *s, int32_t n) {
    source r = { NULL, -1, 0, 0, 0, px_bpp(s) };
    for (; n >= 0; n = sp->v[n].parent) {
        const ie_node *e = &sp->v[n];
        if (e->here) {
            const ie_tile *t = ie_tile_store_get(s->store, space_key(sp, n));
            if (t) {
                r.px = (const uint8_t *)ie_tile_data(t);
                r.node = n;
                return r;
            }
        }
        /* One level up the square is half as big. Beyond 8 levels it lies
         * inside a single pixel and only that pixel's index matters. */
        r.x = r.x >> 1 | (e->q & 1) << 7;
        r.y = r.y >> 1 | (e->q >> 1) << 7;
        if (r.k < 8) r.k++;
    }
    return r;
}

static void source_row(const source *s, int y, uint8_t *out) {
    const size_t b = (size_t)s->bpp;
    const uint8_t *row = s->px + ((size_t)(s->y + (y >> s->k)) * T + (size_t)s->x) * b;
    if (s->k == 0) {
        memcpy(out, row, T * b);
        return;
    }
    const int run = 1 << s->k;
    if (b == 1) {
        for (int x = 0; x < T; x += run) memset(out + x, *row++, (size_t)run);
        return;
    }
    for (int x = 0; x < T; x += run, row += b) {
        if (b == 4)
            for (int i = 0; i < run; i++) memcpy(out + (size_t)(x + i) * 4, row, 4);
        else if (b == 8)
            for (int i = 0; i < run; i++) memcpy(out + (size_t)(x + i) * 8, row, 8);
        else
            for (int i = 0; i < run; i++) memcpy(out + (size_t)(x + i) * 16, row, 16);
    }
}

static void source_tile(const source *s, uint8_t *out) {
    const size_t line = T * (size_t)s->bpp;
    for (int y = 0; y < T; y++) {
        uint8_t *row = out + (size_t)y * line;
        if (y & ((1 << s->k) - 1))
            memcpy(row, row - line, line);
        else
            source_row(s, y, row);
    }
}

const uint8_t *space_tile(const ie_doc *d, const layer_px *p, int32_t node, uint8_t *buf) {
    const source s = find_source(d->space, p, node);
    if (!s.px || s.k == 0) return s.px;
    source_tile(&s, buf);
    return buf;
}

static bool shown(const layer_item *it) { return it->props.visible && it->props.opacity > 0.0f; }

uint32_t ie_node_version(const ie_doc *d, int32_t node) {
    uint32_t h = 2166136261u;
    const bool tree = doc_needs_tree(d);
#define MIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u, h ^= h >> 15)
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (!shown(it)) continue;
        const source s = find_source(d->space, it->px, node);
        if (!s.px && it->kind != IE_LAYER_GROUP && it->kind != IE_LAYER_ADJUST) continue;
        MIX(s.node + 1);
        if (s.px) MIX(d->space->v[s.node].version);
        MIX(it->props.blend);
        MIX(it->props.opacity * 16777216.0f);
        if (!tree) continue;
        MIX(i);
        MIX(it->depth * 16 + (int)it->kind * 4 + it->props.clip * 2 + it->props.pass_through);
        if (it->kind == IE_LAYER_ADJUST) {
            uint32_t w[sizeof(ie_adjust) / 4];
            memcpy(w, &it->props.adjust, sizeof w);
            for (size_t k = 0; k < sizeof w / sizeof w[0]; k++) MIX(w[k]);
        }
        if (!it->mask || it->props.mask_off) continue;
        const source m = find_source(d->space, it->mask, node);
        MIX(m.node + 2);
        MIX(m.px ? d->space->v[m.node].version : it->mask->outside);
    }
    if (d->srgb_mix) MIX(1);
    if (d->look_version) MIX(d->look_version);
    if (d->lift_on) {
        MIX(d->lift_lo + 1);
        MIX(d->lift_hi + 1);
        MIX(d->sel_version);
    }
#undef MIX
    return h ? h : 1;
}

/* Layers from a list of sources, bottom first, in a colour format. */
static bool blend_sources(const source *src, const ie_layer_props *const *props, int n, ie_format fmt, uint8_t *out) {
    if (n == 0) return false;
    const ie_format from = px_format((size_t)src[0].bpp);
    const bool single = n == 1 && props[0]->opacity >= 1.0f;
    if (single && from == fmt) {
        source_tile(&src[0], out);
        return true;
    }
    float acc[T * 4], line[T * 4];
    /* Of floats, so that they lie where floats may lie. */
    float px_f[T * 4], fine_f[T * 4];
    uint8_t *const px = (uint8_t *)px_f, *const fine = (uint8_t *)fine_f;
    const size_t size = T * ie_format_bpp(fmt);
    const bool noise = from != IE_FMT_RGBA8 && fmt == IE_FMT_RGBA8;
    const bool hdr = from == IE_FMT_RGBA32F;
    int still = 8; /* rows repeat when every source is enlarged */
    for (int i = 0; i < n; i++)
        if (src[i].k < still) still = src[i].k;
    for (int y = 0; y < T; y++) {
        uint8_t *row = out + (size_t)y * size, *to = noise ? fine : row;
        if (y & ((1 << still) - 1)) {
            if (!noise) memcpy(row, row - size, size);
        } else if (single)
            source_row(&src[0], y, from == fmt || noise ? to : px);
        else {
            memset(acc, 0, sizeof acc);
            for (int i = 0; i < n; i++) {
                source_row(&src[i], y, px);
                ie_channel_load(IE_CH_COLOUR, from, line, px, T);
                (hdr ? ie_composite_row_hdr : ie_composite_row)(acc, line, T, props[i]->blend, props[i]->opacity, false,
                                                                0);
            }
            ie_channel_store(IE_CH_COLOUR, noise ? from : fmt, to, acc, T);
        }
        if (single && !noise && !(y & ((1 << still) - 1))) ie_rgba_convert(fmt, to, from, px, T);
        if (noise) ie_rgba_dither(row, from, fine, T, 0, y);
    }
    return true;
}

bool ie_node_render(const ie_doc *d, int32_t node, uint8_t *rgba) {
    if (doc_plain_view(d, IE_CH_COLOUR)) return space_render(d, node, IE_FMT_RGBA8, rgba);
    const size_t row = T * ie_format_bpp(d->fmt);
    uint8_t *px = (uint8_t *)malloc(T * row);
    const bool any = px && space_render(d, node, d->fmt, px);
    for (int y = 0; any && y < T; y++) /* only the converter it keeps changes */
        doc_show((ie_doc *)(uintptr_t)d, IE_CH_COLOUR, rgba + (size_t)y * T * 4, d->fmt, px + (size_t)y * row, T, 0, y);
    free(px);
    return any;
}

bool space_render(const ie_doc *d, int32_t node, ie_format fmt, void *out) {
    if (doc_needs_tree(d)) /* only the cache of prepared adjustments changes */
        return d->list.count && doc_compose((ie_doc *)(uintptr_t)d, 0, d->list.count, space_key(d->space, node), false,
                                            IE_CH_COLOUR, false, fmt, out);
    source src[IE_DOC_MAX_LAYERS];
    const ie_layer_props *props[IE_DOC_MAX_LAYERS];
    int n = 0;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (!shown(it)) continue;
        src[n] = find_source(d->space, it->px, node);
        props[n] = &it->props;
        if (src[n].px) n++;
    }
    return blend_sources(src, props, n, fmt, (uint8_t *)out);
}

/* ---- keeping coarser tiles current ---- */

typedef struct dirty {
    int32_t node;
    int x0, y0, x1, y1;
} dirty;
typedef struct dirty_list {
    dirty *v;
    size_t n, cap;
} dirty_list;

static bool dirty_add(dirty_list *l, dirty r) {
    if (l->n == l->cap) {
        const size_t cap = l->cap ? l->cap * 2 : 32;
        dirty *v = (dirty *)realloc(l->v, cap * sizeof *v);
        if (!v) return false;
        l->v = v;
        l->cap = cap;
    }
    l->v[l->n++] = r;
    return true;
}

/* A writable tile, starting out as what the layer shows there now. */
static uint8_t *write_node(ie_doc *d, ie_undo *u, layer_px *s, int32_t n) {
    const ie_tile_key key = space_key(d->space, n);
    const bool fresh = ie_tile_store_get(s->store, key) == NULL;
    uint8_t *p = (uint8_t *)ie_undo_write_tile(u, s->store, key);
    if (p && fresh) {
        const int32_t up = d->space->v[n].parent;
        source src = { NULL, -1, 0, 0, 0, 0 };
        if (up >= 0) src = find_source(d->space, s, up); /* skip the new tile itself */
        if (src.px) {
            const int q = d->space->v[n].q;
            /* One more step down: refine the corner by this quadrant. */
            const int half = T >> (src.k + 1);
            src.x += (q & 1) * half;
            src.y += (q >> 1) * half;
            if (src.k < 8) src.k++;
            source_tile(&src, p);
        } else if (s->outside)
            memset(p, s->outside, IE_TILE_PIXELS);
    }
    if (p) space_touch(d->space, n);
    return p;
}

/* Average [x0,x1) x [y0,y1) of a quarter-size child into out (T/2 wide). */
static void shrink(const uint8_t *c, size_t bpp, int x0, int y0, int x1, int y1, uint8_t *out) {
    for (int y = y0; y < y1; y++) {
        const uint8_t *r = c + ((size_t)y * 2 * T + (size_t)x0 * 2) * bpp;
        uint8_t *o = out + ((size_t)y * (T / 2) + (size_t)x0) * bpp;
        for (int x = x0; x < x1; x++, r += 2 * bpp, o += bpp) px_mean(bpp, o, r, T * bpp);
    }
}

/* Put the average of child q's tile into its quarter of the parent. */
static void shrink_into(const uint8_t *child, int bpp, int q, uint8_t *out) {
    float space[T / 2 * T / 2 * 4];
    uint8_t *const box = (uint8_t *)space;
    const size_t b = (size_t)bpp;
    shrink(child, b, 0, 0, T / 2, T / 2, box);
    for (size_t y = 0; y < T / 2; y++)
        memcpy(out + (((size_t)(q >> 1) * T / 2 + y) * T + (size_t)(q & 1) * T / 2) * b, box + y * (T / 2) * b,
               T / 2 * b);
}

static bool px_same(const uint8_t *a, const uint8_t *b, int bpp) {
    if (bpp == 1) return *a == *b;
    return memcmp(a, b, (size_t)bpp) == 0 || (!px_filled(a, (size_t)bpp) && !px_filled(b, (size_t)bpp));
}

/* Carry the changed rectangles of `l`, all at one level, to the next coarser
 * one. `next` gets those that made a difference there. */
static bool propagate_step(ie_doc *d, ie_undo *u, layer_px *s, const dirty_list *l, dirty_list *next, uint8_t *box) {
    ie_space *sp = d->space;
    const int bpp = px_bpp(s);
    const size_t b = (size_t)bpp;
    for (size_t i = 0; i < l->n; i++) {
        const dirty c = l->v[i];
        const int32_t p = space_parent(sp, c.node);
        const ie_tile *ct = ie_tile_store_get(s->store, space_key(sp, c.node));
        if (p < 0) return false;
        if (!ct) continue;
        const int q = sp->v[c.node].q, ox = (q & 1) * T / 2, oy = (q >> 1) * T / 2;
        int x0 = c.x0 / 2, y0 = c.y0 / 2, x1 = (c.x1 + 1) / 2, y1 = (c.y1 + 1) / 2;
        const source old = find_source(sp, s, p);
        shrink((const uint8_t *)ie_tile_data(ct), b, x0, y0, x1, y1, box);
        const uint8_t none[PX_MOST] = { s->outside };
        bool same = true;
        for (int y = y0; y < y1 && same; y++)
            for (int x = x0; x < x1 && same; x++) {
                const uint8_t *o = old.px ? old.px + ((size_t)(old.y + ((oy + y) >> old.k)) * T +
                                                      (size_t)(old.x + ((ox + x) >> old.k))) *
                                                         b
                                          : none;
                same = px_same(o, box + ((size_t)y * (T / 2) + (size_t)x) * b, bpp);
            }
        if (same) continue;
        const bool fresh = old.node != p;
        uint8_t *out = write_node(d, u, s, p);
        if (!out) return false;
        dirty r = { p, ox + x0, oy + y0, ox + x1, oy + y1 };
        if (fresh) {
            /* Children whose earlier changes were too faint count too. */
            for (int k = 0; k < 4; k++) {
                const int32_t cn = sp->v[p].child[k];
                const ie_tile *kt = cn >= 0 ? ie_tile_store_get(s->store, space_key(sp, cn)) : NULL;
                if (kt) shrink_into((const uint8_t *)ie_tile_data(kt), bpp, k, out);
            }
            r.x0 = r.y0 = 0;
            r.x1 = r.y1 = T;
        } else {
            for (int y = y0; y < y1; y++)
                memcpy(out + ((size_t)(oy + y) * T + (size_t)(ox + x0)) * b,
                       box + ((size_t)y * (T / 2) + (size_t)x0) * b, (size_t)(x1 - x0) * b);
        }
        size_t j = next->n;
        while (j > 0 && next->v[j - 1].node != p) j--;
        if (j == 0) {
            if (!dirty_add(next, r)) return false;
        } else {
            dirty *e = &next->v[j - 1];
            if (r.x0 < e->x0) e->x0 = r.x0;
            if (r.y0 < e->y0) e->y0 = r.y0;
            if (r.x1 > e->x1) e->x1 = r.x1;
            if (r.y1 > e->y1) e->y1 = r.y1;
        }
    }
    return true;
}

/* Level by level, until nothing changes any more: a finite drawing fades out
 * some 12 levels above its own size. All entries of `l` must be at one level.
 * Uses up the list. */
static bool propagate(ie_doc *d, ie_undo *u, layer_px *s, dirty_list *l) {
    dirty_list next = { NULL, 0, 0 };
    uint8_t *box = (uint8_t *)malloc(T / 2 * T / 2 * PX_MOST);
    bool ok = box != NULL;
    while (ok && l->n) {
        next.n = 0;
        ok = propagate_step(d, u, s, l, &next, box);
        dirty_list t = *l;
        *l = next;
        next = t;
    }
    free(box);
    free(next.v);
    l->n = 0;
    return ok;
}

bool space_build_up(ie_doc *d, layer_px *s, const int32_t *nodes, size_t n) {
    dirty_list cur = { NULL, 0, 0 }, next = { NULL, 0, 0 };
    uint8_t *box = (uint8_t *)malloc(T / 2 * T / 2 * PX_MOST);
    bool ok = box != NULL;
    size_t i = 0;
    int32_t level = n ? d->space->v[nodes[0]].level : 0;
    while (ok && (cur.n || i < n)) {
        if (!cur.n) level = d->space->v[nodes[i]].level;
        for (; ok && i < n && d->space->v[nodes[i]].level == level; i++) {
            const dirty r = { nodes[i], 0, 0, T, T };
            ok = dirty_add(&cur, r);
        }
        next.n = 0;
        ok = ok && propagate_step(d, NULL, s, &cur, &next, box);
        dirty_list t = cur;
        cur = next;
        next = t;
        level--;
    }
    free(box);
    free(cur.v);
    free(next.v);
    return ok;
}

/* ---- documents ---- */

ie_doc *ie_doc_new_infinite(const uint8_t paper[4]) {
    ie_doc *d = ie_doc_new(1, 1); /* history and tables; then drop the size */
    if (!d) return NULL;
    for (int l = 0; l < d->nlevels; l++) {
        free(d->levels[l].valid);
        free(d->levels[l].stale);
        free(d->levels[l].made);
        free(d->levels[l].version);
    }
    memset(d->levels, 0, sizeof d->levels);
    d->nlevels = d->w = d->h = d->nx = d->ny = 0;
    d->space = space_new(0);
    if (!d->space) {
        ie_doc_free(d);
        return NULL;
    }
    memcpy(d->paper, paper, 4);
    d->cam.zoom = 1.0;
    return d;
}

typedef struct convert {
    ie_doc *d;
    layer_px *out;
    dirty_list l;
    bool ok;
} convert;

static void convert_visit(ie_tile_key k, const ie_tile *t, void *user) {
    convert *c = (convert *)user;
    if (!c->ok || k.level != 0) return;
    const int32_t n = space_step(c->d->space, c->d->space->home, k.tx, k.ty);
    const dirty r = { n, 0, 0, T, T };
    if (n < 0 || !dirty_add(&c->l, r)) {
        c->ok = false;
        return;
    }
    ie_tile_unref(ie_tile_store_swap(c->out->store, space_key(c->d->space, n), ie_tile_ref((ie_tile *)(uintptr_t)t)));
    if (!ie_tile_store_get(c->out->store, space_key(c->d->space, n))) c->ok = false;
    space_touch(c->d->space, n);
}

static layer_px *convert_px(ie_doc *d, const layer_px *px) {
    convert c = { d, doc_px_new(ie_tile_store_format(px->store)), { NULL, 0, 0 }, true };
    if (!c.out) return NULL;
    ie_tile_store_foreach(px->store, convert_visit, &c);
    c.ok = c.ok && propagate(d, NULL, c.out, &c.l);
    free(c.l.v);
    if (c.ok) return c.out;
    doc_px_unref(c.out);
    return NULL;
}

ie_doc *ie_doc_to_infinite(ie_doc *src) {
    static const uint8_t clear[4] = { 0, 0, 0, 0 };
    if (doc_unfit(src)) return NULL;
    ie_doc *d = ie_doc_new_infinite(clear);
    if (!d) return NULL;
    d->local_only = src->local_only;
    d->srgb_mix = d->saved_srgb_mix = src->srgb_mix;
    d->profile = ie_profile_ref(src->profile);
    d->fmt = src->fmt;
    bool ok = true;
    for (int i = 0; ok && i < src->list.count; i++) {
        layer_item it = src->list.items[i];
        const layer_px *mask = it.mask;
        const layer_text *text = it.text;
        it.mask = NULL;
        it.text = NULL;
        if (it.shape) { /* infinite documents have no shape layers: keep the pixels */
            it.shape = NULL;
            it.kind = IE_LAYER_RASTER;
        }
        if (!(it.px = convert_px(d, it.px))) {
            ok = false;
            break;
        }
        ok = (!mask || (it.mask = convert_px(d, mask))) && (!text || (it.text = (layer_text *)malloc(sizeof *it.text)));
        if (ok && text) {
            *it.text = *text;
            it.text->refs = 1;
            it.text->node = d->space->home;
        }
        ok = ok && doc_list_insert(&d->list, d->list.count, &it);
        if (!ok) doc_item_unref(&it);
    }
    if (ok && src->sel) ok = (d->sel = convert_px(d, src->sel)) != NULL;
    if (ok) {
        d->list.active = src->list.active;
        d->edit_mask = src->edit_mask;
        return d;
    }
    ie_doc_free(d);
    return NULL;
}

const uint8_t *ie_doc_paper(const ie_doc *d) { return d->paper; }

bool space_fill_store(ie_doc *d, layer_px *s, int x0, int y0, int w, int h, ie_format from, const void *data) {
    dirty_list l = { NULL, 0, 0 };
    bool ok = true;
    const uint8_t *src = (const uint8_t *)data;
    const ie_format fmt = ie_tile_store_format(s->store);
    const size_t b = ie_format_bpp(fmt), sb = ie_format_bpp(from);
    const int64_t X1 = (int64_t)x0 + w, Y1 = (int64_t)y0 + h;
    for (int64_t ty = ie_floordiv(y0, T); ok && ty * T < Y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, T); ok && tx * T < X1; tx++) {
            const int64_t ox = tx * T, oy = ty * T;
            const int64_t ax = ox > x0 ? ox : x0, ay = oy > y0 ? oy : y0;
            const int64_t bx = ox + T < X1 ? ox + T : X1, by = oy + T < Y1 ? oy + T : Y1;
            bool any = false;
            for (int64_t y = ay; y < by && !any; y++) {
                const uint8_t *p = src + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * sb;
                for (int64_t x = ax; x < bx && !any; x++, p += sb) any = px_filled(p, sb);
            }
            if (!any) continue;
            const int32_t n = space_step(d->space, doc_frame(d), tx, ty);
            uint8_t *out = n < 0 ? NULL : (uint8_t *)ie_tile_store_write(s->store, space_key(d->space, n));
            const dirty r = { n, 0, 0, T, T };
            if (!out || !dirty_add(&l, r)) {
                ok = false;
                break;
            }
            space_touch(d->space, n);
            for (int64_t y = ay; y < by; y++)
                px_to(fmt, out + ((size_t)(y - oy) * T + (size_t)(ax - ox)) * b, from,
                      src + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * sb, (size_t)(bx - ax), (int)(ax - ox),
                      (int)(y - oy));
        }
    }
    ok = ok && propagate(d, NULL, s, &l);
    free(l.v);
    return ok;
}

typedef struct merge {
    ie_doc *d;
    const layer_item *lo, *up;
    ie_tile_store *out;
    bool ok;
} merge;

static void merge_node(ie_tile_key k, const ie_tile *t, void *user) {
    merge *m = (merge *)user;
    (void)t;
    if (!m->ok || ie_tile_store_get(m->out, k)) return;
    source s[2];
    ie_layer_props lp = m->lo->props;
    lp.blend = IE_BLEND_NORMAL;
    const ie_layer_props *p[2] = { &lp, &m->up->props };
    int n = 0;
    s[n] = find_source(m->d->space, m->lo->px, (int32_t)k.tx);
    if (s[n].px)
        n++;
    else
        p[0] = p[1];
    if (m->up->props.visible) {
        s[n] = find_source(m->d->space, m->up->px, (int32_t)k.tx);
        if (s[n].px) n++;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(m->out, k);
    if (!out) {
        m->ok = false;
        return;
    }
    (void)blend_sources(s, p, n, m->d->fmt, out);
}

bool space_merge(ie_doc *d, const layer_item *lower, const layer_item *upper, ie_tile_store *out) {
    merge m = { d, lower, upper, out, true };
    ie_tile_store_foreach(lower->px->store, merge_node, &m);
    if (upper->props.visible) ie_tile_store_foreach(upper->px->store, merge_node, &m);
    return m.ok;
}

/* ---- the view ---- */

const ie_view *ie_doc_view(const ie_doc *d) { return &d->cam; }
int32_t ie_doc_view_level(const ie_doc *d) { return d->space->v[d->cam.node].level; }

/* Move the anchor to the tile under the view's corner. */
static void settle(ie_doc *d) {
    ie_view *v = &d->cam;
    const double tx = floor(v->x / T), ty = floor(v->y / T);
    if (tx == 0.0 && ty == 0.0) return;
    const int32_t n = space_step(d->space, v->node, (int64_t)tx, (int64_t)ty);
    if (n < 0) return;
    v->node = n;
    v->x -= tx * T;
    v->y -= ty * T;
}

static double within(double v, double m) { return v > -m ? (v < m ? v : m) : -m; } /* NaN gives -m */

void ie_view_pan(ie_doc *d, double dx, double dy) {
    if (d->stroke) return;
    d->cam.x -= within(dx, 1e9) / d->cam.zoom;
    d->cam.y -= within(dy, 1e9) / d->cam.zoom;
    settle(d);
}

void ie_view_resize(ie_doc *d, double w, double h) {
    if (d->stroke) return; /* the brush relies on the view staying put */
    const double dx = w - d->cam.w, dy = h - d->cam.h;
    if (dx == 0.0 && dy == 0.0) return;
    d->cam.w = w;
    d->cam.h = h;
    ie_view_pan(d, dx * 0.5, dy * 0.5);
}

void ie_view_zoom(ie_doc *d, double f, double sx, double sy) {
    ie_view *v = &d->cam;
    if (d->stroke || !(f > 0.0)) return;
    f = f < 1e-6 ? 1e-6 : f > 1e6 ? 1e6 : f;
    double px = v->x + sx / v->zoom, py = v->y + sy / v->zoom, z = v->zoom * f;
    int32_t n = v->node;
    /* (px, py) stays the same point while the anchor changes level. */
    while (z > 1.0) {
        const int right = px >= T / 2, down = py >= T / 2;
        const int32_t c = space_child(d->space, n, right + 2 * down);
        if (c < 0) return;
        n = c;
        px = px * 2.0 - right * T;
        py = py * 2.0 - down * T;
        z *= 0.5;
    }
    while (z <= 0.5) {
        const int32_t p = space_parent(d->space, n);
        if (p < 0) return;
        px = (px + (d->space->v[n].q & 1) * T) * 0.5;
        py = (py + (d->space->v[n].q >> 1) * T) * 0.5;
        n = p;
        z *= 2.0;
    }
    v->node = n;
    v->zoom = z;
    v->x = px - sx / z;
    v->y = py - sy / z;
    settle(d);
}

void ie_view_actual_size(ie_doc *d) {
    if (d->stroke) return;
    const double cx = d->cam.w * 0.5, cy = d->cam.h * 0.5;
    ie_view_zoom(d, 1.0 / d->cam.zoom, cx, cy);
    while (ie_doc_view_level(d) != 0) {
        const int32_t before = ie_doc_view_level(d);
        ie_view_zoom(d, before < 0 ? 2.0 : 0.5, cx, cy);
        if (ie_doc_view_level(d) == before) return; /* no memory */
    }
}

void ie_view_home(ie_doc *d) {
    if (d->stroke) return;
    d->cam.node = d->space->home;
    d->cam.zoom = 1.0;
    d->cam.x = floor(-d->cam.w * 0.5);
    d->cam.y = floor(-d->cam.h * 0.5);
    settle(d);
}

typedef struct extent {
    int32_t node;
    double x0, y0, x1, y1;
} extent;

/* Shrink `e` to the visible pixels in it. Tiles that show nothing themselves
 * but have finer ones below count whole and set *vague. */
static bool tighten(ie_doc *d, extent *e, uint8_t *px, bool *vague) {
    double b[4] = { 1e18, 1e18, -1e18, -1e18 };
    const extent in = *e;
    *vague = false;
    for (int64_t ty = (int64_t)floor(in.y0 / T); (double)ty * T < in.y1; ty++) {
        for (int64_t tx = (int64_t)floor(in.x0 / T); (double)tx * T < in.x1; tx++) {
            const int32_t n = space_step(d->space, in.node, tx, ty);
            if (n < 0) continue;
            bool any = false;
            if (ie_node_render(d, n, px))
                for (size_t i = 0; i < IE_TILE_PIXELS && !any; i++) any = px[i * 4 + 3] != 0;
            if (!any && !d->space->v[n].below) continue;
            if (!any) *vague = true;
            for (int y = 0; y < T; y++)
                for (int x = 0; x < T; x++) {
                    if (any && !px[((size_t)y * T + (size_t)x) * 4 + 3]) continue;
                    const double X = (double)(tx * T + x), Y = (double)(ty * T + y);
                    if (X < b[0]) b[0] = X;
                    if (Y < b[1]) b[1] = Y;
                    if (X + 1 > b[2]) b[2] = X + 1;
                    if (Y + 1 > b[3]) b[3] = Y + 1;
                }
        }
    }
    if (b[0] > b[2]) return false;
    const double tx = floor(b[0] / T), ty = floor(b[1] / T);
    const int32_t n = space_step(d->space, in.node, (int64_t)tx, (int64_t)ty);
    if (n < 0) return false;
    e->node = n; /* keep the numbers small */
    e->x0 = b[0] - tx * T;
    e->y0 = b[1] - ty * T;
    e->x1 = b[2] - tx * T;
    e->y1 = b[3] - ty * T;
    return true;
}

static void mark_visit(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    space_mark((ie_space *)user, (int32_t)k.tx);
}

bool ie_view_fit(ie_doc *d) {
    ie_space *sp = d->space;
    if (d->stroke || d->cam.w <= 0 || d->cam.h <= 0) return false;
    /* Forget nodes whose tiles were undone. The history holds tiles too, but
     * undo marks them again. */
    for (int32_t i = 0; i < sp->n; i++) sp->v[i].here = sp->v[i].below = 0;
    for (int i = 0; i < d->list.count; i++) ie_tile_store_foreach(d->list.items[i].px->store, mark_visit, sp);
    uint8_t *px = (uint8_t *)malloc(T * T * 4);
    if (!px) return false;
    extent e = { sp->root, 0, 0, T, T };
    /* Walk down from the coarsest tile until the drawing is seen and large
     * enough to measure, or wider than any view. */
    bool found, vague;
    while ((found = tighten(d, &e, px, &vague))) {
        const double side = e.x1 - e.x0 > e.y1 - e.y0 ? e.x1 - e.x0 : e.y1 - e.y0;
        if (side > 8 * T || (!vague && side >= 128)) break;
        const int32_t c = space_child(sp, e.node, 0);
        if (c < 0) break;
        const extent f = { c, e.x0 * 2 - 2, e.y0 * 2 - 2, e.x1 * 2 + 2, e.y1 * 2 + 2 }; /* faint rims */
        e = f;
    }
    free(px);
    for (int i = 0; i < d->list.count; i++)
        if (d->list.items[i].mask) ie_tile_store_foreach(d->list.items[i].mask->store, mark_visit, sp);
    if (d->sel) ie_tile_store_foreach(d->sel->store, mark_visit, sp);
    if (!found) return false;
    const double bw = e.x1 - e.x0, bh = e.y1 - e.y0;
    double z = (d->cam.w - 40.0) / bw;
    if ((d->cam.h - 40.0) / bh < z) z = (d->cam.h - 40.0) / bh;
    if (!(z > 1e-3)) z = 1e-3;
    d->cam.node = e.node;
    d->cam.zoom = 1.0;
    d->cam.x = (e.x0 + e.x1 - d->cam.w) * 0.5;
    d->cam.y = (e.y0 + e.y1 - d->cam.h) * 0.5;
    settle(d);
    ie_view_zoom(d, z, d->cam.w * 0.5, d->cam.h * 0.5);
    return true;
}

static void on_paper(const uint8_t paper[4], ie_format fmt, uint8_t *px) {
    if (!paper[3] || px_opaque(px, ie_format_bpp(fmt))) return;
    float a[4], b[4];
    ie_rgba8_to_f32(a, paper, 1);
    ie_channel_load(IE_CH_COLOUR, fmt, b, px, 1);
    ie_composite_span(a, b, 1, IE_BLEND_NORMAL, 1.0f);
    ie_channel_store(IE_CH_COLOUR, fmt, px, a, 1);
}

bool space_pick(ie_doc *d, int x, int y, uint8_t rgba[4]) {
    const int32_t n = space_step(d->space, d->cam.node, ie_floordiv(x, T), ie_floordiv(y, T));
    const size_t bpp = ie_format_bpp(d->fmt);
    uint8_t *px = (uint8_t *)malloc(T * T * bpp);
    if (n < 0 || !px) {
        free(px);
        return false;
    }
    memset(rgba, 0, 4);
    if (space_render(d, n, d->fmt, px)) {
        const int tx = (int)ie_floormod(x, T), ty = (int)ie_floormod(y, T);
        doc_out_srgb(d, IE_CH_COLOUR, IE_FMT_RGBA8, rgba, d->fmt, px + ((size_t)ty * T + (size_t)tx) * bpp, 1, tx, ty);
    }
    free(px);
    on_paper(d->paper, IE_FMT_RGBA8, rgba);
    return true;
}

/* Copy tiles into a w x h rectangle at (x, y), counted from `node`; s = NULL
 * reads all layers. */
bool space_read(ie_doc *d, const layer_px *s, int32_t node, int64_t x, int64_t y, int w, int h, ie_format to,
                void *data) {
    uint8_t *px = (uint8_t *)malloc(T * T * PX_MOST), *out = (uint8_t *)data;
    if (!px) return false;
    const ie_format fmt = s ? ie_tile_store_format(s->store) : to;
    const size_t b = ie_format_bpp(to), sb = ie_format_bpp(fmt);
    memset(out, s ? s->outside : 0, (size_t)w * (size_t)h * b);
    bool ok = true;
    for (int64_t ty = ie_floordiv(y, T); ok && ty * T < y + h; ty++) {
        for (int64_t tx = ie_floordiv(x, T); ok && tx * T < x + w; tx++) {
            const int32_t n = space_step(d->space, node, tx, ty);
            if (n < 0) {
                ok = false;
                break;
            }
            const uint8_t *from = s ? space_tile(d, s, n, px) : space_render(d, n, fmt, px) ? px : NULL;
            if (!from) continue;
            const int64_t ax = tx * T > x ? tx * T : x, ay = ty * T > y ? ty * T : y;
            const int64_t bx = tx * T + T < x + w ? tx * T + T : x + w, by = ty * T + T < y + h ? ty * T + T : y + h;
            for (int64_t r = ay; r < by; r++)
                px_to(to, out + ((size_t)(r - y) * (size_t)w + (size_t)(ax - x)) * b, fmt,
                      from + ((size_t)(r - ty * T) * T + (size_t)(ax - tx * T)) * sb, (size_t)(bx - ax),
                      (int)(ax - tx * T), (int)(r - ty * T));
        }
    }
    free(px);
    return ok;
}

ie_doc *ie_doc_view_snapshot(ie_doc *d) {
    const ie_view *v = &d->cam;
    const double fw = ceil(v->w / v->zoom), fh = ceil(v->h / v->zoom);
    if (d->stroke || !(fw >= 1 && fh >= 1 && fw <= IE_DOC_MAX_SIDE && fh <= IE_DOC_MAX_SIDE)) return NULL;
    const int w = (int)fw, h = (int)fh;
    const size_t n = (size_t)w * (size_t)h;
    const size_t bpp = ie_format_bpp(d->fmt);
    uint8_t *px = (uint8_t *)malloc(n * bpp);
    ie_doc *out = NULL;
    if (px && space_read(d, NULL, v->node, (int64_t)floor(v->x), (int64_t)floor(v->y), w, h, d->fmt, px)) {
        uint8_t paper[4] = { 0, 0, 0, d->paper[3] };
        doc_rgb_in(d, IE_CH_COLOUR, paper, d->paper);
        for (size_t i = 0; i < n; i++) on_paper(paper, d->fmt, px + i * bpp);
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        memcpy(p.name, "Background", 11);
        p.opacity = 1.0f;
        p.visible = true;
        out = ie_doc_new(w, h);
        if (out && (!ie_doc_load_format(out, d->fmt) ||
                    !ie_doc_load_entry_px(out, IE_LAYER_RASTER, 0, &p, 0, 0, w, h, d->fmt, px))) {
            ie_doc_free(out);
            out = NULL;
        }
        if (out) {
            out->local_only = out->saved_local_only = d->local_only;
            (void)ie_doc_load_profile(out, d->profile);
            out->srgb_mix = out->saved_srgb_mix = d->srgb_mix;
        }
    }
    free(px);
    return out;
}

/* ---- painting ---- */

typedef struct touched {
    int32_t node;
    ie_tile *cover;     /* A16; NULL for finer tiles, which use their ancestor's */
    ie_tile *base;      /* before the stroke, NULL = clear */
    ie_tile *colour;    /* to paint with, where the brush has no single colour */
    int64_t tx, ty;     /* from the view's anchor; tiles with coverage only */
    bool used;          /* recorded in the history */
    int x0, y0, x1, y1; /* dirty coverage; x0 >= x1 = clean */
} touched;

typedef struct below {
    int32_t node;
    int k, x, y;
} below;

struct space_paint {
    ie_doc *d;
    layer_px *px;
    layer_px *before;   /* the pixels from before the stroke, or NULL */
    bool works;         /* the tiles' colours are work tiles of retouch.c */
    doc_shade_fn shade; /* instead of the brush's colour */
    void *shade_user;
    touched *v;
    size_t n, cap;
    below *stack;
    size_t stack_cap;
    dirty_list changed;
};

static void share_visit(ie_tile_key k, const ie_tile *t, void *user) {
    ie_tile_unref(ie_tile_store_swap((ie_tile_store *)user, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
}

space_paint *space_paint_new(ie_doc *d, layer_px *px, bool keep) {
    space_paint *p = (space_paint *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->d = d;
    p->px = px;
    if (!keep) return p;
    p->before = doc_px_new(ie_tile_store_format(px->store));
    if (p->before) p->before->outside = px->outside;
    if (p->before) ie_tile_store_foreach(px->store, share_visit, p->before->store);
    if (p->before && ie_tile_store_count(p->before->store) == ie_tile_store_count(px->store)) return p;
    space_paint_free(p);
    return NULL;
}

void space_paint_shade(space_paint *p, doc_shade_fn shade, void *user) {
    p->shade = shade;
    p->shade_user = user;
}

void space_paint_free(space_paint *p) {
    if (!p) return;
    for (size_t i = 0; i < p->n; i++) {
        p->d->space->v[p->v[i].node].slot = 0;
        ie_tile_unref(p->v[i].cover);
        ie_tile_unref(p->v[i].base);
        ie_tile_unref(p->v[i].colour);
    }
    doc_px_unref(p->before);
    free(p->v);
    free(p->stack);
    free(p->changed.v);
    free(p);
}

static touched *touch(space_paint *p, int32_t node) {
    ie_node *e = &p->d->space->v[node];
    if (e->slot) return &p->v[e->slot - 1];
    if (p->n == p->cap) {
        const size_t cap = p->cap ? p->cap * 2 : 64;
        touched *v = (touched *)realloc(p->v, cap * sizeof *v);
        if (!v) return NULL;
        p->v = v;
        p->cap = cap;
    }
    touched *t = &p->v[p->n++];
    memset(t, 0, sizeof *t);
    t->node = node;
    e->slot = (int32_t)p->n;
    return t;
}

uint16_t *space_paint_cover(space_paint *p, int64_t tx, int64_t ty, int x0, int y0, int x1, int y1) {
    const int32_t n = space_step(p->d->space, p->d->cam.node, tx, ty);
    touched *t = n < 0 ? NULL : touch(p, n);
    if (!t || (!t->cover && !(t->cover = ie_tile_new(IE_FMT_A16)))) return NULL;
    t->tx = tx;
    t->ty = ty;
    if (t->x0 >= t->x1) {
        t->x0 = x0;
        t->y0 = y0;
        t->x1 = x1;
        t->y1 = y1;
    } else {
        if (x0 < t->x0) t->x0 = x0;
        if (y0 < t->y0) t->y0 = y0;
        if (x1 > t->x1) t->x1 = x1;
        if (y1 > t->y1) t->y1 = y1;
    }
    return (uint16_t *)(uintptr_t)ie_tile_data(t->cover);
}

/* Pixels to write, with the state from before the stroke kept in t->base.
 * NULL when there is nothing to do here. */
static uint8_t *open_tile(space_paint *p, touched *t, bool clears) {
    ie_space *sp = p->d->space;
    const ie_tile_key key = space_key(sp, t->node);
    if (t->used) return (uint8_t *)ie_tile_store_write(p->px->store, key);
    const ie_tile *cur = ie_tile_store_get(p->px->store, key);
    if (!cur && clears && !find_source(sp, p->px, t->node).px) return NULL;
    ie_tile *base = ie_tile_ref((ie_tile *)(uintptr_t)cur);
    uint8_t *out = write_node(p->d, p->d->undo, p->px, t->node);
    if (!out) {
        ie_tile_unref(base);
        return NULL;
    }
    /* A new tile starts as the enlarged coarser one, which is the base. */
    if (!base) base = ie_tile_clone(ie_tile_store_get(p->px->store, key));
    if (!base) return NULL;
    t->base = base;
    t->used = true;
    return out;
}

static bool push_below(space_paint *p, size_t *n, below b) {
    if (*n == p->stack_cap) {
        const size_t cap = p->stack_cap ? p->stack_cap * 2 : 64;
        below *s = (below *)realloc(p->stack, cap * sizeof *s);
        if (!s) return false;
        p->stack = s;
        p->stack_cap = cap;
    }
    p->stack[(*n)++] = b;
    return true;
}

/* Part of [a, b) coverage pixels that falls in a tile 2^k times finer whose
 * corner is at coverage pixel c, in the tile's own pixels. */
static bool clip(int a, int b, int c, int k, int *o0, int *o1) {
    if (k >= 8) {
        *o0 = 0;
        *o1 = T;
        return c >= a && c < b;
    }
    const int lo = (a - c) * (1 << k), hi = (b - c) * (1 << k);
    *o0 = lo > 0 ? lo : 0;
    *o1 = hi < T ? hi : T;
    return *o0 < *o1;
}

/* The colours of a tile, for a clone or a shade. */
static const uint8_t *tile_colour(space_paint *p, touched *t, const ie_brush *b) {
    if (t->colour) return (const uint8_t *)ie_tile_data(t->colour);
    const ie_format store = ie_tile_store_format(p->px->store), fmt = store == IE_FMT_A8 ? IE_FMT_RGBA8 : store;
    if (!(t->colour = ie_tile_new(fmt))) return NULL;
    uint8_t *c = (uint8_t *)(uintptr_t)ie_tile_data(t->colour);
    if (p->shade) {
        for (int y = 0; y < T; y++)
            p->shade(p->shade_user, (int)(t->tx * T), (int)(t->ty * T) + y, T, fmt,
                     c + (size_t)y * T * ie_format_bpp(fmt));
        return c;
    }
    const int k = p->d->space->v[t->node].level - p->d->space->v[p->d->cam.node].level;
    if (k <= 32)
        (void)space_read(p->d, p->before, t->node, (int64_t)b->clone_dx * ((int64_t)1 << k),
                         (int64_t)b->clone_dy * ((int64_t)1 << k), T, T, fmt, c);
    return c;
}

/* ---- work tiles for retouch.c ---- */

void space_paint_works(space_paint *p) {
    p->works = true;
    for (size_t i = 0; i < p->n; i++) {
        touched *t = &p->v[i];
        ie_tile_unref(t->colour);
        t->colour = NULL;
        if (t->cover) {
            t->x0 = t->y0 = 0;
            t->x1 = t->y1 = T;
        }
    }
}

uint8_t *space_paint_work(space_paint *p, int64_t tx, int64_t ty) {
    const int32_t n = space_step(p->d->space, p->d->cam.node, tx, ty);
    touched *t = n < 0 ? NULL : touch(p, n);
    if (!t) return NULL;
    if (!t->colour) {
        const bool mask = px_bpp(p->px) == 1;
        ie_tile *c = ie_tile_new(mask ? IE_FMT_RGBA8 : ie_tile_store_format(p->px->store));
        if (!c) return NULL;
        uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(c);
        if (!space_read(p->d, p->before, n, 0, 0, T, T, ie_tile_store_format(p->px->store), o)) {
            ie_tile_unref(c);
            return NULL;
        }
        if (mask) doc_grey_out(o);
        t->colour = c;
    }
    return (uint8_t *)(uintptr_t)ie_tile_data(t->colour);
}

const uint8_t *space_paint_before(space_paint *p, int64_t tx, int64_t ty, uint8_t *buf) {
    return space_read(p->d, p->before, p->d->cam.node, tx * T, ty * T, T, T, ie_tile_store_format(p->px->store), buf)
               ? buf
               : NULL;
}

void space_paint_covered(space_paint *p, int64_t tx, int64_t ty, uint8_t *in) {
    const int32_t n = space_step(p->d->space, p->d->cam.node, tx, ty);
    const int32_t slot = n < 0 ? 0 : p->d->space->v[n].slot;
    if (!slot || !p->v[slot - 1].cover) return;
    const uint16_t *cov = (const uint16_t *)ie_tile_data(p->v[slot - 1].cover);
    const layer_px *sel = p->d->sel;
    uint8_t buf[IE_TILE_PIXELS];
    const uint8_t *s = sel ? space_tile(p->d, sel, n, buf) : NULL;
    if (sel && !s && !sel->outside) return;
    for (int i = 0; i < IE_TILE_PIXELS; i++) in[i] = cov[i] && (!s || s[i]);
}

/* Paint a rectangle of one tile with the coverage in *in, inside the selection. */
static bool paint_tile(space_paint *p, touched *t, paint_in *in, int x0, int y0, int x1, int y1) {
    const layer_px *sel = p->d->sel;
    uint8_t buf[IE_TILE_PIXELS];
    in->sel = sel ? space_tile(p->d, sel, t->node, buf) : NULL;
    if (sel && !in->sel && !sel->outside) return false;
    uint8_t *out = open_tile(p, t, in->brush->erase && !in->mask);
    if (!out) return false;
    paint_blend(in, out, (const uint8_t *)ie_tile_data(t->base), x0, y0, x1, y1);
    space_touch(p->d->space, t->node);
    return true;
}

void space_paint_resolve(space_paint *p, const ie_brush *b) {
    ie_space *sp = p->d->space;
    const bool mask = px_bpp(p->px) == 1;
    const bool copies = p->before && b->clone && !p->works;
    const ie_format fmt = mask ? IE_FMT_RGBA8 : ie_tile_store_format(p->px->store);
    const ie_channel ch = mask ? IE_CH_TEXTURE1 : ie_doc_layer_channel(p->d, p->d->list.active);
    p->changed.n = 0;
    const size_t count = p->n; /* finer tiles are appended while we go */
    for (size_t i = 0; i < count; i++) {
        touched *t = &p->v[i];
        if (!t->cover || t->x0 >= t->x1) continue;
        const dirty r = { t->node, t->x0, t->y0, t->x1, t->y1 };
        const uint16_t *cov = (const uint16_t *)ie_tile_data(t->cover);
        t->x0 = t->x1 = 0;
        bool any = false;
        for (int y = r.y0; y < r.y1 && !any; y++)
            for (int x = r.x0; x < r.x1 && !any; x++) any = cov[y * T + x] != 0;
        if (!any) continue;
        const uint8_t *colour = NULL;
        if (p->works)
            colour = space_paint_work(p, t->tx, t->ty);
        else if (p->shade || copies)
            colour = tile_colour(p, t, b);
        t = &p->v[i];
        if ((p->works || p->shade || copies) && !colour) continue;
        paint_in in = { b, mask, cov, 0, 0, 0, colour, false, NULL, fmt, ch };
        if (paint_tile(p, t, &in, r.x0, r.y0, r.x1, r.y1)) (void)dirty_add(&p->changed, r);
        if (!sp->v[r.node].below) continue;
        /* Finer tiles under this one get the same paint, enlarged. */
        size_t n = 0;
        const below top = { r.node, 0, 0, 0 };
        (void)push_below(p, &n, top);
        while (n) {
            const below e = p->stack[--n];
            int x0, y0, x1, y1;
            if (!clip(r.x0, r.x1, e.x, e.k, &x0, &x1) || !clip(r.y0, r.y1, e.y, e.k, &y0, &y1)) continue;
            if (e.k > 0 && sp->v[e.node].here && ie_tile_store_get(p->px->store, space_key(sp, e.node))) {
                touched *f = touch(p, e.node);
                paint_in fine = { b, mask, cov, e.k, e.x, e.y, colour, false, NULL, fmt, ch };
                /* A clone copies finer pixels from finer pixels. */
                if (f && copies) {
                    fine.colour = tile_colour(p, f, b);
                    fine.own_colour = true;
                }
                if (f && (!copies || fine.colour)) (void)paint_tile(p, f, &fine, x0, y0, x1, y1);
            }
            if (!sp->v[e.node].below) continue;
            const int half = e.k < 8 ? T >> (e.k + 1) : 0;
            for (int q = 0; q < 4; q++) {
                const int32_t c = sp->v[e.node].child[q];
                if (c < 0) continue;
                const below g = { c, e.k < 8 ? e.k + 1 : 8, e.x + (q & 1) * half, e.y + (q >> 1) * half };
                (void)push_below(p, &n, g);
            }
        }
    }
    (void)propagate(p->d, p->d->undo, p->px, &p->changed);
}
