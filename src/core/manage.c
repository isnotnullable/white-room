/* SPDX-License-Identifier: MIT */
/* The colour profile of a document, and how its colours are shown.
 *
 * The numbers in the layers belong to the document's profile. Its curve is
 * taken to be that of sRGB wherever light is added up, which is near enough for
 * every profile in use. What comes from or goes to the outside as plain RGBA8
 * is sRGB, and is converted here. */
#include "doc_internal.h"

#include <math.h>
#include <stdlib.h>

enum { ROW = IE_TILE_SIZE };

bool doc_managed(const ie_doc *d, ie_channel ch) { return d->profile && ie_channel_is_colour(ch); }

static void drop(ie_convert **c) {
    ie_convert_free(*c);
    *c = NULL;
}

/* Everything that was made for the profile or the look of before. */
static void forget(ie_doc *d) {
    drop(&d->to_srgb[0]);
    drop(&d->to_srgb[1]);
    drop(&d->from_srgb);
    drop(&d->show);
    d->show_tried = false;
    d->look_version++;
}

void doc_colours_free(ie_doc *d) {
    forget(d);
    ie_profile_unref(d->profile);
    ie_profile_unref((ie_profile *)(uintptr_t)d->look.proof);
    ie_profile_unref((ie_profile *)(uintptr_t)d->look.monitor);
}

static void swap_in(ie_doc *d, ie_profile **p) {
    ie_profile *t = d->profile;
    d->profile = *p;
    *p = t;
    forget(d);
}

/* ---- to and from sRGB ---- */

/* 16 bits when `real` is false. NULL only without memory: then colours stay as they are. */
static const ie_convert *to_srgb(ie_doc *d, bool real) {
    ie_convert **c = &d->to_srgb[real];
    const ie_format f = real ? IE_FMT_RGBA32F : IE_FMT_RGBA16;
    if (!*c) *c = ie_convert_new(d->profile, f, NULL, f, IE_INTENT_RELATIVE, true);
    return *c;
}

void doc_out_srgb(ie_doc *d, ie_channel ch, ie_format to, void *dst, ie_format from, const void *src, size_t n, int x,
                  int y) {
    if (!doc_managed(d, ch)) {
        px_to(to, dst, from, src, n, x, y);
        return;
    }
    const bool real = to == IE_FMT_RGBA32F;
    const ie_format f = real ? IE_FMT_RGBA32F : IE_FMT_RGBA16;
    const ie_convert *c = to_srgb(d, real);
    const size_t sb = ie_format_bpp(from), db = ie_format_bpp(to);
    float a[ROW * 4], b[ROW * 4]; /* any format fits */
    for (size_t k; n; n -= k, x += (int)k, src = (const uint8_t *)src + k * sb, dst = (uint8_t *)dst + k * db) {
        k = n < ROW ? n : ROW;
        ie_rgba_convert(f, a, from, src, k);
        if (c) ie_convert_row(c, b, a, k);
        px_to(to, dst, f, c ? b : a, k, x, y);
    }
}

void doc_in_srgb(ie_doc *d, ie_channel ch, void *dst, const uint8_t *src, size_t n) {
    if (doc_managed(d, ch) && !d->from_srgb)
        d->from_srgb = ie_convert_new(NULL, IE_FMT_RGBA8, d->profile, d->fmt, IE_INTENT_RELATIVE, true);
    if (doc_managed(d, ch) && d->from_srgb)
        ie_convert_row(d->from_srgb, dst, src, n);
    else
        ie_rgba_convert(d->fmt, dst, IE_FMT_RGBA8, src, n);
}

void doc_rgb_in(const ie_doc *cd, ie_channel ch, uint8_t out[3], const uint8_t rgb[3]) {
    ie_doc *d = (ie_doc *)(uintptr_t)cd; /* only the converter kept for it changes */
    const uint8_t in[4] = { rgb[0], rgb[1], rgb[2], 255 };
    uint8_t o[4];
    float px[4];
    doc_in_srgb(d, ch, px, in, 1);
    ie_rgba_convert(IE_FMT_RGBA8, o, d->fmt, px, 1);
    memcpy(out, o, 3);
}

/* ---- showing ---- */

bool doc_plain_view(const ie_doc *d, ie_channel ch) {
    if (!ie_channel_is_colour(ch)) return true;
    return !d->profile && !d->look.proof && !d->look.monitor && d->look.exposure == 0.0f;
}

