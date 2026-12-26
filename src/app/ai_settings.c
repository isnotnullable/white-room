/* SPDX-License-Identifier: MIT */
#include "ai_settings.h"

#include <stdlib.h>
#include <string.h>

#include "ie/ie_platform.h"
#include "secrets.h"
#if defined(IE_MOBILE)
#  include "mobile.h"
#endif
#include "yyjson/yyjson.h"

const ai_task_info AI_TASK[AI_TASKS] = {
    { IE_TASK_INPAINT, "inpaint", "Fill selected area",
      "Replaces the selected area, or what you paint with the AI mask tool, so that it continues the picture around it." },
    { IE_TASK_OUTPAINT, "outpaint", "Extend picture", "Fills transparent areas, or space added around the picture." },
    { IE_TASK_UPSCALE, "upscale", "Upscale", "Makes a larger copy of the picture, as a new image." },
    { IE_TASK_SEAMLESS, "seamless", "Make seamless",
      "Turns the picture into a texture that repeats without visible edges." },
    { IE_TASK_PBR_MAPS, "pbr", "Texture maps (PBR)",
      "Makes height, normal, roughness and other maps of a surface, each into its own texture channel." },
    { IE_TASK_BG_REMOVE, "cutout", "Remove background",
      "Adds a layer with only the main subject and hides the others." },
    { IE_TASK_DEPTH, "depth", "Depth map", "Estimates how near everything is: white is near, black is far." },
    { IE_TASK_TEXT_TO_IMAGE, "generate", "Image from text",
      "Makes a picture or texture from a description, as a new layer." },
    { IE_TASK_FILTER, "restyle", "Change with text",
      "Changes the picture as described. With a mask, only the part under it." },
    { IE_TASK_RESTORE, "restore", "Repair photo",
      "Removes noise, JPEG blocks or motion blur, as a new layer. The model you choose says which of these." },
    { IE_TASK_COLOURISE, "colourise", "Colourise",
      "Gives a black and white photo colour, as a new layer. The colours are a guess." },
};

const ai_template AI_TEMPLATE[AI_TEMPLATES] = {
    { "builtin", "ie_builtin", "Built in", "Works everywhere, without any model.", NULL, NULL, false, false, false,
      false },
    { "local", "ie_onnx_local", "Models on this computer", "Open models that run here. Nothing leaves this computer.",
      NULL, NULL, false, false, false, false },
    { "sdapi", "ie_sdapi", "Stable Diffusion server",
      "A server with the /sdapi/v1 interface, such as Stable Diffusion WebUI, Forge or SD.Next started with its API on.",
      "http://127.0.0.1:7860", "", false, true, false, true },
    { "openai_compatible", "ie_openai_images", "OpenAI-style server",
      "Any other server that offers the /v1/images interface, on your network or rented.", "http://127.0.0.1:8000/v1",
      "", false, true, false, true },
    { "ie_http", "ie_ie_http", "Own model server",
      "A small server you write yourself, for any model. docs/AI_SERVER.md describes it.", "http://127.0.0.1:8910",
      NULL, false, true, false, true },
    { "comfyui", "ie_comfyui", "ComfyUI (SeedVR2)",
      "Upscaling with SeedVR2, which ComfyUI runs on your graphics card. Needs ComfyUI 0.28 or newer with the SeedVR2 models.",
      "http://127.0.0.1:8188", NULL, false, true, false, true },
    { "openai", "ie_openai_images", "OpenAI", "Paid service. Needs an API key from OpenAI.", NULL,
      "gpt-image-2.6-sunburst", true, true, true, true },
    { "google", "ie_google_images", "Google Gemini", "Paid service. Needs an API key from Google AI Studio.", NULL,
      "gemini-3.1-flash-image", true, true, false, true },
    { "stability", "ie_stability_images", "Stability AI", "Paid service. Needs an API key from Stability AI.", NULL,
      NULL, true, true, false, true },
};

