/* SPDX-License-Identifier: MIT */
#ifndef APP_EFFECT_JOB_H
#define APP_EFFECT_JOB_H
#include <SDL3/SDL.h>
#include "ie/ie_effects.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Threads that work on the pieces of a filter session. */
typedef struct effect_job effect_job;

/* Starts on the session's pieces. They push an event of type `wake` when there
 * is something to show. NULL when no thread could be started. */
effect_job *effect_job_start(ie_fx *s, Uint32 wake);
/* The next finished piece, or -1. */
int         effect_job_take(effect_job *j);
bool        effect_job_failed(effect_job *j);        /* out of memory */
void        effect_job_stop(effect_job *j);          /* does not wait */
bool        effect_job_ended(effect_job *j);         /* no thread is at work any more */
void        effect_job_wait(effect_job *j);
void        effect_job_free(effect_job *j);          /* stops, waits and frees; NULL is fine */

#ifdef __cplusplus
}
#endif
#endif
