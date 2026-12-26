/* SPDX-License-Identifier: MIT */
/* The layer tree: groups, masks, adjustment layers and lifted pixels.
 *
 * The list is walked from the bottom. A run of deeper entries belongs to the
 * group entry that follows it. An isolated group is composed on its own first
 * and then blended like a layer; a pass-through group's children go straight
 * onto what is below, and its opacity and mask fade between before and after.
 *
 * Entries clipped to another one are blended onto a solid copy of its colours,
 * which then gets the coverage of the original back.
 *
 * Layer effects are worked out for the part that is composed, before the rows
 * are. Shadows, glows and the outer stroke are blended under their layer; the
 * others onto a solid copy of it, like a clipped entry. */
#include "ie/ie_platform.h"
#include "infinite.h"
#include "style.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct comp {
    const ie_doc *d;
    const uint8_t *px[IE_DOC_MAX_LAYERS];   /* tile in the document's format, or NULL */
    const uint8_t *hide[IE_DOC_MAX_LAYERS]; /* mask tile, or NULL */
    const ie_adjust_prog *adj[IE_DOC_MAX_LAYERS];
    const uint8_t *sel; /* for lifted pixels */
    int x0, w;          /* first pixel and pixels per row */
    ie_channel channel;
    int16_t base[IE_DOC_MAX_LAYERS]; /* what the entry is clipped to, or -1 */
    const style_planes *style[IE_DOC_MAX_LAYERS];
    int y0;                                       /* the row where the style planes begin */
    const ie_tile_store *seen[IE_DOC_MAX_LAYERS]; /* the pixels, with filters */
} comp;

static bool shown(const layer_item *it) { return it->props.visible && it->props.opacity > 0.0f; }

bool doc_needs_tree(const ie_doc *d) {
    if (d->lift_on || (d->space && d->srgb_mix)) return true;
    for (int i = 0; i < d->list.count; i++) {
        const layer_item *it = &d->list.items[i];
        if (it->kind == IE_LAYER_GROUP || it->kind == IE_LAYER_ADJUST || it->mask || it->px->wide) return true;
        if (it->props.clip || it->props.blend == IE_BLEND_DISSOLVE) return true;
        if (!d->space && (doc_styled(it) || doc_has_filters(it))) return true;
    }
    return false;
}

static const ie_adjust_prog *prog_for(ie_doc *d, const ie_adjust *a) {
    int pick = 0;
    for (int i = 0; i < ADJUST_SLOTS; i++) {
        adjust_slot *s = &d->adjust[i];
        if (s->prog && memcmp(&s->key, a, sizeof *a) == 0) {
            s->used = ++d->adjust_clock;
            return s->prog;
        }
        if (s->used < d->adjust[pick].used) pick = i;
    }
    adjust_slot *s = &d->adjust[pick];
    ie_adjust_free(s->prog);
    s->prog = ie_adjust_prepare(a);
    s->key = *a;
    s->used = s->prog ? ++d->adjust_clock : 0;
    return s->prog;
}

void doc_to_f32(const ie_doc *d, ie_channel ch, ie_format fmt, float *dst, const void *src, size_t n) {
    ie_channel_load(doc_mix_channel(d, ch), fmt, dst, src, n);
}
void doc_from_f32(const ie_doc *d, ie_channel ch, ie_format fmt, void *dst, const float *src, size_t n) {
    ie_channel_store(doc_mix_channel(d, ch), fmt, dst, src, n);
}

/* Blend what the adjustment makes of the colours onto them. The adjustment
 * itself expects linear light, so plain numbers get that form for a moment. */
