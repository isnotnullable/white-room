/* SPDX-License-Identifier: MIT */
/* SeedVR2 through ComfyUI, a program that runs it on this computer or on
 * another one. Sources: ComfyUI's published server routes (docs.comfy.org) and
 * its SeedVR2 workflow templates (MIT), which name the steps used here. */
#include "../common/net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"

#define PORTABLE "http://127.0.0.1:8188"
#define DESKTOP  "http://127.0.0.1:8000"

enum { MAX_MODELS = 32 };
static struct {
    char file[200], name[120];
} g_models[MAX_MODELS];
static uint32_t g_count;
static char g_base[300], g_host[256], g_vae[200];
static bool g_local;

/* ---- what the server has ---- */

static bool is_seedvr2(const char *file) {
    static const char WORD[] = "seedvr2";
    for (; *file; file++) {
        size_t i = 0;
        while (WORD[i] && (file[i] | 0x20) == (WORD[i] | 0x20)) i++;
        if (!WORD[i]) return true;
    }
    return false;
}

/* "seedvr2_3b_int8_convrot.safetensors" becomes "SeedVR2 3B int8 convrot". */
static void name_from_file(const char *file, char *out, size_t cap) {
    const char *base = file, *p;
    for (p = file; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    if (is_seedvr2(base) && (base[0] | 0x20) == 's') base += 7;
    const char *dot = strrchr(base, '.');
    snprintf(out, cap, "SeedVR2%.*s", dot ? (int)(dot - base) : (int)strlen(base), base);
    for (char *c = out; *c; c++) {
        if (*c == '_') *c = ' ';
        if (*c == 'b' && c > out && c[-1] >= '0' && c[-1] <= '9' && (c[1] == '_' || !c[1])) *c = 'B';
    }
}

static bool folder(const char *path, const char *auth, yyjson_doc **d, char *err, size_t errlen) {
    ie_buf a;
    *d = NULL;
    if (!ip_get(g_base, path, auth, 20, &a, err, errlen)) return false;
    *d = yyjson_read((const char *)a.data, a.len, 0);
    ie_buf_free(&a);
    if (yyjson_is_arr(yyjson_doc_get_root(*d))) return true;
    yyjson_doc_free(*d);
    *d = NULL;
    snprintf(err, errlen, "The server at %s is not ComfyUI.", g_host);
    return false;
}

static bool configure(char *err, size_t errlen) {
    char auth[600];
    const char *key = ip_bearer(auth, sizeof auth);
    yyjson_doc *d;
    yyjson_val *v;
    size_t i, max;
    g_count = 0;
    g_vae[0] = 0;
    snprintf(g_base, sizeof g_base, "%s", ip_setting("endpoint", PORTABLE));
    if (!ie_url_host(g_base, g_host, sizeof g_host)) {
        snprintf(err, errlen, "The server address is not valid.");
        return false;
    }
    g_local = ie_url_is_local(g_base);
    if (!folder("/api/models/diffusion_models", key, &d, err, errlen)) {
        /* The desktop app listens on another port than the portable version. */
        char again[400];
        if (strcmp(g_base, PORTABLE) != 0) return false;
        snprintf(g_base, sizeof g_base, "%s", DESKTOP);
        if (!folder("/api/models/diffusion_models", NULL, &d, again, sizeof again)) {
            snprintf(err, errlen, "ComfyUI does not answer. Start it first, or correct the address.");
            return false;
        }
    }
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, v) {
        const char *file = yyjson_get_str(v);
        if (!file || !is_seedvr2(file) || strlen(file) >= sizeof g_models[0].file || g_count == MAX_MODELS) continue;
        snprintf(g_models[g_count].file, sizeof g_models[0].file, "%s", file);
        name_from_file(file, g_models[g_count].name, sizeof g_models[0].name);
        g_count++;
    }
    yyjson_doc_free(d);
    if (!folder("/api/models/vae", key, &d, err, errlen)) return false;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, v) {
        const char *file = yyjson_get_str(v);
        if (!g_vae[0] && file && is_seedvr2(file) && strlen(file) < sizeof g_vae)
            snprintf(g_vae, sizeof g_vae, "%s", file);
    }
    yyjson_doc_free(d);
    if (g_count && g_vae[0]) return true;
    snprintf(
        err, errlen,
        "ComfyUI is running, but does not have SeedVR2 yet. In ComfyUI, open the Template Library, search for SeedVR2, "
        "choose \"Image Upscale\" and download the models it asks for. Then press Look again here.");
    return false;
}

static uint32_t model_count(void) { return g_count; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i >= g_count) return false;
    m->id = g_models[i].file;
    m->display_name = g_models[i].name;
    m->license = "Apache-2.0";
    m->task_mask = IE_TASK_UPSCALE;
    m->caps = IE_CAP_SEED | (g_local ? 0u : (uint32_t)IE_CAP_DATA_LEAVES);
    m->kind = g_local ? IE_KIND_LOCAL_OPEN : IE_KIND_HOSTED_OPEN;
    m->output_count = 1;
    m->destination = g_local ? NULL : g_host;
    return true;
}

