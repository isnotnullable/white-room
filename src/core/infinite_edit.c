/* SPDX-License-Identifier: MIT */
/* Selections, masks and transforms on the infinite canvas.
 *
 * A store's detail differs from place to place: what was painted zoomed in has
 * fine tiles, the rest only coarse ones. The operations here keep that. Two
 * stores are combined at every node where either has a tile. A transform
 * walks down the target only as far as the source under it has detail, plus a
 * few levels when that makes the copy exact.
 * Written from first principles. */
#include "infinite.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T IE_TILE_SIZE

static int bpp_of(const layer_px *p) { return (int)ie_format_bpp(ie_tile_store_format(p->store)); }

/* ---- the frame ---- */

void ie_doc_hold(ie_doc *d, int32_t node) {
    if (d->space) d->held = node >= 0 && node < d->space->n ? node + 1 : 0;
}
int32_t ie_doc_frame(const ie_doc *d) { return d->space ? doc_frame(d) : -1; }
int32_t ie_doc_text_node(const ie_doc *d, int i) {
    return d->space && i >= 0 && i < d->list.count && d->list.items[i].text ? d->list.items[i].text->node : -1;
}

/* The corner of a node and the size of its pixels, in the pixels of an ancestor. */
typedef struct place {
    int32_t n;
    double s, x, y;
} place;

static bool climb(const ie_space *sp, place *p) {
    const ie_node *e = &sp->v[p->n];
    if (e->parent < 0) return false;
    p->x = (p->x + (e->q & 1) * T) * 0.5;
    p->y = (p->y + (e->q >> 1) * T) * 0.5;
    p->s *= 0.5;
    p->n = e->parent;
    return true;
}

bool ie_view_from(const ie_doc *d, int32_t node, double *scale, double *x, double *y) {
    *scale = 1;
    *x = *y = 0;
    if (!d->space || node < 0 || node >= d->space->n) return !d->space;
    const ie_space *sp = d->space;
    place a = { node, 1, 0, 0 }, f = { doc_frame(d), 1, 0, 0 };
    while (a.n != f.n) {
        place *deeper = sp->v[a.n].level > sp->v[f.n].level ? &a : &f;
        const bool level = sp->v[a.n].level == sp->v[f.n].level;
        if (!climb(sp, deeper) || (level && !climb(sp, &a))) return false;
    }
    if (!(f.s > 1e-200 && a.s > 1e-200)) return false;
    *scale = a.s / f.s;
    *x = (a.x - f.x) / f.s;
    *y = (a.y - f.y) / f.s;
    return *scale > 1e-100 && *scale < 1e100 && fabs(*x) < 1e15 && fabs(*y) < 1e15;
}

bool space_view_rect(const ie_doc *d, int *x, int *y, int *w, int *h) {
    const ie_view *v = &d->cam;
    const double x1 = ceil(v->x + v->w / v->zoom), y1 = ceil(v->y + v->h / v->zoom);
    *x = (int)floor(v->x);
    *y = (int)floor(v->y);
    if (!(x1 - *x >= 1 && y1 - *y >= 1 && x1 - *x <= IE_DOC_MAX_SIDE && y1 - *y <= IE_DOC_MAX_SIDE)) return false;
    *w = (int)x1 - *x;
    *h = (int)y1 - *y;
    return true;
}

bool ie_doc_read_selection(ie_doc *d, int64_t x, int64_t y, int w, int h, uint8_t *out) {
    return d->space && d->sel && space_read(d, d->sel, d->cam.node, x, y, w, h, IE_FMT_A8, out);
}

/* ---- which nodes a store uses ---- */

enum { HERE = 1, BELOW = 2 };
typedef struct marks {
    const ie_space *sp;
    uint8_t *v;
    int32_t n, top;
    size_t count;
} marks;

static int mark_of(const marks *m, int32_t n) { return n >= 0 && n < m->n ? m->v[n] : 0; }

static void marks_visit(ie_tile_key k, const ie_tile *t, void *user) {
    marks *m = (marks *)user;
    int32_t n = (int32_t)k.tx;
    (void)t;
    m->v[n] |= HERE;
    m->count++;
    for (n = m->sp->v[n].parent; n >= 0 && !(m->v[n] & BELOW); n = m->sp->v[n].parent) m->v[n] |= BELOW;
}

