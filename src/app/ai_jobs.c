/* SPDX-License-Identifier: MIT */
#if defined(IE_MOBILE) && !defined(__APPLE__)
#  define _GNU_SOURCE
#endif
/* Sources: FIPS 180-4 (SHA-256), SDL3 process documentation. */
#include "ai_jobs.h"

#if defined(IE_MOBILE)
#  include <errno.h>
#  include <fcntl.h>
#  include <signal.h>
#  include <unistd.h>
#endif
#include <stdlib.h>
#include <string.h>

#include "ie/ie_http.h"
#include "ie/ie_io.h"
#include "ie/ie_platform.h"
#include "ie/ie_run.h"
#include "yyjson/yyjson.h"

struct ai_job {
    SDL_Thread *thread;
    SDL_Mutex *lock; /* guards state and progress */
    SDL_AtomicInt stop, accepted;
    Uint32 wake;
    ai_state state;
    float progress;
    /* Written by the thread before it changes the state, read after. */
    ai_plan plan;
    ai_output out[AI_MAX_OUTPUTS];
    int out_count;
    char *text;
    /* What to do. */
    char *json, *url, *path, *sha;
    char *name[AI_MAX_PARTS], *as[AI_MAX_PARTS]; /* to take out of an archive */
    int parts;
    uint8_t *rgba, *mask;
    size_t rgba_len, mask_len;
    uint64_t bytes;
    bool list, keep;
    SDL_Semaphore *more; /* a kept job waits here for its next request */
};

/* ---- state ---- */

static void wake_up(ai_job *j) {
    SDL_Event e;
    SDL_zero(e);
    e.type = j->wake;
    SDL_PushEvent(&e);
}

static void set_state(ai_job *j, ai_state s) {
    SDL_LockMutex(j->lock);
    j->state = s;
    SDL_UnlockMutex(j->lock);
    wake_up(j);
}

static void set_progress(ai_job *j, float p) {
    SDL_LockMutex(j->lock);
    const bool worth = p - j->progress >= 0.005f || p < j->progress;
    if (worth) j->progress = p;
    SDL_UnlockMutex(j->lock);
    if (worth) wake_up(j);
}

static void fail(ai_job *j, const char *text) {
    SDL_free(j->text);
    j->text = SDL_strdup(text);
    set_state(j, AI_FAILED);
}

ai_state ai_job_state(ai_job *j) {
    SDL_LockMutex(j->lock);
    const ai_state s = j->state;
    SDL_UnlockMutex(j->lock);
    return s;
}
float ai_job_progress(ai_job *j) {
    SDL_LockMutex(j->lock);
    const float p = j->progress;
    SDL_UnlockMutex(j->lock);
    return p;
}
const ai_plan *ai_job_plan(const ai_job *j) { return &j->plan; }
void ai_job_stop(ai_job *j) { SDL_SetAtomicInt(&j->stop, 1); }
void ai_job_accept(ai_job *j) { SDL_SetAtomicInt(&j->accepted, 1); }
int ai_job_outputs(const ai_job *j, const ai_output **out) {
    *out = j->out;
    return j->out_count;
}
const char *ai_job_text(const ai_job *j) { return j->text ? j->text : ""; }

/* ---- talking to the host process ---- */

/* The pipes do not block, so that stopping a job never waits for a model. */
static bool pipe_write(ai_job *j, SDL_IOStream *io, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    while (n > 0) {
        if (SDL_GetAtomicInt(&j->stop)) return false;
        const size_t k = SDL_WriteIO(io, p, SDL_min(n, (size_t)1 << 16));
        p += k;
        n -= k;
        if (k == 0) {
            if (SDL_GetIOStatus(io) != SDL_IO_STATUS_NOT_READY) return false;
            SDL_Delay(2);
        }
    }
    return true;
}

static bool pipe_read(ai_job *j, SDL_IOStream *io, void *data, size_t n) {
    uint8_t *p = (uint8_t *)data;
    Uint32 wait = 1;
    while (n > 0) {
        if (SDL_GetAtomicInt(&j->stop)) return false;
        const size_t k = SDL_ReadIO(io, p, n);
        p += k;
        n -= k;
        if (k > 0) {
            wait = 1;
            continue;
        }
        if (SDL_GetIOStatus(io) != SDL_IO_STATUS_NOT_READY) return false;
        SDL_Delay(wait);
        if (wait < 32) wait *= 2;
    }
    return true;
}

