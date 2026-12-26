/* SPDX-License-Identifier: MIT */
/* Sources: half-offset seamless texture method and overlapped tiling, both
 * standard texture-synthesis practice. */
#include "ie/ie_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ie/ie_doc.h" /* size limits */
#include "ie/ie_platform.h"

typedef struct runner {
    const ie_provider *p;
    void *session;
    const ie_model_info *m;
    const ie_run_request *r;
    ie_run_progress_fn progress;
    void *user;
    int call, calls;
    char *err;
    size_t errlen;
} runner;

typedef struct outputs {
    ie_image im[IE_RUN_MAX_OUTPUTS];
    uint32_t channel[IE_RUN_MAX_OUTPUTS];
    int count;
} outputs;

typedef struct window {
    int x, y, w, h, sw, sh;
} window; /* place in the image, size sent */

static int mini(int a, int b) { return a < b ? a : b; }
static int maxi(int a, int b) { return a > b ? a : b; }

static bool fail(runner *k, const char *text) {
    snprintf(k->err, k->errlen, "%s", text);
    return false;
}
static bool no_memory(runner *k) { return fail(k, "Out of memory."); }

static void outputs_free(outputs *o) {
    for (int i = 0; i < o->count; i++) ie_image_free(&o->im[i]);
    o->count = 0;
}

bool ie_run_supports(const ie_model_info *m, ie_task task) {
    if (m->task_mask & (uint32_t)task) return true;
    return (task == IE_TASK_SEAMLESS || task == IE_TASK_OUTPAINT) && (m->task_mask & IE_TASK_INPAINT);
}

/* ---- one request to the provider ---- */

static bool tell(runner *k, float part) {
    const float v = ((float)k->call + part) / (float)(k->calls > 0 ? k->calls : 1);
    return !k->progress || k->progress(v > 1.0f ? 1.0f : v, k->user);
}

static bool take_view(ie_image *dst, const ie_image_view *v) {
    if (!v->data || (v->format != IE_FMT_RGBA8 && v->format != IE_FMT_A8)) return false;
    const int bpp = v->format == IE_FMT_A8 ? 1 : 4;
    if (v->width < 1 || v->height < 1 || v->stride / bpp < v->width || !ie_image_alloc(dst, v->width, v->height))
        return false;
    for (int y = 0; y < v->height; y++) {
        const uint8_t *s = (const uint8_t *)v->data + (size_t)y * (size_t)v->stride;
        uint8_t *d = dst->px + (size_t)y * (size_t)v->width * 4;
        if (bpp == 4) {
            memcpy(d, s, (size_t)v->width * 4);
            continue;
        }
        for (int x = 0; x < v->width; x++) {
            d[x * 4] = d[x * 4 + 1] = d[x * 4 + 2] = s[x];
            d[x * 4 + 3] = 255;
        }
    }
    return true;
}

static void make_request(const runner *k, ie_task task, const ie_image *in, const uint8_t *mask, bool wrap, int scale,
                         ie_infer_request *q) {
    memset(q, 0, sizeof *q);
    q->struct_size = sizeof *q;
    q->task = task;
    q->input.width = in->w;
    q->input.height = in->h;
    q->input.stride = in->w * 4;
    q->input.format = IE_FMT_RGBA8;
    q->input.data = in->px;
    if (mask) {
        q->mask.width = in->w;
        q->mask.height = in->h;
        q->mask.stride = in->w;
        q->mask.format = IE_FMT_A8;
        q->mask.data = (void *)(uintptr_t)mask;
    }
    q->prompt = k->r->prompt;
    q->seed = k->r->seed;
    q->scale = scale;
    q->wrap_edges = wrap;
    q->params = k->r->params;
    q->param_count = k->r->param_count;
}

