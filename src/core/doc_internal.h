/* SPDX-License-Identifier: MIT */
/* Shared by the document's own source files only. */
#ifndef IE_DOC_INTERNAL_H
#define IE_DOC_INTERNAL_H

#include "ie/ie_canvas.h"
#include "ie/ie_colour.h"
#include "ie/ie_effects.h"
#include "ie/ie_edit.h"
#include "ie/ie_shape.h"

#include <string.h>

typedef struct layer_px { /* pixels, shared between list snapshots */
    int refs;
    ie_tile_store *store;
    char *recipe;    /* how a model made these pixels, or NULL */
    bool wide;       /* may have pixels outside the canvas */
    uint8_t outside; /* infinite documents, A8 only: the value where there is no tile */
} layer_px;

typedef struct layer_text { /* never changed once made */
    int refs;
    int32_t node; /* infinite documents: t.x and t.y count from this node */
    ie_text t;
} layer_text;

typedef struct layer_shape { /* never changed once made; the anchors follow it */
    int refs;
    ie_shape s;
} layer_shape;

typedef struct layer_item {
    layer_px *px;       /* in the document's format; an empty store for groups and adjustments */
    layer_px *mask;     /* A8, how much is hidden; may be NULL */
    layer_text *text;   /* text layers only */
    layer_shape *shape; /* shape layers only */
    ie_layer_kind kind;
    int depth;
    ie_layer_props props;
    bool picked; /* besides the active one, see ie_layout.h */
} layer_item;

typedef struct layer_list {
    layer_item *items;
    int count, cap, active;
} layer_list;

struct extra_blob;
typedef struct extra_list { /* small files that travel with the document */
    struct {
        char name[40];
        struct extra_blob *blob;
    } items[IE_DOC_MAX_ATTACHMENTS];
    int count;
} extra_list;

typedef struct tile_part { /* a rectangle inside a tile, without x1 and y1 */
    int16_t x0, y0, x1, y1;
} tile_part;

typedef struct view_level {
    int nx, ny;       /* size in tiles */
    uint8_t *valid;   /* a view_state */
    uint8_t *made;    /* level 0: how the tile was made, a view_made */
    tile_part *stale; /* what VIEW_PART has to renew */
    uint32_t *version;
} view_level;

typedef enum view_state { VIEW_STALE = 0, VIEW_VALID, VIEW_PART } view_state;

/* A part of a tile can only be renewed when the rest was made the same way. */
typedef enum view_made { MADE_FROM_ONE = 1, MADE_COMPOSED } view_made;

typedef struct view_size { /* the parts of ie_doc that follow from the canvas size */
    int w, h;              /* pixels */
    int nx, ny;            /* level-0 tiles */
    view_level levels[8];  /* [l] is level -l; 16384 px needs 7 */
    int nlevels;
} view_size;

typedef struct stroke stroke;
typedef struct ie_space ie_space; /* infinite.h */
struct ie_fx;
struct doc_filtered; /* filters.c */
typedef struct adjust_slot {
    ie_adjust key;
    ie_adjust_prog *prog;
    uint64_t used;
} adjust_slot;
#define ADJUST_SLOTS 64