/* `top` is the lowest node with everything at or below it, -1 when empty. */
static bool marks_make(marks *m, const ie_doc *d, const layer_px *p) {
    m->sp = d->space;
    m->n = d->space->n;
    m->count = 0;
    m->top = -1;
    m->v = (uint8_t *)calloc((size_t)m->n, 1);
    if (!m->v) return false;
    ie_tile_store_foreach(p->store, marks_visit, m);
    if (!m->count) return true;
    m->top = d->space->root;
    while (!(m->v[m->top] & HERE)) {
        int32_t only = -1;
        for (int q = 0; q < 4; q++) {
            const int32_t c = d->space->v[m->top].child[q];
            if (!mark_of(m, c)) continue;
            if (only >= 0) return true;
            only = c;
        }
        m->top = only;
    }
    return true;
}

/* ---- where the pixels are ---- */

typedef struct spot {
    int32_t n;
    double x, y, s;
} spot; /* a node's corner and pixel size in the frame */
typedef struct spots {
    spot *v;
    size_t n, cap;
} spots;

static bool spot_push(spots *l, spot s) {
    if (l->n == l->cap) {
        const size_t cap = l->cap ? l->cap * 2 : 64;
        spot *v = (spot *)realloc(l->v, cap * sizeof *v);
        if (!v) return false;
        l->v = v;
        l->cap = cap;
    }
    l->v[l->n++] = s;
    return true;
}

static spot spot_child(const spot *s, int32_t n, int q) {
    const double half = s->s * (T / 2);
    return (spot){ n, s->x + (q & 1) * half, s->y + (q >> 1) * half, s->s * 0.5 };
}

/* Add the filled pixels of a quarter of what the node shows. */
static void quarter_bounds(const uint8_t *px, int bpp, uint8_t outside, int q, const spot *s, space_rect *r) {
    int x0 = T, y0 = T, x1 = -1, y1 = -1;
    const int ox = (q & 1) * T / 2, oy = (q >> 1) * T / 2;
    for (int y = oy; y < oy + T / 2; y++) {
        const uint8_t *row = px + (size_t)y * T * (size_t)bpp;
        for (int x = ox; x < ox + T / 2; x++) {
            if (bpp == 1 ? row[x] == outside : !px_filled(row + x * bpp, (size_t)bpp)) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            y1 = y;
        }
    }
    if (x1 < 0) return;
    r->x0 = fmin(r->x0, s->x + x0 * s->s);
    r->x1 = fmax(r->x1, s->x + (x1 + 1) * s->s);
    r->y0 = fmin(r->y0, s->y + y0 * s->s);
    r->y1 = fmax(r->y1, s->y + (y1 + 1) * s->s);
}