static bool send_msg(ai_job *j, SDL_IOStream *io, const char *tag, const void *data, uint64_t len) {
    uint8_t head[12];
    memcpy(head, tag, 4);
    for (int i = 0; i < 8; i++) head[4 + i] = (uint8_t)(len >> (8 * i));
    return pipe_write(j, io, head, 12) && pipe_write(j, io, data, (size_t)len);
}

static uint8_t *read_msg(ai_job *j, SDL_IOStream *io, char tag[5], size_t *len) {
    uint8_t head[12];
    uint64_t n = 0;
    if (!pipe_read(j, io, head, 12)) return NULL;
    memcpy(tag, head, 4);
    tag[4] = 0;
    for (int i = 0; i < 8; i++) n |= (uint64_t)head[4 + i] << (8 * i);
    if (n > (uint64_t)4 << 30) return NULL;
    uint8_t *data = (uint8_t *)malloc((size_t)n + 1);
    if (!data) return NULL;
    data[n] = 0;
    *len = (size_t)n;
    if (pipe_read(j, io, data, (size_t)n)) return data;
    free(data);
    return NULL;
}

static int num(yyjson_val *o, const char *key) { return yyjson_get_int(yyjson_obj_get(o, key)); }

/* Returns false when the conversation is over. */
static bool on_message(ai_job *j, SDL_IOStream *to, const char *tag, uint8_t **data, size_t len) {
    if (!SDL_strcmp(tag, "PLAN") || !SDL_strcmp(tag, "OUT ")) {
        yyjson_doc *d = yyjson_read((const char *)*data, len, 0);
        yyjson_val *o = yyjson_doc_get_root(d);
        if (tag[0] == 'P') {
            ai_plan *p = &j->plan;
            p->calls = num(o, "calls");
            p->x = num(o, "x");
            p->y = num(o, "y");
            p->w = num(o, "w");
            p->h = num(o, "h");
            p->cost_known = yyjson_get_bool(yyjson_obj_get(o, "cost_known"));
            p->cost = yyjson_get_num(yyjson_obj_get(o, "cost"));
            const char *c = yyjson_get_str(yyjson_obj_get(o, "currency"));
            SDL_strlcpy(p->currency, c ? c : "", sizeof p->currency);
        } else if (j->out_count < AI_MAX_OUTPUTS) {
            ai_output *t = &j->out[j->out_count];
            const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
            SDL_strlcpy(t->name, name ? name : "Result", sizeof t->name);
            t->x = num(o, "x");
            t->y = num(o, "y");
            t->image.w = num(o, "w");
            t->image.h = num(o, "h");
        }
        yyjson_doc_free(d);
        if (tag[0] != 'P') return true;
        set_state(j, AI_ASKING);
        while (!SDL_GetAtomicInt(&j->accepted)) {
            if (SDL_GetAtomicInt(&j->stop)) return false;
            SDL_Delay(10);
        }
        set_state(j, AI_RUNNING);
        return send_msg(j, to, "GO  ", NULL, 0);
    }
    if (!SDL_strcmp(tag, "PIX ") && j->out_count < AI_MAX_OUTPUTS) {
        ie_image *im = &j->out[j->out_count].image;
        if (im->w < 1 || im->h < 1 || (uint64_t)im->w * (uint64_t)im->h * 4 != len) return false;
        im->px = *data;
        *data = NULL;
        j->out_count++;
        return true;
    }
    if (!SDL_strcmp(tag, "PROG")) {
        set_progress(j, (float)SDL_atoi((const char *)*data) / 1000.0f);
        return true;
    }
    if (!SDL_strcmp(tag, "FAIL")) {
        fail(j, (const char *)*data);
        return false;
    }
    if (!SDL_strcmp(tag, "MODL")) {
        SDL_free(j->text);
        j->text = SDL_strdup((const char *)*data);
        set_state(j, AI_DONE);
        return false;
    }
    if (!SDL_strcmp(tag, "DONE") && j->out_count > 0) {
        set_state(j, AI_DONE);
        return false;
    }
    return true;
}

/* A model at work somewhere else, with a pipe in each direction. */
typedef struct host {
    SDL_IOStream *to, *from;
    SDL_Process *process;
} host;

#if defined(IE_MOBILE)

/* Phones do not let an app start a program, so the host runs on a thread. */
static SDL_Mutex *g_one; /* providers keep static state: one at a time */

