/* SPDX-License-Identifier: MIT */
#ifndef IE_EDIT_H
#define IE_EDIT_H

#include "ie_doc.h"
#include "ie_text.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Editing beyond brush strokes: the layer tree, selections, geometry,
 * gradients and text. Like everything in ie_doc.h, each function that changes
 * the document is one undo step, and returns false without changing anything
 * when the request makes no sense or memory runs out. In a wrapped document,
 * selection shapes and x, y may lie in any repeat.
 *
 * Infinite documents (ie_canvas.h) work the same, with these differences:
 * positions are pixels at the level of the frame; selecting similar pixels
 * looks at what is in view; a gradient without a limited selection covers what
 * is in view; copying takes the pixels as they look at the frame's level. What
 * needs a canvas size (set_canvas, scale_image, turn_image) returns false. */

/* ---- layer tree ----
 * The layer list stays flat. A group is an entry of its own that sits directly
 * above its children, and a child's depth is one more than its group's. */
#define IE_DOC_MAX_DEPTH 32

typedef enum ie_layer_kind {
    IE_LAYER_RASTER = 0,
    IE_LAYER_GROUP,
    IE_LAYER_ADJUST, /* changes the colours of what is below it in its group */
    IE_LAYER_TEXT,   /* pixels made from a stored ie_text */
    IE_LAYER_SHAPE   /* pixels made from a stored ie_shape, see ie_shape.h */
} ie_layer_kind;

ie_layer_kind ie_doc_layer_kind(const ie_doc *d, int i);
int ie_doc_layer_depth(const ie_doc *d, int i);
/* Lowest index that belongs to entry i: its bottom child, or i itself. */
int ie_doc_layer_first(const ie_doc *d, int i);

bool ie_doc_add_group(ie_doc *d, const char *name);          /* empty, above the active layer */
bool ie_doc_group_layer(ie_doc *d, int i, const char *name); /* put entry i into a new group */
bool ie_doc_ungroup(ie_doc *d, int i);
bool ie_doc_add_adjustment(ie_doc *d, const char *name, const ie_adjust *a);
/* One place up or down, into and out of groups as they come. */
bool ie_doc_move_layer_step(ie_doc *d, int i, bool up);
bool ie_doc_merge_group(ie_doc *d, int i); /* a group becomes one raster layer, if it holds one texture channel */
bool ie_doc_flatten_layers(ie_doc *d);     /* everything visible becomes one layer per texture channel */
bool ie_doc_rasterize(ie_doc *d, int i);   /* text or a shape to plain pixels */

/* Clipping. An entry with props.clip belongs to the nearest entry below it, at
 * the same depth, that has not: its base. It is blended with the base's colours
 * and shows only where the base has pixels; the base's opacity, blend mode and
 * mask then count for all of them. Adjustments and groups can be clipped too. A
 * group with entries clipped to it is composed on its own first. */
/* The base of entry i, or -1 when it is not clipped or has nothing to be
 * clipped to: an adjustment layer, or another texture channel. */
int ie_doc_clip_base(const ie_doc *d, int i);
bool ie_doc_can_clip(const ie_doc *d, int i); /* would props.clip do something? */
/* One undo step. Releasing an entry also releases those clipped above it. */
bool ie_doc_set_clip(ie_doc *d, int i, bool on);

/* For file loaders: append an entry on top without history. NULL pixels mean
 * none. Children come before their group. */
bool ie_doc_load_entry(ie_doc *d, ie_layer_kind kind, int depth, const ie_layer_props *p, int x, int y, int w, int h,
                       const uint8_t *rgba);
bool ie_doc_load_entry_px(ie_doc *d, ie_layer_kind kind, int depth, const ie_layer_props *p, int x, int y, int w, int h,
                          ie_format fmt, const void *px);

/* ---- layer masks ----
 * The store holds how much is HIDDEN (A8), so a missing tile hides nothing. */
typedef enum ie_mask_init { IE_MASK_SHOW_ALL = 0, IE_MASK_HIDE_ALL, IE_MASK_FROM_SELECTION } ie_mask_init;