struct ie_doc {
    int w, h;      /* pixels */
    int nx, ny;    /* level-0 tiles */
    ie_format fmt; /* of every layer's pixels: RGBA8, RGBA16 or RGBA32F */
    layer_list list;
    ie_undo *undo;
    uint64_t saved_id;
    ie_tile_store *view;  /* composite: level 0 and mips */
    view_level levels[8]; /* [l] is level -l; 16384 px needs 7 */
    int nlevels;
    layer_list preview_before;
    bool preview_open;
    const char *preview_label;     /* a string literal, or NULL */
    struct ie_fx *fx;              /* the filter being tried out: the preview is its */
    struct doc_filtered *filtered; /* what layers look like with their filters */
    stroke *stroke;
    ie_channel channel; /* what the view shows */
    extra_list extra;
    uint32_t extra_version;
    ie_stroke_target also[IE_CH_COUNT]; /* for the next stroke */
    int nalso;
    bool local_only, saved_local_only;
    double dpi, saved_dpi;         /* 0 = not known */
    bool srgb_mix, saved_srgb_mix; /* blend plain sRGB values, not linear light */
    bool wrap;                     /* the edges join up */
    ie_space *space;               /* infinite documents only; w, h and levels are 0 then */
    ie_view cam;
    struct ie_recorder *recorder; /* record.c, or NULL */
    int32_t held;                 /* 1 + the frame set with ie_doc_hold, 0 = follow the view */
    layer_px *lift_px;            /* infinite: the selected pixels, while lifted */
    uint8_t paper[4];
    uint32_t tick; /* last tile version handed out */
    layer_px *sel; /* A8, or NULL when nothing is selected */
    uint32_t sel_version;
    bool edit_mask;
    bool lift_on, lift_sel; /* entries lift_lo..lift_hi are taken out; only what is selected */
    int lift_lo, lift_hi;
    uint8_t lifted[IE_DOC_MAX_LAYERS]; /* which of lift_lo..lift_hi */
    adjust_slot adjust[ADJUST_SLOTS];
    uint64_t adjust_clock;
    /* manage.c */
    ie_profile *profile;                       /* of the colours in the layers; NULL = sRGB */
    ie_look look;                              /* of the view; holds its profiles */
    uint32_t look_version;                     /* counts changes of these two */
    ie_convert *to_srgb[2], *from_srgb, *show; /* made when first needed */
    bool show_tried;
};

/* ---- one stored pixel: A8, RGBA8, RGBA16 or RGBA32F, told apart by its size ---- */

#define PX_MOST 16 /* bytes of the largest one */

static inline bool colour_format(ie_format fmt) {
    return fmt == IE_FMT_RGBA8 || fmt == IE_FMT_RGBA16 || fmt == IE_FMT_RGBA32F;
}
static inline ie_format px_format(size_t bpp) {
    return bpp == 16 ? IE_FMT_RGBA32F : bpp == 8 ? IE_FMT_RGBA16 : bpp == 1 ? IE_FMT_A8 : IE_FMT_RGBA8;
}

static inline float px_alpha_f32(const uint8_t *p) {
    float a;
    memcpy(&a, p + 12, 4);
    return a;
}

static inline bool px_filled(const uint8_t *p, size_t bpp) {
    if (bpp == 16) return px_alpha_f32(p) > 0.0f;
    return bpp == 8 ? (p[6] | p[7]) != 0 : p[bpp - 1] != 0;
}

static inline bool px_opaque(const uint8_t *p, size_t bpp) {
    if (bpp == 16) return px_alpha_f32(p) >= 1.0f;
    return p[bpp - 1] == 255 && (bpp != 8 || p[6] == 255);
}

/* Pixels (x, y) and on in another colour format. 8 bits get noise, not bands. */
static inline void px_to(ie_format to, void *dst, ie_format from, const void *src, size_t n, int x, int y) {
    if (to == IE_FMT_RGBA8 && from != to)
        ie_rgba_dither((uint8_t *)dst, from, src, n, x, y);
    else
        ie_rgba_convert(to, dst, from, src, n);
}

/* p with its alpha times w / 255. False, and all zero, when nothing is left.
 * For colour pixels; o may be p. */
static inline bool px_scaled(size_t bpp, uint8_t *o, const uint8_t *p, unsigned w) {
    if (bpp == 16) {
        float q[4];
        memcpy(q, p, 16);
        q[3] = w >= 255 ? q[3] : q[3] * (float)w / 255.0f;
        if (!(q[3] > 0.0f)) memset(q, 0, 16);
        memcpy(o, q, 16);
        return q[3] > 0.0f;
    }
    if (bpp == 8) {
        uint16_t q[4];
        memcpy(q, p, 8);
        q[3] = (uint16_t)((q[3] * w + 127) / 255);
        if (!q[3]) memset(q, 0, 8);
        memcpy(o, q, 8);
        return q[3] != 0;
    }
    const uint8_t a = (uint8_t)((p[3] * w + 127) / 255);
    if (!a) {
        memset(o, 0, 4);
        return false;
    }
    memmove(o, p, 3);
    o[3] = a;
    return true;
}

/* The average of 2 x 2 pixels that start at r, in rows of `line` bytes. Colour
 * counts by alpha. */
