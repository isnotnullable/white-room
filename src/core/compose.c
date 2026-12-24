/* SPDX-License-Identifier: MIT */
/* The layer tree: groups, masks, adjustment layers and lifted pixels.
 *
 * The list is walked from the bottom. A run of deeper entries belongs to the
 * group entry that follows it. An isolated group is composed on its own first
 * and then blended like a layer; a pass-through group's children go straight
 * onto what is below, and its opacity and mask fade between before and after. */
#include "doc_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct comp {
    const ie_doc         *d;
    const uint8_t        *px[IE_DOC_MAX_LAYERS];     /* RGBA8 tile, or NULL */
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
            ie_channel_to_f32(c->channel, buf, c->px[i] + row * 4, n);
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

bool doc_compose(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, uint8_t *out) {
    comp c;
    c.channel = ch;
    c.d = d;
    c.w = IE_TILE_SIZE;
    c.sel = d->lift_on && d->lift_sel ? doc_sel_tile(d, k.tx, k.ty) : NULL;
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
            const ie_tile *t = ie_tile_store_get(it->px->store, k);
            c.px[i] = t ? (const uint8_t *)ie_tile_data(t) : NULL;
            any |= t != NULL;
        }
        if (it->mask && !it->props.mask_off) {
            const ie_tile *t = ie_tile_store_get(it->mask->store, k);
            c.hide[i] = t ? (const uint8_t *)ie_tile_data(t) : NULL;
        }
    }
    if (!any && !based) return false;                           /* adjusting nothing gives nothing */
    /* The range may be the inside of a group. */
    int depth = d->list.items[hi - 1].depth;
    float acc[IE_TILE_SIZE * 4], base[4] = { 0, 0, 0, 0 };
    if (based) {
        uint8_t def[4];
        ie_channel_default(ch, def);
        ie_channel_to_f32(ch, base, def, 1);
    }
    for (int y = 0; y < IE_TILE_SIZE; y++) {
        uint8_t *o = out + (size_t)y * IE_TILE_SIZE * 4;
        if (y >= h) { memset(o, 0, IE_TILE_SIZE * 4); continue; }
        for (int x = 0; x < IE_TILE_SIZE; x++) memcpy(acc + x * 4, base, sizeof base);
        compose_range(&c, lo, hi, depth, acc, y);
        ie_channel_from_f32(ch, o, acc, (size_t)c.w);
        memset(o + c.w * 4, 0, (size_t)(IE_TILE_SIZE - c.w) * 4);
    }
    return true;
}

typedef struct px_ctx { ie_doc *d; ie_tile_store *out; int lo, hi; bool clip, ok; ie_channel channel; } px_ctx;

static void px_visit(ie_tile_key k, const ie_tile *t, void *user) {
    px_ctx *c = (px_ctx *)user;
    (void)t;
    if (!c->ok || ie_tile_store_get(c->out, k)) return;
    ie_tile *n = ie_tile_new(IE_FMT_RGBA8);
    if (!n) { c->ok = false; return; }
    if (!doc_compose(c->d, c->lo, c->hi, k, c->clip, c->channel, false, (uint8_t *)(uintptr_t)ie_tile_data(n))) { ie_tile_unref(n); return; }
    ie_tile_unref(ie_tile_store_swap(c->out, k, n));
    if (!ie_tile_store_get(c->out, k)) c->ok = false;
}

layer_px *doc_compose_px(ie_doc *d, int lo, int hi, bool clip, ie_channel ch) {
    layer_px *px = doc_px_new(IE_FMT_RGBA8);
    if (!px) return NULL;
    px_ctx c = { d, px->store, lo, hi, clip, true, ch };
    for (int i = lo; i < hi; i++) {
        ie_tile_store_foreach(d->list.items[i].px->store, px_visit, &c);
        px->wide |= !clip && d->list.items[i].px->wide;
    }
    if (c.ok) return px;
    doc_px_unref(px);
    return NULL;
}
