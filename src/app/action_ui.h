/* SPDX-License-Identifier: MIT */
#ifndef APP_ACTION_UI_H
#define APP_ACTION_UI_H
#include <SDL3/SDL.h>
#include "ie/ie_action.h"

/* The windows for recorded actions and batch processing. */
void action_ui_open(SDL_Window *win, const char *settings_folder); /* at the start */
void action_ui_close(void);                                        /* at the end: stops a batch */
void action_ui_show_actions(void);
void action_ui_show_batch(void);
/* Whether one of them is there, in window coordinates. */
bool action_ui_covers(float x, float y);
/* An action is being played on the open picture: hold other edits back. */
bool action_ui_playing(void);
/* Once a frame. settle(user) finishes what a tool has open on the picture.
 * Returns true while it wants further frames; *status gets a line to show. */
bool action_ui_frame(ie_doc *d, void (*settle)(void *user), void *user, const char **status);

#endif
