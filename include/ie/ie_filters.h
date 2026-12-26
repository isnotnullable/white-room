/* SPDX-License-Identifier: MIT */
#ifndef IE_FILTERS_H
#define IE_FILTERS_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ie_effect_type {
    IE_EFFECT_GAUSSIAN = 0,
    IE_EFFECT_BOX,
    IE_EFFECT_MOTION,
    IE_EFFECT_SPIN,
    IE_EFFECT_ZOOM,
    IE_EFFECT_LENS,
    IE_EFFECT_SURFACE,
    IE_EFFECT_SHARPEN,
    IE_EFFECT_HIGH_PASS,
    IE_EFFECT_ADD_NOISE,
    IE_EFFECT_REDUCE_NOISE,
    IE_EFFECT_MEDIAN,
    IE_EFFECT_TWIRL,
    IE_EFFECT_BULGE,
    IE_EFFECT_RIPPLE,
    IE_EFFECT_WAVES,
    IE_EFFECT_POLAR,
    IE_EFFECT_PIXELATE,
    IE_EFFECT_COUNT
} ie_effect_type;

#define IE_EFFECT_PARAMS 6

typedef struct ie_effect {
    int32_t type;
    float v[IE_EFFECT_PARAMS]; /* in the order and units of ie_effect_info.param */
} ie_effect;

/* ---- filters that stay editable ----
 * A raster or text layer keeps a list of filters in its properties. The layer
 * shows the first one applied to its pixels, the next one applied to that, and
 * so on. The pixels themselves are never changed, so each filter can be set
 * again, moved, switched off or removed at any time, with ie_doc_set_props or,
 * for sliders, ie_doc_preview_props. Bounded and seamless documents only. */
#define IE_LAYER_FILTERS 8

typedef struct ie_layer_filter {
    ie_effect effect;
    int32_t off; /* 1: kept, but not applied */
} ie_layer_filter;

typedef struct ie_filters {
    int32_t count;
    ie_layer_filter item[IE_LAYER_FILTERS];
} ie_filters;

/* Valid values in every field, and zero in those that are not used. */
ie_filters ie_filters_clean(const ie_filters *f);
/* Whether any of them is applied. */
bool ie_filters_any(const ie_filters *f);

#ifdef __cplusplus
}
#endif
#endif
