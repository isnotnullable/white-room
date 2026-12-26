/* SPDX-License-Identifier: MIT */
/* Open-weight models on this computer, through ONNX Runtime. The runtime is
 * loaded from the program's folder when a job starts. Which models there are,
 * and how to feed them, is described in JSON catalogs, see
 * docs/AI_MODELS.md; a model shows up once its files are in the models
 * folder.
 * Source: ONNX Runtime C API header and documentation (MIT). */
#include "../common/provider.h"
#include "diffusion.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"
#include "onnxruntime/onnxruntime_c_api.h"
#include "yyjson/yyjson.h"

enum { MAX_MODELS = 64 };

/* Image from text takes several networks, run one after another, and the word
 * lists of its text encoders. The UNet is the model's own `file` and `graph`. */
enum { PART_TEXT, PART_TEXT2, PART_VAE, PART_VOCAB, PART_MERGES, PARTS };
static const char *const ROLE[PARTS] = { "text", "text2", "vae", "vocab", "merges" };

typedef struct model {
    char id[96], name[128], file[160], license[96], version[48];
    char graph[160];   /* describes the network when `file` holds only its weights */
    char decoder[160]; /* click to select: `file` reads the picture, this finds the object */
    uint32_t task;
    int size;     /* fixed square input; 0 = any size */
    int multiple; /* any size, but a multiple of this */
    int max, scale;
    float mean[3], std[3];     /* applied to 0..1 colours */
    float in_range, out_range; /* 1 or 255 */
    bool stretch;              /* spread the output over the full range */
    char part[PARTS][96], part_graph[PARTS][96];
} model;

static model g_models[MAX_MODELS];
static uint32_t g_count;

/* ---- catalogs ---- */

static FILE *open_utf8(const char *path);
static FILE *create_utf8(const char *path);
static bool move_utf8(const char *from, const char *to); /* over what is there */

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
static FILE *create_utf8(const char *path) {
    wchar_t w[2048];
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 2048) > 0 ? _wfopen(w, L"wb") : NULL;
}
static bool move_utf8(const char *from, const char *to) {
    wchar_t a[2048], b[2048];
    return MultiByteToWideChar(CP_UTF8, 0, from, -1, a, 2048) > 0 &&
           MultiByteToWideChar(CP_UTF8, 0, to, -1, b, 2048) > 0 && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING);
}
#else
static FILE *open_utf8(const char *path) { return fopen(path, "rb"); }
static FILE *create_utf8(const char *path) { return fopen(path, "wb"); }
static bool move_utf8(const char *from, const char *to) { return rename(from, to) == 0; }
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

static void model_path(const char *file, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", ip_setting("models_dir", "."), file);
}

static bool in_models_dir(const char *name) {
    char path[2048];
    if (!name[0] || strpbrk(name, "/\\:")) return false;
    model_path(name, path, sizeof path);
    FILE *f = open_utf8(path);
    if (f) fclose(f);
    return f != NULL;
}

static char *read_all(const char *path, size_t *n) {
    FILE *f = open_utf8(path);
    char *data = NULL;
    *n = 0;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long len = ftell(f);
        if (len > 0 && len < 64 << 20 && fseek(f, 0, SEEK_SET) == 0 && (data = (char *)malloc((size_t)len)))
            *n = fread(data, 1, (size_t)len, f);
        if (*n != (size_t)len) {
            free(data);
            data = NULL;
        }
    }
    fclose(f);
    return data;
}

/* ONNX Runtime wants a network's description in the same folder as its
 * weights. The editor's own descriptions come with it, in the folder `graphs`
 * beside the catalog, so put a copy there, and a new one after an update. */
static void place_graph(const char *graph) {
    char from[2048], to[2048], part[2060];
    const char *cat = ip_setting("catalog", "ai_models.json");
    size_t dir = strlen(cat), n, have;
    while (dir > 0 && cat[dir - 1] != '/' && cat[dir - 1] != '\\') dir--;
    snprintf(from, sizeof from, "%.*sgraphs/%s", (int)dir, cat, graph);
    model_path(graph, to, sizeof to);
    snprintf(part, sizeof part, "%s.part", to);
    char *own = read_all(from, &n), *old = own ? read_all(to, &have) : NULL;
    if (own && (!old || have != n || memcmp(own, old, n) != 0)) {
        FILE *f = create_utf8(part);
        if (f) {
            const bool ok = fwrite(own, 1, n, f) == n;
            if (fclose(f) == 0 && ok) move_utf8(part, to);
        }
    }
    free(own);
    free(old);
}

