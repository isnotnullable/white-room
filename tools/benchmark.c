/* SPDX-License-Identifier: MIT */
/* Times the slow parts of the editor without its window: painting, filters,
 * files and memory at 8, 16 and 32 bits, and the upscale models.
 *
 *   ie_benchmark picture <8|16|32> [width height]
 *   ie_benchmark brush <8|16|32> [width height]      the painting part only
 *   ie_benchmark upscale <plugins folder> <models folder> <catalog> <auto|cpu> <side> <model id>
 *
 * Painting covers the brush and the composite of what is in view, not the
 * upload to the graphics card or the wait for the screen. */
#if !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#endif
#include "ie/ie_effects.h"
#include "ie/ie_io.h"
#include "ie/ie_platform.h"
#include "ie/ie_run.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
/* after windows.h */
#  include <psapi.h>
typedef HANDLE thread;
#else
#  include <pthread.h>
#  include <time.h>
#  include <unistd.h>
typedef pthread_t thread;
#endif

static double now_ms(void) {
#if defined(_WIN32)
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
#endif
}

static double memory_mb(void) { /* what the process has asked for and holds now */
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX m;
    memset(&m, 0, sizeof m);
    m.cb = sizeof m;
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m, sizeof m);
    return (double)m.PrivateUsage / 1e6;
#else
    long all = 0, resident = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return 0.0;
    if (fscanf(f, "%ld %ld", &all, &resident) != 2) resident = 0;
    fclose(f);
    return (double)resident * (double)sysconf(_SC_PAGESIZE) / 1e6;
#endif
}

/* As many as the editor takes, see effect_job.c. IE_BENCH_THREADS tries another
 * number. */
static int workers(void) {
    const char *asked = getenv("IE_BENCH_THREADS");
    const int t = asked ? atoi(asked) : 0;
    if (t > 0) return t > 64 ? 64 : t;
#if defined(_WIN32)
    const int n = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) - 1;
#else
    const int n = (int)sysconf(_SC_NPROCESSORS_ONLN) - 1;
#endif
    return n < 1 ? 1 : n > 16 ? 16 : n;
}

/* ---- filters on several threads ---- */
static struct {
    ie_fx *fx;
    int pieces;
#if defined(_WIN32)
    volatile LONG next, failed;
#else
    int next, failed;
#endif
} g_job;

#if defined(_WIN32)
static DWORD WINAPI work(void *user) {
    (void)user;
    for (int i; (i = (int)InterlockedIncrement(&g_job.next) - 1) < g_job.pieces;)
        if (!ie_fx_piece(g_job.fx, i)) InterlockedExchange(&g_job.failed, 1);
    return 0;
}
#else
static void *work(void *user) {
    (void)user;
    for (int i; (i = __atomic_fetch_add(&g_job.next, 1, __ATOMIC_SEQ_CST)) < g_job.pieces;)
        if (!ie_fx_piece(g_job.fx, i)) __atomic_store_n(&g_job.failed, 1, __ATOMIC_SEQ_CST);
    return NULL;
}
#endif

static bool run_filter(ie_doc *d, ie_effect_type type) {
    thread t[64];
    const int n = workers();
    int started = 0;
    const ie_effect e = ie_effect_default(type);
    memset(&g_job, 0, sizeof g_job);
    g_job.fx = ie_fx_begin(d);
    if (!g_job.fx) return false;
    if (!ie_fx_start(g_job.fx, &e, ie_doc_width(d) / 2.0, ie_doc_height(d) / 2.0)) {
        ie_fx_cancel(g_job.fx);
        return false;
    }
    g_job.pieces = ie_fx_pieces(g_job.fx);
    for (int i = 0; i < n; i++) {
#if defined(_WIN32)
        if ((t[started] = CreateThread(NULL, 0, work, NULL, 0, NULL)) != NULL) started++;
#else
        if (pthread_create(&t[started], NULL, work, NULL) == 0) started++;
#endif
    }
    if (!started) work(NULL);
    for (int i = 0; i < started; i++) {
#if defined(_WIN32)
        WaitForSingleObject(t[i], INFINITE);
        CloseHandle(t[i]);
#else
        pthread_join(t[i], NULL);
#endif
    }
    bool ok = !g_job.failed;
    for (int i = 0; ok && i < g_job.pieces; i++) ok = ie_fx_show(g_job.fx, i);
    if (ok) return ie_fx_apply(g_job.fx);
    ie_fx_cancel(g_job.fx);
    return false;
}

