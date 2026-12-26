/* SPDX-License-Identifier: MIT */
/* The grid, the guides and the rulers as they show over the canvas, and their
 * part of the View menu. What dragging does with them is in edit_tools.cpp. */
#ifndef APP_GUIDES_UI_H
#define APP_GUIDES_UI_H

#include <SDL3/SDL.h>

#include "ie/ie_layout.h"
#include "imgui.h"

/* Where the document is on the screen. */
struct GuideMap {
    double x, y;    /* window position of the document's (0, 0) */
    double z;       /* window pixels per document pixel */
    SDL_FRect area; /* the canvas, without the rulers */
    int w, h;       /* the document */
};

float guides_ruler_size(void); /* width of a ruler, 0 when rulers are off */
bool guides_on_ruler(const GuideMap &m, float x, float y, bool *across_top);
/* The guide nearest to (x, y) and close enough to take hold of, or -1. */
int guides_at(const GuideMap &m, const ie_guide *g, int n, float x, float y);
void guides_draw_grid(const GuideMap &m, ImDrawList *dl);
/* The guides, with number `moving` (-1: none) left out. */
void guides_draw_lines(const GuideMap &m, ImDrawList *dl, const ie_guide *g, int n, int moving);
void guides_draw_guide(const GuideMap &m, ImDrawList *dl, const ie_guide &g);
void guides_draw_snap(const GuideMap &m, ImDrawList *dl, bool vertical, double at);
void guides_draw_rulers(const GuideMap &m, ImDrawList *dl, float mx, float my);
/* View menu entries. `doc` may be an infinite one, which has none of this. */
void guides_menu(ie_doc *doc);
/* Show or hide, and remember it: the keys for the menu entries. */
void guides_toggle(bool *setting);

#endif
