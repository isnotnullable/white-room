/* SPDX-License-Identifier: MIT */
#ifndef APP_SETTINGS_UI_H
#define APP_SETTINGS_UI_H
#include <SDL3/SDL.h>

/* The dialog behind Edit > Settings. Changes count and are saved at once. */
void settings_ui_open(void);
/* Once per frame. A text for the status bar when something went wrong, or NULL. */
const char *settings_ui_frame(SDL_Window *win);

#endif