static bool bounds_with(ie_doc *d, const layer_px *p, const marks *m, space_rect *r) {
    spot at = { m->top, 0, 0, 1 };
    *r = (space_rect){ DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
    if (m->top < 0 || !ie_view_from(d, m->top, &at.s, &at.x, &at.y)) return false;
    spots st = { NULL, 0, 0 };
    uint8_t *buf = (uint8_t *)malloc(IE_TILE_PIXELS * PX_MOST);
    bool ok = buf && spot_push(&st, at);
    while (ok && st.n) {
        const spot s = st.v[--st.n];
        const uint8_t *px = NULL;
        for (int q = 0; ok && q < 4; q++) {
            const int32_t c = d->space->v[s.n].child[q];
            if (mark_of(m, c)) {
                ok = spot_push(&st, spot_child(&s, c, q));
                continue;
            }
            if (!px && !(px = space_tile(d, p, s.n, buf))) continue;
            quarter_bounds(px, bpp_of(p), p->outside, q, &s, r);
        }
    }
    free(buf);
    free(st.v);
    return ok && r->x0 < r->x1;
}

bool space_bounds(ie_doc *d, const layer_px *p, space_rect *r) {
    marks m;
    const bool ok = !p->outside && marks_make(&m, d, p) && bounds_with(d, p, &m, r);
    if (!p->outside) free(m.v);
    return ok;
}

/* ---- combining stores ---- */

/* Works on whole tiles; a and b are what the inputs show, never NULL.
 * bpp is the size of a's pixels. */
typedef void (*zip_fn)(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *out);

typedef struct node_list {
    const ie_space *sp;
    uint8_t *seen;
    int32_t *v;
    size_t n;
} node_list;
static void list_visit(ie_tile_key k, const ie_tile *t, void *user) {
    node_list *l = (node_list *)user;
    (void)t;
    if (!l->seen[k.tx]) {
        l->seen[k.tx] = 1;
        l->v[l->n++] = (int32_t)k.tx;
    }
}

/* Finest first. Levels are few, so count them. */
static bool by_level(const ie_space *sp, int32_t *v, size_t n) {
    if (n < 2) return true;
    int32_t lo = sp->v[v[0]].level, hi = lo;
    for (size_t i = 1; i < n; i++) {
        const int32_t l = sp->v[v[i]].level;
        if (l < lo) lo = l;
        if (l > hi) hi = l;
    }
    const size_t levels = (size_t)((int64_t)hi - lo) + 1;
    size_t *at = (size_t *)calloc(levels + 1, sizeof *at);
    int32_t *t = (int32_t *)malloc(n * sizeof *t);
    if (at && t) {
        for (size_t i = 0; i < n; i++) at[(size_t)((int64_t)hi - sp->v[v[i]].level) + 1]++;
        for (size_t i = 1; i <= levels; i++) at[i] += at[i - 1];
        for (size_t i = 0; i < n; i++) t[at[(size_t)((int64_t)hi - sp->v[v[i]].level)]++] = v[i];
        memcpy(v, t, n * sizeof *v);
    }
    const bool ok = at && t;
    free(at);
    free(t);
    return ok;
}

static bool uniform(const uint8_t *p, size_t bytes, uint8_t v) { return p[0] == v && memcmp(p, p + 1, bytes - 1) == 0; }

static void halve_into(const uint8_t *c, int bpp, int q, uint8_t *out) {
    const int ox = (q & 1) * T / 2, oy = (q >> 1) * T / 2;
    for (int y = 0; y < T / 2; y++)
        for (int x = 0; x < T / 2; x++) {
            const uint8_t *r = c + ((size_t)y * 2 * T + (size_t)x * 2) * (size_t)bpp;
            uint8_t *o = out + ((size_t)(oy + y) * T + (size_t)(ox + x)) * (size_t)bpp;
            px_mean((size_t)bpp, o, r, T * (size_t)bpp);
        }
}

static bool put_tile(ie_doc *d, layer_px *out, int32_t n, ie_tile *t) { /* takes over t */
    const ie_tile_key k = space_key(d->space, n);
    ie_tile_unref(ie_tile_store_swap(out->store, k, t));
    space_mark(d->space, n);
    return ie_tile_store_get(out->store, k) != NULL;
}

/* A new store with fn(a, b) everywhere. b may be NULL. With `only_a`, places
 * where a has nothing give nothing. Tiles that come out like a's are shared. */
static layer_px *zip(ie_doc *d, const layer_px *a, const layer_px *b, bool only_a, ie_format fmt, uint8_t outside,
                     zip_fn fn) {
    layer_px *out = doc_px_new(fmt);
    if (!out) return NULL;
    out->outside = outside;
    const int ba = bpp_of(a), bo = bpp_of(out);
    const size_t size = IE_TILE_PIXELS * (size_t)bo, sa = IE_TILE_PIXELS * (size_t)ba,
                 sb = b ? IE_TILE_PIXELS * (size_t)bpp_of(b) : 1;
    const size_t most = ie_tile_store_count(a->store) + (b ? ie_tile_store_count(b->store) : 0);
    node_list l = { d->space, (uint8_t *)calloc((size_t)d->space->n, 1),
                    (int32_t *)malloc((most + 1) * sizeof(int32_t)), 0 };
    /* What there is where nothing was stored. */
    uint8_t *na = (uint8_t *)malloc(sa), *nb = (uint8_t *)malloc(sb), *ta = (uint8_t *)malloc(sa),
            *tb = (uint8_t *)malloc(sb);
    bool ok = l.seen && l.v && na && nb && ta && tb;
    if (ok) {
        memset(na, a->outside, sa);
        memset(nb, b ? b->outside : 0, sb);
        ie_tile_store_foreach(a->store, list_visit, &l);
        if (b) ie_tile_store_foreach(b->store, list_visit, &l);
        ok = by_level(d->space, l.v, l.n);
    }
    for (size_t i = 0; ok && i < l.n; i++) {
        const int32_t n = l.v[i];
        const uint8_t *pa = space_tile(d, a, n, ta), *pb = b ? space_tile(d, b, n, tb) : NULL;
        if (only_a && !pa) continue;
        ie_tile *t = ie_tile_new(fmt);
        if (!t) {
            ok = false;
            break;
        }
        uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(t);
        fn(pa ? pa : na, pb ? pb : nb, (size_t)ba, o);
        /* Coarser tiles are the average of the finer ones. */
        for (int q = 0; q < 4; q++) {
            const int32_t c = d->space->v[n].child[q];
            const ie_tile *ct = c >= 0 ? ie_tile_store_get(out->store, space_key(d->space, c)) : NULL;
            if (ct) halve_into((const uint8_t *)ie_tile_data(ct), bo, q, o);
        }
        const ie_tile *same = ba == bo ? ie_tile_store_get(a->store, space_key(d->space, n)) : NULL;
        if (same && memcmp(ie_tile_data(same), o, size) == 0) {
            ie_tile_unref(t);
            t = ie_tile_ref((ie_tile *)(uintptr_t)same);
        }
        ok = put_tile(d, out, n, t);
    }
    /* Coarsest first: an empty tile is only needed to cover up something. */
    for (size_t i = l.n; ok && i-- > 0;) {
        const ie_tile_key k = space_key(d->space, l.v[i]);
        const ie_tile *t = ie_tile_store_get(out->store, k);
        if (!t || !uniform((const uint8_t *)ie_tile_data(t), size, outside)) continue;
        const int32_t up = d->space->v[l.v[i]].parent;
        const uint8_t *above = up < 0 ? NULL : space_tile(d, out, up, ta);
        bool need = false;
        if (above) {
            const int q = d->space->v[l.v[i]].q;
            const spot s = { up, 0, 0, 1 };
            space_rect r = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
            quarter_bounds(above, bo, outside, q, &s, &r);
            need = r.x0 < r.x1;
        }
        if (!need) ie_tile_unref(ie_tile_store_swap(out->store, k, NULL));
    }
    free(l.seen);
    free(l.v);
    free(na);
    free(nb);
    free(ta);
    free(tb);
    if (ok) return out;
    doc_px_unref(out);
    return NULL;
}

static void fn_inverse(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    (void)b;
    (void)bpp;
    for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = (uint8_t)(255 - a[i]);
}
static void fn_alpha(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    (void)b;
    if (bpp == 16)
        for (int i = 0; i < IE_TILE_PIXELS; i++)
            o[i] = (uint8_t)(fminf(px_alpha_f32(a + (size_t)i * 16), 1.0f) * 255.0f + 0.5f);
    else if (bpp == 8)
        for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = ie_to8(((const uint16_t *)(const void *)a)[i * 4 + 3]);
    else
        for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = a[i * 4 + 3];
}
static void weigh(const uint8_t *a, const uint8_t *b, uint8_t flip, size_t bpp, uint8_t *o) {
    for (size_t i = 0; i < IE_TILE_PIXELS; i++) (void)px_scaled(bpp, o + i * bpp, a + i * bpp, (unsigned)(b[i] ^ flip));
}
static void fn_in(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) { weigh(a, b, 0, bpp, o); }
static void fn_rest(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) { weigh(a, b, 255, bpp, o); }
static void fn_over(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    memcpy(o, a, IE_TILE_PIXELS * bpp);
    px_over(px_format(bpp), o, b, IE_TILE_PIXELS);
}
static void fn_max(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    (void)bpp;
    for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = a[i] > b[i] ? a[i] : b[i];
}
static void fn_min(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    (void)bpp;
    for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = a[i] < b[i] ? a[i] : b[i];
}
static void fn_minus(const uint8_t *a, const uint8_t *b, size_t bpp, uint8_t *o) {
    (void)bpp;
    for (int i = 0; i < IE_TILE_PIXELS; i++) o[i] = (uint8_t)((a[i] * (255 - b[i]) + 127) / 255);
}

layer_px *space_inverse(ie_doc *d, const layer_px *a) {
    return zip(d, a, NULL, false, IE_FMT_A8, (uint8_t)(255 - a->outside), fn_inverse);
}
layer_px *space_alpha(ie_doc *d, const layer_px *px) { return zip(d, px, NULL, false, IE_FMT_A8, 0, fn_alpha); }
layer_px *space_selected(ie_doc *d, const layer_px *px, const layer_px *sel, bool rest) {
    return zip(d, px, sel, true, ie_tile_store_format(px->store), 0, rest ? fn_rest : fn_in);
}
layer_px *space_over(ie_doc *d, const layer_px *below, const layer_px *above) {
    return zip(d, below, above, false, ie_tile_store_format(below->store), 0, fn_over);
}
layer_px *space_join(ie_doc *d, const layer_px *a, const layer_px *b, ie_sel_op op) {
    const uint8_t x = a->outside, y = b->outside;
    if (op == IE_SEL_ADD) return zip(d, a, b, false, IE_FMT_A8, x > y ? x : y, fn_max);
    if (op == IE_SEL_INTERSECT) return zip(d, a, b, false, IE_FMT_A8, x < y ? x : y, fn_min);
    return zip(d, a, b, false, IE_FMT_A8, y ? 0 : x, fn_minus);
}
layer_px *space_hide(ie_doc *d, const layer_px *mask, const layer_px *sel) {
    if (sel) return space_join(d, mask, sel, IE_SEL_ADD);
    layer_px *all = doc_px_new(IE_FMT_A8);
    if (all) all->outside = 255;
    return all;
}

int ie_doc_text_at(ie_doc *d, double x, double y, double pad) {
    if (!d->space || !(fabs(x) < 1e8 && fabs(y) < 1e8)) return -1;
    const int r = pad < 1 ? 1 : pad > 256 ? 256 : (int)pad, w = 2 * r + 1;
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)w * 4);
    int hit = -1;
    for (int i = d->list.count - 1; px && hit < 0 && i >= 0; i--) {
        const layer_item *it = &d->list.items[i];
        if (!it->text || !it->props.visible) continue;
        if (!space_read(d, it->px, doc_frame(d), (int64_t)floor(x) - r, (int64_t)floor(y) - r, w, w, IE_FMT_RGBA8, px))
            break;
        for (size_t k = 0; k < (size_t)w * (size_t)w; k++)
            if (px[k * 4 + 3]) {
                hit = i;
                break;
            }
    }
    free(px);
    return hit;
}

