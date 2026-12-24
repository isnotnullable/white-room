/* SPDX-License-Identifier: MIT */
/* The few parts of stb_truetype that text layers use. The implementation is
 * private to truetype.c, because Dear ImGui carries its own copy. */
#ifndef IE_TRUETYPE_H
#define IE_TRUETYPE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct tt_font tt_font;
tt_font *tt_open(const uint8_t *data, size_t len, int index);      /* keeps using data */
void     tt_close(tt_font *f);
void     tt_metrics(const tt_font *f, float size, float *ascent, float *descent, float *line);
/* 0 when the font does not have it. The pictures of a symbol font such as
 * Wingdings are also found under the keys that type them. */
int      tt_glyph(const tt_font *f, uint32_t codepoint);
bool     tt_symbolic(const tt_font *f);
/* The next character of UTF-8 text; damaged bytes read as U+FFFD. */
uint32_t tt_next_char(const char **p);
float    tt_advance(const tt_font *f, float size, int glyph, int next);   /* with kerning */
/* Bounds of the glyph's bitmap relative to a pen at a fraction of a pixel. */
void     tt_box(const tt_font *f, float size, int glyph, float fx, float fy, int *x0, int *y0, int *x1, int *y1);
void     tt_draw(const tt_font *f, float size, int glyph, float fx, float fy, uint8_t *out, int w, int h, int stride);
#endif
