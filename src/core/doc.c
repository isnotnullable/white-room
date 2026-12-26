/* SPDX-License-Identifier: MIT */
/* Bounded document: layer list, view cache and history.
 *
 * Structural edits are undone by swapping whole layer lists. A list only
 * holds references to layers, so a snapshot costs a few hundred bytes and one
 * command type covers add, delete, reorder, merge and property changes. */
#include "ie/ie_layout.h"
#include "ie/ie_platform.h"
#include "infinite.h"
#include "infinite_io.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define UNDO_STEPS  200
#define UNDO_BUDGET ((size_t)768 * 1024 * 1024)

/* ---- layers and layer lists ---- */

layer_px *doc_px_new(ie_format fmt) {
    layer_px *l = (layer_px *)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->store = ie_tile_store_new(fmt);
    if (!l->store) {
        free(l);
        return NULL;
    }
    l->refs = 1;
    return l;
}

void doc_px_unref(layer_px *l) {
    if (l && --l->refs == 0) {
        ie_tile_store_free(l->store);
        free(l->recipe);
        free(l);
    }
}

static bool set_recipe(layer_px *l, const char *text) {
    const size_t n = text ? strlen(text) : 0;
    char *copy = n > 0 && n < IE_RECIPE_MAX ? (char *)malloc(n + 1) : NULL;
    if (copy) memcpy(copy, text, n + 1);
    free(l->recipe);
    l->recipe = copy;
    return n == 0 || copy;
}

bool doc_px_like(layer_px *px, const layer_px *was) {
    px->wide = was->wide;
    px->outside = was->outside;
    return set_recipe(px, was->recipe);
}

void doc_text_unref(layer_text *t) {
    if (t && --t->refs == 0) free(t);
}

void doc_item_ref(const layer_item *it) {
    it->px->refs++;
    if (it->mask) it->mask->refs++;
    if (it->text) it->text->refs++;
    if (it->shape) it->shape->refs++;
}

void doc_item_unref(layer_item *it) {
    doc_px_unref(it->px);
    doc_px_unref(it->mask);
    doc_text_unref(it->text);
    doc_shape_unref(it->shape);
}

static bool list_copy(layer_list *dst, const layer_list *src) {
    memset(dst, 0, sizeof *dst);
    dst->active = src->active;
    if (src->count == 0) return true;
    dst->items = (layer_item *)malloc((size_t)src->count * sizeof(layer_item));
    if (!dst->items) return false;
    memcpy(dst->items, src->items, (size_t)src->count * sizeof(layer_item));
    dst->count = dst->cap = src->count;
    for (int i = 0; i < dst->count; i++) doc_item_ref(&dst->items[i]);
    return true;
}

static void list_free(layer_list *l) {
    for (int i = 0; i < l->count; i++) doc_item_unref(&l->items[i]);
    free(l->items);
    memset(l, 0, sizeof *l);
}

/* Takes over the caller's references on success. */
bool doc_list_insert(layer_list *l, int at, const layer_item *it) {
    if (l->count >= IE_DOC_MAX_LAYERS) return false;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        layer_item *n = (layer_item *)realloc(l->items, (size_t)cap * sizeof(layer_item));
        if (!n) return false;
        l->items = n;
        l->cap = cap;
    }
    memmove(l->items + at + 1, l->items + at, (size_t)(l->count - at) * sizeof(layer_item));
    l->items[at] = *it;
    l->count++;
    return true;
}

void doc_list_remove(layer_list *l, int at) {
    doc_item_unref(&l->items[at]);
    memmove(l->items + at, l->items + at + 1, (size_t)(l->count - at - 1) * sizeof(layer_item));
    l->count--;
}

ie_layer_props doc_clean_props(const ie_layer_props *in) {
    ie_layer_props p = *in;
    p.name[IE_LAYER_NAME_MAX - 1] = 0;
    /* Do not leave half a UTF-8 sequence at the end of a cut name. */
    size_t n = strlen(p.name), k = n;
    while (k > 0 && ((unsigned char)p.name[k - 1] & 0xC0) == 0x80) k--;
    if (k > 0) {
        unsigned char lead = (unsigned char)p.name[k - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (n - (k - 1) < need) p.name[k - 1] = 0;
    }
    if (!(p.opacity >= 0.0f)) p.opacity = 0.0f; /* also catches NaN */
    if (p.opacity > 1.0f) p.opacity = 1.0f;
    if ((int)p.blend < 0 || (int)p.blend >= IE_BLEND_COUNT) p.blend = IE_BLEND_NORMAL;
    p.adjust = ie_adjust_clean(&in->adjust);
    p.style = ie_style_clean(&in->style);
    p.filters = ie_filters_clean(&in->filters);
    return p;
}

static ie_layer_props default_props(const char *name) {
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    size_t n = name ? strlen(name) : 0;
    if (n >= sizeof p.name) n = sizeof p.name - 1;
    if (n) memcpy(p.name, name, n);
    p.opacity = 1.0f;
    p.visible = true;
    p.blend = IE_BLEND_NORMAL;
    return doc_clean_props(&p);
}

layer_item doc_item_new(layer_px *px, ie_layer_kind kind, const char *name) {
    layer_item it;
    memset(&it, 0, sizeof it);
    it.px = px;
    it.kind = kind;
    it.props = default_props(name);
    return it;
}

/* ---- view cache ---- */

/* Never repeats a number within a document, so a view that was cached before
 * the canvas changed size cannot pass for a current one. 0 means "never". */
static uint32_t next_version(ie_doc *d) {
    if (++d->tick == 0) ++d->tick;
    return d->tick;
}

/* How far around a change the filters and layer effects can change the picture
 * too, -1 for anywhere. A stroke only changes those of the layers that it
 * paints on. */
static int effects_reach(const ie_doc *d) {
    int most = 0;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        const bool styled = doc_styled(it), filtered = doc_has_filters(it);
        if (!styled && !filtered) continue;
        if (d->stroke && !doc_stroke_changes(d, it->px) && !doc_stroke_changes(d, it->mask)) continue;
        int r = styled ? ie_style_reach(&it->props.style) : 0;
        if (filtered) {
            const int f = doc_filters_reach(d, i);
            if (f < 0) return -1;
            r += f;
        }
        if (r > most) most = r;
    }
    return most;
}

static void stale_tile(ie_doc *d, int64_t tx, int64_t ty) {
    if (d->space) {
        space_touch(d->space, (int32_t)tx);
        return;
    }
    if (tx < 0 || ty < 0 || tx >= d->nx || ty >= d->ny) return; /* pixels off the canvas */
    for (int l = 0; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        size_t i = (size_t)(ty >> l) * (size_t)v->nx + (size_t)(tx >> l);
        v->valid[i] = 0;
        v->version[i] = next_version(d);
    }
}

static void stale_part(ie_doc *d, int64_t tx, int64_t ty, tile_part p) {
    if (d->space || tx < 0 || ty < 0 || tx >= d->nx || ty >= d->ny) {
        stale_tile(d, tx, ty);
        return;
    }
    for (int l = 0; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        const size_t i = (size_t)(ty >> l) * (size_t)v->nx + (size_t)(tx >> l);
        tile_part *s = &v->stale[i];
        if (v->valid[i] == VIEW_VALID) {
            *s = p;
            v->valid[i] = VIEW_PART;
        } else {
            if (p.x0 < s->x0) s->x0 = p.x0;
            if (p.y0 < s->y0) s->y0 = p.y0;
            if (p.x1 > s->x1) s->x1 = p.x1;
            if (p.y1 > s->y1) s->y1 = p.y1;
        }
        v->version[i] = next_version(d);
        /* Its place in the next level, where every pixel stands for four. */
        const int ox = (int)(tx >> l & 1) * IE_TILE_SIZE, oy = (int)(ty >> l & 1) * IE_TILE_SIZE;
        p.x0 = (int16_t)((p.x0 + ox) / 2);
        p.y0 = (int16_t)((p.y0 + oy) / 2);
        p.x1 = (int16_t)((p.x1 + ox + 1) / 2);
        p.y1 = (int16_t)((p.y1 + oy + 1) / 2);
    }
}

/* Everything within `reach` of the part. */
static void stale_around(ie_doc *d, int64_t tx, int64_t ty, tile_part p, int reach) {
    const int64_t x0 = tx * IE_TILE_SIZE + p.x0 - reach, x1 = tx * IE_TILE_SIZE + p.x1 + reach;
    const int64_t y0 = ty * IE_TILE_SIZE + p.y0 - reach, y1 = ty * IE_TILE_SIZE + p.y1 + reach;
    for (int64_t v = ie_floordiv(y0, IE_TILE_SIZE); v <= ie_floordiv(y1 - 1, IE_TILE_SIZE); v++)
        for (int64_t u = ie_floordiv(x0, IE_TILE_SIZE); u <= ie_floordiv(x1 - 1, IE_TILE_SIZE); u++) {
            const int64_t ox = u * IE_TILE_SIZE, oy = v * IE_TILE_SIZE;
            const tile_part q = { (int16_t)(x0 > ox ? x0 - ox : 0), (int16_t)(y0 > oy ? y0 - oy : 0),
                                  (int16_t)(x1 < ox + IE_TILE_SIZE ? x1 - ox : IE_TILE_SIZE),
                                  (int16_t)(y1 < oy + IE_TILE_SIZE ? y1 - oy : IE_TILE_SIZE) };
            const int64_t wu = d->wrap ? ie_floormod(u, d->nx) : u, wv = d->wrap ? ie_floormod(v, d->ny) : v;
            stale_part(d, wu, wv, q);
        }
}

