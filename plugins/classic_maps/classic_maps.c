/* SPDX-License-Identifier: MIT */
/* Example inference provider that needs no model weights: derives a height
 * map from an albedo (luminance) and a tangent-space normal map from that
 * height with a Sobel operator. It exercises the full provider ABI, and gives
 * the PBR workflow a classic fallback when no learned model is installed.
 *
 * Normal maps use the OpenGL convention (+Y up, green = up).
 * Sources: Sobel operator (standard image-processing textbook material),
 * Rec. 709 luma coefficients. */
#include "ie/ie_plugin_api.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_JOBS 16

typedef struct job {
    ie_job_id id;
    ie_job_state state;
    ie_image_view out[2]; /* [0] height (RGBA8 grey), [1] normal (RGBA8) */
    char error[128];
} job;

typedef struct session {
    job jobs[MAX_JOBS];
    ie_job_id next_id;
} session;

static const char *MODEL_ID = "classic-normal-from-height";

static bool configure(void *self, const ie_param *settings, uint32_t count, char *err, size_t errlen) {
    (void)self;
    (void)settings;
    (void)count;
    (void)err;
    (void)errlen;
    return true; /* nothing to configure: no endpoint, no key */
}

static uint32_t model_count(void *self) {
    (void)self;
    return 1;
}

static bool model_info(void *self, uint32_t index, ie_model_info *out) {
    (void)self;
    if (index != 0 || !out || out->struct_size < sizeof(ie_model_info)) return false;
    out->id = MODEL_ID;
    out->display_name = "Height and normal from albedo (classic, no AI)";
    out->license = "MIT";
    out->task_mask = IE_TASK_PBR_MAPS;
    out->max_input_size = 0;
    out->output_count = 2;
    out->kind = IE_KIND_LOCAL_OPEN;
    out->caps = IE_CAP_SEED | IE_CAP_WRAP; /* deterministic; wraps natively */
    out->version = "1";
    return true;
}

static void *session_open(void *self, const char *model_id, char *err, size_t errlen) {
    (void)self;
    if (!model_id || strcmp(model_id, MODEL_ID) != 0) {
        if (err && errlen) snprintf(err, errlen, "unknown model '%s'", model_id ? model_id : "(null)");
        return NULL;
    }
    session *s = (session *)calloc(1, sizeof *s);
    if (s) s->next_id = 1;
    return s;
}

static void free_job(job *j) {
    for (int i = 0; i < 2; i++) {
        free(j->out[i].data);
        j->out[i].data = NULL;
    }
    j->id = 0;
}

static void session_close(void *sp) {
    session *s = (session *)sp;
    if (!s) return;
    for (int i = 0; i < MAX_JOBS; i++) free_job(&s->jobs[i]);
    free(s);
}

static float param_float(const ie_infer_request *r, const char *key, float def) {
    for (uint32_t i = 0; i < r->param_count; i++)
        if (r->params[i].key && strcmp(r->params[i].key, key) == 0 && r->params[i].value)
            return (float)atof(r->params[i].value);
    return def;
}

static int wrap_or_clamp(int v, int n, bool wrap) {
    if (wrap) {
        v %= n;
        return v < 0 ? v + n : v;
    }
    return v < 0 ? 0 : (v >= n ? n - 1 : v);
}

static ie_job_id submit(void *sp, const ie_infer_request *r) {
    session *s = (session *)sp;
    if (!s || !r || r->struct_size < sizeof(ie_infer_request)) return 0;
    job *j = NULL;
    for (int i = 0; i < MAX_JOBS && !j; i++)
        if (s->jobs[i].id == 0) j = &s->jobs[i];
    if (!j) return 0;
    memset(j, 0, sizeof *j);
    j->id = s->next_id++;

    const ie_image_view *in = &r->input;
    if (r->task != IE_TASK_PBR_MAPS || in->format != IE_FMT_RGBA8 || !in->data || in->width <= 0 || in->height <= 0) {
        j->state = IE_JOB_FAILED;
        snprintf(j->error, sizeof j->error, "expects IE_TASK_PBR_MAPS with an RGBA8 input");
        return j->id;
    }
    const int w = in->width, h = in->height;
    const bool wrap = r->wrap_edges != 0;
    const float strength = param_float(r, "strength", 2.0f);

    float *height = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
    uint8_t *hout = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    uint8_t *nout = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!height || !hout || !nout) {
        free(height);
        free(hout);
        free(nout);
        j->state = IE_JOB_FAILED;
        snprintf(j->error, sizeof j->error, "out of memory");
        return j->id;
    }
    for (int y = 0; y < h; y++) {
        const uint8_t *row = (const uint8_t *)in->data + (size_t)y * (size_t)in->stride;
        for (int x = 0; x < w; x++) {
            const uint8_t *p = row + (size_t)x * 4;
            float l = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
            height[(size_t)y * (size_t)w + (size_t)x] = l;
            uint8_t g = (uint8_t)lrintf(l * 255.0f);
            uint8_t *o = hout + ((size_t)y * (size_t)w + (size_t)x) * 4;
            o[0] = o[1] = o[2] = g;
            o[3] = 255;
        }
    }