static void add_catalog(const char *path) {
    static const struct {
        const char *name;
        uint32_t bit;
    } TASKS[] = { { "inpaint", IE_TASK_INPAINT },
                  { "upscale", IE_TASK_UPSCALE },
                  { "background_removal", IE_TASK_BG_REMOVE },
                  { "depth", IE_TASK_DEPTH },
                  { "edit", IE_TASK_FILTER },
                  { "select", IE_TASK_SELECT },
                  { "restore", IE_TASK_RESTORE },
                  { "pbr", IE_TASK_PBR_MAPS },
                  { "colourise", IE_TASK_COLOURISE },
#if !defined(IE_STATIC_PLUGIN) /* too large for a phone */
                  { "text_to_image", IE_TASK_TEXT_TO_IMAGE }
#endif
    };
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
        copy(m->graph, sizeof m->graph, o, "graph", "");
        copy(m->decoder, sizeof m->decoder, o, "decoder", "");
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
        /* A model in several files is offered only when all of them are here. */
        bool whole = true;
        yyjson_val *part;
        size_t at, count;
        yyjson_arr_foreach(yyjson_obj_get(o, "more"), at, count, part) {
            char file[160];
            copy(file, sizeof file, part, "file", "");
            whole = whole && in_models_dir(file);
        }
        if (m->multiple < 1) m->multiple = 1;
        if (m->size > 0) m->max = m->size;
        if (!in_models_dir(m->file)) { /* one from before the weights came from the author */
            copy(m->file, sizeof m->file, o, "old_file", "");
            m->graph[0] = 0;
        }
        bool ok = whole && m->id[0] && m->task && in_models_dir(m->file) && !strpbrk(m->graph, "/\\:") &&
                  m->size >= 0 && m->size <= 8192 && m->scale >= 0 && m->scale <= 8;
        for (int c = 0; c < 3; c++) ok = ok && m->std[c] != 0.0f;
        if (m->task == IE_TASK_SELECT) ok = ok && m->size > 0 && in_models_dir(m->decoder);
        for (uint32_t k = 0; ok && k < g_count; k++) ok = strcmp(g_models[k].id, m->id) != 0;
        yyjson_val *p;
        size_t j, parts;
        yyjson_arr_foreach(yyjson_obj_get(o, "parts"), j, parts, p) {
            for (int r = 0; r < PARTS; r++) {
                if (!yyjson_equals_str(yyjson_obj_get(p, "role"), ROLE[r])) continue;
                copy(m->part[r], sizeof m->part[r], p, "file", "");
                copy(m->part_graph[r], sizeof m->part_graph[r], p, "graph", "");
            }
        }
        for (int r = 0; ok && m->task == IE_TASK_TEXT_TO_IMAGE && r < PARTS; r++)
            ok = in_models_dir(m->part[r]) && !strpbrk(m->part_graph[r], "/\\:") &&
                 (r > PART_VAE || m->part_graph[r][0]);
        if (ok) g_count++;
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
    out->caps = IE_CAP_SEED | (m->task == IE_TASK_INPAINT ? (uint32_t)IE_CAP_MASK : 0u) |
                (m->task == IE_TASK_PBR_MAPS ? (uint32_t)IE_CAP_WRAP : 0u) |
                (m->task == IE_TASK_TEXT_TO_IMAGE ? (uint32_t)IE_CAP_PROMPT : 0u);
    out->max_input_size = m->max;
    out->native_scale = m->scale;
    out->kind = IE_KIND_LOCAL_OPEN;
    out->output_count = m->task == IE_TASK_PBR_MAPS ? 3 : 1;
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
    bool fast;        /* on a graphics card */
    char *in_name[2]; /* image, mask */
    char *out_name;
    /* Click to select: the second half, and what the first made of the picture. */
    OrtSession *decoder;
    OrtValue *seen[3];
    uint64_t seen_hash;
    struct making *making; /* image from text: the picture being made */
} engine;

static void making_free(struct making *g);

/* True when st is an error; copies its text and frees it. */
static bool bad(const engine *e, OrtStatus *st, char *err, size_t errlen) {
    if (!st) return false;
    if (err) snprintf(err, errlen, "The model could not run: %.350s", e->ort->GetErrorMessage(st));
    e->ort->ReleaseStatus(st);
    return true;
}

#if !defined(IE_ORT_LINKED)
/* The build for DirectX needs a newer DirectML than Windows has. It takes the
 * one that is loaded already, so load the one that came with it. */
static ie_dynlib *load_from(const char *dir, const char *name) {
    char path[2048];
#  if defined(_WIN32)
    snprintf(path, sizeof path, "%s/DirectML.dll", dir);
    ie_dynlib_open(path);
#  endif
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return ie_dynlib_open(path);
}
#endif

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
    /* Only by full path: Windows has an old copy in its system folder. */
    const char *own = ip_setting("runtime", NULL);
    ie_dynlib *l = own ? ie_dynlib_open(own) : load_from(ip_setting("models_dir", "."), NAME);
    if (!l && !own && in_models_dir(NAME)) {
        snprintf(err, errlen,
                 "ONNX Runtime is there but does not start. %.200s"
#  if defined(_WIN32)
                 " It needs Microsoft's Visual C++ Redistributable."
#  endif
                 ,
                 ie_dynlib_error());
        return NULL;
    }
    if (!l && !own) l = load_from(ip_setting("app_dir", "."), NAME);
#  if defined(__ANDROID__)
    if (!l) l = ie_dynlib_open(NAME); /* part of the app */
#  endif
    if (!l) {
        snprintf(err, errlen,
                 "Local models need ONNX Runtime. AI > Models and keys can get it, or put %s into the models folder.",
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
static bool add_accelerator(const engine *e, OrtSessionOptions *so) {
    static const struct {
        const char *provider, *name;
    } WANT[] = { { "CUDAExecutionProvider", "CUDA" },
                 { "DmlExecutionProvider", "DML" },
                 { "CoreMLExecutionProvider", "CoreML" } };
    bool any = false;
    if (strcmp(ip_setting("device", "auto"), "cpu") == 0) return false;
    char **have = NULL;
    int n = 0;
    if (bad(e, e->ort->GetAvailableProviders(&have, &n), NULL, 0)) return false;
    for (size_t w = 0; w < sizeof WANT / sizeof WANT[0]; w++)
        for (int i = 0; i < n; i++) {
            if (strcmp(have[i], WANT[w].provider) != 0) continue;
            if (w == 0) {
                OrtCUDAProviderOptions cuda;
                memset(&cuda, 0, sizeof cuda);
                cuda.gpu_mem_limit = SIZE_MAX;
                cuda.do_copy_in_default_stream = 1;
                any |= !bad(e, e->ort->SessionOptionsAppendExecutionProvider_CUDA(so, &cuda), NULL, 0);
            } else {
                if (w == 1) { /* DirectML asks for these two */
                    bad(e, e->ort->DisableMemPattern(so), NULL, 0);
                    bad(e, e->ort->SetSessionExecutionMode(so, ORT_SEQUENTIAL), NULL, 0);
                }
                any |= !bad(e, e->ort->SessionOptionsAppendExecutionProvider(so, WANT[w].name, NULL, NULL, 0), NULL, 0);
            }
        }
    bad(e, e->ort->ReleaseAvailableProviders(have, n), NULL, 0);
    return any;
}

/* Loads a network, on the graphics card if that is wanted and works. */
static bool start_session(engine *e, const char *name, bool fast, char *err, size_t errlen) {
    OrtSessionOptions *so = NULL;
    char path[2048];
    model_path(name, path, sizeof path);
#if defined(_WIN32)
    wchar_t file[2048];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, file, 2048);
#else
    const char *file = path;
#endif
    if (e->session) e->ort->ReleaseSession(e->session);
    e->session = NULL;
    if (bad(e, e->ort->CreateSessionOptions(&so), err, errlen)) return false;
    bad(e, e->ort->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL), NULL, 0);
    e->fast = fast && add_accelerator(e, so);
    const bool ok = !bad(e, e->ort->CreateSession(e->env, file, so, &e->session), err, errlen);
    e->ort->ReleaseSessionOptions(so);
    return ok || (e->fast && start_session(e, name, false, err, errlen));
}