void doc_invalidate_tile(ie_doc *d, int64_t tx, int64_t ty) {
    const int reach = d->space ? 0 : effects_reach(d);
    const tile_part all = { 0, 0, IE_TILE_SIZE, IE_TILE_SIZE };
    if (reach < 0) {
        doc_invalidate_all(d);
        return;
    }
    stale_tile(d, tx, ty);
    if (reach) stale_around(d, tx, ty, all, reach);
}

void doc_invalidate_part(ie_doc *d, int64_t tx, int64_t ty, tile_part p) {
    const int reach = d->space ? 0 : effects_reach(d);
    if (reach < 0)
        doc_invalidate_all(d);
    else if (reach)
        stale_around(d, tx, ty, p, reach);
    else
        stale_part(d, tx, ty, p);
}

static void invalidate_visit(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    doc_invalidate_tile((ie_doc *)user, k.tx, k.ty);
}

static void invalidate_item(ie_doc *d, const layer_item *it) {
    ie_tile_store_foreach(it->px->store, invalidate_visit, d);
    if (d->space && it->mask) ie_tile_store_foreach(it->mask->store, invalidate_visit, d);
}

void doc_invalidate_all(ie_doc *d) {
    if (d->space)
        for (int i = 0; i < d->list.count; i++) invalidate_item(d, &d->list.items[i]);
    for (int l = 0; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        size_t n = (size_t)v->nx * (size_t)v->ny;
        memset(v->valid, 0, n);
        for (size_t i = 0; i < n; i++) v->version[i] = next_version(d);
    }
}

void doc_invalidate_entry(ie_doc *d, int i) {
    const layer_item *it = &d->list.items[i];
    if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST)
        doc_invalidate_all(d);
    else
        invalidate_item(d, it);
}

static void on_undo_tile(ie_tile_store *s, ie_tile_key k, void *user) {
    (void)s;
    doc_invalidate_tile((ie_doc *)user, k.tx, k.ty);
}

/* The view shows one texture channel at a time, normally the colour. */
/* Only for documents without groups: see doc_compose for the others. */
static bool layer_shown(const ie_doc *d, const layer_item *it) {
    return it->props.visible && it->props.opacity > 0.0f && ie_channel_of_layer(it->props.name) == d->channel;
}

/* Put a finished tile into the view; NULL when there is nothing to see. */
static bool view_put(ie_doc *d, ie_tile_key k, ie_tile *t) {
    ie_tile_unref(ie_tile_store_swap(d->view, k, t));
    return !t || ie_tile_store_get(d->view, k) != NULL;
}

typedef struct show_job {
    ie_doc *d;
    const uint8_t *px; /* of a tile in the document's format */
    uint8_t *out;
    tile_part part;
} show_job;

static void show_row(const show_job *j, int y, bool plain) {
    const size_t at = (size_t)y * IE_TILE_SIZE + (size_t)j->part.x0, n = (size_t)(j->part.x1 - j->part.x0);
    const uint8_t *px = j->px + at * ie_format_bpp(j->d->fmt);
    if (plain)
        ie_rgba_dither(j->out + at * 4, j->d->fmt, px, n, j->part.x0, y);
    else
        doc_show(j->d, j->d->channel, j->out + at * 4, j->d->fmt, px, n, j->part.x0, y);
}

enum { SHOW_BAND = 16 }; /* rows per piece of work */

static void dither_band(void *user, int i) {
    const show_job *j = (const show_job *)user;
    for (int y = j->part.y0 + i * SHOW_BAND; y < j->part.y1 && y < j->part.y0 + (i + 1) * SHOW_BAND; y++)
        show_row(j, y, true);
}

static void show_later_row(void *user, int i) {
    const show_job *j = (const show_job *)user;
    show_row(j, j->part.y0 + 1 + i, false);
}

/* The tile has to be made again as a whole, so the coarser ones over it too. */
static void forget_parents(ie_doc *d, int tx, int ty) {
    for (int l = 1; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        v->valid[(size_t)(ty >> l) * (size_t)v->nx + (size_t)(tx >> l)] = VIEW_STALE;
    }
}

/* Compose a tile of the view. With a part, only that has changed since. */
static bool composite_tile(ie_doc *d, int tx, int ty, const tile_part *part) {
    static const tile_part ALL = { 0, 0, IE_TILE_SIZE, IE_TILE_SIZE };
    const ie_tile_key k = ie_key(0, tx, ty);
    const ie_tile *only = NULL;
    int n = 0;
    bool simple = doc_plain_view(d, d->channel) && !doc_needs_tree(d);
    for (int i = 0; simple && i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        const ie_tile *t = ie_tile_store_get(it->px->store, k);
        if (!t || !layer_shown(d, it)) continue;
        only = t;
        if (n++ || it->props.opacity < 1.0f) simple = false;
    }
    const bool had = ie_tile_store_get(d->view, k) != NULL;
    uint8_t *made = &d->levels[0].made[(size_t)ty * (size_t)d->nx + (size_t)tx];
    const view_made how = simple ? MADE_FROM_ONE : MADE_COMPOSED;
    if (part && (!had || *made != how)) {
        forget_parents(d, tx, ty);
        part = NULL;
    }
    *made = (uint8_t)how;
    if (simple && !n) return view_put(d, k, NULL);
    /* Any blend mode over nothing is the layer itself: share its tile. */
    if (simple && d->fmt == IE_FMT_RGBA8) return view_put(d, k, ie_tile_ref((ie_tile *)(uintptr_t)only));

    uint8_t *out = (uint8_t *)ie_tile_store_write(d->view, k);
    if (!out) return false;
    show_job j = { d, NULL, out, part ? *part : ALL };
    if (simple) {
        j.px = (const uint8_t *)ie_tile_data(only);
        ie_parallel((j.part.y1 - j.part.y0 + SHOW_BAND - 1) / SHOW_BAND, dither_band, &j);
        return true;
    }
    bool any = d->list.count > 0;
    if (doc_plain_view(d, d->channel))
        any = any && doc_compose_part(d, 0, d->list.count, k, true, d->channel, false, IE_FMT_RGBA8, out, part);
    else {
        ie_tile *own = ie_tile_new(d->fmt);
        if (!own) return false;
        j.px = (const uint8_t *)ie_tile_data(own);
        any = any &&
              doc_compose_part(d, 0, d->list.count, k, true, d->channel, false, d->fmt, (void *)(uintptr_t)j.px, part);
        if (any) {
            show_row(&j, j.part.y0, false); /* the first call may prepare something */
            ie_parallel(j.part.y1 - j.part.y0 - 1, show_later_row, &j);
        }
        ie_tile_unref(own);
    }
    return any || view_put(d, k, NULL);
}

/* When the finer level has an odd size, half of the last pixel here lies
 * outside the canvas. Do not let that half count as transparent. */
static bool fix_edge(ie_doc *d, int l, int tx, int ty, tile_part r) {
    const int fw = (d->w + (1 << (l - 1)) - 1) >> (l - 1), fh = (d->h + (1 << (l - 1)) - 1) >> (l - 1);
    const int ex = (fw & 1) ? fw / 2 - tx * IE_TILE_SIZE : -1, ey = (fh & 1) ? fh / 2 - ty * IE_TILE_SIZE : -1;
    const bool cx = ex >= r.x0 && ex < r.x1, cy = ey >= r.y0 && ey < r.y1;
    if ((!cx && !cy) || !ie_tile_store_get(d->view, ie_key(-l, tx, ty))) return true;
    uint8_t *p = (uint8_t *)ie_tile_store_write(d->view, ie_key(-l, tx, ty));
    if (!p) return false;
    for (int i = 0; i < IE_TILE_SIZE; i++) {
        if (cx && i >= r.y0 && i < r.y1) {
            uint8_t *a = p + (i * IE_TILE_SIZE + ex) * 4 + 3;
            *a = (uint8_t)(*a > 127 ? 255 : *a * 2);
        }
        if (cy && i >= r.x0 && i < r.x1) {
            uint8_t *a = p + (ey * IE_TILE_SIZE + i) * 4 + 3;
            *a = (uint8_t)(*a > 127 ? 255 : *a * 2);
        }
    }
    return true;
}