static bool invoke(runner *k, ie_task task, const ie_image *in, const uint8_t *mask, bool wrap, int scale,
                   outputs *out) {
    ie_infer_request q;
    const ie_provider_vtbl *v = k->p->vtbl;
    memset(out, 0, sizeof *out);
    make_request(k, task, in, mask, wrap, scale, &q);
    if (!tell(k, 0.0f)) return fail(k, "Cancelled.");
    const ie_job_id id = v->submit(k->session, &q);
    if (!id) return fail(k, "The model did not accept the job.");
    bool ok = false;
    float told = 0.0f;
    for (unsigned wait = 5;; wait = wait < 200 ? wait * 2 : 200) {
        ie_job_status st;
        memset(&st, 0, sizeof st);
        st.struct_size = sizeof st;
        if (!v->poll(k->session, id, &st)) {
            fail(k, "The model lost track of the job.");
            break;
        }
        if (st.state == IE_JOB_FAILED) {
            fail(k, st.error && st.error[0] ? st.error : "The model reported an unknown problem.");
            break;
        }
        if (st.state == IE_JOB_CANCELLED) {
            fail(k, "Cancelled.");
            break;
        }
        if (st.state == IE_JOB_DONE) {
            ok = st.output_count > 0;
            for (uint32_t i = 0; ok && i < st.output_count && i < IE_RUN_MAX_OUTPUTS; i++) {
                if (!(ok = take_view(&out->im[i], &st.outputs[i]))) break;
                out->channel[i] = st.channels ? st.channels[i] : i;
                out->count++;
            }
            if (!ok) fail(k, "The model returned no usable image.");
            break;
        }
        if (!tell(k, st.progress)) {
            v->cancel(k->session, id);
            fail(k, "Cancelled.");
            break;
        }
        if (st.progress > told) { /* it is getting on: ask again soon */
            told = st.progress;
            wait = 5;
        }
        ie_sleep_ms(wait);
    }
    v->release(k->session, id);
    if (!ok) {
        outputs_free(out);
        return false;
    }
    k->call++;
    return tell(k, 0.0f) || (outputs_free(out), fail(k, "Cancelled."));
}

/* ---- geometry ---- */

static void fit_size(int w, int h, int most, int *sw, int *sh) {
    *sw = w;
    *sh = h;
    if (most <= 0 || (w <= most && h <= most)) return;
    const double f = (double)most / maxi(w, h);
    *sw = maxi(1, mini(most, (int)(w * f + 0.5)));
    *sh = maxi(1, mini(most, (int)(h * f + 0.5)));
}

static bool mask_bounds(const uint8_t *m, int w, int h, int box[4]) {
    box[0] = w;
    box[1] = h;
    box[2] = box[3] = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (m[(size_t)y * (size_t)w + (size_t)x]) {
                if (x < box[0]) box[0] = x;
                if (x > box[2]) box[2] = x;
                if (y < box[1]) box[1] = y;
                box[3] = y;
            }
    return box[2] >= 0;
}

/* Extend [lo, hi] by its surroundings, which tell the model what belongs there. */
static void widen(int lo, int hi, int size, bool wrap, int *pos, int *len) {
    const int n = hi - lo + 1, pad = maxi(64, mini(512, n / 2)), want = maxi(512, n + 2 * pad);
    int a = lo - (want - n) / 2, b = a + want;
    if (!wrap) {
        if (a < 0) {
            b -= a;
            a = 0;
        }
        if (b > size) {
            a -= b - size;
            b = size;
        }
        if (a < 0) a = 0;
    } else if (want > size + 2 * pad) {
        a = lo - pad;
        b = mini(hi + 1 + pad, a + size + 2 * pad);
    }
    *pos = a;
    *len = b - a;
}

static window find_window(const ie_model_info *m, const int box[4], int w, int h, bool wrap) {
    window v;
    widen(box[0], box[2], w, wrap, &v.x, &v.w);
    widen(box[1], box[3], h, wrap, &v.y, &v.h);
    fit_size(v.w, v.h, m->max_input_size, &v.sw, &v.sh);
    return v;
}

/* ---- tasks ---- */

