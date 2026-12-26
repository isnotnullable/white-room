/* SPDX-License-Identifier: MIT */
/* Classic image processing behind the provider interface, so every texture
 * tool works before any model is installed.
 *
 * Normal maps use the OpenGL convention (+Y up) unless "directx" is set.
 * Sources: Sobel operator; Rec. 709 luma; ambient occlusion approximated as
 * height below the local average (unsharp masking of depth, Luft et al. 2006). */
#include "../common/provider.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *id, *name;
    uint32_t tasks, caps;
} MODELS[] = {
    { "classic-pbr", "Classic map generator (no AI)", IE_TASK_PBR_MAPS, IE_CAP_SEED | IE_CAP_WRAP },
    { "classic-seamless", "Classic edge blend (no AI)", IE_TASK_SEAMLESS, IE_CAP_SEED | IE_CAP_WRAP },
    { "classic-fill", "Smooth colour fill (no AI)", IE_TASK_INPAINT | IE_TASK_OUTPAINT, IE_CAP_SEED | IE_CAP_MASK },
    { "classic-upscale", "Smooth resize (no AI)", IE_TASK_UPSCALE, IE_CAP_SEED | IE_CAP_WRAP },
};
enum { MODEL_COUNT = sizeof MODELS / sizeof MODELS[0] };

static uint32_t model_count(void) { return MODEL_COUNT; }

static bool model_info(uint32_t i, ie_model_info *m) {
    if (i >= MODEL_COUNT) return false;
    m->id = MODELS[i].id;
    m->display_name = MODELS[i].name;
    m->license = "MIT";
    m->task_mask = MODELS[i].tasks;
    m->caps = MODELS[i].caps;
    m->output_count = MODELS[i].tasks == IE_TASK_PBR_MAPS ? 5 : 1;
    m->kind = IE_KIND_LOCAL_OPEN;
    m->version = "1";
    return true;
}

static int place(int v, int n, bool wrap) {
    if (wrap) {
        v %= n;
        return v < 0 ? v + n : v;
    }
    return v < 0 ? 0 : v >= n ? n - 1 : v;
}
static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* Three box blurs come close to a Gaussian. */
static bool blur(float *dst, const float *src, int w, int h, int r, bool wrap) {
    const int m = w > h ? w : h;
    float *line = (float *)malloc((size_t)m * sizeof(float));
    if (!line) return false;
    memmove(dst, src, (size_t)w * (size_t)h * sizeof(float));
    for (int pass = 0; pass < 6; pass++) {
        const bool across = pass % 2 == 0;
        const int n = across ? w : h, lines = across ? h : w;
        const size_t step = across ? 1 : (size_t)w, next = across ? (size_t)w : 1;
        for (int l = 0; l < lines; l++) {
            float *p = dst + (size_t)l * next;
            double sum = 0.0;
            for (int i = 0; i < n; i++) line[i] = p[(size_t)i * step];
            for (int i = -r; i <= r; i++) sum += line[place(i, n, wrap)];
            for (int i = 0; i < n; i++) {
                p[(size_t)i * step] = (float)(sum / (2 * r + 1));
                sum += line[place(i + r + 1, n, wrap)] - line[place(i - r, n, wrap)];
            }
        }
    }
    free(line);
    return true;
}

static void put(ie_image *im, size_t i, float r, float g, float b) {
    im->px[i * 4] = (uint8_t)lrintf(clamp01(r) * 255.0f);
    im->px[i * 4 + 1] = (uint8_t)lrintf(clamp01(g) * 255.0f);
    im->px[i * 4 + 2] = (uint8_t)lrintf(clamp01(b) * 255.0f);
    im->px[i * 4 + 3] = 255;
}

