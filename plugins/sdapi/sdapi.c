/* SPDX-License-Identifier: MIT */
/* Servers for Stable Diffusion and other open-weight models that offer the
 * "sdapi" HTTP interface, on this computer or elsewhere.
 * Source: the interface's published request and answer fields. */
#include "../common/net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_host[256], g_names[2][200], g_ids[2][16] = { "diffusion", "upscaler" };
static bool g_local;

static const char *base(void) { return ip_setting("endpoint", "http://127.0.0.1:7860"); }

static bool configure(char *err, size_t errlen) {
    if (!ie_url_host(base(), g_host, sizeof g_host)) {
        snprintf(err, errlen, "The server address is not valid.");
        return false;
    }
    g_local = ie_url_is_local(base());
    snprintf(g_names[0], sizeof g_names[0], "Diffusion model on %.100s", g_local ? "this computer" : g_host);
    snprintf(g_names[1], sizeof g_names[1], "Upscaler on %.100s", g_local ? "this computer" : g_host);
    return true;
}

static uint32_t model_count(void) { return 2; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i > 1) return false;
    m->id = g_ids[i];
    m->display_name = g_names[i];
    m->license = "set by the model loaded on the server";
    m->task_mask = i ? (uint32_t)IE_TASK_UPSCALE
                     : (uint32_t)(IE_TASK_INPAINT | IE_TASK_OUTPAINT | IE_TASK_FILTER | IE_TASK_TEXT_TO_IMAGE);
    m->caps = (i ? 0u : (uint32_t)(IE_CAP_PROMPT | IE_CAP_SEED)) | (g_local ? 0u : (uint32_t)IE_CAP_DATA_LEAVES);
    m->max_input_size = (int32_t)ip_number(ip_setting("max_size", NULL), i ? 2048.0f : 1024.0f);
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

static bool png_base64(ie_buf *png, bool ok, yyjson_mut_doc *d, yyjson_mut_val *obj, const char *key,
                       yyjson_mut_val *arr) {
    char *s = ok ? ip_base64(png->data, png->len) : NULL;
    ie_buf_free(png);
    if (!s) return false;
    ok = arr ? yyjson_mut_arr_add_strcpy(d, arr, s) : yyjson_mut_obj_add_strcpy(d, obj, key, s);
    free(s);
    return ok;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)model;
    (void)state;
    const ie_image in = ip_input(q);
    const bool text = q->task == IE_TASK_TEXT_TO_IMAGE, up = q->task == IE_TASK_UPSCALE;
    char auth[600];
    ie_buf png, answer;
    memset(&png, 0, sizeof png);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    bool ok = true;
    if (up) {
        ok = png_base64(&png, ip_png_encode(&in, &png), d, o, "image", NULL);
        yyjson_mut_obj_add_int(d, o, "upscaling_resize", q->scale > 1 ? q->scale : 2);
        yyjson_mut_obj_add_str(d, o, "upscaler_1", ip_setting("upscaler", "R-ESRGAN 4x+"));
    } else {
        /* Diffusion models want multiples of 8 and do poorly below 512. */
        const int small = in.w < in.h ? in.w : in.h;
        const double f = small < 512 ? 512.0 / small : 1.0;
        int w = ((int)(in.w * f) + 7) / 8 * 8, h = ((int)(in.h * f) + 7) / 8 * 8;
        if (w > 2048) w = 2048;
        if (h > 2048) h = 2048;
        yyjson_mut_obj_add_str(d, o, "prompt",
                               text || q->task == IE_TASK_FILTER || (q->prompt && q->prompt[0]) ? ip_prompt(q) : "");
        yyjson_mut_obj_add_str(d, o, "negative_prompt", ip_param(q, "negative_prompt", ""));
        yyjson_mut_obj_add_int(d, o, "width", w);
        yyjson_mut_obj_add_int(d, o, "height", h);
        yyjson_mut_obj_add_uint(d, o, "seed", q->seed & 0x7FFFFFFF);
        yyjson_mut_obj_add_int(d, o, "steps", (int)ip_number(ip_setting("steps", NULL), 25.0f));
        yyjson_mut_obj_add_real(d, o, "cfg_scale", (double)ip_number(ip_setting("cfg_scale", NULL), 7.0f));
        yyjson_mut_obj_add_int(d, o, "batch_size", 1);
        yyjson_mut_obj_add_bool(d, o, "tiling", q->wrap_edges != 0);
        if (ip_setting("model", NULL)) {
            yyjson_mut_val *s = yyjson_mut_obj_add_obj(d, o, "override_settings");
            yyjson_mut_obj_add_str(d, s, "sd_model_checkpoint", ip_setting("model", ""));
        }
        if (!text) {
            const float change = q->task == IE_TASK_OUTPAINT ? 0.95f : q->task == IE_TASK_INPAINT ? 0.8f : 0.45f;
            ie_image sent;
            yyjson_mut_obj_add_real(d, o, "denoising_strength", (double)ip_param_f(q, "change", change));
            if ((ok = ie_image_resize(&sent, &in, w, h, false))) {
                ok = png_base64(&png, ip_png_encode(&sent, &png), d, o, NULL,
                                yyjson_mut_obj_add_arr(d, o, "init_images"));
                ie_image_free(&sent);
            }
            if (ok && q->mask.data) {
                uint8_t *m = (uint8_t *)malloc((size_t)w * (size_t)h);
                ok = m && ie_mask_resize(m, w, h, (const uint8_t *)q->mask.data, in.w, in.h);
                ok = ok && png_base64(&png, ip_mask_png(m, w, h, &png), d, o, "mask", NULL);
                free(m);
                yyjson_mut_obj_add_int(d, o, "mask_blur", 4);
                yyjson_mut_obj_add_int(d, o, "inpainting_fill",
                                       1); /* start from the picture: holes are filled already */
                yyjson_mut_obj_add_bool(d, o, "inpaint_full_res", false); /* the host cropped it already */
                yyjson_mut_obj_add_int(d, o, "inpainting_mask_invert", 0);
            }
        }
    }
    if (!ok) {
        yyjson_mut_doc_free(d);
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    const char *path = up ? "/sdapi/v1/extra-single-image" : text ? "/sdapi/v1/txt2img" : "/sdapi/v1/img2img";
    if (!ip_post_json(base(), path, ip_bearer(auth, sizeof auth), d, &answer, err, errlen)) return false;
    yyjson_doc *a = yyjson_read((const char *)answer.data, answer.len, 0);
    yyjson_val *root = yyjson_doc_get_root(a),
               *b = up ? yyjson_obj_get(root, "image") : yyjson_arr_get_first(yyjson_obj_get(root, "images"));
    ie_image back;
    ok = ip_image_from_base64(yyjson_get_str(b), yyjson_get_len(b), &back);
    yyjson_doc_free(a);
    ie_buf_free(&answer);
    if (!ok) {
        snprintf(err, errlen, "The server's answer holds no image.");
        return false;
    }
    if (text || up) {
        out->image[0] = back;
        out->count = 1;
        return true;
    }
    ok = ie_image_resize(&out->image[0], &back, in.w, in.h, false);
    ie_image_free(&back);
    if (!ok) snprintf(err, errlen, "Out of memory.");
    out->count = ok;
    return ok;
}

static const ip_plugin PLUGIN = { "sdapi", configure, model_count, model_info, NULL, NULL, estimate, run, NULL };
IP_DEFINE_PLUGIN(PLUGIN)
