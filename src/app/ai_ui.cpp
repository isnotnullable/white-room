/* SPDX-License-Identifier: MIT */
#include "ai_ui.h"
#include "theme.h"

#include <stdlib.h>

#include "imgui.h"

#include "ai_jobs.h"
#include "ai_settings.h"
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_http.h"
#include "ie/ie_material.h"
#include "ie/ie_run.h"
#include "secrets.h"
#include "yyjson/yyjson.h"

#ifndef IE_VERSION
#  define IE_VERSION "dev"
#endif

enum { MAX_MODELS = 128, MAX_ROWS = 12, MAX_DOWNLOADS = 64, THUMB = 320, RUNTIME = -2 };

struct Model {
    int conn; /* index into the connections */
    char id[128], name[160], license[160], version[64], destination[128];
    uint32_t tasks, caps;
    int kind, scale;
};

enum Shape { SHAPE_LAYERS, SHAPE_NEW_IMAGE }; /* what becomes of the result */

struct Row { /* a job in the list */
    ai_job *job;
    int task; /* AI_TASK index */
    Model model;
    char conn_id[24], conn_name[64];
    char recipe[IE_RECIPE_MAX];
    int doc; /* g.doc_serial when it started */
    Shape shape;
    int in_w, in_h;
    ie_image base; /* picture under an extended result */
    SDL_Texture *thumb;
    float thumb_w, thumb_h;
    bool local_only, repeats; /* the document was, so its results are too */
    bool hosted, described, accepted, stopped, settled, applied, opened, told;
    double charged;
    char error[512];
    /* A whole material: its textures go to the model one after another. */
    ie_doc *source; /* a copy of the material, or NULL */
    char *request;  /* the same for every texture */
    int scale;
    unsigned todo;  /* channels the model has not done, one bit each */
    int textures;   /* how many it does in all */
    bool confirmed; /* the user agreed to send them */
    uint8_t *made[IE_CH_COUNT];
};

struct Lister {
    ai_job *job;
    char conn_id[24];
};
struct Listed {
    char conn_id[24];
    char error[400];
    bool done;
};

static struct {
    bool ready, panel, models_window, focus_panel;
    SDL_Renderer *ren;
    void (*settle)(void *);
    void *settle_user;
    Uint32 wake;
    ai_settings set;
    int doc_serial, serials; /* of the document that shows, and the last one given out */
    ai_ui_doc *away;         /* the documents that are open but do not show */

    Model model[MAX_MODELS];
    int models;
    Lister lister[AI_MAX_CONNECTIONS];
    Listed listed[AI_MAX_CONNECTIONS];
    bool list_wanted;
    char trusted[AI_MAX_CONNECTIONS][24]; /* "don't ask again" until the editor closes */

    /* the panel */
    int task;
    char prompt[2000], negative[1000];
    char seed[24];
    bool new_seed, wrap;
    int scale;
    int pad[4]; /* left, top, right, bottom */
    float strength, roughness, metallic, blend, change;
    bool invert, directx;
    bool all_textures, model_maps; /* upscaling a material */
    char note[400];

    Row row[MAX_ROWS];
    int rows;
    int open_row; /* its result was asked for, or -1 */
    bool remember;

    ai_download dl[MAX_DOWNLOADS];
    int downloads;
    ai_job *download;
    int download_at;        /* index into dl, or RUNTIME */
    int download_part;      /* which of its files, -1 = the first */
    uint64_t download_done; /* bytes of the files before it */
    bool want_runtime;      /* what to download next: this, then that */
    int want_model;         /* or -1 */
    ai_runtime runtime;
    bool runtime_offered, runtime_there, runtime_slow;
    char download_error[400];
    char key_input[512];
    int key_for;
    int unfold; /* the connection just added, or -1 */

    uint8_t *mask;
    int mask_w, mask_h, mask_x0, mask_y0, mask_x1, mask_y1; /* bounds of what is set */
    bool mask_dirty;
    SDL_Texture *overlay;
    int overlay_w, overlay_h;
    double seen[4];

    SDL_FRect rect[2]; /* of the open windows */
    char status[400];
    bool has_status;
} g;

struct ai_ui_doc {
    int serial;
    uint8_t *mask;
    int w, h, x0, y0, x1, y1;
    ai_ui_doc *next;
};

/* ---- small helpers ---- */

/* Is this document open, but behind another one? */
static bool is_away(int serial) {
    for (const ai_ui_doc *k = g.away; k; k = k->next)
        if (k->serial == serial) return true;
    return false;
}

static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(g.status, sizeof g.status, fmt, ap);
    va_end(ap);
    g.has_status = true;
}

const char *ai_ui_status(void) {
    if (!g.has_status) return NULL;
    g.has_status = false;
    return g.status;
}

static void warn(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.65f, 0.3f, 1.0f));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

static void changed(void) {
    if (!ai_settings_save(&g.set)) say("The AI settings could not be saved.");
}

static ai_connection *conn_by_id(const char *id) {
    for (int i = 0; i < g.set.count; i++)
        if (!SDL_strcmp(g.set.c[i].id, id)) return &g.set.c[i];
    return NULL;
}

static bool leaves(const Model *m) { return m->kind != IE_KIND_LOCAL_OPEN || (m->caps & IE_CAP_DATA_LEAVES) != 0; }

static void ref_of(const Model *m, char *out, size_t cap) {
    SDL_snprintf(out, cap, "%s/%s", g.set.c[m->conn].id, m->id);
}

static bool supports(const Model *m, int task) {
    ie_model_info i;
    SDL_zero(i);
    i.struct_size = sizeof i;
    i.task_mask = m->tasks;
    i.caps = m->caps;
    /* The built-in methods have no imagination to fill seams with. */
    if (g.set.c[m->conn].kind == AI_BUILTIN) return (m->tasks & (uint32_t)AI_TASK[task].task) != 0;
    return ie_run_supports(&i, AI_TASK[task].task);
}

/* The model to use: the latest choice that is available, else the first. */
static int choose(int task, bool local_only, int skip) {
    char ref[160];
    for (int k = 0; k < AI_ORDER; k++)
        for (int i = 0; i < g.models && g.set.order[task][k][0]; i++) {
            ref_of(&g.model[i], ref, sizeof ref);
            if (i != skip && !SDL_strcmp(ref, g.set.order[task][k]) && supports(&g.model[i], task) &&
                !(local_only && leaves(&g.model[i])))
                return i;
        }
    /* Prefer one that runs here, and a real model to a built-in method. A
     * server is only the choice when nothing else can do it; sending is always
     * confirmed. */
    int best = -1;
    for (int i = 0; i < g.models; i++)
        if (i != skip && supports(&g.model[i], task) && !leaves(&g.model[i]) &&
            (best < 0 || g.model[best].conn == AI_BUILTIN))
            best = i;
    for (int i = 0; best < 0 && !local_only && skip < 0 && i < g.models; i++)
        if (supports(&g.model[i], task)) best = i;
    return best;
}

/* ---- lists of models ---- */

static void refresh(void) { g.list_wanted = true; }

static void drop_models(const char *conn_id) {
    int n = 0;
    for (int i = 0; i < g.models; i++) {
        const bool known = g.model[i].conn < g.set.count;
        if (known && SDL_strcmp(g.set.c[g.model[i].conn].id, conn_id) != 0) g.model[n++] = g.model[i];
    }
    g.models = n;
}

static void copy_str(char *out, size_t cap, yyjson_val *o, const char *key) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, key));
    SDL_strlcpy(out, s ? s : "", cap);
}

static void add_models(int conn, const char *json) {
    yyjson_doc *d = yyjson_read(json, SDL_strlen(json), 0);
    yyjson_val *o;
    size_t i, max;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "models"), i, max, o) {
        if (g.models == MAX_MODELS) break;
        Model *m = &g.model[g.models++];
        SDL_zerop(m);
        m->conn = conn;
        copy_str(m->id, sizeof m->id, o, "id");
        copy_str(m->name, sizeof m->name, o, "name");
        copy_str(m->license, sizeof m->license, o, "license");
        copy_str(m->version, sizeof m->version, o, "version");
        copy_str(m->destination, sizeof m->destination, o, "destination");
        m->tasks = (uint32_t)yyjson_get_uint(yyjson_obj_get(o, "tasks"));
        m->caps = (uint32_t)yyjson_get_uint(yyjson_obj_get(o, "caps"));
        m->kind = yyjson_get_int(yyjson_obj_get(o, "kind"));
        m->scale = yyjson_get_int(yyjson_obj_get(o, "scale"));
    }
    yyjson_doc_free(d);
    /* Answers arrive in any order; the list keeps the order of the connections. */
    for (int k = 1; k < g.models; k++)
        for (int n = k; n > 0 && g.model[n].conn < g.model[n - 1].conn; n--) {
            const Model t = g.model[n];
            g.model[n] = g.model[n - 1];
            g.model[n - 1] = t;
        }
}

static Listed *listed_of(const char *conn_id) {
    Listed *spare = NULL;
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++) {
        if (!SDL_strcmp(g.listed[i].conn_id, conn_id)) return &g.listed[i];
        if (!spare && (!g.listed[i].conn_id[0] || !conn_by_id(g.listed[i].conn_id))) spare = &g.listed[i];
    }
    if (!spare) spare = &g.listed[0];
    SDL_zerop(spare);
    SDL_strlcpy(spare->conn_id, conn_id, sizeof spare->conn_id);
    return spare;
}

static void start_listing(bool local_only) {
    g.list_wanted = false;
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++) {
        ai_job_free(g.lister[i].job);
        SDL_zero(g.lister[i]);
    }
    for (int i = 0; i < g.set.count; i++) {
        ai_connection *c = &g.set.c[i];
        const ai_template *t = &AI_TEMPLATE[c->kind];
        Listed *l = listed_of(c->id);
        l->error[0] = 0;
        l->done = false;
        if (!c->enabled) {
            drop_models(c->id);
            continue;
        }
        /* Some connections ask their server. Nobody is contacted for a
         * document that is to stay here. */
        const bool remote = t->endpoint && !ie_url_is_local(c->endpoint);
        if (local_only && remote) {
            SDL_strlcpy(l->error, "Not contacted, because this document is local only.", sizeof l->error);
            continue;
        }
        char *json = ai_request_json(&g.set, c, NULL);
        g.lister[i].job = json ? ai_job_list(json, g.wake) : NULL;
        SDL_strlcpy(g.lister[i].conn_id, c->id, sizeof g.lister[i].conn_id);
        if (json) SDL_memset(json, 0, SDL_strlen(json));
        SDL_free(json);
    }
}

static void poll_listing(void) {
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++) {
        Lister *l = &g.lister[i];
        const ai_state s = l->job ? ai_job_state(l->job) : AI_STARTING;
        if (s != AI_DONE && s != AI_FAILED) continue;
        ai_connection *c = conn_by_id(l->conn_id);
        if (c) {
            Listed *n = listed_of(l->conn_id);
            drop_models(c->id);
            if (s == AI_DONE)
                add_models((int)(c - g.set.c), ai_job_text(l->job));
            else
                SDL_strlcpy(n->error, ai_job_text(l->job), sizeof n->error);
            n->done = true;
        }
        ai_job_free(l->job);
        l->job = NULL;
    }
}

/* ---- the mask ---- */

static bool joined(const ie_doc *d) { return ie_doc_mode(d) == IE_CANVAS_WRAP; }

