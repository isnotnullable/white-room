/* SPDX-License-Identifier: MIT */
/* Pictures that shape a brush: tips, which are stamped along a stroke, and
 * grain textures, which stay put on the canvas. Both are square or oblong
 * grids of 8-bit amounts, 255 = all the paint. */
#ifndef IE_BRUSH_H
#define IE_BRUSH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ie_tip ie_tip;

#define IE_TIP_MAX 1024 /* larger pictures are scaled down */

/* Copies w x h amounts. NULL on bad size or no memory. Counted: a stroke keeps
 * what its brush uses until it ends. */
ie_tip *ie_tip_new(int w, int h, const uint8_t *amount);
ie_tip *ie_tip_ref(ie_tip *t);
void ie_tip_unref(ie_tip *t); /* NULL is fine */
int ie_tip_width(const ie_tip *t);
int ie_tip_height(const ie_tip *t);
const uint8_t *ie_tip_amounts(const ie_tip *t); /* width x height */

/* From a picture. Where it has transparency the amount is the alpha, otherwise
 * dark paints for a tip, and light paints for a texture. */
ie_tip *ie_tip_from_rgba(int w, int h, const uint8_t *rgba, int texture);

/* The ones that come with the program, made by code on first use. */
int ie_tip_builtin_count(void);
const char *ie_tip_builtin_name(int i);
ie_tip *ie_tip_builtin(int i); /* a new reference */
int ie_texture_builtin_count(void);
const char *ie_texture_builtin_name(int i);
ie_tip *ie_texture_builtin(int i);

/* For paint.c: the amount at (x, y), 0..1, from the level whose cells are about
 * `step` amounts wide. x and y are in amounts of the full picture, with the
 * centre of the first at 0.5. Outside is 0, or with `wrap` the picture repeats. */
float ie_tip_sample(const ie_tip *t, int level, float x, float y, int wrap);
int ie_tip_level(const ie_tip *t, float step);

#ifdef __cplusplus
}
#endif
#endif
