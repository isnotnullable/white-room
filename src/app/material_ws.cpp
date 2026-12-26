/* SPDX-License-Identifier: MIT */
#include "ie/ie_layout.h"
#include "material_ws.h"
#include "theme.h"

#include "ai_settings.h"
#include "bake_job.h"
#include "code_edit.h"
#include "edit_tools.h"
#include "files.h"
#include "ie/ie_examples.h"
#include "ie/ie_export.h"
#include "ie/ie_hlsl.h"
#include "ie/ie_mesh.h"
#include "ie/ie_shader.h"
#include "imgui.h"
#include "render3d.h"
#include "shader_library.h"

#include <stdlib.h>

/* Attachments in the project file. */
#define KEY_MODEL  "model" /* a .glb, or "shape:Cube" */
#define KEY_SHADER "shader.hlsl"
#define KEY_VALUES "shader.values"
#define STYLE_FILE "shader_highlighting.ini" /* in the user's folder */

#define TEXT_MAX         (256 * 1024)
#define MAX_TEXTURE_SIDE 4096
#define PREVIEW_SIDE     1024

enum { FILE_NONE, FILE_MODEL, FILE_DETAIL, FILE_SHADER_OPEN, FILE_SHADER_SAVE, FILE_EXPORT, FILE_EXPORT_GLB };

struct compile_job {
    SDL_Thread *thread;
    SDL_AtomicInt done;
    r3d *r;
    ie_shader *shader;
    r3d_code *code;
    char messages[8192];
};

struct matws {
    SDL_Window *win;
    SDL_Renderer *ren;
    Uint32 ev_file;
    int dialog;   /* FILE_... that is showing */
    int ask_path; /* FILE_... to be typed in, without a system dialog */
    char typed[1024];

    bool open, want_open;
    int layout;  /* 0 image, 1 both, 2 model */
    bool seen;   /* was open before */
    float split; /* share of the image in "both" */

    /* 3D */
    r3d *r;
    char r_error[400];
    bool r_tried;
    SDL_Texture *tex;
    int tex_w, tex_h;
    uint8_t *px;
    r3d_scene scene, drawn;
    bool redraw;
    float yaw, pitch, dist, centre[3];
    float light_yaw, light_pitch;
    bool playing;
    Uint64 clock;
    double time;

    /* document */
    const ie_doc *doc;
    uint32_t extras; /* attachment version that was read */
    ie_material *mat;
    uint64_t model_key, shader_key, values_key;
    ie_mesh *mesh, *detail;
    ie_bvh *bvh, *detail_bvh;
    ie_uvmap *uvmap;
    bool mesh_new, frame_model;
    char detail_name[128];

    /* shader */
    char *text;            /* TEXT_MAX */
    bool text_dirty;       /* differs from what was compiled last */
    bool text_uncommitted; /* differs from the document */
    Uint64 text_changed;
    ie_shader *shader; /* matches program */
    r3d_program *program;
    compile_job *job;
    char messages[8192];
    bool failed;
    code_mark mark; /* a line picked from the colour list */

    /* how the text is coloured */
    ie_hlsl_style *style;
    char style_path[1200]; /* the user's own file, which need not be there */
    char style_error[200];
    SDL_Time style_time; /* of the file as last read; 0 when there was none */
    Uint64 style_next;
    char *watch; /* .hlsl file to reload when it changes */
    SDL_Time watch_time;
    Uint64 watch_next;
    SDL_Texture *image_tex;
    int image_w, image_h;
    bool image_dirty;

    /* painting */
    bool paint_mode, stroking, have_last;
    float last_x, last_y;
    int docw, doch; /* document size that mat, uvmap and bake are for */
    bool also[IE_CH_COUNT];
    float also_value[IE_CH_COUNT][3];

    /* tools */
    float normal_strength;
    bool normal_wrap;
    bake_job *bake;
    ie_bake_kind bake_kind;
    int bake_samples;
    float bake_distance, bake_reach;
    int preset;
    bool ktx2;
    char *export_dir;
    bool ask_replace;
    int tab;
    int replace_count;
};

/* ---- small helpers ---- */

static void say(const matws_host *h, const char *fmt, ...) {
    char t[256];
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    h->status(h->user, t);
}

static uint64_t key_of(const void *p, size_t n) {
    if (!p) return 0;
    /* Position, length, and the content of both ends: enough to see a change. */
    const size_t part = SDL_min(n, (size_t)65536);
    const Uint32 a = SDL_murmur3_32(p, part, 1), b = SDL_murmur3_32((const char *)p + (n - part), part, 2);
    return (((uint64_t)a << 32 | b) ^ (uint64_t)n * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)p) | 1u;
}

