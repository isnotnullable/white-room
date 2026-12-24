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
        sp->v = v; sp->cap = cap;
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
    if (sp->root < 0) { free(sp); return NULL; }
    return sp;
}

void space_free(ie_space *sp) {
    if (!sp) return;
    free(sp->v);
    free(sp->path);
    free(sp);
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
            sp->path = path; sp->path_cap = cap;
        }
        sp->path[depth++] = (uint8_t)(ie_floormod(x, 2) | ie_floormod(y, 2) << 1);
        dx = ie_floordiv(x, 2);
        dy = ie_floordiv(y, 2);
        n = p;
    }
    while (depth > 0 && n >= 0) n = space_child(sp, n, sp->path[--depth]);
    return n;
}

static void mark(ie_space *sp, int32_t n) {
    sp->v[n].here = 1;
    for (n = sp->v[n].parent; n >= 0 && !sp->v[n].below; n = sp->v[n].parent) sp->v[n].below = 1;
}

void space_touch(ie_space *sp, int32_t n) {
    sp->v[n].version++;
    mark(sp, n);
}

ie_tile_key space_key(const ie_space *sp, int32_t n) { return ie_key(sp->v[n].level, n, 0); }

int32_t ie_node_step(ie_doc *d, int32_t node, int64_t tx, int64_t ty) { return space_step(d->space, node, tx, ty); }
int32_t ie_node_find_parent(const ie_doc *d, int32_t n, int *q) { *q = d->space->v[n].q; return d->space->v[n].parent; }
int32_t ie_node_find_child(const ie_doc *d, int32_t n, int q) { return d->space->v[n].child[q]; }

/* ---- what a layer shows at a node ---- */

typedef struct source {
    const uint8_t *px;     /* NULL = nothing */
    int32_t        node;
    int            k;      /* enlarged 2^k times; 8 stands for 8 and more */
    int            x, y;   /* where the node's corner falls in px */
} source;

static source find_source(const ie_space *sp, const ie_tile_store *s, int32_t n) {
    source r = { NULL, -1, 0, 0, 0 };
    for (; n >= 0; n = sp->v[n].parent) {
        const ie_node *e = &sp->v[n];
        if (e->here) {
            const ie_tile *t = ie_tile_store_get(s, space_key(sp, n));
            if (t) { r.px = (const uint8_t *)ie_tile_data(t); r.node = n; return r; }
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
    const uint8_t *row = s->px + (size_t)(s->y + (y >> s->k)) * T * 4 + (size_t)s->x * 4;
    if (s->k == 0) { memcpy(out, row, T * 4); return; }
    const int run = 1 << s->k;
    for (int x = 0; x < T; x += run, row += 4)
        for (int i = 0; i < run; i++) memcpy(out + (size_t)(x + i) * 4, row, 4);
}

static void source_tile(const source *s, uint8_t *out) {
    for (int y = 0; y < T; y++) {
        uint8_t *row = out + (size_t)y * T * 4;
        if (y & ((1 << s->k) - 1)) memcpy(row, row - T * 4, T * 4);
        else source_row(s, y, row);
    }
}

static bool shown(const layer_item *it) { return it->props.visible && it->props.opacity > 0.0f; }

uint32_t ie_node_version(const ie_doc *d, int32_t node) {
    uint32_t h = 2166136261u;
#define MIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u, h ^= h >> 15)
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (!shown(it)) continue;
        const source s = find_source(d->space, it->px->store, node);
        if (!s.px) continue;
        MIX(s.node + 1);
        MIX(d->space->v[s.node].version);
        MIX(it->props.blend);
        MIX(it->props.opacity * 16777216.0f);
    }
#undef MIX
    return h ? h : 1;
}

/* Layers from a list of sources, bottom first. */
static bool blend_sources(const source *src, const ie_layer_props *const *props, int n, uint8_t *rgba) {
    if (n == 0) return false;
    if (n == 1 && props[0]->opacity >= 1.0f) { source_tile(&src[0], rgba); return true; }
    float acc[T * 4], line[T * 4];
    uint8_t px[T * 4];
    int still = 8;                       /* rows repeat when every source is enlarged */
    for (int i = 0; i < n; i++) if (src[i].k < still) still = src[i].k;
    for (int y = 0; y < T; y++) {
        uint8_t *row = rgba + (size_t)y * T * 4;
        if (y & ((1 << still) - 1)) { memcpy(row, row - T * 4, T * 4); continue; }
        memset(acc, 0, sizeof acc);
        for (int i = 0; i < n; i++) {
            source_row(&src[i], y, px);
            ie_rgba8_to_f32(line, px, T);
            ie_composite_span(acc, line, T, props[i]->blend, props[i]->opacity);
        }
        ie_f32_to_rgba8(row, acc, T);
    }
    return true;
}

bool ie_node_render(const ie_doc *d, int32_t node, uint8_t *rgba) {
    source src[IE_DOC_MAX_LAYERS];
    const ie_layer_props *props[IE_DOC_MAX_LAYERS];
    int n = 0;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (!shown(it)) continue;
        src[n] = find_source(d->space, it->px->store, node);
        props[n] = &it->props;
        if (src[n].px) n++;
    }
    return blend_sources(src, props, n, rgba);
}

