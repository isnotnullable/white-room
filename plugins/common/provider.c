/* SPDX-License-Identifier: MIT */
#include "provider.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_JOBS 4

typedef struct job {
    ie_job_id id;
    bool ok, more; /* more: step() has not finished */
    float progress;
    ip_output out;
    ie_image_view view[IP_MAX_OUT];
    char err[512];
} job;

typedef struct session {
    char model[256];
    void *state;
    job jobs[MAX_JOBS];
    ie_job_id next;
} session;

static const ip_plugin *g_desc;
static struct {
    char *key, *value;
} g_set[64];
static uint32_t g_count;

static char *copy_text(const char *s) {
    const size_t n = strlen(s) + 1;
    char *c = (char *)malloc(n);
    if (c) memcpy(c, s, n);
    return c;
}

const char *ip_setting(const char *key, const char *def) {
    for (uint32_t i = 0; i < g_count; i++)
        if (strcmp(g_set[i].key, key) == 0 && g_set[i].value[0]) return g_set[i].value;
    return def;
}

const char *ip_param(const ie_infer_request *q, const char *key, const char *def) {
    for (uint32_t i = 0; i < q->param_count; i++)
        if (q->params[i].key && q->params[i].value && q->params[i].value[0] && strcmp(q->params[i].key, key) == 0)
            return q->params[i].value;
    return def;
}

float ip_number(const char *s, float def) {
    if (!s) return def;
    float v = 0.0f, unit = 0.1f, sign = 1.0f;
    bool any = false;
    if (*s == '-') {
        sign = -1.0f;
        s++;
    }
    for (; *s >= '0' && *s <= '9'; s++, any = true) v = v * 10.0f + (float)(*s - '0');
    if (*s == '.' || *s == ',')
        for (s++; *s >= '0' && *s <= '9'; s++, any = true, unit *= 0.1f) v += (float)(*s - '0') * unit;
    return any ? sign * v : def;
}

float ip_param_f(const ie_infer_request *q, const char *key, float def) {
    return ip_number(ip_param(q, key, NULL), def);
}

ie_image ip_input(const ie_infer_request *q) {
    ie_image im = { q->input.width, q->input.height, (uint8_t *)q->input.data };
    return im;
}

static bool configure(void *self, const ie_param *set, uint32_t n, char *err, size_t errlen) {
    (void)self;
    for (uint32_t i = 0; i < g_count; i++) {
        free(g_set[i].key);
        free(g_set[i].value);
    }
    g_count = 0;
    for (uint32_t i = 0; i < n && g_count < 64; i++) {
        if (!set[i].key || !set[i].value) continue;
        char *k = copy_text(set[i].key), *v = copy_text(set[i].value);
        if (!k || !v) {
            free(k);
            free(v);
            snprintf(err, errlen, "Out of memory.");
            return false;
        }
        g_set[g_count].key = k;
        g_set[g_count++].value = v;
    }
    return !g_desc->configure || g_desc->configure(err, errlen);
}

static uint32_t model_count(void *self) {
    (void)self;
    return g_desc->model_count();
}
static bool model_info(void *self, uint32_t i, ie_model_info *out) {
    (void)self;
    return out && out->struct_size >= sizeof *out && g_desc->model_info(i, out);
}

static void *session_open(void *self, const char *model, char *err, size_t errlen) {
    (void)self;
    session *s = (session *)calloc(1, sizeof *s);
    if (!s) {
        snprintf(err, errlen, "Out of memory.");
        return NULL;
    }
    snprintf(s->model, sizeof s->model, "%s", model ? model : "");
    if (g_desc->open && !(s->state = g_desc->open(s->model, err, errlen))) {
        free(s);
        return NULL;
    }
    return s;
}

static void job_clear(job *j) {
    for (uint32_t i = 0; i < j->out.count; i++) ie_image_free(&j->out.image[i]);
    memset(j, 0, sizeof *j);
}

static void session_close(void *p) {
    session *s = (session *)p;
    if (!s) return;
    for (int i = 0; i < MAX_JOBS; i++) job_clear(&s->jobs[i]);
    if (g_desc->close) g_desc->close(s->state);
    free(s);
}

static bool estimate(void *p, const ie_infer_request *q, ie_cost_estimate *out) {
    if (!q || !out || out->struct_size < sizeof *out) return false;
    out->amount = 0.0;
    out->currency = NULL;
    out->seconds = 0.0;
    return !g_desc->estimate || g_desc->estimate(((session *)p)->model, q, out);
}

static void show(job *j) { /* what the job has made, as the interface gives it */
    for (uint32_t i = 0; i < j->out.count; i++) {
        const ie_image *im = &j->out.image[i];
        j->view[i].width = im->w;
        j->view[i].height = im->h;
        j->view[i].stride = im->w * 4;
        j->view[i].format = IE_FMT_RGBA8;
        j->view[i].data = im->px;
    }
}

static ie_job_id submit(void *p, const ie_infer_request *q) {
    session *s = (session *)p;
    job *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (!s->jobs[i].id) j = &s->jobs[i];
    if (!j || !q || q->struct_size < sizeof *q) return 0;
    const bool text = q->task == IE_TASK_TEXT_TO_IMAGE;
    if (q->input.width < 1 || q->input.height < 1 ||
        (!text && (!q->input.data || q->input.format != IE_FMT_RGBA8 || q->input.stride != q->input.width * 4)))
        return 0;
    if (q->mask.data && (q->mask.format != IE_FMT_A8 || q->mask.stride != q->input.width ||
                         q->mask.width != q->input.width || q->mask.height != q->input.height))
        return 0;
    j->id = ++s->next;
    j->ok = g_desc->run(s->model, s->state, q, &j->out, j->err, sizeof j->err);
    j->more = j->ok && g_desc->step && !j->out.count;
    show(j);
    return j->id;
}

static job *find(void *p, ie_job_id id) {
    session *s = (session *)p;
    for (int i = 0; id && i < MAX_JOBS; i++)
        if (s->jobs[i].id == id) return &s->jobs[i];
    return NULL;
}

static bool poll(void *p, ie_job_id id, ie_job_status *st) {
    job *j = find(p, id);
    if (!j || !st || st->struct_size < sizeof *st) return false;
    if (j->more) {
        const int left = g_desc->step(((session *)p)->state, &j->out, &j->progress, j->err, sizeof j->err);
        j->more = left == 1;
        j->ok = left >= 0;
        show(j);
    }
    const bool done = j->ok && !j->more;
    st->state = j->more ? IE_JOB_RUNNING : done ? IE_JOB_DONE : IE_JOB_FAILED;
    st->progress = done ? 1.0f : j->progress;
    st->outputs = done ? j->view : NULL;
    st->channels = done ? j->out.channel : NULL;
    st->output_count = done ? j->out.count : 0;
    st->error = j->ok ? NULL : j->err;
    return true;
}

static void cancel(void *p, ie_job_id id) {
    (void)p;
    (void)id;
}
static void release(void *p, ie_job_id id) {
    job *j = find(p, id);
    if (j) job_clear(j);
}
static void destroy(void *self) { (void)self; }

bool ip_entry(const ip_plugin *desc, uint32_t version, ie_provider *out) {
    static ie_provider_vtbl v;
    if (version < 1 || !out) return false;
    g_desc = desc;
    v = (ie_provider_vtbl){ sizeof v,     IE_PLUGIN_API_VERSION,
                            desc->name,   configure,
                            model_count,  model_info,
                            session_open, session_close,
                            estimate,     submit,
                            poll,         cancel,
                            release,      destroy };
    out->vtbl = &v;
    out->self = NULL;
    return true;
}
