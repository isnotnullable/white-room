/* SPDX-License-Identifier: MIT */
/* Brush presets, and the tips and textures they use by name. The user's own are
 * kept in the settings folder: brushes.json, brush_tips/ and brush_textures/. */
#ifndef APP_BRUSH_PRESETS_H
#define APP_BRUSH_PRESETS_H
#include <stdbool.h>
#include <stddef.h>

#include "ie/ie_brush.h"
#include "ie/ie_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { BRUSH_NAME_MAX = 64, BRUSH_PRESETS_MAX = 200, BRUSH_IMAGES_MAX = 100 };

/* Everything about a brush except its colour. */
typedef struct brush_preset {
    char name[BRUSH_NAME_MAX];
    char tip[BRUSH_NAME_MAX];     /* "" = round */
    char texture[BRUSH_NAME_MAX]; /* "" = none */
    float size, hardness, opacity;
    float spacing, roundness, angle, scatter;
    float size_jitter, angle_jitter, opacity_jitter;
    float texture_scale, texture_depth;
    float smoothing; /* 0..1, see brush_string */
    bool follow, pressure_size, pressure_opacity;
} brush_preset;

/* The longest string that smoothing pulls the paint on, in screen units. */
#define BRUSH_STRING_MAX 60.0f

/* Read from this folder, which ends with a separator. */
void brushes_open(const char *folder);
void brushes_close(void);

/* The built-in presets come first; they cannot be changed or removed. */
int brushes_count(void);
int brushes_builtin_count(void);
const brush_preset *brushes_at(int i);
/* Keep p under its name, in place of the user's one of that name if there is
 * one. Returns where it is, or -1 with a reason in err. */
int brushes_save(const brush_preset *p, char *err, size_t errlen);
bool brushes_remove(int i);

/* Tips (texture = false) or textures: the built-in ones, then the user's. */
int brushes_image_count(bool texture);
const char *brushes_image_name(bool texture, int i);
bool brushes_image_builtin(bool texture, int i);
/* NULL for "" and for a name that is not there. The module keeps it. */
ie_tip *brushes_image(bool texture, const char *name);
/* Keep a copy of a picture file as a tip or texture named after it. */
bool brushes_add_image(bool texture, const char *file_name, const void *data, size_t len, char *name_out,
                       size_t name_cap, char *err, size_t errlen);
/* The caller must take it off any brush first. */
bool brushes_remove_image(bool texture, const char *name);

/* Set up b (and its smoothing) from a preset. Colour and mode stay. */
void brushes_apply(const brush_preset *p, ie_brush *b, float *smoothing);
/* The opposite; name is left alone. */
void brushes_capture(const ie_brush *b, float smoothing, brush_preset *p);

#ifdef __cplusplus
}
#endif
#endif
