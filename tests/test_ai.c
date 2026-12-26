/* SPDX-License-Identifier: MIT */
/* The job runner with made-up models, the bundled providers, and, when asked,
 * the hosted adapters (tests/fake_ai_server.py) and real local models. */
#include "ie/ie_run.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_http.h"
#include "ie/ie_platform.h"
#include "onnx_local/diffusion.h"

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

static uint8_t *at(const ie_image *im, int x, int y) { return im->px + ((size_t)y * (size_t)im->w + (size_t)x) * 4; }

static ie_image picture(int w, int h) { /* smooth and not symmetric */
    ie_image im;
    CHECK(ie_image_alloc(&im, w, h));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = at(&im, x, y);
            p[0] = (uint8_t)(40 + 170 * x / w);
            p[1] = (uint8_t)(30 + 190 * y / h);
            p[2] = (uint8_t)(128 + 60 * sin(x * 0.05) * cos(y * 0.04));
            p[3] = 255;
        }
    return im;
}

static uint8_t *box_mask(int w, int h, int x0, int y0, int x1, int y1) {
    uint8_t *m = calloc((size_t)w, (size_t)h);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) m[(size_t)y * (size_t)w + (size_t)x] = 255;
    return m;
}

static bool near_px(const uint8_t *a, int r, int g, int b, int tol) {
    return abs(a[0] - r) <= tol && abs(a[1] - g) <= tol && abs(a[2] - b) <= tol;
}
static bool inverted(const ie_image *src, const ie_run_output *o, int x, int y, int tol) { /* x, y in the source */
    const uint8_t *s = at(src, x, y);
    return near_px(at(&o->image, x - o->x, y - o->y), 255 - s[0], 255 - s[1], 255 - s[2], tol);
}

/* ---- image from text ---- */

static void test_diffusion(void) {
    static const char VOCAB[] = "{\"a</w>\":1,\"cat</w>\":2,\"!</w>\":3,\"'s</w>\":4,\"2</w>\":5,"
                                "\"\xc3\x83\xc2\xa9</w>\":6}";
    static const char MERGES[] = "#version: 0.2\nc a\nca t</w>\n' s</w>\n\xc3\x83 \xc2\xa9</w>\n";
    df_words *w = df_words_new(VOCAB, sizeof VOCAB - 1, MERGES, sizeof MERGES - 1);
    CHECK(w != NULL);
    int64_t t[DF_TOKENS];
    /* Capitals, signs next to words, endings, single digits and a letter of two bytes. */
    df_tokens(w, "  A CAT's! 22 \xc3\x89", 0, t);
    static const int64_t WANT[] = { DF_START, 1, 2, 4, 3, 5, 5, 6, DF_END, 0 };
    for (int i = 0; i < 10; i++) CHECK(t[i] == WANT[i]);
    CHECK(t[DF_TOKENS - 1] == 0);
    char many[1024] = "";
    for (int i = 0; i < 100; i++) strcat(many, "a ");
    df_tokens(w, many, DF_END, t); /* cut off, and still ended */
    CHECK(t[DF_TOKENS - 2] == 1 && t[DF_TOKENS - 1] == DF_END);
    df_words_free(w);

    int mw, mh;
    df_size(800, 800, &mw, &mh);
    CHECK(mw == 1024 && mh == 1024);
    df_size(1920, 1080, &mw, &mh);
    CHECK(mw == 1344 && mh == 768);
    df_size(600, 800, &mw, &mh);
    CHECK(mw == 896 && mh == 1152);

    float time[25], sigma[26]; /* against the diffusers library's Euler scheduler */
    df_schedule(25, time, sigma);
    CHECK(time[0] == 961.0f && time[1] == 921.0f && time[24] == 1.0f && sigma[25] == 0.0f);
    CHECK(fabsf(sigma[0] - 11.6760f) < 0.001f && fabsf(sigma[24] - 0.0413f) < 0.001f);

    float a[2001], b[2001];
    df_noise(7, a, 2001);
    df_noise(7, b, 2001);
    CHECK(memcmp(a, b, sizeof a) == 0);
    double sum = 0.0, squares = 0.0;
    for (int i = 0; i < 2001; i++) {
        sum += a[i];
        squares += (double)a[i] * a[i];
    }
    CHECK(fabs(sum / 2001) < 0.07 && fabs(squares / 2001 - 1.0) < 0.1);
}

/* ---- image helpers ---- */