static bool inpaint(runner *k, ie_task task, const ie_image *src, const uint8_t *mask, bool wrap, ie_run_output *out) {
    int box[4];
    if (!mask_bounds(mask, src->w, src->h, box)) return fail(k, "The mask is empty.");
    const window v = find_window(k->m, box, src->w, src->h, wrap);
    const size_t wn = (size_t)v.w * (size_t)v.h;
    ie_image win = { 0, 0, NULL }, sent = { 0, 0, NULL }, back = { 0, 0, NULL };
    uint8_t *wmask = (uint8_t *)malloc(wn), *soft = (uint8_t *)malloc(wn),
            *smask = (uint8_t *)malloc((size_t)v.sw * (size_t)v.sh);
    bool *was_clear = (bool *)calloc(wn, sizeof(bool));
    outputs o;
    memset(&o, 0, sizeof o);
    bool ok = wmask && soft && smask && was_clear && ie_image_window(&win, src, v.x, v.y, v.w, v.h, wrap) &&
              ie_mask_window(wmask, mask, src->w, src->h, v.x, v.y, v.w, v.h, wrap) &&
              ie_mask_feather(soft, wmask, v.w, v.h, 8);
    if (ok) {
        for (size_t i = 0; i < wn; i++) was_clear[i] = win.px[i * 4 + 3] < 255;
        /* Nothing to look at under transparent pixels: put plausible colours there. */
        ok = ie_image_fill_holes(&win, task == IE_TASK_OUTPAINT ? wmask : NULL) &&
             ie_image_resize(&sent, &win, v.sw, v.sh, false) && ie_mask_resize(smask, v.sw, v.sh, wmask, v.w, v.h);
    }
    if (!ok) no_memory(k);
    if (ok) {
        /* After resizing, every pixel that holds some of the masked area counts,
         * or its old content would guide the model. Only the mask itself is kept. */
        const uint8_t least = v.sw == v.w && v.sh == v.h ? 64 : 1;
        for (size_t i = 0; i < (size_t)v.sw * (size_t)v.sh; i++) smask[i] = smask[i] >= least ? 255 : 0;
        const ie_task native = k->m->task_mask & (uint32_t)task ? task : IE_TASK_INPAINT;
        ok = invoke(k, native, &sent, smask, false, 0, &o);
    }
    if (ok) {
        const int bw = box[2] - box[0] + 1, bh = box[3] - box[1] + 1;
        ok = ie_image_resize(&back, &o.im[0], v.w, v.h, false) && ie_image_alloc(&out->image, bw, bh);
        if (!ok) no_memory(k);
        for (int y = 0; ok && y < bh; y++)
            for (int x = 0; x < bw; x++) {
                const size_t i = (size_t)(box[1] - v.y + y) * (size_t)v.w + (size_t)(box[0] - v.x + x);
                uint8_t *d = out->image.px + ((size_t)y * (size_t)bw + (size_t)x) * 4;
                const uint8_t a = was_clear[i] ? wmask[i] : soft[i];
                if (!a) continue; /* outside the mask nothing changes */
                memcpy(d, back.px + i * 4, 3);
                d[3] = a;
            }
        out->x = box[0];
        out->y = box[1];
        out->name = task == IE_TASK_OUTPAINT ? "Filled area"
                    : task == IE_TASK_FILTER ? "Restyled area"
                                             : "Inpainted area";
    }
    outputs_free(&o);
    ie_image_free(&win);
    ie_image_free(&sent);
    ie_image_free(&back);
    free(wmask);
    free(soft);
    free(smask);
    free(was_clear);
    return ok;
}

static void lay_over(ie_image *dst, const ie_run_output *o) {
    for (int y = 0; y < o->image.h; y++)
        for (int x = 0; x < o->image.w; x++) {
            const uint8_t *s = o->image.px + ((size_t)y * (size_t)o->image.w + (size_t)x) * 4;
            uint8_t *d = dst->px + ((size_t)(o->y + y) * (size_t)dst->w + (size_t)(o->x + x)) * 4;
            for (int c = 0; c < 3; c++) d[c] = (uint8_t)((s[c] * s[3] + d[c] * (255 - s[3]) + 127) / 255);
        }
}

/* Shift by half so that the borders meet in the middle and repaint that
 * cross. Its arms stop short of the new borders, because the model would not
 * paint both ends of an arm alike. Two more passes repaint those short pieces
 * after shifting them to the middle. */
