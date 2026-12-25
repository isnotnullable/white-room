/* SPDX-License-Identifier: MIT */
/* The layer tree: groups, masks, adjustment layers and lifted pixels.
 *
 * The list is walked from the bottom. A run of deeper entries belongs to the
 * group entry that follows it. An isolated group is composed on its own first
 * and then blended like a layer; a pass-through group's children go straight
 * onto what is below, and its opacity and mask fade between before and after. */
#include "infinite.h"

#include <stdlib.h>
#include <string.h>

typedef struct comp {
    const ie_doc         *d;
    const uint8_t        *px[IE_DOC_MAX_LAYERS];     /* tile in the document's format, or NULL */
    const uint8_t        *hide[IE_DOC_MAX_LAYERS];   /* mask tile, or NULL */
    const ie_adjust_prog *adj[IE_DOC_MAX_LAYERS];
    const uint8_t        *sel;                       /* for lifted pixels */
    int                   w;                         /* pixels per row */
    ie_channel            channel;
} comp;

static bool shown(const layer_item *it) { return it->props.visible && it->props.opacity > 0.0f; }

bool doc_needs_tree(const ie_doc *d) {
    if (d->lift_on) return true;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST || it->mask || it->px->wide) return true;
    }
    return false;
}

static const ie_adjust_prog *prog_for(ie_doc *d, const ie_adjust *a) {
    int pick = 0;
    for (int i = 0; i < ADJUST_SLOTS; i++) {
        adjust_slot *s = &d->adjust[i];
        if (s->prog && memcmp(&s->key, a, sizeof *a) == 0) { s->used = ++d->adjust_clock; return s->prog; }
        if (s->used < d->adjust[pick].used) pick = i;
    }
    adjust_slot *s = &d->adjust[pick];
    ie_adjust_free(s->prog);
    s->prog = ie_adjust_prepare(a);
    s->key = *a;
    s->used = s->prog ? ++d->adjust_clock : 0;
    return s->prog;
}

/* Adjustments expect linear light, so give plain numbers that form for a moment. */
static void adjust_numbers(const ie_adjust_prog *p, float *px, size_t n, const float *weight, const ie_layer_props *q) {
    for (size_t i = 0; i < n; i++) if (px[i * 4 + 3] > 0.0f)
        for (size_t v = i * 4; v < i * 4 + 3; v++) px[v] = ie_srgb_to_linear(px[v] / px[i * 4 + 3]) * px[i * 4 + 3];
    ie_adjust_span(p, px, n, weight, q->opacity, q->blend);
    for (size_t i = 0; i < n; i++) if (px[i * 4 + 3] > 0.0f)
        for (size_t v = i * 4; v < i * 4 + 3; v++) px[v] = ie_linear_to_srgb(px[v] / px[i * 4 + 3]) * px[i * 4 + 3];
}

