/* SPDX-License-Identifier: MIT */
#ifndef IE_COLOUR_H
#define IE_COLOUR_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ICC colour profiles: what the numbers in a picture look like. Everywhere in
 * this editor NULL stands for sRGB, the colours of ordinary screens. */

typedef enum ie_profile_kind {
    IE_PROFILE_RGB = 0,
    IE_PROFILE_GREY,
    IE_PROFILE_CMYK, /* inks */
    IE_PROFILE_LAB   /* colours as people see them */
} ie_profile_kind;

typedef enum ie_profile_id {
    IE_PROFILE_SRGB = 0,
    IE_PROFILE_DISPLAY_P3,  /* phones and newer screens */
    IE_PROFILE_ADOBE_RGB,   /* cameras and print */
    IE_PROFILE_REC2020,     /* HDR video */
    IE_PROFILE_PROPHOTO,    /* more than anyone can see; not for 8 bits */
    IE_PROFILE_CMYK_EUROPE, /* offset print on coated paper, FOGRA39 */
    IE_PROFILE_CMYK_US,     /* the same by US practice, GRACoL (CGATS TR 006) */
    IE_PROFILE_LAB_D50,
    IE_PROFILE_ID_COUNT
} ie_profile_id;

/* What happens to colours that the target cannot show. */
typedef enum ie_intent {
    IE_INTENT_PERCEPTUAL = 0, /* everything moves a little: photographs */
    IE_INTENT_RELATIVE,       /* the others stay exact; white becomes the paper */
    IE_INTENT_SATURATION,     /* vivid rather than right: charts */
    IE_INTENT_ABSOLUTE,       /* the paper's own tint shows */
    IE_INTENT_COUNT
} ie_intent;

typedef struct ie_profile ie_profile; /* never changes; may be used from any thread */

/* NULL when it is damaged or of a kind that pictures cannot have. */
ie_profile *ie_profile_from_bytes(const void *icc, size_t len);
ie_profile *ie_profile_builtin(ie_profile_id id); /* NULL only without memory */
ie_profile *ie_profile_ref(const ie_profile *p);
void ie_profile_unref(ie_profile *p);
const char *ie_profile_name(const ie_profile *p); /* UTF-8 */
ie_profile_kind ie_profile_kind_of(const ie_profile *p);
const void *ie_profile_bytes(const ie_profile *p, size_t *len); /* NULL for sRGB */
bool ie_profile_same(const ie_profile *a, const ie_profile *b);
/* Does it show RGB numbers, or grey ones, as sRGB does, near enough? */
bool ie_profile_is_srgb(const ie_profile *p);
/* An RGB profile whose numbers are in proportion to light? */
bool ie_profile_is_linear(const ie_profile *p);
/* The same primaries with other numbers: in proportion to light, or with the
 * curve of sRGB. NULL for profiles without primaries. */
ie_profile *ie_profile_with_curve(const ie_profile *p, bool linear);
/* An RGB profile from the CIE x and y of red, green, blue and white. */
ie_profile *ie_profile_from_primaries(const float xy[8], bool linear, const char *name);

/* Moves rows of pixels from one profile to another. RGB pixels are RGBA in any
 * of the three formats, and alpha goes along. Others have no alpha: 1 grey, 4
 * ink (0 = none) or 3 Lab values, of 8 or 16 bits (`fmt` says which); a and b
 * have their zero at 128 or 32896. RGB made from them is opaque. Floats
 * outside 0..1 come through between profiles with primaries. A converter may
 * be used by several threads at once. */
typedef struct ie_convert ie_convert;
ie_convert *ie_convert_new(const ie_profile *from, ie_format from_fmt, const ie_profile *to, ie_format to_fmt,
                           ie_intent intent, bool black_point);
/* What `from` would look like on `to` after being printed with `proof`. Colours
 * that it cannot print become grey if `warn`. */
ie_convert *ie_convert_new_proof(const ie_profile *from, const ie_profile *proof, const ie_profile *to,
                                 ie_intent intent, bool black_point, bool warn, ie_format fmt);
void ie_convert_row(const ie_convert *c, void *dst, const void *src, size_t n);
void ie_convert_free(ie_convert *c);

/* How a document is shown. It changes nothing in the document. */
typedef struct ie_look {
    float exposure;            /* stops brighter or darker */
    const ie_profile *proof;   /* show what this printer or screen would make of it, or NULL */
    ie_intent intent;          /* on the way to the printer */
    bool black_point;          /* fit black to its darkest black */
    bool gamut_warning;        /* grey where it cannot print a colour */
    const ie_profile *monitor; /* the screen in use */
} ie_look;

#ifdef __cplusplus
}
#endif
#endif
