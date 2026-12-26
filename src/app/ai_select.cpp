/* SPDX-License-Identifier: MIT */
/* Sources: promptable segmentation as published in "Segment Anything"
 * (Kirillov et al., 2023) and "SAM 2" (Ravi et al., 2024). */
#include "ai_select.h"

#include <SDL3/SDL.h>

#include "ai_jobs.h"
#include "ai_settings.h"
#include "ai_ui.h"
#include "ie/ie_doc.h"
#include "imgui.h"
#include "theme.h"

#define MODEL_ID   "sam2.1-hiera-small"
#define MAX_POINTS 32

static struct {
    ai_job *job;
    Uint32 wake;
    /* The picture the loaded model has seen. */
    const ie_doc *doc;
    ie_doc_state state;
    int w, h;
    /* The object in hand. */
    double pt[MAX_POINTS][2];
    bool in[MAX_POINTS];
    int points;
    double box[4];
    bool has_box, object;
    ie_sel_op op;
    uint8_t *base;    /* the selection before this object, or NULL */
    uint32_t version; /* of the selection as this tool left it */
    bool wanted;      /* the object changed: ask again */
    bool asked;       /* an answer is awaited */
    char status[400];
    bool has_status;
    /* Whether the model is here, looked up now and then. */
    Uint64 looked;
    bool ready;
    uint64_t bytes;
} s;

static void say(const char *text) {
    SDL_strlcpy(s.status, text, sizeof s.status);
    s.has_status = true;
}

static void look(void) {
    const Uint64 now = SDL_GetTicks();
    if (s.ready || (s.looked && now - s.looked < 1000)) return;
    s.looked = now ? now : 1;
    static ai_download list[64];
    const ai_settings *set = ai_ui_settings();
    const int n = ai_catalog(set, list, 64);
    for (int i = 0; i < n; i++)
        if (!SDL_strcmp(list[i].id, MODEL_ID)) {
            s.bytes = list[i].total;
            s.ready = list[i].installed && ai_runtime_present(set);
        }
}

static void forget_object(void) {
    SDL_free(s.base);
    s.base = NULL;
    s.points = 0;
    s.has_box = s.object = s.wanted = false;
}

static void unload(void) {
    ai_job_free(s.job);
    s.job = NULL;
    s.asked = false;
}

void ai_select_drop(void) {
    unload();
    forget_object();
    s.doc = NULL;
}

static bool in_hand(const ie_doc *d) {
    return s.object && s.doc == d && s.w == ie_doc_width(d) && s.h == ie_doc_height(d) &&
           s.version == ie_doc_selection_version(d);
}

static bool begin_object(ie_doc *d, ie_sel_op op) {
    look();
    if (!s.ready) {
        say("Click to select needs its model first. Get it in the tool's options.");
        return false;
    }
    if (s.doc != d || s.w != ie_doc_width(d) || s.h != ie_doc_height(d)) {
        unload();
        s.doc = d;
        s.w = ie_doc_width(d);
        s.h = ie_doc_height(d);
    }
    forget_object();
    s.op = op;
    if (op != IE_SEL_REPLACE && ie_doc_has_selection(d)) {
        s.base = (uint8_t *)SDL_malloc((size_t)s.w * (size_t)s.h);
        if (!s.base || !ie_doc_selection_flat(d, s.base)) {
            say("The selection failed: out of memory.");
            return false;
        }
    }
    s.version = ie_doc_selection_version(d);
    s.object = true;
    return true;
}

static void add_point(double x, double y, bool in) {
    if (s.points == MAX_POINTS) return;
    s.pt[s.points][0] = x;
    s.pt[s.points][1] = y;
    s.in[s.points++] = in;
    s.wanted = true;
}

void ai_select_click(ie_doc *d, double x, double y, bool more, bool less, ie_sel_op op) {
    if ((more || less) && in_hand(d)) {
        add_point(x, y, !less);
        return;
    }
    if (more) op = IE_SEL_ADD;
    if (less) op = IE_SEL_SUBTRACT;
    if (begin_object(d, op)) add_point(x, y, true);
}

void ai_select_box(ie_doc *d, const double box[4], ie_sel_op op) {
    if (!begin_object(d, op)) return;
    SDL_memcpy(s.box, box, sizeof s.box);
    s.has_box = s.wanted = true;
}

int ai_select_points(const ie_doc *d, double (*xy)[2], bool *in, int max) {
    if (!in_hand(d)) return 0;
    const int n = s.points < max ? s.points : max;
    for (int i = 0; i < n; i++) {
        xy[i][0] = s.pt[i][0];
        xy[i][1] = s.pt[i][1];
        in[i] = s.in[i];
    }
    return n;
}

