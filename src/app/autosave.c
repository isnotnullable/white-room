/* SPDX-License-Identifier: MIT */
#include "autosave.h"

#include <stdlib.h>

#include "files.h"
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_platform.h"
#include "settings.h"
#include "yyjson/yyjson.h"

#define PREFIX    "whiteroom-" /* the folder may hold the user's own files too */
#define ID_LEN    (sizeof PREFIX - 1 + 16)
#define MAX_FOUND 64

typedef struct slot {  /* one copy: base + .ora, .iem, .json, .lock */
    char folder[1024]; /* ends with a separator */
    char base[1100];   /* "" = none */
    ie_lock *lock;
} slot;

typedef struct job {
    SDL_Thread *thread;
    SDL_AtomicInt done;
    SDL_Mutex *writing; /* held during each write */
    bool stop;          /* guarded by it: write nothing more */
    bool urgent;        /* somebody waits for it */
    ie_doc *shot;
    ie_doc_state state;
    char base[1100]; /* where a copy goes, "" = make none */
    char *path;      /* the document's file, or NULL */
    bool to_file;    /* write that instead of a copy, if possible */
    bool simplified;
    SDL_Time file_time; /* what the file must have for that, then what it got */
    bool wrote_file, wrote_copy, file_changed;
    char err[400];
    struct job *next; /* in the list of those that are gone */
} job;

typedef struct found {
    autosave_found pub;
    slot at;
    SDL_Time time;
    bool endless;
} found;

struct autosave_doc { /* what is known about one open document */
    slot now, old;    /* old: in a folder used before, until there is a new copy */
    job *job;
    Uint64 last; /* ms of the last look at the document */
    bool hurry, urgent;
    bool copied; /* `state` is in the copy */
    ie_doc_state state;
    bool file_ok; /* the file is as we know it */
    SDL_Time file_time;
    autosave_doc *next;
};

static struct {
    char usual[1024];
    autosave_doc *docs; /* all of them */
    job *gone;          /* stopped, but their threads have not ended yet */
    char said[500];
    char complaint[500]; /* the last one, so that it is made only once */
    found found[MAX_FOUND];
    int nfound;
} g;

static autosave_doc g_first;        /* for a program with a single document */
static autosave_doc *me = &g_first; /* the one that the functions are about */

/* ---- files of a copy ---- */

static const char *const DOC_EXT[] = { ".ora", ".iem" };

static void remove_file(const char *base, const char *ext) {
    char p[1200];
    SDL_snprintf(p, sizeof p, "%s%s", base, ext);
    SDL_RemovePath(p);
}

/* The lock goes last: until then nobody else touches the rest. */
static void slot_delete(slot *s) {
    if (s->base[0])
        for (int i = 0; i < 2; i++) remove_file(s->base, DOC_EXT[i]);
    if (s->base[0]) remove_file(s->base, ".json");
    ie_lock_drop(s->lock, true);
    SDL_zerop(s);
}

static void with_separator(char *path, size_t cap) {
    const size_t n = SDL_strlen(path);
#if defined(_WIN32)
    if (n && path[n - 1] == '\\') return;
#endif
    if (n && path[n - 1] != '/') SDL_strlcat(path, "/", cap);
}

static void chosen_folder(char *out, size_t cap) {
    const char *f = settings()->autosave_folder;
    SDL_strlcpy(out, f[0] ? f : g.usual, cap);
    with_separator(out, cap);
}

static bool slot_new(slot *s, const char *folder) {
    char lock[1200];
    SDL_zerop(s);
    if (!SDL_CreateDirectory(folder)) return false;
    SDL_strlcpy(s->folder, folder, sizeof s->folder);
    SDL_Time t = 0;
    SDL_GetCurrentTime(&t);
    SDL_snprintf(s->base, sizeof s->base, "%s" PREFIX "%08x%08x", folder, (unsigned)SDL_rand_bits(),
                 (unsigned)((Uint64)t >> 10));
    SDL_snprintf(lock, sizeof lock, "%s.lock", s->base);
    s->lock = ie_lock_take(lock);
    if (!s->lock) s->base[0] = 0;
    return s->lock != NULL;
}