bool ie_doc_view_prepare(ie_doc *d, int level, int tx, int ty, int *budget) {
    const int l = -level;
    if (l < 0 || l >= d->nlevels) return true;
    view_level *v = &d->levels[l];
    if (tx < 0 || ty < 0 || tx >= v->nx || ty >= v->ny) return true;
    const size_t i = (size_t)ty * (size_t)v->nx + (size_t)tx;
    if (v->valid[i] == VIEW_VALID) return true;
    const tile_part whole = { 0, 0, IE_TILE_SIZE, IE_TILE_SIZE };
    if (l == 0) {
        const tile_part *part = v->valid[i] == VIEW_PART ? &v->stale[i] : NULL;
        if (*budget <= 0) return false;
        --*budget;
        const double spent = doc_filters_spent(d);
        if (!composite_tile(d, tx, ty, part)) return false;
        if (doc_filters_spent(d) - spent > 8.0) *budget = 0; /* slow filters: one tile in this frame */
    } else {
        for (int q = 0; q < 4; q++)
            if (!ie_doc_view_prepare(d, level + 1, tx * 2 + (q & 1), ty * 2 + (q >> 1), budget)) return false;
        const ie_tile_key k = ie_key(level, tx, ty);
        const tile_part *part = v->valid[i] == VIEW_PART ? &v->stale[i] : NULL;
        if (!ie_tile_store_get(d->view, k)) part = NULL;
        if (!(part ? ie_tile_store_build_part(d->view, k, part->x0, part->y0, part->x1, part->y1)
                   : ie_tile_store_build_parent(d->view, k)))
            return false;
        if (!fix_edge(d, l, tx, ty, part ? *part : whole)) return false;
    }
    v->valid[i] = VIEW_VALID;
    return true;
}