static void test_images(void) {
    ie_image a = picture(100, 60), b, c;
    CHECK(ie_image_resize(&b, &a, 200, 120, false) && ie_image_resize(&c, &b, 100, 60, false));
    int worst = 0;
    for (int i = 0; i < 100 * 60 * 4; i++) {
        const int d = abs(a.px[i] - c.px[i]);
        if (d > worst) worst = d;
    }
    CHECK(worst <= 3);
    ie_image_free(&b);
    ie_image_free(&c);
    CHECK(ie_image_roll(&b, &a, 30, -20) && ie_image_roll(&c, &b, -30, 20));
    CHECK(memcmp(at(&b, 30, 40), at(&a, 0, 0), 4) == 0 && memcmp(a.px, c.px, 100 * 60 * 4) == 0);
    ie_image_free(&b);
    ie_image_free(&c);

    /* Colour under transparency must not bleed. */
    ie_image t;
    CHECK(ie_image_alloc(&t, 8, 8));
    for (int i = 0; i < 64; i++) {
        t.px[i * 4] = i % 8 < 4 ? 255 : 0;
        t.px[i * 4 + 1] = i % 8 < 4 ? 0 : 255;
        t.px[i * 4 + 3] = i % 8 < 4 ? 255 : 0;
    }
    CHECK(ie_image_resize(&b, &t, 32, 32, false));
    bool clean = true;
    for (int i = 0; i < 32 * 32; i++) clean = clean && (b.px[i * 4 + 3] == 0 || b.px[i * 4 + 1] <= 1);
    CHECK(clean);
    ie_image_free(&b);
    ie_image_free(&t);

    uint8_t *m = box_mask(100, 60, 30, 20, 70, 40);
    for (int i = 0; i < 6000; i++)
        if (m[i]) {
            a.px[i * 4] = 255;
            a.px[i * 4 + 1] = 0;
            a.px[i * 4 + 2] = 0;
        }
    ie_image want = picture(100, 60);
    CHECK(ie_image_fill_holes(&a, m));
    CHECK(near_px(at(&a, 50, 30), at(&want, 50, 30)[0], at(&want, 50, 30)[1], at(&want, 50, 30)[2], 40));
    CHECK(memcmp(at(&a, 10, 10), at(&want, 10, 10), 4) == 0);
    ie_image_free(&want);

    /* The soft edge stays inside, and thin strokes survive it. */
    uint8_t *soft = malloc(6000);
    for (int y = 50; y < 52; y++)
        for (int x = 5; x < 95; x++) m[y * 100 + x] = 255;
    CHECK(ie_mask_feather(soft, m, 100, 60, 8));
    bool inside = true;
    for (int i = 0; i < 6000; i++) inside = inside && soft[i] <= m[i];
    CHECK(inside && soft[30 * 100 + 50] == 255 && soft[20 * 100 + 50] > 0 && soft[20 * 100 + 50] < 100);
    CHECK(soft[50 * 100 + 50] == 255);
    free(m);
    /* Every part of a square's edge is soft, and all four sides are alike. */
    m = box_mask(100, 60, 30, 10, 70, 50);
    CHECK(ie_mask_feather(soft, m, 100, 60, 8) && soft[30 * 100 + 50] == 255);
    bool even = true;
    for (int i = 0; i < 40; i++) {
        const uint8_t top = soft[10 * 100 + 30 + i];
        even = even && top > 0 && top < 100 && top == soft[49 * 100 + 30 + i] && top == soft[(10 + i) * 100 + 30] &&
               top == soft[(10 + i) * 100 + 69];
    }
    CHECK(even);
    free(m);
    free(soft);
    ie_image_free(&a);
}

static void test_urls(void) {
    char h[64];
    CHECK(ie_url_host("https://User:pw@API.Example.com:8443/v1?q", h, sizeof h) && strcmp(h, "api.example.com") == 0);
    CHECK(ie_url_is_local("http://127.0.0.1:7860") && ie_url_is_local("http://localhost/x") &&
          ie_url_is_local("http://[::1]:80/"));
    CHECK(!ie_url_is_local("http://127.0.0.1.evil.example") && !ie_url_is_local("http://localhost.evil.example"));
    CHECK(!ie_url_is_local("http://localhost@evil.example/") && !ie_url_is_local("http://evil.example/?localhost"));
    CHECK(!ie_url_is_local("http://evil.example\\@localhost/"));
    int status;
    ie_buf b;
    char err[200] = "";
    memset(&b, 0, sizeof b);
    ie_http_request r;
    memset(&r, 0, sizeof r);
    r.method = "GET";
    r.url = "file:///etc/passwd";
    CHECK(!ie_http_send(&r, &status, &b, err, sizeof err) && b.len == 0 && err[0]);
}

/* ---- a made-up provider that inverts colours ---- */

static ie_model_info g_info;
static struct {
    int calls, max_side, fail_at;
    bool saw_mask;
} g_seen;
static ie_image g_out;
static ie_image_view g_view;