static bool start_decoder(engine *e, char *err, size_t errlen) {
    OrtSessionOptions *so = NULL;
    char path[2048];
    model_path(e->m->decoder, path, sizeof path);
#if defined(_WIN32)
    wchar_t file[2048];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, file, 2048);
#else
    const char *file = path;
#endif
    if (bad(e, e->ort->CreateSessionOptions(&so), err, errlen)) return false;
    bad(e, e->ort->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL), NULL, 0);
    const bool ok = !bad(e, e->ort->CreateSession(e->env, file, so, &e->decoder), err, errlen);
    e->ort->ReleaseSessionOptions(so);
    return ok;
}

static void close_model(void *state) {
    engine *e = (engine *)state;
    if (!e) return;
    making_free(e->making);
    if (e->ort) {
        OrtAllocator *al = NULL;
        bad(e, e->ort->GetAllocatorWithDefaultOptions(&al), NULL, 0);
        for (int i = 0; al && i < 2; i++)
            if (e->in_name[i]) bad(e, e->ort->AllocatorFree(al, e->in_name[i]), NULL, 0);
        if (al && e->out_name) bad(e, e->ort->AllocatorFree(al, e->out_name), NULL, 0);
        if (e->mem) e->ort->ReleaseMemoryInfo(e->mem);
        for (int i = 0; i < 3; i++)
            if (e->seen[i]) e->ort->ReleaseValue(e->seen[i]);
        if (e->decoder) e->ort->ReleaseSession(e->decoder);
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
    if (e->m->graph[0]) place_graph(e->m->graph);
    for (int r = 0; r <= PART_VAE; r++)
        if (e->m->part_graph[r][0]) place_graph(e->m->part_graph[r]);
    OrtAllocator *al = NULL;
    bool ok = !bad(e, e->ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "ie", &e->env), err, errlen);
    if (e->m->task == IE_TASK_TEXT_TO_IMAGE) { /* loads its networks as it goes */
        ok = ok && !bad(e, e->ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &e->mem), err, errlen);
        if (ok) return e;
        close_model(e);
        return NULL;
    }
    ok = ok && start_session(e, e->m->graph[0] ? e->m->graph : e->m->file, true, err, errlen);
    if (ok) {
        ok = !bad(e, e->ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &e->mem), err, errlen) &&
             !bad(e, e->ort->GetAllocatorWithDefaultOptions(&al), err, errlen) &&
             !bad(e, e->ort->SessionGetInputCount(e->session, &e->inputs), err, errlen) &&
             !bad(e, e->ort->SessionGetOutputName(e->session, 0, al, &e->out_name), err, errlen);
    }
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
    if (ok && e->m->task == IE_TASK_SELECT) ok = start_decoder(e, err, errlen);
    if (ok) return e;
    close_model(e);
    return NULL;
}

/* ---- one image ---- */

static uint8_t to_byte(float v) { return (uint8_t)(!(v > 0.0f) ? 0 : v >= 255.0f ? 255 : (int)(v + 0.5f)); }

/* ---- one picture in, one tensor out ---- */

/* `pix` is [1, 3, h, w]; `*out` gets what the model makes of it. */
static bool run_picture(engine *e, float *pix, int w, int h, OrtValue **out, char *err, size_t errlen) {
    const int64_t shape[4] = { 1, 3, h, w };
    const char *in_name = e->in_name[0], *out_name = e->out_name;
    OrtValue *iv = NULL;
    if (bad(e,
            e->ort->CreateTensorWithDataAsOrtValue(e->mem, pix, (size_t)w * (size_t)h * 3 * sizeof(float), shape, 4,
                                                   ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv),
            err, errlen))
        return false;
    bool ok = !bad(e, e->ort->Run(e->session, NULL, &in_name, (const OrtValue *const *)&iv, 1, &out_name, 1, out), err,
                   errlen);
    if (!ok && e->fast) /* as for the other models: the processor can */
        ok = start_session(e, e->m->graph[0] ? e->m->graph : e->m->file, false, err, errlen) &&
             !bad(e, e->ort->Run(e->session, NULL, &in_name, (const OrtValue *const *)&iv, 1, &out_name, 1, out), err,
                  errlen);
    e->ort->ReleaseValue(iv);
    return ok;
}

/* ---- texture maps ---- */

/* The network looks no further than this to each side, so parts that overlap
 * by it give exactly what one large run would. */
enum { PBR_MARGIN = 32, PBR_CORE = 448 };

/* Height, normal and roughness. The network gives normals with green pointing
 * down (DirectX); the editor wants it up unless "directx" is set. */
static bool run_pbr(engine *e, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    static const uint32_t MAP[3] = { IE_PBR_HEIGHT, IE_PBR_NORMAL, IE_PBR_ROUGHNESS };
    const ie_image in = ip_input(q);
    const bool wrap = q->wrap_edges != 0, dx = ip_param_f(q, "directx", 0) != 0;
    for (int i = 0; i < 3; i++) {
        if (!ie_image_alloc(&out->image[i], in.w, in.h)) {
            snprintf(err, errlen, "Out of memory.");
            return false;
        }
        out->channel[i] = MAP[i];
        out->count++;
    }
    bool ok = true;
    for (int ty = 0; ok && ty < in.h; ty += PBR_CORE)
        for (int tx = 0; ok && tx < in.w; tx += PBR_CORE) {
            const int cw = in.w - tx < PBR_CORE ? in.w - tx : PBR_CORE,
                      ch = in.h - ty < PBR_CORE ? in.h - ty : PBR_CORE;
            const int w = cw + 2 * PBR_MARGIN, h = ch + 2 * PBR_MARGIN;
            const size_t n = (size_t)w * (size_t)h;
            ie_image part = { 0, 0, NULL };
            float *pix = (float *)malloc(n * 3 * sizeof(float)), *res = NULL;
            OrtValue *ov = NULL;
            ok = pix && ie_image_window(&part, &in, tx - PBR_MARGIN, ty - PBR_MARGIN, w, h, wrap);
            if (!ok) snprintf(err, errlen, "Out of memory.");
            for (size_t i = 0; ok && i < n; i++)
                for (size_t c = 0; c < 3; c++) pix[c * n + i] = (float)part.px[i * 4 + c] / 255.0f;
            ok = ok && run_picture(e, pix, w, h, &ov, err, errlen) &&
                 !bad(e, e->ort->GetTensorMutableData(ov, (void **)&res), err, errlen);
            for (int y = 0; ok && y < ch; y++)
                for (int x = 0; x < cw; x++) {
                    const size_t i = (size_t)(y + PBR_MARGIN) * (size_t)w + (size_t)(x + PBR_MARGIN);
                    const size_t o = ((size_t)(ty + y) * (size_t)in.w + (size_t)(tx + x)) * 4;
                    float nx = res[i] * 2.0f - 1.0f, ny = res[n + i] * 2.0f - 1.0f, nz = res[2 * n + i] * 2.0f - 1.0f;
                    if (!dx) ny = -ny;
                    const float len = sqrtf(nx * nx + ny * ny + nz * nz), k = len > 1e-6f ? 127.5f / len : 0.0f;
                    uint8_t *height = out->image[0].px + o, *normal = out->image[1].px + o,
                            *rough = out->image[2].px + o;
                    normal[0] = to_byte(nx * k + 127.5f);
                    normal[1] = to_byte(ny * k + 127.5f);
                    normal[2] = to_byte(nz * k + 127.5f);
                    /* Grey maps come out as three nearly equal channels. */
                    rough[0] = rough[1] = rough[2] = to_byte((res[3 * n + i] + res[4 * n + i] + res[5 * n + i]) *
                                                             85.0f);
                    height[0] = height[1] = height[2] = to_byte((res[6 * n + i] + res[7 * n + i] + res[8 * n + i]) *
                                                                85.0f);
                    normal[3] = rough[3] = height[3] = 255;
                }
            if (ov) e->ort->ReleaseValue(ov);
            ie_image_free(&part);
            free(pix);
        }
    return ok;
}

