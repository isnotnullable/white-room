/* SPDX-License-Identifier: MIT */
/* Open-weight models on this computer, through ONNX Runtime. The runtime is
 * loaded from the program's folder when a job starts. Which models there are,
 * and how to feed them, is described in JSON catalogs, see
 * docs/AI_MODELS.md; a model shows up once its file is in the models folder.
 * Source: ONNX Runtime C API header and documentation (MIT). */
#include "../common/provider.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"
#include "onnxruntime/onnxruntime_c_api.h"
#include "yyjson/yyjson.h"

enum { MAX_MODELS = 64 };

typedef struct model {
    char id[96], name[128], file[160], license[96], version[48];
    uint32_t task;
    int size;     /* fixed square input; 0 = any size */
    int multiple; /* any size, but a multiple of this */
    int max, scale;
    float mean[3], std[3];     /* applied to 0..1 colours */
    float in_range, out_range; /* 1 or 255 */
    bool stretch;              /* spread the output over the full range */
} model;

static model g_models[MAX_MODELS];
static uint32_t g_count;

/* ---- catalogs ---- */

static FILE *open_utf8(const char *path);

static yyjson_doc *read_json(const char *path) {
    FILE *f = open_utf8(path);
    if (!f) return NULL;
    yyjson_doc *d = yyjson_read_fp(f, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, NULL);
    fclose(f);
    return d;
}

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static FILE *open_utf8(const char *path) {
    wchar_t w[2048];
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 2048) > 0 ? _wfopen(w, L"rb") : NULL;
}
#else
static FILE *open_utf8(const char *path) { return fopen(path, "rb"); }
#endif

static void copy(char *out, size_t cap, yyjson_val *o, const char *key, const char *def) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, key));
    snprintf(out, cap, "%s", s ? s : def);
}

static void three(float out[3], yyjson_val *arr, float def) {
    for (size_t i = 0; i < 3; i++) {
        yyjson_val *v = yyjson_arr_get(arr, i);
        out[i] = yyjson_is_num(v) ? (float)yyjson_get_num(v) : def;
    }
}

static void model_path(const model *m, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", ip_setting("models_dir", "."), m->file);
}

static void add_catalog(const char *path) {
    static const struct {
        const char *name;
        uint32_t bit;
    } TASKS[] = { { "inpaint", IE_TASK_INPAINT },
                  { "upscale", IE_TASK_UPSCALE },
                  { "background_removal", IE_TASK_BG_REMOVE },
                  { "depth", IE_TASK_DEPTH },
                  { "edit", IE_TASK_FILTER } };
    yyjson_doc *d = read_json(path);
    yyjson_val *o;
    size_t i, max;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "models"), i, max, o) {
        if (g_count == MAX_MODELS) break;
        model *m = &g_models[g_count];
        memset(m, 0, sizeof *m);
        copy(m->id, sizeof m->id, o, "id", "");
        copy(m->name, sizeof m->name, o, "name", m->id);
        copy(m->file, sizeof m->file, o, "file", "");
        copy(m->license, sizeof m->license, o, "license", "unknown");
        copy(m->version, sizeof m->version, o, "version", "");
        for (size_t t = 0; t < sizeof TASKS / sizeof TASKS[0]; t++)
            if (yyjson_equals_str(yyjson_obj_get(o, "task"), TASKS[t].name)) m->task = TASKS[t].bit;
        m->size = yyjson_get_int(yyjson_obj_get(o, "size"));
        m->multiple = yyjson_get_int(yyjson_obj_get(o, "multiple"));
        m->max = yyjson_get_int(yyjson_obj_get(o, "max_size"));
        m->scale = yyjson_get_int(yyjson_obj_get(o, "scale"));
        m->in_range = yyjson_get_int(yyjson_obj_get(o, "input_range")) == 255 ? 255.0f : 1.0f;
        m->out_range = yyjson_get_int(yyjson_obj_get(o, "output_range")) == 255 ? 255.0f : 1.0f;
        m->stretch = yyjson_get_bool(yyjson_obj_get(o, "stretch_output"));
        three(m->mean, yyjson_obj_get(o, "mean"), 0.0f);
        three(m->std, yyjson_obj_get(o, "std"), 1.0f);
        if (m->multiple < 1) m->multiple = 1;
        if (m->size > 0) m->max = m->size;
        bool ok = m->id[0] && m->file[0] && m->task && !strpbrk(m->file, "/\\:") && m->size >= 0 && m->size <= 8192 &&
                  m->scale >= 0 && m->scale <= 8;
        for (int c = 0; c < 3; c++) ok = ok && m->std[c] != 0.0f;
        for (uint32_t k = 0; ok && k < g_count; k++) ok = strcmp(g_models[k].id, m->id) != 0;
        char file[2048];
        model_path(m, file, sizeof file);
        FILE *f = ok ? open_utf8(file) : NULL;
        if (!f) continue;
        fclose(f);
        g_count++;
    }
    yyjson_doc_free(d);
}

