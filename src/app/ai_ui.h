/* SPDX-License-Identifier: MIT */
#ifndef APP_AI_UI_H
#define APP_AI_UI_H
#include <SDL3/SDL.h>
#include "canvas.h"
#include "ie/ie_doc.h"

/* Everything about AI models that the user sees: the AI menu, the job panel,
 * the "Models and keys" window, the mask, and putting results into the
 * document. main.cpp calls these. */

void ai_ui_init(SDL_Renderer *r);
void ai_ui_shutdown(void);
void ai_ui_show_upscale(void); /* open the AI tools window at Upscale */
void ai_ui_show_models(void);  /* open "Models and keys" */
struct ai_settings;
struct ai_settings *ai_ui_settings(void);
void ai_ui_menu(ie_doc *d); /* inside the main menu bar */
/* Windows and dialogs, once per frame. `idle`: the document may be changed.
 * `editing`: a transform or text is not applied yet; results wait for it, and
 * `settle` applies it when a job starts. */
void ai_ui_windows(ie_doc *d, bool idle, bool editing, void (*settle)(void *), void *user);
bool ai_ui_covers(float x, float y);       /* one of the windows is there */
void ai_ui_textures_lost(SDL_Renderer *r); /* go on with this renderer */
void ai_ui_doc_replaced(void);             /* call after the document was swapped */
/* What belongs to the document alone: its mask, and which jobs are for it. Take
 * it away before another document is shown, and give it back later. Taking NULL
 * back, or nothing, counts as a new document. */
typedef struct ai_ui_doc ai_ui_doc;
ai_ui_doc *ai_ui_doc_take(void); /* NULL without memory */
void ai_ui_doc_back(ai_ui_doc *k);
void ai_ui_doc_free(ai_ui_doc *k); /* the document was closed */
/* A text for the status bar, once, or NULL. */
const char *ai_ui_status(void);

/* How a layer was made, in words. */
const char *ai_ui_recipe_text(const char *recipe);

/* A finished result that becomes a new image: when wanted returns true, deal
 * with unsaved changes, then take it. */
bool ai_ui_doc_wanted(void);
ie_doc *ai_ui_take_doc(void);

/* ---- the mask: 255 = regenerate, 0 = keep ----
 * Without a painted mask the selection takes its place. */
void ai_ui_mask_stroke(ie_doc *d, double x0, double y0, double x1, double y1, float diameter, bool erase);
void ai_ui_mask_options(ie_doc *d);                          /* for the tool panel */
void ai_ui_draw(const canvas *c, ie_doc *d, SDL_FRect area); /* over the picture, renderer pixels */

#endif
