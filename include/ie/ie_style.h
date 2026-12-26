/* SPDX-License-Identifier: MIT */
#ifndef IE_STYLE_H
#define IE_STYLE_H

#include "ie_composite.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Layer effects: shadows, glows, a colour overlay, bevel and stroke. They are
 * part of a layer's properties and are worked out from the shape of its pixels
 * and mask whenever the layer is shown, so they stay editable and follow every
 * change. Only pixel and text layers of documents with a size show them.
 *
 * Project files store the order and names, so add new ones at the end. */
typedef enum ie_style_kind {
    IE_STYLE_DROP_SHADOW = 0,
    IE_STYLE_OUTER_GLOW,
    IE_STYLE_INNER_SHADOW,
    IE_STYLE_INNER_GLOW,
    IE_STYLE_OVERLAY,
    IE_STYLE_BEVEL,
    IE_STYLE_STROKE,
    IE_STYLE_COUNT
} ie_style_kind;

#define IE_STYLE_MAX_SIZE     250.0f
#define IE_STYLE_MAX_DISTANCE 500.0f

enum { IE_STROKE_OUTSIDE = 0, IE_STROKE_INSIDE, IE_STROKE_CENTRE };
enum { IE_BEVEL_INNER = 0, IE_BEVEL_OUTER, IE_BEVEL_EMBOSS };

/* One effect. All zero means that it was never set up. Which fields count
 * depends on the kind. */
typedef struct ie_style_item {
    int32_t on;
    int32_t blend;       /* ie_blend; of the bevel's highlight */
    int32_t where;       /* stroke: IE_STROKE_..., bevel: IE_BEVEL_... */
    float opacity;       /* 0..1; of the bevel's highlight */
    float size;          /* pixels: blur of shadows and glows, width of stroke and bevel */
    float distance;      /* shadows: how far, in pixels; bevel: height of the light, 0..90 degrees */
    float angle;         /* degrees anticlockwise from the right to the light; shadows fall away from it */
    float spread;        /* shadows and glows: 0..1 of the size that is solid; bevel: depth, 0..10 */
    float soften;        /* bevel: pixels */
    float shade_opacity; /* bevel: of its shadow side */
    int32_t shade_blend;
    uint8_t rgb[4];      /* sRGB; the last byte is 0 */
    uint8_t shade[4];    /* bevel: colour of the shadow side */
} ie_style_item;

typedef struct ie_style {
    ie_style_item item[IE_STYLE_COUNT];
} ie_style;

const char *ie_style_name(ie_style_kind k);
ie_style_item ie_style_default(ie_style_kind k); /* what it starts as when switched on */
ie_style ie_style_clean(const ie_style *s);      /* valid values in every field */
bool ie_style_any(const ie_style *s);            /* does any effect show? */
/* How many pixels beyond a change of the shape the effects can change. */
int ie_style_reach(const ie_style *s);

#ifdef __cplusplus
}
#endif
#endif
