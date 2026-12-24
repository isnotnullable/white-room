/* SPDX-License-Identifier: MIT */
/* The choice of a font: a list in which every name is written in its own font,
 * and next to the list all characters of the font under the pointer. */
#ifndef APP_FONT_LIST_H
#define APP_FONT_LIST_H
#include <SDL3/SDL.h>

/* `font` is an index in fonts.h, or -1 for the font of the user interface.
 * `density` is renderer pixels per window coordinate. True when it changed. */
bool font_list(SDL_Renderer *ren, float density, int *font);
/* There are names in view that are still to be drawn in the next frames. */
bool font_list_busy(void);
/* Drops all pictures. They are made again when needed. */
void font_list_forget(void);
#endif
