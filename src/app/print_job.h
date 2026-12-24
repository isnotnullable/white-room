/* SPDX-License-Identifier: MIT */
#ifndef APP_PRINT_JOB_H
#define APP_PRINT_JOB_H
#include <SDL3/SDL.h>
#include "ie/ie_image.h"
#include "ie/ie_print.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Sends one picture to a printer. Windows shows its own print dialog, which
 * chooses the printer and the copies and may change the paper. Elsewhere the
 * page goes to CUPS as a PDF file, through its lp command. */
typedef struct print_job {
    ie_image       im;          /* opaque; print_run frees it, as early as it can */
    double         dpi;         /* 0 = not known */
    const char    *title;
    int            paper;       /* see ie_paper_at */
    bool           landscape;
    ie_print_setup setup;
    bool           hard;        /* keep pixels as sharp squares */
    const char    *printer;     /* CUPS only, like the copies */
    int            copies;
} print_job;

typedef enum print_result { PRINT_SENT, PRINT_CANCELLED, PRINT_FAILED } print_result;

/* Blocks until the page is handed over. note holds the error, or the printer. */
print_result print_run(SDL_Window *win, print_job *job, char *note, size_t cap);

/* Whether the system's own dialog chooses the printer. */
bool print_has_dialog(void);
/* Names of the printers, one after another, each ended by a NUL. Returns how
 * many; *first is the default one. */
int  print_list(char *names, size_t cap, int *first);

#ifdef __cplusplus
}
#endif
#endif