/* ---- colour for black and white photos ---- */

/* CIE Lab with the D65 white of sRGB. */
static const float WHITE_X = 0.950456f, WHITE_Z = 1.088754f;

static float from_srgb(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
static float to_srgb(float v) {
    if (!(v > 0.0f)) return 0.0f;
    return v <= 0.0031308f ? v * 12.92f : v < 1.0f ? 1.055f * powf(v, 1.0f / 2.4f) - 0.055f : 1.0f;
}

/* Lightness (0 to 100) of a pixel, and the luminance it stands for. */
static float lightness(const float linear[256], const uint8_t *p, float *luminance) {
    const float y = 0.212671f * linear[p[0]] + 0.715160f * linear[p[1]] + 0.072169f * linear[p[2]];
    if (luminance) *luminance = y;
    return y > 0.008856f ? 116.0f * cbrtf(y) - 16.0f : 903.3f * y;
}

static float unbend(float f) { return f > 6.0f / 29.0f ? f * f * f : (f - 16.0f / 116.0f) / 7.787f; }

static void lab_to_rgb(float l, float a, float b, uint8_t *rgb) {
    const float fy = (l + 16.0f) / 116.0f;
    const float y = l > 7.9996f ? fy * fy * fy : l / 903.3f;
    const float f = l > 7.9996f ? fy : 7.787f * y + 16.0f / 116.0f;
    const float x = WHITE_X * unbend(f + a / 500.0f), z = WHITE_Z * unbend(f - b / 200.0f);
    rgb[0] = to_byte(to_srgb(3.240479f * x - 1.537150f * y - 0.498535f * z) * 255.0f);
    rgb[1] = to_byte(to_srgb(-0.969256f * x + 1.875991f * y + 0.041556f * z) * 255.0f);
    rgb[2] = to_byte(to_srgb(0.055648f * x - 0.204043f * y + 1.057311f * z) * 255.0f);
}

/* The model sees a small grey copy and answers with the two colour channels.
 * Those are stretched back and put on the lightness of the picture itself, so
 * no detail is lost. */
static bool run_colourise(engine *e, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    const ie_image in = ip_input(q);
    const int side = e->m->size > 0 ? e->m->size : 512;
    const size_t n = (size_t)side * (size_t)side;
    float linear[256];
    for (int i = 0; i < 256; i++) linear[i] = from_srgb((float)i / 255.0f);
    ie_image small = { 0, 0, NULL };
    float *pix = (float *)malloc(n * 3 * sizeof(float)), *ab = NULL;
    OrtValue *ov = NULL;
    bool ok = pix && ie_image_resize(&small, &in, side, side, false) && ie_image_alloc(&out->image[0], in.w, in.h);
    if (!ok) snprintf(err, errlen, "Out of memory.");
    for (size_t i = 0; ok && i < n; i++) {
        float y;
        lightness(linear, small.px + i * 4, &y);
        pix[i] = pix[n + i] = pix[2 * n + i] = to_srgb(y);
    }
    ok = ok && run_picture(e, pix, side, side, &ov, err, errlen) &&
         !bad(e, e->ort->GetTensorMutableData(ov, (void **)&ab), err, errlen);
    for (int y = 0; ok && y < in.h; y++) {
        float fy = ((float)y + 0.5f) * (float)side / (float)in.h - 0.5f;
        fy = fy < 0.0f ? 0.0f : fy > (float)(side - 1) ? (float)(side - 1) : fy;
        const int y0 = (int)fy, y1 = y0 + 1 < side ? y0 + 1 : y0;
        for (int x = 0; x < in.w; x++) {
            float fx = ((float)x + 0.5f) * (float)side / (float)in.w - 0.5f;
            fx = fx < 0.0f ? 0.0f : fx > (float)(side - 1) ? (float)(side - 1) : fx;
            const int x0 = (int)fx, x1 = x0 + 1 < side ? x0 + 1 : x0;
            float c[2];
            for (int k = 0; k < 2; k++) {
                const float *p = ab + (size_t)k * n;
                const float top = p[(size_t)y0 * side + x0] +
                                  (p[(size_t)y0 * side + x1] - p[(size_t)y0 * side + x0]) * (fx - (float)x0),
                            low = p[(size_t)y1 * side + x0] +
                                  (p[(size_t)y1 * side + x1] - p[(size_t)y1 * side + x0]) * (fx - (float)x0);
                c[k] = top + (low - top) * (fy - (float)y0);
            }
            const size_t i = ((size_t)y * (size_t)in.w + (size_t)x) * 4;
            lab_to_rgb(lightness(linear, in.px + i, NULL), c[0], c[1], out->image[0].px + i);
            out->image[0].px[i + 3] = 255;
        }
    }
    out->count = ok;
    if (ov) e->ort->ReleaseValue(ov);
    ie_image_free(&small);
    free(pix);
    return ok;
}

/* ---- click to select ----
 * The network of "Segment Anything" (Kirillov et al., 2023) and "SAM 2" (Ravi
 * et al., 2024): one part reads the picture once, a small one then answers for
 * any points or box. Names and shapes are those of the ONNX export. */

static uint64_t hash_of(const ie_image *im) {
    const size_t n = (size_t)im->w * (size_t)im->h * 4;
    uint64_t h = 1469598103934665603u ^ (uint64_t)im->w << 32 ^ (uint64_t)im->h, v;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        memcpy(&v, im->px + i, 8);
        h = (h ^ v) * 1099511628211u;
    }
    for (; i < n; i++) h = (h ^ im->px[i]) * 1099511628211u;
    return h | 1; /* 0 = nothing seen */
}

