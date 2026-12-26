/* SPDX-License-Identifier: MIT */
/* Filters on documents: what they read, trying them out, and applying them.
 *
 * A session holds on to the tiles it reads. Tiles are never changed while
 * someone else holds them, so other threads can work from them while the
 * document stays in use. They hand back whole new tiles, which the document's
 * thread puts into a copy of the layer that is shown in its place. */
#include "effects.h"
#include "infinite.h"
#include "ie/ie_platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T      IE_TILE_SIZE
#define MARGIN 1024 /* infinite documents: how far around the area a filter can look */

typedef struct tile_grid {
    int64_t tx, ty;
    int nx, ny;
    ie_tile **t;
} tile_grid;

typedef struct piece {
    int64_t tx, ty;
    int nx, ny;
    double far;
    bool done;
} piece;

struct ie_fx {
    ie_doc *d; /* NULL once the document has moved on */
    int layer;
    bool mask;
    layer_px *was, *now; /* the layer's pixels or mask, before and with the filter */
    fx_source src;
    tile_grid in, sel, out; /* what it reads, the selection, and what came out */
    bool selected;
    doc_rect area, box; /* what the filter is about, and what of it changes */
    int32_t frame;      /* infinite documents */
    fx_plan plan;
    piece *pieces;
    int n, shown;
    bool original;
    const char *label;
    ie_effect effect;
};

/* ---- tiles in a grid ---- */

static bool grid_make(tile_grid *g, const doc_rect *r) {
    g->tx = ie_floordiv(r->x0, T);
    g->ty = ie_floordiv(r->y0, T);
    g->nx = (int)(ie_floordiv(r->x1 - 1, T) + 1 - g->tx);
    g->ny = (int)(ie_floordiv(r->y1 - 1, T) + 1 - g->ty);
    g->t = (ie_tile **)calloc((size_t)g->nx * (size_t)g->ny, sizeof *g->t);
    return g->t != NULL;
}
static void grid_clear(tile_grid *g) {
    for (size_t i = 0; g->t && i < (size_t)g->nx * (size_t)g->ny; i++) {
        ie_tile_unref(g->t[i]);
        g->t[i] = NULL;
    }
}
static void grid_free(tile_grid *g) {
    grid_clear(g);
    free(g->t);
    g->t = NULL;
}
static ie_tile **grid_at(const tile_grid *g, int64_t tx, int64_t ty) {
    tx -= g->tx;
    ty -= g->ty;
    return g->t && tx >= 0 && ty >= 0 && tx < g->nx && ty < g->ny ? &g->t[ty * g->nx + tx] : NULL;
}
static void grid_share(tile_grid *g, const ie_tile_store *s) {
    for (int y = 0; y < g->ny; y++)
        for (int x = 0; x < g->nx; x++)
            g->t[y * g->nx + x] = ie_tile_ref(
                (ie_tile *)(uintptr_t)ie_tile_store_get(s, ie_key(0, g->tx + x, g->ty + y)));
}
/* Pixels of an infinite document as they look at the frame's level. */
static bool grid_read(tile_grid *g, ie_doc *d, const layer_px *px, int32_t node) {
    const ie_format fmt = ie_tile_store_format(px->store);
    for (int y = 0; y < g->ny; y++)
        for (int x = 0; x < g->nx; x++) {
            ie_tile *t = g->t[y * g->nx + x] = ie_tile_new(fmt);
            if (!t || !space_read(d, px, node, (g->tx + x) * T, (g->ty + y) * T, T, T, fmt,
                                  (void *)(uintptr_t)ie_tile_data(t)))
                return false;
        }
    return true;
}

static bool clip(doc_rect *r, const doc_rect *to) {
    if (r->x0 < to->x0) r->x0 = to->x0;
    if (r->y0 < to->y0) r->y0 = to->y0;
    if (r->x1 > to->x1) r->x1 = to->x1;
    if (r->y1 > to->y1) r->y1 = to->y1;
    return r->x0 < r->x1 && r->y0 < r->y1;
}

/* ---- beginning and ending ---- */