#if defined(_WIN32)
#  define LIB_EXT ".dll"
#  define RUNTIME "onnxruntime.dll"
#elif defined(__APPLE__)
#  define LIB_EXT ".dylib"
#  define RUNTIME "libonnxruntime.dylib"
#else
#  define LIB_EXT ".so"
#  define RUNTIME "libonnxruntime.so"
#endif

/* ---- ai.json ---- */

static void get(char *out, size_t cap, yyjson_val *o, const char *key) {
    const char *v = yyjson_get_str(yyjson_obj_get(o, key));
    if (v) SDL_strlcpy(out, v, cap);
}

static yyjson_doc *read_json(const char *path) {
    size_t n = 0;
    char *text = (char *)SDL_LoadFile(path, &n);
    yyjson_doc *d = text ? yyjson_read(text, n, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS) : NULL;
    SDL_free(text);
    return d;
}

static void this_month(char out[8]) {
    SDL_Time t = 0;
    SDL_DateTime d;
    SDL_zero(d);
    if (SDL_GetCurrentTime(&t)) SDL_TimeToDateTime(t, &d, true);
    SDL_snprintf(out, 8, "%04d-%02d", SDL_clamp(d.year, 0, 9999), SDL_clamp(d.month, 0, 99));
}

double ai_spent(ai_connection *c) {
    char now[8];
    this_month(now);
    if (SDL_strcmp(now, c->month) != 0) {
        SDL_strlcpy(c->month, now, sizeof c->month);
        c->spent = 0;
    }
    return c->spent;
}

ai_connection *ai_settings_add(ai_settings *s, int kind) {
    if (s->count >= AI_MAX_CONNECTIONS) return NULL;
    ai_connection *c = &s->c[s->count];
    const ai_template *t = &AI_TEMPLATE[kind];
    SDL_zerop(c);
    c->kind = kind;
    c->enabled = true;
    if (kind < AI_FIRST_ADDED)
        SDL_strlcpy(c->id, t->key, sizeof c->id);
    else
        for (int n = 1;; n++) {
            SDL_snprintf(c->id, sizeof c->id, "%s-%d", t->key, n);
            bool taken = false;
            for (int i = 0; i < s->count; i++) taken = taken || !SDL_strcmp(s->c[i].id, c->id);
            if (!taken) break;
        }
    if (t->endpoint) SDL_strlcpy(c->endpoint, t->endpoint, sizeof c->endpoint);
    if (t->model) SDL_strlcpy(c->model, t->model, sizeof c->model);
    if (t->quality) SDL_strlcpy(c->quality, "medium", sizeof c->quality);
    s->count++;
    return c;
}

void ai_settings_remove(ai_settings *s, int i) {
    if (i < AI_FIRST_ADDED || i >= s->count) return;
    if (s->c[i].key_saved) secret_delete(s->c[i].id);
    SDL_memset(s->c[i].key, 0, sizeof s->c[i].key);
    SDL_memmove(&s->c[i], &s->c[i + 1], (size_t)(s->count - i - 1) * sizeof s->c[0]);
    s->count--;
}

void ai_settings_prefer(ai_settings *s, int task, const char *ref) {
    int at = 0;
    while (at < AI_ORDER - 1 && SDL_strcmp(s->order[task][at], ref) != 0) at++;
    SDL_memmove(s->order[task][1], s->order[task][0], (size_t)at * sizeof s->order[0][0]);
    SDL_strlcpy(s->order[task][0], ref, sizeof s->order[0][0]);
}

/* Settings and downloaded models. The app was called img_edit_modern first, and
 * a folder from that time stays in use, because models can be gigabytes. */