const uint8_t *ie_doc_view_tile(const ie_doc *d, int level, int tx, int ty) {
    const ie_tile *t = ie_tile_store_get(d->view, ie_key(level, tx, ty));
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

int ie_doc_min_level(const ie_doc *d) { return -(d->nlevels - 1); }

uint32_t ie_doc_view_version(const ie_doc *d, int level, int tx, int ty) {
    const int l = -level;
    if (l < 0 || l >= d->nlevels) return 0;
    const view_level *v = &d->levels[l];
    if (tx < 0 || ty < 0 || tx >= v->nx || ty >= v->ny) return 0;
    return v->version[(size_t)ty * (size_t)v->nx + (size_t)tx];
}

void ie_doc_set_view_channel(ie_doc *d, ie_channel ch) {
    if (d->space || ch == d->channel || (int)ch < 0 || ch >= IE_CH_COUNT) return;
    d->channel = ch;
    doc_invalidate_all(d);
}
ie_channel ie_doc_view_channel(const ie_doc *d) { return d->channel; }

/* ---- attachments ---- */

typedef struct extra_blob {
    int refs;
    size_t len;
    uint8_t data[];
} extra_blob;

static void extra_free(extra_list *l) {
    for (int i = 0; i < l->count; i++)
        if (--l->items[i].blob->refs == 0) free(l->items[i].blob);
    memset(l, 0, sizeof *l);
}

static int extra_find(const extra_list *l, const char *name) {
    for (int i = 0; i < l->count; i++)
        if (!strcmp(l->items[i].name, name)) return i;
    return -1;
}

/* Copy src with one entry replaced, added or (data NULL) removed. */
static bool extra_with(extra_list *dst, const extra_list *src, const char *name, const void *data, size_t len) {
    if (!name[0] || strlen(name) >= sizeof src->items[0].name) return false;
    const int at = extra_find(src, name);
    if (data && at < 0 && src->count == IE_DOC_MAX_ATTACHMENTS) return false;
    extra_blob *b = NULL;
    if (data) {
        b = (extra_blob *)malloc(sizeof *b + len + 1);
        if (!b) return false;
        b->refs = 1;
        b->len = len;
        if (len) memcpy(b->data, data, len);
        b->data[len] = 0;
    }
    memset(dst, 0, sizeof *dst);
    for (int i = 0; i < src->count; i++) {
        if (i == at) continue;
        dst->items[dst->count] = src->items[i];
        dst->items[dst->count++].blob->refs++;
    }
    if (b) {
        memcpy(dst->items[dst->count].name, name, strlen(name) + 1);
        dst->items[dst->count++].blob = b;
    }
    return true;
}

typedef struct extra_cmd {
    ie_doc *doc;
    extra_list other;
} extra_cmd;
static void extra_cmd_swap(void *p) {
    extra_cmd *c = (extra_cmd *)p;
    const extra_list t = c->doc->extra;
    c->doc->extra = c->other;
    c->other = t;
    c->doc->extra_version++;
}
static void extra_cmd_free(void *p) {
    extra_free(&((extra_cmd *)p)->other);
    free(p);
}
static const ie_undo_command EXTRA_CMD = { extra_cmd_swap, extra_cmd_swap, extra_cmd_free };

bool ie_doc_load_attachment(ie_doc *d, const char *name, const void *data, size_t len) {
    extra_list next;
    if (!extra_with(&next, &d->extra, name, data, len)) return false;
    extra_free(&d->extra);
    d->extra = next;
    d->extra_version++;
    return true;
}

bool doc_attachment_record(ie_doc *d, const char *name, const void *data, size_t len) {
    size_t have = 0;
    const void *cur = ie_doc_attachment(d, name, &have);
    if (cur ? data && have == len && !memcmp(cur, data, len) : !data) return true; /* no change */
    extra_cmd *c = (extra_cmd *)calloc(1, sizeof *c);
    if (!c) return false;
    c->doc = d;
    if (!extra_with(&c->other, &d->extra, name, data, len)) {
        free(c);
        return false;
    }
    if (!ie_undo_record_command(d->undo, &EXTRA_CMD, c)) return false;
    extra_cmd_swap(c);
    return true;
}

bool ie_doc_set_attachment(ie_doc *d, const char *name, const void *data, size_t len, const char *label) {
    if (doc_busy(d)) return false;
    size_t have = 0;
    const void *cur = ie_doc_attachment(d, name, &have);
    if (cur ? data && have == len && !memcmp(cur, data, len) : !data) return true; /* no change */
    ie_doc_commit_preview(d, NULL);
    ie_undo_begin(d->undo, label);
    const bool ok = doc_attachment_record(d, name, data, len);
    ie_undo_end(d->undo);
    return ok;
}

const void *ie_doc_attachment(const ie_doc *d, const char *name, size_t *len) {
    const int i = extra_find(&d->extra, name);
    if (len) *len = i < 0 ? 0 : d->extra.items[i].blob->len;
    return i < 0 ? NULL : d->extra.items[i].blob->data;
}
int ie_doc_attachment_count(const ie_doc *d) { return d->extra.count; }
const char *ie_doc_attachment_name(const ie_doc *d, int i) {
    return i >= 0 && i < d->extra.count ? d->extra.items[i].name : NULL;
}
uint32_t ie_doc_attachment_version(const ie_doc *d) { return d->extra_version; }

/* ---- document ---- */

bool ie_doc_size_ok(int64_t w, int64_t h) {
    return w >= 1 && h >= 1 && w <= IE_DOC_MAX_SIDE && h <= IE_DOC_MAX_SIDE && w * h <= IE_DOC_MAX_PIXELS;
}

void doc_size_free(view_size *v) {
    for (int l = 0; l < v->nlevels; l++) {
        free(v->levels[l].valid);
        free(v->levels[l].stale);
        free(v->levels[l].made);
        free(v->levels[l].version);
    }
    memset(v, 0, sizeof *v);
}

bool doc_size_make(view_size *v, int w, int h) {
    memset(v, 0, sizeof *v);
    if (!ie_doc_size_ok(w, h)) return false;
    v->w = w;
    v->h = h;
    v->nx = (w + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    v->ny = (h + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    int nx = v->nx, ny = v->ny;
    for (;;) {
        view_level *l = &v->levels[v->nlevels++];
        l->nx = nx;
        l->ny = ny;
        l->valid = (uint8_t *)calloc((size_t)nx * (size_t)ny, 1);
        l->version = (uint32_t *)calloc((size_t)nx * (size_t)ny, sizeof(uint32_t));
        l->stale = (tile_part *)calloc((size_t)nx * (size_t)ny, sizeof(tile_part));
        l->made = (uint8_t *)calloc((size_t)nx * (size_t)ny, 1);
        if (!l->valid || !l->version || !l->stale || !l->made) {
            doc_size_free(v);
            return false;
        }
        if (nx == 1 && ny == 1) return true;
        nx = (nx + 1) / 2;
        ny = (ny + 1) / 2;
    }
}

/* Exchange the document's size with *v. Cannot fail, so undo can use it. */
static void size_swap(ie_doc *d, view_size *v) {
    view_size old;
    old.w = d->w;
    old.h = d->h;
    old.nx = d->nx;
    old.ny = d->ny;
    old.nlevels = d->nlevels;
    memcpy(old.levels, d->levels, sizeof old.levels);
    d->w = v->w;
    d->h = v->h;
    d->nx = v->nx;
    d->ny = v->ny;
    d->nlevels = v->nlevels;
    memcpy(d->levels, v->levels, sizeof d->levels);
    *v = old;
}

ie_doc *ie_doc_new(int w, int h) {
    if (!ie_doc_size_ok(w, h)) return NULL;
    ie_composite_prepare();
    ie_doc *d = (ie_doc *)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->list.active = -1;
    d->view = ie_tile_store_new(IE_FMT_RGBA8);
    d->undo = ie_undo_new(UNDO_STEPS);
    if (!d->view || !d->undo) {
        ie_doc_free(d);
        return NULL;
    }
    view_size size;
    if (!doc_size_make(&size, w, h)) {
        ie_doc_free(d);
        return NULL;
    }
    size_swap(d, &size);
    doc_invalidate_all(d); /* hands out the first versions */
    ie_undo_set_budget(d->undo, UNDO_BUDGET);
    ie_undo_set_tile_listener(d->undo, on_undo_tile, d);
    d->saved_id = ie_undo_state_id(d->undo);
    return d;
}

void ie_doc_free(ie_doc *d) {
    if (!d) return;
    doc_record_forget(d);
    doc_fx_drop(d);
    doc_stroke_free(d);
    ie_undo_free(d->undo);
    list_free(&d->list);
    if (d->preview_open) list_free(&d->preview_before);
    doc_px_unref(d->sel);
    doc_px_unref(d->lift_px);
    for (int i = 0; i < ADJUST_SLOTS; i++) ie_adjust_free(d->adjust[i].prog);
    ie_tile_store_free(d->view);
    extra_free(&d->extra);
    space_free(d->space);
    doc_filters_free(d);
    doc_colours_free(d);
    for (int l = 0; l < d->nlevels; l++) {
        free(d->levels[l].valid);
        free(d->levels[l].stale);
        free(d->levels[l].made);
        free(d->levels[l].version);
    }
    free(d);
}

int ie_doc_width(const ie_doc *d) { return d->w; }
int ie_doc_height(const ie_doc *d) { return d->h; }
ie_format ie_doc_format(const ie_doc *d) { return d->fmt; }
int ie_doc_layer_count(const ie_doc *d) { return d->list.count; }
bool ie_doc_is_flat(const ie_doc *d) {
    /* Guides only help with editing; a flat file may go without them. */
    const int extras = d->extra.count - (extra_find(&d->extra, IE_GUIDES_ATTACHMENT) >= 0);
    if (d->space || d->list.count != 1 || extras > 0) return false;
    const layer_item *it = &d->list.items[0];
    const ie_layer_props *p = &it->props;
    return ie_channel_of_layer(p->name) == d->channel && it->kind == IE_LAYER_RASTER && !it->mask && !it->px->wide &&
           p->visible && p->opacity >= 1.0f && p->blend == IE_BLEND_NORMAL && !doc_styled(it) && !doc_has_filters(it);
}
int ie_doc_active(const ie_doc *d) { return d->list.active; }

static bool valid_index(const ie_doc *d, int i) { return i >= 0 && i < d->list.count; }

const ie_layer_props *ie_doc_layer(const ie_doc *d, int i) {
    return valid_index(d, i) ? &d->list.items[i].props : NULL;
}

const ie_tile_store *ie_doc_layer_store(const ie_doc *d, int i) {
    return valid_index(d, i) ? d->list.items[i].px->store : NULL;
}

void ie_doc_set_active(ie_doc *d, int i) {
    if (!valid_index(d, i) || doc_busy(d)) return;
    if (d->list.active != i) d->edit_mask = false;
    d->list.active = i;
    doc_unpick(d);
}

/* ---- structural undo ---- */

typedef struct list_cmd {
    ie_doc *doc;
    layer_list other; /* the list that is not in the document right now */
} list_cmd;

static void list_cmd_swap(void *p) {
    list_cmd *c = (list_cmd *)p;
    layer_list t = c->doc->list;
    c->doc->list = c->other;
    c->other = t;
    doc_invalidate_all(c->doc);
}

static void list_cmd_free(void *p) {
    list_cmd *c = (list_cmd *)p;
    list_free(&c->other);
    free(c);
}

static const ie_undo_command LIST_CMD = { list_cmd_swap, list_cmd_swap, list_cmd_free };

typedef struct size_cmd {
    ie_doc *doc;
    view_size other;
} size_cmd;

static void size_cmd_swap(void *p) {
    size_cmd *c = (size_cmd *)p;
    size_swap(c->doc, &c->other);
    /* The cached view was made for the other size. */
    ie_tile_store *empty = ie_tile_store_new(IE_FMT_RGBA8);
    if (empty) {
        ie_tile_store_free(c->doc->view);
        c->doc->view = empty;
    }
    doc_invalidate_all(c->doc); /* enough on its own if that failed */
}

static void size_cmd_free(void *p) {
    size_cmd *c = (size_cmd *)p;
    doc_size_free(&c->other);
    free(c);
}

bool doc_size_change(ie_doc *d, view_size *v) {
    static const ie_undo_command SIZE_CMD = { size_cmd_swap, size_cmd_swap, size_cmd_free };
    size_cmd *c = (size_cmd *)calloc(1, sizeof *c);
    if (!c) {
        doc_size_free(v);
        return false;
    }
    c->doc = d;
    c->other = *v;
    memset(v, 0, sizeof *v);
    if (!ie_undo_record_command(d->undo, &SIZE_CMD, c)) return false;
    size_cmd_swap(c);
    return true;
}

bool doc_busy(const ie_doc *d) { return d->stroke || d->lift_on; }
bool doc_unfit(const ie_doc *d) { return d->space || doc_busy(d); }

/* Start a structural edit. The current list goes into the history first, so
 * nothing can fail between changing the document and recording the change,
 * and doc_edit_abort brings that list back. */
bool doc_edit_begin(ie_doc *d, const char *label) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    list_cmd *c = (list_cmd *)calloc(1, sizeof *c);
    if (!c) return false;
    c->doc = d;
    if (!list_copy(&c->other, &d->list)) {
        free(c);
        return false;
    }
    ie_undo_begin(d->undo, label);
    if (ie_undo_record_command(d->undo, &LIST_CMD, c)) return true;
    ie_undo_cancel(d->undo);
    return false;
}

bool doc_edit_abort(ie_doc *d) {
    ie_undo_cancel(d->undo);
    return false;
}
bool doc_edit_commit(ie_doc *d) {
    ie_undo_end(d->undo);
    return true;
}

/* ---- canvas mode ---- */

ie_canvas_mode ie_doc_mode(const ie_doc *d) {
    return d->space ? IE_CANVAS_INFINITE : d->wrap ? IE_CANVAS_WRAP : IE_CANVAS_BOUNDED;
}

static void wrap_flip(void *p) {
    ie_doc *d = (ie_doc *)p;
    d->wrap = !d->wrap;
}

bool doc_do_set_wrap(ie_doc *d, bool on) {
    static const ie_undo_command FLIP = { wrap_flip, wrap_flip, NULL };
    if (doc_unfit(d)) return false;
    if (d->wrap == on) return true;
    if (d->list.count == 0) {
        d->wrap = on;
        return true;
    } /* still being built */
    ie_doc_commit_preview(d, NULL);
    ie_undo_begin(d->undo, on ? "Seamless on" : "Seamless off");
    if (!ie_undo_record_command(d->undo, &FLIP, d)) {
        ie_undo_cancel(d->undo);
        return false;
    }
    d->wrap = on;
    ie_undo_end(d->undo);
    return true;
}

/* ---- bits per channel ---- */

typedef struct recast {
    ie_tile_store *out;
    bool ok;
} recast;

static void recast_visit(ie_tile_key k, const ie_tile *t, void *user) {
    recast *r = (recast *)user;
    if (!r->ok) return;
    uint8_t *o = (uint8_t *)ie_tile_store_write(r->out, k);
    if (!o) {
        r->ok = false;
        return;
    }
    const ie_format to = ie_tile_store_format(r->out), from = ie_tile_format(t);
    const size_t row = IE_TILE_SIZE * ie_format_bpp(to), was = IE_TILE_SIZE * ie_format_bpp(from);
    for (size_t y = 0; y < IE_TILE_SIZE; y++)
        px_to(to, o + y * row, from, (const uint8_t *)ie_tile_data(t) + y * was, IE_TILE_SIZE, 0, (int)y);
}

/* Replaces the pixels of all layers. On failure the caller goes back. */
static bool recast_layers(ie_doc *d, ie_format fmt) {
    for (int i = 0; i < d->list.count; i++) {
        layer_item *it = &d->list.items[i];
        layer_px *px = doc_px_new(fmt);
        if (!px) return false;
        recast r = { px->store, doc_px_like(px, it->px) };
        ie_tile_store_foreach(it->px->store, recast_visit, &r);
        if (!r.ok) {
            doc_px_unref(px);
            return false;
        }
        doc_px_unref(it->px);
        it->px = px;
    }
    return true;
}

typedef struct format_cmd {
    ie_doc *doc;
    ie_format other;
} format_cmd;

static void format_swap(void *p) {
    format_cmd *c = (format_cmd *)p;
    const ie_format t = c->doc->fmt;
    c->doc->fmt = c->other;
    c->other = t;
}

static void format_tables(ie_format fmt) {
    if (fmt != IE_FMT_RGBA16) return;
    (void)ie_srgb16_to_linear_table();
    (void)ie_linear_to_srgb16(0.5f);
}

bool doc_do_set_format(ie_doc *d, ie_format fmt) {
    static const ie_undo_command SWAP = { format_swap, format_swap, free };
    if (!colour_format(fmt) || doc_busy(d)) return false;
    if (d->fmt == fmt) return true;
    format_tables(fmt);
    if (d->list.count == 0) {
        d->fmt = fmt;
        return true;
    }
    format_cmd *c = (format_cmd *)malloc(sizeof *c);
    if (!c) return false;
    c->doc = d;
    c->other = d->fmt;
    if (!doc_edit_begin(d, fmt == IE_FMT_RGBA32F  ? "32 bits per channel"
                           : fmt == IE_FMT_RGBA16 ? "16 bits per channel"
                                                  : "8 bits per channel")) {
        free(c);
        return false;
    }
    if (!ie_undo_record_command(d->undo, &SWAP, c)) return doc_edit_abort(d);
    d->fmt = fmt;
    if (!recast_layers(d, fmt)) return doc_edit_abort(d);
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_load_format(ie_doc *d, ie_format fmt) {
    if (!colour_format(fmt)) return false;
    if (d->fmt == fmt) return true;
    format_tables(fmt);
    if (!recast_layers(d, fmt)) return false;
    d->fmt = fmt;
    doc_invalidate_all(d);
    return true;
}

/* ---- layer operations ---- */

bool doc_px_fill(const ie_doc *d, layer_px *px, int x0, int y0, int w, int h, ie_format from, const void *data) {
    if (d->space) return space_fill_store((ie_doc *)d, px, x0, y0, w, h, from, data);
    const uint8_t *src = (const uint8_t *)data;
    const ie_format fmt = ie_tile_store_format(px->store);
    const size_t bpp = ie_format_bpp(fmt), sb = ie_format_bpp(from);
    const int64_t x1 = (int64_t)x0 + w, y1 = (int64_t)y0 + h;
    bool wide = false;
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ty * IE_TILE_SIZE < y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); tx * IE_TILE_SIZE < x1; tx++) {
            const int64_t ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int64_t ax = ox > x0 ? ox : x0, ay = oy > y0 ? oy : y0;
            const int64_t bx = ox + IE_TILE_SIZE < x1 ? ox + IE_TILE_SIZE : x1;
            const int64_t by = oy + IE_TILE_SIZE < y1 ? oy + IE_TILE_SIZE : y1;
            bool any = false;
            for (int64_t y = ay; y < by && !any; y++) {
                const uint8_t *s = src + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * sb;
                for (int64_t x = ax; x < bx && !any; x++, s += sb) any = px_filled(s, sb);
            }
            if (!any) continue; /* keep empty space sparse */
            uint8_t *dst = (uint8_t *)ie_tile_store_write(px->store, ie_key(0, tx, ty));
            if (!dst) return false;
            for (int64_t y = ay; y < by; y++)
                px_to(fmt, dst + ((size_t)(y - oy) * IE_TILE_SIZE + (size_t)(ax - ox)) * bpp, from,
                      src + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * sb, (size_t)(bx - ax), (int)(ax - ox),
                      (int)(y - oy));
            wide |= ax < 0 || ay < 0 || bx > d->w || by > d->h;
        }
    }
    if (wide) px->wide = doc_px_outside(d, px);
    return true;
}

