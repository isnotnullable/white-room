/* SPDX-License-Identifier: MIT */
/* The brush's part of the tool panel: presets, a sample stroke and the shape. */
#ifndef APP_BRUSH_UI_H
#define APP_BRUSH_UI_H

#include <SDL3/SDL.h>

#include "ie/ie_doc.h"

enum BrushAsk { BRUSH_ASK_NOTHING, BRUSH_ASK_TIP, BRUSH_ASK_TEXTURE }; /* a picture file */

void brush_ui_init(ie_brush *b, float *smoothing); /* the first preset */
BrushAsk brush_ui(SDL_Renderer *ren, ie_brush *b, float *smoothing);
/* The picture that was asked for. False with a reason in err. */
bool brush_ui_add(bool texture, const char *path, ie_brush *b, char *err, size_t errlen);
void brush_ui_textures_lost(void);
void brush_ui_shutdown(void);

#endif
