/* SPDX-License-Identifier: MIT */
#ifndef IE_ACTION_H
#define IE_ACTION_H

#include "ie_doc.h"
#include "ie_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Recorded actions: a list of edits that can be made again on another picture.
 *
 * Each step says which layer it is about as a number of places above or below
 * the layer that was worked on before it, so an action recorded on one picture
 * finds its way in another. Positions and sizes are in pixels. */
typedef struct ie_action ie_action;

#define IE_ACTION_MAX_STEPS 500
#define IE_ACTION_MAX_BYTES (1024 * 1024) /* of the text form */

void ie_action_free(ie_action *a); /* NULL is fine */
int ie_action_count(const ie_action *a);
/* What step i does, for a list on screen. */
const char *ie_action_title(const ie_action *a, int i);
void ie_action_remove(ie_action *a, int i);

/* ---- recording ----
 * Every edit of the document that is made while a recorder runs becomes a step,
 * and undo takes it out again. Only one recorder can watch a document. */
typedef struct ie_recorder ie_recorder;
ie_recorder *ie_record_start(ie_doc *d); /* NULL: it has a recorder, or no memory */
/* The steps so far, and whether step i is one that can be made again. Brush
 * strokes, text, shapes, pasting and what AI models make are not. */
int ie_record_count(const ie_recorder *r);
const char *ie_record_title(const ie_recorder *r, int i);
bool ie_record_can_replay(const ie_recorder *r, int i);
/* Frees the recorder and gives the steps that can be made again. *left_out
 * (may be NULL) tells how many others there were. NULL without memory. */
ie_action *ie_record_stop(ie_recorder *r, int *left_out);

/* ---- making the steps again ---- */
/* One step, as one undo step or a few. On failure err says why. */
bool ie_action_step(const ie_action *a, int i, ie_doc *d, char *err, size_t errlen);
/* All steps as a single undo step. On failure the document is as before. */
bool ie_action_play(const ie_action *a, ie_doc *d, char *err, size_t errlen);
/* For playing step by step: the number to give ie_action_group afterwards,
 * which makes all that was done since into one undo step, or takes it back. */
uint64_t ie_action_mark(const ie_doc *d);
void ie_action_group(ie_doc *d, uint64_t mark, const char *label);
void ie_action_revert(ie_doc *d, uint64_t mark);

/* ---- as text ----
 * An INI file that can be read and changed by hand, see docs/FILE_FORMATS.md. */
bool ie_action_write(const ie_action *a, ie_buf *out);
ie_action *ie_action_read(const char *text, size_t len, char *err, size_t errlen);

/* ---- names for the files of a batch ----
 * Where the result for the file `input` goes: in `folder`, or next to it when
 * that is NULL, with `ext` (like ".png") in place of its own, and number > 1
 * added as " (2)". False when it does not fit. */
bool ie_batch_name(const char *input, const char *folder, const char *ext, int number, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
