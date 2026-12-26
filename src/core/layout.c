/* SPDX-License-Identifier: MIT */
/* Guides, snapping and several picked layers, see ie_layout.h. */
#include "doc_internal.h"
#include "ie/ie_layout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* ---- guides ----
 * Kept as an attachment, one "v <x>" or "h <y>" line each, so that undo and
 * projects carry them. */
#define LINE_MOST 32

/* Numbers are written without a decimal point, in 1/256 pixels, so that they
 * read the same whatever the locale is. */
static size_t guides_write(char *text, const ie_guide *g, int n) {
    size_t len = 0;
    for (int i = 0; i < n; i++) {
        if (!(fabs(g[i].at) < 1e7)) continue;
        len += (size_t)snprintf(text + len, LINE_MOST, "%c %lld\n", g[i].vertical ? 'v' : 'h',
                                (long long)llround(g[i].at * 256.0));
    }
    return len;
}

int ie_doc_guides(const ie_doc *d, ie_guide *out, int cap) {
    const char *p = (const char *)ie_doc_attachment(d, IE_GUIDES_ATTACHMENT, NULL);
    int n = 0;
    while (p && *p && n < IE_MAX_GUIDES) {
        if ((p[0] == 'v' || p[0] == 'h') && p[1] == ' ') {
            char *end;
            const long long v = strtoll(p + 2, &end, 10);
            if (end != p + 2) {
                if (n < cap) out[n] = (ie_guide){ p[0] == 'v', (double)v / 256.0 };
                n++;
            }
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return n;
}

bool ie_doc_set_guides(ie_doc *d, const ie_guide *g, int n, const char *label) {
    if (d->space || n < 0 || n > IE_MAX_GUIDES) return false;
    char text[IE_MAX_GUIDES * LINE_MOST];
    const size_t len = n ? guides_write(text, g, n) : 0;
    return ie_doc_set_attachment(d, IE_GUIDES_ATTACHMENT, len ? text : NULL, len, label);
}

bool ie_doc_load_guides(ie_doc *d, const ie_guide *g, int n) {
    if (d->space || n <= 0) return false;
    if (n > IE_MAX_GUIDES) n = IE_MAX_GUIDES;
    char text[IE_MAX_GUIDES * LINE_MOST];
    const size_t len = guides_write(text, g, n);
    return len && ie_doc_load_attachment(d, IE_GUIDES_ATTACHMENT, text, len);
}

bool doc_guides_follow(ie_doc *d, const double m[6], int w, int h) {
    ie_guide g[IE_MAX_GUIDES];
    const int n = ie_doc_guides(d, g, IE_MAX_GUIDES);
    if (!n) return true;
    int kept = 0;
    for (int i = 0; i < n; i++) {
        ie_guide q = g[i];
        /* A quarter turn makes a vertical guide horizontal. */
        if (q.vertical)
            q = m[3] == 0 ? (ie_guide){ true, m[0] * q.at + m[2] } : (ie_guide){ false, m[3] * q.at + m[5] };
        else
            q = m[1] == 0 ? (ie_guide){ false, m[4] * q.at + m[5] } : (ie_guide){ true, m[1] * q.at + m[2] };
        if (q.at >= 0 && q.at <= (q.vertical ? w : h)) g[kept++] = q;
    }
    char text[IE_MAX_GUIDES * LINE_MOST];
    const size_t len = guides_write(text, g, kept);
    return doc_attachment_record(d, IE_GUIDES_ATTACHMENT, len ? text : NULL, len);
}

int ie_doc_extras_besides_guides(const ie_doc *d) {
    return ie_doc_attachment_count(d) - (ie_doc_attachment(d, IE_GUIDES_ATTACHMENT, NULL) != NULL);
}

/* ---- snapping ---- */

void ie_snap_clear(ie_snap *s) {
    s->nx = s->ny = 0;
    s->grid = 0;
}

void ie_snap_line(ie_snap *s, bool vertical, double at) {
    if (vertical && s->nx < IE_SNAP_MAX) s->x[s->nx++] = at;
    if (!vertical && s->ny < IE_SNAP_MAX) s->y[s->ny++] = at;
}

void ie_snap_box(ie_snap *s, double x0, double y0, double x1, double y1) {
    ie_snap_line(s, true, x0);
    ie_snap_line(s, true, (x0 + x1) / 2);
    ie_snap_line(s, true, x1);
    ie_snap_line(s, false, y0);
    ie_snap_line(s, false, (y0 + y1) / 2);
    ie_snap_line(s, false, y1);
}

bool ie_snap_find(const ie_snap *s, bool vertical, const double *v, int n, double reach, double *shift, double *line) {
    const double *at = vertical ? s->x : s->y;
    const int count = vertical ? s->nx : s->ny;
    double best = reach;
    bool found = false;
    *shift = 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < count; k++) {
            const double d = at[k] - v[i];
            if (found ? fabs(d) < best : fabs(d) <= best) {
                best = fabs(d);
                *shift = d;
                *line = at[k];
                found = true;
            }
        }
    /* Guides and edges come before the grid: a fine grid has a line near
     * everything and would never let them be reached. */
    for (int i = 0; i < n && !found && s->grid > 0; i++)
        for (int k = i; k < n; k++) {
            const double to = round(v[k] / s->grid) * s->grid, d = to - v[k];
            if (found ? fabs(d) < best : fabs(d) <= best) {
                best = fabs(d);
                *shift = d;
                *line = to;
                found = true;
            }
        }
    return found;
}

bool ie_doc_layer_bounds(const ie_doc *d, int i, int *x0, int *y0, int *x1, int *y1) {
    if (d->space || i < 0 || i >= d->list.count) return false;
    doc_rect r = { INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN }, q;
    for (int k = ie_doc_layer_first(d, i); k <= i; k++) {
        if (!doc_px_bounds(d->list.items[k].px, &q)) continue;
        if (q.x0 < r.x0) r.x0 = q.x0;
        if (q.y0 < r.y0) r.y0 = q.y0;
        if (q.x1 > r.x1) r.x1 = q.x1;
        if (q.y1 > r.y1) r.y1 = q.y1;
    }
    if (r.x0 >= r.x1) return false;
    *x0 = (int)r.x0;
    *y0 = (int)r.y0;
    *x1 = (int)r.x1;
    *y1 = (int)r.y1;
    return true;
}

/* ---- several layers ---- */

static bool valid(const ie_doc *d, int i) { return i >= 0 && i < d->list.count; }

bool ie_doc_layer_picked(const ie_doc *d, int i) {
    return valid(d, i) && (i == d->list.active || d->list.items[i].picked);
}

int ie_doc_picked_count(const ie_doc *d) {
    int n = 0;
    for (int i = 0; i < d->list.count; i++) n += ie_doc_layer_picked(d, i);
    return n;
}

void doc_unpick(ie_doc *d) {
    for (int i = 0; i < d->list.count; i++) d->list.items[i].picked = false;
}

static void make_active(ie_doc *d, int i) {
    if (d->list.active != i) d->edit_mask = false;
    d->list.active = i;
}

void ie_doc_pick_layer(ie_doc *d, int i, bool on) {
    if (!valid(d, i) || doc_busy(d) || d->list.active < 0) return;
    d->list.items[d->list.active].picked = true;
    d->list.items[i].picked = on;
    if (on)
        make_active(d, i);
    else if (i == d->list.active) {
        int other = -1;
        for (int k = 0; k < d->list.count; k++)
            if (d->list.items[k].picked) other = k;
        if (other >= 0)
            make_active(d, other);
        else
            d->list.items[i].picked = true;
    }
}

void ie_doc_pick_range(ie_doc *d, int i) {
    if (!valid(d, i) || doc_busy(d) || d->list.active < 0) return;
    const int a = d->list.active, lo = a < i ? a : i, hi = a < i ? i : a;
    for (int k = lo; k <= hi; k++) d->list.items[k].picked = true;
    make_active(d, i);
}

int doc_moving(const ie_doc *d, uint8_t mark[IE_DOC_MAX_LAYERS]) {
    memset(mark, 0, IE_DOC_MAX_LAYERS);
    int roots = 0;
    /* From the top, so that a group is seen before what is picked inside it. */
    for (int i = d->list.count - 1; i >= 0; i--) {
        if (mark[i] || !ie_doc_layer_picked(d, i)) continue;
        for (int k = ie_doc_layer_first(d, i); k <= i; k++) mark[k] = 1;
        roots++;
    }
    return roots;
}

bool ie_doc_layer_moves(const ie_doc *d, int i) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    doc_moving(d, mark);
    return valid(d, i) && mark[i];
}