void ai_settings_folder(char *out, size_t cap) {
    char old[1024];
    char *pref = SDL_GetPrefPath(NULL, "White Room");
    SDL_strlcpy(out, pref ? pref : "", cap);
    SDL_free(pref);
    const size_t n = SDL_strlen(out), tail = sizeof "White Room/" - 1;
    if (n < tail) return;
    SDL_snprintf(old, sizeof old, "%.*simg_edit_modern%c", (int)(n - tail), out, out[n - 1]);
    /* Removing works only on an empty folder, so one already in use stays. */
    if (!SDL_GetPathInfo(old, NULL) || !SDL_RemovePath(out)) return;
    SDL_strlcpy(out, old, cap);
}

void ai_settings_load(ai_settings *s) {
    char path[1200], exe[1024];
    SDL_zerop(s);
    ai_settings_folder(s->folder, sizeof s->folder);
    SDL_snprintf(s->models_dir, sizeof s->models_dir, "%smodels", s->folder);
    SDL_CreateDirectory(s->models_dir);
#if defined(IE_MOBILE)
    (void)exe;
    SDL_strlcpy(s->app_dir, mobile_data_dir(), sizeof s->app_dir);
#else
    if (ie_exe_path(exe, sizeof exe)) {
        char *cut = SDL_strrchr(exe, '/'), *back = SDL_strrchr(exe, '\\');
        if (back > cut) cut = back;
        if (cut) *cut = 0;
#  if defined(__APPLE__)
        SDL_strlcat(exe, "/../Resources", sizeof exe);
#  endif
        SDL_strlcpy(s->app_dir, exe, sizeof s->app_dir);
    }
#endif
    ai_settings_add(s, AI_BUILTIN);
    ai_settings_add(s, AI_LOCAL);
    SDL_snprintf(path, sizeof path, "%sai.json", s->folder);
    yyjson_doc *d = read_json(path);
    yyjson_val *root = yyjson_doc_get_root(d), *o;
    size_t i, max;
    yyjson_arr_foreach(yyjson_obj_get(root, "connections"), i, max, o) {
        for (int t = AI_FIRST_ADDED; t < AI_TEMPLATES; t++) {
            if (!yyjson_equals_str(yyjson_obj_get(o, "type"), AI_TEMPLATE[t].key)) continue;
            ai_connection *c = ai_settings_add(s, t);
            if (!c) break;
            get(c->id, sizeof c->id, o, "id");
            get(c->endpoint, sizeof c->endpoint, o, "endpoint");
            get(c->model, sizeof c->model, o, "model");
            get(c->quality, sizeof c->quality, o, "quality");
            get(c->price, sizeof c->price, o, "price");
            get(c->cap, sizeof c->cap, o, "monthly_cap");
            get(c->month, sizeof c->month, o, "month");
            c->spent = yyjson_get_num(yyjson_obj_get(o, "spent"));
            c->enabled = yyjson_get_bool(yyjson_obj_get(o, "enabled"));
            c->key_saved = yyjson_get_bool(yyjson_obj_get(o, "key_saved"));
        }
    }
    for (int t = 0; t < AI_TASKS; t++)
        yyjson_arr_foreach(yyjson_obj_get(yyjson_obj_get(root, "order"), AI_TASK[t].key), i, max,
                           o) if (i < AI_ORDER && yyjson_is_str(o))
            SDL_strlcpy(s->order[t][i], yyjson_get_str(o), sizeof s->order[t][i]);
    yyjson_doc_free(d);
}

