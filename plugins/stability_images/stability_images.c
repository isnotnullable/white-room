/* SPDX-License-Identifier: MIT */
/* Stability AI's hosted image services: inpainting with a real mask, 4x
 * upscaling and background removal.
 * Sources: Stability AI API reference (v2beta) and the parameter tables for
 * the same services in the Amazon Bedrock user guide. */
#include "../common/net.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_BASE "https://api.stability.ai"

static const struct {
    const char *id, *name, *path;
    uint32_t tasks, caps;
    int max, scale;
    double price;
} MODELS[] = {
    { "inpaint", "Stable Image Inpaint", "/v2beta/stable-image/edit/inpaint", IE_TASK_INPAINT | IE_TASK_OUTPAINT,
      IE_CAP_PROMPT | IE_CAP_SEED, 2048, 0, 0.05 },
    { "upscale-fast", "Stable Fast Upscaler", "/v2beta/stable-image/upscale/fast", IE_TASK_UPSCALE, 0, 1024, 4, 0.02 },
    { "remove-background", "Stable Image Remove Background", "/v2beta/stable-image/edit/remove-background",
      IE_TASK_BG_REMOVE, 0, 2048, 0, 0.05 },
    { "core", "Stable Image Core", "/v2beta/stable-image/generate/core", IE_TASK_TEXT_TO_IMAGE,
      IE_CAP_PROMPT | IE_CAP_SEED, 0, 0, 0.03 },
};
enum { MODEL_COUNT = sizeof MODELS / sizeof MODELS[0] };

static char g_host[256];
static const char *base(void) { return ip_setting("endpoint", DEFAULT_BASE); }

static bool configure(char *err, size_t errlen) {
    if (ie_url_host(base(), g_host, sizeof g_host)) return true;
    snprintf(err, errlen, "The server address is not valid.");
    return false;
}

static uint32_t model_count(void) { return MODEL_COUNT; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i >= MODEL_COUNT) return false;
    m->id = MODELS[i].id;
    m->display_name = MODELS[i].name;
    m->license = "custom: https://stability.ai/terms-of-service";
    m->task_mask = MODELS[i].tasks;
    m->caps = MODELS[i].caps | IE_CAP_DATA_LEAVES;
    m->max_input_size = MODELS[i].max;
    m->native_scale = MODELS[i].scale;
    m->kind = IE_KIND_HOSTED_CLOSED;
    m->output_count = 1;
    m->destination = g_host;
    return true;
}

static int find(const char *id) {
    for (int i = 0; i < MODEL_COUNT; i++)
        if (strcmp(MODELS[i].id, id) == 0) return i;
    return -1;
}

static bool estimate(const char *model, const ie_infer_request *q, ie_cost_estimate *out) {
    (void)q;
    const int i = find(model);
    return i >= 0 && ip_price(MODELS[i].price, out); /* list prices, 2026 */
}

static const char *shape_name(int w, int h) {
    static const struct {
        const char *name;
        double r;
    } R[] = { { "1:1", 1.0 }, { "16:9", 16.0 / 9 }, { "21:9", 21.0 / 9 }, { "2:3", 2.0 / 3 },  { "3:2", 1.5 },
              { "4:5", 0.8 }, { "5:4", 1.25 },      { "9:16", 9.0 / 16 }, { "9:21", 9.0 / 21 } };
    size_t best = 0;
    for (size_t i = 1; i < sizeof R / sizeof R[0]; i++)
        if (fabs(log((double)w / h / R[i].r)) < fabs(log((double)w / h / R[best].r))) best = i;
    return R[best].name;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)state;
    const int k = find(model);
    const ie_image in = ip_input(q);
    char auth[600];
    const char *key = ip_bearer(auth, sizeof auth);
    if (k < 0) {
        snprintf(err, errlen, "Unknown model.");
        return false;
    }
    if (!key) {
        snprintf(err, errlen, "Enter your Stability AI API key in AI > Models and keys first.");
        return false;
    }
    ip_form f;
    memset(&f, 0, sizeof f);
    const bool text = q->task == IE_TASK_TEXT_TO_IMAGE;
    const int scale = MODELS[k].scale > 0 ? MODELS[k].scale : 1;
    int fw = in.w, fh = in.h, px = 0, py = 0;
    bool ok = true;
    if (!text) {
        /* Sides of at least 64 pixels and, except for upscaling, at most 2.5:1. */
        if (fw < 64) fw = 64;
        if (fh < 64) fh = 64;
        if (scale == 1 && fw * 2 > fh * 5) fh = (fw * 2 + 4) / 5;
        if (scale == 1 && fh * 2 > fw * 5) fw = (fh * 2 + 4) / 5;
        ie_image wide;
        ie_buf png;
        memset(&png, 0, sizeof png);
        if ((ok = ip_pad(&in, fw, fh, &wide, &px, &py))) {
            if ((ok = ip_png_encode(&wide, &png)))
                ip_form_file(&f, "image", "image.png", "image/png", png.data, png.len);
            ie_buf_free(&png);
            ie_image_free(&wide);
        }
        if (ok && q->mask.data) {
            uint8_t *m = (uint8_t *)calloc((size_t)fw, (size_t)fh);
            for (int y = 0; m && y < in.h; y++)
                memcpy(m + (size_t)(y + py) * (size_t)fw + px, (const uint8_t *)q->mask.data + (size_t)y * (size_t)in.w,
                       (size_t)in.w);
            if ((ok = m && ip_mask_png(m, fw, fh, &png)))
                ip_form_file(&f, "mask", "mask.png", "image/png", png.data, png.len);
            ie_buf_free(&png);
            free(m);
        }
    }
    if (MODELS[k].caps & IE_CAP_PROMPT) {
        ip_form_text(&f, "prompt", ip_prompt(q));
        ip_form_int(&f, "seed", (long long)(q->seed % 4294967295u));
    }
    if (text) ip_form_text(&f, "aspect_ratio", shape_name(in.w, in.h));
    ip_form_text(&f, "output_format", "png");
    if (!ok) {
        ie_buf_free(&f.b);
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    ie_buf answer;
    if (!ip_post_form(base(), MODELS[k].path, key, "image/*", &f, &answer, err, errlen)) return false;
    ie_image back;
    ok = ip_image_decode(answer.data, answer.len, &back);
    ie_buf_free(&answer);
    if (!ok) {
        snprintf(err, errlen, "The server's answer holds no image.");
        return false;
    }
    if (text) {
        out->image[0] = back;
        out->count = 1;
        return true;
    }
    ok = ip_unpad(&back, fw * scale, fh * scale, px * scale, py * scale, in.w * scale, in.h * scale, &out->image[0]);
    ie_image_free(&back);
    if (!ok) snprintf(err, errlen, "Out of memory.");
    out->count = ok;
    return ok;
}

static const ip_plugin PLUGIN = { "stability-images", configure, model_count, model_info, NULL, NULL,
                                  estimate,           run,       NULL };
IP_DEFINE_PLUGIN(PLUGIN)
