/* SPDX-License-Identifier: MIT */
/* Filters that stay editable: what layers look like with them.
 *
 * Each filter of a layer is a stage with tiles of its own, made from the tiles
 * of the stage before, the first from the layer's. Only tiles that are asked
 * for are made. A stage holds on to the tiles it has read. Whoever writes to a
 * held tile gets a copy (ie_tile_store_write), so comparing pointers shows
 * every change, whatever made it: painting, undo or anything else, and nobody
 * has to report it. Comparing the old pixels with the new ones then tells which
 * part of the stage is out of date, so that a dab of paint only costs what is
 * within the filter's reach of it.
 *
 * All of this belongs to one document and its thread; the rendering of tiles is
 * shared out to other threads. */
#ifndef _WIN32
#  define _POSIX_C_SOURCE 200809L /* clock_gettime; Android before API 29 has no timespec_get */
#endif
#include "ie/ie_platform.h"
#include "effects.h"
#include "infinite.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  include <windows.h>
#else
#  include <time.h>
#endif

#define T IE_TILE_SIZE
/* Tiles are made a block of BLOCK x BLOCK at a time, for the threads' sake. */
#define BLOCK 4
/* A stroke that has to wait this long for filters goes on without them. */
#define STROKE_MS 12.0

typedef struct made_tile {
    tile_part dirty; /* what is out of date; empty when x0 >= x1 */
    bool have;       /* the tile has been made */
} made_tile;

typedef struct stage {
    ie_effect e;
    fx_plan plan;
    fx_source src;
    ie_tile_store *seen, *out; /* what it read, and what it made of that */
    made_tile *state;          /* nx * ny */
} stage;

typedef struct slot {
    struct slot *next;
    const layer_px *key; /* whose pixels; only compared, never followed */
    ie_format fmt;
    ie_channel ch;
    bool wrap;
    doc_rect box; /* where the filters have something to do */
    int64_t tx0, ty0;
    int nx, ny;
    int n;
    stage st[IE_LAYER_FILTERS];
    bool without; /* left out until the stroke ends */
} slot;

struct doc_filtered {
    slot *slots;
    double spent;
};

static double now_ms(void) {
#ifdef _WIN32
    LARGE_INTEGER at, rate;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&at);
    return (double)at.QuadPart * 1000.0 / (double)rate.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
#endif
}

/* ---- the list ---- */

ie_filters ie_filters_clean(const ie_filters *in) {
    ie_filters f;
    memset(&f, 0, sizeof f);
    for (int i = 0; i < in->count && i < IE_LAYER_FILTERS; i++) {
        if (!ie_effect_about((ie_effect_type)in->item[i].effect.type)) continue;
        f.item[f.count].effect = ie_effect_clean(&in->item[i].effect);
        f.item[f.count++].off = in->item[i].off != 0;
    }
    return f;
}

bool ie_filters_any(const ie_filters *f) {
    for (int i = 0; i < f->count && i < IE_LAYER_FILTERS; i++)
        if (!f->item[i].off) return true;
    return false;
}

bool ie_doc_can_filter(const ie_doc *d, int i) {
    if (d->space || i < 0 || i >= d->list.count) return false;
    const ie_layer_kind k = d->list.items[i].kind;
    return k == IE_LAYER_RASTER || k == IE_LAYER_TEXT || k == IE_LAYER_SHAPE;
}

static int64_t reach_of(const ie_effect *e) {
    static const fx_source none;
    const double area[4] = { 0, 0, 1, 1 };
    fx_plan p;
    fx_plan_make(&p, &none, e, area);
    return p.reach;
}

static slot *find(const ie_doc *d, const layer_px *px) {
    slot *s = d->filtered ? d->filtered->slots : NULL;
    while (s && s->key != px) s = s->next;
    return s;
}

int doc_filters_reach(const ie_doc *d, int i) {
    const layer_item *it = &d->list.items[i];
    const slot *s = find(d, it->px);
    if (s && s->without) return 0;
    int64_t all = 0;
    for (int k = 0; k < it->props.filters.count; k++) {
        if (it->props.filters.item[k].off) continue;
        const int64_t r = reach_of(&it->props.filters.item[k].effect);
        if (r < 0) return -1;
        all += r;
    }
    return all > 4 * IE_DOC_MAX_SIDE ? -1 : (int)all;
}

/* ---- slots and stages ---- */

