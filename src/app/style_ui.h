/* SPDX-License-Identifier: MIT */
/* The window with the active layer's effects. They show on the canvas as the
 * settings change, and stay editable afterwards. */
#ifndef APP_STYLE_UI_H
#define APP_STYLE_UI_H

#include "ie/ie_edit.h"
#include "ie/ie_canvas.h"

#include <SDL3/SDL.h>

/* Do the active layer and the kind of document allow effects? */
bool style_ui_possible(const ie_doc *d);
void style_ui_open(void);
void style_ui_frame(ie_doc *d, SDL_FRect area); /* once per frame */
bool style_ui_covers(float x, float y);         /* window coordinates */

#endif