static void mask_drop(void) {
    SDL_free(g.mask);
    g.mask = NULL;
    g.mask_dirty = true;
}

static bool mask_ready(const ie_doc *d) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    if (w < 1 || h < 1) return false; /* infinite */
    if (g.mask && g.mask_w == w && g.mask_h == h) return true;
    mask_drop();
    g.mask = (uint8_t *)SDL_calloc((size_t)w, (size_t)h);
    g.mask_w = w;
    g.mask_h = h;
    g.mask_x0 = w;
    g.mask_y0 = h;
    g.mask_x1 = g.mask_y1 = 0;
    return g.mask != NULL;
}

static bool mask_empty(void) { return !g.mask || g.mask_x1 <= g.mask_x0 || g.mask_y1 <= g.mask_y0; }

static void mask_bounds(void) {
    int x0 = g.mask_w, y0 = g.mask_h, x1 = 0, y1 = 0;
    for (int y = 0; y < g.mask_h; y++) {
        const uint8_t *r = g.mask + (size_t)y * (size_t)g.mask_w;
        int a = 0, b = g.mask_w;
        while (a < b && !r[a]) a++;
        if (a == b) continue;
        while (!r[b - 1]) b--;
        x0 = SDL_min(x0, a);
        x1 = SDL_max(x1, b);
        y0 = SDL_min(y0, y);
        y1 = y + 1;
    }
    g.mask_x0 = x0;
    g.mask_y0 = y0;
    g.mask_x1 = x1;
    g.mask_y1 = y1;
    g.mask_dirty = true;
}

void ai_ui_mask_stroke(ie_doc *d, double ax, double ay, double bx, double by, float diameter, bool erase) {
    if (!mask_ready(d)) {
        say("There is not enough memory for a mask.");
        return;
    }
    const bool wrap = joined(d);
    const int w = g.mask_w, h = g.mask_h;
    if (wrap) { /* start in the first repeat; the stroke may leave it */
        const double kx = SDL_floor(ax / w) * w, ky = SDL_floor(ay / h) * h;
        ax -= kx;
        bx -= kx;
        ay -= ky;
        by -= ky;
    }
    const double r = SDL_max(diameter * 0.5, 0.75), dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    const double lx = wrap ? -w : 0, hx = wrap ? 2.0 * w : w, ly = wrap ? -h : 0, hy = wrap ? 2.0 * h : h;
    const int x0 = (int)SDL_clamp(SDL_floor(SDL_min(ax, bx) - r), lx, hx),
              x1 = (int)SDL_clamp(SDL_ceil(SDL_max(ax, bx) + r) + 1, lx, hx);
    const int y0 = (int)SDL_clamp(SDL_floor(SDL_min(ay, by) - r), ly, hy),
              y1 = (int)SDL_clamp(SDL_ceil(SDL_max(ay, by) + r) + 1, ly, hy);
    for (int y = y0; y < y1; y++) {
        uint8_t *row = g.mask + (size_t)ie_floormod(y, h) * (size_t)w;
        for (int x = x0; x < x1; x++) {
            const double px = x + 0.5 - ax, py = y + 0.5 - ay;
            const double t = len2 > 0 ? SDL_clamp((px * dx + py * dy) / len2, 0.0, 1.0) : 0.0;
            const double ex = px - t * dx, ey = py - t * dy;
            if (ex * ex + ey * ey <= r * r) row[ie_floormod(x, w)] = erase ? 0 : 255;
        }
    }
    if (!erase && x1 > x0 && y1 > y0) {
        const bool over_x = x0 < 0 || x1 > w, over_y = y0 < 0 || y1 > h;
        g.mask_x0 = over_x ? 0 : SDL_min(g.mask_x0, x0);
        g.mask_x1 = over_x ? w : SDL_max(g.mask_x1, x1);
        g.mask_y0 = over_y ? 0 : SDL_min(g.mask_y0, y0);
        g.mask_y1 = over_y ? h : SDL_max(g.mask_y1, y1);
    }
    g.mask_dirty = true;
}

struct TileCopy {
    uint8_t *out;
    int w, h;
};

static void copy_a8(ie_tile_key k, const ie_tile *t, void *user) {
    const TileCopy *c = (const TileCopy *)user;
    if (k.level != 0 || ie_tile_format(t) != IE_FMT_A8 || k.tx < 0 || k.ty < 0) return;
    const uint8_t *px = (const uint8_t *)ie_tile_data(t);
    const int64_t x0 = k.tx * IE_TILE_SIZE, y0 = k.ty * IE_TILE_SIZE;
    if (x0 >= c->w) return;
    const size_t n = (size_t)SDL_min((int64_t)IE_TILE_SIZE, c->w - x0);
    for (int y = 0; y < IE_TILE_SIZE && y0 + y < c->h; y++)
        SDL_memcpy(c->out + (size_t)(y0 + y) * (size_t)c->w + x0, px + y * IE_TILE_SIZE, n);
}

/* What to regenerate, SDL_malloc'd: the painted mask, else the selection. */
static uint8_t *take_mask(const ie_doc *d) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    TileCopy c = { (uint8_t *)SDL_calloc((size_t)w, (size_t)h), w, h };
    if (!c.out) return NULL;
    if (!mask_empty() && g.mask_w == w && g.mask_h == h)
        SDL_memcpy(c.out, g.mask, (size_t)w * (size_t)h);
    else
        ie_tile_store_foreach(ie_doc_selection(d), copy_a8, &c);
    return c.out;
}

static bool nothing_marked(const ie_doc *d) { return mask_empty() && !ie_doc_has_selection(d); }

void ai_ui_mask_options(ie_doc *d) {
    if (ImGui::Button("Clear")) mask_drop();
    ImGui::SameLine();
    if (ImGui::Button("Invert") && mask_ready(d)) {
        const size_t n = (size_t)g.mask_w * (size_t)g.mask_h;
        for (size_t i = 0; i < n; i++) g.mask[i] = (uint8_t)(255 - g.mask[i]);
        mask_bounds();
    }
    ImGui::TextWrapped(
        "Paint over what the AI tools should replace. Hold Shift to take some away. The mask is not part of the picture.");
    if (ImGui::Button("Fill selected area...")) {
        g.panel = g.focus_panel = true;
        g.task = 0;
    }
}

void ai_ui_draw(const canvas *c, ie_doc *d, SDL_FRect area) {
    if (mask_empty() || g.mask_w != ie_doc_width(d) || g.mask_h != ie_doc_height(d)) return;
    const int w = (int)area.w, h = (int)area.h;
    if (w < 1 || h < 1) return;
    if (g.overlay_w != w || g.overlay_h != h || !g.overlay) {
        if (g.overlay) SDL_DestroyTexture(g.overlay);
        g.overlay = SDL_CreateTexture(g.ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
        g.overlay_w = w;
        g.overlay_h = h;
        if (!g.overlay) return;
        SDL_SetTextureBlendMode(g.overlay, SDL_BLENDMODE_BLEND);
        g.mask_dirty = true;
    }
    double x, y;
    canvas_to_doc(c, d, area.x, area.y, &x, &y);
    const bool wrap = joined(d);
    const double now[4] = { x, y, canvas_zoom(c, d), wrap ? 1.0 : 0.0 };
    if (g.mask_dirty || SDL_memcmp(now, g.seen, sizeof now) != 0) {
        void *px;
        int pitch;
        if (!SDL_LockTexture(g.overlay, NULL, &px, &pitch)) return;
        const double step = 1.0 / canvas_zoom(c, d);
        for (int j = 0; j < h; j++) {
            uint8_t *o = (uint8_t *)px + (size_t)j * (size_t)pitch;
            SDL_memset(o, 0, (size_t)w * 4);
            double dy = SDL_floor(y + (j + 0.5) * step);
            if (wrap) dy = (double)ie_floormod((int64_t)dy, g.mask_h);
            if (dy < g.mask_y0 || dy >= g.mask_y1) continue;
            const uint8_t *m = g.mask + (size_t)dy * (size_t)g.mask_w;
            for (int i = 0; i < w; i++) {
                double dx = SDL_floor(x + (i + 0.5) * step);
                if (wrap) dx = (double)ie_floormod((int64_t)dx, g.mask_w);
                if (dx < g.mask_x0 || dx >= g.mask_x1 || !m[(int)dx]) continue;
                o[i * 4] = 255;
                o[i * 4 + 1] = 40;
                o[i * 4 + 2] = 90;
                o[i * 4 + 3] = (uint8_t)(m[(int)dx] * 115 / 255);
            }
        }
        SDL_UnlockTexture(g.overlay);
        SDL_memcpy(g.seen, now, sizeof now);
        g.mask_dirty = false;
    }
    SDL_RenderTexture(g.ren, g.overlay, NULL, &area);
}

/* ---- starting a job ---- */

static uint64_t random_seed(void) { return SDL_rand_bits() & 0x7FFFFFFFu; } /* fits every service */

static void row_free(Row *r) {
    ai_job_free(r->job);
    ie_image_free(&r->base);
    if (r->thumb) SDL_DestroyTexture(r->thumb);
    ie_doc_free(r->source);
    if (r->request) SDL_memset(r->request, 0, SDL_strlen(r->request));
    SDL_free(r->request);
    for (int c = 0; c < IE_CH_COUNT; c++) SDL_free(r->made[c]);
    SDL_zerop(r);
}

static void row_remove(int i) {
    row_free(&g.row[i]);
    SDL_memmove(&g.row[i], &g.row[i + 1], (size_t)(g.rows - i - 1) * sizeof g.row[0]);
    g.rows--;
    SDL_zero(g.row[g.rows]);
    g.open_row = -1;
}

static bool row_busy(const Row *r) { return !r->settled; }

/* A small copy that shows what would be sent. */
static void make_thumb(Row *r, const uint8_t *rgba, int w, int h) {
    const double k = SDL_min(1.0, (double)THUMB / SDL_max(w, h));
    const int tw = SDL_max(1, (int)(w * k)), th = SDL_max(1, (int)(h * k));
    uint8_t *px = (uint8_t *)SDL_malloc((size_t)tw * (size_t)th * 4);
    if (!px) return;
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            unsigned sum[4] = { 0, 0, 0, 0 }; /* a few samples per pixel are enough here */
            for (int s = 0; s < 9; s++) {
                const int sx = SDL_min(w - 1, (int)((x + (s % 3 + 0.5) / 3.0) / tw * w)),
                          sy = SDL_min(h - 1, (int)((y + (s / 3 + 0.5) / 3.0) / th * h));
                const uint8_t *p = rgba + ((size_t)sy * (size_t)w + (size_t)sx) * 4;
                for (int i = 0; i < 3; i++) sum[i] += p[i] * p[3];
                sum[3] += p[3];
            }
            uint8_t *o = px + ((size_t)y * (size_t)tw + (size_t)x) * 4;
            for (int i = 0; i < 3; i++) o[i] = (uint8_t)(sum[3] ? sum[i] / sum[3] : 0);
            o[3] = (uint8_t)(sum[3] / 9);
        }
    r->thumb = SDL_CreateTexture(g.ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, tw, th);
    if (r->thumb) SDL_UpdateTexture(r->thumb, NULL, px, tw * 4);
    SDL_free(px);
    r->thumb_w = (float)tw;
    r->thumb_h = (float)th;
}

