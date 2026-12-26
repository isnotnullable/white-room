/* SPDX-License-Identifier: MIT */
#include "batch_job.h"
#include "files.h"

#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_platform.h"

struct batch_job {
    char **files;
    int count;
    ie_action *action;
    char *folder, ext[8];
    int longest;
    bool skip, overwrite;
    Uint32 wake;
    SDL_Thread *thread;
    SDL_AtomicInt stop;
    SDL_Mutex *lock; /* for all below */
    batch_state state;
    char report[16384];
    size_t reported;
};

typedef enum outcome { WRITTEN, SKIPPED, FAILED, STOPPED } outcome;

static outcome one(batch_job *j, const char *path, char *why, size_t cap) {
    ie_file_kind kind = ie_io_kind_from_path(path);
    char ext[8] = "";
    const char *dot = SDL_strrchr(app_basename(path), '.');
    if (dot) SDL_strlcpy(ext, dot, sizeof ext);
    /* PDF files can be written and not read, so never back over an original. */
    const bool writable = kind != IE_FILE_UNKNOWN && kind != IE_FILE_PDF && kind != IE_FILE_IEM;
    if (j->overwrite) {
        if (!writable) {
            SDL_snprintf(why, cap, "White Room cannot write this format, so it was not overwritten.");
            return FAILED;
        }
    } else if (j->ext[0]) {
        SDL_strlcpy(ext, j->ext, sizeof ext);
        kind = ie_io_kind_from_path(ext);
    } else if (!writable) {
        SDL_strlcpy(ext, ".png", sizeof ext);
        kind = IE_FILE_PNG;
    }

    char out[4096];
    if (!j->overwrite) {
        /* Where it goes, before the work: a result that is there may be skipped. */
        char folder[4096] = "";
        if (j->folder)
            SDL_strlcpy(folder, j->folder, sizeof folder);
        else
            SDL_snprintf(folder, sizeof folder, "%.*s%s", (int)(app_basename(path) - path), path, BATCH_SUBFOLDER);
        if (!SDL_CreateDirectory(folder)) {
            SDL_snprintf(why, cap, "The folder for the results could not be made: %s", SDL_GetError());
            return FAILED;
        }
        int number = 1;
        for (;; number++) {
            if (number > 9999 || !ie_batch_name(path, folder, ext, number, out, sizeof out)) {
                SDL_snprintf(why, cap, "No free name for the result.");
                return FAILED;
            }
            if (!app_file_exists(out)) break;
            if (j->skip) {
                SDL_snprintf(why, cap, "Skipped: there is a result already.");
                return SKIPPED;
            }
        }
    } else
        SDL_strlcpy(out, path, sizeof out);

    bool simplified = false;
    ie_doc *d = app_load(path, &simplified, why, cap);
    if (!d) return FAILED;
    outcome result = FAILED;
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE)
        SDL_snprintf(why, cap, "Infinite canvases cannot be processed in a batch.");
    else if (j->overwrite && simplified)
        SDL_snprintf(why, cap, "It holds more than White Room keeps, so it was not overwritten.");
    else {
        bool ok = true;
        for (int i = 0; ok && i < ie_action_count(j->action); i++) {
            if (SDL_GetAtomicInt(&j->stop)) {
                ie_doc_free(d);
                return STOPPED;
            }
            ok = ie_action_step(j->action, i, d, why, cap);
        }
        const int w = ie_doc_width(d), h = ie_doc_height(d), side = w > h ? w : h;
        if (ok && j->longest > 0 && side > j->longest) {
            const int nw = (int)(((Sint64)w * j->longest + side / 2) / side),
                      nh = (int)(((Sint64)h * j->longest + side / 2) / side);
            ok = ie_doc_scale_image(d, nw > 0 ? nw : 1, nh > 0 ? nh : 1, IE_FILTER_SMOOTH);
            if (!ok) SDL_snprintf(why, cap, "It could not be made smaller: out of memory.");
        }
        bool complete = false;
        if (ok && app_save(d, out, kind, &complete, why, cap)) result = WRITTEN;
    }
    ie_doc_free(d);
    return result;
}