static char *request(void) {
    ai_settings *set = ai_ui_settings();
    ai_connection *local = NULL;
    for (int i = 0; i < set->count; i++)
        if (set->c[i].kind == AI_LOCAL) local = &set->c[i];
    if (!local) return NULL;
    char points[MAX_POINTS * 24 + 1] = "", box[96] = "";
    size_t at = 0;
    for (int i = 0; i < s.points; i++)
        at += (size_t)SDL_snprintf(points + at, sizeof points - at, "%.6f,%.6f,%d;", s.pt[i][0] / s.w, s.pt[i][1] / s.h,
                                   s.in[i] ? 1 : 0);
    if (s.has_box)
        SDL_snprintf(box, sizeof box, "%.6f,%.6f,%.6f,%.6f", s.box[0] / s.w, s.box[1] / s.h, s.box[2] / s.w,
                     s.box[3] / s.h);
    const ie_param par[2] = { { "points", points }, { "box", box } };
    ai_request r;
    SDL_zero(r);
    r.model = MODEL_ID;
    r.task = IE_TASK_SELECT;
    r.w = s.w;
    r.h = s.h;
    r.keep = true;
    r.params = par;
    r.param_count = 2;
    return ai_request_json(set, local, &r);
}

static void ask(ie_doc *d) {
    s.wanted = false;
    if (!s.wake) s.wake = SDL_RegisterEvents(1);
    /* A changed picture has to be read again. */
    if (s.job && (!ie_doc_state_is(d, &s.state) || ai_job_state(s.job) != AI_DONE)) unload();
    char *json = request();
    if (!json) {
        say("The selection failed: out of memory.");
        return;
    }
    if (s.job)
        s.asked = ai_job_again(s.job, json);
    else {
        const size_t bytes = (size_t)s.w * (size_t)s.h * 4;
        uint8_t *rgba = (uint8_t *)SDL_malloc(bytes);
        if (rgba && ie_doc_flatten(d, rgba)) {
            s.state = ie_doc_state_now(d);
            s.job = ai_job_keep(json, rgba, bytes, s.wake); /* takes the pixels */
        } else
            SDL_free(rgba);
        s.asked = s.job != NULL;
    }
    SDL_free(json);
    if (!s.asked) say("The model could not be started.");
}

/* The object, put together with what was selected before it. */
static void apply(ie_doc *d, const ie_image *got) {
    if (got->w != s.w || got->h != s.h) return;
    const size_t n = (size_t)s.w * (size_t)s.h;
    uint8_t *cov = (uint8_t *)SDL_malloc(n);
    if (!cov) {
        say("The selection failed: out of memory.");
        return;
    }
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        const int b = got->px[i * 4];
        any = any || b != 0;
        int v = b;
        if (s.op == IE_SEL_ADD)
            v = s.base ? SDL_max((int)s.base[i], b) : b;
        else if (s.op == IE_SEL_SUBTRACT) /* without a selection, everything is selected */
            v = ((s.base ? s.base[i] : 255) * (255 - b) + 127) / 255;
        else if (s.op == IE_SEL_INTERSECT && s.base)
            v = SDL_min((int)s.base[i], b);
        cov[i] = (uint8_t)v;
    }
    if (!any)
        say("No object was found there.");
    else if (!ie_doc_select_mask(d, cov, IE_SEL_REPLACE))
        say("The selection failed: out of memory.");
    s.version = ie_doc_selection_version(d);
    SDL_free(cov);
}

const char *ai_select_update(ie_doc *d, bool idle) {
    if (s.job && s.doc != d) ai_select_drop();
    if (s.asked) {
        const ai_state st = ai_job_state(s.job);
        if (st == AI_FAILED) {
            say(ai_job_text(s.job));
            unload();
            forget_object();
        } else if (st == AI_DONE && idle) {
            s.asked = false;
            const ai_output *out = NULL;
            /* A picture or selection changed meanwhile: the answer is stale. */
            if (ai_job_outputs(s.job, &out) > 0 && ie_doc_state_is(d, &s.state) && in_hand(d)) apply(d, &out[0].image);
#if defined(IE_MOBILE)
            unload(); /* phones run one model job at a time */
#endif
        }
    }
    if (s.wanted && !s.asked && idle) ask(d);
    if (!s.has_status) return NULL;
    s.has_status = false;
    return s.status;
}

void ai_select_options(void) {
    look();
    if (!s.ready) {
        ImGui::TextWrapped("This needs a model that runs on this computer. Nothing is sent anywhere.");
        if (s.bytes) ImGui::Text("%.0f MB to download.", (double)s.bytes / 1e6);
        if (ImGui::Button("Get the model...")) ai_ui_show_models();
        return;
    }
    ImGui::TextWrapped("Click an object, or drag a box around it. Shift+click adds a part, " KEY_CTRL
                       "+click leaves a part out.");
    if (s.asked) ImGui::TextDisabled("Finding the object...");
}
