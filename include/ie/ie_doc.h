/* SPDX-License-Identifier: MIT */
#ifndef IE_DOC_H
#define IE_DOC_H

#include "ie/ie_brush.h"
#include "ie_adjust.h"
#include "ie_colour.h"
#include "ie_composite.h"
#include "ie_filters.h"
#include "ie_material.h"
#include "ie_style.h"
#include "ie_tile.h"
#include "ie_undo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A bounded W x H document: an ordered list of raster layers (index 0 is the
 * bottom), one undo history, and a cached composite with mip levels for
 * display. All functions must be called from one thread. */
#define IE_DOC_MAX_SIDE   16384
#define IE_DOC_MAX_PIXELS (128 * 1024 * 1024)
#define IE_DOC_MAX_LAYERS 256
#define IE_LAYER_NAME_MAX 128

typedef struct ie_layer_props {
    char name[IE_LAYER_NAME_MAX]; /* UTF-8, NUL-terminated */
    float opacity;                /* 0..1 */
    bool visible;
    ie_blend blend;
    bool mask_off;      /* ignore the layer mask */
    bool pass_through;  /* groups: children blend with what is below the group */
    ie_adjust adjust;   /* adjustment layers */
    bool clip;          /* shows only where the layer it is clipped to does, see ie_doc_clip_base */
    ie_style style;     /* layer effects */
    ie_filters filters; /* see ie_filters.h */
} ie_layer_props;

typedef enum ie_brush_mode {
    IE_BRUSH_PAINT = 0,
    IE_BRUSH_DODGE,  /* lighter */
    IE_BRUSH_BURN,   /* darker */
    IE_BRUSH_SMUDGE, /* drag the picture along; opacity is how far it goes */
    IE_BRUSH_HEAL    /* replace with fitting texture, when the stroke ends */
} ie_brush_mode;

typedef enum ie_tones { IE_TONES_MID = 0, IE_TONES_SHADOWS, IE_TONES_HIGHLIGHTS } ie_tones;

typedef struct ie_brush {
    float size;     /* diameter in document pixels, >= 1 */
    float hardness; /* 0 = soft, 1 = hard edge */
    float opacity;  /* limit for the whole stroke, 0..1 */
    bool erase;
    bool pressure_size;    /* pen pressure scales the size */
    bool pressure_opacity; /* pen pressure scales the opacity */
    uint8_t rgb[3];        /* sRGB */
    bool clone;            /* copy pixels from (clone_dx, clone_dy) away instead of using rgb */
    int clone_dx, clone_dy;
    /* Retouching. Heal takes its texture from (clone_dx, clone_dy) away if clone
     * is set, or else looks for a good place, and shows rgb while it waits for
     * the end of the stroke. It works on pixels only, the others also on masks. */
    ie_brush_mode mode;
    ie_tones tones;   /* dodge and burn: what they change most */
    bool keep_colour; /* dodge and burn: change the brightness, not the hue */
    /* The shape of the brush, all 0 for a plain round one. Painting, erasing,
     * cloning, dodge and burn use these; smudge and heal are always round, and
     * so is a stroke whose coverage the caller works out. */
    const ie_tip *tip;     /* stamped instead of a circle, hardness is then not used; NULL = circle */
    const ie_tip *texture; /* grain that stays put on the canvas; NULL = none */
    float texture_scale;   /* document pixels for each amount of the texture, 0 = 1 */
    float texture_depth;   /* how much the grain takes away, 0..1 */
    float spacing;         /* between dabs, as a part of the size; 0 = 0.05 */
    float roundness;       /* height of the tip against its width, 0 = 1 */
    float angle;           /* degrees, clockwise on the screen */
    bool follow;           /* the angle counts from the direction of the stroke */
    float scatter;         /* dabs stray up to this far from the line, as a part of the size */
    float size_jitter, angle_jitter, opacity_jitter; /* 0..1, chance variation from dab to dab */
    /* The paint trails the pointer by up to this many document pixels, which
     * steadies a shaky line. It catches up when the stroke ends. */
    float smoothing;
} ie_brush;