static void adjust_row(const comp *c, const ie_adjust_prog *p, float *acc, const float *weight, const ie_layer_props *q,
                       int y) {
    const size_t n = (size_t)c->w;
    const bool plain = doc_mix_encoded(c->d, c->channel), number = !ie_channel_is_colour(c->channel);
    const bool hdr = c->d->fmt == IE_FMT_RGBA32F;
    /* Some adjustments take light brighter than white as it is. */
    const bool bright = hdr && !number && ie_adjust_unbounded(&q->adjust);
    const float most = bright ? IE_F32_MOST : 1.0f;
    float was[IE_TILE_SIZE * 4], now[IE_TILE_SIZE * 4], peak[IE_TILE_SIZE];
    for (size_t x = 0; x < n; x++) {
        const float a = acc[x * 4 + 3];
        /* Adjustments are made for 0 to 1. A colour brighter than white is scaled
         * down to that for a moment, so that it keeps its hue and its strength. */
        peak[x] = 1.0f;
        if (hdr && !bright && a > 0.0f)
            for (size_t v = x * 4; v < x * 4 + 3; v++) peak[x] = fmaxf(peak[x], acc[v] / a);
        for (size_t v = x * 4; v < x * 4 + 3; v++) {
            const float u = a > 0.0f ? acc[v] / a / peak[x] : 0.0f;
            was[v] = u < 0.0f ? 0.0f : u > most ? most : u;
            now[v] = plain ? ie_srgb_to_linear(was[v]) : was[v];
            if (number) was[v] = now[v]; /* numbers have always been blended in this form */
        }
        was[x * 4 + 3] = now[x * 4 + 3] = a > 0.0f ? 1.0f : 0.0f;
    }
    if (bright)
        ie_adjust_span_hdr(p, now, n, NULL, 1.0f, IE_BLEND_NORMAL);
    else
        ie_adjust_span(p, now, n, NULL, 1.0f, IE_BLEND_NORMAL);
    for (size_t x = 0; x < n; x++) {
        const float k = now[x * 4 + 3] * (weight ? weight[x] : 1.0f);
        for (size_t v = x * 4; v < x * 4 + 3; v++) now[v] = (plain && !number ? ie_linear_to_srgb(now[v]) : now[v]) * k;
        now[x * 4 + 3] = k;
    }
    if (bright)
        ie_composite_row_hdr(was, now, n, q->blend, q->opacity, plain, y);
    else
        ie_composite_row(was, now, n, q->blend, q->opacity, plain && !number, y);
    for (size_t x = 0; x < n; x++)
        for (size_t v = x * 4; v < x * 4 + 3; v++)
            acc[v] = (number ? ie_linear_to_srgb(was[v]) : was[v]) * peak[x] * acc[x * 4 + 3];
}

static void compose_range(const comp *c, int lo, int hi, int depth, float *acc, int y);

/* The entry at the same depth that the one at i belongs to: i itself or a group. */
static int head_of(const comp *c, int i, int hi, int depth) {
    while (i < hi - 1 && c->d->list.items[i].depth > depth) i++;
    return i;
}

/* The pixels of a layer, or of a group on its own, with the mask. */
static bool entry_row(const comp *c, int first, int i, int depth, const float *weight, float *buf, int y) {
    const size_t row = (size_t)y * IE_TILE_SIZE + (size_t)c->x0, n = (size_t)c->w;
    const layer_item *it = &c->d->list.items[i];
    if (it->kind == IE_LAYER_GROUP) {
        if (first == i) return false;
        memset(buf, 0, n * 4 * sizeof(float));
        compose_range(c, first, i, depth + 1, buf, y);
    } else {
        if (!c->px[i]) {
            if (!c->style[i]) return false;
            memset(buf, 0, n * 4 * sizeof(float));
            return true;
        }
        doc_to_f32(c->d, c->channel, c->d->fmt, buf, c->px[i] + row * ie_format_bpp(c->d->fmt), n);
        if (c->sel && c->d->lift_on && i == c->d->lift_hi)
            for (size_t x = 0; x < n; x++) {
                const float k = (float)(255 - c->sel[row + x]) / 255.0f;
                for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= k;
            }
    }
    if (weight)
        for (size_t x = 0; x < n; x++)
            for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= weight[x];
    return true;
}

