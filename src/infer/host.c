/* SPDX-License-Identifier: MIT */
/* The process that runs providers. The editor starts its own program with
 * --ai-host and talks to it over stdin and stdout, so a model that crashes or
 * eats all memory takes only this process down, and ending the process stops
 * any job.
 *
 * A message is a 4-letter tag, a 64-bit little-endian length and the content.
 *
 *   editor to host                      host to editor
 *   JOB   JSON, see below               PLAN  JSON, before anything is sent
 *   IMG   raw RGBA8                     PROG  progress as text, 0 to 1
 *   MASK  raw bytes, may be left out    OUT   JSON: name, x, y, w, h
 *   END   the request is complete       PIX   raw RGBA8 for that output
 *   GO    the plan is accepted          DONE  finished
 *                                       FAIL  text for the user
 *   LIST  JSON {plugin, settings}       MODL  JSON {models: [...]}
 *
 * A JOB with "keep" true leaves the model loaded after DONE and waits for the
 * next one, which may come without IMG: the picture is the same.
 *
 * The API key arrives in the JOB message, never on a command line, and is
 * neither stored nor logged here. */
#if !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif
#include "ie/ie_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"
#include "yyjson/yyjson.h"

#if defined(_WIN32)
#  include <fcntl.h>
#  include <io.h>
#  define dup    _dup
#  define dup2   _dup2
#  define fdopen _fdopen
#else
#  include <unistd.h>
#endif

#define MAX_SETTINGS 64

static FILE *g_in, *g_out;

/* ---- messages ---- */

static bool send_msg(const char *tag, const void *data, uint64_t len) {
    uint8_t head[12];
    memcpy(head, tag, 4);
    for (int i = 0; i < 8; i++) head[4 + i] = (uint8_t)(len >> (8 * i));
    return fwrite(head, 1, 12, g_out) == 12 && (len == 0 || fwrite(data, 1, (size_t)len, g_out) == len) &&
           fflush(g_out) == 0;
}

static void send_text(const char *tag, const char *text) { send_msg(tag, text, strlen(text)); }

static int fail(const char *text) {
    send_text("FAIL", text);
    return 1;
}

static bool read_msg(char tag[5], uint8_t **data, uint64_t *len) {
    uint8_t head[12];
    *data = NULL;
    if (fread(head, 1, 12, g_in) != 12) return false;
    memcpy(tag, head, 4);
    tag[4] = 0;
    *len = 0;
    for (int i = 0; i < 8; i++) *len |= (uint64_t)head[4 + i] << (8 * i);
    if (*len > (uint64_t)4 << 30) return false;
    if (!(*data = (uint8_t *)malloc((size_t)*len + 1))) return false;
    (*data)[*len] = 0;
    if (fread(*data, 1, (size_t)*len, g_in) == *len) return true;
    free(*data);
    *data = NULL;
    return false;
}

static bool send_json(const char *tag, yyjson_mut_doc *doc) {
    size_t n = 0;
    char *s = yyjson_mut_write(doc, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &n);
    const bool ok = s && send_msg(tag, s, n);
    free(s);
    yyjson_mut_doc_free(doc);
    return ok;
}

/* ---- providers ---- */

typedef struct loaded {
    ie_dynlib *lib;
    ie_provider p;
} loaded;

static uint32_t read_params(yyjson_val *obj, ie_param *out) {
    uint32_t n = 0;
    size_t i, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(obj, i, max, k, v) if (n < MAX_SETTINGS && yyjson_is_str(v)) {
        out[n].key = yyjson_get_str(k);
        out[n++].value = yyjson_get_str(v);
    }
    return n;
}

static bool load(loaded *l, yyjson_val *job, char *err, size_t errlen) {
    memset(l, 0, sizeof *l);
    const char *path = yyjson_get_str(yyjson_obj_get(job, "plugin"));
    ie_param set[MAX_SETTINGS];
    const uint32_t n = read_params(yyjson_obj_get(job, "settings"), set);
    ie_plugin_entry_fn entry = NULL;
#if defined(IE_MOBILE)
    const void *own = path ? ie_static_plugin(path) : NULL;
    if (own) memcpy(&entry, own, sizeof entry);
#else
    if (!path || !(l->lib = ie_dynlib_open(path))) {
        snprintf(err, errlen, "The model plugin could not be loaded. %s", path ? ie_dynlib_error() : "");
        return false;
    }
    void *sym = ie_dynlib_symbol(l->lib, IE_PLUGIN_ENTRY_SYMBOL);
    memcpy(&entry, &sym, sizeof entry);
#endif
    if (!entry || !entry(IE_PLUGIN_API_VERSION, &l->p) || l->p.vtbl->api_version != IE_PLUGIN_API_VERSION) {
        snprintf(err, errlen, "This model plugin does not fit this version of the editor.");
        return false;
    }
    err[0] = 0;
    if (l->p.vtbl->configure(l->p.self, set, n, err, errlen)) return true;
    if (!err[0]) snprintf(err, errlen, "The model connection could not be set up.");
    return false;
}