static bool configure(char *err, size_t errlen) {
    (void)err;
    (void)errlen;
    char own[2048];
    g_count = 0;
    snprintf(own, sizeof own, "%s/models.json", ip_setting("models_dir", "."));
    add_catalog(own); /* the user's descriptions come first */
    add_catalog(ip_setting("catalog", "ai_models.json"));
    return true;
}

static uint32_t model_count(void) { return g_count; }

static bool model_info(uint32_t i, ie_model_info *out) {
    if (i >= g_count) return false;
    const model *m = &g_models[i];
    out->id = m->id;
    out->display_name = m->name;
    out->license = m->license;
    out->version = m->version;
    out->task_mask = m->task;
    out->caps = IE_CAP_SEED | (m->task == IE_TASK_INPAINT ? (uint32_t)IE_CAP_MASK : 0u);
    out->max_input_size = m->max;
    out->native_scale = m->scale;
    out->kind = IE_KIND_LOCAL_OPEN;
    out->output_count = 1;
    return true;
}

/* ---- runtime ---- */

typedef struct engine {
    const OrtApi *ort;
    OrtEnv *env;
    OrtSession *session;
    OrtMemoryInfo *mem;
    const model *m;
    size_t inputs;
    char *in_name[2]; /* image, mask */
    char *out_name;
} engine;

/* True when st is an error; copies its text and frees it. */
static bool bad(const engine *e, OrtStatus *st, char *err, size_t errlen) {
    if (!st) return false;
    if (err) snprintf(err, errlen, "The model could not run: %.350s", e->ort->GetErrorMessage(st));
    e->ort->ReleaseStatus(st);
    return true;
}

static const OrtApi *load_runtime(char *err, size_t errlen) {
#if defined(IE_ORT_LINKED) /* iPhone: part of the program */
    const OrtApiBase *b = OrtGetApiBase();
#else
#  if defined(_WIN32)
    static const char *const NAME = "onnxruntime.dll";
#  elif defined(__APPLE__)
    static const char *const NAME = "libonnxruntime.dylib";
#  else
    static const char *const NAME = "libonnxruntime.so";
#  endif
    char path[2048];
    /* Only by full path: Windows has an old copy in its system folder. */
    const char *own = ip_setting("runtime", NULL);
    if (own)
        snprintf(path, sizeof path, "%s", own);
    else
        snprintf(path, sizeof path, "%s/%s", ip_setting("models_dir", "."), NAME);
    ie_dynlib *l = ie_dynlib_open(path);
    if (!l && !own) {
        snprintf(path, sizeof path, "%s/%s", ip_setting("app_dir", "."), NAME);
        l = ie_dynlib_open(path);
    }
#  if defined(__ANDROID__)
    if (!l) l = ie_dynlib_open(NAME); /* part of the app */
#  endif
    if (!l) {
        snprintf(err, errlen, "Local models need ONNX Runtime. Put %s into the program's folder or the models folder.",
                 NAME);
        return NULL;
    }
    const OrtApiBase *(ORT_API_CALL * get)(void);
    void *s = ie_dynlib_symbol(l, "OrtGetApiBase");
    memcpy(&get, &s, sizeof get);
    const OrtApiBase *b = s ? get() : NULL;
#endif
    /* Older runtimes offer an older interface, which begins the same way.
     * Everything used here exists since version 12. */
    unsigned v = ORT_API_VERSION, minor = 0;
    if (b && sscanf(b->GetVersionString(), "1.%u", &minor) == 1 && minor < v) v = minor;
    const OrtApi *api = b && v >= 12 ? b->GetApi(v) : NULL;
    if (!api) snprintf(err, errlen, "This version of ONNX Runtime is too old. Use 1.12 or newer.");
    return api;
}