static bool seamless(runner *k, ie_run_output *out) {
    const ie_image *src = &k->r->input;
    const int w = src->w, h = src->h;
    if (mini(w, h) < 32) return fail(k, "The image is too small to make seamless.");
    ie_image cur = { 0, 0, NULL }, next = { 0, 0, NULL };
    uint8_t *mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    bool ok = mask && ie_image_copy(&cur, src) && ie_image_fill_holes(&cur, NULL);
    if (!ok) no_memory(k);
    const int band = maxi(4, mini(mini(w, h) / 12, 96)), gap = band;
    const int shift[3][2] = { { w / 2, h / 2 }, { 0, h / 2 }, { w / 2, h / 2 } };
    int sx = 0, sy = 0;
    for (int pass = 0; ok && pass < 3; pass++) {
        /* Seams now cross at (cx, cy); pass 1 looks at the gap of the upright
         * arm, pass 2 at the gap of the level one. */
        if (!(ok = ie_image_roll(&next, &cur, shift[pass][0], shift[pass][1]))) {
            no_memory(k);
            break;
        }
        ie_image_free(&cur);
        cur = next;
        memset(&next, 0, sizeof next);
        sx = (sx + shift[pass][0]) % w;
        sy = (sy + shift[pass][1]) % h;
        const int cx = pass == 2 ? w / 2 : sx, cy = pass == 0 ? sy : pass == 1 ? h / 2 : sy;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const int dx = abs(x - cx), dy = abs(y - cy);
                bool on;
                if (pass == 0)
                    on = (dx < band && y >= gap && y < h - gap) || (dy < band && x >= gap && x < w - gap);
                else if (pass == 1)
                    on = dx < band && dy < gap + band / 2;
                else
                    on = dy < band && dx < gap + band / 2;
                mask[(size_t)y * (size_t)w + (size_t)x] = on ? 255 : 0;
            }
        ie_run_output patch;
        memset(&patch, 0, sizeof patch);
        if ((ok = inpaint(k, IE_TASK_INPAINT, &cur, mask, true, &patch))) lay_over(&cur, &patch);
        ie_image_free(&patch.image);
    }
    if (ok && !(ok = ie_image_roll(&out->image, &cur, -sx, -sy))) no_memory(k);
    out->name = "Seamless texture";
    ie_image_free(&cur);
    free(mask);
    return ok;
}

enum { OVERLAP = 24 };

static int tile_core(const ie_model_info *m) { return m->max_input_size - 2 * mini(OVERLAP, m->max_input_size / 8); }
static bool in_one_piece(const ie_model_info *m, int w, int h, bool wrap) {
    if (m->max_input_size <= 0) return !wrap || (m->caps & IE_CAP_WRAP);
    return w <= m->max_input_size && h <= m->max_input_size && (!wrap || (m->caps & IE_CAP_WRAP));
}
/* Without a limit of its own a wrapped image still needs a border around it. */
static int whole_core(int w, int h) { return maxi(w, h); }

static bool upscale(runner *k, ie_run_output *out) {
    const ie_image *in = &k->r->input;
    /* Repairing is upscaling by one: the same size, in the same overlapping parts. */
    const ie_task task = k->r->task;
    const int w = in->w, h = in->h, want = task == IE_TASK_UPSCALE ? k->r->scale : 1,
              native = task == IE_TASK_UPSCALE && k->m->native_scale > 0 ? k->m->native_scale : want;
    const bool wrap = k->r->wrap;
    ie_image flat = { 0, 0, NULL }, big = { 0, 0, NULL };
    outputs o;
    bool clear = false;
    for (size_t i = 0; i < (size_t)w * (size_t)h && !clear; i++) clear = in->px[i * 4 + 3] != 255;
    bool ok = ie_image_copy(&flat, in) && ie_image_fill_holes(&flat, NULL);
    if (!ok) no_memory(k);
    if (ok && in_one_piece(k->m, w, h, wrap)) {
        if ((ok = invoke(k, task, &flat, NULL, wrap, native, &o))) {
            big = o.im[0];
            memset(&o.im[0], 0, sizeof o.im[0]);
            outputs_free(&o);
        }
    } else if (ok) {
        const int core = k->m->max_input_size > 0 ? tile_core(k->m) : whole_core(w, h);
        const int ov = k->m->max_input_size > 0 ? (k->m->max_input_size - core) / 2 : OVERLAP;
        if (!(ok = ie_image_alloc(&big, w * native, h * native))) no_memory(k);
        for (int ty = 0; ok && ty < h; ty += core)
            for (int tx = 0; ok && tx < w; tx += core) {
                /* The tile and a border it shares with its neighbours. */
                int x0 = tx - ov, y0 = ty - ov, x1 = mini(tx + core, w) + ov, y1 = mini(ty + core, h) + ov;
                if (!wrap) {
                    x0 = maxi(x0, 0);
                    y0 = maxi(y0, 0);
                    x1 = mini(x1, w);
                    y1 = mini(y1, h);
                }
                ie_image tile, part = { 0, 0, NULL };
                if (!(ok = ie_image_window(&tile, &flat, x0, y0, x1 - x0, y1 - y0, wrap))) {
                    no_memory(k);
                    break;
                }
                ok = invoke(k, task, &tile, NULL, false, native, &o);
                ie_image_free(&tile);
                if (!ok) break;
                if (!(ok = ie_image_resize(&part, &o.im[0], (x1 - x0) * native, (y1 - y0) * native, false)))
                    no_memory(k);
                outputs_free(&o);
                const int ramp = 2 * ov * native;
                for (int y = 0; ok && y < part.h; y++) {
                    const int gy = y0 * native + y;
                    if (gy < 0 || gy >= big.h) continue;
                    const float ay = ty > 0 && y < ramp ? ((float)y + 0.5f) / (float)ramp : 1.0f;
                    for (int x = 0; x < part.w; x++) {
                        const int gx = x0 * native + x;
                        if (gx < 0 || gx >= big.w) continue;
                        const float a = ay * (tx > 0 && x < ramp ? ((float)x + 0.5f) / (float)ramp : 1.0f);
                        const uint8_t *s = part.px + ((size_t)y * (size_t)part.w + (size_t)x) * 4;
                        uint8_t *d = big.px + ((size_t)gy * (size_t)big.w + (size_t)gx) * 4;
                        for (int c = 0; c < 4; c++)
                            d[c] = (uint8_t)((float)d[c] + ((float)s[c] - (float)d[c]) * a + 0.5f);
                    }
                }
                ie_image_free(&part);
            }
    }
    if (ok && !(ok = ie_image_resize(&out->image, &big, w * want, h * want, wrap))) no_memory(k);
    if (ok && clear) { /* models see no transparency, so scale that apart */
        ie_image al;
        if ((ok = ie_image_resize(&al, in, w * want, h * want, wrap))) {
            for (size_t i = 0; i < (size_t)al.w * (size_t)al.h; i++) out->image.px[i * 4 + 3] = al.px[i * 4 + 3];
            ie_image_free(&al);
        } else
            no_memory(k);
    }
    out->name = task == IE_TASK_UPSCALE ? "Upscaled" : "Repaired photo";
    ie_image_free(&flat);
    ie_image_free(&big);
    return ok;
}