static void compose_range(const comp *c, int lo, int hi, int depth, float *acc, int y) {
    const size_t row = (size_t)y * IE_TILE_SIZE, n = (size_t)c->w;
    for (int i = lo; i < hi; i++) {
        const int first = i;
        while (i < hi - 1 && c->d->list.items[i].depth > depth) i++;     /* on to the group itself */
        const layer_item *it = &c->d->list.items[i];
        if (!shown(it)) continue;
        const uint8_t *hide = c->hide[i] ? c->hide[i] + row : NULL;
        float weight[IE_TILE_SIZE];
        if (hide) for (size_t x = 0; x < n; x++) weight[x] = (float)(255 - hide[x]) / 255.0f;

        if (it->kind == IE_LAYER_ADJUST) {
            if (!c->adj[i]) continue;
            if (!ie_channel_is_colour(c->channel)) adjust_numbers(c->adj[i], acc, n, hide ? weight : NULL, &it->props);
            else ie_adjust_span(c->adj[i], acc, n, hide ? weight : NULL, it->props.opacity, it->props.blend);
            continue;
        }
        float buf[IE_TILE_SIZE * 4];
        if (it->kind == IE_LAYER_GROUP && it->props.pass_through) {
            if (first == i) continue;
            const bool fade = hide || it->props.opacity < 1.0f;
            if (fade) memcpy(buf, acc, n * 4 * sizeof(float));
            compose_range(c, first, i, depth + 1, acc, y);
            if (fade) for (size_t x = 0; x < n; x++) {
                const float k = it->props.opacity * (hide ? weight[x] : 1.0f);
                for (size_t v = x * 4; v < x * 4 + 4; v++) acc[v] = buf[v] + (acc[v] - buf[v]) * k;
            }
            continue;
        }
        if (it->kind == IE_LAYER_GROUP) {
            if (first == i) continue;
            memset(buf, 0, n * 4 * sizeof(float));
            compose_range(c, first, i, depth + 1, buf, y);
        } else {
            if (!c->px[i]) continue;
            ie_channel_load(c->channel, c->d->fmt, buf, c->px[i] + row * ie_format_bpp(c->d->fmt), n);
            if (c->sel && c->d->lift_on && i == c->d->lift_hi)
                for (size_t x = 0; x < n; x++) {
                    const float k = (float)(255 - c->sel[row + x]) / 255.0f;
                    for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= k;
                }
        }
        if (hide) for (size_t x = 0; x < n; x++) for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= weight[x];
        ie_composite_span(acc, buf, n, it->props.blend, it->props.opacity);
    }
}

/* The tile of a store at k. In infinite documents it may have to be enlarged
 * from a coarser one; such buffers are kept in *made until the end. */
typedef struct made { struct made *next; uint8_t px[]; } made;
static const uint8_t *layer_tile(const ie_doc *d, const layer_px *p, ie_tile_key k, made **list) {
    if (!d->space) {
        const ie_tile *t = ie_tile_store_get(p->store, k);
        return t ? (const uint8_t *)ie_tile_data(t) : NULL;
    }
    const size_t size = IE_TILE_PIXELS * ie_format_bpp(ie_tile_store_format(p->store));
    made *m = (made *)malloc(sizeof *m + size);
    if (!m) return NULL;
    const uint8_t *t = space_tile(d, p, (int32_t)k.tx, m->px);
    if (!t && p->outside) { memset(m->px, p->outside, size); t = m->px; }
    if (t != m->px) { free(m); return t; }
    m->next = *list;
    *list = m;
    return t;
}