static int SDLCALL serve_thread(void *user) {
    int *fd = (int *)user;
    SDL_LockMutex(g_one);
    ie_host_serve(fd[0], fd[1]);
    SDL_UnlockMutex(g_one);
    SDL_free(fd);
    return 0;
}

static int fd_of(void *user) { return (int)(intptr_t)user - 1; }

static size_t SDLCALL fd_read(void *user, void *data, size_t n, SDL_IOStatus *st) {
    const ssize_t k = read(fd_of(user), data, n);
    if (k > 0) return (size_t)k;
    *st = k == 0                              ? SDL_IO_STATUS_EOF
          : errno == EAGAIN || errno == EINTR ? SDL_IO_STATUS_NOT_READY
                                              : SDL_IO_STATUS_ERROR;
    return 0;
}

static size_t SDLCALL fd_write(void *user, const void *data, size_t n, SDL_IOStatus *st) {
    const ssize_t k = write(fd_of(user), data, n);
    if (k >= 0) return (size_t)k;
    *st = errno == EAGAIN || errno == EINTR ? SDL_IO_STATUS_NOT_READY : SDL_IO_STATUS_ERROR;
    return 0;
}

static bool SDLCALL fd_close(void *user) { return close(fd_of(user)) == 0; }

static SDL_IOStream *fd_stream(int fd) {
    SDL_IOStreamInterface io;
    SDL_INIT_INTERFACE(&io);
    io.read = fd_read;
    io.write = fd_write;
    io.close = fd_close;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    SDL_IOStream *s = SDL_OpenIO(&io, (void *)(intptr_t)(fd + 1));
    if (!s) close(fd);
    return s;
}

static bool host_start(host *h) {
    int in[2], out[2];        /* as the host sees them */
    signal(SIGPIPE, SIG_IGN); /* a job that is stopped closes its pipes */
    if (!g_one || pipe(in) != 0) return false;
    if (pipe(out) != 0) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    h->to = fd_stream(in[1]);
    h->from = fd_stream(out[0]);
    int *fd = (int *)SDL_malloc(2 * sizeof *fd);
    SDL_Thread *t = NULL;
    if (fd) {
        fd[0] = in[0];
        fd[1] = out[1];
    }
    if (fd && h->to && h->from) t = SDL_CreateThread(serve_thread, "ai host", fd);
    if (t) {
        SDL_DetachThread(t);
        return true;
    }
    SDL_free(fd);
    close(in[0]);
    close(out[1]);
    if (h->to) SDL_CloseIO(h->to);
    if (h->from) SDL_CloseIO(h->from);
    return false;
}

/* The host notices the closed pipes, and a request that still waits for a
 * server is cut off. A model in the middle of its sums finishes them first. */
static void host_end(host *h, bool stopped) {
    SDL_CloseIO(h->to);
    SDL_CloseIO(h->from);
    if (stopped) ie_http_stop();
}

#else

static bool host_start(host *h) {
    char exe[2048];
    if (!ie_exe_path(exe, sizeof exe)) return false;
    const char *args[] = { exe, "--ai-host", NULL };
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    h->process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!h->process) return false;
    h->to = SDL_GetProcessInput(h->process);
    h->from = SDL_GetProcessOutput(h->process);
    return true;
}

static void host_end(host *h, bool stopped) {
    (void)stopped;
    SDL_KillProcess(h->process, true);
    SDL_WaitProcess(h->process, true, NULL);
    SDL_DestroyProcess(h->process);
}
#endif