int doc_insert_place(const ie_doc *d, int *depth) {
    const int a = d->list.active;
    *depth = 0;
    if (a < 0) return 0;
    const layer_item *it = &d->list.items[a];
    *depth = it->depth;
    /* Not between a layer and what is clipped to it. */
    const int base = ie_doc_clip_base(d, a);
    if (it->kind != IE_LAYER_GROUP || it->depth >= IE_DOC_MAX_DEPTH) return doc_clip_top(d, base < 0 ? a : base) + 1;
    ++*depth;
    return a;
}

bool doc_insert(ie_doc *d, const layer_item *it, int at, const char *label) {
    if (!doc_edit_begin(d, label)) return false;
    doc_unpick(d);
    if (!doc_list_insert(&d->list, at, it)) return doc_edit_abort(d);
    d->list.active = at;
    d->edit_mask = false;
    doc_invalidate_entry(d, at);
    return doc_edit_commit(d);
}

bool doc_do_add_layer(ie_doc *d, const char *name) {
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_RASTER, name);
    if (doc_insert(d, &it, doc_insert_place(d, &it.depth), "Add layer")) return true;
    doc_px_unref(px);
    return false;
}

/* sRGB pixels in the document's own numbers and format. */
static void *srgb_in(ie_doc *d, int w, int h, const uint8_t *rgba) {
    const size_t n = (size_t)w, bpp = ie_format_bpp(d->fmt);
    uint8_t *px = (uint8_t *)malloc(n * (size_t)h * bpp);
    for (size_t y = 0; px && y < (size_t)h; y++) doc_in_srgb(d, IE_CH_COLOUR, px + y * n * bpp, rgba + y * n * 4, n);
    return px;
}

bool ie_doc_add_image_layer(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t *rgba) {
    if (!rgba || !doc_managed(d, ie_channel_of_layer(name)) || !ie_doc_size_ok(w, h))
        return ie_doc_add_image_layer_px(d, name, x, y, w, h, IE_FMT_RGBA8, rgba);
    void *px = srgb_in(d, w, h, rgba);
    const bool ok = px && ie_doc_add_image_layer_px(d, name, x, y, w, h, d->fmt, px);
    free(px);
    return ok;
}

bool ie_doc_add_image_layer_px(ie_doc *d, const char *name, int x, int y, int w, int h, ie_format fmt,
                               const void *data) {
    if (!data || !colour_format(fmt) || !ie_doc_size_ok(w, h)) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_RASTER, name);
    if (doc_px_fill(d, px, x, y, w, h, fmt, data) && doc_insert(d, &it, doc_insert_place(d, &it.depth), "Import layer"))
        return true;
    doc_px_unref(px);
    return false;
}

bool ie_doc_load_layer(ie_doc *d, const ie_layer_props *pin, int x, int y, int w, int h, const uint8_t *rgba) {
    return ie_doc_load_entry(d, IE_LAYER_RASTER, 0, pin, x, y, w, h, rgba);
}

bool doc_push_layer(ie_doc *d, const ie_layer_props *pin, ie_tile_store *take) {
    layer_px *px = (layer_px *)calloc(1, sizeof *px);
    if (!px) return false;
    px->refs = 1;
    px->store = take;
    layer_item it = doc_item_new(px, IE_LAYER_RASTER, "");
    it.props = doc_clean_props(pin);
    if (!doc_list_insert(&d->list, d->list.count, &it)) {
        free(px);
        return false;
    }
    d->list.active = d->list.count - 1;
    doc_invalidate_all(d);
    return true;
}

bool ie_doc_load_solid_layer(ie_doc *d, const char *name, const uint8_t rgba[4]) {
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    bool ok = true;
    const size_t bpp = ie_format_bpp(d->fmt);
    uint8_t one[PX_MOST];
    ie_rgba_convert(d->fmt, one, IE_FMT_RGBA8, rgba, 1);
    if (rgba[3]) {
        /* Edge tiles stay transparent outside the canvas. */
        for (int ty = 0; ok && ty < d->ny; ty++) {
            for (int tx = 0; ok && tx < d->nx; tx++) {
                uint8_t *p = (uint8_t *)ie_tile_store_write(px->store, ie_key(0, tx, ty));
                if (!p) {
                    ok = false;
                    break;
                }
                int mw = d->w - tx * IE_TILE_SIZE, mh = d->h - ty * IE_TILE_SIZE;
                if (mw > IE_TILE_SIZE) mw = IE_TILE_SIZE;
                if (mh > IE_TILE_SIZE) mh = IE_TILE_SIZE;
                for (int y = 0; y < mh; y++)
                    for (int x = 0; x < mw; x++) memcpy(p + ((size_t)y * IE_TILE_SIZE + (size_t)x) * bpp, one, bpp);
            }
        }
    }
    const layer_item it = doc_item_new(px, IE_LAYER_RASTER, name);
    if (ok && doc_list_insert(&d->list, d->list.count, &it)) {
        d->list.active = d->list.count - 1;
        doc_invalidate_all(d);
        return true;
    }
    doc_px_unref(px);
    return false;
}

bool doc_do_delete_layer(ie_doc *d, int i) {
    if (!valid_index(d, i)) return false;
    const int lo = ie_doc_layer_first(d, i), n = i - lo + 1;
    if (d->list.count <= n) return false;
    if (!doc_edit_begin(d, d->list.items[i].kind == IE_LAYER_GROUP ? "Delete group" : "Delete layer")) return false;
    const int top = doc_clip_top(d, i);
    for (int k = i + 1; k <= top; k++) /* released, not clipped to whatever comes next */
        if (d->list.items[k].depth == d->list.items[i].depth) d->list.items[k].props.clip = false;
    if (top > i)
        doc_invalidate_all(d);
    else
        doc_invalidate_entry(d, i);
    for (int k = i; k >= lo; k--) doc_list_remove(&d->list, k);
    if (d->list.active > i)
        d->list.active -= n;
    else if (d->list.active >= lo)
        d->list.active = lo < d->list.count ? lo : d->list.count - 1;
    d->edit_mask = false;
    return doc_edit_commit(d);
}

static void share_visit(ie_tile_key k, const ie_tile *t, void *user) {
    ie_tile_unref(ie_tile_store_swap((ie_tile_store *)user, k, ie_tile_ref((ie_tile *)t)));
}

/* Tiles are shared until one of the two changes. */
static layer_px *px_copy(const layer_px *src) {
    layer_px *px = doc_px_new(ie_tile_store_format(src->store));
    if (!px) return NULL;
    ie_tile_store_foreach(src->store, share_visit, px->store);
    px->wide = src->wide;
    px->outside = src->outside;
    set_recipe(px, src->recipe);
    if (ie_tile_store_count(px->store) == ie_tile_store_count(src->store)) return px;
    doc_px_unref(px);
    return NULL;
}