static bool f_model_info(void *s, uint32_t i, ie_model_info *m) {
    (void)s;
    if (i) return false;
    *m = g_info;
    return true;
}
static bool f_estimate(void *s, const ie_infer_request *q, ie_cost_estimate *c) {
    (void)s;
    (void)q;
    c->amount = 0.25;
    c->currency = "USD";
    return true;
}
static ie_job_id f_submit(void *s, const ie_infer_request *q) {
    (void)s;
    const ie_image in = { q->input.width, q->input.height, q->input.data };
    const int k = q->task == IE_TASK_UPSCALE ? g_info.native_scale : 1;
    g_seen.calls++;
    if (in.w > g_seen.max_side) g_seen.max_side = in.w;
    if (in.h > g_seen.max_side) g_seen.max_side = in.h;
    g_seen.saw_mask = q->mask.data != NULL;
    ie_image_free(&g_out);
    CHECK(ie_image_alloc(&g_out, in.w * k, in.h * k));
    for (int y = 0; y < g_out.h; y++)
        for (int x = 0; x < g_out.w; x++) {
            uint8_t *d = at(&g_out, x, y);
            const uint8_t *p = at(&in, x / k, y / k);
            for (int c = 0; c < 3; c++) d[c] = (uint8_t)(q->task == IE_TASK_UPSCALE ? p[c] : 255 - p[c]);
            d[3] = 255;
        }
    return (ie_job_id)g_seen.calls;
}
static bool f_poll(void *s, ie_job_id id, ie_job_status *st) {
    (void)s;
    st->state = (int)id == g_seen.fail_at ? IE_JOB_FAILED : IE_JOB_DONE;
    st->error = "made-up problem";
    g_view.width = g_out.w;
    g_view.height = g_out.h;
    g_view.stride = g_out.w * 4;
    g_view.format = IE_FMT_RGBA8;
    g_view.data = g_out.px;
    st->outputs = &g_view;
    st->output_count = 1;
    return true;
}
static void f_drop(void *s, ie_job_id id) {
    (void)s;
    (void)id;
}
static const ie_provider_vtbl FAKE = { sizeof FAKE, 1,          "fake",   NULL,   NULL,   f_model_info, NULL,
                                       NULL,        f_estimate, f_submit, f_poll, f_drop, f_drop,       NULL };
static const ie_provider FAKE_P = { &FAKE, NULL };

static void fake_model(uint32_t tasks, int max, int scale) {
    memset(&g_info, 0, sizeof g_info);
    memset(&g_seen, 0, sizeof g_seen);
    g_info.struct_size = sizeof g_info;
    g_info.id = "fake";
    g_info.kind = IE_KIND_LOCAL_OPEN;
    g_info.task_mask = tasks;
    g_info.max_input_size = max;
    g_info.native_scale = scale;
}

static bool stop_now(float f, void *u) {
    (void)f;
    (void)u;
    return false;
}

static void test_runner(void) {
    char err[256];
    ie_run_result res;
    ie_run_plan plan;
    ie_run_request r;
    ie_image im = picture(1500, 900);
    uint8_t *m = box_mask(1500, 900, 700, 400, 800, 500);

    fake_model(IE_TASK_INPAINT, 256, 0);
    memset(&r, 0, sizeof r);
    r.task = IE_TASK_INPAINT;
    r.input = im;
    CHECK(!ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) && strstr(err, "mask"));
    r.mask = m;
    CHECK(ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err));
    CHECK(plan.calls == 1 && plan.cost_known && plan.cost == 0.25 && plan.w == 512 && plan.h == 512 && plan.x <= 700 &&
          plan.x + plan.w >= 800);
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err));
    CHECK(res.count == 1 && g_seen.max_side == 256 && g_seen.saw_mask);
    const ie_run_output *o = &res.out[0];
    CHECK(o->x == 700 && o->y == 400 && o->image.w == 100 && o->image.h == 100);
    CHECK(inverted(&im, o, 750, 450, 3) && at(&o->image, 50, 50)[3] == 255 && at(&o->image, 0, 50)[3] < 100);
    ie_run_result_free(&res);
    /* Two separate spots: what lies between them must stay untouched. */
    for (int y = 40; y < 50; y++)
        for (int x = 20; x < 40; x++) m[y * 1500 + x] = 255;
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err));
    CHECK(res.out[0].x == 20 && at(&res.out[0].image, 300, 200)[3] == 0);
    ie_run_result_free(&res);
    g_seen.calls = 0;
    g_seen.fail_at = 1;
    CHECK(!ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) &&
          strcmp(err, "made-up problem") == 0);
    CHECK(!ie_run_job(&FAKE_P, NULL, &g_info, &r, stop_now, NULL, &res, err, sizeof err) &&
          strcmp(err, "Cancelled.") == 0);
    free(m);

    /* Outpaint through an inpainting model: transparent pixels are the mask. */
    r.mask = NULL;
    r.task = IE_TASK_OUTPAINT;
    fake_model(IE_TASK_INPAINT, 0, 0);
    CHECK(!ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err) && strstr(err, "transparent"));
    for (int y = 0; y < 900; y++)
        for (int x = 1400; x < 1500; x++) memset(at(&im, x, y), 0, 4);
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err));
    CHECK(res.out[0].x == 1400 && res.out[0].image.w == 100 && at(&res.out[0].image, 0, 10)[3] == 255);
    ie_run_result_free(&res);
    ie_image_free(&im);

    /* Tiled upscaling with a model that copies pixels must equal one big copy. */
    im = picture(300, 170);
    r.input = im;
    r.task = IE_TASK_UPSCALE;
    r.scale = 4;
    fake_model(IE_TASK_UPSCALE, 128, 4);
    CHECK(ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err) && plan.calls == 8 &&
          plan.out_w == 1200);
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) && g_seen.calls == 8 &&
          g_seen.max_side <= 128);
    bool same = res.out[0].image.w == 1200 && res.out[0].image.h == 680;
    for (int y = 0; same && y < 680; y++)
        for (int x = 0; same && x < 1200; x++) {
            const uint8_t *s = at(&im, x / 4, y / 4);
            same = near_px(at(&res.out[0].image, x, y), s[0], s[1], s[2], 1);
        }
    CHECK(same);
    ie_run_result_free(&res);
    r.scale = 2;
    r.wrap = true;
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) && res.out[0].image.w == 600);
    ie_run_result_free(&res);
    r.scale = 9;
    CHECK(!ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err));

    /* Repairing keeps the size and the transparency; the parts join up. */
    r.task = IE_TASK_RESTORE;
    r.wrap = false;
    r.scale = 0;
    at(&im, 5, 5)[3] = 40;
    fake_model(IE_TASK_RESTORE, 128, 0);
    CHECK(ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err) && plan.calls == 8 &&
          plan.out_w == 300 && plan.out_h == 170);
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) && g_seen.calls == 8 &&
          g_seen.max_side <= 128);
    same = res.out[0].image.w == 300 && res.out[0].image.h == 170 && at(&res.out[0].image, 5, 5)[3] == 40;
    for (int y = 6; same && y < 170; y++)
        for (int x = 0; same && x < 300; x++) { /* the fake model turns colours round */
            const uint8_t *s = at(&im, x, y);
            same = near_px(at(&res.out[0].image, x, y), 255 - s[0], 255 - s[1], 255 - s[2], 1);
        }
    CHECK(same);
    ie_run_result_free(&res);
    at(&im, 5, 5)[3] = 255;

    /* Seamless through inpainting: the borders get repainted, the rest stays. */
    r.scale = 0;
    r.wrap = false;
    r.task = IE_TASK_SEAMLESS;
    fake_model(IE_TASK_INPAINT, 0, 0);
    CHECK(ie_run_make_plan(&FAKE_P, NULL, &g_info, &r, &plan, err, sizeof err) && plan.calls == 3 && plan.cost == 0.75);
    CHECK(ie_run_job(&FAKE_P, NULL, &g_info, &r, NULL, NULL, &res, err, sizeof err) && g_seen.calls == 3);
    const ie_image *s = &res.out[0].image;
    CHECK(s->w == 300 && memcmp(at(s, 60, 50), at(&im, 60, 50), 4) == 0);
    int kept = 0; /* border pixels nobody repainted */
    for (int x = 0; x < 300; x++) kept += memcmp(at(s, x, 0), at(&im, x, 0), 4) == 0;
    for (int y = 0; y < 170; y++) kept += memcmp(at(s, 0, y), at(&im, 0, y), 4) == 0;
    CHECK(kept == 0);
    ie_run_result_free(&res);
    ie_image_free(&im);
    ie_image_free(&g_out);
}

