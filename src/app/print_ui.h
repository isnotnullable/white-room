/* SPDX-License-Identifier: MIT */
#ifndef APP_PRINT_UI_H
#define APP_PRINT_UI_H
#include <SDL3/SDL.h>
#include "ie/ie_doc.h"

/* The paper that is usual where the user lives, see ie_paper_at. */
int  paper_usual(void);
/* "A4 (210 x 297 mm)" */
void paper_label(int paper, char *out, size_t cap);
/* "210 x 297 mm (8.27 x 11.69 in)" */
void paper_size_text(double w_mm, double h_mm, char *out, size_t cap);
/* Pixels per inch, from a list or typed in. */
bool dpi_input(const char *label, int *dpi);

/* The print window. The document must not change while it is open. */
void print_ui_open(SDL_Renderer *ren, ie_doc *d, const char *title);
void print_ui_frame(ie_doc *d);
/* After Print was pressed: waiting for a frame that says so, then ready. */
bool print_ui_waiting(void);
bool print_ui_ready(void);
/* Prints and says how it went in `status`; false when that is an error. Blocks. */
bool print_ui_run(SDL_Window *win, ie_doc *d, char *status, size_t cap);
void print_ui_textures_lost(SDL_Renderer *ren);
void print_ui_shutdown(void);

#endif
