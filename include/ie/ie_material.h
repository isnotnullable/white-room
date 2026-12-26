/* SPDX-License-Identifier: MIT */
#ifndef IE_MATERIAL_H
#define IE_MATERIAL_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Texture channels of a game material.
 *
 * A layer belongs to a channel through a tag at the start of its name:
 * "[normal] Scratches" is part of the normal map, and a layer without a tag is
 * part of the colour. A tag on a layer group counts for everything in it that
 * has no tag of its own; [colour] takes a layer in such a group out. All visible layers of a channel are composited together,
 * in layer order. Keeping this in the name means that it is saved in every
 * format that keeps layer names, and that renaming, undo and duplicating
 * layers need no special cases. */
typedef enum ie_channel {
    IE_CH_COLOUR = 0,
    IE_CH_NORMAL, /* tangent space, OpenGL convention: green points up */
    IE_CH_ROUGHNESS,
    IE_CH_METALLIC,
    IE_CH_AO,
    IE_CH_HEIGHT,
    IE_CH_EMISSIVE,
    IE_CH_TEXTURE1, /* free for shaders to use, stored as plain numbers */
    IE_CH_TEXTURE2,
    IE_CH_TEXTURE3,
    IE_CH_TEXTURE4,
    IE_CH_COUNT
} ie_channel;

ie_channel ie_channel_of_layer(const char *layer_name);
/* The name without its tag. Points into layer_name. */
const char *ie_channel_plain_name(const char *layer_name);
/* Writes `layer_name` with its tag replaced by the one for `ch`. */
void ie_channel_layer_name(char *out, size_t cap, ie_channel ch, const char *layer_name);
const char *ie_channel_label(ie_channel ch); /* for people: "Normal" */

/* Colour channels hold sRGB and mix in linear light. The others hold plain
 * numbers, and mixing them must not apply a curve. */
bool ie_channel_is_colour(ie_channel ch);
/* What the material uses where the channel has no pixels. */
void ie_channel_default(ie_channel ch, uint8_t rgba[4]);

/* Byte to working value [256], and working value * 65535 to byte [65536]. */
const float *ie_channel_decode_table(ie_channel ch);
const uint8_t *ie_channel_encode_table(ie_channel ch);
/* Straight-alpha bytes to premultiplied working values, and back. */
void ie_channel_to_f32(ie_channel ch, float *dst, const uint8_t *src, size_t npix);
void ie_channel_from_f32(ie_channel ch, uint8_t *dst, const float *src, size_t npix);
/* The same for pixels in any layer format: RGBA8, RGBA16 or RGBA32F. Use these, with
 * the format that ie_tile_store_format gives, for all work on layer pixels. */
void ie_channel_load(ie_channel ch, ie_format fmt, float *dst, const void *src, size_t npix);
void ie_channel_store(ie_channel ch, ie_format fmt, void *dst, const float *src, size_t npix);

/* ---- material textures ---- */

typedef struct ie_doc ie_doc;

/* Dense textures for every channel that has layers, kept up to date with a
 * document. The renderer uploads the parts that changed. */
typedef struct ie_material ie_material;

typedef struct ie_mat_rect {
    int x, y, w, h;
} ie_mat_rect;

/* The textures are the document's size, halved until they fit max_side. */
ie_material *ie_material_new(const ie_doc *d, int max_side);
void ie_material_free(ie_material *m);
int ie_material_width(const ie_material *m);
int ie_material_height(const ie_material *m);
/* Bring up to `max_tiles` changed tiles up to date. Returns true when more
 * work is left. The document must be the one the material was made for. */
bool ie_material_update(ie_material *m, ie_doc *d, int max_tiles);
/* NULL when the channel has no visible layers: use ie_channel_default. */
const uint8_t *ie_material_pixels(const ie_material *m, ie_channel ch);
/* The area of a channel that changed since the last call, false if none. */
bool ie_material_take_dirty(ie_material *m, ie_channel ch, ie_mat_rect *r);

/* One channel at full size over its default value, for export: W*H*4 bytes.
 * Colours are always sRGB here, whatever the document's profile is. */
bool ie_material_flatten(ie_doc *d, ie_channel ch, uint8_t *rgba);
/* The same as RGBA8, RGBA16 or RGBA32F. */
bool ie_material_flatten_px(ie_doc *d, ie_channel ch, ie_format fmt, void *px);
bool ie_material_has_channel(const ie_doc *d, ie_channel ch);

/* ---- upscaling ---- */

/* One channel as its visible layers make it, keeping transparency, in 8 bits
 * and for colour channels in sRGB: what an upscaling model is given. W*H*4
 * bytes. */
bool ie_material_channel_rgba(const ie_doc *d, ie_channel ch, uint8_t *rgba);

/* A new material `scale` times the size, with one layer for each channel that
 * `d` shows, and its model, shader and other attachments. Where made[ch] is
 * set, it is that channel at the new size, as ie_material_channel_rgba would
 * give it (a model's result). The other channels are resized here at the
 * document's depth, across the edges when the document repeats. Normals are
 * kept at length one, a model's too. It has no history. NULL for an infinite canvas,
 * a size that is too large, during a stroke or without memory. */
ie_doc *ie_material_upscaled(const ie_doc *d, int scale, const uint8_t *const made[IE_CH_COUNT]);

#ifdef __cplusplus
}
#endif
#endif