/* ---- keeping coarser tiles current ---- */

typedef struct dirty { int32_t node; int x0, y0, x1, y1; } dirty;
typedef struct dirty_list { dirty *v; size_t n, cap; } dirty_list;

static bool dirty_add(dirty_list *l, dirty r) {
    if (l->n == l->cap) {
        const size_t cap = l->cap ? l->cap * 2 : 32;
        dirty *v = (dirty *)realloc(l->v, cap * sizeof *v);
        if (!v) return false;
        l->v = v; l->cap = cap;
    }
    l->v[l->n++] = r;
    return true;
}

/* A writable tile, starting out as what the layer shows there now. */
static uint8_t *write_node(ie_doc *d, ie_undo *u, ie_tile_store *s, int32_t n) {
    const ie_tile_key key = space_key(d->space, n);
    const bool fresh = ie_tile_store_get(s, key) == NULL;
    uint8_t *p = (uint8_t *)ie_undo_write_tile(u, s, key);
    if (p && fresh) {
        const int32_t up = d->space->v[n].parent;
        if (up >= 0) {                   /* skip the new tile itself */
            source src = find_source(d->space, s, up);
            const int q = d->space->v[n].q;
            if (src.px) {
                /* One more step down: refine the corner by this quadrant. */
                const int half = T >> (src.k + 1);
                src.x += (q & 1) * half;
                src.y += (q >> 1) * half;
                if (src.k < 8) src.k++;
                source_tile(&src, p);
            }
        }
    }
    if (p) space_touch(d->space, n);
    return p;
}

/* Average [x0,x1) x [y0,y1) of a quarter-size child into out (T/2 wide). */
static void shrink(const uint8_t *c, int x0, int y0, int x1, int y1, uint8_t *out) {
    for (int y = y0; y < y1; y++) {
        const uint8_t *r = c + (size_t)y * 2 * T * 4 + (size_t)x0 * 8;
        uint8_t *o = out + ((size_t)y * (T / 2) + (size_t)x0) * 4;
        for (int x = x0; x < x1; x++, r += 8, o += 4) {
            const uint8_t *p[4] = { r, r + 4, r + T * 4, r + T * 4 + 4 };
            unsigned a = 0, s[3] = { 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                a += p[i][3];
                for (int k = 0; k < 3; k++) s[k] += (unsigned)p[i][k] * p[i][3];
            }
            o[3] = (uint8_t)((a + 2) / 4);
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)(o[3] ? (s[k] + a / 2) / a : 0);
        }
    }
}

static bool px_same(const uint8_t *a, const uint8_t *b) {
    return a[3] == b[3] && (a[3] == 0 || memcmp(a, b, 3) == 0);
}