static bool read_picture(engine *e, const ie_image *in, char *err, size_t errlen) {
    const model *m = e->m;
    const uint64_t hash = hash_of(in);
    if (hash == e->seen_hash) return true;
    for (int i = 0; i < 3; i++) {
        if (e->seen[i]) e->ort->ReleaseValue(e->seen[i]);
        e->seen[i] = NULL;
    }
    e->seen_hash = 0;
    const int side = m->size;
    const size_t n = (size_t)side * (size_t)side;
    ie_image sent = { 0, 0, NULL };
    float *pix = (float *)malloc(n * 3 * sizeof(float));
    if (!pix || !ie_image_resize(&sent, in, side, side, false)) {
        snprintf(err, errlen, "Out of memory.");
        free(pix);
        return false;
    }
    for (size_t i = 0; i < n; i++)
        for (size_t c = 0; c < 3; c++) pix[c * n + i] = ((float)sent.px[i * 4 + c] / 255.0f - m->mean[c]) / m->std[c];
    ie_image_free(&sent);
    OrtValue *iv = NULL;
    const int64_t shape[4] = { 1, 3, side, side };
    const char *in_name = e->in_name[0];
    static const char *const GIVES[3] = { "image_embeddings.0", "image_embeddings.1", "image_embeddings.2" };
    bool ok = !bad(e,
                   e->ort->CreateTensorWithDataAsOrtValue(e->mem, pix, n * 3 * sizeof(float), shape, 4,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv),
                   err, errlen);
    if (ok) {
        ok = !bad(e, e->ort->Run(e->session, NULL, &in_name, (const OrtValue *const *)&iv, 1, GIVES, 3, e->seen), err,
                  errlen);
        if (!ok && e->fast)
            ok = start_session(e, m->graph[0] ? m->graph : m->file, false, err, errlen) &&
                 !bad(e, e->ort->Run(e->session, NULL, &in_name, (const OrtValue *const *)&iv, 1, GIVES, 3, e->seen),
                      err, errlen);
    }
    if (iv) e->ort->ReleaseValue(iv);
    free(pix);
    if (ok) e->seen_hash = hash;
    return ok;
}

/* "x,y,in;..." or "x0,y0,x1,y1": up to max numbers. */
static int numbers(const char *text, float *out, int max) {
    int n = 0;
    while (text && *text && n < max) {
        out[n++] = ip_number(text, 0.0f);
        text = strpbrk(text, ",;");
        while (text && (*text == ',' || *text == ';')) text++;
    }
    return n;
}

enum { MAX_POINTS = 32 };

/* One answer of the small part: scores on a coarse grid, above 0 = object. */
typedef struct answer {
    float *logit; /* malloc'd */
    int w, h;
} answer;

/* Whether the grid has the point inside. x and y run from 0 to 1. */
static bool covers(const float *mask, int w, int h, float x, float y) {
    int px = (int)(x * (float)w), py = (int)(y * (float)h);
    px = px < 0 ? 0 : px >= w ? w - 1 : px;
    py = py < 0 ? 0 : py >= h ? h - 1 : py;
    return mask[(size_t)py * (size_t)w + (size_t)px] > 0.0f;
}

/* p holds x, y and in of each point; box may be NULL. */
static bool decode(engine *e, const float *p, int points, const float *box, answer *a, char *err, size_t errlen) {
    const float side = (float)e->m->size;
    float at[MAX_POINTS * 2 + 1] = { 0 }, frame[4] = { 0 };
    int64_t label[MAX_POINTS + 1] = { 0 };
    const int boxes = box ? 1 : 0;
    for (int i = 0; i < points; i++) {
        at[i * 2] = p[i * 3] * side;
        at[i * 2 + 1] = p[i * 3 + 1] * side;
        label[i] = p[i * 3 + 2] > 0.5f;
    }
    for (int i = 0; box && i < 4; i++) frame[i] = box[i] * side;

    OrtValue *iv[3] = { NULL, NULL, NULL }, *ov[2] = { NULL, NULL };
    const int64_t pshape[4] = { 1, 1, points, 2 }, lshape[3] = { 1, 1, points }, bshape[3] = { 1, boxes, 4 };
    static const char *const TAKES[6] = { "input_points",       "input_labels",       "input_boxes",
                                          "image_embeddings.0", "image_embeddings.1", "image_embeddings.2" };
    static const char *const GIVES[2] = { "iou_scores", "pred_masks" };
    bool ok = !bad(e,
                   e->ort->CreateTensorWithDataAsOrtValue(e->mem, at, (size_t)points * 2 * sizeof(float), pshape, 4,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv[0]),
                   err, errlen) &&
              !bad(e,
                   e->ort->CreateTensorWithDataAsOrtValue(e->mem, label, (size_t)points * sizeof(int64_t), lshape, 3,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &iv[1]),
                   err, errlen) &&
              !bad(e,
                   e->ort->CreateTensorWithDataAsOrtValue(e->mem, frame, (size_t)boxes * sizeof frame, bshape, 3,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv[2]),
                   err, errlen);
    if (ok) {
        const OrtValue *all[6] = { iv[0], iv[1], iv[2], e->seen[0], e->seen[1], e->seen[2] };
        ok = !bad(e, e->ort->Run(e->decoder, NULL, TAKES, all, 6, GIVES, 2, ov), err, errlen);
    }
    /* Three guesses, [1, 1, 3, h, w], and how good each is thought to be. */
    OrtTensorTypeAndShapeInfo *info = NULL;
    size_t dims = 0;
    int64_t dim[5] = { 0 };
    float *score = NULL, *logit = NULL;
    ok = ok && !bad(e, e->ort->GetTensorTypeAndShape(ov[1], &info), err, errlen) &&
         !bad(e, e->ort->GetDimensionsCount(info, &dims), err, errlen);
    if (ok) {
        ok = dims == 5 && !bad(e, e->ort->GetDimensions(info, dim, dims), NULL, 0) && dim[2] >= 1 && dim[3] >= 2 &&
             dim[4] >= 2 && !bad(e, e->ort->GetTensorMutableData(ov[0], (void **)&score), NULL, 0) &&
             !bad(e, e->ort->GetTensorMutableData(ov[1], (void **)&logit), NULL, 0);
        if (!ok) snprintf(err, errlen, "The model's output has an unexpected form.");
    }
    if (ok) {
        a->h = (int)dim[3];
        a->w = (int)dim[4];
        const size_t n = (size_t)a->w * (size_t)a->h;
        /* The guess that agrees with most points, then the best thought of. */
        int best = 0, most = -1;
        for (int i = 0; i < (int)dim[2]; i++) {
            int agree = 0;
            for (int k = 0; k < points; k++)
                agree += covers(logit + (size_t)i * n, a->w, a->h, p[k * 3], p[k * 3 + 1]) == (p[k * 3 + 2] > 0.5f);
            if (agree > most || (agree == most && score[i] > score[best])) {
                best = i;
                most = agree;
            }
        }
        a->logit = (float *)malloc(n * sizeof(float));
        ok = a->logit != NULL;
        if (ok)
            memcpy(a->logit, logit + (size_t)best * n, n * sizeof(float));
        else
            snprintf(err, errlen, "Out of memory.");
    }
    if (info) e->ort->ReleaseTensorTypeAndShapeInfo(info);
    for (int i = 0; i < 2; i++)
        if (ov[i]) e->ort->ReleaseValue(ov[i]);
    for (int i = 0; i < 3; i++)
        if (iv[i]) e->ort->ReleaseValue(iv[i]);
    return ok;
}

