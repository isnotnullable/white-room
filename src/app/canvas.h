/* SPDX-License-Identifier: MIT */
#ifndef APP_CANVAS_H
#define APP_CANVAS_H
#include <SDL3/SDL.h>
#include "ie/ie_doc.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Draws a document with pan and zoom. Uses renderer pixels throughout. */
typedef struct canvas canvas;

canvas *canvas_new(SDL_Renderer *r);
void    canvas_free(canvas *c);
/* Forget all textures: another document, or a lost graphics device. */
void    canvas_reset(canvas *c);
void    canvas_rebuild(canvas *c);

void    canvas_set_area(canvas *c, SDL_FRect area);      /* where it may draw */
double  canvas_zoom(const canvas *c);
void    canvas_fit(canvas *c, const ie_doc *d);
void    canvas_set_zoom(canvas *c, const ie_doc *d, double zoom, float px, float py);  /* keep (px, py) fixed */
void    canvas_pan(canvas *c, const ie_doc *d, float dx, float dy);
void    canvas_to_doc(const canvas *c, float px, float py, double *x, double *y);
/* Returns true when parts of the picture are still being computed. */
bool    canvas_draw(canvas *c, ie_doc *d);

#ifdef __cplusplus
}
#endif
#endif