/* Carry changed rectangles up, level by level, until nothing changes any
 * more: a finite drawing fades out some 12 levels above its own size. All
 * entries of `l` must be at one level. Uses up the list. */
static bool propagate(ie_doc *d, ie_undo *u, ie_tile_store *s, dirty_list *l) {
    ie_space *sp = d->space;
    dirty_list next = { NULL, 0, 0 };
    uint8_t *box = (uint8_t *)malloc(T / 2 * T / 2 * 4);
    bool ok = box != NULL;
    while (ok && l->n) {
        next.n = 0;
        for (size_t i = 0; ok && i < l->n; i++) {
            const dirty c = l->v[i];
            const int32_t p = space_parent(sp, c.node);
            const ie_tile *ct = ie_tile_store_get(s, space_key(sp, c.node));
            if (p < 0) { ok = false; break; }
            if (!ct) continue;
            const int q = sp->v[c.node].q, ox = (q & 1) * T / 2, oy = (q >> 1) * T / 2;
            int x0 = c.x0 / 2, y0 = c.y0 / 2, x1 = (c.x1 + 1) / 2, y1 = (c.y1 + 1) / 2;
            const source old = find_source(sp, s, p);
            shrink((const uint8_t *)ie_tile_data(ct), x0, y0, x1, y1, box);
            static const uint8_t none[4] = { 0, 0, 0, 0 };
            bool same = true;
            for (int y = y0; y < y1 && same; y++)
                for (int x = x0; x < x1 && same; x++) {
                    const uint8_t *o = old.px ? old.px + ((size_t)(old.y + ((oy + y) >> old.k)) * T +
                                                          (size_t)(old.x + ((ox + x) >> old.k))) * 4 : none;
                    same = px_same(o, box + ((size_t)y * (T / 2) + (size_t)x) * 4);
                }
            if (same) continue;
            const bool fresh = old.node != p;
            uint8_t *out = write_node(d, u, s, p);
            if (!out) { ok = false; break; }
            dirty r = { p, ox + x0, oy + y0, ox + x1, oy + y1 };
            if (fresh) {
                /* Children whose earlier changes were too faint count too. */
                for (int k = 0; k < 4; k++) {
                    const int32_t cn = sp->v[p].child[k];
                    const ie_tile *kt = cn >= 0 ? ie_tile_store_get(s, space_key(sp, cn)) : NULL;
                    if (!kt) continue;
                    shrink((const uint8_t *)ie_tile_data(kt), 0, 0, T / 2, T / 2, box);
                    for (size_t y = 0; y < T / 2; y++)
                        memcpy(out + (((size_t)(k >> 1) * T / 2 + y) * T + (size_t)(k & 1) * T / 2) * 4,
                               box + y * (T / 2) * 4, T / 2 * 4);
                }
                r.x0 = r.y0 = 0; r.x1 = r.y1 = T;
            } else {
                for (int y = y0; y < y1; y++)
                    memcpy(out + ((size_t)(oy + y) * T + (size_t)(ox + x0)) * 4,
                           box + ((size_t)y * (T / 2) + (size_t)x0) * 4, (size_t)(x1 - x0) * 4);
            }
            size_t j = next.n;
            while (j > 0 && next.v[j - 1].node != p) j--;
            if (j == 0) ok = dirty_add(&next, r);
            else {
                dirty *e = &next.v[j - 1];
                if (r.x0 < e->x0) e->x0 = r.x0;
                if (r.y0 < e->y0) e->y0 = r.y0;
                if (r.x1 > e->x1) e->x1 = r.x1;
                if (r.y1 > e->y1) e->y1 = r.y1;
            }
        }
        dirty_list t = *l; *l = next; next = t;
    }
    free(box);
    free(next.v);
    l->n = 0;
    return ok;
}

/* ---- documents ---- */

