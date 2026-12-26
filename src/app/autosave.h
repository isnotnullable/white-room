/* SPDX-License-Identifier: MIT */
#ifndef APP_AUTOSAVE_H
#define APP_AUTOSAVE_H
#include <SDL3/SDL.h>
#include "ie/ie_doc.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Recovery copies of unsaved work, and saving to the document's own file from
 * time to time. See the autosave settings in settings.h. A second thread
 * encodes and writes while the user works on.
 *
 * A copy is <name>.ora or .iem, with <name>.json telling what it is a copy of
 * and <name>.lock, which the running program holds. A copy whose lock is free
 * was left behind by a program that did not end properly. */

/* With several documents open, each has a record of its own. Everything below
 * that is about "the document" means the one whose record is in use. Without
 * any records there is a single one. */
typedef struct autosave_doc autosave_doc;
autosave_doc *autosave_new(void);                  /* NULL without memory */
void autosave_use(autosave_doc *a);                /* NULL: the single one */
/* The document is closed: deletes its copy too. Then another one is in use. */
void autosave_free(autosave_doc *a);

/* `folder` for copies when the user chose none, ending with a separator. Looks
 * for copies that were left behind, and deletes those that are too old. */
void autosave_start(const char *folder);
/* Waits for writes in progress and frees all records. Copies of unsaved work are left alone; call
 * autosave_forget first when the user is done with the document. */
void autosave_end(void);

/* Call often. When it is time, and the document has changed, starts a copy.
 * path NULL: it has no file. `whole`: saving to that file would keep all of it.
 * `simplified`: that file holds more than the document. Returns a text for the
 * status bar, once, or NULL. */
const char *autosave_tick(ie_doc *d, const char *path, bool whole, bool simplified);
/* Is it time for a tick that may do something? */
bool autosave_due(void);
/* Make it time, and make that copy as fast as possible. */
void autosave_hurry(void);
bool autosave_busy(void);
/* Busy, or in a hurry but not started yet: pictures are done one at a time. */
bool autosave_wanted(void);

/* The document's work is safe elsewhere or not wanted: delete its copy. */
void autosave_forget(void);
/* Stop a copy that is being made. Before the user's own save, so that an older
 * state cannot be written over a newer one. */
void autosave_cancel(void);
/* The document now matches this file, which may be written from now on as long
 * as nobody else changes it. NULL: there is none. */
void autosave_file_is(const char *path);

/* ---- what was left behind ---- */
typedef struct autosave_found {
    char    name[256];             /* of the document, for showing */
    char    path[1024];            /* its own file, or "" */
    char    when[64], size[64];    /* for showing */
    bool    simplified;
} autosave_found;

int                   autosave_found_count(void);
const autosave_found *autosave_found_at(int i);           /* newest first */
ie_doc               *autosave_load(int i, char *err, size_t errlen);
/* The document that was loaded is in use, so its copy is now the copy of the
 * running document. Takes it off the list. */
void                  autosave_adopt(int i, const ie_doc *d);
bool                  autosave_delete(int i);

#ifdef __cplusplus
}
#endif
#endif