static bool open_bounded(ie_fx *s) {
    ie_doc *d = s->d;
    const doc_rect canvas = { 0, 0, d->w, d->h };
    doc_rect all = canvas, px;
    /* A layer that reaches past the canvas is changed there, too. */
    if (!d->wrap && !s->mask && s->was->wide && doc_px_bounds(s->was, &px)) {
        if (px.x0 < all.x0) all.x0 = px.x0;
        if (px.y0 < all.y0) all.y0 = px.y0;
        if (px.x1 > all.x1) all.x1 = px.x1;
        if (px.y1 > all.y1) all.y1 = px.y1;
        if (all.x1 - all.x0 > 2 * IE_DOC_MAX_SIDE || all.y1 - all.y0 > 2 * IE_DOC_MAX_SIDE ||
            (all.x1 - all.x0) * (all.y1 - all.y0) > IE_DOC_MAX_PIXELS)
            all = canvas;
    }
    s->area = canvas;
    s->box = all;
    if (d->sel) {
        if (!doc_px_bounds(d->sel, &s->area) || !clip(&s->area, &canvas)) return false;
        s->box = s->area;
        if (!grid_make(&s->sel, &s->box)) return false;
        grid_share(&s->sel, d->sel->store);
    }
    if (!grid_make(&s->in, &all)) return false;
    grid_share(&s->in, s->was->store);
    s->src.x0 = all.x0;
    s->src.y0 = all.y0;
    s->src.x1 = all.x1;
    s->src.y1 = all.y1;
    s->src.wrap = d->wrap;
    return true;
}

static bool open_infinite(ie_fx *s) {
    ie_doc *d = s->d;
    space_rect q;
    int x, y, w, h;
    s->frame = doc_frame(d);
    if (d->sel && space_bounds(d, d->sel, &q)) {
        if (!(q.x0 > -1e8 && q.y0 > -1e8 && q.x1 < 1e8 && q.y1 < 1e8)) return false;
        s->area = (doc_rect){ (int64_t)floor(q.x0), (int64_t)floor(q.y0), (int64_t)ceil(q.x1), (int64_t)ceil(q.y1) };
    } else { /* what is in view */
        double k, ox, oy;
        if (!space_view_rect(d, &x, &y, &w, &h) || !ie_view_from(d, d->cam.node, &k, &ox, &oy)) return false;
        if (!(fabs(x * k + ox) < 1e8 && fabs(y * k + oy) < 1e8 && w * k < IE_DOC_MAX_SIDE && h * k < IE_DOC_MAX_SIDE))
            return false;
        s->area = (doc_rect){ (int64_t)floor(x * k + ox), (int64_t)floor(y * k + oy), (int64_t)ceil((x + w) * k + ox),
                              (int64_t)ceil((y + h) * k + oy) };
    }
    if (!ie_doc_size_ok(s->area.x1 - s->area.x0, s->area.y1 - s->area.y0)) return false;
    s->box = s->area;
    const doc_rect all = { s->box.x0 - MARGIN, s->box.y0 - MARGIN, s->box.x1 + MARGIN, s->box.y1 + MARGIN };
    s->src.x0 = all.x0;
    s->src.y0 = all.y0;
    s->src.x1 = all.x1;
    s->src.y1 = all.y1;
    if (!grid_make(&s->in, &all) || !grid_read(&s->in, d, s->was, s->frame)) return false;
    return !d->sel || (grid_make(&s->sel, &s->box) && grid_read(&s->sel, d, d->sel, s->frame));
}

static void close_session(ie_fx *s) {
    if (s->d) s->d->fx = NULL;
    grid_free(&s->in);
    grid_free(&s->sel);
    grid_free(&s->out);
    doc_px_unref(s->was);
    doc_px_unref(s->now);
    free(s->pieces);
    free(s);
}