void doc_show(ie_doc *d, ie_channel ch, uint8_t *dst, ie_format from, const void *src, size_t n, int x, int y) {
    if (doc_plain_view(d, ch)) {
        px_to(IE_FMT_RGBA8, dst, from, src, n, x, y);
        return;
    }
    const ie_look *l = &d->look;
    if (!d->show_tried) {
        d->show_tried = true;
        if (l->proof)
            d->show = ie_convert_new_proof(d->profile, l->proof, l->monitor, l->intent, l->black_point,
                                           l->gamut_warning, IE_FMT_RGBA16);
        else if (d->profile || l->monitor)
            d->show = ie_convert_new(d->profile, IE_FMT_RGBA16, l->monitor, IE_FMT_RGBA16, IE_INTENT_RELATIVE, true);
    }
    const float gain = powf(2.0f, l->exposure);
    const size_t sb = ie_format_bpp(from);
    uint16_t a[ROW * 4], b[ROW * 4];
    float f[ROW * 4];
    for (size_t k; n; n -= k, x += (int)k, src = (const uint8_t *)src + k * sb, dst += k * 4) {
        k = n < ROW ? n : ROW;
        if (l->exposure != 0.0f) {
            ie_channel_load(IE_CH_COLOUR, from, f, src, k);
            for (size_t i = 0; i < k; i++)
                for (int c = 0; c < 3; c++) f[i * 4 + (size_t)c] *= gain;
            ie_channel_store(IE_CH_COLOUR, IE_FMT_RGBA16, a, f, k);
        } else
            ie_rgba_convert(IE_FMT_RGBA16, a, from, src, k);
        if (d->show) ie_convert_row(d->show, b, a, k);
        ie_rgba16_dither(dst, d->show ? b : a, k, x, y);
    }
}

const ie_look *ie_doc_look(const ie_doc *d) { return &d->look; }

void ie_doc_set_look(ie_doc *d, const ie_look *to) {
    ie_look l;
    memset(&l, 0, sizeof l);
    if (to) l = *to;
    if (!(l.exposure > -20.0f && l.exposure < 20.0f)) l.exposure = 0.0f;
    if ((unsigned)l.intent >= IE_INTENT_COUNT) l.intent = IE_INTENT_RELATIVE;
    if (ie_profile_kind_of(l.monitor) != IE_PROFILE_RGB) l.monitor = NULL;
    const ie_look *w = &d->look;
    if (l.exposure == w->exposure && ie_profile_same(l.proof, w->proof) && ie_profile_same(l.monitor, w->monitor) &&
        l.intent == w->intent && l.black_point == w->black_point && l.gamut_warning == w->gamut_warning)
        return;
    l.proof = ie_profile_ref(l.proof);
    l.monitor = ie_profile_ref(l.monitor);
    const ie_look was = d->look;
    d->look = l;
    ie_profile_unref((ie_profile *)(uintptr_t)was.proof);
    ie_profile_unref((ie_profile *)(uintptr_t)was.monitor);
    forget(d);
    doc_invalidate_all(d);
}

/* ---- the profile ---- */

const ie_profile *ie_doc_profile(const ie_doc *d) { return d->profile; }

/* sRGB is always NULL, so that it costs nothing. False if it cannot be a document's. */
static bool clean_profile(const ie_profile **p) {
    if (ie_profile_kind_of(*p) != IE_PROFILE_RGB) return false;
    if (ie_profile_is_srgb(*p)) *p = NULL;
    return true;
}

bool ie_doc_load_profile(ie_doc *d, const ie_profile *p) {
    if (!clean_profile(&p)) return false;
    ie_profile *t = ie_profile_ref(p);
    swap_in(d, &t);
    ie_profile_unref(t);
    doc_invalidate_all(d);
    return true;
}

typedef struct profile_cmd {
    ie_doc *doc;
    ie_profile *other;
} profile_cmd;

static void profile_swap(void *p) {
    profile_cmd *c = (profile_cmd *)p;
    swap_in(c->doc, &c->other);
}
static void profile_free(void *p) {
    ie_profile_unref(((profile_cmd *)p)->other);
    free(p);
}

/* Opens an edit and puts the profile in. */
static bool profile_begin(ie_doc *d, const ie_profile *p, const char *label) {
    static const ie_undo_command SWAP = { profile_swap, profile_swap, profile_free };
    profile_cmd *c = (profile_cmd *)malloc(sizeof *c);
    if (!c) return false;
    c->doc = d;
    c->other = ie_profile_ref(p);
    if (!doc_edit_begin(d, label)) {
        profile_free(c);
        return false;
    }
    if (!ie_undo_record_command(d->undo, &SWAP, c)) return doc_edit_abort(d);
    profile_swap(c);
    return true;
}