bool ie_doc_size_ok(int64_t w, int64_t h);
ie_doc *ie_doc_new(int w, int h); /* no layers; NULL on bad size */
void ie_doc_free(ie_doc *d);
int ie_doc_width(const ie_doc *d);
int ie_doc_height(const ie_doc *d);

/* How finely colours are stored: IE_FMT_RGBA8, IE_FMT_RGBA16 or
 * IE_FMT_RGBA32F, the same for
 * all layers. Masks and selections always have 8 bits. Functions here that take
 * or give RGBA8 convert as needed; the ones ending in _px take a format. */
ie_format ie_doc_format(const ie_doc *d);
/* Convert all layers. One undo step, or none before the first layer. Going down
 * to 8 bits, fine noise hides the bands that rounding would show. Going down from
 * 32, colours brighter than white become white. */
bool ie_doc_set_format(ie_doc *d, ie_format fmt);
/* The same without history, for file loaders. After a failure only free it. */
bool ie_doc_load_format(ie_doc *d, ie_format fmt);

/* The colour profile that the numbers of all colour layers belong to; NULL is
 * sRGB, and a profile that shows them just like sRGB counts as that. Functions
 * without _px in their names take and give sRGB whatever the profile is. Those
 * with it, and the ones that load, use the document's own numbers. */
const ie_profile *ie_doc_profile(const ie_doc *d);
/* One undo step each. Assigning keeps the numbers, so the picture looks
 * different; converting changes the numbers and keeps the look. */
bool ie_doc_assign_profile(ie_doc *d, const ie_profile *p);
bool ie_doc_convert_profile(ie_doc *d, const ie_profile *p, ie_intent intent, bool black_point);
/* As ie_doc_add_image_layer_px, for pixels with the profile `from`. */
bool ie_doc_add_image_layer_from(ie_doc *d, const char *name, int x, int y, int w, int h, ie_format fmt, const void *px,
                                 const ie_profile *from);
bool ie_doc_load_profile(ie_doc *d, const ie_profile *p); /* without history or converting, for file loaders */
/* How the view shows the document. NULL for as it is. Not saved. */
void ie_doc_set_look(ie_doc *d, const ie_look *look);
const ie_look *ie_doc_look(const ie_doc *d);

/* ---- layers ---- */
int ie_doc_layer_count(const ie_doc *d);
const ie_layer_props *ie_doc_layer(const ie_doc *d, int i);
const ie_tile_store *ie_doc_layer_store(const ie_doc *d, int i);
/* One visible, opaque-mode layer with no mask and no pixels outside the canvas:
 * a flat image can hold all of it. */
bool ie_doc_is_flat(const ie_doc *d);
int ie_doc_active(const ie_doc *d); /* -1 when there are no layers */
void ie_doc_set_active(ie_doc *d, int i);

/* Each of these is one undo step. They return false and change nothing when
 * the request makes no sense (bad index, layer limit) or memory runs out. */
bool ie_doc_add_layer(ie_doc *d, const char *name); /* above the active layer */
bool ie_doc_add_image_layer(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t *rgba);
bool ie_doc_add_image_layer_px(ie_doc *d, const char *name, int x, int y, int w, int h, ie_format fmt, const void *px);
bool ie_doc_delete_layer(ie_doc *d, int i); /* with its children; keeps the last layer */
bool ie_doc_duplicate_layer(ie_doc *d, int i);
/* With groups in the document only single steps work, see ie_doc_move_layer_step. */
bool ie_doc_move_layer(ie_doc *d, int from, int to);
/* Merge layer i into i-1. Only done when the result looks the same as before;
 * can_merge_down says whether it would. */
bool ie_doc_can_merge_down(const ie_doc *d, int i);
bool ie_doc_merge_down(ie_doc *d, int i);
bool ie_doc_set_props(ie_doc *d, int i, const ie_layer_props *p, const char *label);

/* Live property changes, for sliders: preview as often as needed, then commit
 * once to get a single undo step. Any other edit commits a pending preview. */
bool ie_doc_preview_props(ie_doc *d, int i, const ie_layer_props *p);
void ie_doc_commit_preview(ie_doc *d, const char *label);

/* True while a preview is open. */
bool ie_doc_previewing(const ie_doc *d);

