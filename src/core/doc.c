/* SPDX-License-Identifier: MIT */
/* Bounded document: layer list, view cache and history.
 *
 * Structural edits are undone by swapping whole layer lists. A list only
 * holds references to layers, so a snapshot costs a few hundred bytes and one
 * command type covers add, delete, reorder, merge and property changes. */
#include "doc_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define UNDO_STEPS  200
#define UNDO_BUDGET ((size_t)768 * 1024 * 1024)

/* ---- layers and layer lists ---- */

static layer_px *layer_px_new(void) {
    layer_px *l = (layer_px *)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->store = ie_tile_store_new(IE_FMT_RGBA8);
    if (!l->store) { free(l); return NULL; }
    l->refs = 1;
    return l;
}

static void layer_px_unref(layer_px *l) {
    if (l && --l->refs == 0) { ie_tile_store_free(l->store); free(l); }
}

static bool list_copy(layer_list *dst, const layer_list *src) {
    memset(dst, 0, sizeof *dst);
    dst->active = src->active;
    if (src->count == 0) return true;
    dst->items = (layer_item *)malloc((size_t)src->count * sizeof(layer_item));
    if (!dst->items) return false;
    memcpy(dst->items, src->items, (size_t)src->count * sizeof(layer_item));
    dst->count = dst->cap = src->count;
    for (int i = 0; i < dst->count; i++) dst->items[i].px->refs++;
    return true;
}

static void list_free(layer_list *l) {
    for (int i = 0; i < l->count; i++) layer_px_unref(l->items[i].px);
    free(l->items);
    memset(l, 0, sizeof *l);
}

/* Takes over the caller's reference to px on success. */
static bool list_insert(layer_list *l, int at, layer_px *px, const ie_layer_props *p) {
    if (l->count >= IE_DOC_MAX_LAYERS) return false;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        layer_item *n = (layer_item *)realloc(l->items, (size_t)cap * sizeof(layer_item));
        if (!n) return false;
        l->items = n; l->cap = cap;
    }
    memmove(l->items + at + 1, l->items + at, (size_t)(l->count - at) * sizeof(layer_item));
    l->items[at].px = px;
    l->items[at].props = *p;
    l->count++;
    return true;
}

static void list_remove(layer_list *l, int at) {
    layer_px_unref(l->items[at].px);
    memmove(l->items + at, l->items + at + 1, (size_t)(l->count - at - 1) * sizeof(layer_item));
    l->count--;
}

static ie_layer_props clean_props(const ie_layer_props *in) {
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
    if (!(p.opacity >= 0.0f)) p.opacity = 0.0f;      /* also catches NaN */
    if (p.opacity > 1.0f) p.opacity = 1.0f;
    if ((int)p.blend < 0 || (int)p.blend >= IE_BLEND_COUNT) p.blend = IE_BLEND_NORMAL;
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
    return clean_props(&p);
}

/* ---- view cache ---- */

void doc_invalidate_tile(ie_doc *d, int64_t tx, int64_t ty) {
    for (int l = 0; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        size_t i = (size_t)(ty >> l) * (size_t)v->nx + (size_t)(tx >> l);
        v->valid[i] = 0;
        v->version[i]++;
    }
}

static void invalidate_all(ie_doc *d) {
    for (int l = 0; l < d->nlevels; l++) {
        view_level *v = &d->levels[l];
        size_t n = (size_t)v->nx * (size_t)v->ny;
        memset(v->valid, 0, n);
        for (size_t i = 0; i < n; i++) v->version[i]++;
    }
}

static void invalidate_visit(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    doc_invalidate_tile((ie_doc *)user, k.tx, k.ty);
}

static void on_undo_tile(ie_tile_store *s, ie_tile_key k, void *user) {
    (void)s;
    doc_invalidate_tile((ie_doc *)user, k.tx, k.ty);
}

/* The view shows one texture channel at a time, normally the colour. */
static bool layer_shown(const ie_doc *d, const layer_item *it) {
    return it->props.visible && it->props.opacity > 0.0f && ie_channel_of_layer(it->props.name) == d->channel;
}