static void base_name(const char *path, char *out, size_t cap) {
    SDL_strlcpy(out, path ? app_basename(path) : "material", cap);
    char *dot = SDL_strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

static float density(const matws *m) {
    const float d = SDL_GetWindowPixelDensity(m->win);
    return d > 0 ? d : 1;
}

/* ---- life cycle ---- */

static void reset_camera(matws *m) {
    float size = 0;
    for (int i = 0; i < 3 && m->mesh; i++) {
        const float e = m->mesh->hi[i] - m->mesh->lo[i];
        size += e * e;
        m->centre[i] = (m->mesh->hi[i] + m->mesh->lo[i]) * 0.5f;
    }
    size = SDL_max(SDL_sqrtf(size), 1e-4f);
    const bool flat = m->mesh && m->mesh->hi[1] - m->mesh->lo[1] < size * 0.02f;
    m->yaw = 0.6f;
    m->pitch = flat ? 0.8f : 0.35f; /* look down on what lies flat */
    m->dist = size * 1.25f;
    m->redraw = true;
}

matws *matws_new(SDL_Window *w, SDL_Renderer *r) {
    matws *m = (matws *)SDL_calloc(1, sizeof *m);
    if (!m) return NULL;
    char folder[1024];
    ai_settings_folder(folder, sizeof folder);
    SDL_snprintf(m->style_path, sizeof m->style_path, "%s" STYLE_FILE, folder);
    m->text = (char *)SDL_calloc(1, TEXT_MAX);
    if (!m->text) {
        SDL_free(m);
        return NULL;
    }
    m->win = w;
    m->ren = r;
    m->ev_file = SDL_RegisterEvents(1);
    m->layout = 1;
    m->split = 0.42f;
    m->light_yaw = 0.9f;
    m->light_pitch = 0.8f;
    r3d_scene *s = &m->scene;
    s->fov = 0.7f;
    s->light_strength = 1.6f;
    s->environment = 0.8f;
    s->exposure = 1;
    s->repeat = 1;
    s->light_colour[0] = 1;
    s->light_colour[1] = 0.97f;
    s->light_colour[2] = 0.92f;
    s->background[0] = s->background[1] = 0.13f;
    s->background[2] = 0.14f;
    s->height_strength = 0;
    for (int c = 0; c < IE_CH_COUNT; c++)
        for (int k = 0; k < 3; k++) m->also_value[c][k] = 0.5f;
    /* Values that differ from what is there without a layer. */
    for (int k = 0; k < 3; k++) {
        m->also_value[IE_CH_ROUGHNESS][k] = 0.2f;
        m->also_value[IE_CH_HEIGHT][k] = 1;
        m->also_value[IE_CH_METALLIC][k] = 1;
        m->also_value[IE_CH_EMISSIVE][k] = 1;
    }
    m->normal_strength = 8;
    m->normal_wrap = true;
    m->bake_kind = IE_BAKE_AO;
    m->bake_samples = 128;
    m->bake_distance = 0.02f;
    m->bake_reach = 0.5f;
    m->clock = SDL_GetTicks();
    return m;
}

static void drop_job(matws *m) {
    if (!m->job) return;
    SDL_WaitThread(m->job->thread, NULL);
    r3d_code_free(m->job->code);
    ie_shader_free(m->job->shader);
    SDL_free(m->job);
    m->job = NULL;
}

static void stop_3d(matws *m) {
    drop_job(m);
    if (m->r) {
        r3d_program_free(m->r, m->program);
        r3d_free(m->r);
    }
    m->program = NULL;
    m->r = NULL;
    m->r_tried = false;
    m->text_dirty = true;
    m->mesh_new = m->redraw = true;
    ie_material_free(m->mat); /* made again, so that all textures go up again */
    m->mat = NULL;
}

static void free_model(matws *m) {
    ie_uvmap_free(m->uvmap);
    ie_bvh_free(m->bvh);
    ie_mesh_free(m->mesh);
    m->uvmap = NULL;
    m->bvh = NULL;
    m->mesh = NULL;
}
static void free_detail(matws *m) {
    ie_bvh_free(m->detail_bvh);
    ie_mesh_free(m->detail);
    m->detail_bvh = NULL;
    m->detail = NULL;
    m->detail_name[0] = 0;
}

void matws_textures_lost(matws *m, SDL_Renderer *r) {
    m->ren = r;
    if (m->tex) SDL_DestroyTexture(m->tex);
    if (m->image_tex) SDL_DestroyTexture(m->image_tex);
    m->tex = m->image_tex = NULL;
    m->redraw = m->image_dirty = true;
}

void matws_free(matws *m) {
    if (!m) return;
    bake_job_free(m->bake);
    stop_3d(m);
    matws_textures_lost(m, NULL);
    free_model(m);
    free_detail(m);
    ie_shader_free(m->shader);
    SDL_free(m->px);
    SDL_free(m->text);
    ie_hlsl_style_free(m->style);
    SDL_free(m->watch);
    SDL_free(m->export_dir);
    SDL_free(m);
}

bool matws_is_open(const matws *m) { return m->open; }
void matws_toggle(matws *m) {
    m->open = !m->open;
    m->redraw = true;
}
bool matws_waiting(const matws *m) { return m->dialog != FILE_NONE || m->ask_path != FILE_NONE; }
float matws_canvas_share(const matws *m) {
    return !m->open || m->docw < 1 || m->layout == 0 ? 1.0f : m->layout == 2 ? 0.0f : m->split;
}

void matws_document_changed(matws *m, const ie_doc *d) {
    bake_job_free(m->bake);
    m->bake = NULL;
    ie_material_free(m->mat);
    m->mat = NULL;
    ie_uvmap_free(m->uvmap);
    m->uvmap = NULL;
    m->stroking = false;
    m->doc = d;
    m->extras = ie_doc_attachment_version(d) - 1;
    m->model_key = m->shader_key = m->values_key = ~0ull;
    SDL_free(m->watch);
    m->watch = NULL;
    m->text_uncommitted = false;
    m->scene.hidden_parts = 0;
    m->image_dirty = m->redraw = true;
    if (ie_doc_extras_besides_guides(d) > 0) m->open = true;
}

/* ---- examples ---- */

static const char *library_shader(const char *name) {
    for (int i = 0; i < shader_library_count; i++)
        if (!SDL_strcmp(shader_library[i].name, name)) return shader_library[i].text;
    return shader_library[0].text;
}

ie_doc *matws_example(matws *m, int i) {
    const ie_example *e = ie_example_at(i);
    ie_doc *d = ie_example_new(i);
    if (!d) return NULL;
    ie_doc_set_srgb_blending(d, true); /* like every new image */
    ie_doc_mark_saved(d);
    const char *text = library_shader(e->shader);
    char shape[32];
    SDL_snprintf(shape, sizeof shape, "shape:%s", ie_shape_name(e->shape));
    if (!ie_doc_load_attachment(d, KEY_MODEL, shape, SDL_strlen(shape)) ||
        !ie_doc_load_attachment(d, KEY_SHADER, text, SDL_strlen(text)) ||
        (e->values && !ie_doc_load_attachment(d, KEY_VALUES, e->values, SDL_strlen(e->values)))) {
        ie_doc_free(d);
        return NULL;
    }
    /* Show it the way it is meant to look. */
    m->playing = SDL_strstr(text, "Time") != NULL;
    m->scene.view = R3D_VIEW_SHADED;
    m->scene.repeat = 1;
    m->scene.height_strength = 0;
    m->scene.wireframe = m->scene.cutout = false;
    /* Planets and stars look right against the dark. */
    m->scene.background[0] = m->scene.background[1] = e->group ? 0.015f : 0.13f;
    m->scene.background[2] = e->group ? 0.02f : 0.14f;
    if (m->layout == 0) m->layout = 1;
    m->tab = 2; /* the shader and its settings */
    return d;
}

static void example_item(int i, int *chosen) {
    const ie_example *e = ie_example_at(i);
    if (ImGui::MenuItem(e->name)) *chosen = i;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22);
        ImGui::TextUnformatted(e->about);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

/* The materials, then a submenu for each group of example shaders. */
int matws_example_menu(void) {
    int chosen = -1, i = 0;
    const int n = ie_example_count();
    for (; i < n && !ie_example_at(i)->group; i++) example_item(i, &chosen);
    ImGui::Separator();
    while (i < n) {
        const char *group = ie_example_at(i)->group;
        const bool open = ImGui::BeginMenu(group);
        for (; i < n && !SDL_strcmp(ie_example_at(i)->group, group); i++)
            if (open) example_item(i, &chosen);
        if (open) ImGui::EndMenu();
    }
    return chosen;
}

/* ---- model ---- */

static void use_mesh(matws *m, ie_mesh *mesh) {
    bake_job_free(m->bake);
    m->bake = NULL;
    free_model(m);
    m->mesh = mesh;
    m->bvh = mesh ? ie_bvh_new(mesh) : NULL;
    m->mesh_new = true;
    m->scene.hidden_parts = 0;
    reset_camera(m);
}

static void *read_beside(void *user, const char *name, size_t *len) {
    const char *model = (const char *)user;
    char path[2048], err[200];
    SDL_snprintf(path, sizeof path, "%.*s%s", (int)(app_basename(model) - model), model, name);
    void *data = app_read_file(path, len, err, sizeof err), *copy = data ? malloc(*len ? *len : 1) : NULL;
    if (copy) SDL_memcpy(copy, data, *len);
    SDL_free(data);
    return copy;
}

static ie_mesh *load_mesh(const char *path, char *err, size_t errlen) {
    size_t n = 0;
    void *data = app_read_file(path, &n, err, errlen);
    if (!data) return NULL;
    ie_mesh *mesh = ie_mesh_load(data, n, read_beside, (void *)path, err, errlen);
    SDL_free(data);
    return mesh;
}

static void set_model_file(matws *m, const matws_host *h, const char *path) {
    char err[400] = "";
    ie_mesh *mesh = load_mesh(path, err, sizeof err);
    if (!mesh) {
        h->error(h->user, err);
        return;
    }
    /* The project keeps its own copy, always as .glb. */
    ie_buf b;
    SDL_zero(b);
    if (!ie_mesh_save_glb(mesh, NULL, &b) || !ie_doc_set_attachment(h->doc, KEY_MODEL, b.data, b.len, "Load model"))
        h->error(h->user, "The model does not fit into memory.");
    else if (!mesh->has_uv)
        say(h, "Loaded %s. It has no texture coordinates: use the triplanar shader, or unwrap it first.",
            app_basename(path));
    else
        say(h, "Loaded %s: %u triangles", app_basename(path), mesh->index_count / 3);
    ie_buf_free(&b);
    ie_mesh_free(mesh);
    m->open = true;
}

/* ---- highlighting ---- */

/* Read the user's file when it appears, changes or goes. */
static void check_style(matws *m) {
    const Uint64 now = SDL_GetTicks();
    if (now < m->style_next) return;
    m->style_next = now + 500;
    SDL_PathInfo info;
    const SDL_Time time = SDL_GetPathInfo(m->style_path, &info) ? info.modify_time : 0;
    if (m->style && time == m->style_time) return;
    ie_hlsl_style *s = ie_hlsl_style_new();
    if (!s) return;
    ie_hlsl_style_free(m->style);
    m->style = s;
    m->style_time = time;
    m->style_error[0] = 0;
    if (!time) return;
    size_t n = 0;
    char err[160];
    char *text = (char *)app_read_file(m->style_path, &n, err, sizeof err);
    if (!text) {
        SDL_snprintf(m->style_error, sizeof m->style_error, STYLE_FILE ": %s", err);
        return;
    }
    if (!ie_hlsl_style_read(s, text, n, err, sizeof err))
        SDL_snprintf(m->style_error, sizeof m->style_error, STYLE_FILE ", %s", err);
    SDL_free(text);
}

#ifndef IE_MOBILE
static void edit_style(matws *m, const matws_host *h) {
    char err[200];
    if (!app_file_exists(m->style_path) &&
        !app_write_file(m->style_path, ie_hlsl_style_default, SDL_strlen(ie_hlsl_style_default), err, sizeof err)) {
        h->error(h->user, err);
        return;
    }
    /* As a file URL: blanks and the like written as %20. */
    char url[sizeof m->style_path * 3 + 16];
    size_t k = SDL_strlcpy(url, m->style_path[0] == '/' ? "file://" : "file:///", sizeof url);
    for (const char *p = m->style_path; *p; p++) {
        const unsigned char c = (unsigned char)*p;
        if (SDL_isalnum(c) || SDL_strchr("/:._-~", c))
            url[k++] = (char)c;
        else if (c == '\\')
            url[k++] = '/';
        else
            k += (size_t)SDL_snprintf(url + k, 4, "%%%02X", c);
    }
    url[k] = 0;
    say(h, SDL_OpenURL(url) ? "Opened %s" : "No program opened it. The file is %s", m->style_path);
}
#endif

/* ---- shader text ---- */

static void set_text(matws *m, const char *t, size_t n) {
    m->mark.line = 0;
    if (n >= TEXT_MAX) n = TEXT_MAX - 1;
    SDL_memcpy(m->text, t, n);
    m->text[n] = 0;
    m->text_dirty = true;
    m->text_changed = 0; /* compile right away */
}

void matws_flush(matws *m, ie_doc *d) {
    if (!m->text_uncommitted || d != m->doc || ie_doc_in_stroke(d) || ie_doc_lifted(d)) return;
    m->text_uncommitted = false;
    if (ie_doc_set_attachment(d, KEY_SHADER, m->text, SDL_strlen(m->text), "Edit shader")) {
        size_t n = 0;
        const void *p = ie_doc_attachment(d, KEY_SHADER, &n);
        m->shader_key = key_of(p, n); /* our own change, no need to read it back */
    }
}

static void set_shader(matws *m, ie_doc *d, const char *t, size_t n) {
    set_text(m, t, n);
    m->text_uncommitted = true;
    matws_flush(m, d);
}

static void commit_values(matws *m, ie_doc *d) {
    char *t = m->shader ? ie_shader_write_values(m->shader) : NULL;
    if (t && ie_doc_set_attachment(d, KEY_VALUES, t, SDL_strlen(t), "Shader settings")) {
        size_t n = 0;
        const void *p = ie_doc_attachment(d, KEY_VALUES, &n);
        m->values_key = key_of(p, n);
    }
    free(t);
}

/* Take over what undo, redo or opening a file changed in the document. */
static void read_document(matws *m, const matws_host *h) {
    const uint32_t v = ie_doc_attachment_version(h->doc);
    if (m->doc == h->doc && v == m->extras) return;
    m->doc = h->doc;
    m->extras = v;
    size_t n = 0;
    const char *p = (const char *)ie_doc_attachment(h->doc, KEY_MODEL, &n);
    uint64_t k = key_of(p, n);
    if (k != m->model_key || !m->mesh) {
        m->model_key = k;
        char err[400] = "";
        ie_mesh *mesh = NULL;
        if (p && n < 64 && !SDL_strncmp(p, "shape:", 6)) {
            for (int s = 0; s < IE_SHAPE_COUNT; s++)
                if (!SDL_strcmp(p + 6, ie_shape_name((ie_shape)s))) mesh = ie_mesh_shape((ie_shape)s);
        } else if (p) {
            mesh = ie_mesh_load(p, n, NULL, NULL, err, sizeof err);
            if (!mesh) h->error(h->user, err);
        }
        use_mesh(m, mesh ? mesh : ie_mesh_shape(IE_SHAPE_SPHERE));
    }
    p = (const char *)ie_doc_attachment(h->doc, KEY_SHADER, &n);
    k = key_of(p, n);
    if (k != m->shader_key) {
        m->shader_key = k;
        if (p)
            set_text(m, p, n);
        else
            set_text(m, shader_library[0].text, SDL_strlen(shader_library[0].text));
        m->text_uncommitted = false;
        m->values_key = ~0ull;
    }
    p = (const char *)ie_doc_attachment(h->doc, KEY_VALUES, &n);
    k = key_of(p, n);
    if (k != m->values_key) {
        m->values_key = k;
        if (m->shader) {
            for (int i = 0; i < m->shader->param_count; i++)
                SDL_memcpy(m->shader->params[i].value, m->shader->params[i].initial, sizeof m->shader->params[i].value);
            if (p) ie_shader_read_values(m->shader, p, n);
            m->redraw = m->image_dirty = true;
        }
    }
}

static int SDLCALL compile_thread(void *user) {
    compile_job *j = (compile_job *)user;
    j->code = r3d_compile(j->r, j->shader, j->messages, sizeof j->messages);
    SDL_SetAtomicInt(&j->done, 1);
    return 0;
}

static void compile_step(matws *m) {
    if (m->job && SDL_GetAtomicInt(&m->job->done)) {
        compile_job *j = m->job;
        SDL_strlcpy(m->messages, j->messages, sizeof m->messages);
        r3d_program *p = j->code ? r3d_program_new(m->r, j->code) : NULL;
        m->failed = !p;
        if (j->code && !p)
            SDL_snprintf(m->messages, sizeof m->messages, "The graphics driver refused this shader: %s",
                         SDL_GetError());
        if (p) { /* otherwise the last good one stays */
            r3d_program_free(m->r, m->program);
            m->program = p;
            /* Values from the document first, then what is being changed now. */
            size_t n = 0;
            const char *t = m->doc ? (const char *)ie_doc_attachment(m->doc, KEY_VALUES, &n) : NULL;
            if (t) ie_shader_read_values(j->shader, t, n);
            ie_shader_free(m->shader);
            m->shader = j->shader;
            j->shader = NULL;
            m->redraw = m->image_dirty = true;
        }
        drop_job(m);
    }
    if (m->job || !m->r || !m->text_dirty) return;
    if (m->text_changed && SDL_GetTicks() - m->text_changed < 500) return; /* still typing */
    m->text_dirty = false;
    char err[400] = "";
    int line = 0;
    ie_shader *s = ie_shader_parse(m->text, shader_before, shader_after, err, sizeof err, &line);
    if (!s) {
        m->failed = true;
        if (line)
            SDL_snprintf(m->messages, sizeof m->messages, "shader(%d): %s", line, err);
        else
            SDL_strlcpy(m->messages, err, sizeof m->messages);
        return;
    }
    compile_job *j = (compile_job *)SDL_calloc(1, sizeof *j);
    if (!j) {
        ie_shader_free(s);
        return;
    }
    j->r = m->r;
    j->shader = s;
    m->job = j;
    j->thread = SDL_CreateThread(compile_thread, "shader", j);
    if (!j->thread) compile_thread(j);
}

int matws_preview_state(const matws *m) {
    if (m->r_tried && !m->r) return -1; /* no 3D on this computer */
    if (m->job || m->text_dirty || m->mesh_new) return 0;
    if (m->failed || !m->r) return -1;
    if (!m->program || !m->shader) return 0;
    return (m->shader->kind == IE_SHADER_IMAGE ? m->image_tex : m->tex) ? 1 : 0;
}

void matws_preview_redraw(matws *m, int *w, int *h) {
    const bool image = m->shader && m->shader->kind == IE_SHADER_IMAGE;
    m->redraw = m->image_dirty = true;
    *w = image ? m->image_w : m->scene.width;
    *h = image ? m->image_h : m->scene.height;
}

/* ---- files ---- */

static const struct {
    SDL_DialogFileFilter f;
} FILTER_MODEL = { { "3D models (glTF, FBX, OBJ)", "glb;gltf;fbx;obj" } };
static const struct {
    SDL_DialogFileFilter f;
} FILTER_HLSL = { { "HLSL shader", "hlsl;fx;hlsli;txt" } };
static const struct {
    SDL_DialogFileFilter f;
} FILTER_GLB = { { "Model with textures (.glb)", "glb" } };

/* Results may come from another thread. code = kind, data1 = path, data2 = failed. */
struct dialog_call {
    matws *m;
    int kind;
};
static void SDLCALL dialog_done(void *user, const char *const *files, int filter) {
    (void)filter;
    dialog_call *c = (dialog_call *)user;
    SDL_Event e;
    SDL_zero(e);
    e.type = c->m->ev_file;
    e.user.code = c->kind;
    e.user.data1 = files && files[0] ? SDL_strdup(files[0]) : NULL;
    e.user.data2 = files ? NULL : c->m;
    SDL_PushEvent(&e);
    SDL_free(c);
}

static void ask_file(matws *m, const matws_host *h, int kind) {
    if (m->dialog != FILE_NONE) return;
    dialog_call *c = (dialog_call *)SDL_malloc(sizeof *c);
    if (!c) return;
    c->m = m;
    c->kind = kind;
    m->dialog = kind;
    char name[300];
    base_name(h->path, name, sizeof name);
    switch (kind) {
    case FILE_MODEL:
    case FILE_DETAIL: SDL_ShowOpenFileDialog(dialog_done, c, m->win, &FILTER_MODEL.f, 1, NULL, false); break;
    case FILE_SHADER_OPEN: SDL_ShowOpenFileDialog(dialog_done, c, m->win, &FILTER_HLSL.f, 1, NULL, false); break;
    case FILE_SHADER_SAVE:
        SDL_strlcat(name, ".hlsl", sizeof name);
        SDL_ShowSaveFileDialog(dialog_done, c, m->win, &FILTER_HLSL.f, 1, name);
        break;
    case FILE_EXPORT_GLB:
        SDL_strlcat(name, ".glb", sizeof name);
        SDL_ShowSaveFileDialog(dialog_done, c, m->win, &FILTER_GLB.f, 1, name);
        break;
    default: SDL_ShowOpenFolderDialog(dialog_done, c, m->win, m->export_dir, false); break;
    }
}

static void watch_file(matws *m, const char *path) {
    SDL_PathInfo i;
    SDL_free(m->watch);
    m->watch = path ? SDL_strdup(path) : NULL;
    m->watch_time = path && SDL_GetPathInfo(path, &i) ? i.modify_time : 0;
}

static bool load_shader_file(matws *m, const matws_host *h, const char *path) {
    char err[300] = "";
    size_t n = 0;
    char *t = (char *)app_read_file(path, &n, err, sizeof err);
    if (!t) {
        h->error(h->user, err);
        return false;
    }
    const bool ok = n < TEXT_MAX && SDL_strlen(t) == n;
    if (ok) {
        const size_t bom = n >= 3 && !SDL_memcmp(t, "\xEF\xBB\xBF", 3) ? 3 : 0;
        set_shader(m, h->doc, t + bom, n - bom);
    } else
        h->error(h->user, "This file is not a shader the editor can read.");
    SDL_free(t);
    return ok;
}

/* Reload the shader when another program saved it. */
static void check_watch(matws *m, const matws_host *h) {
    const Uint64 now = SDL_GetTicks();
    if (!m->watch || now < m->watch_next || ie_doc_in_stroke(h->doc) || ie_doc_lifted(h->doc)) return;
    m->watch_next = now + 400;
    SDL_PathInfo i;
    if (!SDL_GetPathInfo(m->watch, &i) || i.modify_time == m->watch_time) return;
    m->watch_time = i.modify_time;
    if (load_shader_file(m, h, m->watch)) say(h, "Reloaded %s", app_basename(m->watch));
}

static int export_paths(const matws *m, const matws_host *h, int i, const ie_export_file *f, char *out, size_t cap) {
    char name[256];
    base_name(h->path, name, sizeof name);
    const size_t n = SDL_strlen(m->export_dir);
    const bool slash = n && (m->export_dir[n - 1] == '/' || m->export_dir[n - 1] == '\\');
    return SDL_snprintf(out, cap, "%s%s%s%s.%s", m->export_dir, slash ? "" : "/", name, f[i].suffix,
                        m->ktx2 ? "ktx2" : "png");
}

static void export_now(matws *m, const matws_host *h, bool replace) {
    ie_export_file f[IE_CH_COUNT];
    const int n = ie_export_list(h->doc, (ie_export_preset)m->preset, f, IE_CH_COUNT);
    const int w = ie_doc_width(h->doc), ht = ie_doc_height(h->doc);
    char path[2048], err[400] = "";
    if (!replace) {
        m->replace_count = 0;
        for (int i = 0; i < n; i++) {
            export_paths(m, h, i, f, path, sizeof path);
            if (app_file_exists(path)) m->replace_count++;
        }
        if (m->replace_count) {
            m->ask_replace = true;
            return;
        }
    }
    const ie_format fmt = m->ktx2 ? IE_FMT_RGBA8 : ie_doc_format(h->doc);
    uint8_t *px = (uint8_t *)SDL_malloc((size_t)w * (size_t)ht * ie_format_bpp(fmt));
    bool ok = px != NULL;
    for (int i = 0; ok && i < n; i++) {
        ie_buf b;
        SDL_zero(b);
        export_paths(m, h, i, f, path, sizeof path);
        const bool normal = SDL_strcasecmp(f[i].suffix, "_normal") == 0;
        ok = ie_export_pixels_px(h->doc, (ie_export_preset)m->preset, f[i].suffix, fmt, px) &&
             (m->ktx2 ? ie_write_ktx2(px, w, ht, f[i].colour, normal, &b) : ie_write_png_px(fmt, px, w, ht, &b)) &&
             app_write_file(path, b.data, b.len, err, sizeof err);
        ie_buf_free(&b);
    }
    SDL_free(px);
    if (ok)
        say(h, "Exported %d textures for %s", n, ie_export_preset_name((ie_export_preset)m->preset));
    else
        h->error(h->user, err[0] ? err : "Out of memory.");
}

static void export_glb(matws *m, const matws_host *h, const char *path) {
    static const struct {
        const char *suffix;
        size_t at;
    } T[4] = { { "_albedo", offsetof(ie_glb_textures, colour) },
               { "_normal", offsetof(ie_glb_textures, normal) },
               { "_orm", offsetof(ie_glb_textures, orm) },
               { "_emission", offsetof(ie_glb_textures, emissive) } };
    char full[2048], err[400] = "";
    SDL_strlcpy(full, path, sizeof full);
    const size_t len = SDL_strlen(full);
    if (len < 4 || SDL_strcasecmp(full + len - 4, ".glb")) SDL_strlcat(full, ".glb", sizeof full);
    ie_export_file f[IE_CH_COUNT];
    const int n = ie_export_list(h->doc, IE_EXPORT_GODOT, f, IE_CH_COUNT), w = ie_doc_width(h->doc),
              ht = ie_doc_height(h->doc);
    uint8_t *px = (uint8_t *)SDL_malloc((size_t)w * (size_t)ht * 4);
    ie_glb_textures t;
    SDL_zero(t);
    t.cutout = m->scene.cutout;
    bool ok = px && m->mesh;
    for (int i = 0; ok && i < n; i++)
        for (int k = 0; ok && k < 4; k++)
            if (!SDL_strcmp(f[i].suffix, T[k].suffix))
                ok = ie_export_pixels(h->doc, IE_EXPORT_GODOT, f[i].suffix, px) &&
                     ie_write_png(px, w, ht, (ie_buf *)((char *)&t + T[k].at));
    ie_buf out;
    SDL_zero(out);
    ok = ok && ie_mesh_save_glb(m->mesh, &t, &out) && app_write_file(full, out.data, out.len, err, sizeof err);
    if (ok)
        say(h, "Exported %s", app_basename(full));
    else
        h->error(h->user, err[0] ? err : "Out of memory.");
    ie_buf_free(&t.colour);
    ie_buf_free(&t.normal);
    ie_buf_free(&t.orm);
    ie_buf_free(&t.emissive);
    ie_buf_free(&out);
    SDL_free(px);
}

static void file_chosen(matws *m, const matws_host *h, int kind, const char *path) {
    char err[400] = "";
    if (ie_doc_in_stroke(h->doc)) ie_doc_stroke_end(h->doc);
    switch (kind) {
    case FILE_MODEL: set_model_file(m, h, path); break;
    case FILE_DETAIL: {
        ie_mesh *d = load_mesh(path, err, sizeof err);
        if (!d) {
            h->error(h->user, err);
            break;
        }
        bake_job_free(m->bake);
        m->bake = NULL;
        free_detail(m);
        m->detail = d;
        m->detail_bvh = ie_bvh_new(d);
        SDL_strlcpy(m->detail_name, app_basename(path), sizeof m->detail_name);
        m->bake_kind = IE_BAKE_NORMAL;
        break;
    }
    case FILE_SHADER_OPEN:
        if (load_shader_file(m, h, path)) {
            watch_file(m, path);
            say(h, "Watching %s: it reloads whenever you save it.", app_basename(path));
        }
        break;
    case FILE_SHADER_SAVE: {
        char full[2048];
        SDL_strlcpy(full, path, sizeof full);
        if (!SDL_strchr(app_basename(full), '.')) SDL_strlcat(full, ".hlsl", sizeof full);
        if (!app_write_file(full, m->text, SDL_strlen(m->text), err, sizeof err))
            h->error(h->user, err);
        else {
            watch_file(m, full);
            say(h, "Saved %s. Edits from other programs reload here.", app_basename(full));
        }
        break;
    }
    case FILE_EXPORT:
        SDL_free(m->export_dir);
        m->export_dir = SDL_strdup(path);
        if (m->export_dir) export_now(m, h, false);
        break;
    case FILE_EXPORT_GLB: export_glb(m, h, path); break;
    default: break;
    }
}

bool matws_event(matws *m, const matws_host *h, const SDL_Event *e) {
    if (e->type != m->ev_file) return false;
    m->dialog = FILE_NONE;
    if (e->user.data2) {
        m->ask_path = e->user.code;
        m->typed[0] = 0;
    } else if (e->user.data1)
        file_chosen(m, h, e->user.code, (const char *)e->user.data1);
    SDL_free(e->user.data1);
    return true;
}

bool matws_drop(matws *m, const matws_host *h, const char *path) {
    const char *dot = SDL_strrchr(app_basename(path), '.');
    if (!dot) return false;
    static const struct {
        const char *ext;
        int kind;
    } EXT[] = { { ".glb", FILE_MODEL },
                { ".gltf", FILE_MODEL },
                { ".fbx", FILE_MODEL },
                { ".obj", FILE_MODEL },
                { ".hlsl", FILE_SHADER_OPEN } };
    for (int i = 0; i < (int)SDL_arraysize(EXT); i++)
        if (!SDL_strcasecmp(dot, EXT[i].ext)) {
            if (ie_doc_mode(h->doc) == IE_CANVAS_INFINITE) {
                h->status(h->user, ED_NEEDS_SIZE);
                return true;
            }
            m->open = true;
            file_chosen(m, h, EXT[i].kind, path);
            return true;
        }
    return false;
}

/* ---- layers and channels ---- */

static bool holds(const ie_doc *d, int i, ie_channel ch) {
    return ie_doc_layer(d, i)->visible && ie_doc_layer_kind(d, i) == IE_LAYER_RASTER &&
           ie_doc_layer_channel(d, i) == ch;
}

static int top_layer(const ie_doc *d, ie_channel ch) {
    const int act = ie_doc_active(d);
    if (act >= 0 && holds(d, act, ch)) return act;
    for (int i = ie_doc_layer_count(d) - 1; i >= 0; i--)
        if (holds(d, i, ch)) return i;
    return -1;
}

/* A name that puts the layer in this channel. `around` is the group it will be
 * in, or -1: a colour layer in a group for normals needs a tag of its own. */
static void channel_name(char *out, size_t cap, const ie_doc *d, int around, ie_channel ch, const char *plain) {
    if (ch == IE_CH_COLOUR && around >= 0 && ie_doc_layer_channel(d, around) != ch)
        SDL_snprintf(out, cap, "[colour] %s", ie_channel_plain_name(plain));
    else
        ie_channel_layer_name(out, cap, ch, plain);
}

static int group_around(const ie_doc *d, int i) {
    const int depth = ie_doc_layer_depth(d, i);
    for (int k = i + 1; depth > 0 && k < ie_doc_layer_count(d); k++)
        if (ie_doc_layer_depth(d, k) < depth) return k;
    return -1;
}

/* New layers go into the active group, or beside the active layer. */
static int group_for_new(const ie_doc *d) {
    const int act = ie_doc_active(d);
    return act >= 0 && ie_doc_layer_kind(d, act) == IE_LAYER_GROUP ? act : group_around(d, act);
}

static bool add_channel_layer(ie_doc *d, ie_channel ch, const char *plain) {
    char name[IE_LAYER_NAME_MAX];
    channel_name(name, sizeof name, d, group_for_new(d), ch, plain);
    return ie_doc_add_layer(d, name);
}

void matws_before_stroke(matws *m, ie_doc *d) {
    ie_doc_stroke_also(d, NULL, 0);
    if (!m->open || m->docw < 1 || ie_doc_target(d) != IE_TARGET_PIXELS) return;
    ie_stroke_target t[IE_CH_COUNT];
    int n = 0;
    const ie_channel own = ie_doc_layer_channel(d, ie_doc_active(d));
    /* Add what is missing first, since that moves the layer numbers. */
    for (int c = 0; c < IE_CH_COUNT; c++) {
        if (!m->also[c] || c == own || top_layer(d, (ie_channel)c) >= 0) continue;
        /* It lands right above the active layer, which keeps its number. */
        const int act = ie_doc_active(d);
        add_channel_layer(d, (ie_channel)c, ie_channel_label((ie_channel)c));
        ie_doc_set_active(d, act);
    }
    for (int c = 0; c < IE_CH_COUNT; c++) {
        if (!m->also[c] || c == own) continue;
        t[n].layer = top_layer(d, (ie_channel)c);
        for (int k = 0; k < 3; k++) t[n].rgb[k] = (uint8_t)(SDL_clamp(m->also_value[c][k], 0.0f, 1.0f) * 255.0f + 0.5f);
        if (t[n].layer >= 0) n++;
    }
    ie_doc_stroke_also(d, t, n);
}

/* A layer's own pixels as a dense image with 8 bits per channel, or one channel's composite. */
static uint8_t *source_pixels(const ie_doc *d, int layer) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    uint8_t *px = (uint8_t *)SDL_calloc((size_t)w * (size_t)h, 4);
    if (!px) return NULL;
    for (int ty = 0; ty * IE_TILE_SIZE < h; ty++)
        for (int tx = 0; tx * IE_TILE_SIZE < w; tx++) {
            const ie_tile *t = ie_tile_store_get(ie_doc_layer_store(d, layer), ie_key(0, tx, ty));
            if (!t) continue;
            const int cw = SDL_min(IE_TILE_SIZE, w - tx * IE_TILE_SIZE),
                      ch = SDL_min(IE_TILE_SIZE, h - ty * IE_TILE_SIZE);
            for (int y = 0; y < ch; y++)
                ie_rgba_convert(
                    IE_FMT_RGBA8, px + ((size_t)(ty * IE_TILE_SIZE + y) * (size_t)w + (size_t)(tx * IE_TILE_SIZE)) * 4,
                    ie_tile_format(t),
                    (const uint8_t *)ie_tile_data(t) + (size_t)y * IE_TILE_SIZE * ie_format_bpp(ie_tile_format(t)),
                    (size_t)cw);
        }
    return px;
}