static void share_visit(ie_tile_key k, const ie_tile *t, void *user) {
    ie_tile_unref(ie_tile_store_swap((ie_tile_store *)user, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
}

ie_fx *ie_fx_begin(ie_doc *d) {
    if (doc_busy(d)) return NULL;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    ie_fx *s = px ? (ie_fx *)calloc(1, sizeof *s) : NULL;
    if (!s) return NULL;
    s->d = d;
    s->layer = d->list.active;
    s->mask = target == IE_TARGET_MASK;
    s->was = px;
    px->refs++;
    s->selected = d->sel != NULL;
    s->src.mask = s->mask;
    s->src.fmt = ie_tile_store_format(px->store);
    s->src.ch = ie_doc_layer_channel(d, s->layer);
    bool ok = d->space ? open_infinite(s) : open_bounded(s);
    ok = ok && grid_make(&s->out, &s->box);
    s->src.tx0 = s->in.tx;
    s->src.ty0 = s->in.ty;
    s->src.nx = s->in.nx;
    s->src.ny = s->in.ny;
    s->src.tiles = s->in.t;
    if (ok && !d->space) {
        ok = (s->now = doc_px_new(s->src.fmt)) != NULL;
        if (ok) {
            ie_tile_store_foreach(px->store, share_visit, s->now->store);
            s->now->wide = px->wide;
            ok = ie_tile_store_count(s->now->store) == ie_tile_store_count(px->store);
        }
    }
    if (!ok) {
        s->d = NULL;
        close_session(s);
        return NULL;
    }
    /* Conversion tables are made at first use, which must not happen on two threads. */
    for (int i = 0; i < 2; i++) {
        float f[4];
        const uint16_t some16[4] = { 30000, 30000, 30000, 65535 };
        float some[4], back[4];
        ie_rgba_convert(s->src.fmt, some, IE_FMT_RGBA16, some16, 1);
        ie_channel_load(fx_channel(&s->src, i == 1), s->src.fmt, f, some, 1);
        ie_channel_store(fx_channel(&s->src, i == 1), s->src.fmt, back, f, 1);
    }
    return s;
}

bool ie_fx_live(const ie_fx *s) { return s->d != NULL; }

/* The preview goes away and the layer is as it was. */
void doc_fx_drop(ie_doc *d) {
    if (!d->fx) return;
    d->fx->d = NULL;
    d->fx = NULL;
    doc_preview_cancel(d);
}

void ie_fx_cancel(ie_fx *s) {
    if (!s) return;
    if (s->d) doc_fx_drop(s->d);
    close_session(s);
}

void ie_fx_area(const ie_fx *s, double *x0, double *y0, double *x1, double *y1) {
    *x0 = (double)s->area.x0;
    *y0 = (double)s->area.y0;
    *x1 = (double)s->area.x1;
    *y1 = (double)s->area.y1;
}

/* ---- the work ---- */

static int by_far(const void *a, const void *b) {
    const piece *p = (const piece *)a, *q = (const piece *)b;
    if (p->far != q->far) return p->far < q->far ? -1 : 1;
    return p->ty != q->ty ? (p->ty < q->ty ? -1 : 1) : p->tx < q->tx ? -1 : 1;
}

bool ie_fx_start(ie_fx *s, const ie_effect *e, double x, double y) {
    s->effect = ie_effect_clean(e);
    if (!s->d) return false;
    const double area[4] = { (double)s->area.x0, (double)s->area.y0, (double)s->area.x1, (double)s->area.y1 };
    fx_plan_make(&s->plan, &s->src, e, area);
    s->label = ie_effect_about((ie_effect_type)s->plan.e.type)->name;
    /* Wide blurs read far around each piece, so larger pieces read less in all. */
    const int side = s->plan.reach > 256 ? 4 : 2;
    const int nx = (s->out.nx + side - 1) / side, ny = (s->out.ny + side - 1) / side;
    free(s->pieces);
    grid_clear(&s->out);
    s->n = s->shown = 0;
    if (!(s->pieces = (piece *)calloc((size_t)nx * (size_t)ny, sizeof *s->pieces))) return false;
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            piece p = { s->out.tx + i * side, s->out.ty + j * side, side, side, 0, false };
            if (i * side + side > s->out.nx) p.nx = s->out.nx - i * side;
            if (j * side + side > s->out.ny) p.ny = s->out.ny - j * side;
            const double dx = ((double)p.tx + p.nx * 0.5) * T - x, dy = ((double)p.ty + p.ny * 0.5) * T - y;
            p.far = dx * dx + dy * dy;
            s->pieces[s->n++] = p;
        }
    qsort(s->pieces, (size_t)s->n, sizeof *s->pieces, by_far);
    /* The step to undo is named after the filter on show. */
    if (!s->d->preview_open && !doc_preview_begin(s->d, s->label)) return false;
    s->d->preview_label = s->label;
    s->d->fx = s;
    ie_fx_compare(s, s->original);
    return true;
}

int ie_fx_pieces(const ie_fx *s) { return s->n; }

/* Nothing in reach, so nothing comes out. */
static bool nothing_near(const ie_fx *s, const doc_rect *r) {
    if (s->mask || s->plan.reach < 0) return false;
    if (s->src.wrap) {
        for (size_t i = 0; i < (size_t)s->in.nx * (size_t)s->in.ny; i++)
            if (s->in.t[i]) return false;
        return true;
    }
    const int64_t m = s->plan.reach;
    for (int64_t ty = ie_floordiv(r->y0 - m, T); ty * T < r->y1 + m; ty++)
        for (int64_t tx = ie_floordiv(r->x0 - m, T); tx * T < r->x1 + m; tx++) {
            /* Past the end the edge repeats, so its tiles count for what lies there. */
            const int64_t x = tx < s->in.tx ? s->in.tx : tx >= s->in.tx + s->in.nx ? s->in.tx + s->in.nx - 1 : tx;
            const int64_t y = ty < s->in.ty ? s->in.ty : ty >= s->in.ty + s->in.ny ? s->in.ty + s->in.ny - 1 : ty;
            if (*grid_at(&s->in, x, y)) return false;
        }
    return true;
}

/* n results, mixed with what was there by how much is selected. */
static void put_row(const ie_fx *s, const float *f, const uint8_t *was, const uint8_t *sel, int n, uint8_t *out) {
    if (s->mask) {
        for (int i = 0; i < n; i++, f += 4) {
            const float v = (f[0] + f[1] + f[2]) / 3 * 255, k = sel ? (float)sel[i] / 255 : 1, o = (float)out[i];
            const float r = o + ((v < 255 ? v : 255) - o) * k;
            out[i] = (uint8_t)(r + 0.5f);
        }
        return;
    }
    const size_t bpp = ie_format_bpp(s->src.fmt);
    const ie_channel ch = fx_channel(&s->src, s->plan.plain);
    for (int i = 0; i < n;) {
        int run = i + 1;
        const uint8_t v = sel ? sel[i] : 255;
        while (run < n && (sel ? sel[run] : 255) == v) run++;
        if (v == 255)
            ie_channel_store(ch, s->src.fmt, out + (size_t)i * bpp, f + (size_t)i * 4, (size_t)(run - i));
        else
            for (int k = i; v && k < run; k++) {
                float a[4];
                const float t = (float)v / 255;
                if (was)
                    ie_channel_load(ch, s->src.fmt, a, was + (size_t)k * bpp, 1);
                else
                    memset(a, 0, sizeof a);
                for (int q = 0; q < 4; q++) a[q] += (f[k * 4 + q] - a[q]) * t;
                ie_channel_store(ch, s->src.fmt, out + (size_t)k * bpp, a, 1);
            }
        i = run;
    }
}

static bool any_pixel(const uint8_t *p, ie_format fmt) {
    const size_t bpp = ie_format_bpp(fmt);
    for (size_t i = 0; i < IE_TILE_PIXELS; i++, p += bpp)
        if (px_filled(p, bpp)) return true;
    return false;
}

bool ie_fx_piece(ie_fx *s, int i) {
    piece *p = &s->pieces[i];
    doc_rect r = { p->tx * T, p->ty * T, (p->tx + p->nx) * T, (p->ty + p->ny) * T };
    p->done = false;
    bool wanted = !s->selected;
    for (int y = 0; !wanted && y < p->ny; y++)
        for (int x = 0; x < p->nx; x++) {
            ie_tile **t = grid_at(&s->sel, p->tx + x, p->ty + y);
            if (t && *t) wanted = true;
        }
    if (!wanted || !clip(&r, &s->box) || nothing_near(s, &r)) {
        for (int y = 0; y < p->ny; y++)
            for (int x = 0; x < p->nx; x++)
                *grid_at(&s->out, p->tx + x, p->ty + y) = ie_tile_ref(*grid_at(&s->in, p->tx + x, p->ty + y));
        return p->done = true;
    }
    const int w = (int)(r.x1 - r.x0), h = (int)(r.y1 - r.y0);
    float *f = (float *)malloc((size_t)w * (size_t)h * 4 * sizeof *f);
    bool ok = f && fx_render(&s->plan, r.x0, r.y0, w, h, f);
    const size_t bpp = ie_format_bpp(s->src.fmt);
    for (int y = 0; ok && y < p->ny; y++)
        for (int x = 0; ok && x < p->nx; x++) {
            const int64_t tx = p->tx + x, ty = p->ty + y;
            ie_tile *in = *grid_at(&s->in, tx, ty), **sel = grid_at(&s->sel, tx, ty), **out = grid_at(&s->out, tx, ty);
            doc_rect q = { tx * T, ty * T, tx * T + T, ty * T + T };
            ie_tile *t = NULL;
            if (clip(&q, &r) && (!s->selected || (sel && *sel))) {
                if (!(t = in ? ie_tile_clone(in) : ie_tile_new(s->src.fmt))) {
                    ok = false;
                    break;
                }
                uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(t);
                for (int64_t v = q.y0; v < q.y1; v++) {
                    const size_t at = (size_t)(v - ty * T) * T + (size_t)(q.x0 - tx * T);
                    put_row(s, f + ((size_t)(v - r.y0) * (size_t)w + (size_t)(q.x0 - r.x0)) * 4,
                            in ? (const uint8_t *)ie_tile_data(in) + at * bpp : NULL,
                            s->selected ? (const uint8_t *)ie_tile_data(*sel) + at : NULL, (int)(q.x1 - q.x0),
                            o + at * bpp);
                }
                if (in ? !memcmp(o, ie_tile_data(in), ie_tile_bytes(in)) : !any_pixel(o, s->src.fmt)) {
                    ie_tile_unref(t);
                    t = NULL;
                }
            }
            ie_tile_unref(*out);
            *out = t ? t : ie_tile_ref(in); /* unchanged tiles stay shared */
        }
    free(f);
    return p->done = ok;
}

/* ---- on show ---- */

static layer_px **slot(const ie_fx *s) {
    layer_item *it = &s->d->list.items[s->layer];
    return s->mask ? &it->mask : &it->px;
}

static void use(ie_fx *s, layer_px *px) {
    layer_px **at = slot(s);
    if (*at == px) return;
    doc_invalidate_entry(s->d, s->layer);
    px->refs++;
    doc_px_unref(*at);
    *at = px;
    doc_invalidate_entry(s->d, s->layer);
    if (s->mask && !s->d->space) doc_invalidate_all(s->d);
}

void ie_fx_compare(ie_fx *s, bool original) {
    s->original = original;
    if (s->d && s->d->fx == s) use(s, original || !s->now ? s->was : s->now);
}

/* Infinite documents: cut the area out of the layer and put the result there.
 * Finer detail around it is kept. */
static bool put_back(ie_fx *s) {
    ie_doc *d = s->d;
    const int w = (int)(s->box.x1 - s->box.x0), h = (int)(s->box.y1 - s->box.y0);
    const size_t bpp = ie_format_bpp(s->src.fmt);
    uint8_t *px = (uint8_t *)calloc((size_t)w * (size_t)h, bpp), *cut = (uint8_t *)calloc((size_t)w, (size_t)h);
    layer_px *hole = doc_px_new(IE_FMT_A8), *fill = doc_px_new(s->src.fmt), *rest = NULL, *all = NULL;
    bool ok = px && cut && hole && fill;
    for (int y = 0; ok && y < h; y++)
        for (int x = 0; x < w;) {
            const int64_t gx = s->box.x0 + x, gy = s->box.y0 + y, tx = ie_floordiv(gx, T), ty = ie_floordiv(gy, T);
            int run = (int)(tx * T + T - gx);
            if (run > w - x) run = w - x;
            const size_t at = (size_t)(gy - ty * T) * T + (size_t)(gx - tx * T), to = (size_t)y * (size_t)w + (size_t)x;
            const uint8_t *o = (const uint8_t *)ie_tile_data(*grid_at(&s->out, tx, ty)) + at * bpp;
            const uint8_t *k = s->selected ? (const uint8_t *)ie_tile_data(*grid_at(&s->sel, tx, ty)) + at : NULL;
            for (int i = 0; i < run; i++)
                if (!k || k[i]) {
                    cut[to + (size_t)i] = 255;
                    memcpy(px + (to + (size_t)i) * bpp, o + (size_t)i * bpp, bpp);
                }
            x += run;
        }
    const int32_t held = d->held;
    d->held = s->frame + 1;
    const int x0 = (int)s->box.x0, y0 = (int)s->box.y0;
    ok = ok && space_fill_store(d, hole, x0, y0, w, h, IE_FMT_A8, cut) &&
         space_fill_store(d, fill, x0, y0, w, h, s->src.fmt, px);
    if (ok && s->mask) {
        rest = space_join(d, s->was, hole, IE_SEL_SUBTRACT);
        all = rest ? space_join(d, rest, fill, IE_SEL_ADD) : NULL;
    } else if (ok) {
        rest = space_selected(d, s->was, hole, true);
        all = rest ? space_over(d, rest, fill) : NULL;
    }
    d->held = held;
    free(px);
    free(cut);
    doc_px_unref(hole);
    doc_px_unref(fill);
    doc_px_unref(rest);
    if (!all) return false;
    doc_px_unref(s->now);
    s->now = all;
    ie_fx_compare(s, s->original);
    return true;
}

bool ie_fx_show(ie_fx *s, int i) {
    piece *p = &s->pieces[i];
    if (!s->d || !p->done) return false;
    p->done = false; /* each counts once */
    s->shown++;
    if (s->d->space) return s->shown < s->n || put_back(s);
    for (int y = 0; y < p->ny; y++)
        for (int x = 0; x < p->nx; x++) {
            const ie_tile_key k = ie_key(0, p->tx + x, p->ty + y);
            ie_tile *t = *grid_at(&s->out, k.tx, k.ty);
            if (ie_tile_store_get(s->now->store, k) == t) continue;
            ie_tile_unref(ie_tile_store_swap(s->now->store, k, ie_tile_ref(t)));
            if (ie_tile_store_get(s->now->store, k) != t) {
                s->shown = -s->n;
                return false;
            }
            if (!s->original) doc_invalidate_tile(s->d, k.tx, k.ty);
        }
    return true;
}

bool doc_do_fx_apply(ie_fx *s) {
    ie_doc *d = s->d;
    if (!d || d->fx != s || s->shown != s->n) {
        ie_fx_cancel(s);
        return false;
    }
    bool ok = true;
    if (d->space) {
        ie_fx_compare(s, false);
        d->fx = NULL; /* from here on an ordinary preview */
        ie_doc_commit_preview(d, s->label);
    } else {
        /* Back to the layer itself, and replace its tiles one by one: the
         * history then knows what it holds. */
        layer_px *px = s->was;
        d->fx = NULL;
        doc_preview_cancel(d);
        ie_undo_begin(d->undo, s->label);
        for (size_t i = 0; ok && i < (size_t)s->out.nx * (size_t)s->out.ny; i++) {
            const ie_tile_key k = ie_key(0, s->out.tx + (int64_t)i % s->out.nx, s->out.ty + (int64_t)i / s->out.nx);
            ie_tile *t = s->out.t[i];
            if (t == ie_tile_store_get(px->store, k)) continue;
            ok = ie_undo_write_tile(d->undo, px->store, k) != NULL;
            if (ok) ie_tile_unref(ie_tile_store_swap(px->store, k, ie_tile_ref(t)));
            doc_invalidate_tile(d, k.tx, k.ty);
        }
        if (ok)
            ie_undo_end(d->undo);
        else
            ie_undo_cancel(d->undo);
    }
    s->d = NULL;
    close_session(s);
    return ok;
}

bool doc_fx_about(const ie_fx *s, ie_doc **d, ie_effect *e) {
    *d = s->d;
    *e = s->effect;
    return s->d != NULL;
}

typedef struct fx_all {
    ie_fx *s;
    uint8_t *done;
} fx_all;

static void fx_one(void *user, int i) {
    fx_all *a = (fx_all *)user;
    a->done[i] = ie_fx_piece(a->s, i);
}

bool ie_doc_effect(ie_doc *d, const ie_effect *e) {
    ie_fx *s = ie_fx_begin(d);
    bool ok = s && ie_fx_start(s, e, 0, 0);
    fx_all all = { s, ok ? (uint8_t *)calloc((size_t)s->n + 1, 1) : NULL };
    ok = ok && all.done;
    if (ok) ie_parallel(s->n, fx_one, &all);
    for (int i = 0; ok && i < s->n; i++) ok = all.done[i] && ie_fx_show(s, i);
    free(all.done);
    if (ok) return ie_fx_apply(s);
    ie_fx_cancel(s);
    return false;
}