bool doc_duplicate_entry(ie_doc *d, int i) {
    const int lo = ie_doc_layer_first(d, i), n = i - lo + 1;
    const int at = doc_clip_top(d, i) + 1;
    for (int k = 0; k < n; k++) {
        layer_item it = d->list.items[lo + k];
        layer_px *mask = it.mask;
        it.picked = false;
        it.px = px_copy(it.px);
        if (!it.px) return false;
        if (mask && !(it.mask = px_copy(mask))) {
            doc_px_unref(it.px);
            return false;
        }
        if (it.text) it.text->refs++;
        if (it.shape) it.shape->refs++;
        const char suffix[] = " copy";
        if (k == n - 1 && strlen(it.props.name) + sizeof suffix <= sizeof it.props.name) strcat(it.props.name, suffix);
        if (!doc_list_insert(&d->list, at + k, &it)) {
            doc_item_unref(&it);
            return false;
        }
    }
    return true;
}

bool doc_do_duplicate_layer(ie_doc *d, int i) {
    if (!valid_index(d, i)) return false;
    const int n = i - ie_doc_layer_first(d, i) + 1;
    const int at = doc_clip_top(d, i) + 1;
    if (d->list.count + n > IE_DOC_MAX_LAYERS || !doc_edit_begin(d, "Duplicate layer")) return false;
    doc_unpick(d);
    if (!doc_duplicate_entry(d, i)) return doc_edit_abort(d);
    d->list.active = at + n - 1;
    d->edit_mask = false;
    doc_invalidate_entry(d, at + n - 1);
    return doc_edit_commit(d);
}

bool doc_do_move_layer(ie_doc *d, int from, int to) {
    if (!valid_index(d, from) || !valid_index(d, to) || from == to) return false;
    if (to == from + 1 || to == from - 1) return ie_doc_move_layer_step(d, from, to > from);
    for (int i = 0; i < d->list.count; i++)
        if (d->list.items[i].kind == IE_LAYER_GROUP) return false;
    if (!doc_edit_begin(d, "Move layer")) return false;
    layer_item it = d->list.items[from];
    if (doc_has_clips(d))
        doc_invalidate_all(d);
    else
        doc_invalidate_entry(d, from);
    if (from < to)
        memmove(d->list.items + from, d->list.items + from + 1, (size_t)(to - from) * sizeof it);
    else
        memmove(d->list.items + to + 1, d->list.items + to, (size_t)(from - to) * sizeof it);
    d->list.items[to] = it;
    if (d->list.active == from)
        d->list.active = to;
    else if (from < to && d->list.active > from && d->list.active <= to)
        d->list.active--;
    else if (from > to && d->list.active >= to && d->list.active < from)
        d->list.active++;
    return doc_edit_commit(d);
}

typedef struct merge_ctx {
    ie_doc *d;
    ie_tile_store *out;
    const ie_tile_store *upper;
    ie_layer_props up, lo;
    ie_channel channel;
    bool ok;
} merge_ctx;

static void merge_visit(ie_tile_key k, const ie_tile *lower, void *user) {
    merge_ctx *m = (merge_ctx *)user;
    const ie_tile *upper = m->up.visible ? ie_tile_store_get(m->upper, k) : NULL;
    if (ie_tile_store_get(m->out, k)) return; /* done in the first pass */
    if (!upper && m->lo.opacity >= 1.0f) {
        share_visit(k, lower, m->out);
        if (!ie_tile_store_get(m->out, k)) m->ok = false;
        return;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(m->out, k);
    if (!out) {
        m->ok = false;
        return;
    }
    const ie_tile *lt = lower;
    const ie_channel ch = m->channel;
    const ie_format fmt = m->d->fmt;
    float acc[IE_TILE_SIZE * 4], src[IE_TILE_SIZE * 4];
    for (size_t y = 0; y < IE_TILE_SIZE; y++) {
        const size_t row = y * IE_TILE_SIZE * ie_format_bpp(fmt);
        memset(acc, 0, sizeof acc);
        if (lt) {
            doc_to_f32(m->d, ch, fmt, src, (const uint8_t *)ie_tile_data(lt) + row, IE_TILE_SIZE);
            ie_composite_span(acc, src, IE_TILE_SIZE, IE_BLEND_NORMAL, m->lo.opacity);
        }
        if (upper) {
            doc_to_f32(m->d, ch, fmt, src, (const uint8_t *)ie_tile_data(upper) + row, IE_TILE_SIZE);
            doc_blend_row(m->d, acc, src, IE_TILE_SIZE, m->up.blend, m->up.opacity, doc_mix_encoded(m->d, ch), (int)y);
        }
        doc_from_f32(m->d, ch, fmt, out + row, acc, IE_TILE_SIZE);
    }
}

static void merge_visit_upper(ie_tile_key k, const ie_tile *upper, void *user) {
    merge_ctx *m = (merge_ctx *)user;
    (void)upper;
    if (!ie_tile_store_get(m->out, k)) merge_visit(k, NULL, user);
}

typedef struct cover_ctx {
    const ie_tile_store *lower;
    bool ok;
} cover_ctx;

static void cover_visit(ie_tile_key k, const ie_tile *upper, void *user) {
    cover_ctx *c = (cover_ctx *)user;
    if (!c->ok) return;
    const size_t bpp = ie_format_bpp(ie_tile_format(upper));
    const uint8_t *u = (const uint8_t *)ie_tile_data(upper);
    const ie_tile *lt = ie_tile_store_get(c->lower, k);
    const uint8_t *l = lt ? (const uint8_t *)ie_tile_data(lt) : NULL;
    for (size_t i = 0; i < IE_TILE_PIXELS && c->ok; i++)
        if (px_filled(u + i * bpp, bpp) && (!l || !px_opaque(l + i * bpp, bpp))) c->ok = false;
}

static bool plain_effects(const ie_style *s) {
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        const ie_style_item *t = &s->item[k];
        if (t->on && (t->blend != IE_BLEND_NORMAL || (k == IE_STYLE_BEVEL && t->shade_blend != IE_BLEND_NORMAL)))
            return false;
    }
    return true;
}

bool ie_doc_can_merge_down(const ie_doc *d, int i) {
    if (!valid_index(d, i) || i < 1) return false;
    const layer_item *up = &d->list.items[i], *lo = &d->list.items[i - 1];
    if (!lo->props.visible || up->depth != lo->depth) return false;
    if (up->kind == IE_LAYER_GROUP || lo->kind == IE_LAYER_GROUP || lo->kind == IE_LAYER_ADJUST) return false;
    if (ie_doc_layer_channel(d, i) != ie_doc_layer_channel(d, i - 1)) return false;
    if (doc_clip_top(d, i) > i) return false; /* what is clipped to it would show in more places */
    if (doc_has_filters(lo) && up->props.visible && up->props.blend != IE_BLEND_NORMAL) return false;
    const int base = ie_doc_clip_base(d, i);
    if (base == i - 1) return true; /* clipped to it: the result is the lower layer with other colours */
    if (base < 0 && up->props.visible && ie_doc_clip_base(d, i - 1) >= 0) return false;
    /* Effects that blend also react to what is below. */
    if (i > 1 && ((up->props.visible && doc_styled(up) && !plain_effects(&up->props.style)) ||
                  (doc_styled(lo) && !plain_effects(&lo->props.style))))
        return false;
    if (up->kind == IE_LAYER_ADJUST && i > 1 && up->props.visible)
        return false;                              /* it also changes what is further below */
    if (i == 1 || !up->props.visible) return true; /* nothing below, or nothing to add */
    if (lo->props.blend != IE_BLEND_NORMAL) return false;
    if (up->props.blend == IE_BLEND_NORMAL) return true;
    /* Other modes also react to what shows through the lower layer. */
    cover_ctx c = { lo->px->store, lo->props.opacity >= 1.0f && !lo->mask };
    ie_tile_store_foreach(up->px->store, cover_visit, &c);
    return c.ok;
}

bool doc_do_merge_down(ie_doc *d, int i) {
    if (!valid_index(d, i) || i < 1) return false;
    ie_doc_commit_preview(d, NULL);
    if (!ie_doc_can_merge_down(d, i)) return false;
    const layer_item *up = &d->list.items[i], *lo = &d->list.items[i - 1];
    layer_px *px;
    if (up->mask || lo->mask || up->kind == IE_LAYER_ADJUST || up->props.clip || up->props.blend == IE_BLEND_DISSOLVE ||
        lo->props.blend == IE_BLEND_DISSOLVE || doc_styled(up) || doc_styled(lo) || doc_has_filters(up) ||
        doc_has_filters(lo) || (d->space && d->srgb_mix)) {
        px = doc_compose_px(d, i - 1, i + 1, false, ie_doc_layer_channel(d, i - 1));
        if (!px) return false;
        goto replace;
    }
    px = doc_px_new(d->fmt);
    if (!px) return false;
    px->wide = up->px->wide || lo->px->wide;
    merge_ctx m;
    memset(&m, 0, sizeof m);
    m.channel = ie_doc_layer_channel(d, i - 1);
    m.d = d;
    m.out = px->store;
    m.upper = up->px->store;
    m.up = up->props;
    m.lo = lo->props;
    m.ok = true;
    if (d->space)
        m.ok = space_merge(d, lo, up, px->store);
    else {
        ie_tile_store_foreach(lo->px->store, merge_visit, &m);
        if (m.up.visible) ie_tile_store_foreach(up->px->store, merge_visit_upper, &m);
    }
    if (!m.ok) {
        doc_px_unref(px);
        return false;
    }
replace:
    if (!doc_edit_begin(d, "Merge down")) {
        doc_px_unref(px);
        return false;
    }
    doc_invalidate_entry(d, i);
    layer_item *into = &d->list.items[i - 1];
    ie_tile_store_foreach(px->store, invalidate_visit, d);
    doc_px_unref(into->px);
    doc_px_unref(into->mask);
    doc_text_unref(into->text);
    doc_shape_unref(into->shape);
    into->px = px;
    into->mask = NULL;
    into->text = NULL;
    into->shape = NULL;
    into->kind = IE_LAYER_RASTER;
    into->props.opacity = 1.0f;
    memset(&into->props.style, 0, sizeof into->props.style); /* they are in the pixels now */
    memset(&into->props.filters, 0, sizeof into->props.filters);
    d->edit_mask = false;
    doc_list_remove(&d->list, i);
    d->list.active = i - 1;
    return doc_edit_commit(d);
}