static void complain(const char *fmt, const char *what) {
    char text[sizeof g.complaint];
    SDL_snprintf(text, sizeof text, fmt, what);
    if (!SDL_strcmp(text, g.complaint)) return;
    SDL_strlcpy(g.complaint, text, sizeof g.complaint);
    SDL_strlcpy(g.said, text, sizeof g.said);
}

/* A place for the copy, in the folder that is set now if that can be used. */
static bool slot_ready(void) {
    char want[1024];
    chosen_folder(want, sizeof want);
    if (me->now.base[0] && !SDL_strcmp(me->now.folder, want)) return true;
    slot fresh;
    if (!slot_new(&fresh, want)) {
        if (me->now.base[0]) {
            complain("The autosave folder cannot be used: %s", want);
            return true;
        }
        if (!slot_new(&fresh, g.usual)) {
            complain("Autosave does not work: %s", SDL_GetError());
            return false;
        }
        complain("The autosave folder cannot be used, so copies go to %s", g.usual);
    }
    if (me->now.base[0]) {
        slot_delete(&me->old);
        me->old = me->now;
    }
    me->now = fresh;
    return true;
}

/* ---- the second thread ---- */

static bool write_json(const job *j, char *err, size_t errlen) {
    char path[1200];
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    if (!d) return false;
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "app", "White Room");
    if (j->path) yyjson_mut_obj_add_str(d, o, "path", j->path);
    yyjson_mut_obj_add_bool(d, o, "simplified", j->simplified);
    yyjson_mut_obj_add_int(d, o, "width", ie_doc_width(j->shot));
    yyjson_mut_obj_add_int(d, o, "height", ie_doc_height(j->shot));
    size_t n = 0;
    char *text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &n);
    yyjson_mut_doc_free(d);
    SDL_snprintf(path, sizeof path, "%s.json", j->base);
    const bool ok = text && app_write_file(path, text, n, err, errlen);
    free(text);
    return ok;
}

static bool modify_time(const char *path, SDL_Time *t) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) return false;
    *t = info.modify_time;
    return true;
}

static bool save_file(job *j) {
    ie_buf out;
    bool whole = false, ok = false;
    SDL_Time t = 0;
    SDL_zero(out);
    if (ie_io_encode(j->shot, ie_io_kind_from_path(j->path), &out, &whole, j->err, sizeof j->err) && whole) {
        SDL_LockMutex(j->writing);
        if (!j->stop) {
            j->file_changed = !modify_time(j->path, &t) || t != j->file_time;
            ok = !j->file_changed && app_write_file(j->path, out.data, out.len, j->err, sizeof j->err);
            if (ok) {
                j->wrote_file = true;
                if (!modify_time(j->path, &j->file_time)) j->file_time = 0;
            }
        }
        SDL_UnlockMutex(j->writing);
    }
    ie_buf_free(&out);
    return ok;
}

static void save_copy(job *j) {
    const bool endless = ie_doc_mode(j->shot) == IE_CANVAS_INFINITE;
    char path[1200];
    ie_buf out;
    SDL_zero(out);
    if (ie_io_encode_copy(j->shot, &out, j->err, sizeof j->err)) {
        SDL_snprintf(path, sizeof path, "%s%s", j->base, DOC_EXT[endless]);
        SDL_LockMutex(j->writing);
        if (!j->stop && app_write_file(path, out.data, out.len, j->err, sizeof j->err)) {
            remove_file(j->base, DOC_EXT[!endless]);
            j->wrote_copy = write_json(j, j->err, sizeof j->err);
        }
        SDL_UnlockMutex(j->writing);
    }
    ie_buf_free(&out);
}

static int SDLCALL work(void *user) {
    job *j = (job *)user;
    /* A phone that is putting the app away hardly lets quiet threads run. */
    SDL_SetCurrentThreadPriority(j->urgent ? SDL_THREAD_PRIORITY_HIGH : SDL_THREAD_PRIORITY_LOW);
    if (!(j->to_file && save_file(j)) && j->base[0]) {
        SDL_LockMutex(j->writing);
        const bool stop = j->stop;
        SDL_UnlockMutex(j->writing);
        if (!stop) save_copy(j);
    }
    SDL_SetAtomicInt(&j->done, 1);
    return 0;
}

static void job_free(job *j) {
    if (j->thread) SDL_WaitThread(j->thread, NULL);
    ie_doc_free(j->shot);
    SDL_DestroyMutex(j->writing);
    SDL_free(j->path);
    SDL_free(j);
}

