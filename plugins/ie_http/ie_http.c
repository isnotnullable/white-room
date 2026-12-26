/* SPDX-License-Identifier: MIT */
/* This project's own protocol for a model server, see docs/AI_SERVER.md. */
#include "../common/net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"

static const struct {
    const char *name;
    uint32_t bit;
} TASKS[] = { { "inpaint", IE_TASK_INPAINT },   { "outpaint", IE_TASK_OUTPAINT },
              { "upscale", IE_TASK_UPSCALE },   { "seamless", IE_TASK_SEAMLESS },
              { "pbr_maps", IE_TASK_PBR_MAPS }, { "background_removal", IE_TASK_BG_REMOVE },
              { "depth", IE_TASK_DEPTH },       { "text_to_image", IE_TASK_TEXT_TO_IMAGE },
              { "edit", IE_TASK_FILTER } };
static const char *const CHANNELS[] = { "height", "normal", "roughness", "metallic", "ambient_occlusion", "albedo" };

enum { MAX_MODELS = 64 };
static struct {
    char id[128], name[160], license[160], version[64];
    uint32_t tasks, caps;
    int max, scale;
    double price;
} g_models[MAX_MODELS];
static uint32_t g_count;
static char g_host[256];
static bool g_local;

static const char *base(void) { return ip_setting("endpoint", "http://127.0.0.1:8910"); }

static void copy(char *out, size_t cap, yyjson_val *o, const char *key, const char *def) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, key));
    snprintf(out, cap, "%s", s ? s : def ? def : "");
}

static bool configure(char *err, size_t errlen) {
    char auth[600];
    ie_buf a;
    g_count = 0;
    if (!ie_url_host(base(), g_host, sizeof g_host)) {
        snprintf(err, errlen, "The server address is not valid.");
        return false;
    }
    g_local = ie_url_is_local(base());
    if (!ip_get(base(), "/ie/v1/models", ip_bearer(auth, sizeof auth), 20, &a, err, errlen)) return false;
    yyjson_doc *d = yyjson_read((const char *)a.data, a.len, 0);
    yyjson_val *m, *t, *list = yyjson_obj_get(yyjson_doc_get_root(d), "models");
    size_t i, max, j, jmax;
    yyjson_arr_foreach(list, i, max, m) {
        if (g_count == MAX_MODELS) break;
        copy(g_models[g_count].id, sizeof g_models[0].id, m, "id", "");
        copy(g_models[g_count].name, sizeof g_models[0].name, m, "name", yyjson_get_str(yyjson_obj_get(m, "id")));
        copy(g_models[g_count].license, sizeof g_models[0].license, m, "license", "not stated by the server");
        copy(g_models[g_count].version, sizeof g_models[0].version, m, "version", "");
        g_models[g_count].tasks = 0;
        yyjson_arr_foreach(yyjson_obj_get(m, "tasks"), j, jmax,
                           t) for (size_t k = 0; k < sizeof TASKS / sizeof TASKS[0];
                                   k++) if (yyjson_equals_str(t, TASKS[k].name)) g_models[g_count]
            .tasks |= TASKS[k].bit;
        g_models[g_count].caps = (yyjson_get_bool(yyjson_obj_get(m, "prompt")) ? (uint32_t)IE_CAP_PROMPT : 0u) |
                                 (yyjson_get_bool(yyjson_obj_get(m, "seed")) ? (uint32_t)IE_CAP_SEED : 0u) |
                                 (yyjson_get_bool(yyjson_obj_get(m, "wrap")) ? (uint32_t)IE_CAP_WRAP : 0u);
        g_models[g_count].max = yyjson_get_int(yyjson_obj_get(m, "max_size"));
        g_models[g_count].scale = yyjson_get_int(yyjson_obj_get(m, "scale"));
        yyjson_val *p = yyjson_obj_get(m, "price_usd");
        g_models[g_count].price = yyjson_is_num(p) ? yyjson_get_num(p) : -1.0;
        if (g_models[g_count].id[0] && g_models[g_count].tasks) g_count++;
    }
    const bool ok = list != NULL;
    yyjson_doc_free(d);
    ie_buf_free(&a);
    if (!ok) snprintf(err, errlen, "The server at %s does not speak this protocol.", g_host);
    return ok;
}

static uint32_t model_count(void) { return g_count; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i >= g_count) return false;
    m->id = g_models[i].id;
    m->display_name = g_models[i].name;
    m->license = g_models[i].license;
    m->version = g_models[i].version;
    m->task_mask = g_models[i].tasks;
    m->caps = g_models[i].caps | (g_local ? 0u : (uint32_t)IE_CAP_DATA_LEAVES);
    m->max_input_size = g_models[i].max;
    m->native_scale = g_models[i].scale;
    m->kind = g_local ? IE_KIND_LOCAL_OPEN : IE_KIND_HOSTED_OPEN;
    m->output_count = 1;
    m->destination = g_local ? NULL : g_host;
    return true;
}