/* Tasks where the model sees the whole image, shrunk if it has to be. */
static bool whole(runner *k, ie_run_result *res) {
    static const char *const MAPS[] = {
        "Height map", "Normal map", "Roughness map", "Metallic map", "Ambient occlusion map", "Albedo map"
    };
    const ie_run_request *r = k->r;
    const ie_image *in = &r->input;
    ie_image flat = { 0, 0, NULL }, sent = { 0, 0, NULL };
    outputs o;
    int sw, sh;
    fit_size(in->w, in->h, k->m->max_input_size, &sw, &sh);
    if (r->task == IE_TASK_SELECT) {
        /* Asked again with every click, so no copies are made first. */
        if (!invoke(k, r->task, in, NULL, false, 0, &o)) return false;
        ie_run_output *t = &res->out[0];
        const bool ok = ie_image_resize(&t->image, &o.im[0], in->w, in->h, false);
        outputs_free(&o);
        t->name = "Selection";
        res->count = ok;
        return ok || no_memory(k);
    }
    if (r->task == IE_TASK_TEXT_TO_IMAGE) {
        sent.w = sw;
        sent.h = sh;
    } else if (!ie_image_copy(&flat, in) || !ie_image_fill_holes(&flat, NULL) ||
               !ie_image_resize(&sent, &flat, sw, sh, r->wrap)) {
        ie_image_free(&flat);
        return no_memory(k);
    }
    bool ok = invoke(k, r->task, &sent, NULL, r->wrap, 0, &o);
    ie_image_free(&sent);
    for (int i = 0; ok && i < o.count; i++) {
        ie_run_output *t = &res->out[res->count];
        ie_image *g = &o.im[i];
        if (r->task == IE_TASK_TEXT_TO_IMAGE) { /* keep its proportions and cover the canvas */
            const double f = (double)in->w / g->w > (double)in->h / g->h ? (double)in->w / g->w : (double)in->h / g->h;
            const int gw = maxi(in->w, (int)(g->w * f + 0.5)), gh = maxi(in->h, (int)(g->h * f + 0.5));
            ie_image full;
            ok = ie_image_resize(&full, g, gw, gh, r->wrap);
            if (ok) {
                ok = ie_image_window(&t->image, &full, (gw - in->w) / 2, (gh - in->h) / 2, in->w, in->h, false);
                ie_image_free(&full);
            }
        } else
            ok = ie_image_resize(&t->image, g, in->w, in->h, r->wrap);
        if (!ok) {
            no_memory(k);
            break;
        }
        res->count++;
        const size_t n = (size_t)in->w * (size_t)in->h;
        switch (r->task) {
        case IE_TASK_PBR_MAPS: t->name = o.channel[i] < 6 ? MAPS[o.channel[i]] : "Texture map"; break;
        case IE_TASK_DEPTH: t->name = "Depth map"; break;
        case IE_TASK_TEXT_TO_IMAGE: t->name = "Generated image"; break;
        case IE_TASK_BG_REMOVE:
            /* Only the cutout comes from the model; the colours stay sharp and exact. */
            for (size_t p = 0; p < n; p++) {
                const int a = t->image.px[p * 4 + 3] * in->px[p * 4 + 3] / 255;
                memcpy(t->image.px + p * 4, in->px + p * 4, 3);
                t->image.px[p * 4 + 3] = (uint8_t)a;
            }
            t->name = "Cutout";
            break;
        case IE_TASK_SEAMLESS: t->name = "Seamless texture"; break;
        case IE_TASK_COLOURISE: t->name = "Colourised"; break;
        default: t->name = "Restyled image"; break;
        }
        if (r->task == IE_TASK_FILTER || r->task == IE_TASK_COLOURISE) /* what was transparent stays so */
            for (size_t p = 0; p < n; p++)
                if (in->px[p * 4 + 3] < t->image.px[p * 4 + 3]) t->image.px[p * 4 + 3] = in->px[p * 4 + 3];
        if (r->task != IE_TASK_PBR_MAPS) break; /* one picture is enough */
    }
    ie_image_free(&flat);
    outputs_free(&o);
    return ok;
}