/* ---- transforming ---- */

enum { MAX_TILES = 6000, SHARP_TILES = 1200, MAX_EXTRA = 3 };

typedef struct warp {
    ie_doc *d;
    const layer_px *src;
    marks m;
    spot top;       /* of the source */
    space_rect box; /* its filled pixels */
    double to[6], from[6];
    ie_filter filter;
    int bpp;
    int32_t level;    /* of the frame */
    double low, high; /* log2 of the smallest and largest scale */
    bool straight;    /* flips, quarter turns and scaling by a power of two */
    int extra;        /* levels to add when that makes the copy exact */
    layer_px *out;    /* NULL while counting */
    int32_t *made;
    size_t n, cap;
    spots st;
} warp;

static void map_point(const double m[6], double x, double y, double *ox, double *oy) {
    *ox = m[0] * x + m[1] * y + m[2];
    *oy = m[3] * x + m[4] * y + m[5];
}

static space_rect map_rect(const double m[6], double x0, double y0, double x1, double y1) {
    space_rect r = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
    for (int i = 0; i < 4; i++) {
        double x, y;
        map_point(m, i & 1 ? x1 : x0, i & 2 ? y1 : y0, &x, &y);
        r.x0 = fmin(r.x0, x);
        r.y0 = fmin(r.y0, y);
        r.x1 = fmax(r.x1, x);
        r.y1 = fmax(r.y1, y);
    }
    return r;
}