static inline void px_mean(size_t bpp, uint8_t *o, const uint8_t *r, size_t line) {
    if (bpp == 1) {
        *o = (uint8_t)((r[0] + r[1] + r[line] + r[line + 1] + 2) / 4);
        return;
    }
    const uint8_t *p[4] = { r, r + bpp, r + line, r + line + bpp };
    if (bpp == 16) {
        float a = 0, s[3] = { 0, 0, 0 }, q[4];
        for (int i = 0; i < 4; i++) {
            memcpy(q, p[i], 16);
            a += q[3];
            for (int k = 0; k < 3; k++) s[k] += q[k] * q[3];
        }
        /* What has faded to less than a 16-bit step is gone, or a drawing on an
         * infinite canvas would get coarser copies without end. */
        q[3] = a / 4 >= 0.5f / 65535.0f ? a / 4 : 0.0f;
        for (int k = 0; k < 3; k++) q[k] = q[3] > 0.0f ? s[k] / a : 0.0f;
        memcpy(o, q, 16);
        return;
    }
    if (bpp == 8) {
        uint64_t a = 0, s[3] = { 0, 0, 0 };
        uint16_t q[4];
        for (int i = 0; i < 4; i++) {
            memcpy(q, p[i], 8);
            a += q[3];
            for (int k = 0; k < 3; k++) s[k] += (uint64_t)q[k] * q[3];
        }
        q[3] = (uint16_t)((a + 2) / 4);
        for (int k = 0; k < 3; k++) q[k] = (uint16_t)(q[3] ? (s[k] + a / 2) / a : 0);
        memcpy(o, q, 8);
        return;
    }
    unsigned a = 0, s[3] = { 0, 0, 0 };
    for (int i = 0; i < 4; i++) {
        a += p[i][3];
        for (int k = 0; k < 3; k++) s[k] += (unsigned)p[i][k] * p[i][3];
    }
    o[3] = (uint8_t)((a + 2) / 4);
    for (int k = 0; k < 3; k++) o[k] = (uint8_t)(o[3] ? (s[k] + a / 2) / a : 0);
}

/* n pixels of s over those in o, in linear light. */
void px_over(ie_format fmt, uint8_t *o, const uint8_t *s, size_t n);

/* doc.c */
void doc_invalidate_tile(ie_doc *d, int64_t tx, int64_t ty);
/* The same when only this part of it has changed. */
void doc_invalidate_part(ie_doc *d, int64_t tx, int64_t ty, tile_part p);
void doc_invalidate_all(ie_doc *d);
void doc_invalidate_entry(ie_doc *d, int i); /* everything entry i can influence */
void doc_copy_tile_out(const ie_doc *d, const ie_tile *t, int tx, int ty, ie_format to, void *px);

layer_px *doc_px_new(ie_format fmt);
bool doc_px_like(layer_px *px, const layer_px *was); /* copies all but the pixels */
void doc_px_unref(layer_px *p);
void doc_text_unref(layer_text *t);
/* Copy w*h pixels to (x0, y0); empty pixels add no tiles. `from` is A8 for an
 * A8 store, and otherwise a colour format. */
bool doc_px_fill(const ie_doc *d, layer_px *px, int x0, int y0, int w, int h, ie_format from, const void *src);
bool doc_list_insert(layer_list *l, int at, const layer_item *it); /* takes over its references */
void doc_list_remove(layer_list *l, int at);
void doc_item_ref(const layer_item *it);
void doc_item_unref(layer_item *it);
layer_item doc_item_new(layer_px *px, ie_layer_kind kind, const char *name);
ie_layer_props doc_clean_props(const ie_layer_props *in);
/* Where a new entry goes: above the active one, or inside it if it is a group. */
int doc_insert_place(const ie_doc *d, int *depth);
bool doc_insert(ie_doc *d, const layer_item *it, int at, const char *label);

/* A structural edit: after begin, change d->list freely, then commit or abort. */
bool doc_edit_begin(ie_doc *d, const char *label);
bool doc_edit_abort(ie_doc *d);  /* returns false */
bool doc_edit_commit(ie_doc *d); /* returns true */
bool doc_preview_begin(ie_doc *d, const char *label);
void doc_preview_cancel(ie_doc *d); /* back to the state before the preview */
bool doc_busy(const ie_doc *d);     /* mid-stroke or lifted */
/* Busy, or an infinite document, which has no size. */
bool doc_unfit(const ie_doc *d);