bool ai_settings_save(const ai_settings *s) {
    char path[1200], part[1200];
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    if (!d) return false;
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d), *order = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "connections", arr);
    for (int i = AI_FIRST_ADDED; i < s->count; i++) {
        const ai_connection *c = &s->c[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_str(d, o, "type", AI_TEMPLATE[c->kind].key);
        yyjson_mut_obj_add_str(d, o, "id", c->id);
        yyjson_mut_obj_add_str(d, o, "endpoint", c->endpoint);
        yyjson_mut_obj_add_str(d, o, "model", c->model);
        yyjson_mut_obj_add_str(d, o, "quality", c->quality);
        yyjson_mut_obj_add_str(d, o, "price", c->price);
        yyjson_mut_obj_add_str(d, o, "monthly_cap", c->cap);
        yyjson_mut_obj_add_str(d, o, "month", c->month);
        yyjson_mut_obj_add_real(d, o, "spent", c->spent);
        yyjson_mut_obj_add_bool(d, o, "enabled", c->enabled);
        yyjson_mut_obj_add_bool(d, o, "key_saved", c->key_saved);
    }
    yyjson_mut_obj_add_val(d, root, "order", order);
    for (int t = 0; t < AI_TASKS; t++) {
        yyjson_mut_val *a = yyjson_mut_obj_add_arr(d, order, AI_TASK[t].key);
        for (int k = 0; k < AI_ORDER; k++)
            if (s->order[t][k][0]) yyjson_mut_arr_add_str(d, a, s->order[t][k]);
    }
    size_t n = 0;
    char *text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &n);
    yyjson_mut_doc_free(d);
    SDL_snprintf(path, sizeof path, "%sai.json", s->folder);
    SDL_snprintf(part, sizeof part, "%sai.json.part", s->folder);
    const bool ok = text && SDL_SaveFile(part, text, n) && SDL_RenamePath(part, path);
    free(text);
    return ok;
}

/* ---- messages to the host ---- */

char *ai_request_json(const ai_settings *s, ai_connection *c, const ai_request *r) {
    const ai_template *t = &AI_TEMPLATE[c->kind];
    char path[1300], cat[1300];
    if (c->key_saved && !c->key[0]) secret_load(c->id, c->key, sizeof c->key);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    if (!d) return NULL;
    yyjson_mut_val *o = yyjson_mut_obj(d), *set = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
#if defined(IE_MOBILE)
    SDL_snprintf(path, sizeof path, "static:%s", t->plugin);
#else
    SDL_snprintf(path, sizeof path, "%s/plugins/%s" LIB_EXT, s->app_dir, t->plugin);
#endif
    SDL_snprintf(cat, sizeof cat, "%s/ai_models.json", s->app_dir);
    yyjson_mut_obj_add_str(d, o, "plugin", path);
    yyjson_mut_obj_add_val(d, o, "settings", set);
    if (c->kind == AI_LOCAL) {
        yyjson_mut_obj_add_str(d, set, "models_dir", s->models_dir);
        yyjson_mut_obj_add_str(d, set, "app_dir", s->app_dir);
        yyjson_mut_obj_add_str(d, set, "catalog", cat);
    }
    if (t->endpoint && c->endpoint[0]) yyjson_mut_obj_add_str(d, set, "endpoint", c->endpoint);
    if (t->model && c->model[0]) yyjson_mut_obj_add_str(d, set, "model", c->model);
    if (t->quality) yyjson_mut_obj_add_str(d, set, "quality", c->quality);
    if (t->price && c->price[0]) yyjson_mut_obj_add_str(d, set, "price", c->price);
    if (c->key[0]) yyjson_mut_obj_add_str(d, set, "api_key", c->key);
    if (r) {
        yyjson_mut_val *p = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "model", r->model);
        yyjson_mut_obj_add_int(d, o, "task", r->task);
        yyjson_mut_obj_add_int(d, o, "w", r->w);
        yyjson_mut_obj_add_int(d, o, "h", r->h);
        yyjson_mut_obj_add_str(d, o, "prompt", r->prompt ? r->prompt : "");
        yyjson_mut_obj_add_uint(d, o, "seed", r->seed);
        yyjson_mut_obj_add_int(d, o, "scale", r->scale);
        yyjson_mut_obj_add_bool(d, o, "wrap", r->wrap);
        yyjson_mut_obj_add_bool(d, o, "local_only", r->local_only);
        yyjson_mut_obj_add_bool(d, o, "keep", r->keep);
        for (int i = 0; i < r->param_count; i++) yyjson_mut_obj_add_str(d, p, r->params[i].key, r->params[i].value);
        yyjson_mut_obj_add_val(d, o, "params", p);
    }
    char *text = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(d);
    char *out = text ? SDL_strdup(text) : NULL;
    if (text) SDL_memset(text, 0, SDL_strlen(text));
    free(text);
    return out;
}

