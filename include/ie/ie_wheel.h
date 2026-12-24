/* SPDX-License-Identifier: MIT */
#ifndef IE_WHEEL_H
#define IE_WHEEL_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The colour behind a hue ring with a triangle in it.
 *
 * Every sRGB colour is a mix of one pure hue, white and black, and the three
 * parts add up to 1. In the triangle the corners are those three and the parts
 * say how near a point is to each, so a plain blend between the corners shows
 * the right colour everywhere.
 *
 * Greys have no hue, and black and white have no saturation. The last ones
 * are remembered, so going through grey or black does not lose them. */
typedef struct ie_wheel {
    float rgb[3];           /* sRGB 0..1 */
    float hue;              /* degrees, 0..360 */
    float sat;              /* HSL saturation, 0..1 */
} ie_wheel;

/* Take over a colour that was chosen elsewhere. One that is the same in 8 bits
 * changes nothing. */
void  ie_wheel_sync(ie_wheel *w, const float rgb[3]);
void  ie_wheel_set_hue(ie_wheel *w, float degrees);
/* Parts of pure hue and white; the rest is black. */
void  ie_wheel_set_tone(ie_wheel *w, float pure, float white);
void  ie_wheel_set_hsl(ie_wheel *w, float hue, float sat, float light);
float ie_wheel_light(const ie_wheel *w);                    /* HSL lightness */

/* The colour of a point in the triangle. */
void  ie_wheel_mix(float hue, float pure, float white, float rgb[3]);

/* Places, with y down. The triangle's corners lie on the circle of radius 1:
 * the pure hue at the top, white at the lower left, black at the lower right.
 * It does not turn with the hue, so each tone keeps its place. The ring has
 * red at the top and runs clockwise. */
#define IE_WHEEL_COS30 0.8660254f
void  ie_wheel_tone_pos(float pure, float white, float *x, float *y);
/* The nearest place in the triangle counts for points outside it. */
void  ie_wheel_tone_at(float x, float y, float *pure, float *white);
float ie_wheel_hue_at(float x, float y);
void  ie_wheel_hue_pos(float hue, float *x, float *y);

/* "#RRGGBB" or "#RGB". The # may be missing and spaces around it are fine. */
bool  ie_colour_from_hex(const char *text, float rgb[3]);
void  ie_colour_to_hex(const float rgb[3], char out[7]);    /* without the # */

#ifdef __cplusplus
}
#endif
#endif