static void add_pixels(matws *m, const matws_host *h, ie_channel ch, const char *plain, ie_format fmt, const void *px) {
    char name[IE_LAYER_NAME_MAX];
    (void)m;
    channel_name(name, sizeof name, h->doc, group_for_new(h->doc), ch, plain);
    if (ie_doc_add_image_layer_px(h->doc, name, 0, 0, ie_doc_width(h->doc), ie_doc_height(h->doc), fmt, px))
        say(h, "Added the layer \"%s\"", name);
    else
        h->error(h->user, "The layer could not be added (layer limit or memory).");
}

static void make_normals(matws *m, const matws_host *h) {
    const ie_channel from = ie_material_has_channel(h->doc, IE_CH_HEIGHT) ? IE_CH_HEIGHT : IE_CH_COLOUR;
    const int w = ie_doc_width(h->doc), ht = ie_doc_height(h->doc);
    const ie_format fmt = ie_doc_format(h->doc);
    const size_t size = (size_t)w * (size_t)ht * ie_format_bpp(fmt);
    void *in = SDL_malloc(size), *out = SDL_malloc(size);
    if (in && out && ie_material_flatten_px(h->doc, from, fmt, in)) {
        ie_bake_normal_from_height_px(fmt, in, w, ht, m->normal_strength, m->normal_wrap, out);
        add_pixels(m, h, IE_CH_NORMAL, from == IE_CH_HEIGHT ? "From height" : "From colour", fmt, out);
        m->scene.height_strength = 0; /* or the relief would count twice */
    } else
        h->error(h->user, "Out of memory.");
    SDL_free(in);
    SDL_free(out);
}

