/* SPDX-License-Identifier: MIT */
/* Google's Gemini image models. They take no mask: the mask goes along as a
 * second picture with an instruction, and the host puts back every pixel
 * outside it.
 * Source: Gemini API documentation, "Image generation". */
#include "../common/net.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_BASE "https://generativelanguage.googleapis.com/v1"

static char g_host[256], g_model[128];

static const char *base(void) { return ip_setting("endpoint", DEFAULT_BASE); }

static bool configure(char *err, size_t errlen) {
    snprintf(g_model, sizeof g_model, "%s", ip_setting("model", "gemini-3.1-flash-image"));
    for (const char *p = g_model; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-._", *p))) {
            snprintf(err, errlen, "The model name is not valid.");
            return false;
        }
    if (ie_url_host(base(), g_host, sizeof g_host)) return true;
    snprintf(err, errlen, "The server address is not valid.");
    return false;
}

static uint32_t model_count(void) { return 1; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i != 0) return false;
    m->id = m->display_name = m->version = g_model;
    m->task_mask = IE_TASK_INPAINT | IE_TASK_OUTPAINT | IE_TASK_FILTER | IE_TASK_TEXT_TO_IMAGE;
    m->caps = IE_CAP_PROMPT | IE_CAP_DATA_LEAVES;
    m->kind = IE_KIND_HOSTED_CLOSED;
    m->license = "custom: https://ai.google.dev/gemini-api/terms";
    m->max_input_size = 2048;
    m->output_count = 1;
    m->destination = g_host;
    return true;
}

/* The picture comes back in one of these shapes, so the input gets a border
 * that brings it to the nearest one. */
static const char *choose_shape(int w, int h, int *fw, int *fh, const char **size) {
    static const struct {
        const char *name;
        int w, h;
    } R[] = { { "1:1", 1, 1 }, { "2:3", 2, 3 }, { "3:2", 3, 2 },   { "3:4", 3, 4 },   { "4:3", 4, 3 },
              { "4:5", 4, 5 }, { "5:4", 5, 4 }, { "9:16", 9, 16 }, { "16:9", 16, 9 }, { "21:9", 21, 9 },
              { "1:4", 1, 4 }, { "4:1", 4, 1 }, { "1:8", 1, 8 },   { "8:1", 8, 1 } };
    size_t best = 0;
    double least = 1e9;
    /* The extreme shapes only exist in the 3.1 models. */
    const size_t n = strncmp(g_model, "gemini-3.1-", 11) == 0 ? sizeof R / sizeof R[0] : 10;
    for (size_t i = 0; i < n; i++) {
        const double d = fabs(log((double)w * R[i].h / ((double)h * R[i].w)));
        if (d < least - 1e-9) {
            least = d;
            best = i;
        }
    }
    *fw = w;
    *fh = h;
    if ((double)w * R[best].h > (double)h * R[best].w)
        *fh = (int)ceil((double)w * R[best].h / R[best].w);
    else
        *fw = (int)ceil((double)h * R[best].w / R[best].h);
    const bool lite = strstr(g_model, "lite") || strstr(g_model, "2.5");
    *size = !lite && sqrt((double)*fw * *fh) > 1200.0 ? "2K" : "1K";
    return R[best].name;
}

static bool estimate(const char *model, const ie_infer_request *q, ie_cost_estimate *out) {
    (void)model;
    int fw, fh;
    const char *size;
    choose_shape(q->input.width, q->input.height, &fw, &fh, &size);
    double price = -1.0; /* list prices, autumn 2026 */
    if (strcmp(g_model, "gemini-3.1-flash-image") == 0)
        price = size[0] == '2' ? 0.102 : 0.068;
    else if (strcmp(g_model, "gemini-3.1-flash-lite-image") == 0)
        price = 0.034;
    return ip_price(price, out);
}

static void add_text(yyjson_mut_doc *d, yyjson_mut_val *parts, const char *text) {
    yyjson_mut_obj_add_strcpy(d, yyjson_mut_arr_add_obj(d, parts), "text", text);
}

static bool add_image(yyjson_mut_doc *d, yyjson_mut_val *parts, ie_buf *png) {
    char *b64 = png->len ? ip_base64(png->data, png->len) : NULL;
    ie_buf_free(png);
    if (!b64) return false;
    yyjson_mut_val *o = yyjson_mut_obj_add_obj(d, yyjson_mut_arr_add_obj(d, parts), "inline_data");
    yyjson_mut_obj_add_str(d, o, "mime_type", "image/png");
    const bool ok = yyjson_mut_obj_add_strcpy(d, o, "data", b64);
    free(b64);
    return ok;
}

