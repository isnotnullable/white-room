/* SPDX-License-Identifier: MIT */
/* On Windows the program draws its own title bar: the menus, the title and the
 * minimize, maximize and close buttons share one strip. Windows still does the
 * moving, snapping and resizing, because it is told what each spot of the strip
 * stands for. Elsewhere the system's title bar stays and this is a menu bar. */
#ifndef APP_TITLEBAR_H
#define APP_TITLEBAR_H
#include <SDL3/SDL.h>

/* Take over the title bar, before the window is shown. The system's own stays
 * if that fails. */
void titlebar_init(SDL_Window *win);

/* Around the menus, like BeginMainMenuBar and EndMainMenuBar: call the second
 * one only when the first returned true. */
bool titlebar_begin(void);
void titlebar_end(void);
#endif