static void make_recipe(Row *r, const ai_request *q) {
    static const char *const KINDS[] = { "", "local", "hosted open", "hosted closed" };
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    if (!d) return;
    yyjson_mut_val *o = yyjson_mut_obj(d), *p = yyjson_mut_obj(d);
    const Model *m = &r->model;
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "task", AI_TASK[r->task].key);
    yyjson_mut_obj_add_str(d, o, "kind", KINDS[SDL_clamp(m->kind, 0, 3)]);
    yyjson_mut_obj_add_str(d, o, "connection", r->conn_id);
    yyjson_mut_obj_add_str(d, o, "model", m->id);
    yyjson_mut_obj_add_str(d, o, "model_name", m->name);
    yyjson_mut_obj_add_str(d, o, "model_version", m->version);
    yyjson_mut_obj_add_str(d, o, "license", m->license);
    yyjson_mut_obj_add_str(d, o, "prompt", q->prompt);
    yyjson_mut_obj_add_uint(d, o, "seed", q->seed);
    yyjson_mut_obj_add_bool(d, o, "repeatable", (m->caps & IE_CAP_SEED) != 0);
    if (q->scale) yyjson_mut_obj_add_int(d, o, "scale", q->scale);
    yyjson_mut_obj_add_bool(d, o, "wrap", q->wrap);
    for (int i = 0; i < q->param_count; i++) yyjson_mut_obj_add_str(d, p, q->params[i].key, q->params[i].value);
    yyjson_mut_obj_add_val(d, o, "params", p);
    yyjson_mut_obj_add_str(d, o, "editor", "White Room " IE_VERSION);
    char *text = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    /* Too long only with an extreme prompt; half a recipe would be useless. */
    if (text && SDL_strlen(text) < sizeof r->recipe) SDL_strlcpy(r->recipe, text, sizeof r->recipe);
    free(text);
    yyjson_mut_doc_free(d);
}

static const char *num_text(char *buf, size_t cap, float v) {
    SDL_snprintf(buf, cap, "%.3f", (double)v);
    return buf;
}

static bool has_params(const Model *m) { return g.set.c[m->conn].kind == AI_BUILTIN; }
static bool is_sd(const Model *m) { return g.set.c[m->conn].kind == AI_FIRST_ADDED; }

static bool takes_negative(const Model *m, ie_task task) {
    return is_sd(m) || (task == IE_TASK_TEXT_TO_IMAGE && g.set.c[m->conn].kind == AI_LOCAL);
}
static void note(const char *text) { SDL_strlcpy(g.note, text, sizeof g.note); }

/* ---- whole materials ---- */

/* More than a picture: maps beside the colour, or a model and a shader. */
static bool is_material(const ie_doc *d) {
    for (int c = IE_CH_COLOUR + 1; c < IE_CH_COUNT; c++)
        if (ie_material_has_channel(d, (ie_channel)c)) return true;
    return ie_doc_attachment_count(d) > 0;
}

/* The channels that go through the model, one bit each. The rest hold numbers,
 * which a model made for photographs would invent detail in. */
static unsigned model_channels(const ie_doc *d) {
    unsigned set = 0;
    for (int c = 0; c < IE_CH_COUNT; c++)
        if ((g.model_maps || ie_channel_is_colour((ie_channel)c)) && ie_material_has_channel(d, (ie_channel)c))
            set |= 1u << c;
    return set;
}

static int next_channel(const Row *r) {
    int c = 0;
    while (c < IE_CH_COUNT && !(r->todo & (1u << c))) c++;
    return c;
}

/* Sends the next texture of a material to the model. */
static bool next_job(Row *r) {
    const ie_channel ch = (ie_channel)next_channel(r);
    const int w = r->in_w, h = r->in_h;
    const size_t n = (size_t)w * (size_t)h * 4;
    uint8_t *rgba = (uint8_t *)SDL_malloc(n);
    const bool ok = rgba && (ie_channel_is_colour(ch) ? ie_material_channel_rgba(r->source, ch, rgba)
                                                      : ie_material_flatten(r->source, ch, rgba));
    if (!ok) {
        SDL_free(rgba);
        return false;
    }
    if (r->hosted && !r->thumb) make_thumb(r, rgba, w, h);
    ai_job *job = ai_job_run(r->request, rgba, n, NULL, 0, g.wake);
    if (!job) return false; /* the row keeps the job it has */
    ai_job_free(r->job);
    r->job = job;
    r->accepted = false;
    r->charged = 0;
    return true;
}

/* Takes over the result of the texture that just finished. */
static bool keep_texture(Row *r) {
    const ai_output *out;
    const int c = next_channel(r);
    if (ai_job_outputs(r->job, &out) < 1 || out[0].image.w != r->in_w * r->scale ||
        out[0].image.h != r->in_h * r->scale)
        return false;
    const size_t n = (size_t)out[0].image.w * (size_t)out[0].image.h * 4;
    if (!(r->made[c] = (uint8_t *)SDL_malloc(n))) return false;
    SDL_memcpy(r->made[c], out[0].image.px, n);
    r->todo &= ~(1u << c);
    return true;
}

static void start(ie_doc *d, int model_at) {
    g.note[0] = 0;
    g.settle(g.settle_user);
    const ie_task task = AI_TASK[g.task].task;
    const Model *m = &g.model[model_at];
    if (g.rows == MAX_ROWS) {
        int i = 0;
        while (i < g.rows && (row_busy(&g.row[i]) || !g.row[i].applied)) i++;
        if (i == g.rows) {
            note("There are too many jobs. Wait for one to finish, or remove one from the list.");
            return;
        }
        row_remove(i);
    }
    const bool text = task == IE_TASK_TEXT_TO_IMAGE, extend = task == IE_TASK_OUTPAINT;
    const bool prompt_needed = text || task == IE_TASK_FILTER;
    if (prompt_needed && (m->caps & IE_CAP_PROMPT) && !g.prompt[0]) {
        note("Describe what you want first.");
        return;
    }
    if (task == IE_TASK_INPAINT && nothing_marked(d)) {
        note("Select the area to replace first, or paint over it with the AI mask tool (K).");
        return;
    }

    const int dw = ie_doc_width(d), dh = ie_doc_height(d);
    int w = dw, h = dh, px = 0, py = 0;
    bool grown = false;
    if (extend) {
        px = g.pad[0];
        py = g.pad[1];
        w += g.pad[0] + g.pad[2];
        h += g.pad[1] + g.pad[3];
        grown = w != dw || h != dh;
        if (!ie_doc_size_ok(w, h)) {
            note("The extended picture would be too large.");
            return;
        }
    }
    if (task == IE_TASK_UPSCALE && !ie_doc_size_ok((int64_t)w * g.scale, (int64_t)h * g.scale)) {
        note("The upscaled picture would be too large.");
        return;
    }

    const bool material = task == IE_TASK_UPSCALE && g.all_textures && is_material(d);
    const unsigned channels = material ? model_channels(d) : 0;
    if (material && !channels) {
        note("This material has no colour texture. Tick \"Use the model on the other maps too\".");
        return;
    }

    uint8_t *rgba = NULL, *mask = NULL;
    const size_t n = (size_t)w * (size_t)h, dn = (size_t)dw * (size_t)dh;
    if (!text && !material) {
        rgba = (uint8_t *)SDL_calloc(n, 4);
        uint8_t *flat = grown ? (uint8_t *)SDL_malloc(dn * 4) : rgba;
        bool ok = rgba && flat && ie_doc_flatten(d, flat);
        if (ok && grown)
            for (int y = 0; y < dh; y++)
                SDL_memcpy(rgba + ((size_t)(y + py) * (size_t)w + (size_t)px) * 4, flat + (size_t)y * (size_t)dw * 4,
                           (size_t)dw * 4);
        if (grown) SDL_free(flat);
        if (!ok) {
            SDL_free(rgba);
            note("There is not enough memory for this.");
            return;
        }
        bool any = false, gap = false;
        for (size_t i = 0; i < n && !(any && gap); i++) {
            if (rgba[i * 4 + 3]) any = true;
            if (rgba[i * 4 + 3] < 128) gap = true;
        }
        if (!any) {
            SDL_free(rgba);
            note("The visible picture is empty. Show a layer first.");
            return;
        }
        if (extend && !gap) {
            SDL_free(rgba);
            note("Nothing here is transparent. Add space around the picture below, or erase what should be filled.");
            return;
        }
    }
    if ((task == IE_TASK_INPAINT || task == IE_TASK_FILTER) && !nothing_marked(d) && !(mask = take_mask(d))) {
        SDL_free(rgba);
        note("There is not enough memory for this.");
        return;
    }

    if (g.new_seed || !g.seed[0]) SDL_ulltoa(random_seed(), g.seed, 10);
    char num[5][24];
    ie_param par[8];
    int pc = 0;
    if (has_params(m) && task == IE_TASK_PBR_MAPS) {
        par[pc++] = { "strength", num_text(num[0], 24, g.strength) };
        par[pc++] = { "roughness", num_text(num[1], 24, g.roughness) };
        par[pc++] = { "metallic", num_text(num[2], 24, g.metallic) };
        par[pc++] = { "invert_height", g.invert ? "1" : "0" };
        par[pc++] = { "directx", g.directx ? "1" : "0" };
    }
    if (has_params(m) && task == IE_TASK_SEAMLESS) par[pc++] = { "blend", num_text(num[0], 24, g.blend) };
    if (takes_negative(m, task) && (m->caps & IE_CAP_PROMPT)) {
        if (g.negative[0]) par[pc++] = { "negative_prompt", g.negative };
        if (task == IE_TASK_FILTER) par[pc++] = { "change", num_text(num[1], 24, g.change) };
    }
    ai_request q;
    SDL_zero(q);
    q.model = m->id;
    q.prompt = (m->caps & IE_CAP_PROMPT) ? g.prompt : "";
    q.task = task;
    q.w = w;
    q.h = h;
    q.scale = task == IE_TASK_UPSCALE ? g.scale : 0;
    q.seed = SDL_strtoull(g.seed, NULL, 10);
    q.wrap = joined(d)
                 ? !grown
                 : g.wrap && (task == IE_TASK_UPSCALE || task == IE_TASK_PBR_MAPS || (text && (m->caps & IE_CAP_WRAP)));
    q.local_only = ie_doc_local_only(d);
    q.params = par;
    q.param_count = pc;

    ai_connection *c = &g.set.c[m->conn];
    Row *r = &g.row[g.rows];
    SDL_zerop(r);
    r->task = g.task;
    r->model = *m;
    r->doc = g.doc_serial;
    r->shape = task == IE_TASK_UPSCALE || grown ? SHAPE_NEW_IMAGE : SHAPE_LAYERS;
    r->in_w = w;
    r->in_h = h;
    r->local_only = q.local_only;
    r->repeats = task == IE_TASK_UPSCALE && q.wrap;
    r->hosted = leaves(m);
    r->described = q.prompt[0] != 0;
    SDL_strlcpy(r->conn_id, c->id, sizeof r->conn_id);
    SDL_strlcpy(r->conn_name, AI_TEMPLATE[c->kind].name, sizeof r->conn_name);
    make_recipe(r, &q);
    if (grown && ie_image_alloc(&r->base, w, h)) SDL_memcpy(r->base.px, rgba, n * 4);
    if (rgba && r->hosted) make_thumb(r, rgba, w, h);
    char *json = ai_request_json(&g.set, c, &q);
    if (material) {
        r->scale = g.scale;
        r->todo = channels;
        for (int i = 0; i < IE_CH_COUNT; i++) r->textures += (channels >> i) & 1;
        r->source = ie_doc_snapshot(d);
        r->request = json;
        json = NULL;
        if (r->source && r->request) next_job(r);
    } else if (json)
        r->job = ai_job_run(json, rgba, n * 4, mask, n, g.wake);
    else {
        SDL_free(rgba);
        SDL_free(mask);
    }
    if (json) SDL_memset(json, 0, SDL_strlen(json));
    SDL_free(json);
    if (!r->job) {
        row_free(r);
        note("The model process could not be started.");
        return;
    }
    g.rows++;
    char ref[160];
    ref_of(m, ref, sizeof ref);
    ai_settings_prefer(&g.set, g.task, ref);
    changed();
}