static bool read_answer(const ie_buf *a, ie_image *out, char *err, size_t errlen) {
    yyjson_doc *d = yyjson_read((const char *)a->data, a->len, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *cand = yyjson_arr_get_first(yyjson_obj_get(root, "candidates")), *part;
    yyjson_val *parts = yyjson_obj_get(yyjson_obj_get(cand, "content"), "parts");
    const char *said = NULL;
    size_t i, max;
    bool ok = false;
    yyjson_arr_foreach(parts, i, max, part) {
        if (yyjson_get_bool(yyjson_obj_get(part, "thought"))) continue;
        yyjson_val *in = yyjson_obj_get(part, "inlineData");
        if (!in) in = yyjson_obj_get(part, "inline_data");
        yyjson_val *data = yyjson_obj_get(in, "data");
        if (data && (ok = ip_image_from_base64(yyjson_get_str(data), yyjson_get_len(data), out))) break;
        if (yyjson_get_str(yyjson_obj_get(part, "text"))) said = yyjson_get_str(yyjson_obj_get(part, "text"));
    }
    if (!ok) {
        if (!said) said = yyjson_get_str(yyjson_obj_get(cand, "finishReason"));
        if (!said) said = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(root, "promptFeedback"), "blockReason"));
        snprintf(err, errlen, "The model answered without an image%s%.300s", said ? ": " : ".", said ? said : "");
    }
    yyjson_doc_free(d);
    return ok;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)model;
    (void)state;
    const ie_image in = ip_input(q);
    const char *key = ip_setting("api_key", NULL), *size;
    char auth[600], path[200], text[4600];
    if (!key) {
        snprintf(err, errlen, "Enter your Google API key in AI > Models and keys first.");
        return false;
    }
    snprintf(auth, sizeof auth, "x-goog-api-key: %s", key);
    snprintf(path, sizeof path, "/models/%s:generateContent", g_model);
    int fw, fh, px = 0, py = 0;
    const char *shape = choose_shape(in.w, in.h, &fw, &fh, &size);

    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_val *content = yyjson_mut_arr_add_obj(d, yyjson_mut_obj_add_arr(d, root, "contents"));
    yyjson_mut_obj_add_str(d, content, "role", "user");
    yyjson_mut_val *parts = yyjson_mut_obj_add_arr(d, content, "parts");
    bool ok = true;
    if (q->task == IE_TASK_TEXT_TO_IMAGE)
        add_text(d, parts, ip_prompt(q));
    else {
        const bool masked = q->mask.data != NULL;
        snprintf(
            text, sizeof text,
            masked
                ? "Edit the first image. The second image is a mask of the same size: change only the area that is white in the mask, and keep everything else, "
                  "including framing and size, exactly as it is. Do not draw the mask. What to do in the white area: %.4000s"
                : "Edit this image and keep its framing and size exactly as they are. %.4000s",
            ip_prompt(q));
        add_text(d, parts, text);
        ie_image wide = { 0, 0, NULL };
        ie_buf png;
        ok = ip_pad(&in, fw, fh, &wide, &px, &py) && ip_png_encode(&wide, &png) && add_image(d, parts, &png);
        ie_image_free(&wide);
        if (ok && masked) {
            uint8_t *m = (uint8_t *)calloc((size_t)fw, (size_t)fh);
            for (int y = 0; m && y < in.h; y++)
                memcpy(m + (size_t)(y + py) * (size_t)fw + px, (const uint8_t *)q->mask.data + (size_t)y * (size_t)in.w,
                       (size_t)in.w);
            ok = m && ip_mask_png(m, fw, fh, &png) && add_image(d, parts, &png);
            free(m);
        }
    }
    yyjson_mut_val *cfg = yyjson_mut_obj_add_obj(d, root, "generationConfig");
    yyjson_mut_arr_add_str(d, yyjson_mut_obj_add_arr(d, cfg, "responseModalities"), "IMAGE");
    yyjson_mut_val *shape_o = yyjson_mut_obj_add_obj(d, yyjson_mut_obj_add_obj(d, cfg, "responseFormat"), "image");
    yyjson_mut_obj_add_str(d, shape_o, "aspectRatio", shape);
    yyjson_mut_obj_add_str(d, shape_o, "imageSize", size);
    if (!ok) {
        yyjson_mut_doc_free(d);
        snprintf(err, errlen, "Out of memory.");
        return false;
    }

    ie_buf answer;
    ie_image back = { 0, 0, NULL };
    if (!ip_post_json(base(), path, auth, d, &answer, err, errlen)) return false;
    ok = read_answer(&answer, &back, err, errlen);
    ie_buf_free(&answer);
    if (ok && q->task == IE_TASK_TEXT_TO_IMAGE) {
        out->image[0] = back;
        out->count = 1;
        return true;
    }
    if (ok) {
        ok = ip_unpad(&back, fw, fh, px, py, in.w, in.h, &out->image[0]);
        if (!ok) snprintf(err, errlen, "Out of memory.");
        out->count = ok;
    }
    ie_image_free(&back);
    return ok;
}

static const ip_plugin PLUGIN = {
    "google-images", configure, model_count, model_info, NULL, NULL, estimate, run, NULL
};
IP_DEFINE_PLUGIN(PLUGIN)
