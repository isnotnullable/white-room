/* SPDX-License-Identifier: MIT */
/* What a text layer holds. A text is one string with runs of style over it,
 * set from a point, inside a box or along a path. A zeroed ie_text with a
 * string, a size and a line distance is plain text from a point. */
#ifndef IE_TEXT_H
#define IE_TEXT_H

#include "ie_anchor.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IE_TEXT_MAX         8192 /* bytes of text, with the final 0 */
#define IE_TEXT_MAX_FONTS   16   /* fonts in one text */
#define IE_TEXT_MAX_RUNS    256  /* changes of style in one text */
#define IE_TEXT_MAX_ANCHORS 64   /* points of the path a text follows */

enum { IE_ALIGN_LEFT = 0, IE_ALIGN_CENTRE, IE_ALIGN_RIGHT, IE_ALIGN_JUSTIFY };
/* Bold and italic are made from the font at hand. For a font's own bold or
 * italic, choose that font. */
enum { IE_TEXT_BOLD = 1, IE_TEXT_ITALIC = 2, IE_TEXT_UNDERLINE = 4, IE_TEXT_STRIKE = 8 };

typedef struct ie_text_style {
    float size;     /* pixels per em */
    float spacing;  /* added after each character, in thousandths of an em */
    float baseline; /* pixels above the line */
    uint8_t rgb[3];
    uint8_t flags; /* IE_TEXT_BOLD and so on */
    uint8_t font;  /* 0 = ie_text.font, otherwise ie_text.fonts[font - 1] */
} ie_text_style;

typedef struct ie_text_run {
    uint16_t start; /* byte of the text where the style begins */
    ie_text_style style;
} ie_text_run;

typedef struct ie_text {
    char text[IE_TEXT_MAX]; /* UTF-8, lines separated by \n */
    char font[256];         /* a name, for finding the font again */
    double x, y;            /* start of the first baseline; the top left corner of a box */
    float size;             /* pixels per em */
    float line;             /* line distance, 1 = the font's own */
    int32_t align;          /* IE_ALIGN_..., of the anchor, the box or the path */
    uint8_t rgb[3];
    uint8_t flags;
    float spacing, baseline; /* as in ie_text_style */
    float paragraph;         /* pixels added after a line that ends in \n */
    float box_w, box_h;      /* a box to wrap in; 0 width = none, 0 height = no end */
    float m[4];              /* turns and skews around (x, y): a b c d; all 0 = as it is */
    /* A path to follow instead of a straight line, in the document's pixels. */
    int32_t path_n;
    bool path_flip;    /* run the other way, on the other side */
    float path_offset; /* pixels along the path */
    ie_anchor path[IE_TEXT_MAX_ANCHORS];
    /* Runs cover the text in order, the first from byte 0. With none, all of it
     * has the style of the fields above. */
    int32_t nfonts, nruns;
    char fonts[IE_TEXT_MAX_FONTS - 1][256];
    ie_text_run runs[IE_TEXT_MAX_RUNS];
} ie_text;

/* ---- changing the style of parts ----
 * from and to are bytes of t->text; an empty range changes nothing, except in
 * an empty text. */
enum {
    IE_TEXT_SET_FONT = 1,
    IE_TEXT_SET_SIZE = 2,
    IE_TEXT_SET_SPACING = 4,
    IE_TEXT_SET_BASELINE = 8,
    IE_TEXT_SET_COLOUR = 16,
    IE_TEXT_SET_BOLD = 32,
    IE_TEXT_SET_ITALIC = 64,
    IE_TEXT_SET_UNDERLINE = 128,
    IE_TEXT_SET_STRIKE = 256
};
void ie_text_style_at(const ie_text *t, int at, ie_text_style *out);
/* False when there is no room for another run. */
bool ie_text_set_style(ie_text *t, int from, int to, unsigned what, const ie_text_style *s);
/* The number of the font with this name, added if need be; -1 when full. */
int ie_text_font(ie_text *t, const char *name);
const char *ie_text_font_name(const ie_text *t, int font);
/* Put new text in place of the old one. What was kept keeps its style, what was
 * typed takes the style before it. */
void ie_text_replace(ie_text *t, const char *text);

/* Set the text along the part of a path that holds anchor i, from the place t
 * (0..1) along the curve that starts there. False when the part has no curve or
 * too many points. */
bool ie_text_follow(ie_text *t, const ie_anchor *a, int n, int i, double u);

/* What a plain string and a few numbers cannot say, for files: spaces, numbers
 * and font names. NULL: nothing of the kind, or no memory (then *failed). */
char *ie_text_write(const ie_text *t, bool *failed);
/* False, and t unchanged, when damaged or unknown. */
bool ie_text_read(const char *s, ie_text *t);

#ifdef __cplusplus
}
#endif
#endif
