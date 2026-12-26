/* SPDX-License-Identifier: MIT */
#include "bake_job.h"
#include <SDL3/SDL.h>

#define ROWS        8
#define MAX_THREADS 32

struct bake_job {
    ie_bake *bake;
    int height, count;
    SDL_AtomicInt next, done, stop;
    SDL_Thread *thread[MAX_THREADS];
};

static int SDLCALL work(void *user) {
    bake_job *j = (bake_job *)user;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    while (!SDL_GetAtomicInt(&j->stop)) {
        const int y = SDL_AddAtomicInt(&j->next, ROWS);
        if (y >= j->height) break;
        const int end = SDL_min(y + ROWS, j->height);
        ie_bake_rows(j->bake, y, end);
        SDL_AddAtomicInt(&j->done, end - y);
    }
    return 0;
}

bake_job *bake_job_start(const ie_bake_desc *d) {
    bake_job *j = (bake_job *)SDL_calloc(1, sizeof *j);
    if (!j) return NULL;
    j->bake = ie_bake_new(d);
    j->height = d->height;
    if (!j->bake) {
        SDL_free(j);
        return NULL;
    }
    const int n = SDL_clamp(SDL_GetNumLogicalCPUCores() - 1, 1, MAX_THREADS);
    for (int i = 0; i < n; i++)
        if ((j->thread[j->count] = SDL_CreateThread(work, "bake", j))) j->count++;
    if (!j->count) {
        bake_job_free(j);
        return NULL;
    }
    return j;
}

float bake_job_progress(const bake_job *j) {
    return (float)SDL_GetAtomicInt((SDL_AtomicInt *)(uintptr_t)&j->done) / (float)j->height;
}

static void join(bake_job *j) {
    for (int i = 0; i < j->count; i++) SDL_WaitThread(j->thread[i], NULL);
    j->count = 0;
}

const uint8_t *bake_job_result(bake_job *j) {
    join(j);
    return ie_bake_finish(j->bake);
}

void bake_job_free(bake_job *j) {
    if (!j) return;
    SDL_SetAtomicInt(&j->stop, 1);
    join(j);
    ie_bake_free(j->bake);
    SDL_free(j);
}