static int SDLCALL host_thread(void *user) {
    ai_job *j = (ai_job *)user;
    host h = { NULL, NULL, NULL };
    if (!host_start(&h)) {
        fail(j, "The model process could not be started.");
        return 0;
    }
    SDL_IOStream *to = h.to, *from = h.from;
    if (j->list)
        send_msg(j, to, "LIST", j->json, SDL_strlen(j->json));
    else if (send_msg(j, to, "JOB ", j->json, SDL_strlen(j->json)) &&
             (!j->rgba || send_msg(j, to, "IMG ", j->rgba, j->rgba_len)) &&
             (!j->mask || send_msg(j, to, "MASK", j->mask, j->mask_len)))
        send_msg(j, to, "END ", NULL, 0);
    /* It holds the key and is not needed again. */
    SDL_memset(j->json, 0, SDL_strlen(j->json));
    SDL_free(j->rgba);
    SDL_free(j->mask);
    j->rgba = j->mask = NULL;
    for (;;) {
        char tag[5];
        size_t len = 0;
        uint8_t *data = read_msg(j, from, tag, &len);
        if (!data) break;
        const bool more = on_message(j, to, tag, &data, len);
        free(data);
        if (more) continue;
        if (!j->keep || ai_job_state(j) != AI_DONE) break;
        SDL_WaitSemaphore(j->more);
        if (SDL_GetAtomicInt(&j->stop) || !send_msg(j, to, "JOB ", j->json, SDL_strlen(j->json)) ||
            !send_msg(j, to, "END ", NULL, 0)) {
            if (!SDL_GetAtomicInt(&j->stop)) fail(j, "The model process stopped.");
            break;
        }
    }
    host_end(&h, SDL_GetAtomicInt(&j->stop) != 0);
    const ai_state s = ai_job_state(j);
    if (s != AI_DONE && s != AI_FAILED)
        fail(j, SDL_GetAtomicInt(&j->stop)
                    ? "Cancelled."
                    : "The model stopped unexpectedly, perhaps because memory ran out. Your document is not affected.");
    return 0;
}

/* ---- SHA-256 ---- */

typedef struct sha {
    uint32_t h[8];
    uint8_t block[64];
    uint64_t len;
} sha;

static uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }

static void sha_block(sha *s, const uint8_t *p) {
    static const uint32_t K[64] = { 0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
                                    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
                                    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
                                    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
                                    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
                                    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
                                    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
                                    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
                                    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
                                    0xc67178f2 };
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
               (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, s->h, sizeof v);
    for (int i = 0; i < 64; i++) {
        const uint32_t a = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) +
                           K[i] + w[i];
        const uint32_t b = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
                           ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof v[0]);
        v[4] += a;
        v[0] = a + b;
    }
    for (int i = 0; i < 8; i++) s->h[i] += v[i];
}

