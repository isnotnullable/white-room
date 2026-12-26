/* SPDX-License-Identifier: MIT */
#include "canvas.h"

#define CACHE_SLOTS      1024       /* 256 MB of textures at most */
#define FRAME_BUDGET_NS  8000000ull /* compositing time per frame */
#define STROKE_BUDGET_NS 5000000ull /* less while painting, when the stroke takes a share of the frame */
/* And no later than this long after the frame began, so that a frame in which
 * the stroke took much still ends in time. Some tiles are made in any case. */
#define STROKE_FRAME_NS 6000000ull
#define STROKE_LEAST_NS 1000000ull
#define MIN_ZOOM        0.01
#define MAX_ZOOM        64.0
#define NODE_LEVEL      1 /* slots with this level hold nodes of an infinite document */

typedef struct slot {
    SDL_Texture *tex;
    int level, tx, ty;
    uint32_t version; /* 0 = never filled */
    bool used, empty; /* empty: fully transparent, nothing to draw */
    uint64_t frame;
} slot;

struct canvas {
    SDL_Renderer *r;
    SDL_Texture *checker;
    SDL_FRect area;
    double zoom, ox, oy; /* screen = o + doc * zoom, relative to area */
    slot slots[CACHE_SLOTS];
    int hash[CACHE_SLOTS * 2]; /* slot + 1, open addressing, rebuilt on eviction */
    uint64_t frame;
    uint64_t began; /* when the frame being drawn started, in ns */
    uint8_t upload[IE_TILE_PIXELS * 4], node[IE_TILE_PIXELS * 4];
};

static void make_checker(canvas *c) {
    static const uint32_t A = 0xFF9A9A9Au, B = 0xFF666666u;
    uint32_t px[16 * 16];
    for (int i = 0; i < 256; i++) px[i] = ((i % 16) / 8) ^ (i / 128) ? A : B;
    c->checker = SDL_CreateTexture(c->r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 16, 16);
    if (!c->checker) return;
    SDL_UpdateTexture(c->checker, NULL, px, 16 * 4);
    SDL_SetTextureScaleMode(c->checker, SDL_SCALEMODE_NEAREST);
}

canvas *canvas_new(SDL_Renderer *r) {
    canvas *c = (canvas *)SDL_calloc(1, sizeof *c);
    if (!c) return NULL;
    c->r = r;
    c->zoom = 1.0;
    make_checker(c);
    return c;
}

void canvas_reset(canvas *c) {
    for (int i = 0; i < CACHE_SLOTS; i++) c->slots[i].used = false;
    SDL_zeroa(c->hash);
}

void canvas_rebuild(canvas *c, SDL_Renderer *r) {
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (c->slots[i].tex) SDL_DestroyTexture(c->slots[i].tex);
        SDL_zero(c->slots[i]);
    }
    SDL_zeroa(c->hash);
    if (c->checker) SDL_DestroyTexture(c->checker);
    c->checker = NULL;
    c->r = r;
    if (r) make_checker(c);
}

void canvas_free(canvas *c) {
    if (!c) return;
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (c->slots[i].tex) SDL_DestroyTexture(c->slots[i].tex);
    if (c->checker) SDL_DestroyTexture(c->checker);
    SDL_free(c);
}

static bool endless(const ie_doc *d) { return ie_doc_mode(d) == IE_CANVAS_INFINITE; }

double canvas_zoom(const canvas *c, const ie_doc *d) { return endless(d) ? ie_doc_view(d)->zoom : c->zoom; }

void canvas_zoom_text(const canvas *c, const ie_doc *d, char *out, size_t cap) {
    if (!endless(d)) {
        SDL_snprintf(out, cap, "%.0f%%", c->zoom * 100.0);
        return;
    }
    const int level = ie_doc_view_level(d);
    const double z = ie_doc_view(d)->zoom;
    if (level >= -6 && level <= 13) {
        SDL_snprintf(out, cap, "%.*f%%", level < 0 ? 1 : 0, z * SDL_pow(2.0, level) * 100.0);
        return;
    }
    /* Far past what a double can hold, so work with the exponent. */
    const double e = level * 0.30102999566398120 + SDL_log10(z), whole = SDL_floor(e);
    double m = SDL_pow(10.0, e - whole), x = whole;
    if (m >= 9.95) {
        m = 1.0;
        x += 1.0;
    }
    SDL_snprintf(out, cap, "%.1f x 10^%.0f", m, x);
}

canvas_place canvas_get_place(const canvas *c) {
    const canvas_place p = { c->zoom, c->ox, c->oy, c->area.w, c->area.h };
    return p;
}