/* ---- downloadable models ---- */

int ai_catalog(const ai_settings *s, ai_download *out, int max) {
    static const struct {
        const char *name;
        ie_task task;
    } NAMES[] = { { "inpaint", IE_TASK_INPAINT },
                  { "upscale", IE_TASK_UPSCALE },
                  { "background_removal", IE_TASK_BG_REMOVE },
                  { "depth", IE_TASK_DEPTH },
                  { "edit", IE_TASK_FILTER },
                  { "restore", IE_TASK_RESTORE },
                  { "pbr", IE_TASK_PBR_MAPS },
                  { "colourise", IE_TASK_COLOURISE },
#if !defined(IE_MOBILE) /* too large for a phone */
                  { "text_to_image", IE_TASK_TEXT_TO_IMAGE }
#endif
    };
    char path[1300];
    int n = 0;
    SDL_snprintf(path, sizeof path, "%s/ai_models.json", s->app_dir);
    yyjson_doc *d = read_json(path);
    yyjson_val *o;
    size_t i, count;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "models"), i, count, o) {
        if (n == max) break;
        ai_download *m = &out[n];
        SDL_zerop(m);
        get(m->id, sizeof m->id, o, "id");
        get(m->name, sizeof m->name, o, "name");
        get(m->file, sizeof m->file, o, "file");
        get(m->license, sizeof m->license, o, "license");
        get(m->license_url, sizeof m->license_url, o, "license_url");
        get(m->url, sizeof m->url, o, "url");
        get(m->source, sizeof m->source, o, "source");
        get(m->sha256, sizeof m->sha256, o, "sha256");
        get(m->note, sizeof m->note, o, "note");
        m->bytes = yyjson_get_uint(yyjson_obj_get(o, "bytes"));
        m->task = -1;
        const char *task = yyjson_get_str(yyjson_obj_get(o, "task"));
        for (size_t k = 0; k < SDL_arraysize(NAMES); k++)
            if (task && !SDL_strcmp(task, NAMES[k].name))
                for (int t = 0; t < AI_TASKS; t++)
                    if (AI_TASK[t].task == NAMES[k].task) m->task = t;
        if (!m->file[0] || SDL_strpbrk(m->file, "/\\:")) continue;
#if defined(IE_MOBILE)
        if (task && !SDL_strcmp(task, "text_to_image")) continue;
#endif
        SDL_snprintf(path, sizeof path, "%s/%s", s->models_dir, m->file);
        m->installed = SDL_GetPathInfo(path, NULL);
        const char *old = yyjson_get_str(yyjson_obj_get(o, "old_file"));
        if (!m->installed && old && !SDL_strpbrk(old, "/\\:")) {
            SDL_snprintf(path, sizeof path, "%s/%s", s->models_dir, old);
            m->installed = SDL_GetPathInfo(path, NULL);
        }
        m->total = m->bytes;
        m->have = m->installed ? m->bytes : 0;
        yyjson_val *part;
        size_t k, parts;
        bool named = false;
        yyjson_arr_foreach(yyjson_obj_get(o, "more"), k, parts, part) {
            char file[sizeof m->file];
            get(file, sizeof file, part, "file");
            const uint64_t bytes = yyjson_get_uint(yyjson_obj_get(part, "bytes"));
            if (!file[0] || SDL_strpbrk(file, "/\\:")) continue;
            SDL_snprintf(path, sizeof path, "%s/%s", s->models_dir, file);
            m->total += bytes;
            if (SDL_GetPathInfo(path, NULL))
                m->have += bytes;
            else if (!named) {
                named = true;
                m->installed = false;
                SDL_strlcpy(m->file, file, sizeof m->file);
                get(m->url, sizeof m->url, part, "url");
                get(m->sha256, sizeof m->sha256, part, "sha256");
                m->bytes = bytes;
            }
        }
        n++;
    }
    yyjson_doc_free(d);
    return n;
}