ie_doc *ie_doc_new_infinite(const uint8_t paper[4]) {
    ie_doc *d = ie_doc_new(1, 1);        /* history and tables; then drop the size */
    if (!d) return NULL;
    for (int l = 0; l < d->nlevels; l++) { free(d->levels[l].valid); free(d->levels[l].version); }
    memset(d->levels, 0, sizeof d->levels);
    d->nlevels = d->w = d->h = d->nx = d->ny = 0;
    d->space = space_new(0);
    if (!d->space) { ie_doc_free(d); return NULL; }
    memcpy(d->paper, paper, 4);
    d->cam.zoom = 1.0;
    return d;
}

typedef struct convert { ie_doc *d; ie_tile_store *out; dirty_list l; bool ok; } convert;

static void convert_visit(ie_tile_key k, const ie_tile *t, void *user) {
    convert *c = (convert *)user;
    if (!c->ok || k.level != 0) return;
    const int32_t n = space_step(c->d->space, c->d->space->home, k.tx, k.ty);
    const dirty r = { n, 0, 0, T, T };
    if (n < 0 || !dirty_add(&c->l, r)) { c->ok = false; return; }
    ie_tile_unref(ie_tile_store_swap(c->out, space_key(c->d->space, n), ie_tile_ref((ie_tile *)(uintptr_t)t)));
    if (!ie_tile_store_get(c->out, space_key(c->d->space, n))) c->ok = false;
    space_touch(c->d->space, n);
}

static bool convert_layer(ie_doc *d, const layer_px *px, const ie_layer_props *p) {
    convert c = { d, ie_tile_store_new(IE_FMT_RGBA8), { NULL, 0, 0 }, true };
    if (c.out) ie_tile_store_foreach(px->store, convert_visit, &c);
    const bool ok = c.out && c.ok && propagate(d, NULL, c.out, &c.l) && doc_push_layer(d, p, c.out);
    free(c.l.v);
    if (!ok) ie_tile_store_free(c.out);
    return ok;
}

ie_doc *ie_doc_to_infinite(ie_doc *src) {
    static const uint8_t clear[4] = { 0, 0, 0, 0 };
    if (doc_unfit(src)) return NULL;
    ie_doc *d = ie_doc_new_infinite(clear);
    if (!d) return NULL;
    d->local_only = src->local_only;
    bool ok = true;
    if (!ie_doc_layers_plain(src)) {
        layer_px *all = doc_compose_px(src, 0, src->list.count, true, IE_CH_COLOUR);
        const layer_item one = doc_item_new(all, IE_LAYER_RASTER, "Image");
        ok = all && convert_layer(d, all, &one.props);
        doc_px_unref(all);
    } else {
        for (int i = 0; ok && i < src->list.count; i++) ok = convert_layer(d, src->list.items[i].px, &src->list.items[i].props);
        if (ok) d->list.active = src->list.active;
    }
    if (ok) return d;
    ie_doc_free(d);
    return NULL;
}

bool ie_doc_layers_plain(const ie_doc *d) {
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST || it->mask) return false;
    }
    return true;
}

const uint8_t *ie_doc_paper(const ie_doc *d) { return d->paper; }

bool space_fill_store(ie_doc *d, ie_tile_store *s, int x0, int y0, int w, int h, const uint8_t *rgba) {
    dirty_list l = { NULL, 0, 0 };
    bool ok = true;
    const int64_t X1 = (int64_t)x0 + w, Y1 = (int64_t)y0 + h;
    for (int64_t ty = ie_floordiv(y0, T); ok && ty * T < Y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, T); ok && tx * T < X1; tx++) {
            const int64_t ox = tx * T, oy = ty * T;
            const int64_t ax = ox > x0 ? ox : x0, ay = oy > y0 ? oy : y0;
            const int64_t bx = ox + T < X1 ? ox + T : X1, by = oy + T < Y1 ? oy + T : Y1;
            bool any = false;
            for (int64_t y = ay; y < by && !any; y++) {
                const uint8_t *p = rgba + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * 4;
                for (int64_t x = ax; x < bx && !any; x++, p += 4) any = p[3] != 0;
            }
            if (!any) continue;
            const int32_t n = space_step(d->space, d->cam.node, tx, ty);
            uint8_t *out = n < 0 ? NULL : (uint8_t *)ie_tile_store_write(s, space_key(d->space, n));
            const dirty r = { n, 0, 0, T, T };
            if (!out || !dirty_add(&l, r)) { ok = false; break; }
            space_touch(d->space, n);
            for (int64_t y = ay; y < by; y++)
                memcpy(out + ((size_t)(y - oy) * T + (size_t)(ax - ox)) * 4,
                       rgba + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * 4, (size_t)(bx - ax) * 4);
        }
    }
    ok = ok && propagate(d, NULL, s, &l);
    free(l.v);
    return ok;
}

