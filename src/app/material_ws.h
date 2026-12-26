/* SPDX-License-Identifier: MIT */
/* The material workspace: a model next to the image, texture channels, a
 * shader editor, bakes and texture export. Everything it knows about the
 * document it reads from the document, so undo and files work on their own. */
#ifndef APP_MATERIAL_WS_H
#define APP_MATERIAL_WS_H
#include <SDL3/SDL.h>
#include "ie/ie_doc.h"

struct matws;

struct matws_host { /* what the editor lends it for one frame */
    ie_doc *doc;
    const char *path;      /* the document's file, or NULL */
    const ie_brush *brush; /* size, hardness and so on; colour and erase are set */
    bool can_paint;        /* the brush or the eraser is chosen */
    bool busy;             /* a dialog is open or a save is pending */
    float pressure;
    void (*status)(void *user, const char *text);
    void (*error)(void *user, const char *text);
    void (*example)(void *user, int i); /* open example material i, later than this call */
    void (*upscale)(void *user);        /* show the settings for upscaling the textures */
    void *user;
};

matws *matws_new(SDL_Window *w, SDL_Renderer *r);
void matws_free(matws *m);

bool matws_is_open(const matws *m);
/* For --shader-time: 0 while the shader is being made, 1 when the preview shows
 * it, -1 when it cannot. */
int matws_preview_state(const matws *m);
/* Draw the preview again in the next frame; returns its size. */
void matws_preview_redraw(matws *m, int *w, int *h);
bool matws_waiting(const matws *m); /* for the path of a file */
void matws_toggle(matws *m);
/* Another document took the place of the old one. Call right after. */
void matws_document_changed(matws *m, const ie_doc *d);
/* Example material i (see ie_examples.h) with its model and shader, for the
 * caller to use as the next document. NULL when memory runs out. */
ie_doc *matws_example(matws *m, int i);
/* The entries of a menu that lists them. Returns the chosen one, or -1. */
int matws_example_menu(void);
/* Part of the area that the 2D canvas keeps, 0..1 of its width. */
float matws_canvas_share(const matws *m);

/* Draws into the rectangle (window coordinates). Returns true while something
 * moves and another frame is needed soon. */
bool matws_frame(matws *m, const matws_host *h, SDL_FRect area);
/* Returns true when the event was a result of one of its dialogs. */
bool matws_event(matws *m, const matws_host *h, const SDL_Event *e);
/* True when it took the dropped file: a model or a shader. */
bool matws_drop(matws *m, const matws_host *h, const char *path);
/* Textures were lost with the graphics device. */
void matws_textures_lost(matws *m, SDL_Renderer *r); /* go on with this renderer */

/* Before a stroke on the 2D canvas or the model: paint the other channels too. */
void matws_before_stroke(matws *m, ie_doc *d);
/* Put text that is still being typed into the document. Before saving. */
void matws_flush(matws *m, ie_doc *d);

#endif