bool ie_doc_has_mask(const ie_doc *d, int i);
const ie_tile_store *ie_doc_mask_store(const ie_doc *d, int i);
bool ie_doc_add_mask(ie_doc *d, int i, ie_mask_init init);
bool ie_doc_remove_mask(ie_doc *d, int i, bool apply);
bool ie_doc_invert_mask(ie_doc *d, int i);
/* For file loaders: hide[] is w*h bytes. Sets the mask of the top entry. */
bool ie_doc_load_mask(ie_doc *d, int x, int y, int w, int h, const uint8_t *hide);

/* What painting on the active layer changes. Adjustment layers and groups
 * have no pixels, so there it is always the mask. On a mask, paint in light
 * colours shows and in dark colours hides; the eraser hides. */
typedef enum ie_target { IE_TARGET_NONE = 0, IE_TARGET_PIXELS, IE_TARGET_MASK } ie_target;
ie_target ie_doc_target(const ie_doc *d);
void ie_doc_edit_mask(ie_doc *d, bool on); /* not an undo step */

/* ---- selection ----
 * An A8 store; no selection means everything can be edited. An operation that
 * leaves nothing selected removes the selection. Changing the selection can be
 * undone but does not make the document modified. */
typedef enum ie_sel_op { IE_SEL_REPLACE = 0, IE_SEL_ADD, IE_SEL_SUBTRACT, IE_SEL_INTERSECT } ie_sel_op;

bool ie_doc_has_selection(const ie_doc *d);
const ie_tile_store *ie_doc_selection(const ie_doc *d);
uint32_t ie_doc_selection_version(const ie_doc *d);
/* The smallest rectangle with everything that is at all selected. */
bool ie_doc_selection_bounds(const ie_doc *d, int *x0, int *y0, int *x1, int *y1);

bool ie_doc_select_rect(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op);
bool ie_doc_select_ellipse(ie_doc *d, double x0, double y0, double x1, double y1, ie_sel_op op);
bool ie_doc_select_polygon(ie_doc *d, const double *xy, int n, ie_sel_op op);
/* Pixels like the one at (x, y): only the connected area, or everywhere; from
 * the active layer or from the whole picture. */
bool ie_doc_select_similar(ie_doc *d, int x, int y, int tolerance, bool connected, bool whole_picture, ie_sel_op op);
bool ie_doc_select_layer(ie_doc *d, int i, ie_sel_op op); /* the layer's opaque pixels */
/* Coverage made elsewhere, W*H bytes, on a canvas with a size. */
bool ie_doc_select_mask(ie_doc *d, const uint8_t *cover, ie_sel_op op);
/* The selection as W*H bytes. False without one. */
bool ie_doc_selection_flat(const ie_doc *d, uint8_t *cover);
bool ie_doc_select_all(ie_doc *d);
bool ie_doc_select_none(ie_doc *d);
bool ie_doc_select_invert(ie_doc *d);
bool ie_doc_select_grow(ie_doc *d, int px); /* negative shrinks */
bool ie_doc_select_feather(ie_doc *d, float radius);

bool ie_doc_clear_selected(ie_doc *d); /* on the active layer */
/* The selected part of the active layer, or of the whole picture. Returns
 * malloc'd RGBA8, NULL when nothing is there. */
uint8_t *ie_doc_copy_selected(ie_doc *d, bool whole_picture, int *x, int *y, int *w, int *h);
/* The same as RGBA8 or RGBA16. */
void *ie_doc_copy_selected_px(ie_doc *d, bool whole_picture, ie_format fmt, int *x, int *y, int *w, int *h);
bool ie_doc_layer_from_selected(ie_doc *d, bool cut);

/* ---- painting ---- */
typedef enum ie_gradient_shape { IE_GRADIENT_LINEAR = 0, IE_GRADIENT_RADIAL, IE_GRADIENT_MIRROR } ie_gradient_shape;
typedef struct ie_gradient {
    ie_gradient_shape shape;
    double x0, y0, x1, y1;
    uint8_t from[4], to[4]; /* sRGB, straight alpha */
    float opacity;
} ie_gradient;
bool ie_doc_gradient(ie_doc *d, const ie_gradient *g);

/* ---- move and transform ----
 * A matrix maps old to new document positions:
 *   x' = m[0]*x + m[1]*y + m[2],  y' = m[3]*x + m[4]*y + m[5]
 * Whole-pixel moves, flips and quarter turns are exact. Pixels moved off the
 * canvas are kept. Only the selected pixels move when there is a selection and
 * the active layer has pixels; the selection moves along. */