/* ---- the document in use ---- */

/* Stopped: its thread may go on for a moment, but nobody waits for it. */
static void let_go(autosave_doc *a) {
    if (!a->job) return;
    a->job->next = g.gone;
    g.gone = a->job;
    a->job = NULL;
}

static void clear_gone(bool wait) {
    for (job **at = &g.gone; *at;) {
        job *j = *at;
        if (!wait && !SDL_GetAtomicInt(&j->done)) {
            at = &j->next;
            continue;
        }
        *at = j->next;
        job_free(j);
    }
}

/* Pictures are encoded one at a time, however many are open. */
static bool others_busy(void) {
    if (me != &g_first && g_first.job) return true;
    for (const autosave_doc *a = g.docs; a; a = a->next)
        if (a != me && a->job) return true;
    return false;
}

autosave_doc *autosave_new(void) {
    autosave_doc *a = (autosave_doc *)SDL_calloc(1, sizeof *a);
    if (!a) return NULL;
    a->last = SDL_GetTicks();
    a->next = g.docs;
    g.docs = a;
    return a;
}

void autosave_use(autosave_doc *a) { me = a ? a : &g_first; }

void autosave_free(autosave_doc *a) {
    if (!a) return;
    autosave_doc *was = me == a ? &g_first : me;
    me = a;
    autosave_forget();
    let_go(a);
    me = was;
    for (autosave_doc **at = &g.docs; *at; at = &(*at)->next)
        if (*at == a) {
            *at = a->next;
            break;
        }
    SDL_free(a);
}

bool autosave_busy(void) { return me->job != NULL; }
bool autosave_wanted(void) { return me->job || me->hurry; }

void autosave_hurry(void) {
    if (me->job && !me->job->urgent) { /* slow, and older than what is wanted now */
        autosave_cancel();
        let_go(me);
    }
    me->hurry = me->urgent = true;
}

bool autosave_due(void) {
    return me->job ? SDL_GetAtomicInt(&me->job->done) != 0
                   : (settings()->autosave || settings()->autosave_file) &&
                         (me->hurry || SDL_GetTicks() - me->last >= (Uint64)settings()->autosave_minutes * 60000);
}

static void job_ended(ie_doc *d) {
    job *j = me->job;
    me->job = NULL;
    SDL_WaitThread(j->thread, NULL);
    j->thread = NULL;
    if (!j->stop) {
        if (j->wrote_file) {
            me->file_time = j->file_time;
            ie_doc_mark_saved_as(d, &j->state);
            slot_delete(&me->now);
            slot_delete(&me->old);
            me->copied = false;
            g.complaint[0] = 0;
            SDL_snprintf(g.said, sizeof g.said, "Autosaved %s", app_basename(j->path));
        } else if (j->wrote_copy) {
            slot_delete(&me->old);
            me->copied = true;
            me->state = j->state;
            if (!j->file_changed && !j->err[0]) g.complaint[0] = 0;
        }
        if (j->file_changed) {
            me->file_ok = false;
            complain("%s was changed by another program. Autosave leaves it alone until you save.",
                     app_basename(j->path));
        } else if (j->err[0])
            complain("Autosave: %s", j->err);
    }
    job_free(j);
}

const char *autosave_tick(ie_doc *d, const char *path, bool whole, bool simplified) {
    if (me->job && SDL_GetAtomicInt(&me->job->done)) job_ended(d);
    clear_gone(false);
    if (!me->job && autosave_due() && !ie_doc_in_stroke(d) && !others_busy()) {
        const app_settings *set = settings();
        const bool urgent = me->urgent;
        me->hurry = me->urgent = false;
        me->last = SDL_GetTicks();
        const ie_doc_state state = ie_doc_state_now(d);
        const bool to_file = set->autosave_file && path && whole && me->file_ok && !ie_doc_lifted(d);
        if (!ie_doc_modified(d)) { /* undone back to what the file holds */
            if (set->autosave) autosave_forget();
        } else if (to_file || (set->autosave && !(me->copied && ie_doc_state_is(d, &me->state)))) {
            job *j = (job *)SDL_calloc(1, sizeof *j);
            if (j) {
                if (set->autosave && slot_ready()) SDL_strlcpy(j->base, me->now.base, sizeof j->base);
                j->writing = SDL_CreateMutex();
                j->path = path ? SDL_strdup(path) : NULL;
                j->to_file = to_file;
                j->urgent = urgent;
                j->simplified = simplified;
                j->file_time = me->file_time;
                j->state = state;
                if ((j->base[0] || to_file) && j->writing && (j->path || !path)) j->shot = ie_doc_snapshot(d);
                if (j->shot) j->thread = SDL_CreateThread(work, "autosave", j);
                if (j->thread)
                    me->job = j;
                else {
                    if (j->base[0] || to_file) complain("Autosave: %s", "out of memory.");
                    job_free(j);
                }
            }
        }
    }
    if (!g.said[0]) return NULL;
    static char out[sizeof g.said];
    SDL_strlcpy(out, g.said, sizeof out);
    g.said[0] = 0;
    return out;
}