#define H(xx, yy) height[(size_t)wrap_or_clamp((yy), h, wrap) * (size_t)w + (size_t)wrap_or_clamp((xx), w, wrap)]
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float gx = (H(x + 1, y - 1) + 2.0f * H(x + 1, y) + H(x + 1, y + 1)) -
                       (H(x - 1, y - 1) + 2.0f * H(x - 1, y) + H(x - 1, y + 1));
            float gy = (H(x - 1, y + 1) + 2.0f * H(x, y + 1) + H(x + 1, y + 1)) -
                       (H(x - 1, y - 1) + 2.0f * H(x, y - 1) + H(x + 1, y - 1));
            float nx = -gx * strength, ny = gy * strength, nz = 1.0f; /* image y is down */
            float inv = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
            uint8_t *o = nout + ((size_t)y * (size_t)w + (size_t)x) * 4;
            o[0] = (uint8_t)lrintf((nx * inv * 0.5f + 0.5f) * 255.0f);
            o[1] = (uint8_t)lrintf((ny * inv * 0.5f + 0.5f) * 255.0f);
            o[2] = (uint8_t)lrintf((nz * inv * 0.5f + 0.5f) * 255.0f);
            o[3] = 255;
        }
    }
#undef H
    free(height);
    for (int i = 0; i < 2; i++) {
        j->out[i].width = w;
        j->out[i].height = h;
        j->out[i].stride = w * 4;
        j->out[i].format = IE_FMT_RGBA8;
    }
    j->out[0].data = hout;
    j->out[1].data = nout;
    j->state = IE_JOB_DONE; /* synchronous; real providers run on a worker */
    return j->id;
}

static bool estimate(void *sp, const ie_infer_request *r, ie_cost_estimate *out) {
    (void)sp;
    if (!r || !out || out->struct_size < sizeof(ie_cost_estimate)) return false;
    out->amount = 0.0;
    out->currency = NULL;
    out->seconds = (double)r->input.width * (double)r->input.height * 2e-8;
    return true;
}

static job *find_job(session *s, ie_job_id id) {
    for (int i = 0; s && id && i < MAX_JOBS; i++)
        if (s->jobs[i].id == id) return &s->jobs[i];
    return NULL;
}

static bool poll(void *sp, ie_job_id id, ie_job_status *out) {
    job *j = find_job((session *)sp, id);
    if (!j || !out || out->struct_size < sizeof(ie_job_status)) return false;
    out->state = j->state;
    out->progress = j->state == IE_JOB_DONE ? 1.0f : 0.0f;
    out->outputs = j->state == IE_JOB_DONE ? j->out : NULL;
    out->output_count = j->state == IE_JOB_DONE ? 2u : 0u;
    out->error = j->state == IE_JOB_FAILED ? j->error : NULL;
    return true;
}

static void cancel(void *sp, ie_job_id id) {
    job *j = find_job((session *)sp, id);
    if (j && (j->state == IE_JOB_PENDING || j->state == IE_JOB_RUNNING)) j->state = IE_JOB_CANCELLED;
}

static void release(void *sp, ie_job_id id) {
    job *j = find_job((session *)sp, id);
    if (j) free_job(j);
}

static void destroy(void *self) { (void)self; }

static const ie_provider_vtbl VTBL = { sizeof(ie_provider_vtbl),
                                       IE_PLUGIN_API_VERSION,
                                       "classic-maps",
                                       configure,
                                       model_count,
                                       model_info,
                                       session_open,
                                       session_close,
                                       estimate,
                                       submit,
                                       poll,
                                       cancel,
                                       release,
                                       destroy };

IE_PLUGIN_EXPORT bool ie_plugin_entry(uint32_t host_api_version, ie_provider *out) {
    if (host_api_version < 1 || !out) return false;
    out->vtbl = &VTBL;
    out->self = NULL;
    return true;
}