void canvas_set_place(canvas *c, const canvas_place *p) {
    c->zoom = p->zoom;
    c->ox = p->ox + (c->area.w - p->w) * 0.5; /* the window may have another size by now */
    c->oy = p->oy + (c->area.h - p->h) * 0.5;
}

void canvas_set_area(canvas *c, ie_doc *d, SDL_FRect a) {
    /* Keep the middle of the view in the middle when panels or the window
     * change size. */
    if (c->area.w > 0 && c->area.h > 0) {
        c->ox += (a.w - c->area.w) * 0.5;
        c->oy += (a.h - c->area.h) * 0.5;
    }
    c->area = a;
    if (endless(d)) ie_view_resize(d, a.w, a.h);
}

/* Never let the picture leave the view entirely. */
static void keep_visible(canvas *c, const ie_doc *d) {
    const double w = ie_doc_width(d) * c->zoom, h = ie_doc_height(d) * c->zoom, m = 40.0;
    if (ie_doc_mode(d) == IE_CANVAS_WRAP) {
        /* All repeats are alike: make the one in the middle the main one. */
        c->ox -= SDL_floor((c->ox + w - c->area.w * 0.5) / w) * w;
        c->oy -= SDL_floor((c->oy + h - c->area.h * 0.5) / h) * h;
        return;
    }
    if (c->ox > c->area.w - m) c->ox = c->area.w - m;
    if (c->oy > c->area.h - m) c->oy = c->area.h - m;
    if (c->ox + w < m) c->ox = m - w;
    if (c->oy + h < m) c->oy = m - h;
}

static double limit_zoom(const ie_doc *d, double z) {
    double lo = MIN_ZOOM;
    if (ie_doc_mode(d) == IE_CANVAS_WRAP) /* a sane number of repeats on screen */
        lo = SDL_clamp(32.0 / SDL_sqrt((double)ie_doc_width(d) * ie_doc_height(d)), MIN_ZOOM, MAX_ZOOM);
    return SDL_clamp(z, lo, MAX_ZOOM);
}

void canvas_fit(canvas *c, ie_doc *d) {
    if (endless(d)) {
        if (!ie_view_fit(d)) ie_view_home(d);
        return;
    }
    const double w = ie_doc_width(d), h = ie_doc_height(d);
    double z = SDL_min((c->area.w - 40.0) / w, (c->area.h - 40.0) / h);
    if (ie_doc_mode(d) == IE_CANVAS_WRAP) z *= 0.5; /* the seams are the point: show the neighbours */
    if (z > 1.0) z = SDL_min(SDL_floor(z), 8.0);    /* small images: whole steps */
    c->zoom = limit_zoom(d, z);
    c->ox = SDL_round((c->area.w - w * c->zoom) * 0.5);
    c->oy = SDL_round((c->area.h - h * c->zoom) * 0.5);
}

void canvas_to_doc(const canvas *c, const ie_doc *d, float px, float py, double *x, double *y) {
    if (endless(d)) {
        const ie_view *v = ie_doc_view(d);
        *x = v->x + (px - c->area.x) / v->zoom;
        *y = v->y + (py - c->area.y) / v->zoom;
        return;
    }
    *x = (px - c->area.x - c->ox) / c->zoom;
    *y = (py - c->area.y - c->oy) / c->zoom;
}

static void set_zoom(canvas *c, const ie_doc *d, double zoom, float px, float py) {
    double x, y;
    canvas_to_doc(c, d, px, py, &x, &y);
    if (SDL_fabs(zoom - 1.0) < 0.02) zoom = 1.0;
    c->zoom = limit_zoom(d, zoom);
    c->ox = px - c->area.x - x * c->zoom;
    c->oy = py - c->area.y - y * c->zoom;
    keep_visible(c, d);
}

void canvas_zoom_by(canvas *c, ie_doc *d, double factor, float px, float py) {
    if (endless(d))
        ie_view_zoom(d, factor, px - c->area.x, py - c->area.y);
    else
        set_zoom(c, d, c->zoom * factor, px, py);
}

void canvas_actual_size(canvas *c, ie_doc *d) {
    if (endless(d))
        ie_view_actual_size(d);
    else
        set_zoom(c, d, 1.0, c->area.x + c->area.w * 0.5f, c->area.y + c->area.h * 0.5f);
}

void canvas_pan(canvas *c, ie_doc *d, float dx, float dy) {
    if (endless(d)) {
        ie_view_pan(d, dx, dy);
        return;
    }
    c->ox += dx;
    c->oy += dy;
    keep_visible(c, d);
}

/* ---- texture cache ---- */