static bool info_at(const loaded *l, uint32_t i, ie_model_info *m) {
    memset(m, 0, sizeof *m);
    m->struct_size = sizeof *m;
    return l->p.vtbl->model_info(l->p.self, i, m) && m->id;
}

static int list_models(yyjson_val *job) {
    loaded l;
    char err[512];
    if (!load(&l, job, err, sizeof err)) return fail(err);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "models", arr);
    const uint32_t n = l.p.vtbl->model_count(l.p.self);
    for (uint32_t i = 0; i < n; i++) {
        ie_model_info m;
        if (!info_at(&l, i, &m)) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_strcpy(d, o, "id", m.id);
        yyjson_mut_obj_add_strcpy(d, o, "name", m.display_name ? m.display_name : m.id);
        yyjson_mut_obj_add_strcpy(d, o, "license", m.license ? m.license : "");
        yyjson_mut_obj_add_strcpy(d, o, "version", m.version ? m.version : "");
        yyjson_mut_obj_add_strcpy(d, o, "destination", m.destination ? m.destination : "");
        yyjson_mut_obj_add_uint(d, o, "tasks", m.task_mask);
        yyjson_mut_obj_add_uint(d, o, "caps", m.caps);
        yyjson_mut_obj_add_int(d, o, "kind", (int)m.kind);
        yyjson_mut_obj_add_int(d, o, "scale", m.native_scale);
    }
    return send_json("MODL", d) ? 0 : 1;
}

/* ---- one job ---- */

static bool on_progress(float done, void *user) {
    char t[32];
    (void)user;
    snprintf(t, sizeof t, "%d", (int)(done * 1000.0f)); /* thousandths: no decimal point to translate */
    return send_msg("PROG", t, strlen(t));
}

static const char *str_of(yyjson_val *o, const char *key) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, key));
    return s ? s : "";
}

/* A model that stays loaded between the jobs of one conversation. */
typedef struct kept {
    bool open;
    loaded l;
    void *session;
    ie_model_info m;
} kept;

static int run(kept *k, yyjson_val *job, const uint8_t *img, uint64_t img_len, const uint8_t *mask, uint64_t mask_len) {
    char err[512] = "";
    ie_run_request r;
    ie_param params[MAX_SETTINGS];
    memset(&r, 0, sizeof r);
    r.task = (ie_task)yyjson_get_int(yyjson_obj_get(job, "task"));
    r.input.w = yyjson_get_int(yyjson_obj_get(job, "w"));
    r.input.h = yyjson_get_int(yyjson_obj_get(job, "h"));
    r.input.px = (uint8_t *)(uintptr_t)img;
    r.mask = mask;
    r.prompt = str_of(job, "prompt");
    r.seed = yyjson_get_uint(yyjson_obj_get(job, "seed"));
    r.scale = yyjson_get_int(yyjson_obj_get(job, "scale"));
    r.wrap = yyjson_get_bool(yyjson_obj_get(job, "wrap"));
    r.params = params;
    r.param_count = read_params(yyjson_obj_get(job, "params"), params);
    const uint64_t n = r.input.w > 0 && r.input.h > 0 ? (uint64_t)r.input.w * (uint64_t)r.input.h : 0;
    if (!n || (img && img_len != n * 4) || (mask && mask_len != n))
        return fail("The request was damaged on its way to the model.");

    const char *id = str_of(job, "model");
    if (!k->open) {
        if (!load(&k->l, job, err, sizeof err)) return fail(err);
        bool found = false;
        for (uint32_t i = 0, c = k->l.p.vtbl->model_count(k->l.p.self); i < c && !found; i++)
            found = info_at(&k->l, i, &k->m) && strcmp(k->m.id, id) == 0;
        if (!found) return fail("This model is no longer available. Refresh the model list.");
        /* The editor checks this too. This is the last place before pixels leave. */
        if (yyjson_get_bool(yyjson_obj_get(job, "local_only")) &&
            (k->m.kind != IE_KIND_LOCAL_OPEN || (k->m.caps & IE_CAP_DATA_LEAVES)))
            return fail("\"Local only\" is on, so nothing was sent to this model.");
        k->session = k->l.p.vtbl->session_open(k->l.p.self, id, err, sizeof err);
        if (!k->session) return fail(err[0] ? err : "The model could not be opened.");
        k->open = true;
    } else if (strcmp(k->m.id, id) != 0)
        return fail("The request was damaged on its way to the model.");
    const loaded l = k->l;
    const ie_model_info m = k->m;
    void *session = k->session;
    ie_run_plan plan;
    if (!ie_run_make_plan(&l.p, session, &m, &r, &plan, err, sizeof err)) {
        return fail(err);
    }

    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "calls", plan.calls);
    yyjson_mut_obj_add_int(d, o, "x", plan.x);
    yyjson_mut_obj_add_int(d, o, "y", plan.y);
    yyjson_mut_obj_add_int(d, o, "w", plan.w);
    yyjson_mut_obj_add_int(d, o, "h", plan.h);
    yyjson_mut_obj_add_bool(d, o, "cost_known", plan.cost_known);
    yyjson_mut_obj_add_real(d, o, "cost", plan.cost);
    yyjson_mut_obj_add_strcpy(d, o, "currency", plan.currency);
    const bool told = send_json("PLAN", d);

    char tag[5];
    uint8_t *data;
    uint64_t len;
    if (!told || !read_msg(tag, &data, &len)) return 1;
    free(data);
    if (memcmp(tag, "GO  ", 4) != 0) return 1;

    ie_run_result res;
    if (!ie_run_job(&l.p, session, &m, &r, on_progress, NULL, &res, err, sizeof err)) {
        return fail(err);
    }
    bool ok = true;
    for (int i = 0; ok && i < res.count; i++) {
        const ie_run_output *t = &res.out[i];
        d = yyjson_mut_doc_new(NULL);
        o = yyjson_mut_obj(d);
        yyjson_mut_doc_set_root(d, o);
        yyjson_mut_obj_add_str(d, o, "name", t->name);
        yyjson_mut_obj_add_int(d, o, "x", t->x);
        yyjson_mut_obj_add_int(d, o, "y", t->y);
        yyjson_mut_obj_add_int(d, o, "w", t->image.w);
        yyjson_mut_obj_add_int(d, o, "h", t->image.h);
        ok = send_json("OUT ", d) && send_msg("PIX ", t->image.px, (uint64_t)t->image.w * (uint64_t)t->image.h * 4);
    }
    ie_run_result_free(&res);
    return ok && send_msg("DONE", NULL, 0) ? 0 : 1;
}