bool ie_doc_delete_picked(ie_doc *d) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    const int roots = doc_moving(d, mark), count = d->list.count;
    if (roots <= 1) return ie_doc_delete_layer(d, d->list.active);
    int gone = 0;
    for (int i = 0; i < count; i++) gone += mark[i];
    if (gone >= count) return false;
    uint8_t release[IE_DOC_MAX_LAYERS]; /* clipped to a layer that goes */
    for (int i = 0; i < count; i++) {
        const int base = ie_doc_clip_base(d, i);
        release[i] = base >= 0 && mark[base] && !mark[i];
    }
    if (!doc_edit_begin(d, "Delete layers")) return false;
    int active = 0, left = 0;
    for (int i = 0; i < count; i++)
        if (!mark[i]) {
            if (release[i]) d->list.items[i].props.clip = false;
            if (i < d->list.active) active = left;
            left++;
        }
    for (int i = count - 1; i >= 0; i--)
        if (mark[i]) doc_list_remove(&d->list, i);
    d->list.active = active;
    doc_unpick(d);
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_duplicate_picked(ie_doc *d) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    const int roots = doc_moving(d, mark), count = d->list.count;
    if (roots <= 1) return ie_doc_duplicate_layer(d, d->list.active);
    int extra = 0;
    for (int i = 0; i < count; i++) extra += mark[i];
    if (count + extra > IE_DOC_MAX_LAYERS || !doc_edit_begin(d, "Duplicate layers")) return false;
    int root[IE_DOC_MAX_LAYERS], n = 0;
    for (int i = count - 1; i >= 0; i--) /* the top of each run of marked entries */
        if (mark[i]) {
            root[n++] = i;
            i = ie_doc_layer_first(d, i);
        }
    doc_unpick(d);
    int active = -1;
    for (int r = 0; r < n; r++) { /* from the top, so that lower indices stay */
        const int before = d->list.count, at = doc_clip_top(d, root[r]) + 1;
        if (!doc_duplicate_entry(d, root[r])) return doc_edit_abort(d);
        const int size = d->list.count - before, top = at + size - 1;
        /* Copies made earlier are higher up and have moved. */
        if (active >= 0) active += size;
        d->list.items[top].picked = true;
        if (active < 0) active = top;
    }
    d->list.active = active;
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_group_picked(ie_doc *d, const char *name) {
    uint8_t mark[IE_DOC_MAX_LAYERS];
    const int roots = doc_moving(d, mark), count = d->list.count;
    if (roots <= 1) return ie_doc_group_layer(d, d->list.active, name);
    if (count >= IE_DOC_MAX_LAYERS || doc_busy(d)) return false;
    /* What is clipped to a picked layer comes along. */
    for (int i = 0; i < count; i++) {
        const int base = ie_doc_clip_base(d, i);
        if (base >= 0 && mark[base])
            for (int k = ie_doc_layer_first(d, i); k <= i; k++) mark[k] = 1;
    }
    /* Depths inside the new group count from each root; the group goes where the
     * topmost root is. */
    int depth[IE_DOC_MAX_LAYERS], root_depth = 0, top = -1, at_depth = 0;
    bool release[IE_DOC_MAX_LAYERS];
    for (int i = count - 1; i >= 0; i--) {
        const int base = ie_doc_clip_base(d, i);
        release[i] = mark[i] && base >= 0 && !mark[base];
        if (!mark[i]) continue;
        const bool inside = i + 1 < count && mark[i + 1] && d->list.items[i].depth > root_depth;
        if (!inside) root_depth = d->list.items[i].depth;
        if (top < 0) {
            top = i;
            at_depth = root_depth;
        }
        depth[i] = d->list.items[i].depth - root_depth;
    }
    for (int i = 0; i < count; i++)
        if (mark[i] && at_depth + 1 + depth[i] > IE_DOC_MAX_DEPTH) return false;
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return false;
    layer_item group = doc_item_new(px, IE_LAYER_GROUP, name);
    group.props.pass_through = true;
    group.depth = at_depth;
    layer_item *order = (layer_item *)malloc((size_t)(count + 1) * sizeof *order);
    if (!order || !doc_edit_begin(d, "Group layers")) {
        free(order);
        doc_px_unref(px);
        return false;
    }
    int n = 0, at = 0;
    for (int i = 0; i < count; i++) {
        if (!mark[i]) order[n++] = d->list.items[i];
        if (i != top) continue;
        for (int k = 0; k < count; k++) {
            if (!mark[k]) continue;
            order[n] = d->list.items[k];
            order[n].depth = at_depth + 1 + depth[k];
            order[n].picked = false;
            if (release[k]) order[n].props.clip = false;
            n++;
        }
        at = n++;
    }
    /* The list only changes its order, and grows by the group. */
    if (!doc_list_insert(&d->list, count, &group)) {
        free(order);
        doc_px_unref(px);
        return doc_edit_abort(d);
    }
    order[at] = d->list.items[count];
    memcpy(d->list.items, order, (size_t)(count + 1) * sizeof *order);
    free(order);
    d->list.active = at;
    doc_unpick(d);
    d->edit_mask = false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_show_picked(ie_doc *d, bool visible) {
    bool change = false;
    for (int i = 0; i < d->list.count; i++)
        change = change || (ie_doc_layer_picked(d, i) && d->list.items[i].props.visible != visible);
    if (!change) return true;
    if (!doc_edit_begin(d, visible ? "Show layers" : "Hide layers")) return false;
    for (int i = 0; i < d->list.count; i++)
        if (ie_doc_layer_picked(d, i)) d->list.items[i].props.visible = visible;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

int ie_doc_layer_at(const ie_doc *d, int x, int y) {
    if (d->space || x < 0 || y < 0 || x >= d->w || y >= d->h) return -1;
    const int tx = x / IE_TILE_SIZE, ty = y / IE_TILE_SIZE;
    const size_t at = (size_t)(y % IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(x % IE_TILE_SIZE);
    const size_t bpp = ie_format_bpp(d->fmt);
    for (int i = d->list.count - 1; i >= 0; i--) {
        const layer_item *it = &d->list.items[i];
        if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST || ie_doc_layer_channel(d, i) != d->channel)
            continue;
        bool shown = true; /* it and the groups around it */
        for (int k = i, depth = it->depth + 1; k < d->list.count && shown; k++) {
            if (d->list.items[k].depth >= depth) continue;
            depth = d->list.items[k].depth;
            shown = d->list.items[k].props.visible && d->list.items[k].props.opacity > 0.0f;
        }
        if (!shown) continue;
        const ie_tile *t = ie_tile_store_get(it->px->store, ie_key(0, tx, ty));
        if (!t || !px_filled((const uint8_t *)ie_tile_data(t) + at * bpp, bpp)) continue;
        if (it->mask && !it->props.mask_off) {
            const ie_tile *m = ie_tile_store_get(it->mask->store, ie_key(0, tx, ty));
            if (m && ((const uint8_t *)ie_tile_data(m))[at] == 255) continue;
        }
        return i;
    }
    return -1;
}
