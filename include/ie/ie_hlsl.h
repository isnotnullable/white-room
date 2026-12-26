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
    IE_HLSL_PUNCT
} ie_hlsl_kind;

typedef struct ie_hlsl_token {
    size_t start, len; /* bytes; a comment can run over several lines */
    ie_hlsl_kind kind;
} ie_hlsl_token;

/* The next token at or after *pos, which moves past it. Start with *pos = 0.
 * Blanks are skipped. False at the end of the text. */
bool ie_hlsl_next(const char *text, size_t len, size_t *pos, ie_hlsl_token *t);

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