static bool composite_tile(ie_doc *d, int tx, int ty) {
    const ie_tile_key k = ie_key(0, tx, ty);
    const ie_tile *only = NULL;
    int n = 0;
    bool plain = true;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        const ie_tile *t = ie_tile_store_get(it->px->store, k);
        if (!t || !layer_shown(d, it)) continue;
        n++;
        only = t;
        plain = it->props.opacity >= 1.0f;
    }
    if (n == 0) {
        ie_tile_unref(ie_tile_store_swap(d->view, k, NULL));
        return true;
    }
    if (n == 1 && plain) {
        /* Any blend mode over nothing is the layer itself: share its tile. */
        ie_tile_unref(ie_tile_store_swap(d->view, k, ie_tile_ref((ie_tile *)only)));
        return ie_tile_store_get(d->view, k) != NULL;
    }
    ie_tile_unref(ie_tile_store_swap(d->view, k, NULL));
    uint8_t *out = (uint8_t *)ie_tile_store_write(d->view, k);
    if (!out) return false;
    float acc[IE_TILE_SIZE * 4], src[IE_TILE_SIZE * 4];
    for (int y = 0; y < IE_TILE_SIZE; y++) {
        const size_t row = (size_t)y * IE_TILE_SIZE * 4;
        memset(acc, 0, sizeof acc);
        for (int i = 0; i < d->list.count; i++) {
            const layer_item *it = &d->list.items[i];
            const ie_tile *t = ie_tile_store_get(it->px->store, k);
            if (!t || !layer_shown(d, it)) continue;
            ie_channel_to_f32(d->channel, src, (const uint8_t *)ie_tile_data(t) + row, IE_TILE_SIZE);
            ie_composite_span(acc, src, IE_TILE_SIZE, it->props.blend, it->props.opacity);
        }
        ie_channel_from_f32(d->channel, out + row, acc, IE_TILE_SIZE);
    }
    return true;
}

/* When the finer level has an odd size, half of the last pixel here lies
 * outside the canvas. Do not let that half count as transparent. */
static bool fix_edge(ie_doc *d, int l, int tx, int ty) {
    const int fw = (d->w + (1 << (l - 1)) - 1) >> (l - 1), fh = (d->h + (1 << (l - 1)) - 1) >> (l - 1);
    const int ex = (fw & 1) ? fw / 2 - tx * IE_TILE_SIZE : -1, ey = (fh & 1) ? fh / 2 - ty * IE_TILE_SIZE : -1;
    const bool cx = ex >= 0 && ex < IE_TILE_SIZE, cy = ey >= 0 && ey < IE_TILE_SIZE;
    if ((!cx && !cy) || !ie_tile_store_get(d->view, ie_key(-l, tx, ty))) return true;
    uint8_t *p = (uint8_t *)ie_tile_store_write(d->view, ie_key(-l, tx, ty));
    if (!p) return false;
    for (int i = 0; i < IE_TILE_SIZE; i++) {
        if (cx) { uint8_t *a = p + (i * IE_TILE_SIZE + ex) * 4 + 3; *a = (uint8_t)(*a > 127 ? 255 : *a * 2); }
        if (cy) { uint8_t *a = p + (ey * IE_TILE_SIZE + i) * 4 + 3; *a = (uint8_t)(*a > 127 ? 255 : *a * 2); }
    }
    return true;
}

bool ie_doc_view_prepare(ie_doc *d, int level, int tx, int ty, int *budget) {
    const int l = -level;
    if (l < 0 || l >= d->nlevels) return true;
    view_level *v = &d->levels[l];
    if (tx < 0 || ty < 0 || tx >= v->nx || ty >= v->ny) return true;
    const size_t i = (size_t)ty * (size_t)v->nx + (size_t)tx;
    if (v->valid[i]) return true;
    if (l == 0) {
        if (*budget <= 0) return false;
        --*budget;
        if (!composite_tile(d, tx, ty)) return false;
    } else {
        for (int q = 0; q < 4; q++)
            if (!ie_doc_view_prepare(d, level + 1, tx * 2 + (q & 1), ty * 2 + (q >> 1), budget))
                return false;
        if (!ie_tile_store_build_parent(d->view, ie_key(level, tx, ty))) return false;
        if (!fix_edge(d, l, tx, ty)) return false;
    }
    v->valid[i] = 1;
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
    if (ch == d->channel || (int)ch < 0 || ch >= IE_CH_COUNT) return;
    d->channel = ch;
    invalidate_all(d);
}
ie_channel ie_doc_view_channel(const ie_doc *d) { return d->channel; }