bool ie_doc_assign_profile(ie_doc *d, const ie_profile *p) {
    if (!clean_profile(&p) || doc_busy(d)) return false;
    if (ie_profile_same(p, d->profile)) return true;
    if (!d->list.count) return ie_doc_load_profile(d, p);
    if (!profile_begin(d, p, "Assign profile")) return false;
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

typedef struct mover {
    const ie_convert *c;
    ie_tile_store *out;
    bool ok;
} mover;

static void move_visit(ie_tile_key k, const ie_tile *t, void *user) {
    mover *m = (mover *)user;
    if (!m->ok) return;
    uint8_t *o = (uint8_t *)ie_tile_store_write(m->out, k);
    if (!o) {
        m->ok = false;
        return;
    }
    const ie_format fmt = ie_tile_format(t);
    const size_t bpp = ie_format_bpp(fmt);
    const uint8_t *s = (const uint8_t *)ie_tile_data(t);
    uint16_t a[ROW * 4], b[ROW * 4];
    for (int y = 0; y < IE_TILE_SIZE; y++, o += ROW * bpp, s += ROW * bpp) {
        if (fmt == IE_FMT_RGBA8) { /* through 16 bits, so that noise hides the rounding */
            ie_rgba_convert(IE_FMT_RGBA16, a, fmt, s, ROW);
            ie_convert_row(m->c, b, a, ROW);
            ie_rgba16_dither(o, b, ROW, 0, y);
        } else
            ie_convert_row(m->c, o, s, ROW);
        for (size_t x = 0; x < ROW; x++)
            if (!px_filled(o + x * bpp, bpp)) memset(o + x * bpp, 0, bpp);
    }
}

bool ie_doc_convert_profile(ie_doc *d, const ie_profile *p, ie_intent intent, bool black_point) {
    if (!clean_profile(&p) || doc_busy(d)) return false;
    if (ie_profile_same(p, d->profile)) return true;
    if (!d->list.count) return ie_doc_load_profile(d, p);
    const ie_format f = d->fmt == IE_FMT_RGBA32F ? IE_FMT_RGBA32F : IE_FMT_RGBA16;
    ie_convert *c = ie_convert_new(d->profile, f, p, f, intent, black_point);
    if (!c || !profile_begin(d, p, "Convert to profile")) {
        ie_convert_free(c);
        return false;
    }
    bool ok = true;
    for (int i = 0; ok && i < d->list.count; i++) {
        layer_item *it = &d->list.items[i];
        if (!ie_channel_is_colour(ie_doc_layer_channel(d, i)) || !ie_tile_store_count(it->px->store)) continue;
        layer_px *px = doc_px_new(d->fmt);
        mover m = { c, px ? px->store : NULL, px && doc_px_like(px, it->px) };
        if (m.ok) ie_tile_store_foreach(it->px->store, move_visit, &m);
        ok = m.ok;
        if (!ok) {
            doc_px_unref(px);
            break;
        }
        doc_px_unref(it->px);
        it->px = px;
    }
    ie_convert_free(c);
    if (!ok) return doc_edit_abort(d);
    doc_invalidate_all(d);
    return doc_edit_commit(d);
}

bool ie_doc_add_image_layer_from(ie_doc *d, const char *name, int x, int y, int w, int h, ie_format fmt, const void *px,
                                 const ie_profile *from) {
    /* Layers for normals, roughness and the like hold no colours. */
    if (ie_profile_same(d->profile, from) || !ie_channel_is_colour(ie_doc_view_channel(d)))
        return ie_doc_add_image_layer_px(d, name, x, y, w, h, fmt, px);
    if (!ie_doc_size_ok(w, h)) return false;
    const ie_format to = fmt == IE_FMT_RGBA8 ? d->fmt : fmt; /* no more rounding than needed */
    const size_t W = (size_t)w, sb = ie_format_bpp(fmt), db = ie_format_bpp(to);
    ie_convert *c = ie_convert_new(from, fmt, d->profile, to, IE_INTENT_RELATIVE, true);
    uint8_t *o = c ? (uint8_t *)malloc(W * (size_t)h * db) : NULL;
    for (size_t r = 0; o && r < (size_t)h; r++) ie_convert_row(c, o + r * W * db, (const uint8_t *)px + r * W * sb, W);
    ie_convert_free(c);
    const bool ok = o && ie_doc_add_image_layer_px(d, name, x, y, w, h, to, o);
    free(o);
    return ok;
}