/* ---- 3D view ---- */

static void update_camera(matws *m) {
    r3d_scene *s = &m->scene;
    const float cp = SDL_cosf(m->pitch);
    const float d[3] = { SDL_sinf(m->yaw) * cp, SDL_sinf(m->pitch), SDL_cosf(m->yaw) * cp };
    float size = 0;
    for (int i = 0; i < 3; i++) {
        s->target[i] = m->centre[i];
        s->eye[i] = m->centre[i] + d[i] * m->dist;
        if (m->mesh) {
            const float e = m->mesh->hi[i] - m->mesh->lo[i],
                        o = m->centre[i] - (m->mesh->hi[i] + m->mesh->lo[i]) * 0.5f;
            size += e * e + o * o * 4;
        }
    }
    size = SDL_sqrtf(size);
    s->far_z = m->dist + size;
    s->near_z = SDL_max(m->dist - size, s->far_z * 0.001f);
    const float lp = SDL_cosf(m->light_pitch);
    s->light[0] = SDL_sinf(m->light_yaw) * lp;
    s->light[1] = SDL_sinf(m->light_pitch);
    s->light[2] = SDL_cosf(m->light_yaw) * lp;
}

static bool pick(const matws *m, float x, float y, ie_hit *hit) {
    float o[3], d[3], from = 0;
    if (!m->bvh) return false;
    r3d_ray(&m->scene, x, y, o, d);
    for (int tries = 0; tries < 256; tries++) {
        if (!ie_bvh_ray(m->bvh, o, d, from, 1e30f, hit)) return false;
        uint32_t part = 0;
        while (part + 1 < m->mesh->part_count && hit->tri * 3 >= m->mesh->parts[part + 1].first) part++;
        if (part >= 64 || !(m->scene.hidden_parts >> part & 1)) return true;
        from = hit->t * 1.000001f + 1e-7f;
    }
    return false;
}

