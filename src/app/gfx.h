/* SPDX-License-Identifier: MIT */
#ifndef APP_GFX_H
#define APP_GFX_H
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Chooses what draws the window: Metal on Apple systems, Vulkan on Linux and
 * Android, Direct3D on Windows, or what the user picked under View > Graphics.
 * The pick is kept in graphics.txt in the settings folder. */

/* No choice was made. For work that prepares the usual driver; may come
 * before SDL_Init. */
bool gfx_is_automatic(void);
/* `wanted`: from the command line, for this start only, or NULL. Falls back
 * until something works; NULL when not even the software renderer does. */
SDL_Renderer *gfx_open(SDL_Window *win, const char *wanted);
/* Call after each picture that reached the screen. A driver that takes the
 * program down before the third one is not used again. */
void gfx_shown(void);

/* For the menu. "" stands for automatic. */
int         gfx_count(void);
const char *gfx_driver(int i);             /* SDL's name; the first is "" */
const char *gfx_name(const char *driver);  /* for people */
const char *gfx_choice(void);
bool        gfx_choose(const char *driver);/* from the next start on */
/* Why another driver than the chosen one is in use, or NULL. */
const char *gfx_note(void);

#ifdef __cplusplus
}
#endif
#endif