static bool estimate(const char *model, const ie_infer_request *q, ie_cost_estimate *out) {
    (void)model;
    (void)q;
    return g_local || ip_price(-1.0, out);
}

/* ---- one picture ---- */

static yyjson_mut_val *step(yyjson_mut_doc *d, const char *id, const char *kind) {
    yyjson_mut_val *o = yyjson_mut_obj_add_obj(d, yyjson_mut_obj_get(yyjson_mut_doc_get_root(d), "prompt"), id);
    yyjson_mut_obj_add_str(d, o, "class_type", kind);
    return yyjson_mut_obj_add_obj(d, o, "inputs");
}

/* Input `name` comes from output `slot` of the step `from`. */
static void wire(yyjson_mut_doc *d, yyjson_mut_val *in, const char *name, const char *from, int slot) {
    yyjson_mut_val *a = yyjson_mut_obj_add_arr(d, in, name);
    yyjson_mut_arr_add_str(d, a, from);
    yyjson_mut_arr_add_int(d, a, slot);
}

/* The steps of the template "Image Upscale: SeedVR2". The strings have to
 * stay until the document has been sent. */
static yyjson_mut_doc *workflow(const char *model, const char *picture, int scale, uint64_t seed) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *in;
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_obj(d, root, "prompt");
    in = step(d, "1", "LoadImage");
    yyjson_mut_obj_add_str(d, in, "image", picture);
    in = step(d, "2", "ResizeImageMaskNode");
    wire(d, in, "input", "1", 0);
    yyjson_mut_obj_add_str(d, in, "resize_type", "scale by multiplier");
    yyjson_mut_obj_add_real(d, in, "resize_type.multiplier", scale);
    yyjson_mut_obj_add_str(d, in, "scale_method", "lanczos");
    in = step(d, "3", "SeedVR2Preprocess");
    wire(d, in, "resized_images", "2", 0);
    in = step(d, "4", "VAELoader");
    yyjson_mut_obj_add_str(d, in, "vae_name", g_vae);
    in = step(d, "5", "UNETLoader");
    yyjson_mut_obj_add_str(d, in, "unet_name", model);
    yyjson_mut_obj_add_str(d, in, "weight_dtype", "default");
    in = step(d, "6", "VAEEncode");
    wire(d, in, "pixels", "3", 0);
    wire(d, in, "vae", "4", 0);
    in = step(d, "7", "SeedVR2Conditioning");
    wire(d, in, "model", "5", 0);
    wire(d, in, "vae_conditioning", "6", 0);
    in = step(d, "8", "KSampler");
    wire(d, in, "model", "5", 0);
    wire(d, in, "positive", "7", 0);
    wire(d, in, "negative", "7", 1);
    wire(d, in, "latent_image", "6", 0);
    yyjson_mut_obj_add_uint(d, in, "seed", seed);
    yyjson_mut_obj_add_int(d, in, "steps", 1);
    yyjson_mut_obj_add_real(d, in, "cfg", 1.0);
    yyjson_mut_obj_add_str(d, in, "sampler_name", "euler");
    yyjson_mut_obj_add_str(d, in, "scheduler", "simple");
    yyjson_mut_obj_add_real(d, in, "denoise", 1.0);
    in = step(d, "9", "VAEDecode");
    wire(d, in, "samples", "8", 0);
    wire(d, in, "vae", "4", 0);
    in = step(d, "10", "SeedVR2PostProcessing");
    wire(d, in, "images", "9", 0);
    wire(d, in, "original_resized_images", "2", 0);
    yyjson_mut_obj_add_str(d, in, "color_correction_method", "lab"); /* keeps the picture's own colours */
    in = step(d, "11", "PreviewImage"); /* a temporary file there, not one in the person's folder */
    wire(d, in, "images", "10", 0);
    return d;
}

static void add_escaped(char *out, size_t cap, const char *key, const char *value) {
    size_t n = strlen(out);
    n += (size_t)snprintf(out + n, cap - n, "%s%s=", n && out[n - 1] != '?' ? "&" : "", key);
    for (const char *p = value ? value : ""; *p && n + 4 < cap; p++) {
        const bool plain = (*p >= '0' && *p <= '9') || ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'z') || *p == '_' ||
                           *p == '-' || *p == '.';
        n += (size_t)snprintf(out + n, cap - n, plain ? "%c" : "%%%02X", plain ? *p : (unsigned char)*p);
    }
}