typedef enum ie_filter { IE_FILTER_SMOOTH = 0, IE_FILTER_NEAREST } ie_filter;
bool ie_doc_transform(ie_doc *d, const double m[6], ie_filter f);

/* Skew, distort, perspective and warp: the rectangle `box` (x0, y0, x1, y1)
 * of the document goes to a new shape, and only the pixels in it are used.
 *
 * Not curved: p[0..3] are where the top left, top right, bottom right and
 * bottom left corners go. The corners must make a convex shape, in either
 * winding. A parallelogram is the same as ie_doc_transform and also works on
 * an infinite canvas; other shapes do not yet.
 *
 * Curved: p holds the 4 x 4 control points of a cubic Bezier patch, row by row
 * from the top left. It may fold over itself; later rows and columns lie on
 * top. */
typedef struct ie_warp {
    double box[4];
    bool curved;
    double p[16][2];
} ie_warp;
bool ie_warp_valid(const ie_warp *w);
/* Where the point at (u, v) of the box, both 0..1, goes. */
void ie_warp_point(const ie_warp *w, double u, double v, double *x, double *y);
bool ie_doc_warp(ie_doc *d, const ie_warp *w, ie_filter f);

/* For a live preview: take the pixels that ie_doc_transform would move out of
 * the picture and show them some other way. No other edit works until lift_end. */
bool ie_doc_lift_begin(ie_doc *d);
void ie_doc_lift_end(ie_doc *d);
bool ie_doc_lifted(const ie_doc *d);
/* Bounds of those pixels. False when there are none. */
bool ie_doc_lift_bounds(const ie_doc *d, int *x0, int *y0, int *x1, int *y1);
/* The same pixels as malloc'd RGBA8 at 1/k of the size, k chosen so that no
 * side is over max_side. */
uint8_t *ie_doc_lift_image(ie_doc *d, int max_side, int *w, int *h, int *k);

/* ---- canvas ---- */
/* The new canvas is the rectangle at (x, y) of the old one, which may reach
 * outside it. `cut` drops the pixels that fall outside. */
bool ie_doc_set_canvas(ie_doc *d, int x, int y, int w, int h, bool cut, const char *label);
bool ie_doc_scale_image(ie_doc *d, int w, int h, ie_filter f);
typedef enum ie_turn { IE_TURN_LEFT = 0, IE_TURN_RIGHT, IE_TURN_HALF, IE_FLIP_X, IE_FLIP_Y } ie_turn;
bool ie_doc_turn_image(ie_doc *d, ie_turn t);

/* ---- text ---- */
/* ie_text is in ie_text.h. */
const ie_text *ie_doc_text(const ie_doc *d, int i); /* NULL for other layers */
/* Show the text on layer i, or on a new layer above the active one when i < 0.
 * Works like ie_doc_preview_props: call it on each keystroke and end with
 * ie_doc_commit_preview. `font` is a TrueType or OpenType file. */
bool ie_doc_preview_text(ie_doc *d, int i, const ie_text *t, const uint8_t *font, size_t font_len, int font_index);
/* The same for a text with several fonts: fonts[k] is for font k of the text
 * (see ie_text_style). A font that is missing or unreadable is drawn with
 * fonts[0]. */
typedef struct ie_font_data {
    const uint8_t *data;
    size_t len;
    int index;
} ie_font_data;
bool ie_doc_preview_text_fonts(ie_doc *d, int i, const ie_text *t, const ie_font_data *fonts, int nfonts);

/* Where a caret stands before each character and at the end of the text, for
 * typing on the picture. Positions are those of the document. */
typedef struct ie_text_caret {
    int at, line;                     /* the byte of the text, and the line it is on */
    double top[2], bottom[2];         /* the two ends of the caret */
    double far_top[2], far_bottom[2]; /* the other side of the character after it */
} ie_text_caret;
/* Returns how many it wrote, at most `cap`, in the order of the text. What a
 * box or a path leaves out has none. */
int ie_text_carets(const ie_text *t, const ie_font_data *fonts, int nfonts, ie_text_caret *out, int cap);

bool ie_doc_load_text(ie_doc *d, const ie_text *t); /* for loaders: mark the top entry */
bool ie_font_ok(const uint8_t *font, size_t len, int index);

#ifdef __cplusplus
}
#endif
#endif
