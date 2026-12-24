/* SPDX-License-Identifier: MIT */
#ifndef APP_BAKE_JOB_H
#define APP_BAKE_JOB_H
#include "ie/ie_bake.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Runs a bake on all processor cores but one, away from the window. The
 * meshes in the description must stay alive until the job is freed. */
typedef struct bake_job bake_job;
bake_job      *bake_job_start(const ie_bake_desc *d);
float          bake_job_progress(const bake_job *j);      /* 1 = all rows done */
/* Call when progress is 1. Valid until free. */
const uint8_t *bake_job_result(bake_job *j);
void           bake_job_free(bake_job *j);                /* also cancels */

#ifdef __cplusplus
}
#endif
#endif