/* Use a graphics card when the runtime was built for one. */
static void add_accelerator(const engine *e, OrtSessionOptions *so) {
    static const struct {
        const char *provider, *name;
    } WANT[] = { { "CUDAExecutionProvider", "CUDA" },
                 { "DmlExecutionProvider", "DML" },
                 { "CoreMLExecutionProvider", "CoreML" } };
    if (strcmp(ip_setting("device", "auto"), "cpu") == 0) return;
    char **have = NULL;
    int n = 0;
    if (bad(e, e->ort->GetAvailableProviders(&have, &n), NULL, 0)) return;
    for (size_t w = 0; w < sizeof WANT / sizeof WANT[0]; w++)
        for (int i = 0; i < n; i++) {
            if (strcmp(have[i], WANT[w].provider) != 0) continue;
            if (w == 0) {
                OrtCUDAProviderOptions cuda;
                memset(&cuda, 0, sizeof cuda);
                cuda.gpu_mem_limit = SIZE_MAX;
                cuda.do_copy_in_default_stream = 1;
                bad(e, e->ort->SessionOptionsAppendExecutionProvider_CUDA(so, &cuda), NULL, 0);
            } else {
                if (w == 1) { /* DirectML asks for these two */
                    bad(e, e->ort->DisableMemPattern(so), NULL, 0);
                    bad(e, e->ort->SetSessionExecutionMode(so, ORT_SEQUENTIAL), NULL, 0);
                }
                bad(e, e->ort->SessionOptionsAppendExecutionProvider(so, WANT[w].name, NULL, NULL, 0), NULL, 0);
            }
        }
    bad(e, e->ort->ReleaseAvailableProviders(have, n), NULL, 0);
}

static void close_model(void *state) {
    engine *e = (engine *)state;
    if (!e) return;
    if (e->ort) {
        OrtAllocator *al = NULL;
        bad(e, e->ort->GetAllocatorWithDefaultOptions(&al), NULL, 0);
        for (int i = 0; al && i < 2; i++)
            if (e->in_name[i]) bad(e, e->ort->AllocatorFree(al, e->in_name[i]), NULL, 0);
        if (al && e->out_name) bad(e, e->ort->AllocatorFree(al, e->out_name), NULL, 0);
        if (e->mem) e->ort->ReleaseMemoryInfo(e->mem);
        if (e->session) e->ort->ReleaseSession(e->session);
        if (e->env) e->ort->ReleaseEnv(e->env);
    }
    free(e);
}

static void *open_model(const char *id, char *err, size_t errlen) {
    engine *e = (engine *)calloc(1, sizeof *e);
    if (!e) {
        snprintf(err, errlen, "Out of memory.");
        return NULL;
    }
    for (uint32_t i = 0; i < g_count; i++)
        if (strcmp(g_models[i].id, id) == 0) e->m = &g_models[i];
    if (!e->m) {
        snprintf(err, errlen, "This model is not installed.");
        free(e);
        return NULL;
    }
    if (!(e->ort = load_runtime(err, errlen))) {
        free(e);
        return NULL;
    }
    OrtSessionOptions *so = NULL;
    OrtAllocator *al = NULL;
    char path[2048];
    model_path(e->m, path, sizeof path);
#if defined(_WIN32)
    wchar_t file[2048];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, file, 2048);
#else
    const char *file = path;