static unsigned hash_of(int level, int tx, int ty) {
    unsigned h = (unsigned)tx * 73856093u ^ (unsigned)ty * 19349663u ^ (unsigned)level * 83492791u;
    return (h ^ h >> 15) % (CACHE_SLOTS * 2);
}

static void rehash(canvas *c) {
    SDL_zeroa(c->hash);
    for (int i = 0; i < CACHE_SLOTS; i++) {
        const slot *s = &c->slots[i];
        if (!s->used) continue;
        unsigned h = hash_of(s->level, s->tx, s->ty);
        while (c->hash[h]) h = (h + 1) % (CACHE_SLOTS * 2);
        c->hash[h] = i + 1;
    }
}

static slot *find(canvas *c, int level, int tx, int ty, bool create) {
    unsigned h = hash_of(level, tx, ty);
    for (; c->hash[h]; h = (h + 1) % (CACHE_SLOTS * 2)) {
        slot *s = &c->slots[c->hash[h] - 1];
        if (s->level == level && s->tx == tx && s->ty == ty) return s;
    }
    if (!create) return NULL;
    int pick = -1;
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (!c->slots[i].used) {
            pick = i;
            break;
        }
        if (c->slots[i].frame != c->frame && (pick < 0 || c->slots[i].frame < c->slots[pick].frame)) pick = i;
    }
    if (pick < 0) return NULL;
    slot *s = &c->slots[pick];
    s->used = true;
    s->empty = true;
    s->level = level;
    s->tx = tx;
    s->ty = ty;
    s->version = 0;
    rehash(c);
    return s;
}