void autosave_cancel(void) {
    if (!me->job) return;
    SDL_LockMutex(me->job->writing); /* waits for a write, not for the encoding */
    if (!me->job->stop && me->job->wrote_file) me->file_time = me->job->file_time;
    me->job->stop = true;
    SDL_UnlockMutex(me->job->writing);
    me->hurry = true; /* what it was making is still missing */
}

void autosave_forget(void) {
    autosave_cancel();
    slot_delete(&me->now);
    slot_delete(&me->old);
    me->copied = me->hurry = me->urgent = false;
    me->last = SDL_GetTicks();
}

void autosave_file_is(const char *path) { me->file_ok = path && modify_time(path, &me->file_time); }

/* ---- what was left behind ---- */

static void in_words(found *f, Uint64 bytes, long long w, long long h) {
    SDL_DateTime t, now;
    SDL_Time clock = 0;
    SDL_zero(t);
    SDL_zero(now);
    SDL_TimeToDateTime(f->time, &t, true);
    if (SDL_GetCurrentTime(&clock)) SDL_TimeToDateTime(clock, &now, true);
    if (t.year == now.year && t.month == now.month && t.day == now.day)
        SDL_snprintf(f->pub.when, sizeof f->pub.when, "today, %02d:%02d", t.hour, t.minute);
    else
        SDL_snprintf(f->pub.when, sizeof f->pub.when, "%04d-%02d-%02d, %02d:%02d", t.year, t.month, t.day, t.hour,
                     t.minute);
    char mb[32];
    if (bytes < 1048576)
        SDL_snprintf(mb, sizeof mb, "%d KB", (int)(bytes / 1024) + 1);
    else
        SDL_snprintf(mb, sizeof mb, "%.1f MB", (double)bytes / 1048576.0);
    if (f->endless)
        SDL_snprintf(f->pub.size, sizeof f->pub.size, "infinite, %s", mb);
    else if (w > 0 && h > 0)
        SDL_snprintf(f->pub.size, sizeof f->pub.size, "%lld x %lld, %s", w, h, mb);
    else
        SDL_strlcpy(f->pub.size, mb, sizeof f->pub.size);
}

static bool is_ours(const char *name) {
    if (SDL_strncmp(name, PREFIX, sizeof PREFIX - 1) != 0 || SDL_strlen(name) <= ID_LEN || name[ID_LEN] != '.')
        return false;
    for (size_t i = sizeof PREFIX - 1; i < ID_LEN; i++)
        if (!SDL_isxdigit((unsigned char)name[i])) return false;
    return true;
}

/* The lock of this copy is ours. False: nothing to offer, the rest is removed. */
static bool read_found(found *f) {
    char path[1200];
    SDL_PathInfo info;
    SDL_zero(info);
    for (int i = 0; i < 2 && info.type != SDL_PATHTYPE_FILE; i++) {
        SDL_snprintf(path, sizeof path, "%s%s", f->at.base, DOC_EXT[i]);
        f->endless = i == 1;
        if (!SDL_GetPathInfo(path, &info)) SDL_zero(info);
    }
    if (info.type != SDL_PATHTYPE_FILE) return false;
    f->time = info.modify_time;
    SDL_snprintf(path, sizeof path, "%s.json", f->at.base);
    size_t n = 0;
    char *text = (char *)SDL_LoadFile(path, &n);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL; /* without it the name is lost, but not the work */
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *own = yyjson_get_str(yyjson_obj_get(o, "path"));
    if (own) SDL_strlcpy(f->pub.path, own, sizeof f->pub.path);
    SDL_strlcpy(f->pub.name, own ? app_basename(own) : "Untitled", sizeof f->pub.name);
    f->pub.simplified = yyjson_get_bool(yyjson_obj_get(o, "simplified"));
    in_words(f, info.size, yyjson_get_sint(yyjson_obj_get(o, "width")), yyjson_get_sint(yyjson_obj_get(o, "height")));
    yyjson_doc_free(d);
    SDL_free(text);
    SDL_Time now = 0;
    const int days = settings()->autosave_keep_days;
    return !days || !SDL_GetCurrentTime(&now) || now - f->time < (SDL_Time)days * 86400 * SDL_NS_PER_SECOND;
}