/* ---- editable filters ---- */
/* Whether layer i can have them: a raster or text layer with an edge to it. */
bool ie_doc_can_filter(const ie_doc *d, int i);
/* Make the filters part of the pixels and empty the list. One undo step. A text
 * layer becomes a raster layer, and so does a shape layer. */
bool ie_doc_apply_filters(ie_doc *d, int i);
/* Layer i as it looks with its filters, worked out in full. Valid until the
 * next edit. */
const ie_tile_store *ie_doc_layer_filtered(ie_doc *d, int i);

/* Appends a layer on top without recording history. For file loaders. */
bool ie_doc_load_layer(ie_doc *d, const ie_layer_props *p, int x, int y, int w, int h, const uint8_t *rgba);
bool ie_doc_load_solid_layer(ie_doc *d, const char *name, const uint8_t rgba[4]);

/* ---- layers made by a model ---- */
#define IE_RECIPE_MAX 8192
typedef struct ie_generated {
    const char *name;
    const char *recipe; /* JSON text: model, prompt, seed and so on; may be NULL */
    bool hidden;
    int x, y, w, h;
    const uint8_t *rgba;
} ie_generated;

/* Adds all of them above the active layer as one undo step. With hide_others
 * every other layer is hidden in the same step. */
bool ie_doc_add_generated(ie_doc *d, const ie_generated *g, int count, bool hide_others, const char *label);
/* The recipe a layer was made with, or NULL. It is saved in .ora projects. */
const char *ie_doc_layer_recipe(const ie_doc *d, int i);
bool ie_doc_load_recipe(ie_doc *d, int i, const char *recipe); /* for file loaders */

/* Whether this document's pixels must stay on this computer. Saved in .ora
 * projects, not part of the undo history. */
bool ie_doc_local_only(const ie_doc *d);
void ie_doc_set_local_only(ie_doc *d, bool on);

/* Pixels per inch on paper, 0 when not known. Changes no pixels and is not
 * part of the undo history. PNG, JPEG, TIFF, BMP, PSD and .ora files keep it. */
#define IE_DOC_MAX_DPI 9600
double ie_doc_dpi(const ie_doc *d);
void ie_doc_set_dpi(ie_doc *d, double dpi); /* out of range counts as not known */

/* What the layers are blended in. Off: linear light, the way real light mixes.
 * On: the plain sRGB values, as most other editors do; middle grey is then
 * neutral in Overlay and its relatives. ie_doc_new starts with it off; the app
 * turns it on for new images, and loaders do for files of other programs. Saved
 * in projects, not part of the undo history. Channels that hold plain numbers are
 * always blended as such. */
bool ie_doc_srgb_blending(const ie_doc *d);
void ie_doc_set_srgb_blending(ie_doc *d, bool on);

/* ---- painting on the active layer ---- */
bool ie_doc_stroke_begin(ie_doc *d, const ie_brush *b, double x, double y, float pressure);
void ie_doc_stroke_to(ie_doc *d, double x, double y, float pressure);
/* The two halves of that. A mouse reports its place many times between two
 * pictures, and the pixels only have to be right once for each picture. */
void ie_doc_stroke_add(ie_doc *d, double x, double y, float pressure);
void ie_doc_stroke_flush(ie_doc *d);
/* False when memory ran out while healing; the layer is then as it was before. */
bool ie_doc_stroke_end(ie_doc *d);
void ie_doc_stroke_cancel(ie_doc *d);
bool ie_doc_in_stroke(const ie_doc *d);

/* Paint more layers with the same stroke, each with its own colour, such as
 * the roughness and height of a material. Used by the next stroke only, which
 * stays one undo step. Targets that do not exist are left out. */
typedef struct ie_stroke_target {
    int layer;
    uint8_t rgb[3];
} ie_stroke_target;
void ie_doc_stroke_also(ie_doc *d, const ie_stroke_target *t, int count);

/* A stroke whose coverage the caller works out, for painting on a 3D model.
 * cover_span raises the coverage of n pixels, cover_flush updates the layer.
 * End or cancel it like any stroke. */