bool doc_compose(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, ie_format fmt, void *out) {
    comp c;
    made *extra = NULL;
    if (d->space) clip = false;
    c.channel = ch;
    c.d = d;
    c.w = IE_TILE_SIZE;
    c.sel = d->lift_on && d->lift_sel ? layer_tile(d, d->sel, k, &extra) : NULL;
    int h = IE_TILE_SIZE;
    if (clip) {
        if (k.tx < 0 || k.ty < 0 || k.tx >= d->nx || k.ty >= d->ny) return false;
        if (d->w - k.tx * IE_TILE_SIZE < c.w) c.w = (int)(d->w - k.tx * IE_TILE_SIZE);
        if (d->h - k.ty * IE_TILE_SIZE < h) h = (int)(d->h - k.ty * IE_TILE_SIZE);
    }
    bool any = false;
    for (int i = lo; i < hi; i++) {
        const layer_item *it = &d->list.items[i];
        c.px[i] = c.hide[i] = NULL;
        c.adj[i] = NULL;
        /* Groups let every channel through; what is inside them counts. */
        if (!shown(it) || (it->kind != IE_LAYER_GROUP && ie_doc_layer_channel(d, i) != ch)) continue;
        const bool gone = d->lift_on && !d->lift_sel && i >= d->lift_lo && i <= d->lift_hi;
        if (it->kind == IE_LAYER_ADJUST) { if (!gone) c.adj[i] = prog_for(d, &it->props.adjust); }
        else if (!gone) {
            c.px[i] = layer_tile(d, it->px, k, &extra);
            any |= c.px[i] != NULL;
        }
        if (it->mask && !it->props.mask_off) c.hide[i] = layer_tile(d, it->mask, k, &extra);
    }
#define DROP_EXTRA() while (extra) { made *m = extra; extra = m->next; free(m); }
    if (!any && !based) { DROP_EXTRA(); return false; }         /* adjusting nothing gives nothing */
    /* The range may be the inside of a group. */
    int depth = d->list.items[hi - 1].depth;
    float acc[IE_TILE_SIZE * 4], base[4] = { 0, 0, 0, 0 };
    if (based) {
        uint8_t def[4];
        ie_channel_default(ch, def);
        ie_channel_to_f32(ch, base, def, 1);
    }
    const size_t bpp = ie_format_bpp(fmt);
    for (int y = 0; y < IE_TILE_SIZE; y++) {
        uint8_t *o = (uint8_t *)out + (size_t)y * IE_TILE_SIZE * bpp;
        if (y >= h) { memset(o, 0, IE_TILE_SIZE * bpp); continue; }
        for (int x = 0; x < IE_TILE_SIZE; x++) memcpy(acc + x * 4, base, sizeof base);
        compose_range(&c, lo, hi, depth, acc, y);
        if (fmt == IE_FMT_RGBA8 && d->fmt == IE_FMT_RGBA16) {
            uint16_t fine[IE_TILE_SIZE * 4];
            ie_channel_store(ch, IE_FMT_RGBA16, fine, acc, (size_t)c.w);
            ie_rgba16_dither(o, fine, (size_t)c.w, 0, y);
        } else ie_channel_store(ch, fmt, o, acc, (size_t)c.w);
        memset(o + (size_t)c.w * bpp, 0, (size_t)(IE_TILE_SIZE - c.w) * bpp);
    }
    DROP_EXTRA();
#undef DROP_EXTRA
    return true;
}

void px_over(ie_format fmt, uint8_t *o, const uint8_t *s, size_t n) {
    const size_t bpp = ie_format_bpp(fmt);
    for (size_t i = 0; i < n; i++, o += bpp, s += bpp) {
        if (!px_filled(s, bpp)) continue;
        if (px_opaque(s, bpp) || !px_filled(o, bpp)) { memcpy(o, s, bpp); continue; }
        float x[4], y[4];
        ie_channel_load(IE_CH_COLOUR, fmt, x, o, 1);
        ie_channel_load(IE_CH_COLOUR, fmt, y, s, 1);
        ie_composite_span(x, y, 1, IE_BLEND_NORMAL, 1.0f);
        ie_channel_store(IE_CH_COLOUR, fmt, o, x, 1);
    }
}

typedef struct px_ctx { ie_doc *d; ie_tile_store *out; int lo, hi; bool clip, ok; ie_channel channel; } px_ctx;

static void px_visit(ie_tile_key k, const ie_tile *t, void *user) {
    px_ctx *c = (px_ctx *)user;
    (void)t;
    if (!c->ok || ie_tile_store_get(c->out, k)) return;
    ie_tile *n = ie_tile_new(c->d->fmt);
    if (!n) { c->ok = false; return; }
    if (!doc_compose(c->d, c->lo, c->hi, k, c->clip, c->channel, false, c->d->fmt, (void *)(uintptr_t)ie_tile_data(n))) { ie_tile_unref(n); return; }
    ie_tile_unref(ie_tile_store_swap(c->out, k, n));
    if (!ie_tile_store_get(c->out, k)) c->ok = false;
}

layer_px *doc_compose_px(ie_doc *d, int lo, int hi, bool clip, ie_channel ch) {
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return NULL;
    px_ctx c = { d, px->store, lo, hi, clip, true, ch };
    for (int i = lo; i < hi; i++) {
        ie_tile_store_foreach(d->list.items[i].px->store, px_visit, &c);
        /* A mask may be finer than the pixels it hides. */
        if (d->space && d->list.items[i].mask) ie_tile_store_foreach(d->list.items[i].mask->store, px_visit, &c);
        px->wide |= !clip && d->list.items[i].px->wide;
    }
    if (c.ok) return px;
    doc_px_unref(px);
    return NULL;
}
