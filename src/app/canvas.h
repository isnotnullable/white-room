/* SPDX-License-Identifier: MIT */
#ifndef APP_CANVAS_H
#define APP_CANVAS_H
#include <SDL3/SDL.h>
#include "ie/ie_canvas.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Draws a document with pan and zoom. Uses renderer pixels throughout. */
typedef struct canvas canvas;

canvas *canvas_new(SDL_Renderer *r);
void canvas_free(canvas *c);
/* Another document: draw everything again. */
void canvas_reset(canvas *c);
/* Destroy all textures and go on with this renderer. With NULL nothing is made. */
void canvas_rebuild(canvas *c, SDL_Renderer *r);

/* What part of a document shows, to come back to later. An infinite document
 * keeps that itself. */
typedef struct canvas_place {
    double zoom, ox, oy;
    float w, h;
} canvas_place;
canvas_place canvas_get_place(const canvas *c);
void canvas_set_place(canvas *c, const canvas_place *p);

void canvas_set_area(canvas *c, ie_doc *d, SDL_FRect area); /* where it may draw */
/* Screen pixels per document pixel. In an infinite document that is per pixel
 * of the view's level, so it stays near 1; canvas_zoom_text has the total. */
double canvas_zoom(const canvas *c, const ie_doc *d);
void canvas_zoom_text(const canvas *c, const ie_doc *d, char *out, size_t cap);
void canvas_fit(canvas *c, ie_doc *d);
void canvas_zoom_by(canvas *c, ie_doc *d, double factor, float px, float py); /* keep (px, py) fixed */
void canvas_actual_size(canvas *c, ie_doc *d);
void canvas_pan(canvas *c, ie_doc *d, float dx, float dy);
void canvas_to_doc(const canvas *c, const ie_doc *d, float px, float py, double *x, double *y);
/* The frame starts now: work done before canvas_draw counts against it. */
void canvas_frame_began(canvas *c);
/* Returns true when parts of the picture are still being computed. */
bool canvas_draw(canvas *c, ie_doc *d);

#ifdef __cplusplus
}
#endif
#endif