static bool props_equal(const ie_layer_props *a, const ie_layer_props *b) {
    return strcmp(a->name, b->name) == 0 && a->opacity == b->opacity && a->visible == b->visible &&
           a->blend == b->blend && a->mask_off == b->mask_off && a->pass_through == b->pass_through &&
           a->clip == b->clip && memcmp(&a->adjust, &b->adjust, sizeof a->adjust) == 0 &&
           memcmp(&a->style, &b->style, sizeof a->style) == 0 &&
           memcmp(&a->filters, &b->filters, sizeof a->filters) == 0;
}

static void apply_props(ie_doc *d, int i, const ie_layer_props *p) {
    ie_layer_props *cur = &d->list.items[i].props, look = *p;
    memcpy(look.name, cur->name, sizeof look.name);
    const bool same = props_equal(&look, cur);
    const ie_channel was = ie_doc_layer_channel(d, i);
    const bool clip = cur->clip;
    const bool restyled = memcmp(&cur->style, &p->style, sizeof cur->style) != 0 ||
                          memcmp(&cur->filters, &p->filters, sizeof cur->filters) != 0;
    *cur = *p;
    const bool moved = was != ie_doc_layer_channel(d, i);
    /* These can also change what other layers are clipped to. */
    if (clip != p->clip || restyled || (moved && doc_has_clips(d)))
        doc_invalidate_all(d);
    else if (!same || moved)
        doc_invalidate_entry(d, i);
}

bool doc_do_set_props(ie_doc *d, int i, const ie_layer_props *pin, const char *label) {
    if (!valid_index(d, i)) return false;
    ie_layer_props p = doc_clean_props(pin);
    if (props_equal(&p, &d->list.items[i].props)) return true;
    if (!doc_edit_begin(d, label ? label : "Layer properties")) return false;
    apply_props(d, i, &p);
    return doc_edit_commit(d);
}

bool ie_doc_previewing(const ie_doc *d) { return d->preview_open; }

bool doc_preview_begin(ie_doc *d, const char *label) {
    if (doc_busy(d)) return false;
    if (d->preview_open && label && d->preview_label != label) ie_doc_commit_preview(d, NULL);
    if (d->preview_open) return true;
    if (!list_copy(&d->preview_before, &d->list)) return false;
    d->preview_open = true;
    d->preview_label = label;
    return true;
}

bool ie_doc_preview_props(ie_doc *d, int i, const ie_layer_props *pin) {
    if (!valid_index(d, i) || doc_busy(d)) return false;
    ie_layer_props p = doc_clean_props(pin);
    if (props_equal(&p, &d->list.items[i].props)) return true;
    if (!doc_preview_begin(d, NULL)) return false;
    apply_props(d, i, &p);
    return true;
}

void doc_preview_cancel(ie_doc *d) {
    if (!d->preview_open) return;
    layer_list t = d->list;
    d->list = d->preview_before;
    memset(&d->preview_before, 0, sizeof d->preview_before);
    d->preview_open = false;
    list_free(&t);
    doc_invalidate_all(d);
}

void doc_do_commit_preview(ie_doc *d, const char *label) {
    if (!d->preview_open) return;
    if (d->fx) {
        doc_fx_drop(d);
        return;
    } /* only ie_fx_apply keeps a filter */
    bool same = d->preview_before.count == d->list.count;
    for (int i = 0; same && i < d->list.count; i++)
        same = props_equal(&d->preview_before.items[i].props, &d->list.items[i].props) &&
               d->preview_before.items[i].px == d->list.items[i].px &&
               d->preview_before.items[i].mask == d->list.items[i].mask;
    layer_list before = d->preview_before;
    memset(&d->preview_before, 0, sizeof d->preview_before);
    d->preview_open = false;
    if (same) {
        list_free(&before);
        return;
    }
    /* Go back, record that state, then apply the new one. If recording fails
     * the document simply stays as it was. */
    layer_list after = d->list;
    if (before.count == after.count) before.active = after.active;
    if (!label) label = d->preview_label;
    d->list = before;
    if (doc_edit_begin(d, label ? label : "Layer properties")) {
        layer_list t = d->list;
        d->list = after;
        after = t;
        doc_edit_commit(d);
    } else
        doc_invalidate_all(d);
    list_free(&after);
}

/* ---- layers made by a model ---- */

bool ie_doc_add_generated(ie_doc *d, const ie_generated *g, int count, bool hide_others, const char *label) {
    if (count < 1 || doc_unfit(d) || d->list.count + count > IE_DOC_MAX_LAYERS || !doc_edit_begin(d, label))
        return false;
    int depth, at = doc_insert_place(d, &depth);
    if (hide_others) { /* inside a group it would be hidden along with the group */
        for (int i = 0; i < d->list.count; i++)
            if (d->list.items[i].depth == 0) d->list.items[i].props.visible = false;
        at = d->list.count;
        depth = 0;
    }
    for (int i = 0; i < count; i++) {
        layer_px *px = doc_px_new(d->fmt);
        if (!px) return doc_edit_abort(d);
        layer_item it = doc_item_new(px, IE_LAYER_RASTER, g[i].name);
        it.props.visible = !g[i].hidden;
        it.depth = depth;
        /* What was made from the normal map stays in the normal map. */
        if (d->channel != IE_CH_COLOUR && ie_channel_plain_name(it.props.name) == it.props.name)
            ie_channel_layer_name(it.props.name, sizeof it.props.name, d->channel, g[i].name);
        const bool own = doc_managed(d, ie_channel_of_layer(it.props.name)) && ie_doc_size_ok(g[i].w, g[i].h);
        void *conv = own ? srgb_in(d, g[i].w, g[i].h, g[i].rgba) : NULL;
        const bool filled = (!own || conv) && doc_px_fill(d, px, g[i].x, g[i].y, g[i].w, g[i].h,
                                                          own ? d->fmt : IE_FMT_RGBA8, own ? conv : g[i].rgba);
        free(conv);
        if (!filled || !set_recipe(px, g[i].recipe) || !doc_list_insert(&d->list, at + i, &it)) {
            doc_px_unref(px);
            return doc_edit_abort(d);
        }
    }
    d->list.active = at + count - 1;
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

const char *ie_doc_layer_recipe(const ie_doc *d, int i) {
    return valid_index(d, i) ? d->list.items[i].px->recipe : NULL;
}
bool ie_doc_load_recipe(ie_doc *d, int i, const char *recipe) {
    return valid_index(d, i) && set_recipe(d->list.items[i].px, recipe);
}
bool ie_doc_local_only(const ie_doc *d) { return d->local_only; }
void ie_doc_set_local_only(ie_doc *d, bool on) { d->local_only = on; }
double ie_doc_dpi(const ie_doc *d) { return d->dpi; }
void ie_doc_set_dpi(ie_doc *d, double dpi) {
    /* Files that count in metres come out as 299.9994. */
    const double whole = floor(dpi + 0.5);
    if (fabs(dpi - whole) < 0.02) dpi = whole;
    d->dpi = dpi >= 1 && dpi <= IE_DOC_MAX_DPI ? dpi : 0;
}

bool ie_doc_srgb_blending(const ie_doc *d) { return d->srgb_mix; }
void ie_doc_set_srgb_blending(ie_doc *d, bool on) {
    if (d->srgb_mix == on) return;
    d->srgb_mix = on;
    doc_invalidate_all(d);
}

/* ---- history ---- */

bool ie_doc_undo(ie_doc *d) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    return ie_undo_undo(d->undo);
}

bool ie_doc_redo(ie_doc *d) {
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    return ie_undo_redo(d->undo);
}

bool ie_doc_can_undo(const ie_doc *d) { return d->preview_open || ie_undo_depth(d->undo) > 0; }
bool ie_doc_can_redo(const ie_doc *d) { return !d->preview_open && ie_undo_redo_depth(d->undo) > 0; }
const char *ie_doc_undo_label(const ie_doc *d) {
    return d->preview_open && d->preview_label ? d->preview_label : ie_undo_label(d->undo);
}