static bool select_object(engine *e, const ie_infer_request *q, const ie_image *in, ip_output *out, char *err,
                          size_t errlen) {
    float p[MAX_POINTS * 3], box[4];
    const int points = numbers(ip_param(q, "points", ""), p, MAX_POINTS * 3) / 3;
    const bool boxed = numbers(ip_param(q, "box", ""), box, 4) == 4;
    if (!points && !boxed) {
        snprintf(err, errlen, "Click the object first.");
        return false;
    }
    answer all = { NULL, 0, 0 };
    bool ok = read_picture(e, in, err, errlen) && decode(e, p, points, boxed ? box : NULL, &all, err, errlen);
    /* A part that was added but lies apart is not in the answer. Ask for it by
     * itself, with the places to leave out, and put the two together. */
    for (int i = 0; ok && i < points; i++) {
        if (p[i * 3 + 2] <= 0.5f || covers(all.logit, all.w, all.h, p[i * 3], p[i * 3 + 1])) continue;
        float one[MAX_POINTS * 3];
        int n = 0;
        for (int k = 0; k < points; k++)
            if (k == i || p[k * 3 + 2] <= 0.5f) memcpy(one + 3 * n++, p + 3 * k, 3 * sizeof(float));
        answer part = { NULL, 0, 0 };
        ok = decode(e, one, n, NULL, &part, err, errlen);
        for (size_t k = 0; ok && part.w == all.w && part.h == all.h && k < (size_t)all.w * (size_t)all.h; k++)
            if (part.logit[k] > all.logit[k]) all.logit[k] = part.logit[k];
        free(part.logit);
    }
    if (ok && !(ok = ie_image_alloc(&out->image[0], in->w, in->h))) snprintf(err, errlen, "Out of memory.");
    if (ok) {
        const int mh = all.h, mw = all.w;
        const float *mask = all.logit;
        /* Enlarge the scores, not the finished mask, so that the edge stays
         * smooth; above 0 is the object. About one pixel is left soft. */
        const float steep = (float)(in->w > in->h ? in->w : in->h) / (float)mw / 4.0f;
        const float k = steep > 1.0f ? steep : 1.0f;
        for (int y = 0; y < in->h; y++) {
            float fy = ((float)y + 0.5f) * (float)mh / (float)in->h - 0.5f;
            fy = fy < 0 ? 0 : fy > (float)(mh - 1) ? (float)(mh - 1) : fy;
            const int y0 = (int)fy < mh - 2 ? (int)fy : mh - 2;
            const float ty = fy - (float)y0;
            for (int x = 0; x < in->w; x++) {
                float fx = ((float)x + 0.5f) * (float)mw / (float)in->w - 0.5f;
                fx = fx < 0 ? 0 : fx > (float)(mw - 1) ? (float)(mw - 1) : fx;
                const int x0 = (int)fx < mw - 2 ? (int)fx : mw - 2;
                const float tx = fx - (float)x0;
                const float *r = mask + (size_t)y0 * (size_t)mw + (size_t)x0;
                const float v = (r[0] * (1 - tx) + r[1] * tx) * (1 - ty) + (r[mw] * (1 - tx) + r[mw + 1] * tx) * ty;
                uint8_t *d = out->image[0].px + ((size_t)y * (size_t)in->w + (size_t)x) * 4;
                d[0] = d[1] = d[2] = to_byte((v * k + 0.5f) * 255.0f);
                d[3] = 255;
            }
        }
        out->count = 1;
    }
    free(all.logit);
    return ok;
}

/* ---- image from text ---- */

typedef struct tensor {
    const char *name;
    void *data;
    int64_t dim[4];
    size_t dims;
    bool whole; /* 64-bit integers rather than 32-bit floats */
} tensor;

static size_t tensor_size(const tensor *t) {
    size_t n = 1;
    for (size_t i = 0; i < t->dims; i++) n *= (size_t)t->dim[i];
    return n;
}