/* One colour of an effect over a row, as much as `cover` says. */
static void effect_row(const comp *c, const uint8_t rgb[4], int blend, float opacity, const float *cover,
                       const float *times, float *acc, int y) {
    const size_t n = (size_t)c->w;
    if (!cover || !(opacity > 0.0f)) return;
    bool any = false;
    for (size_t x = 0; x < n && !any; x++) any = cover[x] > 0.0f;
    if (!any) return;
    uint8_t own[4] = { 0, 0, 0, 255 };
    doc_rgb_in(c->d, c->channel, own, rgb);
    float colour[4], src[IE_TILE_SIZE * 4];
    doc_to_f32(c->d, c->channel, IE_FMT_RGBA8, colour, own, 1);
    for (size_t x = 0; x < n; x++) {
        const float k = cover[x] * (times ? times[x] : 1.0f);
        for (size_t v = 0; v < 4; v++) src[x * 4 + v] = colour[v] * k;
    }
    doc_blend_row(c->d, acc, src, n, (ie_blend)blend, opacity, doc_mix_encoded(c->d, c->channel), y);
}

/* A row of a plane, or NULL. */
static const float *plane_row(const comp *c, const style_planes *s, int plane, int y) {
    return s->p[plane] ? s->p[plane] + (size_t)(y - c->y0) * (size_t)s->w : NULL;
}

/* What lies under the layer. */
static void effects_under(const comp *c, int i, float *acc, int y) {
    const layer_item *it = &c->d->list.items[i];
    const ie_style_item *t = it->props.style.item;
    const style_planes *s = c->style[i];
    const float o = it->props.opacity;
    const ie_style_item *drop = &t[IE_STYLE_DROP_SHADOW], *glow = &t[IE_STYLE_OUTER_GLOW];
    const ie_style_item *line = &t[IE_STYLE_STROKE], *bevel = &t[IE_STYLE_BEVEL];
    effect_row(c, drop->rgb, drop->blend, drop->opacity * o, plane_row(c, s, STYLE_DROP, y), NULL, acc, y);
    effect_row(c, glow->rgb, glow->blend, glow->opacity * o, plane_row(c, s, STYLE_GLOW, y), NULL, acc, y);
    effect_row(c, line->rgb, line->blend, line->opacity * o, plane_row(c, s, STYLE_STROKE_OUT, y), NULL, acc, y);
    if (s->under) {
        const float *under = s->under + (size_t)(y - c->y0) * (size_t)s->w;
        effect_row(c, bevel->shade, bevel->shade_blend, bevel->shade_opacity * o, plane_row(c, s, STYLE_DARK, y), under,
                   acc, y);
        effect_row(c, bevel->rgb, bevel->blend, bevel->opacity * o, plane_row(c, s, STYLE_LIGHT, y), under, acc, y);
    }
}

/* What lies on the layer: `buf` is its row, and keeps its coverage. */
static void effects_over(const comp *c, int i, float *buf, int y) {
    const layer_item *it = &c->d->list.items[i];
    const ie_style_item *t = it->props.style.item;
    const style_planes *s = c->style[i];
    const size_t n = (size_t)c->w;
    float cover[IE_TILE_SIZE], all[IE_TILE_SIZE];
    for (size_t x = 0; x < n; x++) {
        const float a = cover[x] = buf[x * 4 + 3];
        all[x] = a > 0.0f ? 1.0f : 0.0f;
        if (a > 0.0f)
            for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] /= a;
    }
    const ie_style_item *fill = &t[IE_STYLE_OVERLAY], *glow = &t[IE_STYLE_INNER_GLOW];
    const ie_style_item *shadow = &t[IE_STYLE_INNER_SHADOW], *line = &t[IE_STYLE_STROKE];
    const ie_style_item *bevel = &t[IE_STYLE_BEVEL];
    if (fill->on) effect_row(c, fill->rgb, fill->blend, fill->opacity, all, NULL, buf, y);
    effect_row(c, glow->rgb, glow->blend, glow->opacity, plane_row(c, s, STYLE_GLOW_IN, y), all, buf, y);
    effect_row(c, shadow->rgb, shadow->blend, shadow->opacity, plane_row(c, s, STYLE_SHADOW_IN, y), all, buf, y);
    effect_row(c, line->rgb, line->blend, line->opacity, plane_row(c, s, STYLE_STROKE_IN, y), all, buf, y);
    if (bevel->where != IE_BEVEL_OUTER) {
        effect_row(c, bevel->shade, bevel->shade_blend, bevel->shade_opacity, plane_row(c, s, STYLE_DARK, y), all, buf,
                   y);
        effect_row(c, bevel->rgb, bevel->blend, bevel->opacity, plane_row(c, s, STYLE_LIGHT, y), all, buf, y);
    }
    for (size_t x = 0; x < n; x++)
        for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= cover[x];
}

