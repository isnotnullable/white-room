/* SPDX-License-Identifier: MIT */
#ifndef IE_EFFECTS_H
#define IE_EFFECTS_H

#include "ie_edit.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Filters: blur, sharpen, noise and distort. They change the pixels of the
 * active layer, or its mask when that is what painting changes, within the
 * selection. Each one is described by a table, from which the program makes
 * its menu and its settings. */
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

typedef enum ie_effect_group { IE_EFFECTS_BLUR = 0, IE_EFFECTS_SHARPEN, IE_EFFECTS_NOISE, IE_EFFECTS_DISTORT, IE_EFFECTS_GROUPS } ie_effect_group;

#define IE_EFFECT_PARAMS 6

typedef enum ie_param_kind {
    IE_PARAM_NONE = 0,
    IE_PARAM_SLIDER,
    IE_PARAM_LOG,         /* a slider with finer steps at the low end */
    IE_PARAM_WHOLE,       /* whole numbers */
    IE_PARAM_CHECK,       /* 0 or 1 */
    IE_PARAM_CHOICE,      /* an index into choices */
    IE_PARAM_CENTRE       /* 0..100 percent of the area; x, and the next one is y */
} ie_param_kind;

typedef struct ie_effect_param {
    const char   *name;
    ie_param_kind kind;
    float         min, max, start;
    const char   *format;       /* printf style, for sliders */
    const char   *choices;      /* each ends with \0, and so does the list */
} ie_effect_param;

typedef struct ie_effect_info {
    const char     *name;       /* also the label of the undo step */
    ie_effect_group group;
    const char     *about;      /* one sentence */
    ie_effect_param param[IE_EFFECT_PARAMS];
} ie_effect_info;

typedef struct ie_effect {
    int32_t type;
    float   v[IE_EFFECT_PARAMS];    /* in the order and units of ie_effect_info.param */
} ie_effect;

const ie_effect_info *ie_effect_about(ie_effect_type type);     /* NULL when there is no such type */
ie_effect             ie_effect_default(ie_effect_type type);
ie_effect             ie_effect_clean(const ie_effect *e);      /* valid values in every field */

/* ---- trying one out ----
 * A session shows a filter on the document before it is applied. Large layers
 * take a while, so the work comes in pieces that any number of threads can do
 * while the document stays in use:
 *
 *   s = ie_fx_begin(d);
 *   ie_fx_start(s, &effect, x, y);              again for each new setting
 *   ie_fx_piece(s, i);                          for each piece, on any thread
 *   ie_fx_show(s, i);                           for each finished piece
 *   ie_fx_apply(s) or ie_fx_cancel(s);          both free the session
 *
 * All but ie_fx_piece belong to the document's thread. No piece may be running
 * during ie_fx_start, ie_fx_apply and ie_fx_cancel. Any other edit of the
 * document ends the preview as if cancelled: ie_fx_live turns false, and the
 * session only remains to be cancelled.
 *
 * On an infinite canvas a filter works at the level of the frame on what is in
 * view, or on the selection, and shows up when all pieces are done. */
typedef struct ie_fx ie_fx;

ie_fx *ie_fx_begin(ie_doc *d);       /* NULL: nothing to work on, too large, or no memory */
bool   ie_fx_live(const ie_fx *s);
/* The pieces nearest to (x, y) come first. */
bool   ie_fx_start(ie_fx *s, const ie_effect *e, double x, double y);
int    ie_fx_pieces(const ie_fx *s);
bool   ie_fx_piece(ie_fx *s, int i);                 /* false when out of memory */
bool   ie_fx_show(ie_fx *s, int i);
void   ie_fx_compare(ie_fx *s, bool original);       /* show the layer as it was, or the result again */
/* What centres count from: the selection's box, or the canvas. */
void   ie_fx_area(const ie_fx *s, double *x0, double *y0, double *x1, double *y1);
bool   ie_fx_apply(ie_fx *s);        /* one undo step; false and no change unless every piece was shown */
void   ie_fx_cancel(ie_fx *s);       /* NULL is fine */

/* All of it at once, on this thread. */
bool   ie_doc_effect(ie_doc *d, const ie_effect *e);

#ifdef __cplusplus
}
#endif
#endif