/* Runs the loaded network. The results, of the sizes given, are copied out. */
static bool infer(const engine *e, const tensor *in, size_t n_in, const tensor *out, size_t n_out, char *err,
                  size_t errlen) {
    OrtValue *iv[5] = { NULL }, *ov[2] = { NULL };
    const char *in_names[5], *out_names[2];
    bool ok = n_in <= 5 && n_out <= 2;
    for (size_t i = 0; ok && i < n_in; i++) {
        in_names[i] = in[i].name;
        ok = !bad(e,
                  e->ort->CreateTensorWithDataAsOrtValue(
                      e->mem, in[i].data, tensor_size(&in[i]) * (in[i].whole ? 8 : 4), in[i].dim, in[i].dims,
                      in[i].whole ? ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64 : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv[i]),
                  err, errlen);
    }
    for (size_t i = 0; ok && i < n_out; i++) out_names[i] = out[i].name;
    ok = ok && !bad(e, e->ort->Run(e->session, NULL, in_names, (const OrtValue *const *)iv, n_in, out_names, n_out, ov),
                    err, errlen);
    for (size_t i = 0; ok && i < n_out; i++) {
        OrtTensorTypeAndShapeInfo *info = NULL;
        size_t got = 0;
        ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        void *data = NULL;
        ok = !bad(e, e->ort->GetTensorTypeAndShape(ov[i], &info), err, errlen) &&
             !bad(e, e->ort->GetTensorShapeElementCount(info, &got), err, errlen) &&
             !bad(e, e->ort->GetTensorElementType(info, &type), err, errlen) &&
             !bad(e, e->ort->GetTensorMutableData(ov[i], &data), err, errlen);
        if (ok && (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || got != tensor_size(&out[i]))) {
            snprintf(err, errlen, "The model's output has an unexpected form.");
            ok = false;
        }
        if (ok) memcpy(out[i].data, data, got * sizeof(float));
        if (info) e->ort->ReleaseTensorTypeAndShapeInfo(info);
    }
    for (size_t i = 0; i < n_in && i < 5; i++)
        if (iv[i]) e->ort->ReleaseValue(iv[i]);
    for (size_t i = 0; i < n_out && i < 2; i++)
        if (ov[i]) e->ort->ReleaseValue(ov[i]);
    return ok;
}

/* infer() on the loaded network `name`, and once more on the processor when the
 * graphics card cannot do it. */
static bool infer_or_retry(engine *e, const char *name, const tensor *in, size_t n_in, const tensor *out, size_t n_out,
                           char *err, size_t errlen) {
    if (infer(e, in, n_in, out, n_out, err, errlen)) return true;
    return e->fast && start_session(e, name, false, err, errlen) && infer(e, in, n_in, out, n_out, err, errlen);
}

static void end_session(engine *e) { /* makes room for the next network */
    if (e->session) e->ort->ReleaseSession(e->session);
    e->session = NULL;
}

static df_words *load_words(const model *m) {
    char path[2048];
    size_t vn, mn;
    model_path(m->part[PART_VOCAB], path, sizeof path);
    char *vocab = read_all(path, &vn);
    model_path(m->part[PART_MERGES], path, sizeof path);
    char *merges = read_all(path, &mn);
    df_words *w = vocab && merges ? df_words_new(vocab, vn, merges, mn) : NULL;
    free(vocab);
    free(merges);
    return w;
}

enum { WIDE1 = 768, WIDE2 = 1280, CONTEXT_WIDTH = WIDE1 + WIDE2 };

/* What the two text encoders make of two descriptions, the wanted one and the
 * unwanted one. Nothing unwanted is all zeros, as SDXL was trained. */
static bool encode_text(engine *e, const char *prompt, const char *unwanted, float *context[2], float *pooled[2],
                        char *err, size_t errlen) {
    const char *text[2] = { prompt, unwanted };
    df_words *words = load_words(e->m);
    if (!words) {
        snprintf(err, errlen, "The model's word lists could not be read. Remove its files and get it again.");
        return false;
    }
    float *hidden = (float *)malloc((size_t)DF_TOKENS * WIDE2 * sizeof(float));
    bool ok = hidden != NULL;
    if (!ok) snprintf(err, errlen, "Out of memory.");
    for (int second = 0; ok && second < 2; second++) {
        const int role = second ? PART_TEXT2 : PART_TEXT, wide = second ? WIDE2 : WIDE1, at = second ? WIDE1 : 0;
        ok = start_session(e, e->m->part_graph[role], true, err, errlen);
        for (int k = 0; ok && k < 2; k++) {
            if (!text[k][0]) continue;
            int64_t ids[DF_TOKENS];
            df_tokens(words, text[k], second ? 0 : DF_END, ids);
            const tensor in = { "input_ids", ids, { 1, DF_TOKENS }, 2, true };
            const tensor got[2] = { { "hidden", hidden, { 1, DF_TOKENS, wide }, 3, false },
                                    { "pooled", pooled[k], { 1, WIDE2 }, 2, false } };
            ok = infer_or_retry(e, e->m->part_graph[role], &in, 1, got, second ? 2 : 1, err, errlen);
            for (int t = 0; ok && t < DF_TOKENS; t++)
                memcpy(context[k] + t * CONTEXT_WIDTH + at, hidden + t * wide, (size_t)wide * sizeof(float));
        }
        end_session(e);
    }
    free(hidden);
    df_words_free(words);
    return ok;
}

/* A picture being made. It is done in turns, so that the editor hears how far
 * it is: the words, loading the UNet, each step, then decoding. */
typedef struct making making;
struct making {
    int turn, steps, w, h;
    float guidance, time[DF_MAX_STEPS], sigma[DF_MAX_STEPS + 1], ids[6];
    uint64_t seed;
    char *prompt, *unwanted;
    float *context[2], *pooled[2], *latent, *scaled, *noise, *other, *pix;
};

static void making_free(struct making *g) {
    if (!g) return;
    for (int k = 0; k < 2; k++) {
        free(g->context[k]);
        free(g->pooled[k]);
    }
    free(g->latent);
    free(g->scaled);
    free(g->noise);
    free(g->other);
    free(g->pix);
    free(g->prompt);
    free(g->unwanted);
    free(g);
}

static size_t latent_size(const making *g) { return (size_t)(g->w / 8) * (size_t)(g->h / 8) * 4; }

static char *text_copy(const char *text) {
    const size_t n = strlen(text) + 1;
    char *c = (char *)malloc(n);
    if (c) memcpy(c, text, n);
    return c;
}