bool doc_size_make(view_size *v, int w, int h);
void doc_size_free(view_size *v);
/* Inside a structural edit; takes over *v. */
bool doc_size_change(ie_doc *d, view_size *v);

/* The channel whose conversions give the values that layers are blended in: a
 * channel of plain numbers stands in for colours that stay sRGB. */
static inline ie_channel doc_mix_channel(const ie_doc *d, ie_channel ch) {
    return d->srgb_mix && ie_channel_is_colour(ch) ? IE_CH_TEXTURE1 : ch;
}
/* Stored pixels to premultiplied values for blending layers, and back. `fmt` is
 * the format of the stored side. */
void doc_to_f32(const ie_doc *d, ie_channel ch, ie_format fmt, float *dst, const void *src, size_t n);
void doc_from_f32(const ie_doc *d, ie_channel ch, ie_format fmt, void *dst, const float *src, size_t n);
/* Blend one row of a layer onto what is below, as the document's depth allows. */
static inline void doc_blend_row(const ie_doc *d, float *dst, const float *src, size_t n, ie_blend mode, float opacity,
                                 bool encoded, int y) {
    (d->fmt == IE_FMT_RGBA32F ? ie_composite_row_hdr : ie_composite_row)(dst, src, n, mode, opacity, encoded, y);
}
/* Are the values made by doc_to_f32 sRGB or other plain numbers? */
static inline bool doc_mix_encoded(const ie_doc *d, ie_channel ch) {
    return !ie_channel_is_colour(doc_mix_channel(d, ch));
}

/* layers.c: the highest entry that is clipped to i, or i itself. */
int doc_clip_top(const ie_doc *d, int i);
bool doc_has_clips(const ie_doc *d);

/* Whether the entry has layer effects that show, and how far they reach. */
static inline bool doc_styled(const layer_item *it) {
    return (it->kind == IE_LAYER_RASTER || it->kind == IE_LAYER_TEXT || it->kind == IE_LAYER_SHAPE) &&
           ie_style_any(&it->props.style);
}

static inline bool doc_has_filters(const layer_item *it) {
    return (it->kind == IE_LAYER_RASTER || it->kind == IE_LAYER_TEXT || it->kind == IE_LAYER_SHAPE) &&
           ie_filters_any(&it->props.filters);
}

/* paint.c: does the running stroke paint on these pixels or this mask? */
bool doc_stroke_changes(const ie_doc *d, const layer_px *p);

/* compose.c: the layer tree with groups, masks and adjustments. */
bool doc_needs_tree(const ie_doc *d);
/* Compose entries lo..hi (exclusive) on nothing. Writes a whole tile in `fmt` and
 * clears what lies outside the canvas if `clip`. Only entries of one texture
 * channel count, on top of its default value if `based`. False when all of it
 * is empty; that is never so when based. */
bool doc_compose(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, ie_format fmt,
                 void *out);
/* The same for a part of the tile; the rest of `out` stays as it is. NULL: all. */
bool doc_compose_part(ie_doc *d, int lo, int hi, ie_tile_key k, bool clip, ie_channel ch, bool based, ie_format fmt,
                      void *out, const tile_part *part);
/* The same for every tile there is, into a new store. */
layer_px *doc_compose_px(ie_doc *d, int lo, int hi, bool clip, ie_channel ch);

/* manage.c */
/* Are the numbers of this channel other than sRGB? */
bool doc_managed(const ie_doc *d, ie_channel ch);
/* Is the view nothing but the layers' numbers? */
bool doc_plain_view(const ie_doc *d, ie_channel ch);
/* A row of the document's colours to sRGB, or to what the view shows. */
void doc_out_srgb(ie_doc *d, ie_channel ch, ie_format to, void *dst, ie_format from, const void *src, size_t n, int x,
                  int y);
void doc_show(ie_doc *d, ie_channel ch, uint8_t *dst, ie_format from, const void *src, size_t n, int x, int y);
/* From sRGB to the document's colours: pixels in its format, or one 8-bit colour. */
void doc_in_srgb(ie_doc *d, ie_channel ch, void *dst, const uint8_t *src, size_t n);
void doc_rgb_in(const ie_doc *d, ie_channel ch, uint8_t out[3], const uint8_t rgb[3]);
void doc_colours_free(ie_doc *d);