static float dab_radius(const matws *m, const matws_host *h, const ie_hit *hit) {
    const float px = ie_mesh_pixel_size(m->mesh, hit->tri, ie_doc_width(h->doc), ie_doc_height(h->doc));
    const float p = h->brush->pressure_size ? SDL_clamp(h->pressure, 0.05f, 1.0f) : 1.0f;
    return SDL_max(h->brush->size * p, 1.0f) * 0.5f * px;
}

static void dab(matws *m, const matws_host *h, float x, float y) {
    ie_hit hit;
    if (!pick(m, x, y, &hit)) return;
    ie_mesh_dab(h->doc, m->mesh, m->bvh, m->uvmap, &hit, dab_radius(m, h, &hit), h->brush->hardness,
                h->brush->pressure_opacity ? h->pressure : 1.0f);
}

static void paint_to(matws *m, const matws_host *h, float x, float y) {
    if (m->have_last) {
        const float dx = x - m->last_x, dy = y - m->last_y, len = SDL_sqrtf(dx * dx + dy * dy);
        if (len < 0.5f) return;
        /* A quarter of the brush, as it looks on the screen, between dabs. */
        ie_hit hit;
        float gap = 4;
        if (pick(m, x, y, &hit) || pick(m, m->last_x, m->last_y, &hit)) {
            const float per_px = 2 * SDL_tanf(m->scene.fov * 0.5f) * hit.t / (float)m->scene.height;
            gap = SDL_max(dab_radius(m, h, &hit) / per_px * 0.25f, 1.0f);
        }
        const int n = SDL_clamp((int)SDL_ceilf(len / gap), 1, 200);
        for (int i = 1; i <= n; i++)
            dab(m, h, m->last_x + dx * (float)i / (float)n, m->last_y + dy * (float)i / (float)n);
    } else
        dab(m, h, x, y);
    m->last_x = x;
    m->last_y = y;
    m->have_last = true;
    ie_doc_cover_flush(h->doc);
}

static const char *paint_problem(const matws *m, const matws_host *h) {
    if (!m->mesh || !m->mesh->has_uv) return "This model has no texture coordinates, so it cannot be painted.";
    if (!h->can_paint) return "Choose the brush or the eraser to paint on the model.";
    if (m->scene.repeat != 1.0f) return "Set Texture repeat to 1 to paint on the model.";
    return ed_paint_problem(h->doc);
}

static void view_input(matws *m, const matws_host *h, bool hovered, bool active, float x, float y) {
    ImGuiIO &io = ImGui::GetIO();
    const ImVec2 d = io.MouseDelta;
    if (hovered && io.MouseWheel != 0) m->dist *= SDL_powf(0.88f, io.MouseWheel);
    if (active && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && m->paint_mode && !io.KeyAlt && !io.KeyShift &&
        !h->busy) {
        const char *why = paint_problem(m, h);
        if (why)
            h->status(h->user, why);
        else {
            if (!m->uvmap) m->uvmap = ie_uvmap_new(m->mesh, ie_doc_width(h->doc), ie_doc_height(h->doc));
            matws_before_stroke(m, h->doc);
            if (m->uvmap &&
                ie_doc_cover_begin(h->doc, h->brush, h->brush->erase ? "Erase on model" : "Paint on model")) {
                m->stroking = true;
                m->have_last = false;
            }
        }
    }
    if (m->stroking) {
        if (!ie_doc_in_stroke(h->doc))
            m->stroking = false; /* cancelled with Esc */
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ie_doc_stroke_end(h->doc);
            m->stroking = false;
        } else
            paint_to(m, h, x, y);
        return;
    }
    if (!active) return;
    const float k = 0.008f;
    const bool left = ImGui::IsMouseDown(ImGuiMouseButton_Left), right = ImGui::IsMouseDown(ImGuiMouseButton_Right);
    if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        const float per_px = 2 * SDL_tanf(m->scene.fov * 0.5f) * m->dist / (float)m->scene.height * density(m);
        const float sy = SDL_sinf(m->yaw), cy = SDL_cosf(m->yaw), sp = SDL_sinf(m->pitch), cp = SDL_cosf(m->pitch);
        const float right_v[3] = { cy, 0, -sy }, up[3] = { -sy * sp, cp, -cy * sp };
        for (int i = 0; i < 3; i++) m->centre[i] += (-right_v[i] * d.x + up[i] * d.y) * per_px;
    } else if (left && io.KeyShift) {
        m->light_yaw += d.x * k;
        m->light_pitch = SDL_clamp(m->light_pitch - d.y * k, -1.5f, 1.5f);
    } else if (right || (left && (!m->paint_mode || io.KeyAlt))) {
        m->yaw -= d.x * k;
        m->pitch = SDL_clamp(m->pitch + d.y * k, -1.55f, 1.55f);
    }
}

static bool put_texture(matws *m, SDL_Texture **t, int *tw, int *th, const uint8_t *px, int w, int h) {
    if (!*t || *tw != w || *th != h) {
        if (*t) SDL_DestroyTexture(*t);
        *t = SDL_CreateTexture(m->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
        *tw = w;
        *th = h;
        if (*t) SDL_SetTextureBlendMode(*t, SDL_BLENDMODE_BLEND);
    }
    return *t && SDL_UpdateTexture(*t, NULL, px, w * 4);
}

/* Bring model, textures and shader to the GPU. Returns true if work is left. */
static bool update_3d(matws *m, const matws_host *h) {
    if (m->r && r3d_lost(m->r)) {
        stop_3d(m);
        m->r_tried = true;
        SDL_strlcpy(
            m->r_error,
            "The graphics card stopped answering, probably because the shader was too slow. Change it, then start the 3D view again.",
            sizeof m->r_error);
        m->playing = false;
    }
    if (!m->r && !m->r_tried) {
        m->r_tried = true;
        m->r_error[0] = 0;
        m->r = r3d_new(m->r_error, sizeof m->r_error);
    }
    if (!m->r) return false;
    if (m->mesh_new && m->mesh) {
        m->mesh_new = false;
        if (!r3d_set_mesh(m->r, m->mesh)) say(h, "The model could not be shown: %s", SDL_GetError());
        m->redraw = true;
    }
    if (!m->mat) {
        m->mat = ie_material_new(h->doc, MAX_TEXTURE_SIDE);
        for (int c = 0; c < IE_CH_COUNT; c++) r3d_set_channel(m->r, (ie_channel)c, NULL, 0, 0, NULL);
    }
    bool more = false;
    if (m->mat) {
        const Uint64 end = SDL_GetTicksNS() + 8000000; /* 8 ms a frame at most */
        while ((more = ie_material_update(m->mat, h->doc, 4)) && SDL_GetTicksNS() < end) {}
        for (int c = 0; c < IE_CH_COUNT; c++) {
            const ie_channel ch = (ie_channel)c;
            const uint8_t *px = ie_material_pixels(m->mat, ch);
            ie_mat_rect q;
            if (!px) {
                r3d_set_channel(m->r, ch, NULL, 0, 0, NULL);
                continue;
            }
            if (!ie_material_take_dirty(m->mat, ch, &q)) continue;
            r3d_set_channel(m->r, ch, px, ie_material_width(m->mat), ie_material_height(m->mat), &q);
            m->redraw = m->image_dirty = true;
        }
    }
    compile_step(m);
    return more || m->job;
}

static void error_box(matws *m) {
    ImGui::TextWrapped("%s", m->r_error[0] ? m->r_error : "Starting...");
    if (ImGui::Button("Try again")) m->r_tried = false;
}

static void image_preview(matws *m, const matws_host *h, ImVec2 size) {
    const int layer = ie_doc_active(h->doc), w = ie_doc_width(h->doc), ht = ie_doc_height(h->doc);
    if (layer < 0) return;
    if ((m->image_dirty || m->playing) && !ie_doc_in_stroke(h->doc)) {
        m->image_dirty = false;
        uint8_t *src = source_pixels(h->doc, layer);
        int s = 1;
        while (SDL_max(w, ht) / s > PREVIEW_SIDE) s++;
        const int pw = SDL_max(1, w / s), ph = SDL_max(1, ht / s);
        uint8_t *out = src ? (uint8_t *)SDL_malloc((size_t)pw * (size_t)ph * 4) : NULL;
        if (out) {
            for (int y = 0; y < ph; y++)
                for (int x = 0; x < pw; x++)
                    SDL_memmove(src + ((size_t)y * (size_t)pw + (size_t)x) * 4,
                                src + ((size_t)(y * s) * (size_t)w + (size_t)(x * s)) * 4, 4);
            float c[IE_SHADER_MAX_PARAMS][4];
            ie_shader_constants(m->shader, c);
            if (r3d_run_image(m->r, m->program, src, pw, ph, ie_channel_is_colour(ie_doc_layer_channel(h->doc, layer)),
                              (float)m->time, c, out))
                put_texture(m, &m->image_tex, &m->image_w, &m->image_h, out, pw, ph);
        }
        SDL_free(out);
        SDL_free(src);
    }
    if (!m->image_tex) return;
    const float k = SDL_min(size.x / (float)m->image_w, size.y / (float)m->image_h);
    const ImVec2 show(SDL_max(1.0f, (float)m->image_w * k), SDL_max(1.0f, (float)m->image_h * k)),
        at = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(at.x + (size.x - show.x) * 0.5f, at.y));
    ImGui::Image((ImTextureID)(intptr_t)m->image_tex, show);
}