static int find(const char *id) {
    for (uint32_t i = 0; i < g_count; i++)
        if (strcmp(g_models[i].id, id) == 0) return (int)i;
    return -1;
}

static bool estimate(const char *model, const ie_infer_request *q, ie_cost_estimate *out) {
    (void)q;
    const int i = find(model);
    return g_local || (i >= 0 && ip_price(g_models[i].price, out));
}

static bool read_outputs(yyjson_val *list, ip_output *out) {
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(list, i, max, o) {
        if (out->count == IP_MAX_OUT) break;
        yyjson_val *png = yyjson_obj_get(o, "png");
        if (!ip_image_from_base64(yyjson_get_str(png), yyjson_get_len(png), &out->image[out->count])) return false;
        out->channel[out->count] = out->count;
        for (uint32_t c = 0; c < 6; c++)
            if (yyjson_equals_str(yyjson_obj_get(o, "channel"), CHANNELS[c])) out->channel[out->count] = c;
        out->count++;
    }
    return out->count > 0;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)state;
    const ie_image in = ip_input(q);
    char auth[600];
    const char *key = ip_bearer(auth, sizeof auth), *task = "";
    ip_form f;
    ie_buf png;
    bool ok = true;
    memset(&f, 0, sizeof f);
    memset(&png, 0, sizeof png);
    for (size_t k = 0; k < sizeof TASKS / sizeof TASKS[0]; k++)
        if ((uint32_t)q->task == TASKS[k].bit) task = TASKS[k].name;
    ip_form_text(&f, "model", model);
    ip_form_text(&f, "task", task);
    if (q->prompt) ip_form_text(&f, "prompt", q->prompt);
    ip_form_int(&f, "seed", (long long)(q->seed & 0x7FFFFFFF));
    ip_form_int(&f, "scale", q->scale);
    ip_form_int(&f, "wrap", q->wrap_edges != 0);
    ip_form_int(&f, "width", in.w);
    ip_form_int(&f, "height", in.h);
    for (uint32_t i = 0; i < q->param_count; i++) {
        char name[80];
        if (strpbrk(q->params[i].key, "\"\r\n")) continue;
        snprintf(name, sizeof name, "param.%.70s", q->params[i].key);
        ip_form_text(&f, name, q->params[i].value);
    }
    if (in.px) {
        if ((ok = ip_png_encode(&in, &png))) ip_form_file(&f, "image", "image.png", "image/png", png.data, png.len);
        ie_buf_free(&png);
    }
    if (ok && q->mask.data) {
        if ((ok = ip_mask_png((const uint8_t *)q->mask.data, in.w, in.h, &png)))
            ip_form_file(&f, "mask", "mask.png", "image/png", png.data, png.len);
        ie_buf_free(&png);
    }
    if (!ok) {
        ie_buf_free(&f.b);
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    ie_buf a;
    if (!ip_post_form(base(), "/ie/v1/jobs", key, "application/json", &f, &a, err, errlen)) return false;
    /* A slow server may answer with a job number first. */
    for (unsigned wait = 250;; wait = wait < 4000 ? wait * 2 : 4000) {
        yyjson_doc *d = yyjson_read((const char *)a.data, a.len, 0);
        yyjson_val *root = yyjson_doc_get_root(d), *outputs = yyjson_obj_get(root, "outputs");
        char path[200];
        const char *id = yyjson_get_str(yyjson_obj_get(root, "id")),
                   *failed = yyjson_get_str(yyjson_obj_get(root, "error"));
        bool more = false;
        if (outputs) {
            if (!(ok = read_outputs(outputs, out))) snprintf(err, errlen, "The server's answer holds no image.");
        } else if (failed) {
            ok = false;
            snprintf(err, errlen, "The server reported an error: %.300s", failed);
        } else if (id && id[0] &&
                   strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == strlen(id)) {
            more = true;
            snprintf(path, sizeof path, "/ie/v1/jobs/%.150s", id);
        } else {
            ok = false;
            snprintf(err, errlen, "The server's answer was not understood.");
        }
        yyjson_doc_free(d);
        ie_buf_free(&a);
        if (!more) return ok;
        ie_sleep_ms(wait);
        if (!ip_get(base(), path, key, 60, &a, err, errlen)) return false;
    }
}

static const ip_plugin PLUGIN = { "ie-http", configure, model_count, model_info, NULL, NULL, estimate, run, NULL };
IP_DEFINE_PLUGIN(PLUGIN)