static bool pbr(const ie_infer_request *q, ip_output *out) {
    const ie_image in = ip_input(q);
    const int w = in.w, h = in.h, small = w < h ? w : h;
    const size_t n = (size_t)w * (size_t)h;
    const bool wrap = q->wrap_edges != 0, invert = ip_param_f(q, "invert_height", 0) != 0,
               dx = ip_param_f(q, "directx", 0) != 0;
    const float strength = ip_param_f(q, "strength", 2.0f), rough = ip_param_f(q, "roughness", 0.7f),
                metal = ip_param_f(q, "metallic", 0.0f);
    float *lum = (float *)malloc(n * sizeof(float)), *low = (float *)malloc(n * sizeof(float)),
          *hgt = (float *)malloc(n * sizeof(float));
    bool ok = lum && low && hgt;
    for (uint32_t i = 0; ok && i < 5; i++) {
        ok = ie_image_alloc(&out->image[i], w, h);
        if (ok) {
            out->channel[i] = i;
            out->count++;
        }
    }
    if (ok) {
        for (size_t i = 0; i < n; i++) {
            const uint8_t *p = in.px + i * 4;
            lum[i] = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
            if (invert) lum[i] = 1.0f - lum[i];
        }
        /* Large, soft brightness changes are usually lighting, not shape. */
        ok = blur(low, lum, w, h, small / 8 > 0 ? small / 8 : 1, wrap);
    }
    if (ok) {
        for (size_t i = 0; i < n; i++) hgt[i] = clamp01(0.5f + (lum[i] - low[i]) + (low[i] - 0.5f) * 0.25f);
        ok = blur(low, hgt, w, h, small / 64 > 1 ? small / 64 : 2, wrap);
    }
#define H(xx, yy) hgt[(size_t)place((yy), h, wrap) * (size_t)w + (size_t)place((xx), w, wrap)]
    for (int y = 0; ok && y < h; y++)
        for (int x = 0; x < w; x++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)x;
            const float gx = H(x + 1, y - 1) + 2.0f * H(x + 1, y) + H(x + 1, y + 1) - H(x - 1, y - 1) -
                             2.0f * H(x - 1, y) - H(x - 1, y + 1);
            const float gy = H(x - 1, y + 1) + 2.0f * H(x, y + 1) + H(x + 1, y + 1) - H(x - 1, y - 1) -
                             2.0f * H(x, y - 1) - H(x + 1, y - 1);
            const float nx = -gx * strength, ny = (dx ? -gy : gy) * strength; /* image y points down */
            const float inv = 0.5f / sqrtf(nx * nx + ny * ny + 1.0f);
            const float v = hgt[i], detail = v - low[i];
            put(&out->image[IE_PBR_HEIGHT], i, v, v, v);
            put(&out->image[IE_PBR_NORMAL], i, nx * inv + 0.5f, ny * inv + 0.5f, inv + 0.5f);
            const float ro = rough - detail * 0.6f; /* raised parts are worn smoother */
            put(&out->image[IE_PBR_ROUGHNESS], i, ro, ro, ro);
            put(&out->image[IE_PBR_METALLIC], i, metal, metal, metal); /* cannot be told from colour */
            const float ao = 1.0f - clamp01(-detail * 3.0f) * 0.8f;
            put(&out->image[IE_PBR_AO], i, ao, ao, ao);
        }
#undef H
    free(lum);
    free(low);
    free(hgt);
    return ok;
}

/* Near each border, fade into a copy shifted by half the size. That copy is
 * continuous across the border, and its own seam lies in the middle, where it
 * is fully faded out. Doing one axis after the other hides both seams. */
static bool blend_edges(const ie_image *src, bool across, float band, ie_image *dst) {
    const int w = src->w, h = src->h, n = across ? w : h;
    ie_image half;
    if (!ie_image_roll(&half, src, across ? w / 2 : 0, across ? 0 : h / 2)) return false;
    const bool ok = ie_image_copy(dst, src);
    for (int y = 0; ok && y < h; y++)
        for (int x = 0; x < w; x++) {
            const int at = across ? x : y;
            float t = 1.0f - (float)(at < n - 1 - at ? at : n - 1 - at) / (band * (float)n);
            if (t <= 0.0f) continue;
            t = t * t * (3.0f - 2.0f * t);
            const size_t i = ((size_t)y * (size_t)w + (size_t)x) * 4;
            for (size_t c = 0; c < 4; c++)
                dst->px[i + c] = (uint8_t)lrintf((float)src->px[i + c] +
                                                 ((float)half.px[i + c] - (float)src->px[i + c]) * t);
        }
    ie_image_free(&half);
    return ok;
}

static bool run(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)state;
    const ie_image in = ip_input(q);
    bool ok = false;
    if (strcmp(model, "classic-pbr") == 0)
        ok = pbr(q, out);
    else if (strcmp(model, "classic-fill") == 0) {
        if ((ok = ie_image_copy(&out->image[0], &in))) {
            out->count = 1;
            ok = ie_image_fill_holes(&out->image[0], (const uint8_t *)q->mask.data);
        }
    } else if (strcmp(model, "classic-seamless") == 0) {
        ie_image one;
        const float band = ip_param_f(q, "blend", 0.2f);
        if (blend_edges(&in, true, band, &one)) {
            ok = blend_edges(&one, false, band, &out->image[0]);
            ie_image_free(&one);
        }
        out->count = ok;
    } else if (strcmp(model, "classic-upscale") == 0) {
        const int s = q->scale > 1 ? q->scale : 2;
        out->count = ok = ie_image_resize(&out->image[0], &in, in.w * s, in.h * s, q->wrap_edges != 0);
    } else {
        snprintf(err, errlen, "Unknown model.");
        return false;
    }
    if (!ok) snprintf(err, errlen, "Out of memory.");
    return ok;
}

static const ip_plugin PLUGIN = { "builtin", NULL, model_count, model_info, NULL, NULL, NULL, run, NULL };
IP_DEFINE_PLUGIN(PLUGIN)