/* Premultiplied textures filter without dark fringes at transparent edges. */
static bool fill(canvas *c, slot *s, const uint8_t *px) {
    s->empty = px == NULL;
    if (!px) return true;
    if (!s->tex) {
        s->tex = SDL_CreateTexture(c->r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, IE_TILE_SIZE, IE_TILE_SIZE);
        if (!s->tex) {
            s->empty = true;
            return false;
        }
        SDL_SetTextureBlendMode(s->tex, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        const uint8_t *p = px + i * 4;
        uint8_t *o = c->upload + i * 4;
        const unsigned a = p[3];
        if (a == 255)
            SDL_memcpy(o, p, 4);
        else {
            o[0] = (uint8_t)((p[0] * a + 127) / 255);
            o[1] = (uint8_t)((p[1] * a + 127) / 255);
            o[2] = (uint8_t)((p[2] * a + 127) / 255);
            o[3] = (uint8_t)a;
        }
    }
    return SDL_UpdateTexture(s->tex, NULL, c->upload, IE_TILE_SIZE * 4);
}

/* When to stop making tiles in this frame. */
static uint64_t budget_end(const canvas *c, const ie_doc *d) {
    const uint64_t now = SDL_GetTicksNS();
    if (!ie_doc_in_stroke(d)) return now + FRAME_BUDGET_NS;
    uint64_t end = now + STROKE_BUDGET_NS;
    if (c->began && c->began + STROKE_FRAME_NS < end) end = c->began + STROKE_FRAME_NS;
    return end > now + STROKE_LEAST_NS ? end : now + STROKE_LEAST_NS;
}

void canvas_frame_began(canvas *c) { c->began = SDL_GetTicksNS(); }

static bool refresh(canvas *c, ie_doc *d, slot *s, uint64_t deadline) {
    if (s->level == NODE_LEVEL) {
        const uint32_t nv = ie_node_version(d, s->tx);
        if (s->version == nv) return true;
        if (SDL_GetTicksNS() > deadline) return false;
        if (!fill(c, s, ie_node_render(d, s->tx, c->node) ? c->node : NULL)) return false;
        s->version = nv;
        return true;
    }
    const uint32_t v = ie_doc_view_version(d, s->level, s->tx, s->ty);
    if (s->version == v) return true;
    /* While painting, a frame on time matters more than every tile being new:
     * one that has something to show can wait. */
    if (s->version && ie_doc_in_stroke(d) && SDL_GetTicksNS() > deadline) return false;
    for (;;) {
        int budget = 2;
        if (ie_doc_view_prepare(d, s->level, s->tx, s->ty, &budget)) break;
        if (budget > 0 || SDL_GetTicksNS() > deadline) return false;
    }
    if (!fill(c, s, ie_doc_view_tile(d, s->level, s->tx, s->ty))) return false;
    s->version = v;
    return true;
}

static void draw_tile(canvas *c, slot *s, const SDL_FRect *src, const SDL_FRect *dst, SDL_ScaleMode mode) {
    if (dst->w <= 0 || dst->h <= 0) return;
    SDL_SetTextureScaleMode(s->tex, mode);
    SDL_RenderTexture(c->r, s->tex, src, dst);
}

/* Until a node is ready, show what is already there from the levels next to it. */
static void draw_stand_in(canvas *c, const ie_doc *d, int32_t node, const SDL_FRect *dst) {
    const float half = IE_TILE_SIZE / 2;
    int q;
    const int32_t p = ie_node_find_parent(d, node, &q);
    slot *s = p < 0 ? NULL : find(c, NODE_LEVEL, p, 0, false);
    if (s && s->version) {
        const SDL_FRect src = { (float)(q & 1) * half, (float)(q >> 1) * half, half, half };
        if (!s->empty) draw_tile(c, s, &src, dst, SDL_SCALEMODE_LINEAR);
        return;
    }
    for (q = 0; q < 4; q++) {
        const int32_t k = ie_node_find_child(d, node, q);
        s = k < 0 ? NULL : find(c, NODE_LEVEL, k, 0, false);
        if (!s || !s->version || s->empty) continue;
        const float w = dst->w * 0.5f, h = dst->h * 0.5f;
        const SDL_FRect part = { dst->x + (float)(q & 1) * w, dst->y + (float)(q >> 1) * h, w, h };
        draw_tile(c, s, NULL, &part, SDL_SCALEMODE_LINEAR);
    }
}

static bool draw_endless(canvas *c, ie_doc *d) {
    const ie_view v = *ie_doc_view(d);
    const uint8_t *paper = ie_doc_paper(d);
    if (paper[3]) {
        SDL_SetRenderDrawColor(c->r, paper[0], paper[1], paper[2], 255);
        SDL_RenderFillRect(c->r, &c->area);
    } else if (c->checker)
        SDL_RenderTextureTiled(c->r, c->checker, NULL, 1.0f, &c->area);
    const int tx0 = (int)SDL_floor(v.x / IE_TILE_SIZE), ty0 = (int)SDL_floor(v.y / IE_TILE_SIZE);
    const int tx1 = (int)SDL_ceil((v.x + c->area.w / v.zoom) / IE_TILE_SIZE);
    const int ty1 = (int)SDL_ceil((v.y + c->area.h / v.zoom) / IE_TILE_SIZE);
    const uint64_t deadline = budget_end(c, d);
    bool pending = false;
    for (int ty = ty0; ty < ty1; ty++) {
        for (int tx = tx0; tx < tx1; tx++) {
            const int32_t n = ie_node_step(d, v.node, tx, ty);
            slot *s = n < 0 ? NULL : find(c, NODE_LEVEL, n, 0, true);
            if (!s) continue;
            s->frame = c->frame;
            const float px0 = (float)(c->area.x + SDL_round((tx * IE_TILE_SIZE - v.x) * v.zoom));
            const float py0 = (float)(c->area.y + SDL_round((ty * IE_TILE_SIZE - v.y) * v.zoom));
            const float px1 = (float)(c->area.x + SDL_round(((tx + 1) * IE_TILE_SIZE - v.x) * v.zoom));
            const float py1 = (float)(c->area.y + SDL_round(((ty + 1) * IE_TILE_SIZE - v.y) * v.zoom));
            const SDL_FRect dst = { px0, py0, px1 - px0, py1 - py0 };
            if (!refresh(c, d, s, deadline)) {
                pending = true;
                if (!s->version) {
                    draw_stand_in(c, d, n, &dst);
                    continue;
                }
            }
            if (!s->empty) draw_tile(c, s, NULL, &dst, v.zoom == 1.0 ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
        }
    }
    return pending;
}

/* The document once, with its corner at (left, top). */
static bool draw_copy(canvas *c, ie_doc *d, double left, double top, uint64_t deadline) {
    const int dw = ie_doc_width(d), dh = ie_doc_height(d);
    /* The visible part of the document, in screen pixels. */
    const double sx0 = SDL_max(SDL_round(left), c->area.x), sy0 = SDL_max(SDL_round(top), c->area.y);
    const double sx1 = SDL_min(SDL_round(left + dw * c->zoom), (double)(c->area.x + c->area.w));
    const double sy1 = SDL_min(SDL_round(top + dh * c->zoom), (double)(c->area.y + c->area.h));
    if (sx1 <= sx0 || sy1 <= sy0) return false;
    const SDL_FRect vis = { (float)sx0, (float)sy0, (float)(sx1 - sx0), (float)(sy1 - sy0) };
    if (c->checker) SDL_RenderTextureTiled(c->r, c->checker, NULL, 1.0f, &vis);

    /* The coarsest level that still has a pixel for every screen pixel. */
    int level = 0;
    double span = IE_TILE_SIZE; /* document pixels per tile */
    while (level > ie_doc_min_level(d) && c->zoom * (span / IE_TILE_SIZE) * 2.0 <= 1.0) {
        level--;
        span *= 2.0;
    }

    const int tx0 = (int)SDL_floor(SDL_max((sx0 - left) / c->zoom, 0.0) / span);
    const int ty0 = (int)SDL_floor(SDL_max((sy0 - top) / c->zoom, 0.0) / span);
    const int tx1 = (int)SDL_ceil(SDL_min((sx1 - left) / c->zoom, (double)dw) / span);
    const int ty1 = (int)SDL_ceil(SDL_min((sy1 - top) / c->zoom, (double)dh) / span);
    const SDL_ScaleMode mode = c->zoom >= 2.0 ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR;
    bool pending = false;
    for (int ty = ty0; ty < ty1; ty++) {
        for (int tx = tx0; tx < tx1; tx++) {
            slot *s = find(c, level, tx, ty, true);
            if (!s) continue; /* more tiles than slots */
            s->frame = c->frame;
            if (!refresh(c, d, s, deadline)) pending = true;
            if (s->empty) continue;
            /* Round shared edges the same way so tiles neither gap nor overlap. */
            const double x0 = tx * span, y0 = ty * span;
            const double x1 = SDL_min(x0 + span, (double)dw), y1 = SDL_min(y0 + span, (double)dh);
            const double px0 = SDL_round(left + x0 * c->zoom), py0 = SDL_round(top + y0 * c->zoom);
            const double px1 = SDL_round(left + x1 * c->zoom), py1 = SDL_round(top + y1 * c->zoom);
            const SDL_FRect src = { 0, 0, (float)((x1 - x0) * IE_TILE_SIZE / span),
                                    (float)((y1 - y0) * IE_TILE_SIZE / span) };
            const SDL_FRect dst = { (float)px0, (float)py0, (float)(px1 - px0), (float)(py1 - py0) };
            draw_tile(c, s, &src, &dst, mode);
        }
    }
    return pending;
}

static bool draw_repeats(canvas *c, ie_doc *d, uint64_t deadline) {
    const double w = ie_doc_width(d) * c->zoom, h = ie_doc_height(d) * c->zoom;
    bool pending = false;
    for (int iy = (int)SDL_floor(-c->oy / h); c->oy + iy * h < c->area.h; iy++)
        for (int ix = (int)SDL_floor(-c->ox / w); c->ox + ix * w < c->area.w; ix++)
            if (draw_copy(c, d, c->area.x + c->ox + ix * w, c->area.y + c->oy + iy * h, deadline)) pending = true;
    /* Frame the main repeat, dark and light so it shows on any colour. */
    const float x0 = (float)SDL_round(c->area.x + c->ox), y0 = (float)SDL_round(c->area.y + c->oy);
    const float x1 = (float)SDL_round(c->area.x + c->ox + w), y1 = (float)SDL_round(c->area.y + c->oy + h);
    const SDL_FRect in = { x0, y0, x1 - x0, y1 - y0 }, out = { x0 - 1, y0 - 1, x1 - x0 + 2, y1 - y0 + 2 };
    SDL_SetRenderDrawBlendMode(c->r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(c->r, 255, 255, 255, 110);
    SDL_RenderRect(c->r, &in);
    SDL_SetRenderDrawColor(c->r, 0, 0, 0, 110);
    SDL_RenderRect(c->r, &out);
    SDL_SetRenderDrawBlendMode(c->r, SDL_BLENDMODE_NONE);
    return pending;
}

bool canvas_draw(canvas *c, ie_doc *d) {
    const SDL_Rect clip = { (int)c->area.x, (int)c->area.y, (int)SDL_ceilf(c->area.w), (int)SDL_ceilf(c->area.h) };
    if (clip.w <= 0 || clip.h <= 0) return false;
    c->frame++;
    SDL_SetRenderClipRect(c->r, &clip);
    const uint64_t deadline = budget_end(c, d);
    bool pending;
    switch (ie_doc_mode(d)) {
    case IE_CANVAS_INFINITE: pending = draw_endless(c, d); break;
    case IE_CANVAS_WRAP: pending = draw_repeats(c, d, deadline); break;
    case IE_CANVAS_BOUNDED:
    default: pending = draw_copy(c, d, c->area.x + c->ox, c->area.y + c->oy, deadline); break;
    }
    SDL_SetRenderClipRect(c->r, NULL);
    return pending;
}