#endif
    bool ok = !bad(e, e->ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "ie", &e->env), err, errlen) &&
              !bad(e, e->ort->CreateSessionOptions(&so), err, errlen);
    if (ok) {
        bad(e, e->ort->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL), NULL, 0);
        add_accelerator(e, so);
        ok = !bad(e, e->ort->CreateSession(e->env, file, so, &e->session), err, errlen) &&
             !bad(e, e->ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &e->mem), err, errlen) &&
             !bad(e, e->ort->GetAllocatorWithDefaultOptions(&al), err, errlen) &&
             !bad(e, e->ort->SessionGetInputCount(e->session, &e->inputs), err, errlen) &&
             !bad(e, e->ort->SessionGetOutputName(e->session, 0, al, &e->out_name), err, errlen);
    }
    if (so) e->ort->ReleaseSessionOptions(so);
    const size_t want = e->m->task == IE_TASK_INPAINT ? 2 : 1;
    if (ok && e->inputs != want) {
        snprintf(err, errlen, "The model file does not match its description.");
        ok = false;
    }
    for (size_t i = 0; ok && i < want; i++)
        ok = !bad(e, e->ort->SessionGetInputName(e->session, i, al, &e->in_name[i]), err, errlen);
    if (ok && want == 2 && strstr(e->in_name[0], "mask")) {
        char *t = e->in_name[0];
        e->in_name[0] = e->in_name[1];
        e->in_name[1] = t;
    }
    if (ok) return e;
    close_model(e);
    return NULL;
}

/* ---- one image ---- */

static uint8_t to_byte(float v) { return (uint8_t)(!(v > 0.0f) ? 0 : v >= 255.0f ? 255 : (int)(v + 0.5f)); }