/* ---- results ---- */

static const char *short_name(const Row *r) { return AI_TASK[r->task].name; }

/* Maps go into the texture channels of the material workspace, which want
 * green to point up. False when this result is not one of them. */
static bool map_name(const Row *r, const char *plain, char *out, size_t cap) {
    static const struct {
        const char *part;
        ie_channel ch;
    } MAP[] = { { "normal", IE_CH_NORMAL },  { "height", IE_CH_HEIGHT }, { "rough", IE_CH_ROUGHNESS },
                { "metal", IE_CH_METALLIC }, { "occlusion", IE_CH_AO },  { "emissi", IE_CH_EMISSIVE } };
    if (AI_TASK[r->task].task != IE_TASK_PBR_MAPS) return false;
    for (int i = 0; i < (int)SDL_arraysize(MAP); i++) {
        if (!SDL_strcasestr(plain, MAP[i].part) ||
            (MAP[i].ch == IE_CH_NORMAL && SDL_strstr(r->recipe, "\"directx\":\"1\"")))
            continue;
        ie_channel_layer_name(out, cap, MAP[i].ch, plain);
        return true;
    }
    return false;
}

static void put_in_doc(ie_doc *d, Row *r) {
    const ai_output *out;
    const int n = ai_job_outputs(r->job, &out);
    ie_generated gen[AI_MAX_OUTPUTS];
    char name[AI_MAX_OUTPUTS][IE_LAYER_NAME_MAX];
    const ie_task task = AI_TASK[r->task].task;
    SDL_zeroa(gen);
    int shown = 0;
    if (task == IE_TASK_PBR_MAPS)
        for (int i = 0; i < n; i++)
            if (SDL_strcasestr(out[i].name, "normal")) shown = i;
    for (int i = 0; i < n; i++) {
        SDL_snprintf(name[i], sizeof name[i], "%s", n > 1 ? out[i].name : short_name(r));
        gen[i].name = name[i];
        gen[i].recipe = r->recipe[0] ? r->recipe : NULL;
        gen[i].hidden = !map_name(r, out[i].name, name[i], sizeof name[i]) && n > 1 && i != shown;
        gen[i].x = out[i].x;
        gen[i].y = out[i].y;
        gen[i].w = out[i].image.w;
        gen[i].h = out[i].image.h;
        gen[i].rgba = out[i].image.px;
    }
    if (ie_doc_add_generated(d, gen, n, task == IE_TASK_BG_REMOVE, short_name(r))) {
        r->applied = true;
        /* It would cover the result. "Run again" brings it back. */
        if (task == IE_TASK_INPAINT || task == IE_TASK_FILTER) mask_drop();
        if (task == IE_TASK_SEAMLESS)
            say("Make seamless finished, as a new layer. The Image menu can turn this into a seamless canvas to see it repeat.");
        else
            say("%s finished. The result is a new layer%s.", short_name(r),
                n > 1 ? " for each map. Press F6 to see them on a model" : "");
    } else
        SDL_strlcpy(
            r->error,
            "The result could not be added: the layer limit was reached or memory ran out. It can be opened as a new image.",
            sizeof r->error);
}

bool ai_ui_doc_wanted(void) { return g.open_row >= 0; }

ie_doc *ai_ui_take_doc(void) {
    const int at = g.open_row;
    g.open_row = -1;
    if (at < 0 || at >= g.rows) return NULL;
    Row *r = &g.row[at];
    if (r->source) {
        ie_doc *big = ie_material_upscaled(r->source, r->scale, r->made);
        if (!big) SDL_strlcpy(r->error, "There is not enough memory to open the result.", sizeof r->error);
        r->applied = r->opened = big != NULL;
        return big;
    }
    const ai_output *out;
    const int n = ai_job_outputs(r->job, &out);
    int w = r->in_w, h = r->in_h;
    if (n && AI_TASK[r->task].task == IE_TASK_UPSCALE) {
        w = out[0].image.w;
        h = out[0].image.h;
    }
    ie_doc *d = n ? ie_doc_new(w, h) : NULL;
    bool ok = d && ie_doc_set_wrap(d, r->repeats);
    ie_layer_props p;
    SDL_zero(p);
    p.opacity = 1;
    p.visible = true;
    p.blend = IE_BLEND_NORMAL;
    if (ok && r->base.px) {
        SDL_strlcpy(p.name, "Original", sizeof p.name);
        ok = ie_doc_load_layer(d, &p, 0, 0, w, h, r->base.px);
    }
    for (int i = 0; ok && i < n; i++) {
        SDL_snprintf(p.name, sizeof p.name, "%s", n > 1 ? out[i].name : short_name(r));
        p.visible = map_name(r, out[i].name, p.name, sizeof p.name) || n == 1 ||
                    SDL_strcasestr(out[i].name, "normal") != NULL;
        ok = ie_doc_load_layer(d, &p, out[i].x, out[i].y, out[i].image.w, out[i].image.h, out[i].image.px) &&
             ie_doc_load_recipe(d, ie_doc_layer_count(d) - 1, r->recipe[0] ? r->recipe : NULL);
    }
    if (!ok) {
        ie_doc_free(d);
        SDL_strlcpy(r->error, "There is not enough memory to open the result.", sizeof r->error);
        return NULL;
    }
    ie_doc_set_srgb_blending(d, true);
    ie_doc_set_local_only(d, r->local_only);
    ie_doc_mark_unsaved(d);
    r->applied = r->opened = true;
    return d;
}

static void refund(Row *r) {
    ai_connection *c = conn_by_id(r->conn_id);
    if (c && r->charged > 0) {
        c->spent = SDL_max(0.0, ai_spent(c) - r->charged);
        r->charged = 0;
        changed();
    }
}

static void accept(Row *r) {
    const ai_plan *p = ai_job_plan(r->job);
    ai_connection *c = conn_by_id(r->conn_id);
    if (c && p->cost_known && p->cost > 0) {
        ai_spent(c);
        c->spent += p->cost;
        r->charged = p->cost;
        changed();
    }
    r->accepted = true;
    ai_job_accept(r->job);
}

/* Why a paid job may not run, or NULL. */
static const char *blocked(const Row *r) {
    const ai_plan *p = ai_job_plan(r->job);
    ai_connection *c = conn_by_id(r->conn_id);
    static char text[300];
    if (!c || !c->cap[0]) return NULL;
    const double cap = SDL_atof(c->cap), spent = ai_spent(c);
    if (!p->cost_known)
        return "This connection has a spending cap, but the price of a request is not known. Set a price in Models and keys.";
    int left = 0; /* a material asks once for all its textures */
    for (int i = 0; i < IE_CH_COUNT; i++) left += (r->todo >> i) & 1;
    if (p->cost <= 0 || spent + p->cost * SDL_max(1, left) <= cap + 1e-9) return NULL;
    SDL_snprintf(
        text, sizeof text,
        "This would pass your spending cap of %.2f a month. So far this month: %.2f. You can change the cap in Models and keys.",
        cap, spent);
    return text;
}

static bool trusted(const char *id) {
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++)
        if (id[0] && !SDL_strcmp(g.trusted[i], id)) return true;
    return false;
}

static void poll_rows(ie_doc *d, bool idle) {
    for (int i = 0; i < g.rows; i++) {
        Row *r = &g.row[i];
        if (r->settled) continue;
        ai_state s = ai_job_state(r->job);
        if (s == AI_ASKING && !r->accepted && (!r->hosted || ((r->confirmed || trusted(r->conn_id)) && !blocked(r))))
            accept(r);
        if (s == AI_DONE && r->source && r->todo) {
            const bool kept = keep_texture(r);
            if (kept && r->todo && !r->stopped && next_job(r)) continue;
            if (!kept || r->todo) {
                r->settled = r->applied = true;
                SDL_strlcpy(r->error, r->stopped ? "Cancelled." : "A texture could not be upscaled.", sizeof r->error);
                continue;
            }
        }
        if (s == AI_FAILED) {
            r->settled = true;
            SDL_strlcpy(r->error, r->stopped ? "Cancelled." : ai_job_text(r->job), sizeof r->error);
            if (!r->stopped) {
                refund(r);
                say("%s failed. See the AI tools window.", short_name(r));
            }
            r->applied = true;
        }
        if (s != AI_DONE) continue;
        if (r->shape == SHAPE_LAYERS && is_away(r->doc)) { /* wait until it shows again */
            if (!r->told) say("%s finished in another tab. Go there to get the result.", short_name(r));
            r->told = true;
            continue;
        }
        if (r->shape == SHAPE_NEW_IMAGE || r->doc != g.doc_serial) {
            r->settled = true;
            say("%s finished. Open the result from the AI tools window.", short_name(r));
            g.panel = true;
        } else if (idle && !ie_doc_in_stroke(d)) {
            g.settle(g.settle_user);
            r->settled = true;
            put_in_doc(d, r);
        }
    }
}

/* ---- running a layer's recipe again ---- */

static void mask_from_tile(ie_tile_key k, const ie_tile *t, void *) {
    const ie_format fmt = ie_tile_format(t);
    if (k.level != 0 || fmt == IE_FMT_A8) return;
    const uint8_t *px = (const uint8_t *)ie_tile_data(t);
    for (int y = 0; y < IE_TILE_SIZE; y++)
        for (int x = 0; x < IE_TILE_SIZE; x++) {
            const int64_t mx = (int64_t)k.tx * IE_TILE_SIZE + x, my = (int64_t)k.ty * IE_TILE_SIZE + y;
            if (mx < 0 || my < 0 || mx >= g.mask_w || my >= g.mask_h) continue;
            const int i = (y * IE_TILE_SIZE + x) * 4 + 3;
            if (fmt == IE_FMT_RGBA32F  ? ((const float *)(const void *)px)[i] >= 8 / 255.0f
                : fmt == IE_FMT_RGBA16 ? ((const uint16_t *)px)[i] >> 8 >= 8
                                       : px[i] >= 8)
                g.mask[(size_t)my * (size_t)g.mask_w + (size_t)mx] = 255;
        }
}