/* What went wrong, from the messages of a job's status. */
static void failure(yyjson_val *status, char *err, size_t errlen) {
    size_t i, max;
    yyjson_val *m;
    const char *said = NULL;
    yyjson_arr_foreach(yyjson_obj_get(status, "messages"), i, max, m) {
        const char *s = yyjson_get_str(yyjson_obj_get(yyjson_arr_get(m, 1), "exception_message"));
        if (s) said = s;
    }
    snprintf(err, errlen, "ComfyUI could not finish: %.350s", said ? said : "it gave no reason.");
}

static bool fetch(yyjson_val *image, const char *auth, ip_output *out, char *err, size_t errlen) {
    char path[1200] = "/api/view?";
    ie_buf a;
    add_escaped(path, sizeof path, "filename", yyjson_get_str(yyjson_obj_get(image, "filename")));
    add_escaped(path, sizeof path, "subfolder", yyjson_get_str(yyjson_obj_get(image, "subfolder")));
    add_escaped(path, sizeof path, "type", yyjson_get_str(yyjson_obj_get(image, "type")));
    if (!ip_get(g_base, path, auth, 300, &a, err, errlen)) return false;
    const bool ok = ip_image_decode(a.data, a.len, &out->image[0]);
    ie_buf_free(&a);
    out->count = ok;
    if (!ok) snprintf(err, errlen, "ComfyUI's answer holds no image.");
    return ok;
}

/* 1 = waiting or running there, 0 = not, -1 = no answer */
static int in_queue(const char *id, const char *auth) {
    char err[200];
    ie_buf a;
    if (!ip_get(g_base, "/api/queue", auth, 60, &a, err, sizeof err)) return -1;
    char *text = (char *)malloc(a.len + 1);
    int found = -1;
    if (text) {
        memcpy(text, a.data, a.len);
        text[a.len] = 0;
        found = strstr(text, id) != NULL;
        free(text);
    }
    ie_buf_free(&a);
    return found;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)state;
    const ie_image in = ip_input(q);
    char auth[600], id[100] = "", file[64], picture[80], path[160];
    const char *key = ip_bearer(auth, sizeof auth);
    ip_form f;
    ie_buf png, a;
    memset(&f, 0, sizeof f);
    memset(&png, 0, sizeof png);
    if (!ip_png_encode(&in, &png)) {
        ie_buf_free(&png);
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    /* Named after its content, so that jobs do not mix up their pictures. */
    uint64_t sum = 14695981039346656037u;
    for (size_t i = 0; i < png.len; i++) sum = (sum ^ png.data[i]) * 1099511628211u;
    snprintf(file, sizeof file, "whiteroom-%016llx.png", (unsigned long long)sum);
    snprintf(picture, sizeof picture, "%s [temp]", file);
    ip_form_text(&f, "type", "temp");
    ip_form_text(&f, "overwrite", "true");
    ip_form_file(&f, "image", file, "image/png", png.data, png.len);
    ie_buf_free(&png);
    if (!ip_post_form(g_base, "/api/upload/image", key, "application/json", &f, &a, err, errlen)) return false;
    ie_buf_free(&a);

    if (!ip_post_json(g_base, "/api/prompt", key, workflow(model, picture, q->scale > 1 ? q->scale : 2, q->seed), &a,
                      err, errlen))
        return false;
    yyjson_doc *d = yyjson_read((const char *)a.data, a.len, 0);
    const char *s = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "prompt_id"));
    if (s && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == strlen(s))
        snprintf(id, sizeof id, "%s", s);
    yyjson_doc_free(d);
    ie_buf_free(&a);
    if (!id[0]) {
        snprintf(err, errlen, "The server's answer was not understood.");
        return false;
    }

    /* The first run loads several gigabytes, so there is no time limit, but a
     * job the server no longer knows will not finish. */
    snprintf(path, sizeof path, "/api/history/%s", id);
    int lost = 0;
    for (unsigned wait = 250;; wait = wait < 2000 ? wait * 2 : 2000) {
        ie_sleep_ms(wait);
        if (!ip_get(g_base, path, key, 60, &a, err, errlen)) return false;
        d = yyjson_read((const char *)a.data, a.len, 0);
        yyjson_val *job = yyjson_obj_get(yyjson_doc_get_root(d), id);
        yyjson_val *image = yyjson_arr_get_first(
            yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(job, "outputs"), "11"), "images"));
        bool ok = false;
        const bool over = job != NULL;
        if (image)
            ok = fetch(image, key, out, err, errlen);
        else if (job)
            failure(yyjson_obj_get(job, "status"), err, errlen);
        yyjson_doc_free(d);
        ie_buf_free(&a);
        if (over) return ok;
        lost = in_queue(id, key) == 0 ? lost + 1 : 0;
        if (lost == 3) {
            snprintf(err, errlen, "ComfyUI dropped the job. It may have been cancelled there.");
            return false;
        }
    }
}

static const ip_plugin PLUGIN = { "comfyui", configure, model_count, model_info, NULL, NULL, estimate, run, NULL };
IP_DEFINE_PLUGIN(PLUGIN)