static void sha_start(sha *s) {
    static const uint32_t H[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memset(s, 0, sizeof *s);
    memcpy(s->h, H, sizeof H);
}

static void sha_add(sha *s, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    while (n > 0) {
        const size_t at = (size_t)(s->len % 64), k = SDL_min(n, 64 - at);
        memcpy(s->block + at, p, k);
        s->len += k;
        p += k;
        n -= k;
        if (s->len % 64 == 0) sha_block(s, s->block);
    }
}

static void sha_end(sha *s, char hex[65]) {
    const uint64_t bits = s->len * 8;
    uint8_t tail[72] = { 0x80 }, size[8];
    sha_add(s, tail, (size_t)((s->len % 64 < 56 ? 56 : 120) - s->len % 64));
    for (int i = 0; i < 8; i++) size[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_add(s, size, 8);
    for (int i = 0; i < 8; i++) SDL_snprintf(hex + i * 8, 9, "%08x", (unsigned)s->h[i]);
}

void ai_sha256(const void *data, size_t n, char hex[65]) {
    sha s;
    sha_start(&s);
    sha_add(&s, data, n);
    sha_end(&s, hex);
}

/* ---- downloads ---- */

typedef struct saving {
    ai_job *j;
    SDL_IOStream *f;
    sha hash;
    uint64_t got;
    bool disk_full;
} saving;

static bool on_part(const void *data, size_t n, void *user) {
    saving *s = (saving *)user;
    if (SDL_GetAtomicInt(&s->j->stop)) return false;
    s->got += n;
    if (s->got > s->j->bytes) return false; /* not the file it should be */
    if (SDL_WriteIO(s->f, data, n) != n) {
        s->disk_full = true;
        return false;
    }
    sha_add(&s->hash, data, n);
    set_progress(s->j, (float)((double)s->got / (double)s->j->bytes));
    return true;
}

/* Every part is written beside its place first, so that a full disk does not
 * leave half of them. */
static bool take_out(ai_job *j, const char *archive, char *err, size_t errlen) {
    char *part[AI_MAX_PARTS] = { NULL }, *to[AI_MAX_PARTS] = { NULL };
    size_t n = 0;
    uint8_t *z = (uint8_t *)SDL_LoadFile(archive, &n);
    bool ok = z != NULL;
    if (!ok) SDL_strlcpy(err, "Out of memory.", errlen);
    for (int i = 0; ok && i < j->parts; i++) {
        size_t len = 0;
        uint8_t *data = ie_io_unzip(z, n, j->name[i], &len);
        ok = data && SDL_asprintf(&to[i], "%s/%s", j->path, j->as[i]) > 0 &&
             SDL_asprintf(&part[i], "%s.new", to[i]) > 0;
        if (!ok)
            SDL_strlcpy(err, "The downloaded package could not be unpacked.", errlen);
        else if (!(ok = SDL_SaveFile(part[i], data, len)))
            SDL_strlcpy(err, "The files could not be saved. Is the disk full?", errlen);
        free(data);
    }
    SDL_free(z);
    for (int i = 0; ok && i < j->parts; i++)
        if (!(ok = SDL_RenamePath(part[i], to[i])))
            SDL_strlcpy(err, "The files are in use. Restart the editor and try again.", errlen);
    for (int i = 0; i < j->parts; i++) {
        if (!ok && part[i]) SDL_RemovePath(part[i]);
        SDL_free(part[i]);
        SDL_free(to[i]);
    }
    return ok;
}

static int SDLCALL download_thread(void *user) {
    ai_job *j = (ai_job *)user;
    char *part = NULL, hex[65], err[400] = "";
    if (SDL_asprintf(&part, j->parts ? "%s/package.part" : "%s.part", j->path) < 0 || !part) {
        fail(j, "Out of memory.");
        return 0;
    }
    saving s;
    memset(&s, 0, sizeof s);
    s.j = j;
    sha_start(&s.hash);
    s.f = SDL_IOFromFile(part, "wb");
    if (!s.f) {
        fail(j, "The models folder cannot be written to.");
        SDL_free(part);
        return 0;
    }
    set_state(j, AI_RUNNING);
    ie_http_request r;
    int status = 0;
    memset(&r, 0, sizeof r);
    r.method = "GET";
    r.url = j->url;
    r.timeout_s = 3600;
    r.follow = true;
    r.sink = on_part;
    r.user = &s;
    ie_buf none;
    memset(&none, 0, sizeof none);
    bool ok = ie_http_send(&r, &status, &none, err, sizeof err);
    ok = SDL_CloseIO(s.f) && ok;
    sha_end(&s.hash, hex);
    if (SDL_GetAtomicInt(&j->stop)) {
        ok = false;
        SDL_strlcpy(err, "Cancelled.", sizeof err);
    } else if (s.disk_full)
        SDL_strlcpy(err, "The disk is full.", sizeof err);
    else if (ok && status != 200) {
        ok = false;
        SDL_snprintf(err, sizeof err, "The download failed: the server answered with code %d.", status);
    } else if (s.got > j->bytes || (ok && SDL_strcasecmp(hex, j->sha) != 0)) {
        ok = false;
        SDL_strlcpy(err, "The downloaded file is not the expected one, so it was deleted.", sizeof err);
    }
    if (ok && j->parts) {
        ok = take_out(j, part, err, sizeof err);
        SDL_RemovePath(part);
    } else if (ok && !SDL_RenamePath(part, j->path)) {
        ok = false;
        SDL_strlcpy(err, "The file could not be saved.", sizeof err);
    }
    if (!ok) SDL_RemovePath(part);
    SDL_free(part);
    if (ok)
        set_state(j, AI_DONE);
    else
        fail(j, err[0] ? err : "The download failed.");
    return 0;
}

/* ---- starting and ending ---- */

static ai_job *job_new(Uint32 wake) {
    ai_job *j = (ai_job *)SDL_calloc(1, sizeof *j);
    if (!j) return NULL;
#if defined(IE_MOBILE)
    if (!g_one) g_one = SDL_CreateMutex();
#endif
    j->wake = wake;
    if ((j->lock = SDL_CreateMutex())) return j;
    SDL_free(j);
    return NULL;
}

static ai_job *start(ai_job *j, SDL_ThreadFunction fn) {
    if (j && (j->thread = SDL_CreateThread(fn, "ai", j))) return j;
    if (j) ai_job_free(j);
    return NULL;
}

ai_job *ai_job_run(const char *json, uint8_t *rgba, size_t rgba_len, uint8_t *mask, size_t mask_len, Uint32 wake) {
    ai_job *j = job_new(wake);
    if (!j) {
        SDL_free(rgba);
        SDL_free(mask);
        return NULL;
    }
    j->rgba = rgba;
    j->rgba_len = rgba_len;
    j->mask = mask;
    j->mask_len = mask_len;
    j->json = SDL_strdup(json);
    if (!j->json) {
        ai_job_free(j);
        return NULL;
    }
    return start(j, host_thread);
}

ai_job *ai_job_keep(const char *json, uint8_t *rgba, size_t rgba_len, Uint32 wake) {
    ai_job *j = job_new(wake);
    if (!j) {
        SDL_free(rgba);
        return NULL;
    }
    j->rgba = rgba;
    j->rgba_len = rgba_len;
    j->keep = true;
    SDL_SetAtomicInt(&j->accepted, 1);
    j->json = SDL_strdup(json);
    j->more = SDL_CreateSemaphore(0);
    if (!j->json || !j->more) {
        ai_job_free(j);
        return NULL;
    }
    return start(j, host_thread);
}

bool ai_job_again(ai_job *j, const char *json) {
    if (!j->keep || ai_job_state(j) != AI_DONE) return false;
    /* The thread waits on the semaphore, so these are ours until the post. */
    char *next = SDL_strdup(json);
    if (!next) return false;
    SDL_free(j->json);
    j->json = next;
    for (int i = 0; i < AI_MAX_OUTPUTS; i++) ie_image_free(&j->out[i].image);
    j->out_count = 0;
    set_state(j, AI_RUNNING);
    SDL_SignalSemaphore(j->more);
    return true;
}

ai_job *ai_job_list(const char *json, Uint32 wake) {
    ai_job *j = job_new(wake);
    if (!j) return NULL;
    j->list = true;
    j->json = SDL_strdup(json);
    if (!j->json) {
        ai_job_free(j);
        return NULL;
    }
    return start(j, host_thread);
}

ai_job *ai_job_download(const char *url, const char *path, const char *sha256, uint64_t bytes, Uint32 wake) {
    ai_job *j = job_new(wake);
    if (!j) return NULL;
    j->url = SDL_strdup(url);
    j->path = SDL_strdup(path);
    j->sha = SDL_strdup(sha256);
    j->bytes = bytes;
    if (!j->url || !j->path || !j->sha) {
        ai_job_free(j);
        return NULL;
    }
    return start(j, download_thread);
}

ai_job *ai_job_install(const char *url, const char *folder, const char *const *names, const char *const *as, int count,
                       const char *sha256, uint64_t bytes, Uint32 wake) {
    ai_job *j = count > 0 && count <= AI_MAX_PARTS ? job_new(wake) : NULL;
    if (!j) return NULL;
    j->url = SDL_strdup(url);
    j->path = SDL_strdup(folder);
    j->sha = SDL_strdup(sha256);
    j->bytes = bytes;
    bool ok = j->url && j->path && j->sha;
    for (j->parts = 0; j->parts < count; j->parts++) {
        j->name[j->parts] = SDL_strdup(names[j->parts]);
        j->as[j->parts] = SDL_strdup(as[j->parts]);
        ok = ok && j->name[j->parts] && j->as[j->parts];
    }
    if (!ok) {
        ai_job_free(j);
        return NULL;
    }
    return start(j, download_thread);
}

void ai_job_free(ai_job *j) {
    if (!j) return;
    ai_job_stop(j);
    if (j->more) SDL_SignalSemaphore(j->more);
    /* The host process ends at once. A download may wait for a silent server,
     * so that one is left to itself rather than holding up the editor. */
    for (int i = 0; j->url && j->thread && i < 50 && SDL_GetThreadState(j->thread) == SDL_THREAD_ALIVE; i++)
        SDL_Delay(10);
    if (j->url && j->thread && SDL_GetThreadState(j->thread) == SDL_THREAD_ALIVE) {
        SDL_DetachThread(j->thread);
        return;
    }
    if (j->thread) SDL_WaitThread(j->thread, NULL);
    for (int i = 0; i < AI_MAX_OUTPUTS; i++) ie_image_free(&j->out[i].image);
    SDL_free(j->text);
    SDL_free(j->json);
    SDL_free(j->url);
    SDL_free(j->path);
    SDL_free(j->sha);
    for (int i = 0; i < j->parts; i++) {
        SDL_free(j->name[i]);
        SDL_free(j->as[i]);
    }
    SDL_free(j->rgba);
    SDL_free(j->mask);
    SDL_DestroySemaphore(j->more);
    SDL_DestroyMutex(j->lock);
    SDL_free(j);
}
