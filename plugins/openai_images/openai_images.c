/* SPDX-License-Identifier: MIT */
/* The OpenAI Images API: OpenAI's own service, and the many servers for open
 * weights that speak the same protocol. Which one it is follows from the
 * address the user entered.
 * Source: OpenAI API reference, "Create image" and "Create image edit". */
#include "../common/net.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OFFICIAL      "api.openai.com"
#define OFFICIAL_BASE "https://" OFFICIAL "/v1"

static char g_host[256], g_model[128], g_label[200];
static bool g_official, g_local;

static const char *base(void) { return ip_setting("endpoint", OFFICIAL_BASE); }

static bool configure(char *err, size_t errlen) {
    if (!ie_url_host(base(), g_host, sizeof g_host)) {
        snprintf(err, errlen, "The server address is not valid.");
        return false;
    }
    /* "dialect" is for a company gateway in front of OpenAI's service. */
    g_official = strcmp(g_host, OFFICIAL) == 0 || strcmp(ip_setting("dialect", ""), "openai") == 0;
    g_local = !g_official && ie_url_is_local(base());
    snprintf(g_model, sizeof g_model, "%s", ip_setting("model", g_official ? "gpt-image-2.6-sunburst" : "default"));
    if (g_official)
        snprintf(g_label, sizeof g_label, "%s", g_model);
    else
        snprintf(g_label, sizeof g_label, "%s on %.60s", g_model, g_host);
    return true;
}

static uint32_t model_count(void) { return 1; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i != 0) return false;
    m->id = g_model;
    m->display_name = g_label;
    m->version = g_model;
    m->task_mask = IE_TASK_INPAINT | IE_TASK_OUTPAINT | IE_TASK_FILTER | IE_TASK_TEXT_TO_IMAGE;
    if (g_official) m->task_mask |= IE_TASK_BG_REMOVE; /* transparent output */
    m->caps = IE_CAP_PROMPT | (g_local ? 0u : (uint32_t)IE_CAP_DATA_LEAVES) | (g_official ? 0u : (uint32_t)IE_CAP_SEED);
    m->kind = g_official ? IE_KIND_HOSTED_CLOSED : g_local ? IE_KIND_LOCAL_OPEN : IE_KIND_HOSTED_OPEN;
    m->license = g_official ? "custom: https://openai.com/policies/service-terms/" : "set by the server's operator";
    m->max_input_size = (int32_t)ip_number(ip_setting("max_size", NULL), g_official ? 2048.0f : 1024.0f);
    m->output_count = 1;
    m->destination = g_local ? NULL : g_host;
    return true;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* A size the server accepts that is at least as large as the image. Edges are
 * multiples of 16. OpenAI also wants 655,360 to 8,294,400 pixels and at most
 * 3:1, which is reached by adding a border. */
static void choose_size(int w, int h, int *fw, int *fh, int *sw, int *sh) {
    *fw = w;
    *fh = h; /* with the border, at the image's scale */
    if (g_official) {
        if (w > h * 3)
            *fh = (w + 2) / 3;
        else if (h > w * 3)
            *fw = (h + 2) / 3;
    }
    double f = 1.0;
    const double area = (double)*fw * *fh, least = g_official ? 1024.0 * 1024.0 : 512.0 * 512.0;
    if (area < least) f = sqrt(least / area);
    *sw = clampi(((int)(*fw * f) + 15) / 16 * 16, 16, 3840);
    *sh = clampi(((int)(*fh * f) + 15) / 16 * 16, 16, 3840);
    if (g_official) {
        while (*sw > *sh * 3) *sh += 16;
        while (*sh > *sw * 3) *sw += 16;
    }
}

static bool estimate(const char *model, const ie_infer_request *q, ie_cost_estimate *out) {
    (void)model;
    if (g_local) return true;
    double price = -1.0;
    if (g_official && strncmp(g_model, "gpt-image-2.6-", 14) == 0) {
        /* About what 1024 x 1024 costs, December 2026; it grows roughly with
         * the square root of the area. The image sent along adds a cent. */
        int fw, fh, sw, sh;
        const char *quality = ip_setting("quality", "medium");
        const double one = strcmp(quality, "low") == 0 ? 0.025 : strcmp(quality, "high") == 0 ? 0.053 : 0.044;
        choose_size(q->input.width, q->input.height, &fw, &fh, &sw, &sh);
        price = one * sqrt((double)sw * sh / (1024.0 * 1024.0)) + (q->task == IE_TASK_TEXT_TO_IMAGE ? 0.0 : 0.01);
    }
    return ip_price(price, out);
}