static void again(ie_doc *d) {
    const int at = ie_doc_active(d);
    const char *text = ie_doc_layer_recipe(d, at);
    yyjson_doc *doc = text ? yyjson_read(text, SDL_strlen(text), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(doc), *p = yyjson_obj_get(o, "params");
    char model[128], conn[24];
    int task = -1;
    for (int t = 0; t < AI_TASKS; t++)
        if (yyjson_equals_str(yyjson_obj_get(o, "task"), AI_TASK[t].key)) task = t;
    if (task < 0) {
        yyjson_doc_free(doc);
        say("This layer's recipe can't be read.");
        return;
    }
    g.task = task;
    copy_str(g.prompt, sizeof g.prompt, o, "prompt");
    copy_str(model, sizeof model, o, "model");
    copy_str(conn, sizeof conn, o, "connection");
    g.scale = SDL_clamp(yyjson_get_int(yyjson_obj_get(o, "scale")), 2, 8);
    g.wrap = yyjson_get_bool(yyjson_obj_get(o, "wrap"));
    SDL_ulltoa(yyjson_get_uint(yyjson_obj_get(o, "seed")), g.seed, 10);
    copy_str(g.negative, sizeof g.negative, p, "negative_prompt");
    static const struct {
        const char *key;
        float *v;
    } F[] = { { "strength", &g.strength },
              { "roughness", &g.roughness },
              { "metallic", &g.metallic },
              { "blend", &g.blend },
              { "change", &g.change } };
    for (int i = 0; i < (int)SDL_arraysize(F); i++) {
        const char *s = yyjson_get_str(yyjson_obj_get(p, F[i].key));
        if (s) *F[i].v = (float)SDL_atof(s);
    }
    g.invert = yyjson_equals_str(yyjson_obj_get(p, "invert_height"), "1");
    g.directx = yyjson_equals_str(yyjson_obj_get(p, "directx"), "1");
    SDL_zeroa(g.pad);
    char ref[160];
    SDL_snprintf(ref, sizeof ref, "%s/%s", conn, model);
    bool found = false;
    for (int i = 0; i < g.models; i++) {
        char have[160];
        ref_of(&g.model[i], have, sizeof have);
        found = found || !SDL_strcmp(have, ref);
    }
    if (found) ai_settings_prefer(&g.set, task, ref);
    yyjson_doc_free(doc);

    /* The old result would otherwise be part of the new input. Where it has
     * pixels is also where the mask was. */
    const ie_task kind = AI_TASK[task].task;
    ie_layer_props props = *ie_doc_layer(d, at);
    if (kind == IE_TASK_INPAINT || kind == IE_TASK_FILTER) {
        if (mask_ready(d)) {
            SDL_memset(g.mask, 0, (size_t)g.mask_w * (size_t)g.mask_h);
            ie_tile_store_foreach(ie_doc_layer_store(d, at), mask_from_tile, NULL);
            mask_bounds();
        }
    }
    if (props.visible) {
        props.visible = false;
        ie_doc_set_props(d, at, &props, "Hide layer");
    }
    g.panel = g.focus_panel = true;
    g.new_seed = true;
    note(
        found
            ? "Settings taken from the layer, which is now hidden. Press Run for another version."
            : "Settings taken from the layer, which is now hidden. Its model is not available, so another one is chosen.");
}

const char *ai_ui_recipe_text(const char *recipe) {
    static char text[1200];
    yyjson_doc *doc = yyjson_read(recipe, SDL_strlen(recipe), 0);
    yyjson_val *o = yyjson_doc_get_root(doc);
    char model[160], kind[32], prompt[400];
    copy_str(model, sizeof model, o, "model_name");
    copy_str(kind, sizeof kind, o, "kind");
    copy_str(prompt, sizeof prompt, o, "prompt");
    SDL_snprintf(text, sizeof text, "Made with %s (%s)%s%s%s", model, kind, prompt[0] ? "\n\"" : "", prompt,
                 prompt[0] ? "\"" : "");
    if (doc && !yyjson_get_bool(yyjson_obj_get(o, "repeatable")))
        SDL_strlcat(text, "\nRunning it again gives a different picture.", sizeof text);
    yyjson_doc_free(doc);
    return text;
}

/* ---- the panel ---- */

static void where(const Model *m, char *out, size_t cap) {
    if (!leaves(m))
        SDL_snprintf(out, cap, "%s", g.set.c[m->conn].kind == AI_BUILTIN ? "built in" : "on this computer");
    else
        SDL_snprintf(out, cap, "%s %s", m->kind == IE_KIND_HOSTED_CLOSED ? "paid service at" : "server at",
                     m->destination);
}

static void window_rect(int i, bool open) {
    if (!open) {
        SDL_zero(g.rect[i]);
        return;
    }
    const ImVec2 p = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
    g.rect[i] = SDL_FRect{ p.x, p.y, s.x, s.y };
}

bool ai_ui_covers(float x, float y) {
    for (int i = 0; i < 2; i++)
        if (x >= g.rect[i].x && y >= g.rect[i].y && x < g.rect[i].x + g.rect[i].w && y < g.rect[i].y + g.rect[i].h)
            return true;
    return false;
}

/* ---- getting models ---- */

static void look_in_folder(void) {
    g.downloads = ai_catalog(&g.set, g.dl, MAX_DOWNLOADS);
    g.runtime_there = ai_runtime_present(&g.set);
    g.runtime_slow = ai_runtime_slow(&g.set);
    g.runtime_offered = ai_runtime_offer(&g.set, &g.runtime);
}

/* The next file of the model at download_at that is not there yet: its own,
 * numbered -1 here, then its parts. NULL when the download cannot start. */
static ai_job *next_file(void) {
    const ai_download *m = &g.dl[g.download_at];
    for (; g.download_part < m->parts; g.download_part++) {
        const int at = g.download_part;
        const char *file = at < 0 ? m->file : m->part[at].file, *url = at < 0 ? m->url : m->part[at].url;
        const char *sha256 = at < 0 ? m->sha256 : m->part[at].sha256;
        const uint64_t bytes = at < 0 ? m->file_bytes : m->part[at].bytes;
        char path[1300];
        SDL_snprintf(path, sizeof path, "%s/%s", g.set.models_dir, file);
        if (m->parts && SDL_GetPathInfo(path, NULL)) {
            g.download_done += bytes;
            continue;
        }
        if (SDL_strncmp(url, "https://", 8) || SDL_strlen(sha256) != 64) return NULL;
        return ai_job_download(url, path, sha256, bytes, g.wake);
    }
    return NULL;
}

/* How far the whole download is, all files of the model together. */
static float download_progress(void) {
    const float now = ai_job_progress(g.download);
    if (g.download_at < 0 || !g.dl[g.download_at].parts) return now;
    const ai_download *m = &g.dl[g.download_at];
    const uint64_t size = g.download_part < 0 ? m->file_bytes : m->part[g.download_part].bytes;
    return (float)(((double)g.download_done + (double)now * (double)size) / (double)m->bytes);
}

static void next_download(void) {
    if (g.download || (!g.want_runtime && g.want_model < 0)) return;
    if (g.want_runtime) {
        const ai_runtime *r = &g.runtime;
        const char *name[AI_MAX_PARTS], *as[AI_MAX_PARTS];
        for (int i = 0; i < r->files; i++) {
            name[i] = r->name[i];
            as[i] = r->as[i];
        }
        g.want_runtime = false;
        g.download_at = RUNTIME;
        g.download = ai_job_install(r->url, g.set.models_dir, name, as, r->files, r->sha256, r->bytes, g.wake);
    } else {
        g.download_at = g.want_model;
        g.want_model = -1;
        g.download_part = -1;
        g.download_done = 0;
        g.download = next_file();
    }
    if (!g.download) {
        g.want_model = -1;
        SDL_strlcpy(g.download_error, "The download could not be started.", sizeof g.download_error);
    }
}

static void download_ended(void) {
    bool failed = ai_job_state(g.download) == AI_FAILED;
    if (failed)
        SDL_strlcpy(g.download_error, ai_job_text(g.download), sizeof g.download_error);
    else if (g.download_at >= 0 && g.download_part + 1 < g.dl[g.download_at].parts) { /* the next file */
        const ai_download *m = &g.dl[g.download_at];
        g.download_done += g.download_part < 0 ? m->file_bytes : m->part[g.download_part].bytes;
        g.download_part++;
        ai_job_free(g.download);
        g.download = next_file();
        if (g.download) return;
        if (g.download_part < m->parts) { /* stopped short, rather than all there */
            SDL_strlcpy(g.download_error, "The download could not be started.", sizeof g.download_error);
            failed = true;
        }
    }
    if (failed) {
        g.want_model = -1;
    } else if (g.download_at >= 0 && g.dl[g.download_at].task >= 0) { /* who gets a model wants to use it */
        char ref[160];
        SDL_snprintf(ref, sizeof ref, "%s/%s", g.set.c[AI_LOCAL].id, g.dl[g.download_at].id);
        ai_settings_prefer(&g.set, g.dl[g.download_at].task, ref);
        changed();
    }
    ai_job_free(g.download);
    g.download = NULL;
    look_in_folder();
    refresh();
    next_download();
}

static void licence_line(const char *what, const char *license, const char *url, uint64_t bytes, const char *from) {
    char host[200] = "";
    ie_url_host(from, host, sizeof host);
    ImGui::Text("%s: %.0f MB from %s, under the licence %s.", what, (double)bytes / 1e6, host, license);
    if (!SDL_strncmp(url, "https://", 8) && ImGui::SmallButton("Read the licence")) SDL_OpenURL(url);
}

/* A button that gets dl[at], or the RUNTIME, and shows how far that is. */
static void get_button(int at, const char *label) {
    const ai_download *m = at >= 0 ? &g.dl[at] : NULL;
    if (m && m->installed) {
        ImGui::TextDisabled("Installed");
        return;
    }
    ImGui::PushID(at);
    if (g.download && g.download_at == at) {
        char t[32];
        SDL_snprintf(t, sizeof t, "Stop (%.0f%%)", (double)(download_progress() * 100.0f));
        if (ImGui::Button(t)) ai_job_stop(g.download);
    } else if (m && g.want_model == at) {
        if (ImGui::Button("Waiting")) g.want_model = -1;
        ImGui::SetItemTooltip("Starts when ONNX Runtime is there. Click to cancel.");
    } else if (m && !m->url[0]) {
        if (ImGui::Button("Source...") && !SDL_strncmp(m->source, "https://", 8)) SDL_OpenURL(m->source);
        ImGui::SetItemTooltip("The author publishes this one in another format, see docs/AI_MODELS.md.");
    } else {
        ImGui::BeginDisabled(g.download != NULL);
        if (ImGui::Button(label)) {
            g.download_error[0] = 0;
            ImGui::OpenPopup("Licence");
        }
        ImGui::EndDisabled();
    }
    if (ImGui::BeginPopup("Licence")) {
        const bool runtime = !m || (!g.runtime_there && g.runtime_offered);
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        if (m) {
            ImGui::PushID("model");
            licence_line(m->name, m->license, m->license_url, m->bytes, m->url);
            ImGui::PopID();
            ImGui::Spacing();
        }
        if (runtime) {
            if (m)
                ImGui::TextUnformatted(
                    "It needs ONNX Runtime, Microsoft's library that runs models. This gets it too.");
            licence_line("ONNX Runtime", g.runtime.license, g.runtime.license_url, g.runtime.bytes, g.runtime.url);
            ImGui::Spacing();
        }
        ImGui::PopTextWrapPos();
        if (theme_primary("Agree and download", ImVec2(0, 0)) && !g.download) {
            g.want_runtime = runtime;
            g.want_model = m ? at : -1;
            next_download();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

/* Says what is missing to run models here, with a button that installs it. */
static void runtime_line(void) {
    const bool busy = g.download && g.download_at == RUNTIME;
    if (g.runtime_there && !g.runtime_slow && !busy) return;
    if (!g.runtime_there)
        warn("ONNX Runtime is missing. Models on this computer need this library to run.");
    else
        ImGui::TextWrapped(
            "Models run on the processor. There is a version of ONNX Runtime that uses the graphics card, which is usually much faster.");
    if (g.runtime_offered)
        get_button(RUNTIME, g.runtime_there ? "Get the faster version..." : "Install ONNX Runtime...");
    else
        ImGui::TextWrapped(
            "There is no download for this kind of computer. Put the library into the models folder yourself.");
}

/* ---- choosing a model ---- */

static void pick(int i, int *model_at) {
    char ref[160];
    ref_of(&g.model[i], ref, sizeof ref);
    ai_settings_prefer(&g.set, g.task, ref);
    changed();
    *model_at = i;
}

static const char *note_of(const Model *m) {
    if (g.set.c[m->conn].kind == AI_BUILTIN) return "Instant, but adds no detail.";
    for (int i = 0; g.set.c[m->conn].kind == AI_LOCAL && i < g.downloads; i++)
        if (!SDL_strcmp(g.dl[i].id, m->id)) return g.dl[i].note;
    return "";
}

static int comfyui_kind(void) {
    for (int t = AI_FIRST_ADDED; t < AI_TEMPLATES; t++)
        if (!SDL_strcmp(AI_TEMPLATE[t].key, "comfyui")) return t;
    return -1;
}

/* SeedVR2 is too large to run in the editor, so it takes another program. */
static void seedvr2_row(float indent) {
    const int kind = comfyui_kind();
    const ai_connection *c = NULL;
    for (int i = 0; i < g.set.count; i++)
        if (g.set.c[i].kind == kind) c = &g.set.c[i];
    for (int i = 0; c && i < g.models; i++)
        if (g.model[i].conn == (int)(c - g.set.c)) return; /* its models are in the list */
    ImGui::PushID("seedvr2");
    ImGui::AlignTextToFramePadding();
    ImGui::Indent(indent);
    const float button_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 7.0f;
    ImGui::TextUnformatted("SeedVR2");
    ImGui::SameLine(button_x);
    if (ImGui::Button("Set up...")) ImGui::OpenPopup("Set up");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const Listed *l = c ? listed_of(c->id) : NULL;
    ImGui::TextWrapped("%s", l && l->error[0]
                                 ? l->error
                                 : "Rebuilds the most detail. Needs a good graphics card and ComfyUI, a free program.");
    ImGui::PopStyleColor();
    ImGui::Unindent(indent);
    if (ImGui::BeginPopup("Set up")) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted("1. Install ComfyUI and start it.");
        ImGui::TextUnformatted(
            "2. In ComfyUI, open the Template Library, search for SeedVR2 and choose \"Image Upscale: SeedVR2 3B\". It offers to download the models, about 4 GB.");
        ImGui::TextUnformatted("3. Come back and press Connect. ComfyUI has to be running whenever you use SeedVR2.");
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Open the guide")) SDL_OpenURL("https://docs.comfy.org/tutorials/utility/seedvr2");
        ImGui::SameLine();
        if (theme_primary(c ? "Look again" : "Connect", ImVec2(0, 0))) {
            if (c || ai_settings_add(&g.set, kind)) {
                changed();
                refresh();
            } else
                note("There are too many connections. Remove one in Models and keys first.");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

/* Upscalers differ a lot in speed and result, so all of them are in view,
 * those that can still be downloaded too. */
static void upscaler_list(ie_doc *d, int *model_at) {
    const bool local = ie_doc_local_only(d);
    const float indent = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    char place[200];
    ImGui::SeparatorText("Choose your model");
    for (int i = 0; i < g.models; i++) {
        const Model *m = &g.model[i];
        if (!supports(m, g.task)) continue;
        const bool off = local && leaves(m);
        ImGui::PushID(i);
        ImGui::BeginDisabled(off);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyleColorVec4(ImGuiCol_CheckboxSelectedBg));
        if (ImGui::RadioButton(m->name, i == *model_at)) pick(i, model_at);
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::Indent(indent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const char *about = note_of(m);
        where(m, place, sizeof place);
        if (off)
            ImGui::TextWrapped("Not available: this document is local only.");
        else if (about[0])
            ImGui::TextWrapped("%s", about);
        else
            ImGui::TextWrapped("Runs %s%s.", leaves(m) ? "on the " : "", place);
        ImGui::PopStyleColor();
        ImGui::Unindent(indent);
        ImGui::PopID();
    }
    for (int i = 0; i < g.downloads; i++) {
        const ai_download *m = &g.dl[i];
        if (m->installed || m->task != g.task) continue;
        char label[48];
        SDL_snprintf(label, sizeof label, "Get %.0f MB", (double)m->bytes / 1e6);
        ImGui::Indent(indent);
        ImGui::AlignTextToFramePadding();
        const float button_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 7.0f;
        ImGui::TextUnformatted(m->name);
        ImGui::SameLine(button_x);
        get_button(i, label);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", m->note);
        ImGui::PopStyleColor();
        ImGui::Unindent(indent);
    }
    seedvr2_row(indent);
    if (g.download_error[0]) warn(g.download_error);
    if (*model_at >= 0 && g.set.c[g.model[*model_at].conn].kind == AI_LOCAL) runtime_line();
    if (ImGui::SmallButton("More models...")) g.models_window = true;
    ImGui::SeparatorText("Settings");
}

static void model_picker(ie_doc *d, int *model_at) {
    if (AI_TASK[g.task].task == IE_TASK_UPSCALE) {
        upscaler_list(d, model_at);
        return;
    }
    const bool local = ie_doc_local_only(d);
    char place[200];
    const Model *m = *model_at >= 0 ? &g.model[*model_at] : NULL;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##model", m ? m->name : "No model for this yet")) {
        for (int i = 0; i < g.models; i++) {
            const Model *o = &g.model[i];
            if (!supports(o, g.task)) continue;
            char row[420];
            where(o, place, sizeof place);
            SDL_snprintf(row, sizeof row, "%s   (%s)##%d", o->name, place, i);
            const bool off = local && leaves(o);
            if (ImGui::Selectable(row, i == *model_at, off ? ImGuiSelectableFlags_Disabled : 0)) pick(i, model_at);
            if (off && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Not available: this document is local only.");
        }
        ImGui::Separator();
        if (ImGui::Selectable("More models...")) g.models_window = true;
        ImGui::EndCombo();
    }
    if (*model_at < 0) {
        if (ImGui::Button("Add a model...")) g.models_window = true;
        return;
    }
    m = &g.model[*model_at];
    where(m, place, sizeof place);
    ImGui::TextDisabled("%s%s",
                        leaves(m)                             ? "Runs on the "
                        : g.set.c[m->conn].kind == AI_BUILTIN ? "Part of the editor"
                                                              : "Runs ",
                        g.set.c[m->conn].kind == AI_BUILTIN ? "" : place);
    if (m->license[0]) ImGui::TextDisabled("Licence: %s", m->license);
}

static void options(ie_doc *d, const Model *m) {
    const ie_task task = AI_TASK[g.task].task;
    const float em = ImGui::GetFontSize();
    if (m && (m->caps & IE_CAP_PROMPT) && task != IE_TASK_UPSCALE && task != IE_TASK_BG_REMOVE) {
        const bool needed = task == IE_TASK_TEXT_TO_IMAGE || task == IE_TASK_FILTER;
        ImGui::TextUnformatted(needed ? "Describe it" : "Describe it (optional)");
        ImGui::InputTextMultiline("##prompt", g.prompt, sizeof g.prompt, ImVec2(-1, em * 4.5f),
                                  ImGuiInputTextFlags_WordWrap);
        if (takes_negative(m, task)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##negative", "What to avoid (optional)", g.negative, sizeof g.negative);
            if (task == IE_TASK_FILTER)
                ImGui::SliderFloat("Change", &g.change, 0.05f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
    }
    ImGui::PushItemWidth(em * 9.0f);
    if (task == IE_TASK_INPAINT || task == IE_TASK_FILTER) {
        int x0, y0, x1, y1;
        if (!mask_empty()) {
            ImGui::Text("Mask: %d x %d", g.mask_x1 - g.mask_x0, g.mask_y1 - g.mask_y0);
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear mask")) mask_drop();
        } else if (ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1))
            ImGui::Text("Uses the selection: %d x %d", x1 - x0, y1 - y0);
        else
            ImGui::TextWrapped(task == IE_TASK_INPAINT
                                   ? "Nothing is marked yet. Select an area, or paint one with the AI mask tool (K)."
                                   : "Nothing is selected: the whole picture changes.");
    }
    if (task == IE_TASK_OUTPAINT) {
        ImGui::TextUnformatted("Space to add, in pixels");
        static const char *const SIDE[] = { "Left", "Top", "Right", "Bottom" };
        for (int i = 0; i < 4; i++) {
            if (i % 2) ImGui::SameLine(em * 10.0f);
            ImGui::SetNextItemWidth(em * 5.0f);
            if (ImGui::InputInt(SIDE[i], &g.pad[i], 0)) g.pad[i] = SDL_clamp(g.pad[i], 0, IE_DOC_MAX_SIDE);
        }
        ImGui::TextWrapped("%s", g.pad[0] + g.pad[1] + g.pad[2] + g.pad[3] > 0
                                     ? "The result opens as a new image."
                                     : "Without added space, transparent areas are filled.");
    }
    if (task == IE_TASK_UPSCALE) {
        static const int S[] = { 2, 3, 4, 8 };
        char label[48];
        SDL_snprintf(label, sizeof label, "%dx, to %d x %d", g.scale, ie_doc_width(d) * g.scale,
                     ie_doc_height(d) * g.scale);
        ImGui::SetNextItemWidth(em * 14.0f);
        if (ImGui::BeginCombo("Size", label)) {
            for (int i = 0; i < 4; i++) {
                SDL_snprintf(label, sizeof label, "%dx, to %d x %d", S[i], ie_doc_width(d) * S[i],
                             ie_doc_height(d) * S[i]);
                if (ImGui::Selectable(label, g.scale == S[i])) g.scale = S[i];
            }
            ImGui::EndCombo();
        }
        if (is_material(d)) {
            ImGui::Checkbox("All textures of the material", &g.all_textures);
            ImGui::SetItemTooltip(
                "The result opens as a new image with every texture at the new size, its model and its shader.\n"
                "Without this, only what the canvas shows is upscaled.");
            if (g.all_textures) {
                ImGui::Checkbox("Use the model on the other maps too", &g.model_maps);
                ImGui::SetItemTooltip(
                    "Normal, roughness, height and the like hold numbers, not pictures. Without this they are\n"
                    "resized smoothly and the model does the colour and emissive textures only.");
            }
        }
    }
    if (m && has_params(m) && task == IE_TASK_PBR_MAPS) {
        ImGui::SliderFloat("Bump strength", &g.strength, 0.1f, 10.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Roughness", &g.roughness, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Metallic", &g.metallic, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Dark is high", &g.invert);
        ImGui::Checkbox("DirectX normals (green down)", &g.directx);
    }
    if (m && has_params(m) && task == IE_TASK_SEAMLESS)
        ImGui::SliderFloat("Blend width", &g.blend, 0.02f, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (task == IE_TASK_UPSCALE || task == IE_TASK_PBR_MAPS ||
        (m && task == IE_TASK_TEXT_TO_IMAGE && (m->caps & IE_CAP_WRAP))) {
        bool on = joined(d) || g.wrap;
        ImGui::BeginDisabled(joined(d)); /* a seamless canvas always is one */
        if (ImGui::Checkbox("Repeating texture", &on)) g.wrap = on;
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Treats opposite edges as neighbours, so the result still repeats without a seam.");
    }
    if (m && (m->caps & IE_CAP_PROMPT)) {
        ImGui::BeginDisabled(g.new_seed);
        ImGui::InputText("Seed", g.seed, sizeof g.seed, ImGuiInputTextFlags_CharsDecimal);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("New each time", &g.new_seed);
        if (!(m->caps & IE_CAP_SEED))
            ImGui::TextWrapped("This model does not take a seed, so a repeated run gives a different picture.");
    }
    ImGui::PopItemWidth();
}

static int model_index(const Model *m) {
    for (int i = 0; i < g.models; i++)
        if (g.model[i].conn == m->conn && !SDL_strcmp(g.model[i].id, m->id)) return i;
    return -1;
}

static void row_list(ie_doc *d, bool idle) {
    if (!g.rows) return;
    ImGui::SeparatorText("Jobs");
    int remove = -1;
    for (int i = g.rows - 1; i >= 0; i--) {
        Row *r = &g.row[i];
        ImGui::PushID(i);
        ImGui::Text("%s", short_name(r));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", r->model.name);
        const ai_state s = ai_job_state(r->job);
        if (!r->settled) {
            const float w = ImGui::GetFontSize() * 5.0f;
            char text[64];
            if (s == AI_RUNNING && ai_job_progress(r->job) <= 0.0f)
                SDL_strlcpy(text, "Working", sizeof text);
            else if (s == AI_RUNNING)
                SDL_snprintf(text, sizeof text, "%.0f%%", (double)(ai_job_progress(r->job) * 100.0f));
            else
                SDL_strlcpy(text,
                            r->stopped       ? "Stopping"
                            : s == AI_ASKING ? "Waiting for you"
                            : s == AI_DONE   ? (is_away(r->doc) ? "Done, for another tab" : "Done, waits for your edit")
                                             : "Starting",
                            sizeof text);
            const float full = ImGui::GetContentRegionAvail().x - w - ImGui::GetStyle().ItemSpacing.x;
            /* Models that report no progress get a moving bar. */
            const float p = s == AI_RUNNING && ai_job_progress(r->job) <= 0.0f ? -1.0f * (float)ImGui::GetTime()
                                                                               : ai_job_progress(r->job);
            if (r->textures > 1 && s == AI_RUNNING) {
                int left = 0;
                for (int k = 0; k < IE_CH_COUNT; k++) left += (r->todo >> k) & 1;
                SDL_snprintf(text, sizeof text, "%s, %d of %d", ie_channel_label((ie_channel)next_channel(r)),
                             r->textures - left + 1, r->textures);
            }
            ImGui::ProgressBar(p, ImVec2(full, 0), text);
            ImGui::SameLine();
            ImGui::BeginDisabled(r->stopped || s == AI_DONE);
            if (ImGui::Button("Cancel", ImVec2(w, 0))) {
                r->stopped = true;
                ai_job_stop(r->job);
            }
            ImGui::EndDisabled();
        } else {
            const ai_output *out;
            const bool result = ai_job_outputs(r->job, &out) > 0 && s == AI_DONE;
            if (r->error[0])
                ImGui::TextWrapped("%s", r->error);
            else if (r->applied)
                ImGui::TextDisabled("%s", r->opened ? "Opened" : "Added as a layer");
            else if (r->shape == SHAPE_LAYERS)
                ImGui::TextWrapped("Finished after its image was closed.");
            else
                ImGui::Text("Ready: %d x %d", out[0].image.w > r->in_w ? out[0].image.w : r->in_w,
                            out[0].image.h > r->in_h ? out[0].image.h : r->in_h);
            ImGui::BeginDisabled(!idle);
            if (result && (!r->applied || r->shape == SHAPE_NEW_IMAGE)) {
                if (ImGui::Button("Open as new image")) g.open_row = i;
                ImGui::SameLine();
            }
            if (s == AI_FAILED && !r->stopped) {
                const int next = choose(r->task, ie_doc_local_only(d), model_index(&r->model));
                if (next >= 0) {
                    char label[240];
                    SDL_snprintf(label, sizeof label, "Try with %s", g.model[next].name);
                    if (ImGui::Button(label)) {
                        g.task = r->task;
                        start(d, next);
                    }
                }
            }
            ImGui::EndDisabled();
            if (r->applied && !r->error[0] && r->shape == SHAPE_LAYERS) ImGui::SameLine();
            if (ImGui::SmallButton("Dismiss")) remove = i;
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
    if (remove >= 0) row_remove(remove);
}

static void panel(ie_doc *d, bool idle) {
    const float em = ImGui::GetFontSize();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    if (g.focus_panel) {
        ImGui::SetNextWindowFocus();
        g.focus_panel = false;
    }
    /* As tall as its content, so that it hides little of the picture. */
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * 22.0f, 0), ImVec2(em * 22.0f, vp->WorkSize.y - em * 3.0f));
    ImGui::SetNextWindowSize(ImVec2(em * 22.0f, 0));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - em * 20.0f, vp->WorkPos.y + em),
                            ImGuiCond_FirstUseEver, ImVec2(1, 0));
    const bool open = ImGui::Begin("AI tools", &g.panel, ImGuiWindowFlags_NoCollapse);
    window_rect(0, g.panel);
    if (open) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##task", AI_TASK[g.task].name)) {
            for (int i = 0; i < AI_TASKS; i++)
                if (ImGui::Selectable(AI_TASK[i].name, i == g.task)) {
                    g.task = i;
                    g.note[0] = 0;
                }
            ImGui::EndCombo();
        }
        ImGui::TextWrapped("%s", AI_TASK[g.task].help);
        ImGui::Spacing();
        const bool endless = ie_doc_mode(d) == IE_CANVAS_INFINITE;
        if (endless) {
            warn("The AI tools need a canvas with a size. They do not work on an infinite canvas yet.");
            ImGui::BeginDisabled();
        }
        int at = choose(g.task, ie_doc_local_only(d), -1);
        model_picker(d, &at);
        ImGui::Spacing();
        options(d, at >= 0 ? &g.model[at] : NULL);
        ImGui::Spacing();
        ImGui::BeginDisabled(at < 0 || !idle || ie_doc_in_stroke(d));
        if (theme_primary(at >= 0 && leaves(&g.model[at]) ? "Run..." : "Run", ImVec2(em * 8.0f, 0))) start(d, at);
        ImGui::EndDisabled();
        if (endless) ImGui::EndDisabled();
        if (ie_doc_local_only(d)) {
            ImGui::SameLine();
            ImGui::TextDisabled("Local only");
        }
        if (g.note[0]) ImGui::TextWrapped("%s", g.note);
        row_list(d, idle);
    }
    ImGui::End();
}

/* ---- before anything is sent ---- */

static void ask(bool idle) {
    int at = -1;
    for (int i = 0; i < g.rows && at < 0; i++)
        if (!g.row[i].settled && !g.row[i].accepted && !g.row[i].stopped && ai_job_state(g.row[i].job) == AI_ASKING)
            at = i;
    static const char *const TITLE = "Send to a server?";
    if (at >= 0 && idle && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        ImGui::OpenPopup(TITLE);
        g.remember = false;
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(TITLE, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    if (at < 0) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    Row *r = &g.row[at];
    const ai_plan *p = ai_job_plan(r->job);
    ImGui::PushTextWrapPos(em * 30.0f);
    ImGui::Text("%s with %s", short_name(r), r->model.name);
    ImGui::Text("Goes to: %s (%s)", r->model.destination, r->conn_name);
    if (r->thumb) {
        ImGui::Text("Sent: the bright part, %d x %d pixels at %d, %d%s", p->w, p->h, p->x, p->y,
                    r->described ? ", and your description" : "");
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float k = SDL_min(em * 24.0f / r->thumb_w, em * 14.0f / r->thumb_h);
        const ImVec2 e(o.x + r->thumb_w * k, o.y + r->thumb_h * k);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        ImGui::Image((ImTextureID)(intptr_t)r->thumb, ImVec2(r->thumb_w * k, r->thumb_h * k));
        const float sx = r->thumb_w * k / (float)r->in_w, sy = r->thumb_h * k / (float)r->in_h;
        const ImVec2 a(o.x + (float)SDL_max(0, p->x) * sx, o.y + (float)SDL_max(0, p->y) * sy);
        const ImVec2 b(o.x + (float)SDL_min(r->in_w, p->x + p->w) * sx,
                       o.y + (float)SDL_min(r->in_h, p->y + p->h) * sy);
        const ImU32 dim = IM_COL32(0, 0, 0, 170);
        dl->AddRectFilled(o, ImVec2(e.x, a.y), dim);
        dl->AddRectFilled(ImVec2(o.x, b.y), e, dim);
        dl->AddRectFilled(ImVec2(o.x, a.y), ImVec2(a.x, b.y), dim);
        dl->AddRectFilled(ImVec2(b.x, a.y), ImVec2(e.x, b.y), dim);
        dl->AddRect(a, b, IM_COL32(255, 220, 90, 255), 0.0f, 2.0f);
    } else
        ImGui::TextUnformatted("Sent: only your description, no picture.");
    if (r->textures > 1) {
        char list[200] = "";
        for (int i = 0; i < IE_CH_COUNT; i++)
            if (r->todo & (1u << i)) {
                if (list[0]) SDL_strlcat(list, ", ", sizeof list);
                SDL_strlcat(list, ie_channel_label((ie_channel)i), sizeof list);
            }
        ImGui::Text("Sent one after another: %s. The cost below is for each.", list);
    }
    if (p->calls > 1) ImGui::Text("Requests: %d", p->calls);
    if (!p->cost_known)
        ImGui::TextUnformatted("Cost: not known. The service may charge for this.");
    else if (p->cost > 0)
        ImGui::Text("Estimated cost: %.3f %s", p->cost, p->currency);
    else
        ImGui::TextUnformatted("Cost: none expected");
    const ai_connection *c = conn_by_id(r->conn_id);
    if (c && c->spent > 0) ImGui::Text("Spent this month, by estimate: %.2f", c->spent);
    const char *why = blocked(r);
    if (why) warn(why);
    ImGui::Checkbox("Don't ask again for this connection until the editor closes", &g.remember);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::BeginDisabled(why != NULL);
    if (theme_primary("Send", ImVec2(em * 7.0f, 0))) {
        for (int i = 0; g.remember && i < AI_MAX_CONNECTIONS; i++)
            if (!g.trusted[i][0]) {
                SDL_strlcpy(g.trusted[i], r->conn_id, sizeof g.trusted[i]);
                break;
            }
        r->confirmed = true;
        accept(r);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(em * 7.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        r->stopped = true;
        ai_job_stop(r->job);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/* ---- Models and keys ---- */

static bool field(const char *label, char *buf, size_t cap, const char *hint) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
    ImGui::InputTextWithHint(label, hint, buf, cap);
    return ImGui::IsItemDeactivatedAfterEdit();
}

static void connection(int i, int *remove) {
    ai_connection *c = &g.set.c[i];
    const ai_template *t = &AI_TEMPLATE[c->kind];
    const Listed *l = listed_of(c->id);
    bool edited = false;
    ImGui::PushID(c->id);
    char title[400];
    const char *host = c->endpoint;
    int count = 0;
    for (int m = 0; m < g.models; m++) count += g.model[m].conn == i;
    SDL_snprintf(title, sizeof title, "%s%s%s  -  %s###c", t->name, t->endpoint ? ", " : "", t->endpoint ? host : "",
                 !c->enabled   ? "off"
                 : l->error[0] ? "not working"
                 : !l->done    ? "checking"
                 : !count      ? "no models"
                 : t->model    ? "set up"
                               : "ready");
    if (g.unfold == i) {
        ImGui::SetNextItemOpen(true);
        g.unfold = -1;
    }
    if (ImGui::CollapsingHeader(title, l->error[0] && c->enabled ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
        ImGui::Indent();
        ImGui::TextWrapped("%s", t->help);
        if (ImGui::Checkbox("On", &c->enabled)) edited = true;
        if (t->endpoint) {
            edited |= field("Address", c->endpoint, sizeof c->endpoint, t->endpoint);
            if (!SDL_strncasecmp(c->endpoint, "http://", 7) && !ie_url_is_local(c->endpoint))
                warn("This address is not encrypted: others on the way can see the picture and the key.");
        }
        if (t->model)
            edited |= field("Model", c->model, sizeof c->model, t->model[0] ? t->model : "the server's own choice");
        if (t->quality && ImGui::BeginCombo("Quality", c->quality)) {
            static const char *const Q[] = { "low", "medium", "high" };
            for (int k = 0; k < 3; k++)
                if (ImGui::Selectable(Q[k], !SDL_strcmp(Q[k], c->quality))) {
                    SDL_strlcpy(c->quality, Q[k], sizeof c->quality);
                    edited = true;
                }
            ImGui::EndCombo();
        }
        if (t->key_possible) {
            if (c->key_saved || c->key[0]) {
                ImGui::Text("API key: %s",
                            c->key_saved ? "stored in your system's credential store" : "kept until the editor closes");
                ImGui::SameLine();
                if (ImGui::SmallButton("Forget")) {
                    if (c->key_saved) secret_delete(c->id);
                    SDL_memset(c->key, 0, sizeof c->key);
                    c->key_saved = false;
                    edited = true;
                }
            } else {
                if (g.key_for != i) {
                    g.key_for = i;
                    SDL_memset(g.key_input, 0, sizeof g.key_input);
                }
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
                const bool enter = ImGui::InputTextWithHint(
                    "##key", t->key_needed ? "API key" : "API key, if the server wants one", g.key_input,
                    sizeof g.key_input, ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::SameLine();
                if ((ImGui::Button("Save key") || enter) && g.key_input[0]) {
                    SDL_strlcpy(c->key, g.key_input, sizeof c->key);
                    SDL_memset(g.key_input, 0, sizeof g.key_input);
                    c->key_saved = secret_save(c->id, c->key);
                    if (!c->key_saved)
                        say("Your system's credential store is not available, so the key is kept only until the editor closes.");
                    edited = true;
                }
            }
        }
        if (t->price) {
            edited |= field("Price per request", c->price, sizeof c->price,
                            t->key_needed ? "the built-in estimate" : "not known");
            edited |= field("Spending cap per month", c->cap, sizeof c->cap, "none");
            if (ai_spent(c) > 0) ImGui::Text("Spent this month, by estimate: %.2f", c->spent);
        }
        if (l->error[0]) warn(l->error);
        for (int m = 0; m < g.models; m++)
            if (g.model[m].conn == i)
                ImGui::BulletText("%s   (%s)", g.model[m].name,
                                  g.model[m].license[0] ? g.model[m].license : "licence not stated");
        if (i >= AI_FIRST_ADDED && ImGui::Button("Remove connection")) *remove = i;
        ImGui::Unindent();
    }
    ImGui::PopID();
    if (edited) {
        changed();
        refresh();
    }
}

static void open_models_folder(void) {
    char url[1200];
    SDL_snprintf(url, sizeof url, "file://%s%s", g.set.models_dir[0] == '/' ? "" : "/", g.set.models_dir);
    for (char *p = url; *p; p++)
        if (*p == '\\') *p = '/';
    SDL_OpenURL(url);
}

static void downloads(void) {
    ImGui::SeparatorText("Models for this computer");
    ImGui::TextWrapped("The editor comes without models. These are free to use under the licences shown.");
    runtime_line();
    if (ImGui::Button("Open models folder")) open_models_folder();
    ImGui::SameLine();
    if (ImGui::Button("Look again")) {
        look_in_folder();
        refresh();
    }
    if (g.download_error[0]) warn(g.download_error);
    if (ImGui::BeginTable("dl", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Licence");
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (int i = 0; i < g.downloads; i++) {
            const ai_download *m = &g.dl[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(m->name);
            if (m->task >= 0) ImGui::SetItemTooltip("For: %s", AI_TASK[m->task].name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(m->license);
            ImGui::TableNextColumn();
            ImGui::Text("%.0f MB", (double)m->bytes / 1e6);
            ImGui::TableNextColumn();
            get_button(i, "Get...");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

static void models_window(void) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 40.0f, em * 34.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const bool open = ImGui::Begin("Models and keys", &g.models_window, ImGuiWindowFlags_NoCollapse);
    window_rect(1, g.models_window);
    if (open) {
        int remove = -1;
        ImGui::SeparatorText("Connections");
        for (int i = 0; i < g.set.count; i++) connection(i, &remove);
        if (remove >= 0) {
            drop_models(g.set.c[remove].id);
            for (int m = 0; m < g.models; m++)
                if (g.model[m].conn > remove) g.model[m].conn--;
            ai_settings_remove(&g.set, remove);
            g.key_for = -1;
            changed();
            refresh();
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(g.set.count >= AI_MAX_CONNECTIONS);
        if (ImGui::Button("Add connection...")) ImGui::OpenPopup("add");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("add")) {
            for (int t = AI_FIRST_ADDED; t < AI_TEMPLATES; t++) {
                if (ImGui::Selectable(AI_TEMPLATE[t].name) && ai_settings_add(&g.set, t)) {
                    g.unfold = g.set.count - 1;
                    changed();
                    refresh();
                }
                ImGui::SetItemTooltip("%s", AI_TEMPLATE[t].help);
            }
            ImGui::EndPopup();
        }
        ImGui::Spacing();
        downloads();
    }
    ImGui::End();
}

/* ---- calls from main.cpp ---- */

void ai_ui_show_upscale(void) {
    for (int i = 0; i < AI_TASKS; i++)
        if (AI_TASK[i].task == IE_TASK_UPSCALE) g.task = i;
    g.all_textures = true;
    g.note[0] = 0;
    g.panel = g.focus_panel = true;
}

void ai_ui_init(SDL_Renderer *r) {
    SDL_zero(g);
    g.ren = r;
    g.wake = SDL_RegisterEvents(1);
    g.new_seed = true;
    g.scale = 2;
    g.all_textures = true;
    g.strength = 2.0f;
    g.roughness = 0.7f;
    g.blend = 0.2f;
    g.change = 0.45f;
    g.open_row = g.key_for = g.unfold = -1;
}

/* Settings are read when the AI tools are first used. */
static void wake_tools(void) {
    if (g.ready) return;
    g.ready = true;
    ai_settings_load(&g.set);
    g.want_model = -1;
    look_in_folder();
    refresh();
}

void ai_ui_shutdown(void) {
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++)
        if (g.lister[i].job) ai_job_stop(g.lister[i].job);
    for (int i = 0; i < g.rows; i++) ai_job_stop(g.row[i].job);
    for (int i = 0; i < AI_MAX_CONNECTIONS; i++) ai_job_free(g.lister[i].job);
    for (int i = 0; i < g.rows; i++) row_free(&g.row[i]);
    ai_job_free(g.download);
    mask_drop();
    if (g.overlay) SDL_DestroyTexture(g.overlay);
    for (int i = 0; i < g.set.count; i++) SDL_memset(g.set.c[i].key, 0, sizeof g.set.c[i].key);
    SDL_zero(g);
}

void ai_ui_textures_lost(SDL_Renderer *r) {
    g.ren = r;
    if (g.overlay) SDL_DestroyTexture(g.overlay);
    g.overlay = NULL;
    for (int i = 0; i < g.rows; i++) {
        if (g.row[i].thumb) SDL_DestroyTexture(g.row[i].thumb);
        g.row[i].thumb = NULL;
    }
}

void ai_ui_doc_replaced(void) {
    g.doc_serial = ++g.serials;
    g.note[0] = 0;
    mask_drop();
    if (g.ready) refresh();
}

static void not_away(const ai_ui_doc *k) {
    for (ai_ui_doc **at = &g.away; *at; at = &(*at)->next)
        if (*at == k) {
            *at = k->next;
            return;
        }
}

ai_ui_doc *ai_ui_doc_take(void) {
    ai_ui_doc *k = (ai_ui_doc *)SDL_malloc(sizeof *k);
    if (!k) return NULL;
    *k = ai_ui_doc{ g.doc_serial, g.mask, g.mask_w, g.mask_h, g.mask_x0, g.mask_y0, g.mask_x1, g.mask_y1, g.away };
    g.away = k;
    g.mask = NULL;
    return k;
}

void ai_ui_doc_back(ai_ui_doc *k) {
    ai_ui_doc_replaced();
    if (!k) return;
    not_away(k);
    g.doc_serial = k->serial;
    g.mask = k->mask;
    g.mask_w = k->w;
    g.mask_h = k->h;
    g.mask_x0 = k->x0;
    g.mask_y0 = k->y0;
    g.mask_x1 = k->x1;
    g.mask_y1 = k->y1;
    SDL_free(k);
}

void ai_ui_doc_free(ai_ui_doc *k) {
    if (!k) return;
    not_away(k);
    SDL_free(k->mask);
    SDL_free(k);
}

void ai_ui_menu(ie_doc *d) {
    if (!ImGui::BeginMenu("AI")) return;
    for (int i = 0; i < AI_TASKS; i++) {
        char label[64];
        SDL_snprintf(label, sizeof label, "%s...", AI_TASK[i].name);
        if (ImGui::MenuItem(label)) {
            g.panel = g.focus_panel = true;
            g.task = i;
            g.note[0] = 0;
        }
        ImGui::SetItemTooltip("%s", AI_TASK[i].help);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Run the active layer's recipe again...", NULL, false,
                        ie_doc_layer_recipe(d, ie_doc_active(d)) != NULL && !ie_doc_in_stroke(d))) {
        wake_tools();
        if (g.settle) g.settle(g.settle_user);
        again(d);
    }
    if (ImGui::MenuItem("Clear AI mask", NULL, false, !mask_empty())) mask_drop();
    ImGui::Separator();
    const bool local = ie_doc_local_only(d);
    if (ImGui::MenuItem("Local only: never send this image", NULL, local)) {
        ie_doc_set_local_only(d, !local);
        if (g.ready) refresh();
    }
    if (ImGui::MenuItem("Models and keys...")) g.models_window = true;
    ImGui::EndMenu();
}

void ai_ui_windows(ie_doc *d, bool idle, bool editing, void (*settle)(void *), void *user) {
    g.settle = settle;
    g.settle_user = user;
    if (g.panel || g.models_window) wake_tools();
    if (!g.ready) return;
    if (g.list_wanted) start_listing(ie_doc_local_only(d));
    poll_listing();
    if (g.download && (ai_job_state(g.download) == AI_DONE || ai_job_state(g.download) == AI_FAILED)) {
        download_ended();
    }
    poll_rows(d, idle && !editing);
    if (g.panel) panel(d, idle);
    if (!g.panel) SDL_zero(g.rect[0]);
    if (g.models_window) models_window();
    if (!g.models_window) SDL_zero(g.rect[1]);
    ask(idle);
}