/* ---- entry points ---- */

static bool check(const ie_model_info *m, const ie_run_request *r, char *err, size_t errlen) {
    const char *why = NULL;
    if (!ie_run_supports(m, r->task))
        why = "This model cannot do that.";
    else if (r->task == IE_TASK_TEXT_TO_IMAGE ? !ie_doc_size_ok(r->input.w, r->input.h) : !r->input.px)
        why = "There is no image to work on.";
    else if (r->task == IE_TASK_UPSCALE && (r->scale < 2 || r->scale > 8))
        why = "The scale has to be between 2 and 8.";
    else if (r->task == IE_TASK_UPSCALE &&
             !ie_doc_size_ok((int64_t)r->input.w * r->scale, (int64_t)r->input.h * r->scale))
        why = "The result would be larger than an image can be. Choose a smaller scale.";
    else if (r->task == IE_TASK_UPSCALE && m->native_scale > r->scale &&
             (int64_t)r->input.w * m->native_scale * r->input.h * m->native_scale > (int64_t)IE_DOC_MAX_PIXELS * 2)
        why = "The image is too large for this model.";
    else if ((r->task == IE_TASK_INPAINT) && !r->mask)
        why = "Paint a mask over the area to change first.";
    if (why) snprintf(err, errlen, "%s", why);
    return !why;
}

/* The mask of an outpaint job: what is transparent, plus what was painted. */
static uint8_t *outpaint_mask(const ie_run_request *r) {
    const size_t n = (size_t)r->input.w * (size_t)r->input.h;
    uint8_t *m = (uint8_t *)malloc(n);
    for (size_t i = 0; m && i < n; i++) m[i] = r->input.px[i * 4 + 3] < 255 || (r->mask && r->mask[i]) ? 255 : 0;
    return m;
}

static int tiles_along(int n, int core) { return (n + core - 1) / core; }