/* paint.c */
/* Turn the T * T bytes of a mask at px into opaque grey RGBA8, in place. */
void doc_grey_out(uint8_t *px);
void doc_stroke_free(ie_doc *d);
/* Mark in hit[] (w*h, zeroed) the pixels of img connected to (x, y), across
 * the edges too if `wrap`. */
bool doc_flood(int w, int h, const uint8_t *img, int x, int y, int tolerance, bool wrap, uint8_t *hit);
bool doc_similar(const uint8_t *a, const uint8_t *b, int tolerance);
/* Paint on the active target within the selection: cover[] is w*h bytes or
 * NULL for everything; shade gives n straight sRGB pixels starting at (x, y),
 * in the format asked for. */
typedef void (*doc_shade_fn)(void *user, int x, int y, int n, ie_format fmt, void *px);
bool doc_paint(ie_doc *d, const char *label, const uint8_t *cover, doc_shade_fn shade, void *user);
layer_px *doc_target_px(const ie_doc *d, ie_target *which);
/* What positions count from in an infinite document. */
static inline int32_t doc_frame(const ie_doc *d) { return d->held ? d->held - 1 : d->cam.node; }

/* select.c */
/* NULL for a tile with nothing selected. Only for documents with a selection. */
const uint8_t *doc_sel_tile(const ie_doc *d, int64_t tx, int64_t ty);
/* Inside an open transaction; takes over sel, which may be NULL. */
bool doc_sel_record(ie_doc *d, layer_px *sel);
/* The whole selection as w*h bytes. Bounded documents only. */
void doc_sel_flat(const ie_doc *d, uint8_t *cov);

/* layout.c */
void doc_unpick(ie_doc *d);
/* Marks the picked entries and their children; returns how many picked ones
 * are not inside another. */
int doc_moving(const ie_doc *d, uint8_t mark[IE_DOC_MAX_LAYERS]);
/* The guides after the canvas changed by m to w x h. Inside a structural edit. */
bool doc_guides_follow(ie_doc *d, const double m[6], int w, int h);
/* doc.c: ie_doc_set_attachment inside a structural edit. */
bool doc_attachment_record(ie_doc *d, const char *name, const void *data, size_t len);
/* doc.c: a copy of entry i above it, inside a structural edit. */
bool doc_duplicate_entry(ie_doc *d, int i);

/* geometry.c */
typedef struct doc_rect {
    int64_t x0, y0, x1, y1;
} doc_rect;
bool doc_px_bounds(const layer_px *p, doc_rect *r); /* exact; false when empty */

/* ---- resampling, geometry.c and warp.c ---- */
/* n pixels from (x0, y) as floats (premultiplied linear light, or one value per
 * pixel for A8), repeating the edge of `box` outside it. */
void doc_px_fetch(const ie_tile_store *s, const doc_rect *box, int64_t x0, int64_t y, int n, float *out);
/* Store a finished 256 x 256 tile of such floats, scaled by the coverage `k`. */
bool doc_px_put(layer_px *out, int64_t tx, int64_t ty, const float *px, const float *k);
/* The same in two steps, of which the first may run on several threads at once. */
ie_tile *doc_px_tile(ie_format fmt, const float *px, const float *k, bool *ok);
bool doc_px_place(layer_px *out, int64_t tx, int64_t ty, ie_tile *t);
/* new = old * f + t along each axis. */
layer_px *doc_px_scale(const layer_px *src, const doc_rect *box, double fx, double tx, double fy, double ty,
                       ie_filter filter);
/* The pixels of `box` in the new shape; a new, possibly empty, store. */
layer_px *doc_px_warp(const layer_px *src, const ie_warp *w, ie_filter filter);
bool doc_px_outside(const ie_doc *d, const layer_px *p); /* any pixel off the canvas? */

/* effects_doc.c: the document drops the running preview of a filter. */
void doc_fx_drop(ie_doc *d);

/* filters.c */
/* How far around a change the filters of entry i can change what it looks like,
 * -1 for anywhere. */
int doc_filters_reach(const ie_doc *d, int i);
/* What entry i looks like, at least inside the rectangle, which may reach past
 * the canvas. The layer's own pixels if there is nothing to apply, without
 * memory, or during a stroke that the filters cannot keep up with. */