static void tell(batch_job *j) {
    SDL_Event e;
    SDL_zero(e);
    e.type = j->wake;
    SDL_PushEvent(&e);
}

static int SDLCALL work(void *user) {
    batch_job *j = (batch_job *)user;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    /* One processor for the batch: the rest stay with the window. */
    ie_parallel_alone();
    for (int i = 0; i < j->count && !SDL_GetAtomicInt(&j->stop); i++) {
        char why[400] = "";
        const outcome o = one(j, j->files[i], why, sizeof why);
        if (o == STOPPED) break;
        SDL_LockMutex(j->lock);
        j->state.done++;
        j->state.written += o == WRITTEN;
        j->state.skipped += o == SKIPPED;
        j->state.failed += o == FAILED;
        if (o != WRITTEN && j->reported < sizeof j->report - 1) {
            SDL_snprintf(j->report + j->reported, sizeof j->report - j->reported, "%s: %s\n", app_basename(j->files[i]),
                         why);
            j->reported += SDL_strlen(j->report + j->reported);
        }
        SDL_UnlockMutex(j->lock);
        tell(j);
    }
    SDL_LockMutex(j->lock);
    j->state.running = false;
    SDL_UnlockMutex(j->lock);
    tell(j);
    return 0;
}

batch_job *batch_job_start(const batch_desc *d, char *err, size_t errlen) {
    batch_job *j = (batch_job *)SDL_calloc(1, sizeof *j);
    bool ok = j && d->count > 0;
    SDL_snprintf(err, errlen, "Out of memory.");
    if (ok) {
        j->files = (char **)SDL_calloc((size_t)d->count, sizeof *j->files);
        ok = j->files != NULL;
    }
    for (int i = 0; ok && i < d->count; i++, j->count++) ok = (j->files[i] = SDL_strdup(d->files[i])) != NULL;
    if (ok && d->action) {
        j->action = ie_action_read(d->action, SDL_strlen(d->action), err, errlen);
        ok = j->action != NULL;
    }
    if (ok && d->folder && d->folder[0]) ok = (j->folder = SDL_strdup(d->folder)) != NULL;
    if (ok) {
        SDL_strlcpy(j->ext, d->ext ? d->ext : "", sizeof j->ext);
        j->longest = d->longest;
        j->skip = d->skip;
        j->overwrite = d->overwrite;
        j->wake = d->wake;
        j->state.total = d->count;
        j->state.running = true;
        j->lock = SDL_CreateMutex();
        ok = j->lock && (j->thread = SDL_CreateThread(work, "batch", j)) != NULL;
        if (!ok) SDL_snprintf(err, errlen, "The batch could not be started: %s", SDL_GetError());
    }
    if (ok) return j;
    batch_job_free(j);
    return NULL;
}

batch_state batch_job_state(batch_job *j) {
    SDL_LockMutex(j->lock);
    const batch_state s = j->state;
    SDL_UnlockMutex(j->lock);
    return s;
}

size_t batch_job_report(batch_job *j, char *out, size_t cap) {
    SDL_LockMutex(j->lock);
    SDL_strlcpy(out, j->report, cap);
    SDL_UnlockMutex(j->lock);
    return SDL_strlen(out);
}

void batch_job_cancel(batch_job *j) { SDL_SetAtomicInt(&j->stop, 1); }

void batch_job_free(batch_job *j) {
    if (!j) return;
    batch_job_cancel(j);
    SDL_WaitThread(j->thread, NULL);
    SDL_DestroyMutex(j->lock);
    ie_action_free(j->action);
    for (int i = 0; j->files && i < j->count; i++) SDL_free(j->files[i]);
    SDL_free(j->files);
    SDL_free(j->folder);
    SDL_free(j);
}