/* Answers one request from g_in on g_out. */
static int serve(void) {
    char tag[5];
    uint8_t *data, *job = NULL, *img = NULL, *mask = NULL;
    uint64_t len, job_len = 0, img_len = 0, mask_len = 0;
    int code = 1;
    kept k;
    memset(&k, 0, sizeof k);
    while (read_msg(tag, &data, &len)) {
        const bool end = memcmp(tag, "END ", 4) == 0, list = memcmp(tag, "LIST", 4) == 0;
        if (memcmp(tag, "JOB ", 4) == 0) {
            free(job);
            job = data;
            job_len = len;
        } else if (memcmp(tag, "IMG ", 4) == 0) {
            free(img);
            img = data;
            img_len = len;
        } else if (memcmp(tag, "MASK", 4) == 0) {
            free(mask);
            mask = data;
            mask_len = len;
        } else if (list) {
            free(job);
            job = data;
            job_len = len;
        } else
            free(data);
        if (!end && !list) continue;
        yyjson_doc *doc = job ? yyjson_read((const char *)job, (size_t)job_len, 0) : NULL;
        const bool keep = !list && doc && yyjson_get_bool(yyjson_obj_get(yyjson_doc_get_root(doc), "keep"));
        if (!doc)
            code = fail("The request was damaged on its way to the model.");
        else
            code = list ? list_models(yyjson_doc_get_root(doc))
                        : run(&k, yyjson_doc_get_root(doc), img, img_len, mask, mask_len);
        fflush(g_out);
        yyjson_doc_free(doc);
        if (!keep || code != 0) break;
    }
    if (k.open) k.l.p.vtbl->session_close(k.session);
    if (job) memset(job, 0, (size_t)job_len); /* it holds the key */
    free(job);
    free(img);
    free(mask);
    return code;
}

#if defined(IE_MOBILE)
int ie_host_serve(int in, int out) {
    g_in = fdopen(in, "rb");
    g_out = fdopen(out, "wb");
    const int code = g_in && g_out ? serve() : 1;
    if (g_in)
        fclose(g_in);
    else
        close(in);
    if (g_out)
        fclose(g_out);
    else
        close(out);
    g_in = g_out = NULL;
    return code;
}
#endif

int ie_host_main(void) {
    /* Libraries may print to stdout, so keep the real one to ourselves. */
    const int fd = dup(1);
    if (fd < 0) return 1;
    dup2(2, 1);
#if defined(_WIN32)
    _setmode(fd, _O_BINARY);
    _setmode(0, _O_BINARY);
#endif
    g_in = stdin;
    /* The operating system cleans up; unloading some GPU runtimes hangs. */
    return (g_out = fdopen(fd, "wb")) ? serve() : 1;
}
