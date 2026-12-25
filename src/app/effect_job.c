/* SPDX-License-Identifier: MIT */
#include "effect_job.h"

#define MAX_THREADS 16

struct effect_job {
    ie_fx        *fx;
    Uint32        wake;
    int           pieces, count, taken;
    SDL_AtomicInt next, stop, failed, working;
    SDL_AtomicInt told;             /* an event is on its way */
    SDL_AtomicInt ready;            /* entries of done[] that are filled in */
    SDL_Mutex    *lock;
    int          *done;             /* finished pieces, in the order they finished */
    SDL_Thread   *thread[MAX_THREADS];
};

static void tell(effect_job *j) {
    if (!SDL_CompareAndSwapAtomicInt(&j->told, 0, 1)) return;
    SDL_Event e;
    SDL_zero(e);
    e.type = j->wake;
    SDL_PushEvent(&e);
}

static int SDLCALL work(void *user) {
    effect_job *j = (effect_job *)user;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    while (!SDL_GetAtomicInt(&j->stop)) {
        const int i = SDL_AddAtomicInt(&j->next, 1);
        if (i >= j->pieces) break;
        if (!ie_fx_piece(j->fx, i)) { SDL_SetAtomicInt(&j->failed, 1); break; }
        SDL_LockMutex(j->lock);
        j->done[SDL_GetAtomicInt(&j->ready)] = i;
        SDL_AddAtomicInt(&j->ready, 1);
        SDL_UnlockMutex(j->lock);
        tell(j);
    }
    SDL_AddAtomicInt(&j->working, -1);
    SDL_SetAtomicInt(&j->told, 0);                   /* the end is always told */
    tell(j);
    return 0;
}

effect_job *effect_job_start(ie_fx *s, Uint32 wake) {
    effect_job *j = (effect_job *)SDL_calloc(1, sizeof *j);
    if (!j) return NULL;
    j->fx = s;
    j->wake = wake;
    j->pieces = ie_fx_pieces(s);
    j->lock = SDL_CreateMutex();
    j->done = (int *)SDL_malloc((size_t)j->pieces * sizeof *j->done + 1);
    if (j->lock && j->done) {
        const int n = SDL_min(SDL_clamp(SDL_GetNumLogicalCPUCores() - 1, 1, MAX_THREADS), j->pieces);
        for (int i = 0; i < n; i++) {
            SDL_AddAtomicInt(&j->working, 1);
            if ((j->thread[j->count] = SDL_CreateThread(work, "filter", j))) j->count++;
            else SDL_AddAtomicInt(&j->working, -1);
        }
    }
    if (j->count) return j;
    effect_job_free(j);
    return NULL;
}

int effect_job_take(effect_job *j) {
    SDL_SetAtomicInt(&j->told, 0);
    return j->taken < SDL_GetAtomicInt(&j->ready) ? j->done[j->taken++] : -1;
}

bool effect_job_failed(effect_job *j) { return SDL_GetAtomicInt(&j->failed) != 0; }
void effect_job_stop(effect_job *j) { SDL_SetAtomicInt(&j->stop, 1); }
bool effect_job_ended(effect_job *j) { return SDL_GetAtomicInt(&j->working) == 0; }

void effect_job_wait(effect_job *j) {
    for (int i = 0; i < j->count; i++) SDL_WaitThread(j->thread[i], NULL);
    j->count = 0;
}

void effect_job_free(effect_job *j) {
    if (!j) return;
    effect_job_stop(j);
    effect_job_wait(j);
    SDL_DestroyMutex(j->lock);
    SDL_free(j->done);
    SDL_free(j);
}