static bool meet(const space_rect *a, const space_rect *b) {
    return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}

/* The finest level with a source tile in the area, relative to the frame. */
static int32_t finest(warp *w, const space_rect *r, bool *ok) {
    const ie_space *sp = w->d->space;
    int32_t best = sp->v[w->m.top].level - w->level;
    const size_t base = w->st.n;
    *ok = spot_push(&w->st, w->top);
    while (*ok && w->st.n > base) {
        const spot s = w->st.v[--w->st.n];
        if ((mark_of(&w->m, s.n) & HERE) && sp->v[s.n].level - w->level > best) best = sp->v[s.n].level - w->level;
        for (int q = 0; *ok && q < 4; q++) {
            const int32_t c = sp->v[s.n].child[q];
            if (!mark_of(&w->m, c)) continue;
            const spot k = spot_child(&s, c, q);
            const space_rect b = { k.x, k.y, k.x + T * k.s, k.y + T * k.s };
            if (meet(&b, r)) *ok = spot_push(&w->st, k);
        }
    }
    w->st.n = base;
    return best;
}

/* The node of the frame's own branch at a level relative to it, for coarser ones. */
static spot frame_at(ie_doc *d, int32_t j) {
    spot s = { doc_frame(d), 0, 0, 1 };
    for (; j < 0 && s.n >= 0; j++) {
        const int32_t up = space_parent(d->space, s.n);
        if (up < 0) {
            s.n = -1;
            break;
        }
        const int q = d->space->v[s.n].q;
        s.x -= (q & 1) * T * s.s;
        s.y -= (q >> 1) * T * s.s;
        s.s *= 2;
        s.n = up;
    }
    return s;
}