static void stage_free(stage *st) {
    ie_tile_store_free(st->seen);
    ie_tile_store_free(st->out);
    free(st->state);
    free(st->src.tiles);
    memset(st, 0, sizeof *st);
}

static void slot_clear(slot *s, int from) {
    for (int i = from; i < s->n; i++) stage_free(&s->st[i]);
    if (s->n > from) s->n = from;
}

static void slot_free(slot *s) {
    slot_clear(s, 0);
    free(s);
}

void doc_filters_free(ie_doc *d) {
    if (!d->filtered) return;
    for (slot *s = d->filtered->slots, *next; s; s = next) {
        next = s->next;
        slot_free(s);
    }
    free(d->filtered);
    d->filtered = NULL;
}

double doc_filters_spent(const ie_doc *d) { return d->filtered ? d->filtered->spent : 0; }

void doc_filters_stroke_done(ie_doc *d) {
    bool any = false;
    for (slot *s = d->filtered ? d->filtered->slots : NULL; s; s = s->next) {
        any |= s->without;
        s->without = false;
    }
    if (any) doc_invalidate_all(d);
}

/* Drop what belongs to pixels that no layer has any more. */
static void sweep(ie_doc *d) {
    for (slot **at = &d->filtered->slots; *at;) {
        bool used = false;
        for (int i = 0; i < d->list.count && !used; i++)
            used = d->list.items[i].px == (*at)->key && doc_has_filters(&d->list.items[i]);
        if (used) {
            at = &(*at)->next;
            continue;
        }
        slot *gone = *at;
        *at = gone->next;
        slot_free(gone);
    }
}

static void bounds_visit(ie_tile_key k, const ie_tile *t, void *user) {
    doc_rect *r = (doc_rect *)user;
    (void)t;
    if (k.tx * T < r->x0) r->x0 = k.tx * T;
    if (k.ty * T < r->y0) r->y0 = k.ty * T;
    if (k.tx * T + T > r->x1) r->x1 = k.tx * T + T;
    if (k.ty * T + T > r->y1) r->y1 = k.ty * T + T;
}

/* The slot of entry i, with stages that fit its filters as they are now. */
static slot *slot_for(ie_doc *d, int i) {
    const layer_item *it = &d->list.items[i];
    if (!d->filtered && !(d->filtered = (struct doc_filtered *)calloc(1, sizeof *d->filtered))) return NULL;
    slot *s = find(d, it->px);
    if (!s) {
        sweep(d);
        if (!(s = (slot *)calloc(1, sizeof *s))) return NULL;
        s->key = it->px;
        s->next = d->filtered->slots;
        d->filtered->slots = s;
    }
    /* A layer that reaches past the canvas is filtered there, too. */
    doc_rect box = { 0, 0, d->w, d->h };
    if (!d->wrap && it->px->wide) {
        doc_rect all = box;
        ie_tile_store_foreach(it->px->store, bounds_visit, &all);
        if (all.x1 - all.x0 <= 2 * IE_DOC_MAX_SIDE && all.y1 - all.y0 <= 2 * IE_DOC_MAX_SIDE &&
            (all.x1 - all.x0) * (all.y1 - all.y0) <= IE_DOC_MAX_PIXELS)
            box = all;
    }
    const ie_format fmt = ie_tile_store_format(it->px->store);
    const ie_channel ch = ie_doc_layer_channel(d, i);
    if (fmt != s->fmt || ch != s->ch || d->wrap != s->wrap || memcmp(&box, &s->box, sizeof box)) {
        slot_clear(s, 0);
        s->fmt = fmt;
        s->ch = ch;
        s->wrap = d->wrap;
        s->box = box;
        s->tx0 = ie_floordiv(box.x0, T);
        s->ty0 = ie_floordiv(box.y0, T);
        s->nx = (int)(ie_floordiv(box.x1 - 1, T) + 1 - s->tx0);
        s->ny = (int)(ie_floordiv(box.y1 - 1, T) + 1 - s->ty0);
    }
    int n = 0;
    for (int k = 0; k < it->props.filters.count; k++) {
        const ie_layer_filter *f = &it->props.filters.item[k];
        if (f->off) continue;
        if (n < s->n && !memcmp(&s->st[n].e, &f->effect, sizeof f->effect)) {
            n++;
            continue;
        }
        slot_clear(s, n); /* and what was made from it */
        stage *st = &s->st[n];
        const size_t count = (size_t)s->nx * (size_t)s->ny;
        st->e = f->effect;
        st->seen = ie_tile_store_new(fmt);
        st->out = ie_tile_store_new(fmt);
        st->state = (made_tile *)calloc(count, sizeof *st->state);
        st->src = (fx_source){ .x0 = box.x0,
                               .y0 = box.y0,
                               .x1 = box.x1,
                               .y1 = box.y1,
                               .wrap = d->wrap,
                               .fmt = fmt,
                               .ch = ch,
                               .tx0 = s->tx0,
                               .ty0 = s->ty0,
                               .nx = s->nx,
                               .ny = s->ny,
                               .tiles = (ie_tile **)calloc(count, sizeof *st->src.tiles) };
        s->n = ++n;
        if (!st->seen || !st->out || !st->state || !st->src.tiles) {
            slot_clear(s, n - 1);
            return NULL;
        }
        const double area[4] = { 0, 0, (double)d->w, (double)d->h };
        fx_plan_make(&st->plan, &st->src, &st->e, area);
    }
    slot_clear(s, n);
    return s;
}