#if defined(_WIN32)
#  define SYSTEM "windows"
#elif defined(__APPLE__)
#  define SYSTEM "macos"
#else
#  define SYSTEM "linux"
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#  define PROCESSOR "arm64"
#elif defined(__x86_64__) || defined(_M_X64)
#  define PROCESSOR "x64"
#else
#  define PROCESSOR "other"
#endif

bool ai_runtime_offer(const ai_settings *s, ai_runtime *out) {
    SDL_zerop(out);
#if !defined(IE_MOBILE) /* phones have it in the app */
    char path[1300];
    SDL_snprintf(path, sizeof path, "%s/ai_models.json", s->app_dir);
    yyjson_doc *d = read_json(path);
    yyjson_val *o, *k, *v;
    size_t i, count, f, files;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "runtime"), i, count, o) {
        if (!yyjson_equals_str(yyjson_obj_get(o, "system"), SYSTEM "-" PROCESSOR)) continue;
        get(out->version, sizeof out->version, o, "version");
        get(out->license, sizeof out->license, o, "license");
        get(out->license_url, sizeof out->license_url, o, "license_url");
        get(out->url, sizeof out->url, o, "url");
        get(out->sha256, sizeof out->sha256, o, "sha256");
        out->bytes = yyjson_get_uint(yyjson_obj_get(o, "bytes"));
        yyjson_obj_foreach(yyjson_obj_get(o, "files"), f, files, k, v) {
            const char *as = yyjson_get_str(v);
            if (out->files == (int)SDL_arraysize(out->name) || !as || SDL_strpbrk(as, "/\\:")) continue;
            SDL_strlcpy(out->name[out->files], yyjson_get_str(k), sizeof out->name[0]);
            SDL_strlcpy(out->as[out->files++], as, sizeof out->as[0]);
        }
        break;
    }
    yyjson_doc_free(d);
#else
    (void)s;
#endif
    return out->files > 0 && !SDL_strncmp(out->url, "https://", 8) && SDL_strlen(out->sha256) == 64;
}

bool ai_runtime_slow(const ai_settings *s) {
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
    static const char *const FAST[] = { "DirectML.dll", "onnxruntime_providers_cuda.dll" };
    char path[1300];
    if (!ai_runtime_present(s)) return false;
    for (int i = 0; i < 2; i++) {
        SDL_snprintf(path, sizeof path, "%s/%s", s->models_dir, FAST[i]);
        if (SDL_GetPathInfo(path, NULL)) return false;
        SDL_snprintf(path, sizeof path, "%s/%s", s->app_dir, FAST[i]);
        if (SDL_GetPathInfo(path, NULL)) return false;
    }
    return true;
#else
    (void)s;
    return false;
#endif
}

bool ai_runtime_present(const ai_settings *s) {
#if defined(IE_ORT_LINKED)
    (void)s;
    return true;
#elif defined(__ANDROID__)
    static int found = -1; /* it comes with the app, under a name the system resolves */
    (void)s;
    if (found < 0) found = SDL_LoadObject(RUNTIME) != NULL;
    return found == 1;
#else
    char path[1300];
    SDL_snprintf(path, sizeof path, "%s/" RUNTIME, s->models_dir);
    if (SDL_GetPathInfo(path, NULL)) return true;
    SDL_snprintf(path, sizeof path, "%s/" RUNTIME, s->app_dir);
    return SDL_GetPathInfo(path, NULL);
#endif
}