/* Blend entry i, whose lowest child is `first`, with everything clipped to it. */
static void draw_entry(const comp *c, int first, int i, int hi, int depth, float *acc, int y) {
    const size_t row = (size_t)y * IE_TILE_SIZE + (size_t)c->x0, n = (size_t)c->w;
    const layer_item *it = &c->d->list.items[i];
    const bool encoded = doc_mix_encoded(c->d, c->channel);
    if (!shown(it)) return;
    const uint8_t *hide = c->hide[i] ? c->hide[i] + row : NULL;
    float weight[IE_TILE_SIZE], buf[IE_TILE_SIZE * 4];
    if (hide)
        for (size_t x = 0; x < n; x++) weight[x] = (float)(255 - hide[x]) / 255.0f;

    if (it->kind == IE_LAYER_ADJUST) {
        if (c->adj[i]) adjust_row(c, c->adj[i], acc, hide ? weight : NULL, &it->props, y);
        return;
    }
    bool clips = false;
    for (int k = i + 1; k < hi && !clips; k++) clips = c->base[k] == i;
    const bool through = it->kind == IE_LAYER_GROUP && it->props.pass_through;
    if (through && !clips) {
        if (first == i) return;
        const bool fade = hide || it->props.opacity < 1.0f;
        if (fade) memcpy(buf, acc, n * 4 * sizeof(float));
        compose_range(c, first, i, depth + 1, acc, y);
        if (fade)
            for (size_t x = 0; x < n; x++) {
                const float k = it->props.opacity * (hide ? weight[x] : 1.0f);
                for (size_t v = x * 4; v < x * 4 + 4; v++) acc[v] = buf[v] + (acc[v] - buf[v]) * k;
            }
        return;
    }
    if (!entry_row(c, first, i, depth, hide ? weight : NULL, buf, y)) return;
    if (clips) {
        float cover[IE_TILE_SIZE];
        for (size_t x = 0; x < n; x++) {
            const float a = cover[x] = buf[x * 4 + 3];
            if (a > 0.0f)
                for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] /= a;
        }
        for (int k = i + 1; k < hi; k++) {
            const int from = k;
            k = head_of(c, k, hi, depth);
            if (c->base[k] == i) draw_entry(c, from, k, hi, depth, buf, y);
        }
        for (size_t x = 0; x < n; x++)
            for (size_t v = x * 4; v < x * 4 + 4; v++) buf[v] *= cover[x];
    }
    if (c->style[i]) {
        effects_under(c, i, acc, y);
        effects_over(c, i, buf, y);
    }
    doc_blend_row(c->d, acc, buf, n, through ? IE_BLEND_NORMAL : it->props.blend, it->props.opacity, encoded, y);
}

static void compose_range(const comp *c, int lo, int hi, int depth, float *acc, int y) {
    for (int i = lo; i < hi; i++) {
        const int first = i;
        i = head_of(c, i, hi, depth);
        if (c->base[i] < 0) draw_entry(c, first, i, hi, depth, acc, y);
    }
}

/* The tile of a store at k. In infinite documents it may have to be enlarged
 * from a coarser one; such buffers are kept in *made until the end. */
typedef struct made {
    struct made *next;
    uint8_t px[];
} made;
static const uint8_t *layer_tile(const ie_doc *d, const layer_px *p, ie_tile_key k, made **list) {
    if (!d->space) {
        const ie_tile *t = ie_tile_store_get(p->store, k);
        return t ? (const uint8_t *)ie_tile_data(t) : NULL;
    }
    const size_t size = IE_TILE_PIXELS * ie_format_bpp(ie_tile_store_format(p->store));
    made *m = (made *)malloc(sizeof *m + size);
    if (!m) return NULL;
    const uint8_t *t = space_tile(d, p, (int32_t)k.tx, m->px);
    if (!t && p->outside) {
        memset(m->px, p->outside, size);
        t = m->px;
    }
    if (t != m->px) {
        free(m);
        return t;
    }
    m->next = *list;
    *list = m;
    return t;
}