static bool run(const char *id, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)id;
    const engine *e = (const engine *)state;
    const model *m = e->m;
    const ie_image in = ip_input(q);
    ie_image sent = { 0, 0, NULL }, wide = { 0, 0, NULL }, got = { 0, 0, NULL };
    int w = in.w, h = in.h;
    bool ok;
    if (m->size > 0) {
        w = h = m->size;
        if (m->task == IE_TASK_INPAINT && q->mask.data) {
            /* The model does not look under the mask, but resizing would smear
             * what is there across the edge of the mask, so take it out first. */
            ok = ie_image_copy(&wide, &in) && ie_image_fill_holes(&wide, (const uint8_t *)q->mask.data) &&
                 ie_image_resize(&sent, &wide, w, h, false);
            ie_image_free(&wide);
        } else
            ok = ie_image_resize(&sent, &in, w, h, false);
    } else { /* repeat the edges up to the next multiple */
        w = (w + m->multiple - 1) / m->multiple * m->multiple;
        h = (h + m->multiple - 1) / m->multiple * m->multiple;
        ok = ie_image_window(&sent, &in, 0, 0, w, h, false);
    }
    const size_t n = (size_t)w * (size_t)h;
    float *pix = (float *)malloc(n * 3 * sizeof(float)), *mask = NULL;
    uint8_t *small = NULL;
    ok = ok && pix;
    if (ok && m->task == IE_TASK_INPAINT) {
        mask = (float *)malloc(n * sizeof(float));
        small = (uint8_t *)calloc(n, 1);
        ok = mask && small && q->mask.data;
        if (ok && m->size > 0)
            ok = ie_mask_resize(small, w, h, (const uint8_t *)q->mask.data, in.w, in.h);
        else if (ok)
            ie_mask_window(small, (const uint8_t *)q->mask.data, in.w, in.h, 0, 0, w, h, false);
        for (size_t i = 0; ok && i < n; i++) mask[i] = small[i] >= 16 ? 1.0f : 0.0f;
    }
    if (!ok) snprintf(err, errlen, "Out of memory.");
    for (size_t i = 0; ok && i < n; i++)
        for (size_t c = 0; c < 3; c++)
            pix[c * n + i] = ((float)sent.px[i * 4 + c] / 255.0f - m->mean[c]) / m->std[c] * m->in_range;

    OrtValue *iv[2] = { NULL, NULL }, *ov = NULL;
    OrtTensorTypeAndShapeInfo *info = NULL;
    const int64_t shape[4] = { 1, 3, h, w }, mshape[4] = { 1, 1, h, w };
    const char *in_names[2] = { e->in_name[0], e->in_name[1] }, *out_name = e->out_name;
    ok = ok && !bad(e,
                    e->ort->CreateTensorWithDataAsOrtValue(e->mem, pix, n * 3 * sizeof(float), shape, 4,
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv[0]),
                    err, errlen);
    if (ok && mask)
        ok = !bad(e,
                  e->ort->CreateTensorWithDataAsOrtValue(e->mem, mask, n * sizeof(float), mshape, 4,
                                                         ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv[1]),
                  err, errlen);
    ok = ok &&
         !bad(e, e->ort->Run(e->session, NULL, in_names, (const OrtValue *const *)iv, mask ? 2 : 1, &out_name, 1, &ov),
              err, errlen);
    /* Accept [1, C, H, W], [C, H, W] with one channel, and [H, W]. */
    size_t dims = 0, ch = 1, oh = 0, ow = 0;
    int64_t dim[8] = { 0 };
    float *res = NULL;
    ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    ok = ok && !bad(e, e->ort->GetTensorTypeAndShape(ov, &info), err, errlen) &&
         !bad(e, e->ort->GetDimensionsCount(info, &dims), err, errlen) &&
         !bad(e, e->ort->GetTensorElementType(info, &type), err, errlen);
    if (ok) {
        ok = type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && dims >= 2 && dims <= 4 &&
             !bad(e, e->ort->GetDimensions(info, dim, dims), NULL, 0) &&
             !bad(e, e->ort->GetTensorMutableData(ov, (void **)&res), NULL, 0);
        if (ok) {
            oh = (size_t)dim[dims - 2];
            ow = (size_t)dim[dims - 1];
            ch = dims == 4 ? (size_t)dim[1] : 1;
        }
        ok = ok && (ch == 1 || ch == 3) && ie_image_alloc(&got, (int)ow, (int)oh);
        if (!ok) snprintf(err, errlen, "The model's output has an unexpected form.");
    }
    if (ok) {
        const size_t on = ow * oh;
        float lo = 0.0f, hi = m->out_range;
        if (m->stretch) {
            lo = INFINITY;
            hi = -INFINITY;
            for (size_t i = 0; i < on * ch; i++) {
                if (res[i] < lo) lo = res[i];
                if (res[i] > hi) hi = res[i];
            }
            if (!(hi - lo > 1e-9f)) hi = lo + 1.0f;
        }
        for (size_t i = 0; i < on; i++) {
            uint8_t *p = got.px + i * 4;
            for (size_t c = 0; c < 3; c++) p[c] = to_byte((res[(ch == 3 ? c : 0) * on + i] - lo) * 255.0f / (hi - lo));
            p[3] = 255;
            if (m->task == IE_TASK_BG_REMOVE) p[3] = p[0]; /* a matte */
        }
        const int s = m->task == IE_TASK_UPSCALE && m->scale > 0 ? m->scale : 1;
        if (m->task == IE_TASK_BG_REMOVE)
            for (size_t i = 0; i < on; i++) {
                uint8_t *p = got.px + i * 4;
                p[0] = p[1] = p[2] = 255;
            }
        if (m->size > 0)
            ok = ie_image_resize(&out->image[0], &got, in.w * s, in.h * s, false);
        else if (ow == (size_t)(w * s) && oh == (size_t)(h * s))
            ok = ie_image_window(&out->image[0], &got, 0, 0, in.w * s, in.h * s, false);
        else {
            ok = ie_image_resize(&wide, &got, w * s, h * s, false) &&
                 ie_image_window(&out->image[0], &wide, 0, 0, in.w * s, in.h * s, false);
        }
        if (!ok) snprintf(err, errlen, "Out of memory.");
        out->count = ok;
    }
    if (info) e->ort->ReleaseTensorTypeAndShapeInfo(info);
    if (ov) e->ort->ReleaseValue(ov);
    for (int i = 0; i < 2; i++)
        if (iv[i]) e->ort->ReleaseValue(iv[i]);
    free(pix);
    free(mask);
    free(small);
    ie_image_free(&sent);
    ie_image_free(&wide);
    ie_image_free(&got);
    return ok;
}

static const ip_plugin PLUGIN = {
    "onnx-local", configure, model_count, model_info, open_model, close_model, NULL, run
};
IP_DEFINE_PLUGIN(PLUGIN)