typedef struct merge { ie_doc *d; const layer_item *lo, *up; ie_tile_store *out; bool ok; } merge;

static void merge_node(ie_tile_key k, const ie_tile *t, void *user) {
    merge *m = (merge *)user;
    (void)t;
    if (!m->ok || ie_tile_store_get(m->out, k)) return;
    source s[2];
    ie_layer_props lp = m->lo->props;
    lp.blend = IE_BLEND_NORMAL;
    const ie_layer_props *p[2] = { &lp, &m->up->props };
    int n = 0;
    s[n] = find_source(m->d->space, m->lo->px->store, (int32_t)k.tx);
    if (s[n].px) n++; else p[0] = p[1];
    if (m->up->props.visible) {
        s[n] = find_source(m->d->space, m->up->px->store, (int32_t)k.tx);
        if (s[n].px) n++;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(m->out, k);
    if (!out) { m->ok = false; return; }
    (void)blend_sources(s, p, n, out);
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

static double within(double v, double m) { return v > -m ? (v < m ? v : m) : -m; }   /* NaN gives -m */

void ie_view_pan(ie_doc *d, double dx, double dy) {
    if (d->stroke) return;
    d->cam.x -= within(dx, 1e9) / d->cam.zoom;
    d->cam.y -= within(dy, 1e9) / d->cam.zoom;
    settle(d);
}

void ie_view_resize(ie_doc *d, double w, double h) {
    if (d->stroke) return;               /* the brush relies on the view staying put */
    const double dx = w - d->cam.w, dy = h - d->cam.h;
    if (dx == 0.0 && dy == 0.0) return;
    d->cam.w = w; d->cam.h = h;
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
        if (ie_doc_view_level(d) == before) return;      /* no memory */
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

typedef struct extent { int32_t node; double x0, y0, x1, y1; } extent;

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
    e->node = n;                         /* keep the numbers small */
    e->x0 = b[0] - tx * T; e->y0 = b[1] - ty * T;
    e->x1 = b[2] - tx * T; e->y1 = b[3] - ty * T;
    return true;
}

static void mark_visit(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    mark((ie_space *)user, (int32_t)k.tx);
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
        const extent f = { c, e.x0 * 2 - 2, e.y0 * 2 - 2, e.x1 * 2 + 2, e.y1 * 2 + 2 };   /* faint rims */
        e = f;
    }
    free(px);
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

static void on_paper(const uint8_t paper[4], uint8_t *px) {
    if (!paper[3] || px[3] == 255) return;
    float a[4], b[4];
    ie_rgba8_to_f32(a, paper, 1);
    ie_rgba8_to_f32(b, px, 1);
    ie_composite_span(a, b, 1, IE_BLEND_NORMAL, 1.0f);
    ie_f32_to_rgba8(px, a, 1);
}

bool space_pick(ie_doc *d, int x, int y, uint8_t rgba[4]) {
    const int32_t n = space_step(d->space, d->cam.node, ie_floordiv(x, T), ie_floordiv(y, T));
    uint8_t *px = (uint8_t *)malloc(T * T * 4);
    if (n < 0 || !px) { free(px); return false; }
    memset(rgba, 0, 4);
    if (ie_node_render(d, n, px)) memcpy(rgba, px + (size_t)(ie_floormod(y, T) * T + ie_floormod(x, T)) * 4, 4);
    free(px);
    on_paper(d->paper, rgba);
    return true;
}

/* Copy tiles into a w x h rectangle at (x, y); s = NULL reads all layers. */
static bool read_rect(ie_doc *d, const ie_tile_store *s, int64_t x, int64_t y, int w, int h, uint8_t *rgba) {
    uint8_t *px = (uint8_t *)malloc(T * T * 4);
    if (!px) return false;
    memset(rgba, 0, (size_t)w * (size_t)h * 4);
    bool ok = true;
    for (int64_t ty = ie_floordiv(y, T); ok && ty * T < y + h; ty++) {
        for (int64_t tx = ie_floordiv(x, T); ok && tx * T < x + w; tx++) {
            const int32_t n = space_step(d->space, d->cam.node, tx, ty);
            if (n < 0) { ok = false; break; }
            if (s) {
                const source src = find_source(d->space, s, n);
                if (!src.px) continue;
                source_tile(&src, px);
            } else if (!ie_node_render(d, n, px)) continue;
            const int64_t ax = tx * T > x ? tx * T : x, ay = ty * T > y ? ty * T : y;
            const int64_t bx = tx * T + T < x + w ? tx * T + T : x + w, by = ty * T + T < y + h ? ty * T + T : y + h;
            for (int64_t r = ay; r < by; r++)
                memcpy(rgba + ((size_t)(r - y) * (size_t)w + (size_t)(ax - x)) * 4,
                       px + ((size_t)(r - ty * T) * T + (size_t)(ax - tx * T)) * 4, (size_t)(bx - ax) * 4);
        }
    }
    free(px);
    return ok;
}

bool space_read(ie_doc *d, const ie_tile_store *s, int64_t x, int64_t y, int w, int h, uint8_t *rgba) {
    return read_rect(d, s, x, y, w, h, rgba);
}

ie_doc *ie_doc_view_snapshot(ie_doc *d) {
    const ie_view *v = &d->cam;
    const double fw = ceil(v->w / v->zoom), fh = ceil(v->h / v->zoom);
    if (d->stroke || !(fw >= 1 && fh >= 1 && fw <= IE_DOC_MAX_SIDE && fh <= IE_DOC_MAX_SIDE)) return NULL;
    const int w = (int)fw, h = (int)fh;
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *px = (uint8_t *)malloc(n * 4);
    ie_doc *out = NULL;
    if (px && read_rect(d, NULL, (int64_t)floor(v->x), (int64_t)floor(v->y), w, h, px)) {
        for (size_t i = 0; i < n; i++) on_paper(d->paper, px + i * 4);
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        memcpy(p.name, "Background", 11);
        p.opacity = 1.0f; p.visible = true;
        out = ie_doc_new(w, h);
        if (out && !ie_doc_load_layer(out, &p, 0, 0, w, h, px)) { ie_doc_free(out); out = NULL; }
        if (out) out->local_only = out->saved_local_only = d->local_only;
    }
    free(px);
    return out;
}

/* ---- painting ---- */

typedef struct touched {
    int32_t  node;
    ie_tile *cover;              /* A16; NULL for finer tiles, which use their ancestor's */
    ie_tile *base;               /* before the stroke, NULL = clear */
    bool     used;               /* recorded in the history */
    int      x0, y0, x1, y1;     /* dirty coverage; x0 >= x1 = clean */
} touched;

typedef struct below { int32_t node; int k, x, y; } below;

struct space_paint {
    ie_doc        *d;
    ie_tile_store *store;
    touched       *v;
    size_t         n, cap;
    below         *stack;
    size_t         stack_cap;
    dirty_list     changed;
};

space_paint *space_paint_new(ie_doc *d, ie_tile_store *s) {
    space_paint *p = (space_paint *)calloc(1, sizeof *p);
    if (p) { p->d = d; p->store = s; }
    return p;
}

void space_paint_free(space_paint *p) {
    if (!p) return;
    for (size_t i = 0; i < p->n; i++) {
        p->d->space->v[p->v[i].node].slot = 0;
        ie_tile_unref(p->v[i].cover);
        ie_tile_unref(p->v[i].base);
    }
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
        p->v = v; p->cap = cap;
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
    if (t->x0 >= t->x1) { t->x0 = x0; t->y0 = y0; t->x1 = x1; t->y1 = y1; }
    else {
        if (x0 < t->x0) t->x0 = x0;
        if (y0 < t->y0) t->y0 = y0;
        if (x1 > t->x1) t->x1 = x1;
        if (y1 > t->y1) t->y1 = y1;
    }
    return (uint16_t *)(uintptr_t)ie_tile_data(t->cover);
}

/* Pixels to write, with the state from before the stroke kept in t->base.
 * NULL when there is nothing to do here. */
static uint8_t *open_tile(space_paint *p, touched *t, bool erase) {
    ie_space *sp = p->d->space;
    const ie_tile_key key = space_key(sp, t->node);
    if (t->used) return (uint8_t *)ie_tile_store_write(p->store, key);
    const ie_tile *cur = ie_tile_store_get(p->store, key);
    if (!cur && erase && !find_source(sp, p->store, t->node).px) return NULL;
    ie_tile *base = ie_tile_ref((ie_tile *)(uintptr_t)cur);
    uint8_t *out = write_node(p->d, p->d->undo, p->store, t->node);
    if (!out) { ie_tile_unref(base); return NULL; }
    /* A new tile starts as the enlarged coarser one, which is the base. */
    if (!base) base = ie_tile_clone(ie_tile_store_get(p->store, key));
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
        p->stack = s; p->stack_cap = cap;
    }
    p->stack[(*n)++] = b;
    return true;
}

/* Part of [a, b) coverage pixels that falls in a tile 2^k times finer whose
 * corner is at coverage pixel c, in the tile's own pixels. */
static bool clip(int a, int b, int c, int k, int *o0, int *o1) {
    if (k >= 8) { *o0 = 0; *o1 = T; return c >= a && c < b; }
    const int lo = (a - c) * (1 << k), hi = (b - c) * (1 << k);
    *o0 = lo > 0 ? lo : 0;
    *o1 = hi < T ? hi : T;
    return *o0 < *o1;
}

void space_paint_resolve(space_paint *p, const ie_brush *b) {
    ie_space *sp = p->d->space;
    p->changed.n = 0;
    const size_t count = p->n;           /* finer tiles are appended while we go */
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
        uint8_t *out = open_tile(p, t, b->erase);
        if (out) {
            paint_blend(b, out, (const uint8_t *)ie_tile_data(t->base), cov, 0, 0, 0, r.x0, r.y0, r.x1, r.y1);
            space_touch(sp, t->node);
            (void)dirty_add(&p->changed, r);
        }
        if (!sp->v[r.node].below) continue;
        /* Finer tiles under this one get the same paint, enlarged. */
        size_t n = 0;
        const below top = { r.node, 0, 0, 0 };
        (void)push_below(p, &n, top);
        while (n) {
            const below e = p->stack[--n];
            int x0, y0, x1, y1;
            if (!clip(r.x0, r.x1, e.x, e.k, &x0, &x1) || !clip(r.y0, r.y1, e.y, e.k, &y0, &y1)) continue;
            if (e.k > 0 && sp->v[e.node].here && ie_tile_store_get(p->store, space_key(sp, e.node))) {
                touched *f = touch(p, e.node);
                uint8_t *o = f ? open_tile(p, f, b->erase) : NULL;
                if (o) {
                    paint_blend(b, o, (const uint8_t *)ie_tile_data(f->base), cov, e.k, e.x, e.y, x0, y0, x1, y1);
                    space_touch(sp, e.node);
                }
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
    (void)propagate(p->d, p->d->undo, p->store, &p->changed);
}