/* ---- real plugins ---- */

typedef struct plug {
    ie_provider p;
    ie_model_info m;
    void *session;
} plug;

static const char *g_dir;

static bool plug_open(plug *l, const char *name, const ie_param *set, uint32_t n, const char *model, char *err,
                      size_t errlen) {
    char path[1024];
#if defined(_WIN32)
    const char *ext = "dll";
#elif defined(__APPLE__)
    const char *ext = "dylib";
#else
    const char *ext = "so";
#endif
    memset(l, 0, sizeof *l);
    snprintf(path, sizeof path, "%s/ie_%s.%s", g_dir, name, ext);
    ie_dynlib *lib = ie_dynlib_open(path);
    if (!lib) {
        snprintf(err, errlen, "%s", ie_dynlib_error());
        return false;
    }
    ie_plugin_entry_fn entry;
    void *sym = ie_dynlib_symbol(lib, IE_PLUGIN_ENTRY_SYMBOL);
    memcpy(&entry, &sym, sizeof entry);
    if (!sym || !entry(1, &l->p) || !l->p.vtbl->configure(l->p.self, set, n, err, errlen)) return false;
    for (uint32_t i = 0; i < l->p.vtbl->model_count(l->p.self); i++) {
        l->m.struct_size = sizeof l->m;
        if (l->p.vtbl->model_info(l->p.self, i, &l->m) && strcmp(l->m.id, model) == 0)
            return (l->session = l->p.vtbl->session_open(l->p.self, model, err, errlen)) != NULL;
    }
    snprintf(err, errlen, "no model %s", model);
    return false;
}

static bool job(const char *plugin, const ie_param *set, uint32_t n, const char *model, const ie_run_request *r,
                ie_run_result *res, char *err, size_t errlen) {
    plug l;
    err[0] = 0;
    memset(res, 0, sizeof *res);
    if (!plug_open(&l, plugin, set, n, model, err, errlen)) return false;
    const bool ok = ie_run_job(&l.p, l.session, &l.m, r, NULL, NULL, res, err, errlen);
    l.p.vtbl->session_close(l.session);
    return ok;
}
#define JOB_OK(...)                                                                                                    \
    do {                                                                                                               \
        if (!job(__VA_ARGS__, &res, err, sizeof err)) {                                                                \
            fprintf(stderr, "  %s\n", err);                                                                            \
            CHECK(!"job failed");                                                                                      \
        }                                                                                                              \
    } while (0)