/* ---- pictures ---- */
static void colour_at(int x, int y, uint32_t *seed, float c[3]) { /* soft shapes, edges and some noise, like a photo */
    const float u = (float)x, v = (float)y;
    *seed = *seed * 1664525u + 1013904223u;
    const float noise = (float)(*seed >> 24) / 255.0f * 0.03f;
    const float a = 0.5f + 0.3f * sinf(u * 0.004f) * cosf(v * 0.005f), b = sinf(u * 0.05f + 3.0f * sinf(v * 0.01f));
    const float edge = ((x / 300 + y / 220) & 3) == 0 ? 0.12f : 0.0f;
    c[0] = a + 0.05f * b + edge + noise;
    c[1] = a * 0.8f + 0.08f * b + noise;
    c[2] = 0.9f - a * 0.7f + edge + noise;
}

static ie_doc *new_picture(int w, int h, ie_format fmt) {
    const size_t bpp = ie_format_bpp(fmt);
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * bpp);
    ie_doc *d = ie_doc_new(w, h);
    uint32_t seed = 7;
    if (!px || !d || !ie_doc_load_format(d, fmt)) {
        free(px);
        ie_doc_free(d);
        return NULL;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px + ((size_t)y * (size_t)w + (size_t)x) * bpp;
            float c[4];
            colour_at(x, y, &seed, c);
            c[3] = 1.0f;
            for (int i = 0; i < 4; i++) {
                const float v = c[i] < 0.0f ? 0.0f : c[i] > 1.0f ? 1.0f : c[i];
                if (fmt == IE_FMT_RGBA8)
                    p[i] = (uint8_t)(v * 255.0f + 0.5f);
                else if (fmt == IE_FMT_RGBA16) {
                    const uint16_t s = (uint16_t)(v * 65535.0f + 0.5f);
                    memcpy(p + i * 2, &s, 2);
                } else
                    memcpy(p + i * 4, &v, 4);
            }
        }
    const bool ok = ie_doc_add_image_layer_px(d, "Photo", 0, 0, w, h, fmt, px);
    free(px);
    if (ok) return d;
    ie_doc_free(d);
    return NULL;
}

/* The tiles a window of vw x vh pixels shows of the middle, at this level. */
static void show(ie_doc *d, int level, int vw, int vh) {
    int w = ie_doc_width(d) >> -level, h = ie_doc_height(d) >> -level;
    const int x0 = w > vw ? (w - vw) / 2 : 0, y0 = h > vh ? (h - vh) / 2 : 0;
    if (w > vw) w = vw;
    if (h > vh) h = vh;
    for (int ty = y0 / IE_TILE_SIZE; ty * IE_TILE_SIZE < y0 + h; ty++)
        for (int tx = x0 / IE_TILE_SIZE; tx * IE_TILE_SIZE < x0 + w; tx++) {
            int budget = 1 << 30;
            ie_doc_view_prepare(d, level, tx, ty, &budget);
        }
}

