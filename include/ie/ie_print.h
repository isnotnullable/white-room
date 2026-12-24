/* SPDX-License-Identifier: MIT */
#ifndef IE_PRINT_H
#define IE_PRINT_H

#include "ie_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Paper sizes, where a picture goes on a page, and pages as PDF files. */

typedef struct ie_paper {
    const char *name;
    float       w, h;       /* millimetres, upright */
} ie_paper;

int             ie_paper_count(void);
const ie_paper *ie_paper_at(int i);                /* NULL when there is no such paper */
int             ie_paper_find(const char *name);   /* -1 when there is no such paper */
/* A length in pixels, rounded; at least 1. */
int             ie_mm_to_px(double mm, double dpi);
/* The paper that an image of this size covers exactly, or -1. */
int             ie_paper_match(int w, int h, double dpi, bool *landscape);

typedef enum ie_print_fit {
    IE_PRINT_ACTUAL,        /* the size that follows from the image's resolution */
    IE_PRINT_PAGE,          /* as large as fits between the margins */
    IE_PRINT_SCALE          /* a percentage of the actual size */
} ie_print_fit;

#define IE_PRINT_DPI 96     /* for images that do not say */

typedef struct ie_print_setup {
    ie_print_fit fit;
    double       percent;   /* for IE_PRINT_SCALE */
    double       margin;    /* millimetres, for IE_PRINT_PAGE */
} ie_print_setup;

/* A page as it lies in front of the reader, in millimetres. The printer can
 * reach the area from (x0, y0) to (x1, y1). */
typedef struct ie_print_page { double w, h, x0, y0, x1, y1; } ie_print_page;

typedef struct ie_print_place {
    double x, y, w, h;      /* the whole image on the page, centred, in millimetres */
    double dpi;             /* image pixels per inch of paper */
    bool   cut;             /* parts lie where the printer cannot reach */
    /* The part of the image that lands on the page, in image pixels, and
     * where that part goes. sw is 0 when nothing does. */
    int    sx, sy, sw, sh;
    double px, py, pw, ph;
} ie_print_place;

ie_print_place ie_print_layout(const ie_print_page *page, int w, int h, double dpi, const ie_print_setup *s);

/* One page with one picture. rgb is w*h*3 bytes and is changed on the way.
 * smooth asks for soft steps between pixels when the picture is enlarged. */
bool ie_print_pdf(const ie_print_page *page, const ie_print_place *at, uint8_t *rgb, int w, int h,
                  bool smooth, const char *title, ie_buf *out);

#ifdef __cplusplus
}
#endif
#endif