static double seam(const ie_image *im) { /* mean step across the wrap */
    double s = 0;
    for (int y = 0; y < im->h; y++)
        for (int c = 0; c < 3; c++) s += abs(at(im, 0, y)[c] - at(im, im->w - 1, y)[c]);
    return s / im->h / 3;
}

static void test_builtin(void) {
    char err[256];
    ie_run_result res;
    ie_run_request r;
    ie_image im = picture(256, 200);
    memset(&r, 0, sizeof r);
    r.input = im;
    r.task = IE_TASK_PBR_MAPS;
    JOB_OK("builtin", NULL, 0, "classic-pbr", &r);
    CHECK(res.count == 5 && strcmp(res.out[1].name, "Normal map") == 0 && at(&res.out[1].image, 100, 100)[2] > 200);
    ie_run_result_free(&res);
    r.task = IE_TASK_SEAMLESS;
    JOB_OK("builtin", NULL, 0, "classic-seamless", &r);
    CHECK(res.count == 1 && seam(&im) > 40 && seam(&res.out[0].image) < 3);
    CHECK(memcmp(at(&res.out[0].image, 128, 100), at(&im, 128, 100), 3) == 0);
    ie_run_result_free(&res);
    r.task = IE_TASK_UPSCALE;
    r.scale = 3;
    JOB_OK("builtin", NULL, 0, "classic-upscale", &r);
    CHECK(
        res.count == 1 && res.out[0].image.w == 768 &&
        near_px(at(&res.out[0].image, 300, 300), at(&im, 100, 100)[0], at(&im, 100, 100)[1], at(&im, 100, 100)[2], 4));
    ie_run_result_free(&res);
    ie_image_free(&im);
}

static bool inverted_px(const uint8_t *in, const uint8_t *out) {
    return near_px(out, 255 - in[0], 255 - in[1], 255 - in[2], 5);
}