/* ---- attachments ---- */

typedef struct extra_blob { int refs; size_t len; uint8_t data[]; } extra_blob;

static void extra_free(extra_list *l) {
    for (int i = 0; i < l->count; i++) if (--l->items[i].blob->refs == 0) free(l->items[i].blob);
    memset(l, 0, sizeof *l);
}

static int extra_find(const extra_list *l, const char *name) {
    for (int i = 0; i < l->count; i++) if (!strcmp(l->items[i].name, name)) return i;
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
        b->refs = 1; b->len = len;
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

typedef struct extra_cmd { ie_doc *doc; extra_list other; } extra_cmd;
static void extra_cmd_swap(void *p) {
    extra_cmd *c = (extra_cmd *)p;
    const extra_list t = c->doc->extra;
    c->doc->extra = c->other;
    c->other = t;
    c->doc->extra_version++;
}
static void extra_cmd_free(void *p) { extra_free(&((extra_cmd *)p)->other); free(p); }
static const ie_undo_command EXTRA_CMD = { extra_cmd_swap, extra_cmd_swap, extra_cmd_free };

bool ie_doc_load_attachment(ie_doc *d, const char *name, const void *data, size_t len) {
    extra_list next;
    if (!extra_with(&next, &d->extra, name, data, len)) return false;
    extra_free(&d->extra);
    d->extra = next;
    d->extra_version++;
    return true;
}

bool ie_doc_set_attachment(ie_doc *d, const char *name, const void *data, size_t len, const char *label) {
    if (d->stroke) return false;
    size_t have = 0;
    const void *cur = ie_doc_attachment(d, name, &have);
    if (cur ? data && have == len && !memcmp(cur, data, len) : !data) return true;    /* no change */
    ie_doc_commit_preview(d, NULL);
    extra_cmd *c = (extra_cmd *)calloc(1, sizeof *c);
    if (!c) return false;
    c->doc = d;
    if (!extra_with(&c->other, &d->extra, name, data, len)) { free(c); return false; }
    ie_undo_begin(d->undo, label);
    if (!ie_undo_record_command(d->undo, &EXTRA_CMD, c)) { ie_undo_end(d->undo); return false; }
    extra_cmd_swap(c);
    ie_undo_end(d->undo);
    return true;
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
    return w >= 1 && h >= 1 && w <= IE_DOC_MAX_SIDE && h <= IE_DOC_MAX_SIDE &&
           w * h <= IE_DOC_MAX_PIXELS;
}

ie_doc *ie_doc_new(int w, int h) {
    if (!ie_doc_size_ok(w, h)) return NULL;
    (void)ie_srgb8_to_linear_table();
    (void)ie_linear_to_srgb8_table();
    ie_doc *d = (ie_doc *)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->w = w; d->h = h;
    d->nx = (w + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    d->ny = (h + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    d->list.active = -1;
    d->view = ie_tile_store_new(IE_FMT_RGBA8);
    d->undo = ie_undo_new(UNDO_STEPS);
    if (!d->view || !d->undo) { ie_doc_free(d); return NULL; }
    int nx = d->nx, ny = d->ny;
    for (;;) {
        view_level *v = &d->levels[d->nlevels++];
        v->nx = nx; v->ny = ny;
        v->valid = (uint8_t *)calloc((size_t)nx * (size_t)ny, 1);
        v->version = (uint32_t *)malloc((size_t)nx * (size_t)ny * sizeof(uint32_t));
        if (!v->valid || !v->version) { ie_doc_free(d); return NULL; }
        for (size_t i = 0; i < (size_t)nx * (size_t)ny; i++) v->version[i] = 1;
        if (nx == 1 && ny == 1) break;
        nx = (nx + 1) / 2; ny = (ny + 1) / 2;
    }
    ie_undo_set_budget(d->undo, UNDO_BUDGET);
    ie_undo_set_tile_listener(d->undo, on_undo_tile, d);
    d->saved_id = ie_undo_state_id(d->undo);
    return d;
}

void ie_doc_free(ie_doc *d) {
    if (!d) return;
    doc_stroke_free(d);
    ie_undo_free(d->undo);
    list_free(&d->list);
    if (d->preview_open) list_free(&d->preview_before);
    ie_tile_store_free(d->view);
    extra_free(&d->extra);
    for (int l = 0; l < d->nlevels; l++) { free(d->levels[l].valid); free(d->levels[l].version); }
    free(d);
}

int ie_doc_width(const ie_doc *d)  { return d->w; }
int ie_doc_height(const ie_doc *d) { return d->h; }
int ie_doc_layer_count(const ie_doc *d) { return d->list.count; }
bool ie_doc_is_flat(const ie_doc *d) {
    if (d->list.count != 1 || d->extra.count > 0) return false;
    const ie_layer_props *p = &d->list.items[0].props;
    if (ie_channel_of_layer(p->name) != d->channel) return false;
    return p->visible && p->opacity >= 1.0f && p->blend == IE_BLEND_NORMAL;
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
    if (valid_index(d, i) && !d->stroke) d->list.active = i;
}

/* ---- structural undo ---- */

typedef struct list_cmd {
    ie_doc    *doc;
    layer_list other;   /* the list that is not in the document right now */
} list_cmd;

static void list_cmd_swap(void *p) {
    list_cmd *c = (list_cmd *)p;
    layer_list t = c->doc->list;
    c->doc->list = c->other;
    c->other = t;
    invalidate_all(c->doc);
}

static void list_cmd_free(void *p) {
    list_cmd *c = (list_cmd *)p;
    list_free(&c->other);
    free(c);
}

static const ie_undo_command LIST_CMD = { list_cmd_swap, list_cmd_swap, list_cmd_free };

/* Start a structural edit. The current list goes into the history first, so
 * nothing can fail between changing the document and recording the change,
 * and edit_abort brings that list back. */
static bool edit_begin(ie_doc *d, const char *label) {
    if (d->stroke) return false;
    ie_doc_commit_preview(d, NULL);
    list_cmd *c = (list_cmd *)calloc(1, sizeof *c);
    if (!c) return false;
    c->doc = d;
    if (!list_copy(&c->other, &d->list)) { free(c); return false; }
    ie_undo_begin(d->undo, label);
    if (ie_undo_record_command(d->undo, &LIST_CMD, c)) return true;
    ie_undo_cancel(d->undo);
    return false;
}

static bool edit_abort(ie_doc *d) { ie_undo_cancel(d->undo); return false; }
static bool edit_commit(ie_doc *d) { ie_undo_end(d->undo); return true; }

/* ---- layer operations ---- */

static bool fill_store(ie_doc *d, layer_px *px, int x0, int y0, int w, int h, const uint8_t *rgba) {
    const int64_t cx0 = x0 > 0 ? x0 : 0, cy0 = y0 > 0 ? y0 : 0;
    int64_t cx1 = (int64_t)x0 + w, cy1 = (int64_t)y0 + h;
    if (cx1 > d->w) cx1 = d->w;
    if (cy1 > d->h) cy1 = d->h;
    if (cx0 >= cx1 || cy0 >= cy1) return true;       /* entirely outside */
    for (int64_t ty = cy0 / IE_TILE_SIZE; ty * IE_TILE_SIZE < cy1; ty++) {
        for (int64_t tx = cx0 / IE_TILE_SIZE; tx * IE_TILE_SIZE < cx1; tx++) {
            const int64_t ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int64_t ax = ox > cx0 ? ox : cx0, ay = oy > cy0 ? oy : cy0;
            const int64_t bx = ox + IE_TILE_SIZE < cx1 ? ox + IE_TILE_SIZE : cx1;
            const int64_t by = oy + IE_TILE_SIZE < cy1 ? oy + IE_TILE_SIZE : cy1;
            bool any = false;
            for (int64_t y = ay; y < by && !any; y++) {
                const uint8_t *s = rgba + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * 4;
                for (int64_t x = ax; x < bx && !any; x++, s += 4) any = s[3] != 0;
            }
            if (!any) continue;                      /* keep empty space sparse */
            uint8_t *dst = (uint8_t *)ie_tile_store_write(px->store, ie_key(0, tx, ty));
            if (!dst) return false;
            for (int64_t y = ay; y < by; y++)
                memcpy(dst + ((size_t)(y - oy) * IE_TILE_SIZE + (size_t)(ax - ox)) * 4,
                       rgba + ((size_t)(y - y0) * (size_t)w + (size_t)(ax - x0)) * 4,
                       (size_t)(bx - ax) * 4);
        }
    }
    return true;
}

static bool insert_layer(ie_doc *d, layer_px *px, const ie_layer_props *p, int at, const char *label) {
    if (!edit_begin(d, label)) return false;
    if (!list_insert(&d->list, at, px, p)) return edit_abort(d);
    d->list.active = at;
    ie_tile_store_foreach(px->store, invalidate_visit, d);
    return edit_commit(d);
}

bool ie_doc_add_layer(ie_doc *d, const char *name) {
    layer_px *px = layer_px_new();
    if (!px) return false;
    ie_layer_props p = default_props(name);
    if (insert_layer(d, px, &p, d->list.active + 1, "Add layer")) return true;
    layer_px_unref(px);
    return false;
}

bool ie_doc_add_image_layer(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t *rgba) {
    if (!rgba || !ie_doc_size_ok(w, h)) return false;
    layer_px *px = layer_px_new();
    if (!px) return false;
    ie_layer_props p = default_props(name);
    if (fill_store(d, px, x, y, w, h, rgba) &&
        insert_layer(d, px, &p, d->list.active + 1, "Import layer")) return true;
    layer_px_unref(px);
    return false;
}

bool ie_doc_load_layer(ie_doc *d, const ie_layer_props *pin, int x, int y, int w, int h, const uint8_t *rgba) {
    layer_px *px = layer_px_new();
    if (!px) return false;
    ie_layer_props p = clean_props(pin);
    if (fill_store(d, px, x, y, w, h, rgba) && list_insert(&d->list, d->list.count, px, &p)) {
        d->list.active = d->list.count - 1;
        invalidate_all(d);
        return true;
    }
    layer_px_unref(px);
    return false;
}

bool ie_doc_load_solid_layer(ie_doc *d, const char *name, const uint8_t rgba[4]) {
    layer_px *px = layer_px_new();
    if (!px) return false;
    bool ok = true;
    if (rgba[3]) {
        /* Edge tiles stay transparent outside the canvas. */
        for (int ty = 0; ok && ty < d->ny; ty++) {
            for (int tx = 0; ok && tx < d->nx; tx++) {
                uint8_t *p = (uint8_t *)ie_tile_store_write(px->store, ie_key(0, tx, ty));
                if (!p) { ok = false; break; }
                int mw = d->w - tx * IE_TILE_SIZE, mh = d->h - ty * IE_TILE_SIZE;
                if (mw > IE_TILE_SIZE) mw = IE_TILE_SIZE;
                if (mh > IE_TILE_SIZE) mh = IE_TILE_SIZE;
                for (int y = 0; y < mh; y++)
                    for (int x = 0; x < mw; x++)
                        memcpy(p + ((size_t)y * IE_TILE_SIZE + (size_t)x) * 4, rgba, 4);
            }
        }
    }
    ie_layer_props props = default_props(name);
    if (ok && list_insert(&d->list, d->list.count, px, &props)) {
        d->list.active = d->list.count - 1;
        invalidate_all(d);
        return true;
    }
    layer_px_unref(px);
    return false;
}

bool ie_doc_delete_layer(ie_doc *d, int i) {
    if (!valid_index(d, i) || d->list.count < 2) return false;
    if (!edit_begin(d, "Delete layer")) return false;
    ie_tile_store_foreach(d->list.items[i].px->store, invalidate_visit, d);
    list_remove(&d->list, i);
    if (d->list.active > i || d->list.active >= d->list.count) d->list.active--;
    return edit_commit(d);
}

static void share_visit(ie_tile_key k, const ie_tile *t, void *user) {
    ie_tile_unref(ie_tile_store_swap((ie_tile_store *)user, k, ie_tile_ref((ie_tile *)t)));
}

bool ie_doc_duplicate_layer(ie_doc *d, int i) {
    if (!valid_index(d, i)) return false;
    layer_px *px = layer_px_new();
    if (!px) return false;
    ie_tile_store_foreach(d->list.items[i].px->store, share_visit, px->store);
    ie_layer_props p = d->list.items[i].props;
    const char suffix[] = " copy";
    if (strlen(p.name) + sizeof suffix <= sizeof p.name) strcat(p.name, suffix);
    if (ie_tile_store_count(px->store) == ie_tile_store_count(d->list.items[i].px->store) &&
        insert_layer(d, px, &p, i + 1, "Duplicate layer")) return true;
    layer_px_unref(px);
    return false;
}

bool ie_doc_move_layer(ie_doc *d, int from, int to) {
    if (!valid_index(d, from) || !valid_index(d, to) || from == to) return false;
    if (!edit_begin(d, "Move layer")) return false;
    layer_item it = d->list.items[from];
    ie_tile_store_foreach(it.px->store, invalidate_visit, d);
    if (from < to) memmove(d->list.items + from, d->list.items + from + 1, (size_t)(to - from) * sizeof it);
    else           memmove(d->list.items + to + 1, d->list.items + to, (size_t)(from - to) * sizeof it);
    d->list.items[to] = it;
    if (d->list.active == from) d->list.active = to;
    else if (from < to && d->list.active > from && d->list.active <= to) d->list.active--;
    else if (from > to && d->list.active >= to && d->list.active < from) d->list.active++;
    return edit_commit(d);
}

typedef struct merge_ctx {
    ie_doc *d;
    ie_tile_store *out;
    const ie_tile_store *upper;
    ie_layer_props up, lo;
    bool ok;
} merge_ctx;

static void merge_visit(ie_tile_key k, const ie_tile *lower, void *user) {
    merge_ctx *m = (merge_ctx *)user;
    const ie_tile *upper = m->up.visible ? ie_tile_store_get(m->upper, k) : NULL;
    if (ie_tile_store_get(m->out, k)) return;        /* done in the first pass */
    if (!upper && m->lo.opacity >= 1.0f) {
        share_visit(k, lower, m->out);
        if (!ie_tile_store_get(m->out, k)) m->ok = false;
        return;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(m->out, k);
    if (!out) { m->ok = false; return; }
    const ie_tile *lt = lower;
    const ie_channel ch = ie_channel_of_layer(m->lo.name);
    float acc[IE_TILE_SIZE * 4], src[IE_TILE_SIZE * 4];
    for (size_t y = 0; y < IE_TILE_SIZE; y++) {
        const size_t row = y * IE_TILE_SIZE * 4;
        memset(acc, 0, sizeof acc);
        if (lt) {
            ie_channel_to_f32(ch, src, (const uint8_t *)ie_tile_data(lt) + row, IE_TILE_SIZE);
            ie_composite_span(acc, src, IE_TILE_SIZE, IE_BLEND_NORMAL, m->lo.opacity);
        }
        if (upper) {
            ie_channel_to_f32(ch, src, (const uint8_t *)ie_tile_data(upper) + row, IE_TILE_SIZE);
            ie_composite_span(acc, src, IE_TILE_SIZE, m->up.blend, m->up.opacity);
        }
        ie_channel_from_f32(ch, out + row, acc, IE_TILE_SIZE);
    }
}

static void merge_visit_upper(ie_tile_key k, const ie_tile *upper, void *user) {
    merge_ctx *m = (merge_ctx *)user;
    (void)upper;
    if (!ie_tile_store_get(m->out, k)) merge_visit(k, NULL, user);
}

typedef struct cover_ctx { const ie_tile_store *lower; bool ok; } cover_ctx;

static void cover_visit(ie_tile_key k, const ie_tile *upper, void *user) {
    cover_ctx *c = (cover_ctx *)user;
    if (!c->ok) return;
    const uint8_t *u = (const uint8_t *)ie_tile_data(upper);
    const ie_tile *lt = ie_tile_store_get(c->lower, k);
    const uint8_t *l = lt ? (const uint8_t *)ie_tile_data(lt) : NULL;
    for (size_t i = 0; i < IE_TILE_PIXELS && c->ok; i++)
        if (u[i * 4 + 3] && (!l || l[i * 4 + 3] != 255)) c->ok = false;
}

bool ie_doc_can_merge_down(const ie_doc *d, int i) {
    if (!valid_index(d, i) || i < 1) return false;
    const layer_item *up = &d->list.items[i], *lo = &d->list.items[i - 1];
    if (!lo->props.visible) return false;
    if (ie_channel_of_layer(up->props.name) != ie_channel_of_layer(lo->props.name)) return false;
    if (i == 1 || !up->props.visible) return true;     /* nothing below, or nothing to add */
    if (lo->props.blend != IE_BLEND_NORMAL) return false;
    if (up->props.blend == IE_BLEND_NORMAL) return true;
    /* Other modes also react to what shows through the lower layer. */
    cover_ctx c = { lo->px->store, lo->props.opacity >= 1.0f };
    ie_tile_store_foreach(up->px->store, cover_visit, &c);
    return c.ok;
}

bool ie_doc_merge_down(ie_doc *d, int i) {
    if (!valid_index(d, i) || i < 1) return false;
    ie_doc_commit_preview(d, NULL);
    if (!ie_doc_can_merge_down(d, i)) return false;
    const layer_item *up = &d->list.items[i], *lo = &d->list.items[i - 1];
    layer_px *px = layer_px_new();
    if (!px) return false;
    merge_ctx m;
    memset(&m, 0, sizeof m);
    m.d = d; m.out = px->store; m.upper = up->px->store;
    m.up = up->props; m.lo = lo->props; m.ok = true;
    ie_tile_store_foreach(lo->px->store, merge_visit, &m);
    if (m.up.visible) ie_tile_store_foreach(up->px->store, merge_visit_upper, &m);
    if (!m.ok || !edit_begin(d, "Merge down")) { layer_px_unref(px); return false; }
    ie_tile_store_foreach(px->store, invalidate_visit, d);
    layer_px_unref(d->list.items[i - 1].px);
    d->list.items[i - 1].px = px;
    d->list.items[i - 1].props.opacity = 1.0f;
    list_remove(&d->list, i);
    d->list.active = i - 1;
    return edit_commit(d);
}

static bool props_equal(const ie_layer_props *a, const ie_layer_props *b) {
    return strcmp(a->name, b->name) == 0 && a->opacity == b->opacity &&
           a->visible == b->visible && a->blend == b->blend;
}

static void apply_props(ie_doc *d, int i, const ie_layer_props *p) {
    ie_layer_props *cur = &d->list.items[i].props;
    if (cur->opacity != p->opacity || cur->visible != p->visible || cur->blend != p->blend ||
        ie_channel_of_layer(cur->name) != ie_channel_of_layer(p->name))
        ie_tile_store_foreach(d->list.items[i].px->store, invalidate_visit, d);
    *cur = *p;
}

bool ie_doc_set_props(ie_doc *d, int i, const ie_layer_props *pin, const char *label) {
    if (!valid_index(d, i)) return false;
    ie_layer_props p = clean_props(pin);
    if (props_equal(&p, &d->list.items[i].props)) return true;
    if (!edit_begin(d, label ? label : "Layer properties")) return false;
    apply_props(d, i, &p);
    return edit_commit(d);
}

bool ie_doc_preview_props(ie_doc *d, int i, const ie_layer_props *pin) {
    if (!valid_index(d, i) || d->stroke) return false;
    ie_layer_props p = clean_props(pin);
    if (props_equal(&p, &d->list.items[i].props)) return true;
    if (!d->preview_open) {
        if (!list_copy(&d->preview_before, &d->list)) return false;
        d->preview_open = true;
    }
    apply_props(d, i, &p);
    return true;
}

void ie_doc_commit_preview(ie_doc *d, const char *label) {
    if (!d->preview_open) return;
    bool same = d->preview_before.count == d->list.count;
    for (int i = 0; same && i < d->list.count; i++)
        same = props_equal(&d->preview_before.items[i].props, &d->list.items[i].props);
    layer_list before = d->preview_before;
    memset(&d->preview_before, 0, sizeof d->preview_before);
    d->preview_open = false;
    if (same) { list_free(&before); return; }
    /* Go back, record that state, then apply the new one. If recording fails
     * the document simply stays as it was. */
    layer_list after = d->list;
    before.active = after.active;
    d->list = before;
    if (edit_begin(d, label ? label : "Layer properties")) {
        layer_list t = d->list;
        d->list = after;
        after = t;
        edit_commit(d);
    } else invalidate_all(d);
    list_free(&after);
}

/* ---- history ---- */

bool ie_doc_undo(ie_doc *d) {
    if (d->stroke) return false;
    ie_doc_commit_preview(d, NULL);
    return ie_undo_undo(d->undo);
}

bool ie_doc_redo(ie_doc *d) {
    if (d->stroke) return false;
    ie_doc_commit_preview(d, NULL);
    return ie_undo_redo(d->undo);
}

bool ie_doc_can_undo(const ie_doc *d) { return d->preview_open || ie_undo_depth(d->undo) > 0; }
bool ie_doc_can_redo(const ie_doc *d) { return !d->preview_open && ie_undo_redo_depth(d->undo) > 0; }
const char *ie_doc_undo_label(const ie_doc *d) { return ie_undo_label(d->undo); }

bool ie_doc_modified(const ie_doc *d) {
    return d->stroke || d->preview_open || ie_undo_state_id(d->undo) != d->saved_id;
}

void ie_doc_mark_saved(ie_doc *d) {
    ie_doc_commit_preview(d, NULL);
    d->saved_id = ie_undo_state_id(d->undo);
}

void ie_doc_set_undo_budget(ie_doc *d, size_t bytes) { ie_undo_set_budget(d->undo, bytes); }

/* ---- reading the result ---- */

bool ie_doc_pick(ie_doc *d, int x, int y, uint8_t rgba[4]) {
    if (x < 0 || y < 0 || x >= d->w || y >= d->h) return false;
    int budget = 1;
    if (!ie_doc_view_prepare(d, 0, x / IE_TILE_SIZE, y / IE_TILE_SIZE, &budget)) return false;
    const uint8_t *t = ie_doc_view_tile(d, 0, x / IE_TILE_SIZE, y / IE_TILE_SIZE);
    if (t) memcpy(rgba, t + ((size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(x % IE_TILE_SIZE)) * 4, 4);
    else   memset(rgba, 0, 4);
    return true;
}

bool ie_doc_flatten(ie_doc *d, uint8_t *rgba) {
    for (int ty = 0; ty < d->ny; ty++) {
        for (int tx = 0; tx < d->nx; tx++) {
            int budget = 1;
            if (!ie_doc_view_prepare(d, 0, tx, ty, &budget)) return false;
            doc_copy_tile_out(d, ie_tile_store_get(d->view, ie_key(0, tx, ty)), tx, ty, rgba);
        }
    }
    return true;
}

void doc_copy_tile_out(const ie_doc *d, const ie_tile *t, int tx, int ty, uint8_t *rgba) {
    const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
    int w = d->w - ox, h = d->h - oy;
    if (w > IE_TILE_SIZE) w = IE_TILE_SIZE;
    if (h > IE_TILE_SIZE) h = IE_TILE_SIZE;
    for (int y = 0; y < h; y++) {
        uint8_t *dst = rgba + ((size_t)(oy + y) * (size_t)d->w + (size_t)ox) * 4;
        if (t) memcpy(dst, (const uint8_t *)ie_tile_data(t) + (size_t)y * IE_TILE_SIZE * 4, (size_t)w * 4);
        else   memset(dst, 0, (size_t)w * 4);
    }
}