static void apply_image(matws *m, const matws_host *h) {
    const int layer = ie_doc_active(h->doc), w = ie_doc_width(h->doc), ht = ie_doc_height(h->doc);
    const ie_channel ch = ie_doc_layer_channel(h->doc, layer);
    const ie_layer_kind kind = ie_doc_layer_kind(h->doc, layer);
    if (kind != IE_LAYER_RASTER && kind != IE_LAYER_TEXT && kind != IE_LAYER_SHAPE) {
        say(h, "Pick a layer with pixels to apply the shader to.");
        return;
    }
    uint8_t *src = source_pixels(h->doc, layer), *out = src ? (uint8_t *)SDL_malloc((size_t)w * (size_t)ht * 4) : NULL;
    float c[IE_SHADER_MAX_PARAMS][4];
    ie_shader_constants(m->shader, c);
    if (!out)
        h->error(h->user, "Out of memory.");
    else if (!r3d_run_image(m->r, m->program, src, w, ht, ie_channel_is_colour(ch), (float)m->time, c, out))
        h->error(h->user, SDL_GetError());
    else
        add_pixels(m, h, ch, "Shader result", IE_FMT_RGBA8, out);
    SDL_free(src);
    SDL_free(out);
}

static void viewport(matws *m, const matws_host *h, ImVec2 size) {
    const float k = density(m);
    const bool image = m->shader && m->shader->kind == IE_SHADER_IMAGE;
    if (!m->r) {
        error_box(m);
        return;
    }
    if (!m->program || !m->shader) {
        ImGui::TextUnformatted(m->failed ? "The shader has errors. See the Shader tab." : "Compiling the shader...");
        return;
    }
    if (image) {
        image_preview(m, h, size);
        return;
    }

    r3d_scene *s = &m->scene;
    s->width = SDL_clamp((int)(size.x * k), 16, 4096);
    s->height = SDL_clamp((int)(size.y * k), 16, 4096);
    update_camera(m);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("view", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float mx = (mouse.x - at.x) * k, my = (mouse.y - at.y) * k;
    view_input(m, h, hovered, active, mx, my);
    update_camera(m);
    if (m->stroking) update_3d(m, h); /* show this frame's paint */

    s->time = (float)m->time;
    ie_shader_constants(m->shader, s->constants);
    if (m->redraw || !m->tex || SDL_memcmp(s, &m->drawn, sizeof *s) != 0) {
        uint8_t *px = (uint8_t *)SDL_realloc(m->px, (size_t)s->width * (size_t)s->height * 4);
        if (px) {
            m->px = px;
            /* The slider counts in document pixels, the shader in texture pixels. */
            r3d_scene q = *s;
            if (m->mat) q.height_strength *= (float)ie_material_width(m->mat) / (float)ie_doc_width(h->doc);
            if (r3d_draw(m->r, m->program, &q, px))
                put_texture(m, &m->tex, &m->tex_w, &m->tex_h, px, s->width, s->height);
        }
        m->drawn = *s;
        m->redraw = false;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + size.x, at.y + size.y);
    if (m->tex)
        dl->AddImageRounded((ImTextureID)(intptr_t)m->tex, at, end, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE,
                            ImGui::GetStyle().ImageRounding);
    ie_hit hit;
    if (hovered && m->paint_mode && h->can_paint && pick(m, mx, my, &hit)) {
        const float r = dab_radius(m, h, &hit) / (2 * SDL_tanf(s->fov * 0.5f) * hit.t / (float)s->height) / k;
        dl->PushClipRect(at, end, true);
        if (r >= 2) {
            dl->AddCircle(mouse, r + 1, IM_COL32(0, 0, 0, 160));
            dl->AddCircle(mouse, r, IM_COL32(255, 255, 255, 200));
        }
        dl->PopClipRect();
    }
}

/* ---- panels ---- */

static bool slider(const char *label, float *v, float lo, float hi, const char *fmt = "%.2f") {
    return ImGui::SliderFloat(label, v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
}

static void tab_channels(matws *m, const matws_host *h) {
    ie_doc *d = h->doc;
    const float em = ImGui::GetFontSize();
    const int act = ie_doc_active(d);
    const ie_layer_props *p = ie_doc_layer(d, act);
    if (p) {
        int ch = ie_doc_layer_channel(d, act);
        ImGui::SetNextItemWidth(em * 11);
        if (ImGui::BeginCombo("Channel of the active layer", ie_channel_label((ie_channel)ch))) {
            for (int c = 0; c < IE_CH_COUNT; c++)
                if (ImGui::Selectable(ie_channel_label((ie_channel)c), c == ch) && c != ch) {
                    ie_layer_props q = *p;
                    channel_name(q.name, sizeof q.name, d, group_around(d, act), (ie_channel)c, p->name);
                    ie_doc_set_props(d, act, &q, "Layer channel");
                }
            ImGui::EndCombo();
        }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%d x %d", ie_doc_width(d), ie_doc_height(d));
    ImGui::SameLine();
    if (ImGui::Button("Upscale textures...")) h->upscale(h->user);
    ImGui::SetItemTooltip("Every texture at 2 to 8 times the size, as a new image");
    if (ImGui::BeginTable("channels", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Layers");
        ImGui::TableSetupColumn("Paint along");
        ImGui::TableSetupColumn("With value", ImGuiTableColumnFlags_WidthFixed, em * 7);
        ImGui::TableHeadersRow();
        const ie_channel own = p ? ie_doc_layer_channel(d, act) : IE_CH_COLOUR;
        for (int c = 0; c < IE_CH_COUNT; c++) {
            const ie_channel ch = (ie_channel)c;
            int count = 0;
            for (int i = 0; i < ie_doc_layer_count(d); i++)
                count += ie_doc_layer_kind(d, i) != IE_LAYER_GROUP && ie_doc_layer_channel(d, i) == ch;
            ImGui::PushID(c);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (ImGui::Selectable(ie_channel_label(ch), own == ch)) {
                const int t = top_layer(d, ch);
                if (t >= 0)
                    ie_doc_set_active(d, t);
                else
                    say(h, "%s has no visible layer yet. Press Add.", ie_channel_label(ch));
            }
            ImGui::SetItemTooltip("Select its top layer. The image view shows this channel then.");
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Add")) add_channel_layer(d, ch, "Layer");
            ImGui::SameLine();
            ImGui::Text("%d", count);
            ImGui::TableNextColumn();
            ImGui::Checkbox("##also", &m->also[c]);
            ImGui::SetItemTooltip("Every brush stroke also paints this value here, as one undo step");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1);
            if (ch == IE_CH_COLOUR || ch == IE_CH_EMISSIVE || ch >= IE_CH_TEXTURE1)
                ImGui::ColorEdit3("##value", m->also_value[c], ImGuiColorEditFlags_NoInputs);
            else if (ch == IE_CH_NORMAL) {
                m->also_value[c][0] = m->also_value[c][1] = 128.0f / 255.0f;
                m->also_value[c][2] = 1;
                ImGui::TextDisabled("flat");
            } else if (slider("##value", &m->also_value[c][0], 0, 1))
                m->also_value[c][1] = m->also_value[c][2] = m->also_value[c][0];
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText("Normals from height");
    ImGui::PushItemWidth(em * 11);
    slider("Live relief", &m->scene.height_strength, 0, 64, "%.1f px");
    ImGui::SetItemTooltip("Lights the height channel as if it were a normal map. Changes nothing in the image.");
    slider("Strength", &m->normal_strength, 0.1f, 64, "%.1f px");
    ImGui::PopItemWidth();
    ImGui::Checkbox("Repeats at the edges", &m->normal_wrap);
    ImGui::SameLine();
    if (theme_primary("Make normal layer", ImVec2(0, 0))) make_normals(m, h);
    ImGui::SetItemTooltip("From the height channel, or from the colour's brightness when there is no height");
}

static void tab_model(matws *m, const matws_host *h) {
    const float em = ImGui::GetFontSize();
    if (ImGui::Button("Load model...")) ask_file(m, h, FILE_MODEL);
    ImGui::SetItemTooltip("glTF, GLB, FBX or OBJ. You can also drop the file on the window.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 9);
    if (ImGui::BeginCombo("##shape", "Simple shape")) {
        for (int s = 0; s < IE_SHAPE_COUNT; s++)
            if (ImGui::Selectable(ie_shape_name((ie_shape)s))) {
                char t[32];
                SDL_snprintf(t, sizeof t, "shape:%s", ie_shape_name((ie_shape)s));
                ie_doc_set_attachment(h->doc, KEY_MODEL, t, SDL_strlen(t), "Choose shape");
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Centre view")) reset_camera(m);
    if (m->shader && m->shader->kind == IE_SHADER_IMAGE)
        ImGui::TextWrapped("An image shader is showing. Choose a material shader, such as Standard, to see the model.");
    if (m->mesh) {
        ImGui::Text("%u triangles%s", m->mesh->index_count / 3, m->mesh->has_uv ? "" : ", no texture coordinates");
        if (m->mesh->part_count > 1 && ImGui::TreeNode("parts", "%u materials", m->mesh->part_count)) {
            for (uint32_t i = 0; i < SDL_min(m->mesh->part_count, 64u); i++) {
                bool on = !(m->scene.hidden_parts >> i & 1);
                ImGui::PushID((int)i);
                if (ImGui::Checkbox(m->mesh->parts[i].name, &on)) m->scene.hidden_parts ^= 1ull << i;
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    }
    r3d_scene *s = &m->scene;
    ImGui::PushItemWidth(em * 11);
    static const char *const VIEWS[R3D_VIEW_COUNT] = {
        "Shaded", "Colour",   "Normal map",          "Final normals", "Roughness", "Metallic", "Ambient occlusion",
        "Height", "Emissive", "Texture coordinates", "Clay"
    };
    ImGui::Combo("Show", &s->view, VIEWS, R3D_VIEW_COUNT);
    slider("Texture repeat", &s->repeat, 1, 16, "%.0f");
    s->repeat = SDL_roundf(s->repeat);
    ImGui::PopItemWidth();
    ImGui::Checkbox("Wireframe", &s->wireframe);
    ImGui::SameLine();
    ImGui::Checkbox("Transparency cuts holes", &s->cutout);
    ImGui::SeparatorText("Light");
    ImGui::PushItemWidth(em * 11);
    ImGui::SliderAngle("Direction", &m->light_yaw, -180, 180);
    ImGui::SetItemTooltip("Or drag in the view with Shift held");
    ImGui::SliderAngle("Height##light", &m->light_pitch, -85, 85);
    slider("Strength", &s->light_strength, 0, 8);
    ImGui::ColorEdit3("Light colour", s->light_colour, ImGuiColorEditFlags_NoInputs);
    slider("Surroundings", &s->environment, 0, 4);
    ImGui::SliderAngle("Turn surroundings", &s->environment_turn, -180, 180);
    slider("Exposure", &s->exposure, 0.1f, 8);
    ImGui::ColorEdit3("Background", s->background, ImGuiColorEditFlags_NoInputs);
    ImGui::PopItemWidth();
}

static void shader_settings(matws *m, const matws_host *h) {
    bool commit = false;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 11);
    for (int i = 0; i < m->shader->param_count; i++) {
        ie_shader_param *p = &m->shader->params[i];
        const bool range = p->lo < p->hi;
        bool changed = false, now = false;
        ImGui::PushID(p->name);
        switch (p->type) {
        case IE_PARAM_COLOUR: changed = ImGui::ColorEdit3(p->label, p->value, ImGuiColorEditFlags_Float); break;
        case IE_PARAM_BOOL: {
            bool b = p->value[0] > 0.5f;
            if (ImGui::Checkbox(p->label, &b)) {
                p->value[0] = b;
                changed = now = true;
            }
            break;
        }
        case IE_PARAM_INT: {
            int v = (int)SDL_roundf(p->value[0]);
            if (range ? ImGui::SliderInt(p->label, &v, (int)p->lo, (int)p->hi, "%d", ImGuiSliderFlags_AlwaysClamp)
                      : ImGui::DragInt(p->label, &v)) {
                p->value[0] = (float)v;
                changed = true;
            }
            break;
        }
        default: {
            const int n = p->type == IE_PARAM_FLOAT    ? 1
                          : p->type == IE_PARAM_FLOAT2 ? 2
                          : p->type == IE_PARAM_FLOAT3 ? 3
                                                       : 4;
            changed = range ? ImGui::SliderScalarN(p->label, ImGuiDataType_Float, p->value, n, &p->lo, &p->hi, "%.3f",
                                                   ImGuiSliderFlags_AlwaysClamp)
                            : ImGui::DragScalarN(p->label, ImGuiDataType_Float, p->value, n, 0.01f, NULL, NULL, "%.3f");
        }
        }
        if (now || ImGui::IsItemDeactivatedAfterEdit()) commit = true;
        if (changed) m->redraw = m->image_dirty = true;
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
    if (commit) commit_values(m, h->doc);
}

static const char HELP[] =
    "float4 surface(Surface s)  runs on the model and returns linear colour and alpha.\n"
    "float4 image(float2 uv, float4 colour)  runs on the active layer instead.\n"
    "void vertex(inout float3 position, inout float3 normal, inout float2 uv)  is optional and moves the model.\n\n"
    "Surface: position, normal, meshNormal, tangent, bitangent, view, uv, colour, alpha, roughness, metallic, occlusion, height, emissive\n\n"
    "shade(s) - the standard lighting.  lightOne(s, direction, colour), lightEnvironment(s) - its parts\n"
    "resample(s, uv) - read all channels at another place\n"
    "colourAt, normalAt, roughnessAt, metallicAt, occlusionAt, heightAt, emissiveAt, texture1At ... texture4At (uv)\n"
    "environment(direction, roughness), noise(p), fbm(p), luminance(c), srgbToLinear(c), linearToSrgb(c)\n"
    "Time, CameraPosition, LightDirection, LightColour, TextureSize, PI\n\n"
    "Settings:  uniform float Name < label = \"Text\"; min = 0; max = 1; > = 0.5;\n"
    "Types: float to float4, int, bool, and float3 with type = \"color\"";

static void tab_shader(matws *m, const matws_host *h) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(em * 9);
    if (ImGui::BeginCombo("##examples", "Shaders")) {
        for (int i = 0; i < shader_library_count; i++) {
            char label[64];
            SDL_strlcpy(label, shader_library[i].name, sizeof label);
            label[0] = (char)SDL_toupper(label[0]);
            if (!ImGui::Selectable(label)) continue;
            watch_file(m, NULL);
            set_shader(m, h->doc, shader_library[i].text, SDL_strlen(shader_library[i].text));
            if (SDL_strstr(shader_library[i].text, "Time")) m->playing = true;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Open...")) ask_file(m, h, FILE_SHADER_OPEN);
    ImGui::SetItemTooltip("The file reloads here whenever you save it in another editor");
    ImGui::SameLine();
    if (ImGui::Button("Save as...")) ask_file(m, h, FILE_SHADER_SAVE);
    ImGui::SameLine();
    ImGui::Checkbox("Play", &m->playing);
    ImGui::SetItemTooltip("Let Time run");
    if (m->watch) {
        ImGui::TextDisabled("Watching %s", app_basename(m->watch));
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) watch_file(m, NULL);
    }
    if (m->shader && m->shader->kind == IE_SHADER_IMAGE) {
        if (ImGui::Button("Apply to active layer")) apply_image(m, h);
        ImGui::SetItemTooltip("Adds the result as a new layer above it");
    }
    if (m->shader && m->shader->param_count) shader_settings(m, h);
    if (m->failed || m->messages[0]) {
        ImGui::PushStyleColor(ImGuiCol_Text, m->failed ? ImVec4(1.0f, 0.5f, 0.45f, 1) : ImVec4(0.95f, 0.8f, 0.4f, 1));
        ImGui::TextWrapped("%s", m->messages);
        ImGui::PopStyleColor();
        if (m->failed && m->program) ImGui::TextDisabled("The view still shows the last version that worked.");
    }
    check_style(m);
    code_colours(m->text, m->shader, &m->mark);
    if (ImGui::TreeNode("What can I use?")) {
        ImGui::TextWrapped("%s", HELP);
        ImGui::TreePop();
    }
#ifndef IE_MOBILE
    if (ImGui::SmallButton("Edit highlighting...")) edit_style(m, h);
    ImGui::SetItemTooltip("Colours and word lists, in a text file of your own:\n%s", m->style_path);
#endif
    if (m->style_error[0]) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.8f, 0.4f, 1));
        ImGui::TextWrapped("%s", m->style_error);
        ImGui::PopStyleColor();
    }
    if (code_edit("##source", m->text, TEXT_MAX, ImVec2(-1, SDL_max(ImGui::GetContentRegionAvail().y, em * 16)),
                  m->style, m->shader, m->failed ? ie_hlsl_error_line(m->messages) : 0, &m->mark)) {
        m->text_dirty = m->text_uncommitted = true;
        m->text_changed = SDL_max(SDL_GetTicks(), (Uint64)1);
    }
    if (!ImGui::IsItemActive()) matws_flush(m, h->doc);
}

static void tab_bake(matws *m, const matws_host *h) {
    const float em = ImGui::GetFontSize();
    static const char *const KINDS[] = { "Normals from a detailed model", "Ambient occlusion", "Curvature" };
    int kind = m->bake_kind;
    ImGui::PushItemWidth(em * 14);
    if (ImGui::Combo("Bake", &kind, KINDS, 3)) m->bake_kind = (ie_bake_kind)kind;
    if (ImGui::Button("Detailed model...")) ask_file(m, h, FILE_DETAIL);
    ImGui::SetItemTooltip("A high-poly version of the same model, in the same place. It is used for baking only.");
    ImGui::SameLine();
    if (m->detail) {
        ImGui::Text("%s, %u triangles", m->detail_name, m->detail->index_count / 3);
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove") && !m->bake) free_detail(m);
    } else
        ImGui::TextDisabled(m->bake_kind == IE_BAKE_NORMAL ? "needed for normals" : "optional");
    if (m->detail) slider("Largest gap between the two", &m->bake_distance, 0.001f, 0.2f, "%.3f");
    if (m->bake_kind == IE_BAKE_AO) {
        ImGui::SliderInt("Quality", &m->bake_samples, 16, 1024, "%d rays",
                         ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        slider("Reach", &m->bake_reach, 0.02f, 1);
    }
    ImGui::PopItemWidth();
    if (m->bake) {
        ImGui::ProgressBar(bake_job_progress(m->bake), ImVec2(em * 14, 0));
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            bake_job_free(m->bake);
            m->bake = NULL;
        }
        return;
    }
    const bool ready = m->mesh && m->mesh->has_uv && m->bvh && (m->bake_kind != IE_BAKE_NORMAL || m->detail_bvh);
    ImGui::BeginDisabled(!ready);
    if (theme_primary("Bake to a new layer", ImVec2(0, 0))) {
        ie_bake_desc d;
        SDL_zero(d);
        d.kind = m->bake_kind;
        d.low = m->mesh;
        d.low_bvh = m->bvh;
        d.high = m->detail;
        d.high_bvh = m->detail_bvh;
        d.width = ie_doc_width(h->doc);
        d.height = ie_doc_height(h->doc);
        d.distance = m->bake_distance;
        d.reach = m->bake_reach;
        d.samples = m->bake_samples;
        m->bake = bake_job_start(&d);
        if (!m->bake) h->error(h->user, "The bake could not start: out of memory.");
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("Size: %d x %d, like the document", ie_doc_width(h->doc), ie_doc_height(h->doc));
}

static void finish_bake(matws *m, const matws_host *h) {
    static const ie_channel TO[3] = { IE_CH_NORMAL, IE_CH_AO, IE_CH_TEXTURE1 };
    static const char *const NAME[3] = { "Baked normals", "Baked occlusion", "Curvature" };
    if (!m->bake || bake_job_progress(m->bake) < 1 || ie_doc_in_stroke(h->doc) || ie_doc_lifted(h->doc) || h->busy)
        return;
    const int k = m->bake_kind;
    add_pixels(m, h, TO[k], NAME[k], IE_FMT_RGBA8, bake_job_result(m->bake));
    bake_job_free(m->bake);
    m->bake = NULL;
}

static void tab_export(matws *m, const matws_host *h) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(em * 12);
    if (ImGui::BeginCombo("For", ie_export_preset_name((ie_export_preset)m->preset))) {
        for (int i = 0; i < IE_EXPORT_PRESET_COUNT; i++)
            if (ImGui::Selectable(ie_export_preset_name((ie_export_preset)i), i == m->preset)) m->preset = i;
        ImGui::EndCombo();
    }
    ImGui::Checkbox("KTX2 instead of PNG", &m->ktx2);
    ImGui::SetItemTooltip("With mipmaps, for engines that load KTX2 directly");
    ie_export_file f[IE_CH_COUNT];
    const int n = ie_export_list(h->doc, (ie_export_preset)m->preset, f, IE_CH_COUNT);
    char name[256];
    base_name(h->path, name, sizeof name);
    for (int i = 0; i < n; i++) ImGui::BulletText("%s%s.%s", name, f[i].suffix, m->ktx2 ? "ktx2" : "png");
    ImGui::BeginDisabled(n == 0);
    if (theme_primary("Export textures...", ImVec2(0, 0))) ask_file(m, h, FILE_EXPORT);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Export model with textures (.glb)...")) ask_file(m, h, FILE_EXPORT_GLB);
}

static void popups(matws *m, const matws_host *h) {
    const ImGuiWindowFlags fl = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    const ImVec2 mid = ImGui::GetMainViewport()->GetCenter();
    const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (m->ask_replace) {
        ImGui::OpenPopup("Replace textures?");
        m->ask_replace = false;
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Replace textures?", NULL, fl)) {
        ImGui::Text("%d of these files already exist in this folder.", m->replace_count);
        if (theme_primary("Replace", ImVec2(0, 0))) {
            ImGui::CloseCurrentPopup();
            export_now(m, h, true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || esc) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (m->ask_path && !ImGui::IsPopupOpen("Path##material")) ImGui::OpenPopup("Path##material");
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Path##material", NULL, fl)) {
        ImGui::TextUnformatted(m->ask_path == FILE_EXPORT ? "Folder to export to:" : "File:");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 30);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##path", m->typed, sizeof m->typed, ImGuiInputTextFlags_EnterReturnsTrue);
        if ((theme_primary("OK", ImVec2(0, 0)) || enter) && m->typed[0]) {
            const int kind = m->ask_path;
            m->ask_path = FILE_NONE;
            ImGui::CloseCurrentPopup();
            file_chosen(m, h, kind, m->typed);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || esc) {
            m->ask_path = FILE_NONE;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

/* ---- frame ---- */

bool matws_frame(matws *m, const matws_host *h, SDL_FRect area) {
    const Uint64 now = SDL_GetTicks();
    if (m->playing) m->time += (double)SDL_min(now - m->clock, (Uint64)100) / 1000.0;
    m->clock = now;
    if (ie_doc_width(h->doc) != m->docw || ie_doc_height(h->doc) != m->doch) { /* cropped or scaled */
        m->docw = ie_doc_width(h->doc);
        m->doch = ie_doc_height(h->doc);
        ie_material_free(m->mat);
        m->mat = NULL;
        ie_uvmap_free(m->uvmap);
        m->uvmap = NULL;
        if (m->bake) {
            bake_job_free(m->bake);
            m->bake = NULL;
            say(h, "The bake stopped because the canvas changed size.");
        }
        m->image_dirty = m->redraw = true;
    }
    if (m->docw < 1) return false; /* infinite canvases have no texture to put on a model */
    if (!m->open) {
        if (m->bake) finish_bake(m, h);
        return m->bake != NULL;
    }
    read_document(m, h);
    if (!ie_doc_in_stroke(h->doc)) check_watch(m, h);
    finish_bake(m, h);
    const bool more = update_3d(m, h);

    if (!m->seen) { /* two views are too much for an upright phone */
        m->seen = true;
        if (area.w < ImGui::GetFontSize() * 36.0f) m->layout = 2;
    }
    const float share = matws_canvas_share(m), grip = theme_gap();
    const float x0 = area.x + area.w * share;
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                                ImGuiWindowFlags_NoScrollWithMouse;
    if (m->layout == 0) { /* only a small bar, to get back */
        ImGui::SetNextWindowPos(ImVec2(area.x + area.w - grip, area.y + grip), ImGuiCond_Always, ImVec2(1, 0));
        ImGui::SetNextWindowSize(ImVec2(0, 0));
    } else {
        ImGui::SetNextWindowPos(ImVec2(x0, area.y));
        ImGui::SetNextWindowSize(ImVec2(SDL_max(1.0f, area.x + area.w - x0), area.h));
    }
    if (ImGui::Begin("material", NULL, fl | (m->layout == 0 ? ImGuiWindowFlags_AlwaysAutoResize : 0))) {
        static const char *const LAYOUTS[] = { "Image", "Both", "Model" };
        theme_segments("##layout", LAYOUTS, 3, &m->layout, m->layout == 0 ? ImGui::GetFontSize() * 14.0f : 0);
        if (m->layout != 0) {
            ImGui::SameLine(0, ImGui::GetFontSize() * 1.5f);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + SDL_roundf(ImGui::GetFontSize() * 0.2f));
            ImGui::Checkbox("Paint on model", &m->paint_mode);
            ImGui::SetItemTooltip(
                "Left button paints with the current brush on the active layer.\nRight button or Alt turns the view, middle button moves it, the wheel zooms, Shift moves the light.");
            ImGui::SameLine(0, ImGui::GetFontSize());
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + SDL_roundf(ImGui::GetFontSize() * 0.2f));
            ImGui::BeginDisabled(ie_doc_in_stroke(h->doc) || h->busy);
            if (ImGui::Button("Examples")) ImGui::OpenPopup("examples");
            ImGui::SetItemTooltip("Ready-made materials with a normal map, roughness and so on, to look at and change");
            if (ImGui::BeginPopup("examples")) {
                const int i = matws_example_menu();
                if (i >= 0) h->example(h->user, i);
                ImGui::EndPopup();
            }
            ImGui::EndDisabled();
            const float left = ImGui::GetContentRegionAvail().y;
            const ImVec2 view(SDL_max(1.0f, ImGui::GetContentRegionAvail().x),
                              SDL_max(ImGui::GetFontSize() * 8, left * 0.52f));
            if (ImGui::BeginChild("viewport", view, 0,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
                viewport(m, h, view);
            ImGui::EndChild();
            ImGui::BeginDisabled(ie_doc_in_stroke(h->doc) || h->busy);
            static const char *const TABS[] = { "Channels", "Model", "Shader", "Bake", "Export" };
            static void (*const DRAW[])(matws *, const matws_host *) = { tab_channels, tab_model, tab_shader, tab_bake,
                                                                         tab_export };
            theme_segments("##tabs", TABS, (int)SDL_arraysize(TABS), &m->tab, 0);
            ImGui::PushID(m->tab); /* each tab keeps its own scroll position */
            if (ImGui::BeginChild("tab")) DRAW[m->tab](m, h);
            ImGui::EndChild();
            ImGui::PopID();
            ImGui::EndDisabled();
        }
        popups(m, h);
    }
    ImGui::End();
    if (m->layout == 1) { /* the border between image and model */
        ImGui::SetNextWindowPos(ImVec2(x0 - grip, area.y));
        ImGui::SetNextWindowSize(ImVec2(grip, area.h));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        if (ImGui::Begin("grip", NULL, fl)) {
            ImGui::InvisibleButton("##grip", ImVec2(grip, SDL_max(1.0f, area.h)));
            const bool held = ImGui::IsItemHovered() || ImGui::IsItemActive();
            if (held) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            const float my = area.y + area.h * 0.5f, half = SDL_min(area.h * 0.5f, ImGui::GetFontSize() * 1.5f),
                        in = grip * 0.25f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(x0 - grip + in, my - half), ImVec2(x0 - in, my + half),
                ImGui::GetColorU32(held ? ImGuiCol_SeparatorActive : ImGuiCol_ScrollbarGrab), grip);
            if (ImGui::IsItemActive() && area.w > 1)
                m->split = SDL_clamp((ImGui::GetIO().MousePos.x - area.x) / area.w, 0.1f, 0.8f);
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
    /* Typing waits a moment before it compiles, so keep frames coming until then. */
    return more || m->playing || m->stroking || m->bake || (m->text_dirty && m->r) || m->mesh_new;
}