static int by_size(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

enum { MOVES = 300 };

static void paint(ie_doc *d, const char *bits, const char *view, int level, float size, float hardness) {
    double ms[MOVES], sum = 0.0;
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = size;
    b.hardness = hardness;
    b.opacity = 0.8f;
    b.rgb[0] = 200;
    const double cx = ie_doc_width(d) / 2.0, cy = ie_doc_height(d) / 2.0;
    show(d, level, 2560, 1440);
    if (!ie_doc_stroke_begin(d, &b, cx - 900, cy, 1.0f)) {
        printf("brush\t%s\t%s\t%.0f px\tFAILED\n", bits, view, (double)size);
        return;
    }
    for (int i = 0; i < MOVES; i++) { /* 6 pixels a step */
        const double t = now_ms();
        ie_doc_stroke_to(d, cx - 900 + i * 6.0, cy + 250.0 * sin(i * 0.05), 1.0f);
        show(d, level, 2560, 1440);
        ms[i] = now_ms() - t;
        sum += ms[i];
    }
    const double t = now_ms();
    ie_doc_stroke_end(d);
    show(d, level, 2560, 1440);
    const double end = now_ms() - t;
    ie_doc_undo(d);
    qsort(ms, MOVES, sizeof ms[0], by_size);
    printf("brush\t%s\t%s\t%.0f px\taverage %.2f ms\t95%% %.2f ms\tworst %.2f ms\tend of stroke %.2f ms\n", bits, view,
           (double)size, sum / MOVES, ms[MOVES * 95 / 100], ms[MOVES - 1], end);
    fflush(stdout);
}

static void files(ie_doc *d, const char *bits) {
    static const struct {
        ie_file_kind kind;
        const char *name;
    } KIND[] = { { IE_FILE_ORA, "ora" },   { IE_FILE_PSD, "psd" },   { IE_FILE_PNG, "png" }, { IE_FILE_JPEG, "jpg" },
                 { IE_FILE_TIFF, "tiff" }, { IE_FILE_WEBP, "webp" }, { IE_FILE_EXR, "exr" } };
    for (size_t k = 0; k < sizeof KIND / sizeof KIND[0]; k++) {
        ie_buf b;
        char err[400] = "";
        bool complete = false;
        memset(&b, 0, sizeof b);
        double t = now_ms();
        if (!ie_io_encode(d, KIND[k].kind, &b, &complete, err, sizeof err)) {
            printf("file\t%s\t%s\tnot saved: %s\n", bits, KIND[k].name, err);
            ie_buf_free(&b);
            continue;
        }
        const double save = now_ms() - t;
        t = now_ms();
        ie_doc *again = ie_io_decode(b.data, b.len, "Photo", NULL, err, sizeof err);
        const double open = now_ms() - t;
        printf("file\t%s\t%s\tsave %.0f ms\topen %.0f ms\t%.1f MB%s\n", bits, KIND[k].name, save, open,
               (double)b.len / 1e6, again ? "" : "\tNOT OPENED");
        fflush(stdout);
        ie_doc_free(again);
        ie_buf_free(&b);
    }
}

/* One depth per process, or the memory of the one before would be used again and not counted. */
static bool g_brush_only;

static int pictures(int w, int h, ie_format fmt, const char *bits) {
    printf("picture\t%s\t%d x %d\t%d filter threads\n", bits, w, h, workers());
    int level = 0; /* the whole picture in a window of 2560 x 1440 */
    while ((w >> -level) > 2560 || (h >> -level) > 1440) level--;
    const double before = memory_mb();
    ie_doc *d = new_picture(w, h, fmt);
    if (!d) goto failed;
    ie_doc_set_srgb_blending(d, fmt != IE_FMT_RGBA32F); /* as the editor does for new images */
    const double one = memory_mb();
    double t = now_ms();
    show(d, level, 2560, 1440);
    printf("first view\t%s\twhole picture\t%.0f ms\n", bits, now_ms() - t);
    const double seen = memory_mb();
    /* Four more layers with their own pixels. */
    for (int i = 0; i < 4; i++) {
        if (!ie_doc_duplicate_layer(d, i)) goto failed;
        ie_layer_props p = *ie_doc_layer(d, i + 1);
        p.opacity = 0.5f;
        p.blend = i & 1 ? IE_BLEND_MULTIPLY : IE_BLEND_NORMAL;
        if (!ie_doc_set_props(d, i + 1, &p, "Opacity") || !run_filter(d, IE_EFFECT_ADD_NOISE)) goto failed;
    }
    show(d, level, 2560, 1440);
    printf("memory\t%s\tone layer %.0f MB\tand shown %.0f MB\tfive layers and undo steps %.0f MB\n", bits, one - before,
           seen - before, memory_mb() - before);
    paint(d, bits, "at 100%, 5 layers", 0, 200, 0.5f);
    ie_doc_free(d);

    d = new_picture(w, h, fmt);
    if (!d) goto failed;
    ie_doc_set_srgb_blending(d, fmt != IE_FMT_RGBA32F);
    paint(d, bits, "at 100%", 0, 30, 0.8f);
    paint(d, bits, "at 100%", 0, 200, 0.5f);
    paint(d, bits, "at 100%", 0, 1000, 0.0f);
    paint(d, bits, "whole picture", level, 200, 0.5f);
    if (g_brush_only) {
        ie_doc_free(d);
        return 0;
    }
    for (int e = 0; e < IE_EFFECT_COUNT; e++) {
        double ms[3];
        bool ok = true;
        int n = 0;
        while (n < 3 && ok) { /* the slow ones vary little, so once is enough */
            t = now_ms();
            ok = run_filter(d, (ie_effect_type)e);
            ms[n++] = now_ms() - t;
            if (ok) ie_doc_undo(d);
            if (n == 1 && ms[0] > 1500.0) break;
        }
        qsort(ms, (size_t)n, sizeof ms[0], by_size);
        if (ok)
            printf("filter\t%s\t%s\t%.0f ms\n", bits, ie_effect_about((ie_effect_type)e)->name, ms[n / 2]);
        else
            printf("filter\t%s\t%s\tFAILED\n", bits, ie_effect_about((ie_effect_type)e)->name);
        fflush(stdout);
    }
    files(d, bits);
    ie_doc_free(d);
    return 0;
failed:
    printf("picture\t%s\tFAILED\n", bits);
    ie_doc_free(d);
    return 1;
}

/* ---- upscaling, with the plugin of the editor ---- */
static int upscale(char **a) {
    char err[400] = "", path[2048];
    const ie_param set[] = { { "models_dir", a[1] }, { "catalog", a[2] }, { "device", a[3] } };
    const int side = atoi(a[4]);
#if defined(_WIN32)
    snprintf(path, sizeof path, "%s/ie_onnx_local.dll", a[0]);
#else
    snprintf(path, sizeof path, "%s/ie_onnx_local.so", a[0]);
#endif
    ie_dynlib *lib = ie_dynlib_open(path);
    void *sym = lib ? ie_dynlib_symbol(lib, IE_PLUGIN_ENTRY_SYMBOL) : NULL;
    ie_plugin_entry_fn entry;
    memcpy(&entry, &sym, sizeof entry);
    ie_provider p;
    memset(&p, 0, sizeof p);
    if (side < 16 || !sym || !entry(1, &p) || !p.vtbl->configure(p.self, set, 3, err, sizeof err)) {
        printf("upscale\t%s\t%s\tFAILED: %s\n", a[5], a[3], err[0] ? err : "the plugin did not load");
        return 1;
    }
    ie_model_info m;
    bool found = false;
    memset(&m, 0, sizeof m);
    for (uint32_t i = 0; !found && i < p.vtbl->model_count(p.self); i++) {
        m.struct_size = sizeof m;
        found = p.vtbl->model_info(p.self, i, &m) && strcmp(m.id, a[5]) == 0;
    }
    double t = now_ms();
    void *session = found ? p.vtbl->session_open(p.self, a[5], err, sizeof err) : NULL;
    const double load = now_ms() - t;
    ie_run_request r;
    memset(&r, 0, sizeof r);
    r.task = IE_TASK_UPSCALE;
    r.scale = 4;
    if (!session || !ie_image_alloc(&r.input, side, side)) {
        printf("upscale\t%s\t%s\tFAILED: %s\n", a[5], a[3], err[0] ? err : "no such model");
        return 1;
    }
    uint32_t seed = 7;
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            uint8_t *px = r.input.px + ((size_t)y * (size_t)side + (size_t)x) * 4;
            float c[3];
            colour_at(x * 3, y * 3, &seed, c);
            for (int i = 0; i < 3; i++) px[i] = (uint8_t)(fminf(fmaxf(c[i], 0.0f), 1.0f) * 255.0f);
            px[3] = 255;
        }
    double ms[2];
    for (int i = 0; i < 2; i++) {
        ie_run_result res;
        memset(&res, 0, sizeof res);
        t = now_ms();
        if (!ie_run_job(&p, session, &m, &r, NULL, NULL, &res, err, sizeof err)) {
            printf("upscale\t%s\t%s\tFAILED: %s\n", a[5], a[3], err);
            return 1;
        }
        ms[i] = now_ms() - t;
        ie_run_result_free(&res);
    }
    printf("upscale\t%s\t%s\t%d to %d\tload %.0f ms\tfirst %.0f ms\tagain %.0f ms\n", a[5], a[3], side, side * 4, load,
           ms[0], ms[1]);
    ie_image_free(&r.input);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 8 && strcmp(argv[1], "upscale") == 0) return upscale(argv + 2);
    g_brush_only = argc > 1 && strcmp(argv[1], "brush") == 0;
    if ((argc == 3 || argc == 5) && (g_brush_only || strcmp(argv[1], "picture") == 0)) {
        const int w = argc == 5 ? atoi(argv[3]) : 6000, h = argc == 5 ? atoi(argv[4]) : 4000, bits = atoi(argv[2]);
        if (w >= 64 && h >= 64 && ie_doc_size_ok(w, h)) {
            if (bits == 8) return pictures(w, h, IE_FMT_RGBA8, "8-bit");
            if (bits == 16) return pictures(w, h, IE_FMT_RGBA16, "16-bit");
            if (bits == 32) return pictures(w, h, IE_FMT_RGBA32F, "32-bit");
        }
    }
    fprintf(stderr, "usage: ie_benchmark picture <8|16|32> [width height]\n"
                    "       ie_benchmark upscale <plugins> <models> <catalog> <auto|cpu> <side> <model>\n");
    return 2;
}
