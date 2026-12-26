/* SPDX-License-Identifier: MIT */
/* Colour management in the interface: the document's profile, soft proofs and
 * exposure, files for print shops, and colours as inks or Lab. */
#ifndef APP_COLOUR_UI_H
#define APP_COLOUR_UI_H

#include "ie/ie_colour.h"
#include "ie/ie_doc.h"

#include <SDL3/SDL.h>

void colour_ui_image_items(const ie_doc *d); /* for the Image menu */
void colour_ui_view_items(void);             /* for the View menu */
void colour_ui_open_print(void);             /* the dialog that makes a file for print */
/* Once per frame, for the windows and for how the document is shown. Returns
 * a text for the status bar or NULL; *failed says that it is a problem. */
const char *colour_ui_frame(SDL_Window *win, ie_doc *d, const char *path, bool *failed);
void colour_ui_event(const SDL_Event *e); /* the window may have moved to another screen */
/* What each open document has for itself of how it is shown. */
typedef struct colour_ui_view {
    float exposure;
    bool proofing;
} colour_ui_view;
colour_ui_view colour_ui_get_view(void);
void colour_ui_set_view(const colour_ui_view *v); /* another document shows; NULL: a new one, without a proof */
void colour_ui_doc_closes(const ie_doc *d);       /* before it is freed */
void colour_ui_quit(void);

/* What the status bar says about the colours; empty when there is nothing special. */
void colour_ui_describe(const ie_doc *d, char *out, size_t cap);

/* An sRGB colour, 0..1, as ink in percent (kind IE_PROFILE_CMYK, on the paper
 * that is proofed) or as L, a and b, and back. */
void colour_ui_from_rgb(ie_profile_kind kind, const float rgb[3], float v[4]);
void colour_ui_to_rgb(ie_profile_kind kind, const float v[4], float rgb[3]);
/* Changes when the same colour would give other inks. */
unsigned colour_ui_ink_version(void);

#endif