static void test_hosted(const char *port) {
    char err[400], url[9][96];
    static const char *const PATHS[] = { "openai", "compat", "google", "stability",  "sd",
                                         "own",    "refuse", "comfy",  "comfy-empty" };
    for (int i = 0; i < 9; i++) snprintf(url[i], sizeof url[i], "http://127.0.0.1:%s/%s", port, PATHS[i]);
    ie_run_result res;
    ie_run_request r;
    ie_image im = picture(640, 300);
    uint8_t *m = box_mask(640, 300, 200, 100, 260, 160);
    const ie_param extra = { "detail", "7" };
#define SET(i)                                                                                                         \
    (ie_param[]){ { "endpoint", url[i] }, { "api_key", "test-key-123" }, { "dialect", (i) == 0 ? "openai" : "" } }, 3
    const struct {
        int at;
        const char *plugin, *paint, *text, *up, *cut;
    } S[] = { { 0, "openai_images", "gpt-image-2.6-sunburst", "gpt-image-2.6-sunburst", NULL, NULL },
              { 1, "openai_images", "default", NULL, NULL, NULL },
              { 2, "google_images", "gemini-3.1-flash-image", "gemini-3.1-flash-image", NULL, NULL },
              { 3, "stability_images", "inpaint", "core", "upscale-fast", "remove-background" },
              { 4, "sdapi", "diffusion", "diffusion", "upscaler", NULL },
              { 5, "ie_http", "paint", NULL, NULL, NULL } };
    for (size_t i = 0; i < sizeof S / sizeof S[0]; i++) {
        fprintf(stderr, "%s at %s\n", S[i].plugin, PATHS[S[i].at]);
        memset(&r, 0, sizeof r);
        r.params = &extra;
        r.param_count = 1;
        r.seed = 5000000000u;
        r.task = IE_TASK_INPAINT;
        r.input = im;
        r.mask = m;
        r.prompt = "a \"red\" d\xC3\xB6r\nplease";
        JOB_OK(S[i].plugin, SET(S[i].at), S[i].paint, &r);
        CHECK(res.count == 1 && res.out[0].x == 200 && inverted(&im, &res.out[0], 230, 130, 6));
        ie_run_result_free(&res);
        if (S[i].text) {
            r.task = IE_TASK_TEXT_TO_IMAGE;
            r.mask = NULL;
            r.input.px = NULL;
            JOB_OK(S[i].plugin, SET(S[i].at), S[i].text, &r);
            CHECK(res.count == 1 && res.out[0].image.w == 640 && res.out[0].image.h == 300 &&
                  near_px(at(&res.out[0].image, 5, 5), 10, 200, 30, 1));
            ie_run_result_free(&res);
        }
        r.input = im;
        r.mask = NULL;
        if (S[i].up) {
            r.task = IE_TASK_UPSCALE;
            r.scale = 2;
            JOB_OK(S[i].plugin, SET(S[i].at), S[i].up, &r);
            CHECK(res.count == 1 && res.out[0].image.w == 1280);
            const uint8_t *s = at(&im, 300, 100);
            CHECK(near_px(at(&res.out[0].image, 600, 200), 255 - s[0], 255 - s[1], 255 - s[2], 5));
            ie_run_result_free(&res);
        }
        if (S[i].cut) {
            r.task = IE_TASK_BG_REMOVE;
            JOB_OK(S[i].plugin, SET(S[i].at), S[i].cut, &r);
            CHECK(res.count == 1 && memcmp(at(&res.out[0].image, 100, 100), at(&im, 100, 100), 4) == 0 &&
                  at(&res.out[0].image, 500, 100)[3] == 0);
            ie_run_result_free(&res);
        }
    }
    /* Shapes no service accepts as they are. */
    ie_image strip = picture(900, 90);
    uint8_t *sm = box_mask(900, 90, 400, 20, 440, 60);
    memset(&r, 0, sizeof r);
    r.task = IE_TASK_FILTER;
    r.input = strip;
    for (int i = 0; i < 3; i += 2) {
        JOB_OK(S[i].plugin, SET(S[i].at), S[i].paint, &r);
        CHECK(res.count == 1 && res.out[0].image.w == 900 && inverted(&strip, &res.out[0], 450, 45, 8) &&
              inverted(&strip, &res.out[0], 100, 20, 8));
        ie_run_result_free(&res);
    }
    r.task = IE_TASK_INPAINT;
    r.mask = sm;
    JOB_OK("stability_images", SET(3), "inpaint", &r);
    ie_run_result_free(&res);
    free(sm);
    ie_image_free(&strip);

    r.input = im;
    r.mask = NULL;
    r.task = IE_TASK_PBR_MAPS;
    JOB_OK("ie_http", SET(5), "maps", &r);
    CHECK(res.count == 2 && strcmp(res.out[0].name, "Normal map") == 0 &&
          strcmp(res.out[1].name, "Roughness map") == 0);
    ie_run_result_free(&res);

    /* ComfyUI: a workflow is sent, waited for and its picture fetched. */
    static const char SEED[] = "sub\\seedvr2_3b_int8_convrot.safetensors";
    r.task = IE_TASK_UPSCALE;
    r.scale = 3;
    r.seed = 5000000000u;
    JOB_OK("comfyui", SET(7), SEED, &r);
    CHECK(res.count == 1 && res.out[0].image.w == 1920 &&
          inverted_px(at(&im, 300, 100), at(&res.out[0].image, 901, 301)));
    ie_run_result_free(&res);
    r.scale = 8; /* this server says that it ran out of memory */
    CHECK(!job("comfyui", SET(7), SEED, &r, &res, err, sizeof err) && strstr(err, "Allocation on device"));
    CHECK(!job("comfyui", SET(8), SEED, &r, &res, err, sizeof err) && strstr(err, "Template Library"));

    r.task = IE_TASK_INPAINT;
    r.mask = m;
    CHECK(!job("openai_images", SET(6), "default", &r, &res, err, sizeof err) && strstr(err, "refused the API key") &&
          strstr(err, "Incorrect") && !strstr(err, "test-key"));
    CHECK(!job("google_images", (ie_param[]){ { "endpoint", url[2] } }, 1, "gemini-3.1-flash-image", &r, &res, err,
               sizeof err) &&
          strstr(err, "API key"));

    /* Where pixels go is stated correctly. */
    plug l;
    CHECK(plug_open(&l, "sdapi", SET(4), "diffusion", err, sizeof err) && l.m.kind == IE_KIND_LOCAL_OPEN &&
          !(l.m.caps & IE_CAP_DATA_LEAVES));
    CHECK(plug_open(&l, "sdapi", (ie_param[]){ { "endpoint", "https://gpu.example" } }, 1, "diffusion", err,
                    sizeof err) &&
          l.m.kind == IE_KIND_HOSTED_OPEN && (l.m.caps & IE_CAP_DATA_LEAVES) &&
          strcmp(l.m.destination, "gpu.example") == 0);
    CHECK(plug_open(&l, "openai_images", NULL, 0, "gpt-image-2.6-sunburst", err, sizeof err) &&
          l.m.kind == IE_KIND_HOSTED_CLOSED && (l.m.caps & IE_CAP_DATA_LEAVES));
    ie_run_plan plan;
    CHECK(ie_run_make_plan(&l.p, l.session, &l.m, &r, &plan, err, sizeof err) && plan.cost_known && plan.cost > 0.02 &&
          plan.cost < 0.2);
    free(m);
    ie_image_free(&im);
}