static bool read_answer(const ie_buf *a, ie_image *out, char *err, size_t errlen) {
    yyjson_doc *d = yyjson_read((const char *)a->data, a->len, 0);
    yyjson_val *b = yyjson_obj_get(yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(d), "data")), "b64_json");
    const bool ok = ip_image_from_base64(yyjson_get_str(b), yyjson_get_len(b), out);
    if (!ok) snprintf(err, errlen, "The server's answer holds no image.");
    yyjson_doc_free(d);
    return ok;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)model;
    (void)state;
    const ie_image in = ip_input(q);
    char auth[600], size[32];
    const char *key = ip_bearer(auth, sizeof auth), *quality = ip_setting("quality", "medium");
    if (g_official && !key) {
        snprintf(err, errlen, "Enter your OpenAI API key in AI > Models and keys first.");
        return false;
    }
    int fw, fh, sw, sh, px = 0, py = 0;
    choose_size(in.w, in.h, &fw, &fh, &sw, &sh);
    snprintf(size, sizeof size, "%dx%d", sw, sh);
    ie_buf answer;
    ie_image back = { 0, 0, NULL };
    bool ok;
    if (q->task == IE_TASK_TEXT_TO_IMAGE) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_doc_set_root(d, o);
        if (g_official || strcmp(g_model, "default") != 0) yyjson_mut_obj_add_str(d, o, "model", g_model);
        yyjson_mut_obj_add_str(d, o, "prompt", ip_prompt(q));
        yyjson_mut_obj_add_str(d, o, "size", size);
        yyjson_mut_obj_add_int(d, o, "n", 1);
        if (g_official) {
            yyjson_mut_obj_add_str(d, o, "quality", quality);
            yyjson_mut_obj_add_str(d, o, "output_format", "png");
        } else {
            yyjson_mut_obj_add_str(d, o, "response_format", "b64_json");
            yyjson_mut_obj_add_uint(d, o, "seed", q->seed);
        }
        ok = ip_post_json(base(), "/images/generations", key, d, &answer, err, errlen);
    } else {
        ie_image wide = { 0, 0, NULL }, sent = { 0, 0, NULL };
        ie_buf png, mask;
        memset(&png, 0, sizeof png);
        memset(&mask, 0, sizeof mask);
        ok = ip_pad(&in, fw, fh, &wide, &px, &py) && ie_image_resize(&sent, &wide, sw, sh, false) &&
             ip_png_encode(&sent, &png);
        if (ok && q->mask.data) {
            /* Here the mask is an image whose transparent part gets replaced. */
            uint8_t *big = (uint8_t *)malloc((size_t)sw * (size_t)sh), *m = (uint8_t *)calloc((size_t)fw, (size_t)fh);
            for (int y = 0; m && y < in.h; y++)
                memcpy(m + (size_t)(y + py) * (size_t)fw + px, (const uint8_t *)q->mask.data + (size_t)y * (size_t)in.w,
                       (size_t)in.w);
            ok = big && m && ie_mask_resize(big, sw, sh, m, fw, fh);
            for (size_t i = 0; ok && i < (size_t)sw * (size_t)sh; i++) sent.px[i * 4 + 3] = big[i] >= 64 ? 0 : 255;
            ok = ok && ip_png_encode(&sent, &mask);
            free(big);
            free(m);
        }
        ip_form f;
        memset(&f, 0, sizeof f);
        if (!ok)
            snprintf(err, errlen, "Out of memory.");
        else {
            if (g_official || strcmp(g_model, "default") != 0) ip_form_text(&f, "model", g_model);
            ip_form_text(&f, "prompt", ip_prompt(q));
            ip_form_text(&f, "size", size);
            ip_form_int(&f, "n", 1);
            if (g_official) {
                ip_form_text(&f, "quality", quality);
                ip_form_text(&f, "output_format", "png");
                if (q->task == IE_TASK_BG_REMOVE) ip_form_text(&f, "background", "transparent");
            } else {
                ip_form_text(&f, "response_format", "b64_json");
                ip_form_int(&f, "seed", (long long)(q->seed & 0x7FFFFFFF));
            }
            ip_form_file(&f, g_official ? "image[]" : "image", "image.png", "image/png", png.data, png.len);
            if (mask.len) ip_form_file(&f, "mask", "mask.png", "image/png", mask.data, mask.len);
            ok = ip_post_form(base(), "/images/edits", key, "application/json", &f, &answer, err, errlen);
        }
        ie_buf_free(&png);
        ie_buf_free(&mask);
        ie_image_free(&wide);
        ie_image_free(&sent);
    }
    if (!ok) return false;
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
    "openai-images", configure, model_count, model_info, NULL, NULL, estimate, run, NULL
};
IP_DEFINE_PLUGIN(PLUGIN)