bool ie_doc_cover_begin(ie_doc *d, const ie_brush *b, const char *label);
void ie_doc_cover_span(ie_doc *d, int x, int y, int n, const uint16_t *cover);
void ie_doc_cover_flush(ie_doc *d);

/* Fill the connected area around (x, y) whose pixels differ from the pixel
 * there by at most `tolerance` (0..255) in every channel. */
bool ie_doc_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance);

/* ---- history ---- */
bool ie_doc_undo(ie_doc *d);
bool ie_doc_redo(ie_doc *d);
bool ie_doc_can_undo(const ie_doc *d);
bool ie_doc_can_redo(const ie_doc *d);
const char *ie_doc_undo_label(const ie_doc *d);
/* True when the document differs from the state last marked as saved. */
bool ie_doc_modified(const ie_doc *d);
void ie_doc_mark_saved(ie_doc *d);
void ie_doc_mark_unsaved(ie_doc *d); /* content that no file holds yet */
/* The same for a state from earlier on, such as that of a snapshot. */
typedef struct ie_doc_state {
    uint64_t id;
    double dpi;
    bool local_only;
} ie_doc_state;
ie_doc_state ie_doc_state_now(const ie_doc *d);
bool ie_doc_state_is(const ie_doc *d, const ie_doc_state *s); /* not counting an open preview */
void ie_doc_mark_saved_as(ie_doc *d, const ie_doc_state *s);
void ie_doc_set_undo_budget(ie_doc *d, size_t bytes);

/* A copy of what a file would hold, for encoding on another thread while this
 * document changes. Shares the pixels until one side writes to them, so it is
 * cheap. It has no history and no selection. NULL during a stroke or without
 * memory. Of an open preview it has the state before, which is what
 * ie_doc_state_now tells. */
ie_doc *ie_doc_snapshot(const ie_doc *d);

/* ---- composited result ---- */
/* Levels run from 0 (full size) down to ie_doc_min_level (one tile). */
int ie_doc_min_level(const ie_doc *d);
/* Changes whenever the tile's content may have changed. */
uint32_t ie_doc_view_version(const ie_doc *d, int level, int tx, int ty);
/* Bring one tile up to date, spending at most *budget level-0 tile
 * composites. Returns false when the budget ran out first; call again later. */
bool ie_doc_view_prepare(ie_doc *d, int level, int tx, int ty, int *budget);
/* The tile as RGBA8 straight alpha, NULL when fully transparent. Valid only
 * after prepare returned true and until the next edit. */
const uint8_t *ie_doc_view_tile(const ie_doc *d, int level, int tx, int ty);

/* Which texture channel the composite shows: layers of other channels are left
 * out of the view, of flat exports and of ie_doc_pick. Starts as colour. */
/* The texture channel of layer i: its own tag, or that of the group around it. */
ie_channel ie_doc_layer_channel(const ie_doc *d, int i);
void ie_doc_set_view_channel(ie_doc *d, ie_channel ch);
ie_channel ie_doc_view_channel(const ie_doc *d);

/* ---- attachments ---- */
/* Named blocks of bytes saved inside a project file, such as a 3D model or a
 * shader. Names have up to 39 characters. Setting one is an undo step; NULL
 * data removes it. The data has a
 * NUL after its end and stays valid until the next change. */
#define IE_DOC_MAX_ATTACHMENTS 16
bool ie_doc_set_attachment(ie_doc *d, const char *name, const void *data, size_t len, const char *label);
bool ie_doc_load_attachment(ie_doc *d, const char *name, const void *data, size_t len); /* no history */
const void *ie_doc_attachment(const ie_doc *d, const char *name, size_t *len);
int ie_doc_attachment_count(const ie_doc *d);
const char *ie_doc_attachment_name(const ie_doc *d, int i);
uint32_t ie_doc_attachment_version(const ie_doc *d); /* changes with any of them */

bool ie_doc_pick(ie_doc *d, int x, int y, uint8_t rgba[4]);
bool ie_doc_flatten(ie_doc *d, uint8_t *rgba); /* W*H*4 bytes, straight alpha */
/* The same in any of the three formats. */
bool ie_doc_flatten_px(ie_doc *d, ie_format fmt, void *px);

#ifdef __cplusplus
}
#endif
#endif
