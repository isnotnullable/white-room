/* SPDX-License-Identifier: MIT */
/* The editing tools beyond brush, eraser and fill: selections, move,
 * transform, crop, gradient, text, clone, heal, smudge, dodge and burn, with their menus and panels.
 * main.cpp owns the document and the window and calls in here. */
#ifndef APP_EDIT_TOOLS_H
#define APP_EDIT_TOOLS_H

#include <SDL3/SDL.h>

#include "canvas.h"
#include "ie/ie_edit.h"

enum EditTool {
    ED_NONE = -1,
    ED_RECT,
    ED_ELLIPSE,
    ED_LASSO,
    ED_WAND,
    ED_SMART, /* click to select, see ai_select.h */
    ED_MOVE,
    ED_TRANSFORM,
    ED_CROP,
    ED_GRADIENT,
    ED_TEXT,
    ED_SHAPE,
    ED_PEN,
    ED_CLONE,
    ED_HEAL,
    ED_SMUDGE,
    ED_DODGE,
    ED_BURN,
    ED_TOOL_COUNT
};
/* Tools that paint strokes with the brush's size. */
static inline bool ed_strokes(EditTool t) { return t >= ED_CLONE && t <= ED_BURN; }

/* What the tools share with the rest of the app. Kept current by main.cpp. */
struct EdHost {
    SDL_Renderer *ren;
    canvas *view;
    ie_doc *doc;
    SDL_FRect area; /* canvas, in window coordinates */
    float density;  /* renderer pixels per window coordinate */
    float *colour;  /* sRGB 0..1 */
    ie_brush *brush;
    char *status;
    size_t status_cap;
    bool *fit_wanted;
    EditTool tool;
    bool touch; /* fingers and an on-screen keyboard */
};

#define ED_NEEDS_SIZE "This does not work on an infinite canvas yet."
#define ED_NO_EDGES   "An infinite canvas has no size and no edges, so there is nothing to crop, resize or turn."

struct Editor;
Editor *ed_new(const EdHost *host);
void ed_free(Editor *e);
EdHost *ed_host(Editor *e);

/* Another document was opened: forget everything about the old one. */
void ed_reset(Editor *e, ie_doc *doc);
void ed_set_tool(Editor *e, EditTool t);
/* Finish what is in progress (a transform, a text) before another command. */
void ed_settle(Editor *e);
/* Drop it instead. Returns false when there was nothing. */
bool ed_abort(Editor *e);
bool ed_dragging(const Editor *e);
/* A transform or text is under way that ed_settle would apply. */
bool ed_pending(const Editor *e);
/* It holds a texture that cannot be made again: keep the renderer. */
bool ed_has_texture(const Editor *e);

/* Pointer input in window coordinates. */
/* The rulers. ed_ruler_press starts a new guide from one, and dragging it goes
 * on like any drag of the editor; false when (x, y) is not on a ruler. */
bool ed_ruler_press(Editor *e, float x, float y);
float ed_ruler_size(const Editor *e); /* 0 when there are none */
/* Would a press here take hold of a guide? 1 a vertical one, 2 a horizontal one, 0 no. */
int ed_over_guide(const Editor *e, float x, float y);
void ed_press(Editor *e, float x, float y, SDL_Keymod mod, float pressure);
void ed_motion(Editor *e, float x, float y, SDL_Keymod mod);
void ed_release(Editor *e);
/* True when the key was used. */
bool ed_key(Editor *e, const SDL_KeyboardEvent *k);

void ed_edit_menu(Editor *e, bool *new_image); /* items for the Edit menu; set when one asks to paste as a new image */
void ed_layer_menu(Editor *e);                 /* items for the Layer menu */
void ed_view_items(Editor *e);                 /* items for the View menu */
void ed_image_menu(Editor *e);                 /* items for the Image menu */
void ed_select_menu(Editor *e);                /* the Select menu */
void ed_filter_menu(Editor *e);                /* the Filters menu */
/* The window of a filter covers this point, or all clicks belong to a filter. */
bool ed_covers(float x, float y);
bool ed_wants_clicks(void);
void ed_options(Editor *e);     /* the active tool's settings */
void ed_layer_panel(Editor *e); /* adjustment settings and buttons above the layer list */
/* Before and after a row of the layer list. */
void ed_row_begin(Editor *e, int i);
void ed_row_end(Editor *e, int i);
void ed_popups(Editor *e);
void ed_update(Editor *e, bool idle);                      /* once per frame, after the panels */
void ed_overlay(Editor *e, float mx, float my, bool over); /* previews, in the background draw list */
void ed_draw_selection(Editor *e);                         /* the moving outline, between canvas and UI */
bool ed_animated(const Editor *e);
bool ed_counting(Editor *e);        /* the histogram wants more frames */
bool ed_adjusting(const Editor *e); /* an adjustment layer is active */
void ed_properties(Editor *e);      /* the histogram and the active adjustment's settings */

/* Why the active layer cannot be painted on, or NULL when it can. */
const char *ed_paint_problem(const ie_doc *d);

#endif