/* ---- layer effects ---- */

typedef struct style_job {
    const comp *c;
    int entry[IE_DOC_MAX_LAYERS], n;
    style_planes *planes; /* one per entry[] */
    int64_t x0, y0;       /* of the part, in the picture */
    int w, h;
    bool ok;
} style_job;

/* Is there anything of the layer within `reach` of this tile? */
static bool near_pixels(const ie_doc *d, const ie_tile_store *store, ie_tile_key k, int reach) {
    const int64_t r = (reach + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    for (int64_t ty = k.ty - r; ty <= k.ty + r; ty++)
        for (int64_t tx = k.tx - r; tx <= k.tx + r; tx++) {
            const int64_t x = d->wrap ? ie_floormod(tx, d->nx) : tx, y = d->wrap ? ie_floormod(ty, d->ny) : ty;
            if (ie_tile_store_get(store, ie_key(0, x, y))) return true;
        }
    return false;
}

/* The alpha of the layer, with its mask, in the rectangle from (x0, y0). */
static void shape_of(const ie_doc *d, int i, const ie_tile_store *store, int64_t x0, int64_t y0, int w, int h,
                     float *out) {
    const layer_item *it = &d->list.items[i];
    const size_t bpp = ie_format_bpp(d->fmt);
    const bool lifted = d->lift_on && d->lift_sel && i == d->lift_hi && d->sel;
    for (int y = 0; y < h; y++) {
        float *o = out + (size_t)y * (size_t)w;
        int64_t py = y0 + y;
        if (d->wrap) py = ie_floormod(py, d->h);
        const int64_t ty = ie_floordiv(py, IE_TILE_SIZE);
        for (int x = 0; x < w;) {
            int64_t px = x0 + x;
            if (d->wrap) px = ie_floormod(px, d->w);
            const int64_t tx = ie_floordiv(px, IE_TILE_SIZE);
            int n = (int)((tx + 1) * IE_TILE_SIZE - px);
            if (n > w - x) n = w - x;
            if (d->wrap && n > d->w - px) n = (int)(d->w - px);
            const size_t at = (size_t)(py - ty * IE_TILE_SIZE) * IE_TILE_SIZE + (size_t)(px - tx * IE_TILE_SIZE);
            const ie_tile_key k = ie_key(0, tx, ty);
            const ie_tile *t = ie_tile_store_get(store, k);
            if (!t)
                memset(o + x, 0, (size_t)n * sizeof *o);
            else {
                const uint8_t *p = (const uint8_t *)ie_tile_data(t) + at * bpp;
                for (int j = 0; j < n; j++, p += bpp) {
                    if (bpp == 16)
                        o[x + j] = px_alpha_f32(p);
                    else if (bpp == 8) {
                        uint16_t a;
                        memcpy(&a, p + 6, 2);
                        o[x + j] = (float)a / 65535.0f;
                    } else
                        o[x + j] = (float)p[3] / 255.0f;
                }
                if (it->mask && !it->props.mask_off) {
                    const ie_tile *m = ie_tile_store_get(it->mask->store, k);
                    const uint8_t *hide = m ? (const uint8_t *)ie_tile_data(m) + at : NULL;
                    for (int j = 0; hide && j < n; j++) o[x + j] *= (float)(255 - hide[j]) / 255.0f;
                }
                if (lifted) {
                    const ie_tile *m = ie_tile_store_get(d->sel->store, k);
                    const uint8_t *gone = m ? (const uint8_t *)ie_tile_data(m) + at : NULL;
                    for (int j = 0; gone && j < n; j++) o[x + j] *= (float)(255 - gone[j]) / 255.0f;
                }
            }
            x += n;
        }
    }
}

static void style_work(void *user, int j) {
    style_job *s = (style_job *)user;
    const ie_doc *d = s->c->d;
    const int i = s->entry[j];
    const ie_style *style = &d->list.items[i].props.style;
    const int m = ie_style_reach(style) + 1, W = s->w + 2 * m, H = s->h + 2 * m;
    float *alpha = (float *)malloc((size_t)W * (size_t)H * sizeof *alpha);
    if (alpha) shape_of(d, i, s->c->seen[i], s->x0 - m, s->y0 - m, W, H, alpha);
    if (!alpha || !style_render(style, alpha, s->w, s->h, m, &s->planes[j])) s->ok = false;
    free(alpha);
}

typedef struct compose_job {
    const comp *c;
    int lo, hi, depth, y0, y1, h;
    ie_format fmt;
    uint8_t *out;
    float base[4];
} compose_job;

enum { BAND = 16 }; /* rows per piece of work */

static void compose_band(void *user, int band) {
    const compose_job *j = (const compose_job *)user;
    const comp *c = j->c;
    const size_t bpp = ie_format_bpp(j->fmt), n = (size_t)c->w;
    float acc[IE_TILE_SIZE * 4];
    const int from = j->y0 + band * BAND, to = from + BAND < j->y1 ? from + BAND : j->y1;
    for (int y = from; y < to; y++) {
        uint8_t *line = j->out + (size_t)y * IE_TILE_SIZE * bpp, *o = line + (size_t)c->x0 * bpp;
        if (y >= j->h) {
            memset(line, 0, IE_TILE_SIZE * bpp);
            continue;
        }
        for (size_t x = 0; x < n; x++) memcpy(acc + x * 4, j->base, sizeof j->base);
        compose_range(c, j->lo, j->hi, j->depth, acc, y);
        if (j->fmt == IE_FMT_RGBA8 && c->d->fmt != IE_FMT_RGBA8) {
            uint16_t fine[IE_TILE_SIZE * 4];
            doc_from_f32(c->d, c->channel, IE_FMT_RGBA16, fine, acc, n);
            ie_rgba16_dither(o, fine, n, c->x0, y);
        } else
            doc_from_f32(c->d, c->channel, j->fmt, o, acc, n);
    }
}

bool doc_compose(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, ie_format fmt,
                 void *out) {
    return doc_compose_part(d, lo, hi, k, clip, ch, based, fmt, out, NULL);
}

bool doc_compose_part(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, ie_format fmt,
                      void *out, const tile_part *part) {
    comp c;
    made *extra = NULL;
    if (d->space) clip = false;
    c.channel = ch;
    c.d = d;
    c.x0 = part ? part->x0 : 0;
    int x1 = part ? part->x1 : IE_TILE_SIZE;
    c.sel = d->lift_on && d->lift_sel ? layer_tile(d, d->sel, k, &extra) : NULL;
    int h = IE_TILE_SIZE;
    if (clip) {
        if (k.tx < 0 || k.ty < 0 || k.tx >= d->nx || k.ty >= d->ny) return false;
        if (d->w - k.tx * IE_TILE_SIZE < x1) x1 = (int)(d->w - k.tx * IE_TILE_SIZE);
        if (d->h - k.ty * IE_TILE_SIZE < h) h = (int)(d->h - k.ty * IE_TILE_SIZE);
    }
    bool any = false;
    const bool clips = doc_has_clips(d);
    for (int i = lo; i < hi; i++) {
        const layer_item *it = &d->list.items[i];
        const int base = clips ? ie_doc_clip_base(d, i) : -1;
        c.base[i] = (int16_t)(base >= lo ? base : -1);
        c.px[i] = c.hide[i] = NULL;
        c.adj[i] = NULL;
        c.style[i] = NULL;
        /* Groups let every channel through; what is inside them counts. */
        if (!shown(it) || (it->kind != IE_LAYER_GROUP && ie_doc_layer_channel(d, i) != ch)) continue;
        const bool gone = d->lift_on && !d->lift_sel && i >= d->lift_lo && i <= d->lift_hi;
        if (it->kind == IE_LAYER_ADJUST) {
            if (!gone) c.adj[i] = prog_for(d, &it->props.adjust);
        } else if (!gone) {
            c.seen[i] = it->px->store;
            if (!d->space && doc_has_filters(it)) {
                /* Layer effects look further than the tile. */
                const int64_t m = doc_styled(it) ? ie_style_reach(&it->props.style) + 1 : 0;
                c.seen[i] = doc_filtered_store(d, i, k.tx * IE_TILE_SIZE - m, k.ty * IE_TILE_SIZE - m,
                                               (k.tx + 1) * IE_TILE_SIZE + m, (k.ty + 1) * IE_TILE_SIZE + m);
                const ie_tile *t = ie_tile_store_get(c.seen[i], k);
                c.px[i] = t ? (const uint8_t *)ie_tile_data(t) : NULL;
            } else
                c.px[i] = layer_tile(d, it->px, k, &extra);
            any |= c.px[i] != NULL;
        }
        if (it->props.blend == IE_BLEND_DISSOLVE) c.x0 = 0; /* its grain counts from the start of a row */
        if (it->mask && !it->props.mask_off) c.hide[i] = layer_tile(d, it->mask, k, &extra);
    }
    style_job styles;
    styles.n = 0;
    for (int i = lo; i < hi && !d->space; i++) {
        const layer_item *it = &d->list.items[i];
        if (!shown(it) || !doc_styled(it) || ie_doc_layer_channel(d, i) != ch) continue;
        if (d->lift_on && !d->lift_sel && i >= d->lift_lo && i <= d->lift_hi) continue;
        if (!near_pixels(d, c.seen[i], k, ie_style_reach(&it->props.style) + 1)) continue;
        styles.entry[styles.n++] = i;
        any = true;
    }
#define DROP_EXTRA()                                                                                                   \
    while (extra) {                                                                                                    \
        made *m = extra;                                                                                               \
        extra = m->next;                                                                                               \
        free(m);                                                                                                       \
    }
    if (!any && !based) {
        DROP_EXTRA();
        return false;
    } /* adjusting nothing gives nothing */
    /* The range may be the inside of a group. */
    int depth = d->list.items[hi - 1].depth;
    c.w = x1 - c.x0;
    c.y0 = part ? part->y0 : 0;
    const int y1 = part ? part->y1 : IE_TILE_SIZE;
    styles.planes = NULL;
    if (styles.n && c.w > 0 && y1 > c.y0) {
        styles.c = &c;
        styles.x0 = k.tx * IE_TILE_SIZE + c.x0;
        styles.y0 = k.ty * IE_TILE_SIZE + c.y0;
        styles.w = c.w;
        styles.h = y1 - c.y0;
        styles.ok = true;
        styles.planes = (style_planes *)calloc((size_t)styles.n, sizeof *styles.planes);
        if (styles.planes) {
            ie_parallel(styles.n, style_work, &styles);
            /* Without memory the layer shows without its effects. */
            for (int s = 0; s < styles.n; s++)
                if (styles.planes[s].w) c.style[styles.entry[s]] = &styles.planes[s];
        }
    }
    compose_job j = {
        &c, lo, hi, depth, part ? part->y0 : 0, part ? part->y1 : IE_TILE_SIZE, h, fmt, (uint8_t *)out, { 0, 0, 0, 0 }
    };
    if (based) {
        uint8_t def[4];
        ie_channel_default(ch, def);
        doc_to_f32(d, ch, IE_FMT_RGBA8, j.base, def, 1);
    }
    const size_t bpp = ie_format_bpp(fmt);
    if (x1 < IE_TILE_SIZE && !part) /* right of the canvas */
        for (int y = 0; y < h; y++)
            memset((uint8_t *)out + ((size_t)y * IE_TILE_SIZE + (size_t)x1) * bpp, 0,
                   (size_t)(IE_TILE_SIZE - x1) * bpp);
    const int bands = (j.y1 - j.y0 + BAND - 1) / BAND;
    if (c.w > 0) ie_parallel(bands, compose_band, &j);
    for (int s = 0; styles.planes && s < styles.n; s++) style_planes_free(&styles.planes[s]);
    free(styles.planes);
    DROP_EXTRA();
#undef DROP_EXTRA
    return true;
}

void px_over(ie_format fmt, uint8_t *o, const uint8_t *s, size_t n) {
    const size_t bpp = ie_format_bpp(fmt);
    for (size_t i = 0; i < n; i++, o += bpp, s += bpp) {
        if (!px_filled(s, bpp)) continue;
        if (px_opaque(s, bpp) || !px_filled(o, bpp)) {
            memcpy(o, s, bpp);
            continue;
        }
        float x[4], y[4];
        ie_channel_load(IE_CH_COLOUR, fmt, x, o, 1);
        ie_channel_load(IE_CH_COLOUR, fmt, y, s, 1);
        ie_composite_span(x, y, 1, IE_BLEND_NORMAL, 1.0f);
        ie_channel_store(IE_CH_COLOUR, fmt, o, x, 1);
    }
}

typedef struct px_ctx {
    ie_doc *d;
    ie_tile_store *out;
    int lo, hi;
    bool clip, ok;
    ie_channel channel;
} px_ctx;

static void px_visit(ie_tile_key k, const ie_tile *t, void *user) {
    px_ctx *c = (px_ctx *)user;
    (void)t;
    if (!c->ok || ie_tile_store_get(c->out, k)) return;
    ie_tile *n = ie_tile_new(c->d->fmt);
    if (!n) {
        c->ok = false;
        return;
    }
    if (!doc_compose(c->d, c->lo, c->hi, k, c->clip, c->channel, false, c->d->fmt,
                     (void *)(uintptr_t)ie_tile_data(n))) {
        ie_tile_unref(n);
        return;
    }
    ie_tile_unref(ie_tile_store_swap(c->out, k, n));
    if (!ie_tile_store_get(c->out, k)) c->ok = false;
}

/* Filters and effects also put pixels into tiles around the layer's own. */
typedef struct around_ctx {
    px_ctx *px;
    int64_t r;
} around_ctx;

static void around_visit(ie_tile_key k, const ie_tile *t, void *user) {
    const around_ctx *a = (const around_ctx *)user;
    const ie_doc *d = a->px->d;
    for (int64_t ty = k.ty - a->r; ty <= k.ty + a->r; ty++)
        for (int64_t tx = k.tx - a->r; tx <= k.tx + a->r; tx++) {
            const int64_t x = d->wrap ? ie_floormod(tx, d->nx) : tx, y = d->wrap ? ie_floormod(ty, d->ny) : ty;
            px_visit(ie_key(0, x, y), t, a->px);
        }
}

layer_px *doc_compose_px(ie_doc *d, int lo, int hi, bool clip, ie_channel ch) {
    layer_px *px = doc_px_new(d->fmt);
    if (!px) return NULL;
    /* What effects add beyond the canvas is not kept, unless the layers are
     * larger than the canvas anyway. */
    bool styled = false, wide = false;
    for (int i = lo; i < hi; i++) {
        styled |= !d->space && (doc_styled(&d->list.items[i]) || doc_has_filters(&d->list.items[i]));
        wide |= d->list.items[i].px->wide;
    }
    if (styled && !wide) clip = true;
    px_ctx c = { d, px->store, lo, hi, clip, true, ch };
    for (int i = lo; i < hi; i++) {
        const layer_item *it = &d->list.items[i];
        const bool filtered = !d->space && doc_has_filters(it);
        if (!d->space && (doc_styled(it) || filtered)) {
            int reach = doc_styled(it) ? ie_style_reach(&it->props.style) : 0;
            const int more = filtered ? doc_filters_reach(d, i) : 0;
            if (more < 0) /* anywhere on the canvas */
                for (int ty = 0; ty < d->ny; ty++)
                    for (int tx = 0; tx < d->nx; tx++) px_visit(ie_key(0, tx, ty), NULL, &c);
            else
                reach += more;
            around_ctx a = { &c, (reach + IE_TILE_SIZE) / IE_TILE_SIZE };
            ie_tile_store_foreach(it->px->store, around_visit, &a);
        }
        ie_tile_store_foreach(d->list.items[i].px->store, px_visit, &c);
        /* A mask may be finer than the pixels it hides. */
        if (d->space && d->list.items[i].mask) ie_tile_store_foreach(d->list.items[i].mask->store, px_visit, &c);
        px->wide |= !clip && d->list.items[i].px->wide;
    }
    if (c.ok) return px;
    doc_px_unref(px);
    return NULL;
}