/* The node that holds a point, at a level relative to the frame. */
static bool node_at(ie_doc *d, int32_t j, double x, double y, spot *out) {
    spot s = frame_at(d, j);
    if (s.n < 0) return false;
    const double tx = floor((x - s.x) / (T * s.s)), ty = floor((y - s.y) / (T * s.s));
    if (!(fabs(tx) < 1e15 && fabs(ty) < 1e15)) return false;
    s.n = space_step(d->space, s.n, (int64_t)tx, (int64_t)ty);
    s.x += tx * T * s.s;
    s.y += ty * T * s.s;
    for (; j > 0 && s.n >= 0; j--) {
        const double half = s.s * (T / 2);
        const int q = (x >= s.x + half) + 2 * (y >= s.y + half);
        const int32_t c = space_child(d->space, s.n, q);
        s = spot_child(&s, c, q);
    }
    *out = s;
    return s.n >= 0;
}

/* Do whole pixels of the source land on whole pixels at this level? */
static bool lands_whole(warp *w, int32_t j) {
    if (!w->straight) return false;
    const spot a = frame_at(w->d, j), b = frame_at(w->d, j + (int32_t)lrint(w->low));
    if (a.n < 0 || b.n < 0) return false;
    double x, y;
    map_point(w->to, b.x, b.y, &x, &y);
    x = (x - a.x) / ldexp(1.0, -j);
    y = (y - a.y) / ldexp(1.0, -j);
    return fabs(x - rint(x)) < 1e-6 && fabs(y - rint(y)) < 1e-6;
}

static float cubic(float x) { /* Catmull-Rom */
    x = fabsf(x);
    if (x < 1) return (1.5f * x - 2.5f) * x * x + 1;
    if (x < 2) return ((-0.5f * x + 2.5f) * x - 4) * x + 2;
    return 0;
}

