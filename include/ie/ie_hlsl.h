/* SPDX-License-Identifier: MIT */
#ifndef IE_HLSL_H
#define IE_HLSL_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the shader editor needs to know about HLSL text: the tokens, for
 * colouring, and the places where a colour is written out in numbers. This is
 * not a parser; anything it does not know is left plain. */

typedef enum ie_hlsl_kind {
    IE_HLSL_NAME = 0,
    IE_HLSL_COMMENT,
    IE_HLSL_DIRECTIVE, /* #define and the like, up to a comment or the end of the line */
    IE_HLSL_KEYWORD,
    IE_HLSL_TYPE,
    IE_HLSL_NUMBER,
    IE_HLSL_STRING,
    IE_HLSL_FUNCTION, /* a name with "(" after it */
    IE_HLSL_BUILTIN,  /* what HLSL or the editor already provides */
    IE_HLSL_PUNCT,
    IE_HLSL_KINDS /* how many there are */
} ie_hlsl_kind;

typedef struct ie_hlsl_token {
    size_t start, len; /* bytes; a comment can run over several lines */
    ie_hlsl_kind kind;
} ie_hlsl_token;

/* Which words are of which kind, and the colour of each kind. It starts as
 * data/shader_highlighting.ini, which is built in, and a user's own file of the
 * same format goes on top: its colours replace, and its words are added or move
 * to the section they are written in. */
typedef struct ie_hlsl_style ie_hlsl_style;

extern const char ie_hlsl_style_default[]; /* the text of that file */

ie_hlsl_style *ie_hlsl_style_new(void); /* the built-in one; NULL when memory runs out */
void ie_hlsl_style_free(ie_hlsl_style *s);
/* Apply a file. A line that makes no sense is left out and the rest still
 * applies; then the result is false and `err` says what and where. */
bool ie_hlsl_style_read(ie_hlsl_style *s, const char *text, size_t len, char *err, size_t errlen);
/* False when the kind has no colour of its own. `rgba` is 0xRRGGBBAA. */
bool ie_hlsl_style_colour(const ie_hlsl_style *s, ie_hlsl_kind k, uint32_t *rgba);

/* The next token at or after *pos, which moves past it. Start with *pos = 0.
 * Blanks are skipped. False at the end of the text. Without a style, no word is
 * a keyword, type or built-in. */
bool ie_hlsl_next(const ie_hlsl_style *s, const char *text, size_t len, size_t *pos, ie_hlsl_token *t);

typedef struct ie_hlsl_colour {
    size_t start, len; /* from the type name or "{" to the closing bracket */
    float rgba[4];
    bool has_alpha;
    bool srgb;    /* written inside srgbToLinear(), so not linear light */
    bool setting; /* what a colour setting starts with */
} ie_hlsl_colour;

/* The next colour at or after *pos: float3 or float4 (or half, min16float)
 * made of plain numbers that are not negative, or the { r, g, b } that a
 * colour setting starts with. Start with *pos = 0. */
bool ie_hlsl_next_colour(const char *text, size_t len, size_t *pos, ie_hlsl_colour *c);

/* The line, from 1, that a compiler message about the user's shader names as
 * "shader(12)" or "shader:12". 0 when it names none. */
int ie_hlsl_error_line(const char *messages);

#ifdef __cplusplus
}
#endif
#endif
