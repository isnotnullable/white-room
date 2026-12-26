/* SPDX-License-Identifier: MIT */
#ifndef APP_AI_JOBS_H
#define APP_AI_JOBS_H
#include <SDL3/SDL.h>
#include "ie/ie_image.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Work that runs beside the editor: model jobs in their own process, and
 * downloads. Each has a thread that waits for it. `wake` is an event type to
 * push whenever something changed. */

typedef enum ai_state {
    AI_STARTING, /* loading, or no answer yet */
    AI_ASKING,   /* the plan is known; waits for ai_job_accept */
    AI_RUNNING,
    AI_DONE,
    AI_FAILED
} ai_state;

typedef struct ai_plan {
    int calls, x, y, w, h;
    bool cost_known;
    double cost;
    char currency[8];
} ai_plan;

typedef struct ai_output {
    char name[64];
    int x, y;
    ie_image image;
} ai_output;

enum { AI_MAX_OUTPUTS = 8 };
typedef struct ai_job ai_job;

/* Both take over rgba and mask (SDL_malloc'd; mask may be NULL). `json` is
 * the JOB message of src/infer/host.c. */
ai_job *ai_job_run(const char *json, uint8_t *rgba, size_t rgba_len, uint8_t *mask, size_t mask_len, Uint32 wake);
/* A job whose model stays loaded: `json` asks for "keep". After AI_DONE,
 * ai_job_again sends the next request about the same picture. It goes ahead
 * without asking. */
ai_job *ai_job_keep(const char *json, uint8_t *rgba, size_t rgba_len, Uint32 wake);
bool ai_job_again(ai_job *j, const char *json);
ai_job *ai_job_list(const char *json, Uint32 wake); /* DONE: ai_job_text has the models */
/* Saves to `path` only when the content has this SHA-256 (hex). */
ai_job *ai_job_download(const char *url, const char *path, const char *sha256, uint64_t bytes, Uint32 wake);

/* The same for a ZIP archive, of which it saves the files `names` (count of
 * them) in `folder` as `as`, replacing what is there. */
enum { AI_MAX_PARTS = 4 };
ai_job *ai_job_install(const char *url, const char *folder, const char *const *names, const char *const *as, int count,
                       const char *sha256, uint64_t bytes, Uint32 wake);

ai_state ai_job_state(ai_job *j);
float ai_job_progress(ai_job *j);
/* These are fixed once the state that goes with them is reached. */
const ai_plan *ai_job_plan(const ai_job *j);
void ai_job_accept(ai_job *j);
void ai_job_stop(ai_job *j); /* it ends as AI_FAILED, a moment later */
int ai_job_outputs(const ai_job *j, const ai_output **out);
const char *ai_job_text(const ai_job *j); /* the models, or the error */
/* Ends the work if it still runs, then frees everything. */
void ai_job_free(ai_job *j);

void ai_sha256(const void *data, size_t n, char hex[65]);

#ifdef __cplusplus
}
#endif
#endif
