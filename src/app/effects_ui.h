/* SPDX-License-Identifier: MIT */
/* The Filters menu, and the window with a filter's settings. The canvas shows
 * the result while the settings change. edit_tools.cpp passes on what concerns
 * a filter that is open. */
#ifndef APP_EFFECTS_UI_H
#define APP_EFFECTS_UI_H

#include "edit_tools.h"

/* The Filters menu. True, with *type, when a filter was picked; the caller
 * finishes other work and calls fx_ui_open. */
bool fx_ui_menu(int *type, bool *again);
/* `again` applies the last settings at once. (x, y) is where the user looks. */
void fx_ui_open(EdHost *h, int type, bool again, double x, double y);
int fx_ui_last(void); /* the filter used last, or -1 */
/* Change a filter that a layer keeps. */
void fx_ui_edit(EdHost *h, int layer, int index);
/* The layer's filters, under its row in the layer list. */
void fx_ui_rows(EdHost *h, int layer);

bool fx_ui_is_open(void);
void fx_ui_frame(EdHost *h, double x, double y); /* the window; once per frame */
bool fx_ui_covers(float x, float y);             /* window coordinates */
void fx_ui_accept(void);                         /* apply as soon as it is finished */
void fx_ui_settle(EdHost *h);                    /* apply now, however long it takes */
bool fx_ui_abort(void);                          /* false when none was open */
/* The filter's centre, for those that have one. */
bool fx_ui_centre(double *x, double *y);
void fx_ui_set_centre(double x, double y);

#endif
