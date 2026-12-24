/* SPDX-License-Identifier: MIT */
/* How the program looks: rounded cards on a dark backdrop, rounded controls,
 * and one accent colour for whatever is switched on. Ordinary Dear ImGui
 * widgets take all of this from the style. The functions below are for the few
 * things the style cannot express. */
#ifndef APP_THEME_H
#define APP_THEME_H

/* The key for commands, as menus and hints show it. */
#ifdef __APPLE__
#  define KEY_CTRL "Cmd"
#else
#  define KEY_CTRL "Ctrl"
#endif
#include "imgui.h"

/* Fill a style with our sizes, at a display scale of 1, and our colours. */
void  theme_apply(ImGuiStyle *st);
/* Then, for a touch screen: everything big enough for a finger. */
void  theme_for_fingers(ImGuiStyle *st);

float theme_gap(void);                  /* between cards, at the current scale */
ImU32 theme_backdrop(void);             /* behind the cards */
ImU32 theme_canvas(void);               /* around the picture */

/* Between push and pop, buttons look switched on, or take the look of a quiet
 * list entry when `on` is false. */
void  theme_push_choice(bool on);
void  theme_pop_choice(void);

/* The button that a dialog is about. */
bool  theme_primary(const char *label, ImVec2 size);

/* A rounded track with one entry per name, of which one is chosen, and then its
 * label. As wide as its text, or `width` when that is above 0; never wider than
 * the room there is. True when the choice changed. */
bool  theme_segments(const char *label, const char *const *names, int count, int *chosen, float width);

/* Round off the corners of a rectangle that something else has drawn. */
void  theme_round_corners(ImDrawList *dl, ImVec2 min, ImVec2 max);
#endif
