/* SPDX-License-Identifier: MIT */
/* Groups, masks, adjustment and text entries in the layer list. */
#include "infinite.h"

#include <stdlib.h>
#include <string.h>

static layer_item *item(const ie_doc *d, int i) { return i >= 0 && i < d->list.count ? &d->list.items[i] : NULL; }

ie_layer_kind ie_doc_layer_kind(const ie_doc *d, int i) { return item(d, i) ? item(d, i)->kind : IE_LAYER_RASTER; }
int ie_doc_layer_depth(const ie_doc *d, int i) { return item(d, i) ? item(d, i)->depth : 0; }

int ie_doc_layer_first(const ie_doc *d, int i) {
    const layer_item *it = item(d, i);
    if (!it) return i;
    const int depth = it->depth;
    while (i > 0 && d->list.items[i - 1].depth > depth) i--;
    return i;
}

/* The nearest tag counts: the entry's own, or that of a group around it. */
ie_channel ie_doc_layer_channel(const ie_doc *d, int i) {
    if (!item(d, i) || d->space) return IE_CH_COLOUR; /* no texture channels without a size */
    for (int depth = IE_DOC_MAX_DEPTH + 1; depth > 0 && i < d->list.count; i++) {
        const char *name = d->list.items[i].props.name;
        if (d->list.items[i].depth >= depth) continue;
        if (ie_channel_plain_name(name) != name) return ie_channel_of_layer(name);
        depth = d->list.items[i].depth;
    }
    return IE_CH_COLOUR;
}

/* ---- clipping ---- */

/* The entry that i is or would be clipped to. */
static int find_base(const ie_doc *d, int i) {
    if (!item(d, i)) return -1;
    const int depth = item(d, i)->depth;
    int k = ie_doc_layer_first(d, i) - 1;
    while (k >= 0 && item(d, k)->depth == depth && item(d, k)->props.clip) k = ie_doc_layer_first(d, k) - 1;
    if (k < 0 || item(d, k)->depth != depth || item(d, k)->kind == IE_LAYER_ADJUST) return -1;
    /* A group may hold several channels. */
    const bool groups = item(d, k)->kind == IE_LAYER_GROUP || item(d, i)->kind == IE_LAYER_GROUP;
    return groups || ie_doc_layer_channel(d, k) == ie_doc_layer_channel(d, i) ? k : -1;
}

int ie_doc_clip_base(const ie_doc *d, int i) { return item(d, i) && item(d, i)->props.clip ? find_base(d, i) : -1; }
bool ie_doc_can_clip(const ie_doc *d, int i) { return find_base(d, i) >= 0; }

bool doc_has_clips(const ie_doc *d) {
    for (int i = 0; i < d->list.count; i++)
        if (d->list.items[i].props.clip) return true;
    return false;
}

/* The top of the entry that starts at i, which is a group for entries inside it. */
static int block_top(const ie_doc *d, int i, int depth) {
    while (item(d, i + 1) && item(d, i)->depth > depth) i++;
    return i;
}

/* The highest clipped entry that follows i. */
static int clipped_above(const ie_doc *d, int i) {
    const int depth = item(d, i)->depth;
    for (int k = i + 1; item(d, k) && item(d, k)->depth >= depth; k++) {
        k = block_top(d, k, depth);
        if (!item(d, k)->props.clip) break;
        i = k;
    }
    return i;
}
int doc_clip_top(const ie_doc *d, int i) {
    const layer_item *it = item(d, i);
    return it && !it->props.clip && it->kind != IE_LAYER_ADJUST ? clipped_above(d, i) : i;
}

