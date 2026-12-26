/* SPDX-License-Identifier: MIT */
#ifndef APP_BATCH_JOB_H
#define APP_BATCH_JOB_H
#include <SDL3/SDL.h>
#include "ie/ie_action.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Runs an action over many files on a thread of its own, one file after the
 * other, so that the window stays in use. */
typedef struct batch_job batch_job;

typedef struct batch_desc {
    const char *const *files; /* copied */
    int count;
    const char *action; /* the action as text, or NULL to only convert */
    const char *folder; /* for the results; NULL or "": a folder next to each original */
    const char *ext;    /* like ".png"; NULL = the same as the original where White Room can write it */
    int longest;        /* shrink pictures whose longer side is over this; 0 = leave them */
    bool skip;          /* leave out what has a result already, instead of numbering */
    /* Write each result over its original, in the original's format. The only
     * way in which a batch changes an existing file. */
    bool overwrite;
    Uint32 wake; /* event type to push when something happened */
} batch_desc;

#define BATCH_SUBFOLDER "White Room batch"

batch_job *batch_job_start(const batch_desc *d, char *err, size_t errlen);
/* How many files are dealt with, and the counts of what happened to them. */
typedef struct batch_state {
    int done, total, written, skipped, failed;
    bool running;
} batch_state;
batch_state batch_job_state(batch_job *j);
/* One line for each file that was not written. Returns how much was copied. */
size_t batch_job_report(batch_job *j, char *out, size_t cap);
void batch_job_cancel(batch_job *j); /* the file in hand is finished or left alone */
void batch_job_free(batch_job *j);   /* cancels and waits; NULL is fine */

#ifdef __cplusplus
}
#endif
#endif
