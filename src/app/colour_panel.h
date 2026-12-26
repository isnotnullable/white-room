/* SPDX-License-Identifier: MIT */
/* The colour panel: our own hue ring and tone triangle, a spare colour, exact
 * values and the opacity of the paint. */
#ifndef APP_COLOUR_PANEL_H
#define APP_COLOUR_PANEL_H

#include "ie/ie_wheel.h"

struct ColourPanel {
    ie_wheel wheel;
    float spare[3]; /* the other colour, sRGB 0..1 */
    int grabbed;    /* part of the wheel being dragged */
    int mode;       /* of the fields: HSL, RGB, CMYK or Lab */
    /* Ink and Lab as they were typed, because many of them make the same colour. */
    float ink[4], ink_rgb[3];
    int ink_mode;
    unsigned ink_version;
    char hex[16];
};

void colour_panel_init(ColourPanel *p);
/* Draws the panel and changes *colour (sRGB 0..1) and *opacity (0..1).
 * opacity_used says whether the active tool has an opacity, sampling whether
 * the eyedropper is on. Returns true when the eyedropper button was pressed. */
bool colour_panel(ColourPanel *p, float colour[3], float *opacity, bool opacity_used, bool sampling);

#endif