/* One tile of the result. *empty when there is nothing in it. */
static ie_tile *warp_tile(warp *w, const spot *at, int32_t j, int32_t finest_here, const space_rect *area,
                          bool *empty) {
    *empty = true;
    const ie_format fmt = ie_tile_store_format(w->src->store);
    ie_tile *tile = ie_tile_new(fmt);
    if (!tile) return NULL;
    uint8_t *out = (uint8_t *)(uintptr_t)ie_tile_data(tile);
    const bool exact = lands_whole(w, j), point = exact || w->filter == IE_FILTER_NEAREST;
    int32_t js = exact ? j + (int32_t)lrint(w->low) : j + (int32_t)ceil(w->high - 1e-9);
    if (!exact && js > finest_here) js = finest_here;
    spot o;
    const double px = ldexp(1.0, -js), margin = 3 * px;
    if (!node_at(w->d, js, area->x0 - margin, area->y0 - margin, &o)) {
        ie_tile_unref(tile);
        return NULL;
    }
    const double fx0 = floor((area->x0 - margin - o.x) / px), fy0 = floor((area->y0 - margin - o.y) / px);
    const double fw = ceil((area->x1 + margin - o.x) / px) - fx0, fh = ceil((area->y1 + margin - o.y) / px) - fy0;
    if (!(fw * fh <= 64.0 * 1024 * 1024)) {
        ie_tile_unref(tile);
        return NULL;
    }
    const int W = (int)fw, H = (int)fh, b = w->bpp == 1 ? 1 : 4; /* values per pixel */
    const size_t bytes = (size_t)w->bpp;
    const size_t n = (size_t)W * (size_t)H;
    uint8_t *in = (uint8_t *)malloc(n * bytes);
    float *f = point ? NULL : (float *)malloc(n * (size_t)b * sizeof *f);
    if (!in || (!point && !f) || !space_read(w->d, w->src, o.n, (int64_t)fx0, (int64_t)fy0, W, H, fmt, in)) {
        free(in);
        free(f);
        ie_tile_unref(tile);
        return NULL;
    }
    if (f && b == 4) ie_channel_load(IE_CH_COLOUR, fmt, f, in, n);
    if (f && b == 1)
        for (size_t i = 0; i < n; i++) f[i] = in[i];
    /* Source position, in pixels of in[], of a target pixel's corner, and the step per pixel. */
    double u0, v0;
    map_point(w->from, at->x, at->y, &u0, &v0);
    u0 = (u0 - o.x) / px - fx0;
    v0 = (v0 - o.y) / px - fy0;
    const double k = at->s / px, ux = w->from[0] * k, uy = w->from[1] * k, vx = w->from[3] * k, vy = w->from[4] * k;
    int sx = 1, sy = 1; /* samples per pixel when it shrinks */
    if (!point) {
        const double lx = ceil(hypot(ux, vx) - 1e-6), ly = ceil(hypot(uy, vy) - 1e-6);
        sx = lx > 8 ? 8 : lx > 1 ? (int)lx : 1;
        sy = ly > 8 ? 8 : ly > 1 ? (int)ly : 1;
    }
    float acc[T * 4];
    for (int y = 0; y < T; y++) {
        memset(acc, 0, sizeof acc);
        for (int x = 0; x < T; x++) {
            for (int s = 0; s < sx * sy; s++) {
                const double dx = x + (s % sx + 0.5) / sx, dy = y + (s / sx + 0.5) / sy;
                const double u = u0 + ux * dx + uy * dy, v = v0 + vx * dx + vy * dy;
                if (point) {
                    const int iu = (int)floor(u), iv = (int)floor(v);
                    uint8_t *q = out + ((size_t)y * T + (size_t)x) * bytes;
                    if (iu >= 0 && iv >= 0 && iu < W && iv < H)
                        memcpy(q, in + ((size_t)iv * (size_t)W + (size_t)iu) * bytes, bytes);
                    else
                        memset(q, w->src->outside, bytes);
                    continue;
                }
                const int iu = (int)floor(u - 0.5) - 1, iv = (int)floor(v - 0.5) - 1;
                if (iu < 0 || iv < 0 || iu + 4 > W || iv + 4 > H) { /* beyond the margin: outside */
                    if (b == 1) acc[x] += w->src->outside;
                    continue;
                }
                float cx[4], cy[4], sum[4] = { 0, 0, 0, 0 };
                for (int i = 0; i < 4; i++) {
                    cx[i] = cubic((float)(u - 0.5 - iu - i));
                    cy[i] = cubic((float)(v - 0.5 - iv - i));
                }
                for (int r = 0; r < 4; r++) {
                    const float *row = f + ((size_t)(iv + r) * (size_t)W + (size_t)iu) * (size_t)b;
                    for (int i = 0; i < 4; i++)
                        for (int c = 0; c < b; c++) sum[c] += row[i * b + c] * cx[i] * cy[r];
                }
                for (int c = 0; c < b; c++) acc[x * b + c] += sum[c];
            }
        }
        if (point) continue;
        const float scale = 1.0f / (float)(sx * sy), most = fmt == IE_FMT_RGBA32F ? 1e9f : 1.0f;
        uint8_t *q = out + (size_t)y * T * bytes;
        if (b == 1) {
            for (int x = 0; x < T; x++) q[x] = (uint8_t)lrintf(fminf(fmaxf(acc[x] * scale, 0), 255));
            continue;
        }
        for (int x = 0; x < T; x++) {
            float *p = acc + x * 4;
            const float a = fminf(fmaxf(p[3] * scale, 0), 1);
            for (int c = 0; c < 3; c++) p[c] = fminf(fmaxf(p[c] * scale, 0), a * most);
            p[3] = a;
        }
        ie_channel_store(IE_CH_COLOUR, fmt, q, acc, T);
    }
    free(in);
    free(f);
    for (size_t i = 0; *empty && i < IE_TILE_PIXELS; i++)
        *empty = b == 1 ? out[i] == w->src->outside : !px_filled(out + i * bytes, bytes);
    return tile;
}

