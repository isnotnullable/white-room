/* SPDX-License-Identifier: MIT */
/* The few parts of stb_truetype that text layers use. The implementation is
 * private to truetype.c, because Dear ImGui carries its own copy. */
#ifndef IE_TRUETYPE_H
#define IE_TRUETYPE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct tt_font tt_font;
tt_font *tt_open(const uint8_t *data, size_t len, int index); /* keeps using data */
void tt_close(tt_font *f);
void tt_metrics(const tt_font *f, float size, float *ascent, float *descent, float *line);
/* 0 when the font does not have it. The pictures of a symbol font such as
 * Wingdings are also found under the keys that type them. */
int tt_glyph(const tt_font *f, uint32_t codepoint);
bool tt_symbolic(const tt_font *f);
/* The next character of UTF-8 text; damaged bytes read as U+FFFD. */
uint32_t tt_next_char(const char **p);
float tt_advance(const tt_font *f, float size, int glyph, int next); /* with kerning */
/* Bounds of the glyph's bitmap relative to a pen at a fraction of a pixel. */
void tt_box(const tt_font *f, float size, int glyph, float fx, float fy, int *x0, int *y0, int *x1, int *y1);
void tt_draw(const tt_font *f, float size, int glyph, float fx, float fy, uint8_t *out, int w, int h, int stride);

/* An outline moved, turned or skewed: m takes pixels of the upright glyph, with
 * the pen at (0, 0) and y down, to pixels of the picture:
 * x' = m[0] x + m[1] y + m[2], y' = m[3] x + m[4] y + m[5].
 * With out NULL only the bounds box[4] (x0 y0 x1 y1) are found; otherwise the
 * coverage is drawn into a picture of exactly those bounds. False: nothing. */
bool tt_draw_mapped(const tt_font *f, float size, int glyph, const double m[6], int box[4], uint8_t *out);
/* The same for a rectangle. */
bool tt_rect_mapped(double x0, double y0, double x1, double y1, const double m[6], int box[4], uint8_t *out);
#endif