bool ie_doc_set_clip(ie_doc *d, int i, bool on) {
    if (!item(d, i) || item(d, i)->props.clip == on) return item(d, i) != NULL;
    if ((on && find_base(d, i) < 0) || !doc_edit_begin(d, on ? "Clip to layer below" : "Release clipped layer"))
        return false;
    const int top = on ? i : clipped_above(d, i), depth = item(d, i)->depth;
    for (int k = i; k <= top; k++)
        if (item(d, k)->depth == depth) item(d, k)->props.clip = on;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

static bool too_deep(const ie_doc *d, int lo, int hi) {
    for (int i = lo; i <= hi; i++)
        if (d->list.items[i].depth >= IE_DOC_MAX_DEPTH) return true;
    return false;
}

/* ---- groups ---- */

bool ie_doc_add_group(ie_doc *d, const char *name) {
    if (doc_busy(d)) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_GROUP, name);
    it.props.pass_through = true;
    if (doc_insert(d, &it, doc_insert_place(d, &it.depth), "Add group")) return true;
    doc_px_unref(px);
    return false;
}

bool ie_doc_group_layer(ie_doc *d, int i, const char *name) {
    const int lo = ie_doc_layer_first(d, i), active = i;
    i = doc_clip_top(d, i); /* what is clipped to it comes along */
    if (!item(d, active) || doc_busy(d) || too_deep(d, lo, i)) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_GROUP, name);
    it.props.pass_through = true;
    it.depth = d->list.items[active].depth;
    it.props.clip = d->list.items[active].props.clip;
    if (!doc_edit_begin(d, "Group")) {
        doc_px_unref(px);
        return false;
    }
    d->list.items[active].props.clip = false;
    if (!doc_list_insert(&d->list, i + 1, &it)) {
        doc_px_unref(px);
        return doc_edit_abort(d);
    }
    for (int k = lo; k <= i; k++) d->list.items[k].depth++;
    d->list.active = i + 1;
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_ungroup(ie_doc *d, int i) {
    const int lo = ie_doc_layer_first(d, i);
    if (!item(d, i) || item(d, i)->kind != IE_LAYER_GROUP || lo == i || !doc_edit_begin(d, "Ungroup")) return false;
    const bool clip = ie_doc_clip_base(d, i) >= 0;
    for (int k = lo; k < i; k++)
        if (--d->list.items[k].depth == d->list.items[i].depth && clip) d->list.items[k].props.clip = true;
    doc_list_remove(&d->list, i);
    if (d->list.active >= i) d->list.active--;
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

/* Reverse entries a..b (inclusive); three reversals swap two neighbours. */
static void reverse(layer_list *l, int a, int b) {
    for (; a < b; a++, b--) {
        layer_item t = l->items[a];
        l->items[a] = l->items[b];
        l->items[b] = t;
    }
}
static void swap_runs(layer_list *l, int a, int mid, int b) { /* [a, mid) and [mid, b) */
    reverse(l, a, mid - 1);
    reverse(l, mid, b - 1);
    reverse(l, a, b - 1);
}

/* An entry moves with everything clipped to it, and past another one with
 * everything clipped to that. A clipped entry moves among its neighbours; the
 * step that leaves them also releases it. */
bool ie_doc_move_layer_step(ie_doc *d, int i, bool up) {
    if (!item(d, i)) return false;
    const int lo = ie_doc_layer_first(d, i), depth = d->list.items[i].depth, base = ie_doc_clip_base(d, i);
    const int top = doc_clip_top(d, i); /* entries lo..top move */
    int step = 0, past = up ? top : lo; /* change of depth, last entry to move past */
    bool clip = d->list.items[i].props.clip;
    const layer_item *above = item(d, top + 1), *below = item(d, lo - 1);
    if (up && base >= 0) {
        const int h = above && above->depth >= depth ? block_top(d, top + 1, depth) : -1;
        if (h >= 0 && ie_doc_clip_base(d, h) == base)
            past = h;
        else
            clip = false;
    } else if (up) {
        if (!above) return false;
        if (above->depth < depth) { /* out, over its own group */
            step = -1;
            if (ie_doc_clip_base(d, top + 1) >= 0) {
                clip = true;
                past = top + 1;
            } else
                past = doc_clip_top(d, top + 1);
        } else {
            const int h = block_top(d, top + 1, depth);
            if (d->list.items[h].kind == IE_LAYER_GROUP)
                step = 1; /* in, at the bottom */
            else
                past = doc_clip_top(d, h);
        }
    } else if (base >= 0) {
        past = ie_doc_layer_first(d, lo - 1);
        if (lo - 1 == base) clip = false;
    } else if (!below || below->depth < depth) {
        if (depth == 0) return false;
        step = -1; /* out, below its group */
        int g = top;
        while (d->list.items[g].depth >= depth) g++;
        clip = ie_doc_clip_base(d, g) >= 0;
    } else {
        const int under = ie_doc_clip_base(d, lo - 1);
        if (under >= 0)
            past = ie_doc_layer_first(d, under);
        else if (below->kind == IE_LAYER_GROUP) {
            step = 1;
            past = lo - 1;
        } /* in, at the top */
        else
            past = lo - 1;
    }
    if (step > 0 && too_deep(d, lo, top)) return false;
    if (!doc_edit_begin(d, clip != d->list.items[i].props.clip && step == 0 && past == top ? "Release clipped layer"
                                                                                           : "Move layer"))
        return false;
    d->list.items[i].props.clip = clip;
    for (int k = lo; k <= top; k++) d->list.items[k].depth += step;
    const int n = top - lo + 1, over = up ? past - top : lo - past, a = d->list.active;
    if (up && over) swap_runs(&d->list, lo, top + 1, past + 1);
    if (!up && over) swap_runs(&d->list, past, lo, top + 1);
    if (a >= lo && a <= top)
        d->list.active = up ? a + over : a - over;
    else if (up && a > top && a <= past)
        d->list.active = a - n;
    else if (!up && a >= past && a < lo)
        d->list.active = a + n;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

/* Entries lo..i become one raster layer with these pixels. */
static bool collapse(ie_doc *d, int lo, int i, layer_px *px, layer_px *mask, const ie_layer_props *p,
                     const char *label) {
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_RASTER, "");
    it.props = *p;
    it.props.pass_through = false;
    it.depth = d->list.items[i].depth;
    if (!doc_edit_begin(d, label)) {
        doc_px_unref(px);
        return false;
    }
    if ((it.mask = mask) != NULL) mask->refs++;
    for (int k = i; k >= lo; k--) doc_list_remove(&d->list, k);
    if (!doc_list_insert(&d->list, lo, &it)) {
        doc_item_unref(&it);
        return doc_edit_abort(d);
    }
    d->list.active = lo;
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_merge_group(ie_doc *d, int i) {
    const int lo = ie_doc_layer_first(d, i);
    if (!item(d, i) || item(d, i)->kind != IE_LAYER_GROUP || lo == i || doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    const ie_channel ch = ie_doc_layer_channel(d, i);
    /* One layer cannot hold several texture channels. */
    for (int k = lo; k < i; k++)
        if (item(d, k)->kind != IE_LAYER_GROUP && ie_doc_layer_channel(d, k) != ch) return false;
    ie_layer_props p = item(d, i)->props;
    if (p.pass_through) p.blend = IE_BLEND_NORMAL;
    return collapse(d, lo, i, doc_compose_px(d, lo, i, false, ch), item(d, i)->mask, &p, "Merge group");
}

bool ie_doc_flatten_layers(ie_doc *d) {
    if (d->list.count == 0 || doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    layer_list flat;
    memset(&flat, 0, sizeof flat);
    bool ok = true;
    for (int c = 0; ok && c < IE_CH_COUNT; c++) {
        const ie_channel ch = (ie_channel)c;
        int first = -1;
        for (int i = d->list.count - 1; i >= 0; i--)
            if (d->list.items[i].kind != IE_LAYER_GROUP && ie_doc_layer_channel(d, i) == ch) first = i;
        if (first < 0) continue;
        layer_px *px = doc_compose_px(d, 0, d->list.count, true, ch);
        if (!px) {
            ok = false;
            break;
        }
        layer_item it = doc_item_new(px, IE_LAYER_RASTER, "");
        ie_channel_layer_name(it.props.name, sizeof it.props.name, ch, d->list.items[first].props.name);
        it.props = doc_clean_props(&it.props);
        if (!doc_list_insert(&flat, flat.count, &it)) {
            doc_px_unref(px);
            ok = false;
        }
    }
    ok = ok && flat.count && doc_edit_begin(d, "Flatten image");
    if (ok) {
        const layer_list was = d->list;
        d->list = flat;
        flat = was;
        d->edit_mask = false;
        for (d->list.active = d->list.count - 1; d->list.active > 0; d->list.active--)
            if (ie_channel_of_layer(d->list.items[d->list.active].props.name) == d->channel) break;
        doc_invalidate_all(d);
        doc_edit_commit(d);
    }
    for (int i = 0; i < flat.count; i++) doc_item_unref(&flat.items[i]);
    free(flat.items);
    return ok;
}

bool ie_doc_rasterize(ie_doc *d, int i) {
    if (!item(d, i) || (item(d, i)->kind != IE_LAYER_TEXT && item(d, i)->kind != IE_LAYER_SHAPE)) return false;
    const bool text = item(d, i)->kind == IE_LAYER_TEXT;
    if (!doc_edit_begin(d, text ? "Turn text into pixels" : "Turn shape into pixels")) return false;
    layer_item *it = item(d, i);
    doc_text_unref(it->text);
    it->text = NULL;
    doc_shape_unref(it->shape);
    it->shape = NULL;
    it->kind = IE_LAYER_RASTER;
    return doc_edit_commit(d);
}

/* ---- adjustment and text entries ---- */

bool ie_doc_add_adjustment(ie_doc *d, const char *name, const ie_adjust *a) {
    if (doc_busy(d)) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, IE_LAYER_ADJUST, name);
    it.props.adjust = ie_adjust_clean(a);
    /* With a selection the adjustment starts out limited to it. */
    if (d->sel) {
        it.mask = d->space ? space_inverse(d, d->sel) : doc_px_new(IE_FMT_A8);
        if (!it.mask) {
            doc_px_unref(px);
            return false;
        }
        for (int ty = 0; ty < d->ny; ty++)
            for (int tx = 0; tx < d->nx; tx++) {
                const uint8_t *s = doc_sel_tile(d, tx, ty);
                uint8_t *m = (uint8_t *)ie_tile_store_write(it.mask->store, ie_key(0, tx, ty));
                if (!m) {
                    doc_item_unref(&it);
                    return false;
                }
                for (int k = 0; k < IE_TILE_PIXELS; k++) m[k] = (uint8_t)(255 - (s ? s[k] : 0));
            }
    }
    if (doc_insert(d, &it, doc_insert_place(d, &it.depth), "Add adjustment layer")) return true;
    doc_item_unref(&it);
    return false;
}

const ie_text *ie_doc_text(const ie_doc *d, int i) {
    return item(d, i) && item(d, i)->text ? &item(d, i)->text->t : NULL;
}

static layer_text *text_new(const ie_doc *d, const ie_text *t) {
    layer_text *n = (layer_text *)calloc(1, sizeof *n);
    if (!n) return NULL;
    n->refs = 1;
    n->node = d->space ? doc_frame(d) : 0;
    n->t = *t;
    n->t.text[sizeof n->t.text - 1] = 0;
    n->t.font[sizeof n->t.font - 1] = 0;
    return n;
}

/* Name a text layer after its first line. */
static void text_name(char name[IE_LAYER_NAME_MAX], const char *text) {
    while (*text == '\n' || *text == ' ') text++;
    size_t n = strcspn(text, "\n");
    if (n > 40)
        for (n = 40; n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80;) n--;
    if (n) {
        memcpy(name, text, n);
        name[n] = 0;
    } else
        memcpy(name, "Text", 5);
}

typedef struct changes {
    ie_doc *d;
    const ie_tile_store *other;
    bool gone; /* looking for tiles that only the old pixels have */
} changes;

/* Mark the rectangle of a tile in which two sets of pixels differ. */
static void changed_visit(ie_tile_key k, const ie_tile *t, void *user) {
    const changes *c = (const changes *)user;
    const ie_tile *other = ie_tile_store_get(c->other, k);
    if (other == t || (c->gone && other)) return;
    static const uint8_t NONE[PX_MOST];
    const size_t bpp = ie_format_bpp(c->d->fmt);
    const uint8_t *a = (const uint8_t *)ie_tile_data(t);
    const uint8_t *b = other ? (const uint8_t *)ie_tile_data(other) : NULL;
    int x0 = IE_TILE_SIZE, y0 = IE_TILE_SIZE, x1 = 0, y1 = 0;
    for (int y = 0; y < IE_TILE_SIZE; y++) {
        const size_t row = (size_t)y * IE_TILE_SIZE * bpp;
        if (b && !memcmp(a + row, b + row, IE_TILE_SIZE * bpp)) continue;
        for (int x = 0; x < IE_TILE_SIZE; x++) {
            const size_t at = row + (size_t)x * bpp;
            if (!memcmp(a + at, b ? b + at : NONE, bpp)) continue;
            if (x < x0) x0 = x;
            if (x + 1 > x1) x1 = x + 1;
            if (y < y0) y0 = y;
            y1 = y + 1;
        }
    }
    const tile_part p = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };
    if (x0 < x1) doc_invalidate_part(c->d, k.tx, k.ty, p);
}

static void invalidate_changed(ie_doc *d, const ie_tile_store *was, const ie_tile_store *now) {
    changes c = { d, was, false };
    ie_tile_store_foreach(now, changed_visit, &c);
    c.other = now;
    c.gone = true;
    ie_tile_store_foreach(was, changed_visit, &c);
}

bool ie_doc_preview_text(ie_doc *d, int i, const ie_text *t, const uint8_t *font, size_t len, int index) {
    const ie_font_data one = { font, len, index };
    return ie_doc_preview_text_fonts(d, i, t, &one, 1);
}

bool ie_doc_preview_text_fonts(ie_doc *d, int i, const ie_text *t, const ie_font_data *fonts, int nfonts) {
    if (nfonts < 1) return false;
    if (doc_busy(d) || (i >= 0 && ie_doc_layer_kind(d, i) != IE_LAYER_TEXT) || i >= d->list.count) return false;
    layer_text *tx = text_new(d, t);
    layer_px *px = tx ? doc_text_render(d, &tx->t, fonts, nfonts) : NULL;
    /* Typing on in a text that is still being added belongs to the same step. */
    const bool adding = d->preview_open && d->preview_before.count != d->list.count;
    if (!px || !doc_preview_begin(d, i < 0 ? "Add text" : adding ? d->preview_label : "Edit text")) goto fail;
    if (i < 0) {
        layer_item it = doc_item_new(px, IE_LAYER_TEXT, "");
        text_name(it.props.name, tx->t.text);
        it.text = tx;
        const int at = doc_insert_place(d, &it.depth);
        if (!doc_list_insert(&d->list, at, &it)) goto fail;
        d->list.active = at;
        d->edit_mask = false;
        doc_invalidate_entry(d, at);
        return true;
    }
    layer_item *it = item(d, i);
    char was[IE_LAYER_NAME_MAX];
    text_name(was, it->text->t.text);
    if (!strcmp(was, it->props.name)) text_name(it->props.name, tx->t.text); /* unless renamed by hand */
    /* Only what looks different is made again, so that typing stays quick. */
    if (d->space) doc_invalidate_entry(d, i);
    layer_px *was_px = it->px;
    doc_text_unref(it->text);
    it->px = px;
    it->text = tx;
    if (d->space)
        doc_invalidate_entry(d, i);
    else
        invalidate_changed(d, was_px->store, px->store);
    doc_px_unref(was_px);
    return true;
fail:
    doc_px_unref(px);
    doc_text_unref(tx);
    return false;
}

/* ---- shapes ---- */

const ie_shape *ie_doc_shape(const ie_doc *d, int i) {
    return item(d, i) && item(d, i)->shape ? &item(d, i)->shape->s : NULL;
}

typedef struct changed_tiles {
    ie_doc *d;
    const ie_tile_store *other;
    ie_tile_store *keep; /* the new store, or NULL while going through it */
} changed_tiles;

static void changed_new(ie_tile_key k, const ie_tile *t, void *user) {
    const changed_tiles *c = (const changed_tiles *)user;
    const ie_tile *was = ie_tile_store_get(c->other, k);
    if (!was || (was != t && memcmp(ie_tile_data(was), ie_tile_data(t), ie_tile_bytes(t))))
        doc_invalidate_tile(c->d, k.tx, k.ty);
}

static void changed_gone(ie_tile_key k, const ie_tile *t, void *user) {
    (void)t;
    const changed_tiles *c = (const changed_tiles *)user;
    if (!ie_tile_store_get(c->other, k)) doc_invalidate_tile(c->d, k.tx, k.ty);
}

bool ie_doc_preview_shape(ie_doc *d, int i, const ie_shape *s) {
    if (doc_busy(d) || d->space || i >= d->list.count || (i >= 0 && ie_doc_layer_kind(d, i) != IE_LAYER_SHAPE))
        return false;
    layer_shape *sh = doc_shape_new(s);
    layer_px *px = sh ? doc_shape_render(d, &sh->s) : NULL;
    /* Dragging on with a shape that is still being added belongs to the same step. */
    const bool adding = d->preview_open && d->preview_before.count != d->list.count;
    if (!px || !doc_preview_begin(d, i < 0 ? "Add shape" : adding ? d->preview_label : "Edit shape")) goto fail;
    if (i < 0) {
        layer_item it = doc_item_new(px, IE_LAYER_SHAPE, "Shape");
        it.shape = sh;
        const int at = doc_insert_place(d, &it.depth);
        if (!doc_list_insert(&d->list, at, &it)) goto fail;
        d->list.active = at;
        d->edit_mask = false;
        doc_invalidate_entry(d, at);
        return true;
    }
    layer_item *it = item(d, i);
    const bool styled = doc_styled(it); /* effects reach further than the tiles that changed */
    if (styled)
        doc_invalidate_entry(d, i);
    else {
        /* Most of a large shape stays as it was; only draw again what did not. */
        changed_tiles c = { d, it->px->store, NULL };
        ie_tile_store_foreach(px->store, changed_new, &c);
        c.other = px->store;
        ie_tile_store_foreach(it->px->store, changed_gone, &c);
    }
    doc_px_unref(it->px);
    doc_shape_unref(it->shape);
    it->px = px;
    it->shape = sh;
    if (styled) doc_invalidate_entry(d, i);
    return true;
fail:
    doc_px_unref(px);
    doc_shape_unref(sh);
    return false;
}

bool ie_doc_load_shape(ie_doc *d, const ie_shape *s) {
    layer_item *it = item(d, d->list.count - 1);
    layer_shape *sh = it && it->kind == IE_LAYER_RASTER && !d->space ? doc_shape_new(s) : NULL;
    if (!sh) return false;
    it->shape = sh;
    it->kind = IE_LAYER_SHAPE;
    return true;
}

int ie_doc_shape_at(const ie_doc *d, int x, int y) {
    const int64_t tx = ie_floordiv(x, IE_TILE_SIZE), ty = ie_floordiv(y, IE_TILE_SIZE);
    for (int i = d->list.count - 1; i >= 0; i--) {
        const layer_item *it = &d->list.items[i];
        if (!it->shape || !it->props.visible) continue;
        const ie_tile *t = ie_tile_store_get(it->px->store, ie_key(0, tx, ty));
        const size_t bpp = ie_format_bpp(d->fmt);
        if (t && px_filled((const uint8_t *)ie_tile_data(t) +
                               ((size_t)(y - ty * IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(x - tx * IE_TILE_SIZE)) * bpp,
                           bpp))
            return i;
    }
    return -1;
}

/* ---- loading ---- */

bool ie_doc_load_entry(ie_doc *d, ie_layer_kind kind, int depth, const ie_layer_props *p, int x, int y, int w, int h,
                       const uint8_t *rgba) {
    return ie_doc_load_entry_px(d, kind, depth, p, x, y, w, h, IE_FMT_RGBA8, rgba);
}

bool ie_doc_load_entry_px(ie_doc *d, ie_layer_kind kind, int depth, const ie_layer_props *p, int x, int y, int w, int h,
                          ie_format fmt, const void *data) {
    if (depth < 0 || depth > IE_DOC_MAX_DEPTH) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item it = doc_item_new(px, kind == IE_LAYER_TEXT || kind == IE_LAYER_SHAPE ? IE_LAYER_RASTER : kind, "");
    it.props = doc_clean_props(p);
    it.depth = depth;
    if ((!data || doc_px_fill(d, px, x, y, w, h, fmt, data)) && doc_list_insert(&d->list, d->list.count, &it)) {
        d->list.active = d->list.count - 1;
        doc_invalidate_all(d);
        return true;
    }
    doc_px_unref(px);
    return false;
}

bool ie_doc_load_text(ie_doc *d, const ie_text *t) {
    layer_item *it = item(d, d->list.count - 1);
    layer_text *tx = it && it->kind == IE_LAYER_RASTER ? text_new(d, t) : NULL;
    if (!tx) return false;
    it->text = tx;
    it->kind = IE_LAYER_TEXT;
    return true;
}

bool ie_doc_load_mask(ie_doc *d, int x, int y, int w, int h, const uint8_t *hide) {
    layer_item *it = item(d, d->list.count - 1);
    layer_px *m = it && !it->mask ? doc_px_new(IE_FMT_A8) : NULL;
    if (!m || !doc_px_fill(d, m, x, y, w, h, IE_FMT_A8, hide)) {
        doc_px_unref(m);
        return false;
    }
    it->mask = m;
    doc_invalidate_all(d);
    return true;
}

/* ---- masks ---- */

bool ie_doc_has_mask(const ie_doc *d, int i) { return item(d, i) && item(d, i)->mask; }
const ie_tile_store *ie_doc_mask_store(const ie_doc *d, int i) {
    return ie_doc_has_mask(d, i) ? item(d, i)->mask->store : NULL;
}

/* A mask over the whole canvas made from an optional mask or selection tile:
 * out = 255 - in, or all 255 when `from` is NULL. */
static layer_px *inverse_mask(ie_doc *d, const layer_px *in) {
    if (d->space && in) return space_inverse(d, in);
    if (d->space) {
        layer_px *all = doc_px_new(IE_FMT_A8);
        if (all) all->outside = 255;
        return all;
    }
    const ie_tile_store *from = in ? in->store : NULL;
    layer_px *m = doc_px_new(IE_FMT_A8);
    for (int ty = 0; m && ty < d->ny; ty++)
        for (int tx = 0; m && tx < d->nx; tx++) {
            const ie_tile *t = from ? ie_tile_store_get(from, ie_key(0, tx, ty)) : NULL;
            const uint8_t *s = t ? (const uint8_t *)ie_tile_data(t) : NULL;
            ie_tile *n = ie_tile_new(IE_FMT_A8);
            if (!n) {
                doc_px_unref(m);
                return NULL;
            }
            uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(n);
            bool any = false;
            for (int k = 0; k < IE_TILE_PIXELS; k++) {
                o[k] = (uint8_t)(255 - (s ? s[k] : 0));
                any |= o[k] != 0;
            }
            if (!any) {
                ie_tile_unref(n);
                continue;
            }
            ie_tile_unref(ie_tile_store_swap(m->store, ie_key(0, tx, ty), n));
            if (!ie_tile_store_get(m->store, ie_key(0, tx, ty))) {
                doc_px_unref(m);
                return NULL;
            }
        }
    return m;
}

static bool set_mask(ie_doc *d, int i, layer_px *m, const char *label) {
    if (!doc_edit_begin(d, label)) {
        doc_px_unref(m);
        return false;
    }
    doc_px_unref(d->list.items[i].mask);
    d->list.items[i].mask = m;
    doc_invalidate_entry(d, i);
    return doc_edit_commit(d);
}

bool ie_doc_add_mask(ie_doc *d, int i, ie_mask_init init) {
    if (!item(d, i) || doc_busy(d) || item(d, i)->mask || (init == IE_MASK_FROM_SELECTION && !d->sel)) return false;
    layer_px *m = init == IE_MASK_SHOW_ALL ? doc_px_new(IE_FMT_A8)
                                           : inverse_mask(d, init == IE_MASK_FROM_SELECTION ? d->sel : NULL);
    if (!m || !set_mask(d, i, m, "Add layer mask")) return false;
    if (i == d->list.active) d->edit_mask = true;
    return true;
}

bool ie_doc_invert_mask(ie_doc *d, int i) {
    if (!ie_doc_has_mask(d, i)) return false;
    layer_px *m = inverse_mask(d, item(d, i)->mask);
    return m && set_mask(d, i, m, "Invert layer mask");
}

typedef struct bake {
    const layer_px *mask;
    ie_tile_store *out;
    bool ok;
} bake;
static void bake_visit(ie_tile_key k, const ie_tile *t, void *user) {
    bake *b = (bake *)user;
    const ie_tile *m = ie_tile_store_get(b->mask->store, k);
    if (!b->ok) return;
    if (!m) ie_tile_unref(ie_tile_store_swap(b->out, k, ie_tile_ref((ie_tile *)(uintptr_t)t)));
    uint8_t *o = m ? (uint8_t *)ie_tile_store_write(b->out, k) : NULL;
    if (!ie_tile_store_get(b->out, k)) {
        b->ok = false;
        return;
    }
    if (!m) return;
    const uint8_t *s = (const uint8_t *)ie_tile_data(t), *h = (const uint8_t *)ie_tile_data(m);
    const size_t bpp = ie_format_bpp(ie_tile_format(t));
    for (size_t p = 0; p < IE_TILE_PIXELS; p++) (void)px_scaled(bpp, o + p * bpp, s + p * bpp, 255u - h[p]);
}

bool ie_doc_remove_mask(ie_doc *d, int i, bool apply) {
    if (!ie_doc_has_mask(d, i)) return false;
    layer_item *it = item(d, i);
    if (i == d->list.active) d->edit_mask = false;
    if (!apply) return set_mask(d, i, NULL, "Delete layer mask");
    if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST) return false;
    layer_px *px = d->space ? space_selected(d, it->px, it->mask, true) : doc_px_new(d->fmt);
    if (!px) return false;
    px->wide = it->px->wide;
    bake b = { it->mask, px->store, true };
    if (!d->space) ie_tile_store_foreach(it->px->store, bake_visit, &b);
    if (!b.ok || !doc_edit_begin(d, "Apply layer mask")) {
        doc_px_unref(px);
        return false;
    }
    it = item(d, i);
    doc_invalidate_entry(d, i);
    doc_px_unref(it->px);
    doc_px_unref(it->mask);
    doc_text_unref(it->text);
    it->px = px;
    it->mask = NULL;
    it->text = NULL;
    doc_shape_unref(it->shape);
    it->shape = NULL;
    it->kind = IE_LAYER_RASTER;
    return doc_edit_commit(d);
}

/* ---- what painting changes ---- */

layer_px *doc_target_px(const ie_doc *d, ie_target *which) {
    const layer_item *it = item(d, d->list.active);
    const bool pixels = it && it->kind == IE_LAYER_RASTER;
    ie_target t = IE_TARGET_NONE;
    if (it && it->mask && (d->edit_mask || it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST))
        t = IE_TARGET_MASK;
    else if (pixels)
        t = IE_TARGET_PIXELS;
    if (which) *which = t;
    return t == IE_TARGET_MASK ? it->mask : t == IE_TARGET_PIXELS ? it->px : NULL;
}

ie_target ie_doc_target(const ie_doc *d) {
    ie_target t;
    (void)doc_target_px(d, &t);
    return t;
}
void ie_doc_edit_mask(ie_doc *d, bool on) {
    if (!d->stroke) d->edit_mask = on;
}