/* Walk the target from coarse to fine and make, or just count, its tiles. */
static bool warp_run(warp *w, bool count_only) {
    const space_rect dst = map_rect(w->to, w->box.x0, w->box.y0, w->box.x1, w->box.y1);
    int32_t j0 = 0;
    while (fmax(dst.x1 - dst.x0, dst.y1 - dst.y0) > ldexp(4.0 * T, -j0) && j0 > -200) j0--;
    spots walk = { NULL, 0, 0 };
    spot first;
    if (!node_at(w->d, j0, dst.x0, dst.y0, &first)) return false;
    const double side = T * first.s, rim = 2 * first.s; /* smooth edges reach a little further */
    bool ok = true;
    for (double y = first.y - side; ok && y < dst.y1 + rim; y += side)
        for (double x = first.x - side; ok && x < dst.x1 + rim; x += side) {
            const int32_t n = space_step(w->d->space, first.n, (int64_t)rint((x - first.x) / side),
                                         (int64_t)rint((y - first.y) / side));
            ok = n >= 0 && spot_push(&walk, (spot){ n, x, y, first.s });
        }
    size_t count = 0;
    while (ok && walk.n) {
        const spot s = walk.v[--walk.n];
        const int32_t j = w->d->space->v[s.n].level - w->level;
        const double pad = 2 * s.s; /* smooth edges reach a little further */
        const space_rect area = map_rect(w->from, s.x - pad, s.y - pad, s.x + T * s.s + pad, s.y + T * s.s + pad);
        if (!meet(&area, &w->box)) continue;
        const int32_t fine = finest(w, &area, &ok);
        if (!ok) break;
        int32_t need = (int32_t)ceil(fine - w->low - 1e-9);
        if (w->straight)
            for (int i = 0; i < w->extra && !lands_whole(w, need); i++) need++;
        if (j < need) {
            for (int q = 0; ok && q < 4; q++) {
                const int32_t c = space_child(w->d->space, s.n, q);
                ok = c >= 0 && spot_push(&walk, spot_child(&s, c, q));
            }
            continue;
        }
        if (++count > (w->extra ? SHARP_TILES : MAX_TILES)) ok = false;
        if (count_only || !ok) continue;
        bool empty;
        ie_tile *t = warp_tile(w, &s, j, fine, &area, &empty);
        if (!t) {
            ok = false;
            break;
        }
        if (empty) {
            ie_tile_unref(t);
            continue;
        }
        if (w->n == w->cap) {
            const size_t cap = w->cap ? w->cap * 2 : 64;
            int32_t *v = (int32_t *)realloc(w->made, cap * sizeof *v);
            if (!v) {
                ie_tile_unref(t);
                ok = false;
                break;
            }
            w->made = v;
            w->cap = cap;
        }
        w->made[w->n++] = s.n;
        ok = put_tile(w->d, w->out, s.n, t);
    }
    free(walk.v);
    return ok;
}

layer_px *space_transform(ie_doc *d, const layer_px *src, const double m[6], ie_filter filter) {
    warp w;
    memset(&w, 0, sizeof w);
    w.d = d;
    w.src = src;
    w.filter = filter;
    w.bpp = bpp_of(src);
    w.level = d->space->v[doc_frame(d)].level;
    if (!(w.out = doc_px_new(ie_tile_store_format(src->store)))) return NULL;
    w.out->outside = src->outside;
    if (ie_tile_store_count(src->store) == 0) return w.out;
    const double det = m[0] * m[4] - m[1] * m[3];
    const double e = (m[0] * m[0] + m[1] * m[1] + m[3] * m[3] + m[4] * m[4]) / 2, g = sqrt(fmax(e * e - det * det, 0));
    bool ok = fabs(det) > 1e-12 && marks_make(&w.m, d, src);
    if (ok) {
        memcpy(w.to, m, sizeof w.to);
        w.from[0] = m[4] / det;
        w.from[1] = -m[1] / det;
        w.from[3] = -m[3] / det;
        w.from[4] = m[0] / det;
        w.from[2] = -(w.from[0] * m[2] + w.from[1] * m[5]);
        w.from[5] = -(w.from[3] * m[2] + w.from[4] * m[5]);
        w.high = 0.5 * log2(e + g);
        w.low = log2(fabs(det)) - w.high;
        const bool along = (fabs(m[1]) < 1e-9 && fabs(m[3]) < 1e-9) || (fabs(m[0]) < 1e-9 && fabs(m[4]) < 1e-9);
        w.straight = along && w.high - w.low < 1e-9 && fabs(w.low - rint(w.low)) < 1e-9;
        w.top.n = w.m.top;
        ok = w.high - w.low < 12 && ie_view_from(d, w.m.top, &w.top.s, &w.top.x, &w.top.y);
        if (ok && !bounds_with(d, src, &w.m, &w.box)) { /* nothing visible in it */
            free(w.m.v);
            return w.out;
        }
    }
    if (ok) {
        for (w.extra = w.straight ? MAX_EXTRA : 0; w.extra > 0 && !warp_run(&w, true); w.extra--) {}
        ok = warp_run(&w, false) && by_level(d->space, w.made, w.n) && space_build_up(d, w.out, w.made, w.n);
    }
    free(w.m.v);
    free(w.made);
    free(w.st.v);
    if (ok) return w.out;
    doc_px_unref(w.out);
    return NULL;
}
