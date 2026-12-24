/* SPDX-License-Identifier: MIT */
/* What a font looks like, for lists of fonts: single glyphs and short lines as
 * coverage, and which characters there are. Text in documents is in ie_edit.h
 * and is drawn with the same glyphs. */
#ifndef IE_FONT_H
#define IE_FONT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ie_font ie_font;

/* `data` is a TrueType or OpenType file, or a collection of which `index` is
 * one font. It must stay as long as the font is open. NULL when unreadable. */
ie_font *ie_font_open(const uint8_t *data, size_t len, int index);
void     ie_font_close(ie_font *f);

/* The characters that have a glyph of their own and leave a mark, in the order
 * people look for them: letters, digits and punctuation of ASCII, then the rest
 * by code point. Returns how many there are and writes at most `cap`. */
size_t   ie_font_chars(const ie_font *f, uint32_t *out, size_t cap);

/* False when the text would not be readable in this font: a character is
 * missing, or the font has pictures in place of letters. */
bool     ie_font_can_write(const ie_font *f, const char *utf8);

/* Draws one line into 8-bit coverage of w x h pixels, starting at x and centred
 * from top to bottom. What does not fit is cut off. `size` is the em square in
 * pixels, and is made smaller when the line is too tall. Returns where the line
 * ends, which can be past w. */
float    ie_font_line(const ie_font *f, float size, const char *utf8, float x, uint8_t *out, int w, int h, int stride);

/* The same for one character in the middle of a cell, made smaller when the
 * cell is too small for it. */
void     ie_font_cell(const ie_font *f, float size, uint32_t c, uint8_t *out, int w, int h, int stride);

#ifdef __cplusplus
}
#endif
#endif