/* Takes down what the request asks for; the turns do the work. */
static bool generate(engine *e, const ie_infer_request *q, char *err, size_t errlen) {
    making_free(e->making);
    making *g = e->making = (making *)calloc(1, sizeof *g);
    bool ok = g != NULL;
    if (ok) {
        df_size(q->input.width, q->input.height, &g->w, &g->h);
        /* For tests and the curious: smaller and quicker, at a loss of quality. */
        const int side = (int)ip_param_f(q, "size", 0.0f);
        if (side >= 64 && side <= 2048) g->w = g->h = side / 8 * 8;
        const int steps = (int)ip_param_f(q, "steps", 25.0f);
        g->steps = steps < 1 ? 1 : steps > DF_MAX_STEPS ? DF_MAX_STEPS : steps;
        g->guidance = ip_param_f(q, "guidance", 8.0f);
        g->seed = q->seed;
        g->prompt = text_copy(q->prompt ? q->prompt : "");
        g->unwanted = text_copy(ip_param(q, "negative_prompt", ""));
        const size_t n = latent_size(g);
        for (int k = 0; k < 2; k++) {
            g->context[k] = (float *)calloc((size_t)DF_TOKENS * CONTEXT_WIDTH, sizeof(float));
            g->pooled[k] = (float *)calloc(WIDE2, sizeof(float));
            ok = ok && g->context[k] && g->pooled[k];
        }
        g->latent = (float *)malloc(n * sizeof(float));
        g->scaled = (float *)malloc(n * sizeof(float));
        g->noise = (float *)malloc(n * sizeof(float));
        g->other = (float *)malloc(n * sizeof(float));
        g->pix = (float *)malloc((size_t)g->w * (size_t)g->h * 3 * sizeof(float));
        ok = ok && g->prompt && g->unwanted && g->latent && g->scaled && g->noise && g->other && g->pix;
    }
    if (!ok) snprintf(err, errlen, "Out of memory.");
    return ok;
}

/* One turn of the picture: 1 = more to do, 0 = made, -1 = failed. */
static int step(void *state, ip_output *out, float *progress, char *err, size_t errlen) {
    engine *e = (engine *)state;
    making *g = e->making;
    if (!g) return -1;
    const int lw = g->w / 8, lh = g->h / 8, turn = g->turn++;
    const size_t n = latent_size(g);
    const int turns = g->steps + 3;
    *progress = (float)(turn + 1) / (float)turns;
    if (turn == 0) return encode_text(e, g->prompt, g->unwanted, g->context, g->pooled, err, errlen) ? 1 : -1;
    if (turn == 1) {
        df_schedule(g->steps, g->time, g->sigma);
        if (!start_session(e, e->m->graph, true, err, errlen)) return -1;
        df_noise(g->seed, g->latent, n);
        const float first = sqrtf(g->sigma[0] * g->sigma[0] + 1.0f);
        for (size_t i = 0; i < n; i++) g->latent[i] *= first;
        const float ids[6] = { (float)g->h, (float)g->w, 0.0f, 0.0f, (float)g->h, (float)g->w };
        memcpy(g->ids, ids, sizeof ids);
        return 1;
    }
    bool ok = true;
    if (turn < g->steps + 2) {
        const int s = turn - 2;
        const float shrink = 1.0f / sqrtf(g->sigma[s] * g->sigma[s] + 1.0f);
        for (size_t i = 0; i < n; i++) g->scaled[i] = g->latent[i] * shrink;
        for (int k = 0; ok && k < 2; k++) {
            if (k == 1 && g->guidance == 1.0f) break; /* the unwanted one would count for nothing */
            const tensor in[5] = { { "sample", g->scaled, { 1, 4, lh, lw }, 4, false },
                                   { "timestep", &g->time[s], { 1 }, 1, false },
                                   { "context", g->context[k], { 1, DF_TOKENS, CONTEXT_WIDTH }, 3, false },
                                   { "pooled", g->pooled[k], { 1, WIDE2 }, 2, false },
                                   { "time_ids", g->ids, { 6 }, 1, false } };
            const tensor got = { "noise", k ? g->other : g->noise, { 1, 4, lh, lw }, 4, false };
            ok = infer_or_retry(e, e->m->graph, in, 5, &got, 1, err, errlen);
        }
        const float by = g->sigma[s + 1] - g->sigma[s];
        for (size_t i = 0; ok && i < n; i++) {
            const float eps = g->guidance == 1.0f ? g->noise[i]
                                                  : g->other[i] + g->guidance * (g->noise[i] - g->other[i]);
            g->latent[i] += by * eps;
        }
        return ok ? 1 : -1;
    }
    end_session(e);
    ok = start_session(e, e->m->part_graph[PART_VAE], true, err, errlen);
    if (ok) {
        for (size_t i = 0; i < n; i++) g->latent[i] /= 0.13025f; /* SDXL's scale of latents */
        const tensor in = { "latent", g->latent, { 1, 4, lh, lw }, 4, false };
        const tensor got = { "image", g->pix, { 1, 3, g->h, g->w }, 4, false };
        ok = infer_or_retry(e, e->m->part_graph[PART_VAE], &in, 1, &got, 1, err, errlen);
    }
    end_session(e);
    if (ok) {
        ok = ie_image_alloc(&out->image[0], g->w, g->h);
        if (!ok) snprintf(err, errlen, "Out of memory.");
        const size_t on = (size_t)g->w * (size_t)g->h;
        for (size_t i = 0; ok && i < on; i++) {
            uint8_t *p = out->image[0].px + i * 4;
            for (size_t c = 0; c < 3; c++) p[c] = to_byte((g->pix[c * on + i] + 1.0f) * 127.5f);
            p[3] = 255;
        }
        out->count = ok;
    }
    making_free(g);
    e->making = NULL;
    return ok ? 0 : -1;
}

static bool run(const char *id, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen) {
    (void)id;
    engine *e = (engine *)state;
    const model *m = e->m;
    if (m->task == IE_TASK_PBR_MAPS) return run_pbr(e, q, out, err, errlen);
    if (m->task == IE_TASK_COLOURISE) return run_colourise(e, q, out, err, errlen);
    if (m->task == IE_TASK_TEXT_TO_IMAGE) return generate(e, q, err, errlen);
    const ie_image in = ip_input(q);
    if (m->task == IE_TASK_SELECT) return select_object(e, q, &in, out, err, errlen);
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
    if (ok) {
        ok = !bad(e,
                  e->ort->Run(e->session, NULL, in_names, (const OrtValue *const *)iv, mask ? 2 : 1, &out_name, 1, &ov),
                  err, errlen);
        /* A graphics card can lack the memory or an operation. The processor is slower, but it can. */
        if (!ok && e->fast)
            ok = start_session(e, m->graph[0] ? m->graph : m->file, false, err, errlen) &&
                 !bad(e,
                      e->ort->Run(e->session, NULL, in_names, (const OrtValue *const *)iv, mask ? 2 : 1, &out_name, 1,
                                  &ov),
                      err, errlen);
    }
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

static const ip_plugin PLUGIN = { "onnx-local", configure, model_count, model_info, open_model,
                                  close_model,  NULL,      run,         step };
IP_DEFINE_PLUGIN(PLUGIN)