bool ie_doc_modified(const ie_doc *d) {
    return d->stroke || d->preview_open || ie_undo_state_id(d->undo) != d->saved_id ||
           d->local_only != d->saved_local_only || d->dpi != d->saved_dpi || d->srgb_mix != d->saved_srgb_mix;
}

void ie_doc_mark_saved(ie_doc *d) {
    ie_doc_commit_preview(d, NULL);
    d->saved_id = ie_undo_state_id(d->undo);
    d->saved_local_only = d->local_only;
    d->saved_dpi = d->dpi;
    d->saved_srgb_mix = d->srgb_mix;
}

ie_doc_state ie_doc_state_now(const ie_doc *d) {
    ie_doc_state s;
    s.id = ie_undo_state_id(d->undo);
    s.dpi = d->dpi;
    s.local_only = d->local_only;
    return s;
}

bool ie_doc_state_is(const ie_doc *d, const ie_doc_state *s) {
    return ie_undo_state_id(d->undo) == s->id && d->local_only == s->local_only && d->dpi == s->dpi;
}

void ie_doc_mark_saved_as(ie_doc *d, const ie_doc_state *s) {
    d->saved_id = s->id;
    d->saved_local_only = s->local_only;
    d->saved_dpi = s->dpi;
}

void ie_doc_mark_unsaved(ie_doc *d) { d->saved_id = UINT64_MAX; }

void ie_doc_set_undo_budget(ie_doc *d, size_t bytes) { ie_undo_set_budget(d->undo, bytes); }

/* ---- snapshots ----
 * Only the count of references to a tile can be changed from two threads. The
 * counts of layers, texts and attachments cannot, so those are copied. */

static bool item_copy(layer_list *l, const layer_item *from) {
    layer_item it = *from;
    it.text = NULL;
    it.shape = NULL;
    it.mask = NULL;
    it.px = px_copy(from->px);
    bool ok = it.px != NULL;
    if (ok && from->mask) ok = (it.mask = px_copy(from->mask)) != NULL;
    if (ok && from->text && (ok = (it.text = (layer_text *)malloc(sizeof *it.text)) != NULL)) {
        *it.text = *from->text;
        it.text->refs = 1;
    }
    if (ok && from->shape) ok = (it.shape = doc_shape_new(&from->shape->s)) != NULL;
    if (ok && doc_list_insert(l, l->count, &it)) return true;
    doc_item_unref(&it);
    return false;
}

ie_doc *ie_doc_snapshot(const ie_doc *d) {
    if (d->stroke) return NULL;
    ie_doc *c = d->space ? ie_doc_new_infinite(d->paper) : ie_doc_new(d->w, d->h);
    if (!c) return NULL;
    c->fmt = d->fmt;
    c->profile = ie_profile_ref(d->profile);
    c->wrap = d->wrap;
    c->channel = d->channel;
    c->dpi = d->dpi;
    c->local_only = d->local_only;
    c->cam = d->cam;
    bool ok = !d->space || space_clone(c->space, d->space);
    const layer_list *from = d->preview_open ? &d->preview_before : &d->list;
    for (int i = 0; ok && i < from->count; i++) ok = item_copy(&c->list, &from->items[i]);
    c->list.active = from->active;
    for (int i = 0; ok && i < d->extra.count; i++)
        ok = ie_doc_load_attachment(c, d->extra.items[i].name, d->extra.items[i].blob->data,
                                    d->extra.items[i].blob->len);
    if (!ok) {
        ie_doc_free(c);
        return NULL;
    }
    doc_invalidate_all(c);
    ie_doc_mark_saved(c);
    /* Fill the tables that encoding shares with other threads now, on this one. */
    for (int i = 0; i < c->list.count; i++)
        if (c->list.items[i].kind == IE_LAYER_ADJUST) ie_adjust_free(ie_adjust_prepare(&c->list.items[i].props.adjust));
    (void)ie_io_crc32(c->paper, 0);
    if (c->fmt == IE_FMT_RGBA16) {
        (void)ie_srgb16_to_linear_table();
        (void)ie_linear_to_srgb16(0.5f);
    }
    return c;
}

/* ---- reading the result ---- */

bool ie_doc_pick(ie_doc *d, int x, int y, uint8_t rgba[4]) {
    if (d->space) return space_pick(d, x, y, rgba);
    if (d->wrap) {
        x = (int)ie_floormod(x, d->w);
        y = (int)ie_floormod(y, d->h);
    }
    if (x < 0 || y < 0 || x >= d->w || y >= d->h) return false;
    if (!doc_plain_view(d, d->channel)) { /* the colour itself, not how it is shown */
        ie_tile *own = ie_tile_new(d->fmt);
        if (!own) return false;
        const size_t at = (size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(x % IE_TILE_SIZE);
        const uint8_t *px = (const uint8_t *)ie_tile_data(own);
        if (d->list.count && doc_compose(d, 0, d->list.count, ie_key(0, x / IE_TILE_SIZE, y / IE_TILE_SIZE), true,
                                         d->channel, false, d->fmt, (void *)(uintptr_t)px))
            doc_out_srgb(d, d->channel, IE_FMT_RGBA8, rgba, d->fmt, px + at * ie_format_bpp(d->fmt), 1, x, y);
        else
            memset(rgba, 0, 4);
        ie_tile_unref(own);
        return true;
    }
    int budget = 1;
    if (!ie_doc_view_prepare(d, 0, x / IE_TILE_SIZE, y / IE_TILE_SIZE, &budget)) return false;
    const uint8_t *t = ie_doc_view_tile(d, 0, x / IE_TILE_SIZE, y / IE_TILE_SIZE);
    if (t)
        memcpy(rgba, t + ((size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(x % IE_TILE_SIZE)) * 4, 4);
    else
        memset(rgba, 0, 4);
    return true;
}

bool ie_doc_flatten(ie_doc *d, uint8_t *rgba) {
    if (!doc_managed(d, d->channel)) return ie_doc_flatten_px(d, IE_FMT_RGBA8, rgba);
    const size_t bpp = ie_format_bpp(d->fmt);
    ie_tile *t = ie_tile_new(d->fmt);
    if (!t) return false;
    const uint8_t *px = (const uint8_t *)ie_tile_data(t);
    for (int ty = 0; ty < d->ny; ty++)
        for (int tx = 0; tx < d->nx; tx++) {
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int w = d->w - ox < IE_TILE_SIZE ? d->w - ox : IE_TILE_SIZE;
            const bool any = d->list.count && doc_compose(d, 0, d->list.count, ie_key(0, tx, ty), true, d->channel,
                                                          false, d->fmt, (void *)(uintptr_t)px);
            for (int y = 0; y < IE_TILE_SIZE && oy + y < d->h; y++) {
                uint8_t *o = rgba + ((size_t)(oy + y) * (size_t)d->w + (size_t)ox) * 4;
                if (any)
                    doc_out_srgb(d, d->channel, IE_FMT_RGBA8, o, d->fmt, px + (size_t)y * IE_TILE_SIZE * bpp, (size_t)w,
                                 0, y);
                else
                    memset(o, 0, (size_t)w * 4);
            }
        }
    ie_tile_unref(t);
    return true;
}

bool ie_doc_flatten_px(ie_doc *d, ie_format fmt, void *px) {
    if (!colour_format(fmt)) return false;
    /* The view has 8 bits, so more than that has to be made again. So does
     * everything when the view shows other colours. */
    const bool deep = (fmt != IE_FMT_RGBA8 && d->fmt != IE_FMT_RGBA8) || !doc_plain_view(d, d->channel);
    ie_tile *t = deep ? ie_tile_new(fmt) : NULL;
    if (deep && !t) return false;
    for (int ty = 0; ty < d->ny; ty++) {
        for (int tx = 0; tx < d->nx; tx++) {
            const ie_tile_key k = ie_key(0, tx, ty);
            if (t) {
                const bool any = d->list.count && doc_compose(d, 0, d->list.count, k, true, d->channel, false, fmt,
                                                              (void *)(uintptr_t)ie_tile_data(t));
                doc_copy_tile_out(d, any ? t : NULL, tx, ty, fmt, px);
                continue;
            }
            int budget = 1;
            if (!ie_doc_view_prepare(d, 0, tx, ty, &budget)) return false;
            doc_copy_tile_out(d, ie_tile_store_get(d->view, k), tx, ty, fmt, px);
        }
    }
    ie_tile_unref(t);
    return true;
}

void doc_copy_tile_out(const ie_doc *d, const ie_tile *t, int tx, int ty, ie_format to, void *px) {
    const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
    const size_t bpp = ie_format_bpp(to), sb = t ? ie_format_bpp(ie_tile_format(t)) : 0;
    int w = d->w - ox, h = d->h - oy;
    if (w > IE_TILE_SIZE) w = IE_TILE_SIZE;
    if (h > IE_TILE_SIZE) h = IE_TILE_SIZE;
    for (int y = 0; y < h; y++) {
        uint8_t *dst = (uint8_t *)px + ((size_t)(oy + y) * (size_t)d->w + (size_t)ox) * bpp;
        if (t)
            ie_rgba_convert(to, dst, ie_tile_format(t),
                            (const uint8_t *)ie_tile_data(t) + (size_t)y * IE_TILE_SIZE * sb, (size_t)w);
        else
            memset(dst, 0, (size_t)w * bpp);
    }
}