/* ---- what is out of date ---- */

static bool clip_rect(doc_rect *r, const doc_rect *to) {
    if (r->x0 < to->x0) r->x0 = to->x0;
    if (r->y0 < to->y0) r->y0 = to->y0;
    if (r->x1 > to->x1) r->x1 = to->x1;
    if (r->y1 > to->y1) r->y1 = to->y1;
    return r->x0 < r->x1 && r->y0 < r->y1;
}

static void dirty_rect(const slot *s, stage *st, doc_rect r) {
    if (!clip_rect(&r, &s->box)) return;
    for (int64_t ty = ie_floordiv(r.y0, T); ty * T < r.y1; ty++)
        for (int64_t tx = ie_floordiv(r.x0, T); tx * T < r.x1; tx++) {
            made_tile *m = &st->state[(ty - s->ty0) * s->nx + (tx - s->tx0)];
            if (!m->have) continue;
            const int64_t ox = tx * T, oy = ty * T;
            const tile_part p = { (int16_t)(r.x0 > ox ? r.x0 - ox : 0), (int16_t)(r.y0 > oy ? r.y0 - oy : 0),
                                  (int16_t)(r.x1 < ox + T ? r.x1 - ox : T), (int16_t)(r.y1 < oy + T ? r.y1 - oy : T) };
            if (m->dirty.x0 >= m->dirty.x1)
                m->dirty = p;
            else {
                if (p.x0 < m->dirty.x0) m->dirty.x0 = p.x0;
                if (p.y0 < m->dirty.y0) m->dirty.y0 = p.y0;
                if (p.x1 > m->dirty.x1) m->dirty.x1 = p.x1;
                if (p.y1 > m->dirty.y1) m->dirty.y1 = p.y1;
            }
        }
}

/* This part of the input has changed. */
static void changed(const slot *s, stage *st, doc_rect r) {
    const int64_t m = st->plan.reach;
    const int64_t w = s->box.x1 - s->box.x0, h = s->box.y1 - s->box.y0;
    if (m < 0 || (s->wrap && (m >= w || m >= h))) {
        dirty_rect(s, st, s->box);
        return;
    }
    r.x0 -= m;
    r.y0 -= m;
    r.x1 += m;
    r.y1 += m;
    if (!s->wrap) {
        /* The edge repeats outwards, so a change there counts as far as it is read. */
        dirty_rect(s, st, r);
        return;
    }
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++)
            dirty_rect(s, st, (doc_rect){ r.x0 + i * w, r.y0 + j * h, r.x1 + i * w, r.y1 + j * h });
}

