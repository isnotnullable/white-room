/* SPDX-License-Identifier: MIT */
/* The Shape and Pen tools. Positions are document pixels; edit_tools.cpp turns
 * window coordinates into them and back. */
#ifndef APP_SHAPE_UI_H
#define APP_SHAPE_UI_H

#include "edit_tools.h"
#include "ie/ie_shape.h"
#include "imgui.h"

struct ShapeUi;
ShapeUi *shape_new(void);
void shape_free(ShapeUi *s);
void shape_reset(ShapeUi *s); /* another document was opened */

typedef ImVec2 (*ShapeToWin)(const void *ctx, double x, double y);

/* `reach` is how far, in document pixels, a press may miss a point and still
 * take hold of it. */
void shape_press(ShapeUi *s, const EdHost *h, bool pen, double x, double y, double reach, SDL_Keymod mod);
void shape_motion(ShapeUi *s, const EdHost *h, double x, double y, SDL_Keymod mod);
void shape_release(ShapeUi *s, const EdHost *h);
bool shape_key(ShapeUi *s, const EdHost *h, SDL_Keycode key);
void shape_options(ShapeUi *s, const EdHost *h, bool pen);
void shape_overlay(ShapeUi *s, const EdHost *h, bool pen, ImDrawList *dl, ShapeToWin to_win, const void *ctx, float mx,
                   float my);
/* Once per frame while one of the two tools is chosen: the options follow the
 * active layer, and the colour chosen elsewhere goes to it. */
void shape_update(ShapeUi *s, const EdHost *h, bool idle);
bool shape_pending(const ShapeUi *s); /* a path or a drag is under way */
void shape_settle(ShapeUi *s, const EdHost *h);
/* Take the dragged shape back, or finish the path. False when there was nothing. */
bool shape_abort(ShapeUi *s, const EdHost *h);

#endif