static void look_in(const char *folder) {
    int n = 0;
    char **names = SDL_GlobDirectory(folder, PREFIX "*", 0, &n);
    for (int i = 0; names && i < n; i++) {
        if (!is_ours(names[i]) || g.nfound == MAX_FOUND) continue;
        char path[1300];
        found f;
        SDL_zero(f);
        SDL_strlcpy(f.at.folder, folder, sizeof f.at.folder);
        SDL_snprintf(f.at.base, sizeof f.at.base, "%s%.*s", folder, (int)ID_LEN, names[i]);
        bool seen = false;
        for (int k = 0; k < g.nfound; k++) seen = seen || !SDL_strcmp(g.found[k].at.base, f.at.base);
        SDL_snprintf(path, sizeof path, "%s.lock", f.at.base);
        if (seen || !(f.at.lock = ie_lock_take(path))) continue;
        /* Half of a write that never ended. */
        const size_t len = SDL_strlen(names[i]);
        if (len > 4 && !SDL_strcmp(names[i] + len - 4, ".tmp")) {
            SDL_snprintf(path, sizeof path, "%s%s", folder, names[i]);
            SDL_RemovePath(path);
        }
        if (!read_found(&f)) {
            slot_delete(&f.at);
            continue;
        }
        int at = g.nfound++;
        for (; at > 0 && g.found[at - 1].time < f.time; at--) g.found[at] = g.found[at - 1];
        g.found[at] = f;
    }
    SDL_free(names);
}

void autosave_start(const char *folder) {
    char chosen[1024];
    SDL_snprintf(g.usual, sizeof g.usual, "%srecovery/", folder);
    me->last = SDL_GetTicks();
    look_in(g.usual);
    chosen_folder(chosen, sizeof chosen);
    if (SDL_strcmp(chosen, g.usual) != 0) look_in(chosen);
}

void autosave_end(void) {
    for (autosave_doc *a = &g_first, *next = g.docs; a; a = next, next = a ? a->next : NULL) {
        me = a;
        autosave_cancel();
        let_go(a);
        ie_lock_drop(a->now.lock, false); /* there only when the document was not dealt with */
        ie_lock_drop(a->old.lock, false);
        if (a != &g_first) SDL_free(a);
    }
    clear_gone(true);
    for (int i = 0; i < g.nfound; i++) ie_lock_drop(g.found[i].at.lock, false);
    SDL_zero(g);
    SDL_zero(g_first);
    me = &g_first;
}

int autosave_found_count(void) { return g.nfound; }
const autosave_found *autosave_found_at(int i) { return &g.found[i].pub; }

ie_doc *autosave_load(int i, char *err, size_t errlen) {
    char path[1200];
    SDL_snprintf(path, sizeof path, "%s%s", g.found[i].at.base, DOC_EXT[g.found[i].endless]);
    return app_load(path, NULL, err, errlen);
}

static void take_off(int i) {
    g.nfound--;
    SDL_memmove(&g.found[i], &g.found[i + 1], (size_t)(g.nfound - i) * sizeof g.found[0]);
}

void autosave_adopt(int i, const ie_doc *d) {
    autosave_forget();
    me->now = g.found[i].at;
    me->state = ie_doc_state_now(d);
    me->copied = true;
    me->file_ok = false; /* the user has not agreed to replace that file */
    take_off(i);
}

bool autosave_delete(int i) {
    char path[1200];
    SDL_snprintf(path, sizeof path, "%s%s", g.found[i].at.base, DOC_EXT[g.found[i].endless]);
    if (!SDL_RemovePath(path)) return false;
    slot_delete(&g.found[i].at);
    take_off(i);
    return true;
}