static void test_local(char **argv) {
    char err[400];
    const ie_param set[] = { { "runtime", argv[0] }, { "models_dir", argv[1] }, { "catalog", argv[2] } };
    ie_run_result res;
    ie_run_request r;
    memset(&r, 0, sizeof r);
    /* A bright disc on a dark ground. */
    ie_image im = picture(400, 300);
    for (int y = 0; y < 300; y++)
        for (int x = 0; x < 400; x++) {
            const bool in = hypot(x - 200, y - 150) < 80;
            uint8_t *p = at(&im, x, y);
            p[0] = in ? 230 : 40;
            p[1] = in ? 120 : 60;
            p[2] = in ? 40 : 70;
        }
    r.input = im;
    r.task = IE_TASK_UPSCALE;
    r.scale = 4;
    JOB_OK("onnx_local", set, 3, "realesr-general-x4v3", &r);
    CHECK(res.count == 1 && res.out[0].image.w == 1600 && near_px(at(&res.out[0].image, 800, 600), 230, 120, 40, 12) &&
          near_px(at(&res.out[0].image, 100, 100), 40, 60, 70, 12));
    ie_run_result_free(&res);
    /* The large ones are tested when they are there. A small picture keeps
     * that short, and its odd sides test the padding of models that need it. */
    static const char *const LARGE[] = { "realesrgan-x4plus", "real-hat-gan-x4", "real-hat-gan-x4-sharper" };
    ie_image small;
    CHECK(ie_image_window(&small, &im, 90, 60, 75, 45, false));
    r.input = small;
    for (int i = 0; i < 3; i++) {
        plug have;
        if (!plug_open(&have, "onnx_local", set, 3, LARGE[i], err, sizeof err)) {
            fprintf(stderr, "%s skipped: %s\n", LARGE[i], err);
            continue;
        }
        JOB_OK("onnx_local", set, 3, LARGE[i], &r);
        const ie_image *big = &res.out[0].image;
        CHECK(res.count == 1 && big->w == 300 && big->h == 180);
        CHECK(near_px(at(big, 290, 170), 230, 120, 40, 14) && near_px(at(big, 8, 8), 40, 60, 70, 14));
        ie_run_result_free(&res);
    }
    ie_image_free(&small);
    /* Click to select: a click, then a box, each must give the disc. */
    plug sel;
    if (plug_open(&sel, "onnx_local", set, 3, "sam2.1-hiera-small", err, sizeof err)) {
        const ie_param click[] = { { "points", "0.5,0.5,1;" } }, box[] = { { "box", "0.28,0.22,0.72,0.78" } };
        r.input = im;
        r.task = IE_TASK_SELECT;
        for (int i = 0; i < 2; i++) {
            r.params = i ? box : click;
            r.param_count = 1;
            JOB_OK("onnx_local", set, 3, "sam2.1-hiera-small", &r);
            CHECK(res.count == 1 && res.out[0].image.w == 400 && res.out[0].image.h == 300);
            CHECK(at(&res.out[0].image, 200, 150)[0] == 255 && at(&res.out[0].image, 250, 150)[0] == 255 &&
                  at(&res.out[0].image, 20, 20)[0] == 0 && at(&res.out[0].image, 300, 150)[0] == 0);
            ie_run_result_free(&res);
        }
        r.params = NULL;
        r.param_count = 0;
    } else
        fprintf(stderr, "Click to select skipped: %s\n", err);
    r.input = im;
    r.task = IE_TASK_BG_REMOVE;
    JOB_OK("onnx_local", set, 3, "u2netp", &r);
    CHECK(res.count == 1 && at(&res.out[0].image, 200, 150)[3] > 200 && at(&res.out[0].image, 10, 10)[3] < 30);
    ie_run_result_free(&res);
    r.task = IE_TASK_DEPTH;
    JOB_OK("onnx_local", set, 3, "midas-v2.1-small", &r);
    CHECK(res.count == 1 && at(&res.out[0].image, 200, 150)[0] > at(&res.out[0].image, 20, 20)[0]);
    ie_run_result_free(&res);
    /* The repair models are large too. Each has to bring a grainy picture
     * closer to what it was, or at least leave a clean one as it is. */
    static const char *const REPAIR[] = { "scunet-real-psnr", "fbcnn-color", "nafnet-gopro-width64" };
    ie_image grain;
    CHECK(ie_image_copy(&grain, &im));
    for (size_t i = 0, seed = 1; i < 400 * 300; i++)
        for (int c = 0; c < 3; c++) {
            seed = seed * 1103515245 + 12345;
            const int v = grain.px[i * 4 + c] + (int)((seed >> 16) % 41) - 20;
            grain.px[i * 4 + c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    for (int i = 0; i < 3; i++) {
        plug have;
        if (!plug_open(&have, "onnx_local", set, 3, REPAIR[i], err, sizeof err)) {
            fprintf(stderr, "%s skipped: %s\n", REPAIR[i], err);
            continue;
        }
        r.input = i == 0 ? grain : im;
        r.task = IE_TASK_RESTORE;
        r.scale = 0;
        JOB_OK("onnx_local", set, 3, REPAIR[i], &r);
        CHECK(res.count == 1 && res.out[0].image.w == 400 && res.out[0].image.h == 300);
        if (res.count == 1) {
            CHECK(near_px(at(&res.out[0].image, 200, 150), 230, 120, 40, 10));
            CHECK(near_px(at(&res.out[0].image, 20, 20), 40, 60, 70, 10));
        }
        ie_run_result_free(&res);
    }
    ie_image_free(&grain);
    r.input = im;
    /* Colouring, when it is there: the lightness must stay what it was. */
    static const char *const COLOUR[] = { "ddcolor-tiny", "ddcolor-large" };
    for (int i = 0; i < 2; i++) {
        plug have;
        if (!plug_open(&have, "onnx_local", set, 3, COLOUR[i], err, sizeof err)) {
            fprintf(stderr, "%s skipped: %s\n", COLOUR[i], err);
            continue;
        }
        ie_image grey = picture(160, 100);
        for (int y = 0; y < 100; y++)
            for (int x = 0; x < 160; x++) memset(at(&grey, x, y), 40 + x, 3);
        at(&grey, 3, 3)[3] = 0;
        r.input = grey;
        r.task = IE_TASK_COLOURISE;
        r.scale = 0;
        JOB_OK("onnx_local", set, 3, COLOUR[i], &r);
        CHECK(res.count == 1 && res.out[0].image.w == 160 && res.out[0].image.h == 100);
        if (res.count == 1) {
            CHECK(at(&res.out[0].image, 3, 3)[3] == 0);
            for (int x = 10; x < 160; x += 35) {
                const uint8_t *p = at(&res.out[0].image, x, 50);
                /* The luminance of the pixel, back as a grey value. A colour
                 * that had to be cut off to fit the screen is left out. */
                if (p[0] % 255 == 0 || p[1] % 255 == 0 || p[2] % 255 == 0) continue;
                double l = 0;
                static const double PART[3] = { 0.2126, 0.7152, 0.0722 };
                for (int c = 0; c < 3; c++) l += PART[c] * pow((p[c] / 255.0 + 0.055) / 1.055, 2.4);
                CHECK(fabs((1.055 * pow(l, 1 / 2.4) - 0.055) * 255.0 - (40 + x)) < 8.0);
            }
        }
        ie_run_result_free(&res);
        ie_image_free(&grey);
        r.input = im;
    }
    /* The texture maps, when they are there: parts must join without a trace. */
    plug maps;
    if (plug_open(&maps, "onnx_local", set, 3, "pbrify", err, sizeof err)) {
        ie_image wide = picture(700, 120);
        r.input = wide;
        r.task = IE_TASK_PBR_MAPS;
        r.wrap = true;
        JOB_OK("onnx_local", set, 3, "pbrify", &r);
        CHECK(res.count == 3 && res.out[0].image.w == 700 && res.out[0].image.h == 120);
        ie_image moved;
        CHECK(res.count == 3 && ie_image_roll(&moved, &wide, 350, 0));
        ie_run_result first = res;
        r.input = moved;
        JOB_OK("onnx_local", set, 3, "pbrify", &r);
        bool alike = res.count == 3;
        for (int i = 0; alike && i < 3; i++)
            for (int y = 0; y < 120; y++)
                for (int x = 0; x < 700; x++) {
                    const uint8_t *p = at(&first.out[i].image, x, y);
                    alike = alike && near_px(at(&res.out[i].image, (x + 350) % 700, y), p[0], p[1], p[2], 1);
                }
        CHECK(alike);
        ie_run_result_free(&first);
        ie_run_result_free(&res);
        ie_image_free(&moved);
        ie_image_free(&wide);
        r.input = im;
        r.wrap = false;
    } else
        fprintf(stderr, "PBRify skipped: %s\n", err);
    /* The inpainting model is large, so it is tested only when it is there. */
    plug l;
    if (plug_open(&l, "onnx_local", set, 3, "lama-2025jan", err, sizeof err)) {
        uint8_t *m = box_mask(400, 300, 20, 20, 60, 60);
        r.task = IE_TASK_INPAINT;
        r.mask = m;
        for (int y = 20; y < 60; y++)
            for (int x = 20; x < 60; x++) at(&im, x, y)[0] = 255;
        JOB_OK("onnx_local", set, 3, "lama-2025jan", &r);
        /* The result is a patch with its own place in the picture. */
        const ie_run_output *o = &res.out[0];
        CHECK(res.count == 1 && o->x <= 20 && o->y <= 20 && o->x + o->image.w >= 60 && o->y + o->image.h >= 60);
        if (res.count == 1 && o->x <= 20 && o->y <= 20 && o->x + o->image.w >= 60 && o->y + o->image.h >= 60)
            for (int y = 20; y < 60; y += 13)
                for (int x = 20; x < 60; x += 13)
                    CHECK(near_px(at(&o->image, x - o->x, y - o->y), 40, 60, 70, 12) &&
                          at(&o->image, x - o->x, y - o->y)[3] >= (x > 30 && x < 50 && y > 30 && y < 50 ? 255 : 20));
        ie_run_result_free(&res);
        free(m);
    } else
        fprintf(stderr, "LaMa skipped: %s\n", err);
    ie_image_free(&im);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--ai-host") == 0) return ie_host_main();
    if (argc < 2) {
        fprintf(stderr, "usage: ie_ai_tests <plugins folder> [--hosted port | --local runtime models catalog]\n");
        return 2;
    }
    g_dir = argv[1];
    if (argc > 3 && strcmp(argv[2], "--hosted") == 0)
        test_hosted(argv[3]);
    else if (argc > 5 && strcmp(argv[2], "--local") == 0)
        test_local(argv + 3);
    else {
        test_diffusion();
        test_images();
        test_urls();
        test_runner();
        test_builtin();
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