bool ie_run_make_plan(const ie_provider *p, void *session, const ie_model_info *m, const ie_run_request *r,
                      ie_run_plan *plan, char *err, size_t errlen) {
    memset(plan, 0, sizeof *plan);
    if (!check(m, r, err, errlen)) return false;
    const int w = r->input.w, h = r->input.h;
    ie_image one = { w, h, NULL }; /* size of one request */
    ie_task task = r->task;
    int scale = 0;
    plan->calls = 1;
    plan->w = plan->out_w = w;
    plan->h = plan->out_h = h;
    if (task == IE_TASK_OUTPAINT || (r->mask && (task == IE_TASK_INPAINT || task == IE_TASK_FILTER))) {
        uint8_t *made = task == IE_TASK_OUTPAINT ? outpaint_mask(r) : NULL;
        int box[4];
        if (task == IE_TASK_OUTPAINT && !made) {
            snprintf(err, errlen, "Out of memory.");
            return false;
        }
        const bool any = mask_bounds(made ? made : r->mask, w, h, box);
        free(made);
        if (!any) {
            snprintf(err, errlen, "%s",
                     task == IE_TASK_OUTPAINT ? "There are no transparent areas to fill." : "The mask is empty.");
            return false;
        }
        const window v = find_window(m, box, w, h, r->wrap);
        plan->x = v.x;
        plan->y = v.y;
        plan->w = v.w;
        plan->h = v.h;
        plan->out_w = box[2] - box[0] + 1;
        plan->out_h = box[3] - box[1] + 1;
        one.w = v.sw;
        one.h = v.sh;
        if (!(m->task_mask & (uint32_t)task)) task = IE_TASK_INPAINT;
    } else if (task == IE_TASK_UPSCALE || task == IE_TASK_RESTORE) {
        if (task == IE_TASK_UPSCALE) {
            scale = m->native_scale > 0 ? m->native_scale : r->scale;
            plan->out_w = w * r->scale;
            plan->out_h = h * r->scale;
        }
        if (!in_one_piece(m, w, h, r->wrap)) {
            const int core = m->max_input_size > 0 ? tile_core(m) : whole_core(w, h);
            plan->calls = tiles_along(w, core) * tiles_along(h, core);
            one.w = mini(w, m->max_input_size > 0 ? m->max_input_size : w);
            one.h = mini(h, m->max_input_size > 0 ? m->max_input_size : h);
        }
    } else {
        if (task == IE_TASK_SEAMLESS && !(m->task_mask & IE_TASK_SEAMLESS)) {
            task = IE_TASK_INPAINT;
            plan->calls = 3;
        }
        fit_size(w, h, m->max_input_size, &one.w, &one.h);
    }
    runner k = { p, session, m, r, NULL, NULL, 0, 1, err, errlen };
    ie_infer_request q;
    ie_cost_estimate c;
    make_request(&k, task, &one, NULL, r->wrap, scale, &q);
    memset(&c, 0, sizeof c);
    c.struct_size = sizeof c;
    if (p->vtbl->estimate && p->vtbl->estimate(session, &q, &c)) {
        plan->cost_known = true;
        plan->cost = c.amount * plan->calls;
        snprintf(plan->currency, sizeof plan->currency, "%s", c.currency ? c.currency : "");
    }
    return true;
}

bool ie_run_job(const ie_provider *p, void *session, const ie_model_info *m, const ie_run_request *r,
                ie_run_progress_fn progress, void *user, ie_run_result *res, char *err, size_t errlen) {
    ie_run_plan plan;
    memset(res, 0, sizeof *res);
    if (!ie_run_make_plan(p, session, m, r, &plan, err, errlen)) return false;
    runner k = { p, session, m, r, progress, user, 0, plan.calls, err, errlen };
    bool ok;
    res->count = 1;
    if (r->task == IE_TASK_OUTPAINT) {
        uint8_t *mask = outpaint_mask(r);
        ok = mask ? inpaint(&k, r->task, &r->input, mask, r->wrap, &res->out[0]) : no_memory(&k);
        free(mask);
    } else if (r->task == IE_TASK_INPAINT || (r->task == IE_TASK_FILTER && r->mask)) {
        ok = inpaint(&k, r->task, &r->input, r->mask, r->wrap, &res->out[0]);
    } else if (r->task == IE_TASK_SEAMLESS && !(m->task_mask & IE_TASK_SEAMLESS)) {
        ok = seamless(&k, &res->out[0]);
    } else if (r->task == IE_TASK_UPSCALE || r->task == IE_TASK_RESTORE) {
        ok = upscale(&k, &res->out[0]);
    } else {
        res->count = 0;
        ok = whole(&k, res);
    }
    if (!ok) ie_run_result_free(res);
    return ok;
}

void ie_run_result_free(ie_run_result *res) {
    for (int i = 0; i < res->count; i++) ie_image_free(&res->out[i].image);
    memset(res, 0, sizeof *res);
}