/* The rectangle of a tile in which two differ; NULL counts as all zero. */
static bool difference(const ie_tile *a, const ie_tile *b, size_t bpp, tile_part *p) {
    static const uint8_t zero[T * PX_MOST];
    const size_t line = (size_t)T * bpp;
    int x0 = T, x1 = 0, y0 = T, y1 = 0;
    for (int y = 0; y < T; y++) {
        const uint8_t *u = a ? (const uint8_t *)ie_tile_data(a) + (size_t)y * line : zero;
        const uint8_t *v = b ? (const uint8_t *)ie_tile_data(b) + (size_t)y * line : zero;
        if (!memcmp(u, v, line)) continue;
        if (y < y0) y0 = y;
        y1 = y + 1;
        int l = 0, r = T;
        while (l < x0 && !memcmp(u + (size_t)l * bpp, v + (size_t)l * bpp, bpp)) l++;
        if (l < x0) x0 = l;
        while (r > x1 && !memcmp(u + (size_t)(r - 1) * bpp, v + (size_t)(r - 1) * bpp, bpp)) r--;
        if (r > x1) x1 = r;
    }
    *p = (tile_part){ (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };
    return y1 > y0;
}

typedef struct look {
    const slot *s;
    stage *st;
    const ie_tile_store *in;
    ie_tile_key *gone;
    size_t n, cap;
} look;

static void note_change(look *l, ie_tile_key k, const ie_tile *was, const ie_tile *now) {
    tile_part p;
    if (!difference(was, now, ie_format_bpp(l->s->fmt), &p)) return;
    changed(l->s, l->st, (doc_rect){ k.tx * T + p.x0, k.ty * T + p.y0, k.tx * T + p.x1, k.ty * T + p.y1 });
}

static void new_visit(ie_tile_key k, const ie_tile *t, void *user) {
    look *l = (look *)user;
    const ie_tile *was = ie_tile_store_get(l->st->seen, k);
    if (was == t) return;
    note_change(l, k, was, t);
    ie_tile_unref(ie_tile_store_swap(l->st->seen, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
}

static void gone_visit(ie_tile_key k, const ie_tile *t, void *user) {
    look *l = (look *)user;
    (void)t;
    if (ie_tile_store_get(l->in, k)) return;
    if (l->n == l->cap) {
        const size_t cap = l->cap ? l->cap * 2 : 64;
        ie_tile_key *g = (ie_tile_key *)realloc(l->gone, cap * sizeof *g);
        if (!g) return; /* found again next time */
        l->gone = g;
        l->cap = cap;
    }
    l->gone[l->n++] = k;
}

/* Compare the stage's input with what it read last. */
static void compare(const slot *s, stage *st, const ie_tile_store *in) {
    look l = { s, st, in, NULL, 0, 0 };
    ie_tile_store_foreach(in, new_visit, &l);
    ie_tile_store_foreach(st->seen, gone_visit, &l);
    for (size_t i = 0; i < l.n; i++) {
        ie_tile *was = ie_tile_store_swap(st->seen, l.gone[i], NULL);
        note_change(&l, l.gone[i], was, NULL);
        ie_tile_unref(was);
    }
    free(l.gone);
    for (int y = 0; y < s->ny; y++)
        for (int x = 0; x < s->nx; x++)
            st->src.tiles[y * s->nx + x] = (ie_tile *)(uintptr_t)ie_tile_store_get(st->seen,
                                                                                   ie_key(0, s->tx0 + x, s->ty0 + y));
}

/* ---- making tiles ---- */

typedef struct job {
    const slot *s;
    const stage *st;
    ie_tile_key k;
    const ie_tile *was;
    ie_tile *now; /* NULL: empty */
    bool ok;
} job;

/* Is there anything to read for this rectangle? */
static bool nothing_near(const slot *s, const stage *st, const doc_rect *r) {
    const int64_t m = st->plan.reach;
    if (m < 0 || s->wrap) return false;
    for (int64_t ty = ie_floordiv(r->y0 - m, T); ty * T < r->y1 + m; ty++)
        for (int64_t tx = ie_floordiv(r->x0 - m, T); tx * T < r->x1 + m; tx++) {
            /* Past the end the edge repeats, so its tiles count for what lies there. */
            const int64_t x = tx < s->tx0 ? 0 : tx >= s->tx0 + s->nx ? s->nx - 1 : tx - s->tx0;
            const int64_t y = ty < s->ty0 ? 0 : ty >= s->ty0 + s->ny ? s->ny - 1 : ty - s->ty0;
            if (st->src.tiles[y * s->nx + x]) return false;
        }
    return true;
}

static void make_tile(void *user, int i) {
    job *j = &((job *)user)[i];
    const slot *s = j->s;
    const made_tile *m = &j->st->state[(j->k.ty - s->ty0) * s->nx + (j->k.tx - s->tx0)];
    const int64_t ox = j->k.tx * T, oy = j->k.ty * T;
    doc_rect r = { ox, oy, ox + T, oy + T };
    if (m->have) r = (doc_rect){ ox + m->dirty.x0, oy + m->dirty.y0, ox + m->dirty.x1, oy + m->dirty.y1 };
    j->ok = true;
    j->now = NULL;
    const size_t bpp = ie_format_bpp(s->fmt);
    const bool empty = !clip_rect(&r, &s->box) || nothing_near(s, j->st, &r);
    if (empty && !j->was) return;
    ie_tile *t = j->was ? ie_tile_clone(j->was) : ie_tile_new(s->fmt);
    float *f = NULL;
    const int w = (int)(r.x1 - r.x0), h = (int)(r.y1 - r.y0);
    if (t && !empty) f = (float *)malloc((size_t)w * (size_t)h * 4 * sizeof *f);
    if (!t || (!empty && (!f || !fx_render(&j->st->plan, r.x0, r.y0, w, h, f)))) {
        ie_tile_unref(t);
        free(f);
        j->ok = false;
        return;
    }
    uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(t);
    const ie_channel ch = fx_channel(&j->st->src, j->st->plan.plain);
    for (int y = 0; y < h && w > 0; y++) {
        uint8_t *line = o + ((size_t)(r.y0 - oy + y) * T + (size_t)(r.x0 - ox)) * bpp;
        if (empty)
            memset(line, 0, (size_t)w * bpp);
        else
            ie_channel_store(ch, s->fmt, line, f + (size_t)y * (size_t)w * 4, (size_t)w);
    }
    free(f);
    bool any = false;
    for (size_t p = 0; p < IE_TILE_PIXELS && !any; p++) any = px_filled(o + p * bpp, bpp);
    if (any)
        j->now = t;
    else
        ie_tile_unref(t);
}

/* Bring the tiles of stage k up to date that touch the rectangle. */
static bool ensure(slot *s, int k, const ie_tile_store *source, doc_rect need) {
    stage *st = &s->st[k];
    const int64_t w = s->box.x1 - s->box.x0, h = s->box.y1 - s->box.y0, m = st->plan.reach;
    /* Whole blocks. */
    need.x0 = ie_floordiv(need.x0, T * BLOCK) * T * BLOCK;
    need.y0 = ie_floordiv(need.y0, T * BLOCK) * T * BLOCK;
    need.x1 = (ie_floordiv(need.x1 - 1, T * BLOCK) + 1) * T * BLOCK;
    need.y1 = (ie_floordiv(need.y1 - 1, T * BLOCK) + 1) * T * BLOCK;
    if (s->wrap && (need.x0 < 0 || need.y0 < 0 || need.x1 > w || need.y1 > h)) {
        /* Past one edge is the other side: take the whole of that direction. */
        if (need.x0 < 0 || need.x1 > w) need.x0 = 0, need.x1 = w;
        if (need.y0 < 0 || need.y1 > h) need.y0 = 0, need.y1 = h;
    }
    if (!clip_rect(&need, &s->box)) return true;
    if (k > 0) {
        doc_rect before = { need.x0 - m, need.y0 - m, need.x1 + m, need.y1 + m };
        if (m < 0) before = s->box;
        if (!ensure(s, k - 1, source, before)) return false;
    }
    compare(s, st, k > 0 ? s->st[k - 1].out : source);
    const size_t most = (size_t)((need.x1 - need.x0) / T + 2) * (size_t)((need.y1 - need.y0) / T + 2);
    job *jobs = NULL;
    int n = 0;
    for (int64_t ty = ie_floordiv(need.y0, T); ty * T < need.y1; ty++)
        for (int64_t tx = ie_floordiv(need.x0, T); tx * T < need.x1; tx++) {
            const made_tile *mt = &st->state[(ty - s->ty0) * s->nx + (tx - s->tx0)];
            if (mt->have && mt->dirty.x0 >= mt->dirty.x1) continue;
            if (!jobs && !(jobs = (job *)malloc(most * sizeof *jobs))) return false;
            const ie_tile_key key = ie_key(0, tx, ty);
            jobs[n++] = (job){ s, st, key, ie_tile_store_get(st->out, key), NULL, false };
        }
    if (!n) return true;
    ie_parallel(n, make_tile, jobs);
    bool ok = true;
    for (int i = 0; i < n; i++) {
        if (!jobs[i].ok) {
            ok = false;
            continue;
        }
        made_tile *mt = &st->state[(jobs[i].k.ty - s->ty0) * s->nx + (jobs[i].k.tx - s->tx0)];
        ie_tile_unref(ie_tile_store_swap(st->out, jobs[i].k, jobs[i].now));
        if (jobs[i].now && ie_tile_store_get(st->out, jobs[i].k) != jobs[i].now) {
            ok = false;
            continue;
        }
        mt->have = true;
        mt->dirty = (tile_part){ 0, 0, 0, 0 };
    }
    free(jobs);
    return ok;
}

/* Conversion tables are made at first use, which must not happen on two threads. */
static void warm(ie_format fmt, ie_channel ch) {
    for (int i = 0; i < 2; i++) {
        float f[4];
        const uint16_t some16[4] = { 30000, 30000, 30000, 65535 };
        float some[4], back[4];
        ie_rgba_convert(fmt, some, IE_FMT_RGBA16, some16, 1);
        ie_channel_load(i ? IE_CH_HEIGHT : ch, fmt, f, some, 1);
        ie_channel_store(i ? IE_CH_HEIGHT : ch, fmt, back, f, 1);
    }
}

const ie_tile_store *doc_filtered_store(ie_doc *d, int i, int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    const layer_item *it = &d->list.items[i];
    const ie_tile_store *source = it->px->store;
    if (d->space || !doc_has_filters(it)) return source;
    const bool painting = d->stroke && doc_stroke_changes(d, it->px);
    slot *s = find(d, it->px);
    if (painting && s && s->without) return source;
    const double start = now_ms();
    if (!(s = slot_for(d, i)) || !s->n) return source;
    /* A filter that looks everywhere would be made again for every dab. */
    bool slow = false;
    for (int k = 0; k < s->n; k++) slow |= s->st[k].plan.reach < 0;
    bool ok = true;
    if (!(painting && slow)) {
        warm(s->fmt, s->ch);
        ok = ensure(s, s->n - 1, source, (doc_rect){ x0, y0, x1, y1 });
    }
    const double took = now_ms() - start;
    d->filtered->spent += took > 0 ? took : 0;
    if (painting && (slow || took > STROKE_MS)) {
        s->without = true;
        doc_invalidate_all(d);
        return source;
    }
    return ok ? s->st[s->n - 1].out : source;
}

const ie_tile_store *ie_doc_layer_filtered(ie_doc *d, int i) {
    if (i < 0 || i >= d->list.count) return NULL;
    const layer_item *it = &d->list.items[i];
    if (d->space || !doc_has_filters(it)) return it->px->store;
    /* As far as the pixels can be. */
    return doc_filtered_store(d, i, -2 * IE_DOC_MAX_SIDE, -2 * IE_DOC_MAX_SIDE, 3 * IE_DOC_MAX_SIDE,
                              3 * IE_DOC_MAX_SIDE);
}

static void share_visit(ie_tile_key k, const ie_tile *t, void *user) {
    ie_tile_unref(ie_tile_store_swap((ie_tile_store *)user, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
}

bool doc_do_apply_filters(ie_doc *d, int i) {
    if (doc_busy(d) || !ie_doc_can_filter(d, i)) return false;
    ie_doc_commit_preview(d, NULL);
    layer_item *it = &d->list.items[i];
    if (!it->props.filters.count) return false;
    layer_px *px = NULL;
    if (doc_has_filters(it)) {
        const ie_tile_store *from = ie_doc_layer_filtered(d, i);
        if (from == it->px->store || !(px = doc_px_new(d->fmt))) return false;
        ie_tile_store_foreach(from, share_visit, px->store);
        px->wide = it->px->wide;
        if (ie_tile_store_count(px->store) != ie_tile_store_count(from)) {
            doc_px_unref(px);
            return false;
        }
    }
    if (!doc_edit_begin(d, "Apply filters")) {
        doc_px_unref(px);
        return false;
    }
    it = &d->list.items[i];
    doc_invalidate_all(d);
    if (px) {
        doc_px_unref(it->px);
        doc_text_unref(it->text);
        doc_shape_unref(it->shape);
        it->px = px;
        it->text = NULL;
        it->shape = NULL;
        it->kind = IE_LAYER_RASTER;
    }
    memset(&it->props.filters, 0, sizeof it->props.filters);
    return doc_edit_commit(d);
}