const ie_tile_store *doc_filtered_store(ie_doc *d, int i, int64_t x0, int64_t y0, int64_t x1, int64_t y1);
/* The stroke is over: show the filters again that it had to leave out. */
void doc_filters_stroke_done(ie_doc *d);
void doc_filters_free(ie_doc *d);
/* Milliseconds spent on filters so far. */
double doc_filters_spent(const ie_doc *d);

/* shape.c */
layer_shape *doc_shape_new(const ie_shape *s);
void doc_shape_unref(layer_shape *s);
layer_shape *doc_shape_move(const layer_shape *s, const double m[6]);
layer_px *doc_shape_render(const ie_doc *d, const ie_shape *s);

/* text.c */
layer_px *doc_text_render(const ie_doc *d, const ie_text *t, const ie_font_data *fonts, int nfonts);

/* record.c: the public functions that change a document are there. Each calls
 * one of these, which do the work, and notes it down for a running recorder. */
bool doc_do_set_format(ie_doc *d, ie_format fmt);
bool doc_do_add_layer(ie_doc *d, const char *name);
bool doc_do_delete_layer(ie_doc *d, int i);
bool doc_do_duplicate_layer(ie_doc *d, int i);
bool doc_do_move_layer(ie_doc *d, int from, int to);
bool doc_do_merge_down(ie_doc *d, int i);
bool doc_do_set_props(ie_doc *d, int i, const ie_layer_props *pin, const char *label);
bool doc_do_set_wrap(ie_doc *d, bool on);
bool doc_do_add_group(ie_doc *d, const char *name);
bool doc_do_group_layer(ie_doc *d, int i, const char *name);
bool doc_do_ungroup(ie_doc *d, int i);
bool doc_do_add_adjustment(ie_doc *d, const char *name, const ie_adjust *a);
bool doc_do_move_layer_step(ie_doc *d, int i, bool up);
bool doc_do_merge_group(ie_doc *d, int i);
bool doc_do_flatten_layers(ie_doc *d);
bool doc_do_rasterize(ie_doc *d, int i);
bool doc_do_set_clip(ie_doc *d, int i, bool on);
bool doc_do_add_mask(ie_doc *d, int i, ie_mask_init init);
bool doc_do_invert_mask(ie_doc *d, int i);
bool doc_do_remove_mask(ie_doc *d, int i, bool apply);
bool doc_do_transform(ie_doc *d, const double m[6], ie_filter f);
bool doc_do_set_canvas(ie_doc *d, int x, int y, int w, int h, bool cut, const char *label);
bool doc_do_scale_image(ie_doc *d, int w, int h, ie_filter f);
bool doc_do_turn_image(ie_doc *d, ie_turn t);
bool doc_do_warp(ie_doc *d, const ie_warp *w, ie_filter f);
bool doc_do_clear_selected(ie_doc *d);
bool doc_do_layer_from_selected(ie_doc *d, bool cut);
bool doc_do_select_polygon(ie_doc *d, const double *xy, int n, ie_sel_op op);
bool doc_do_select_ellipse(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op);
bool doc_do_select_similar(ie_doc *d, int x, int y, int tolerance, bool connected, bool whole_picture, ie_sel_op op);
bool doc_do_select_layer(ie_doc *d, int i, ie_sel_op op);
bool doc_do_select_all(ie_doc *d);
bool doc_do_select_none(ie_doc *d);
bool doc_do_select_invert(ie_doc *d);
bool doc_do_select_grow(ie_doc *d, int px);
bool doc_do_select_feather(ie_doc *d, float radius);
bool doc_do_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance);
bool doc_do_gradient(ie_doc *d, const ie_gradient *g);
bool doc_do_apply_filters(ie_doc *d, int i);
bool doc_do_assign_profile(ie_doc *d, const ie_profile *p);
bool doc_do_convert_profile(ie_doc *d, const ie_profile *p, ie_intent intent, bool black_point);
void doc_do_commit_preview(ie_doc *d, const char *label);
bool doc_do_fx_apply(ie_fx *s);
/* The document is going away. */
void doc_record_forget(ie_doc *d);
/* effects_doc.c: the session's document and filter. False if it has no document. */
bool doc_fx_about(const ie_fx *s, ie_doc **d, ie_effect *e);

#endif
