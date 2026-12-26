/* SPDX-License-Identifier: MIT */
#ifndef APP_AI_SELECT_H
#define APP_AI_SELECT_H

#include "ie/ie_edit.h"

/* Click to select: a model on this computer finds the object at the clicked
 * points, or in the box, and it becomes the selection. The model stays loaded
 * in its own process while the tool is in use, so that only the first click
 * on a picture has to wait. Positions are document pixels. */

/* A click. `more` takes this place into the object, `less` leaves it out;
 * without an object in hand they add or take a new one from the selection. */
void ai_select_click(ie_doc *d, double x, double y, bool more, bool less, ie_sel_op op);
void ai_select_box(ie_doc *d, const double box[4], ie_sel_op op);
/* Once per frame. `idle`: the selection may be changed. A text for the status
 * bar, or NULL. */
const char *ai_select_update(ie_doc *d, bool idle);
void ai_select_options(void); /* the tool's part of the options panel */
/* The points of the object in hand, for drawing over the picture. */
int ai_select_points(const ie_doc *d, double (*xy)[2], bool *in, int max);
void ai_select_drop(void); /* the tool or the document was left: unload */

#endif
