/* SPDX-License-Identifier: MIT */
#include "canvas.h"

#define CACHE_SLOTS  1024              /* 256 MB of textures at most */
#define FRAME_BUDGET_NS 10000000ull    /* compositing time per frame */
#define MIN_ZOOM 0.01
#define MAX_ZOOM 64.0

typedef struct slot {
    SDL_Texture *tex;
    int          level, tx, ty;
    uint32_t     version;     /* 0 = never filled */
    bool         used, empty; /* empty: fully transparent, nothing to draw */
    uint64_t     frame;
} slot;

struct canvas {
    SDL_Renderer *r;
    SDL_Texture  *checker;
    SDL_FRect     area;
    double        zoom, ox, oy;    /* screen = o + doc * zoom, relative to area */
    slot          slots[CACHE_SLOTS];
    int           hash[CACHE_SLOTS * 2];   /* slot + 1, open addressing, rebuilt on eviction */
    uint64_t      frame;
    uint8_t       upload[IE_TILE_PIXELS * 4];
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

void canvas_rebuild(canvas *c) {
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (c->slots[i].tex) SDL_DestroyTexture(c->slots[i].tex);
        SDL_zero(c->slots[i]);
    }
    SDL_zeroa(c->hash);
    if (c->checker) SDL_DestroyTexture(c->checker);
    make_checker(c);
}

void canvas_free(canvas *c) {
    if (!c) return;
    for (int i = 0; i < CACHE_SLOTS; i++) if (c->slots[i].tex) SDL_DestroyTexture(c->slots[i].tex);
    if (c->checker) SDL_DestroyTexture(c->checker);
    SDL_free(c);
}

double canvas_zoom(const canvas *c) { return c->zoom; }

void canvas_set_area(canvas *c, SDL_FRect a) {
    /* Keep the middle of the view in the middle when panels or the window
     * change size. */
    if (c->area.w > 0 && c->area.h > 0) {
        c->ox += (a.w - c->area.w) * 0.5;
        c->oy += (a.h - c->area.h) * 0.5;
    }
    c->area = a;
}

/* Never let the picture leave the view entirely. */
static void keep_visible(canvas *c, const ie_doc *d) {
    const double w = ie_doc_width(d) * c->zoom, h = ie_doc_height(d) * c->zoom, m = 40.0;
    if (c->ox > c->area.w - m) c->ox = c->area.w - m;
    if (c->oy > c->area.h - m) c->oy = c->area.h - m;
    if (c->ox + w < m) c->ox = m - w;
    if (c->oy + h < m) c->oy = m - h;
}

void canvas_fit(canvas *c, const ie_doc *d) {
    const double w = ie_doc_width(d), h = ie_doc_height(d);
    double z = SDL_min((c->area.w - 40.0) / w, (c->area.h - 40.0) / h);
    if (z > 1.0) z = SDL_min(SDL_floor(z), 8.0);        /* small images: whole steps */
    c->zoom = SDL_clamp(z, MIN_ZOOM, MAX_ZOOM);
    c->ox = SDL_round((c->area.w - w * c->zoom) * 0.5);
    c->oy = SDL_round((c->area.h - h * c->zoom) * 0.5);
}

void canvas_to_doc(const canvas *c, float px, float py, double *x, double *y) {
    *x = (px - c->area.x - c->ox) / c->zoom;
    *y = (py - c->area.y - c->oy) / c->zoom;
}

void canvas_set_zoom(canvas *c, const ie_doc *d, double zoom, float px, float py) {
    double x, y;
    canvas_to_doc(c, px, py, &x, &y);
    if (SDL_fabs(zoom - 1.0) < 0.02) zoom = 1.0;
    c->zoom = SDL_clamp(zoom, MIN_ZOOM, MAX_ZOOM);
    c->ox = px - c->area.x - x * c->zoom;
    c->oy = py - c->area.y - y * c->zoom;
    keep_visible(c, d);
}

void canvas_pan(canvas *c, const ie_doc *d, float dx, float dy) {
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
        if (!c->slots[i].used) { pick = i; break; }
        if (c->slots[i].frame != c->frame && (pick < 0 || c->slots[i].frame < c->slots[pick].frame)) pick = i;
    }
    if (pick < 0) return NULL;
    slot *s = &c->slots[pick];
    s->used = true; s->empty = true;
    s->level = level; s->tx = tx; s->ty = ty;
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
        if (!s->tex) { s->empty = true; return false; }
        SDL_SetTextureBlendMode(s->tex, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        const uint8_t *p = px + i * 4;
        uint8_t *o = c->upload + i * 4;
        const unsigned a = p[3];
        if (a == 255) SDL_memcpy(o, p, 4);
        else {
            o[0] = (uint8_t)((p[0] * a + 127) / 255);
            o[1] = (uint8_t)((p[1] * a + 127) / 255);
            o[2] = (uint8_t)((p[2] * a + 127) / 255);
            o[3] = (uint8_t)a;
        }
    }
    return SDL_UpdateTexture(s->tex, NULL, c->upload, IE_TILE_SIZE * 4);
}

static bool refresh(canvas *c, ie_doc *d, slot *s, uint64_t deadline) {
    const uint32_t v = ie_doc_view_version(d, s->level, s->tx, s->ty);
    if (s->version == v) return true;
    for (;;) {
        int budget = 2;
        if (ie_doc_view_prepare(d, s->level, s->tx, s->ty, &budget)) break;
        if (budget > 0 || SDL_GetTicksNS() > deadline) return false;
    }
    if (!fill(c, s, ie_doc_view_tile(d, s->level, s->tx, s->ty))) return false;
    s->version = v;
    return true;
}

bool canvas_draw(canvas *c, ie_doc *d) {
    const int dw = ie_doc_width(d), dh = ie_doc_height(d);
    const double left = c->area.x + c->ox, top = c->area.y + c->oy;
    const SDL_Rect clip = { (int)c->area.x, (int)c->area.y, (int)SDL_ceilf(c->area.w), (int)SDL_ceilf(c->area.h) };
    if (clip.w <= 0 || clip.h <= 0) return false;
    c->frame++;
    SDL_SetRenderClipRect(c->r, &clip);

    /* The visible part of the document, in screen pixels. */
    const double sx0 = SDL_max(SDL_round(left), c->area.x), sy0 = SDL_max(SDL_round(top), c->area.y);
    const double sx1 = SDL_min(SDL_round(left + dw * c->zoom), (double)(c->area.x + c->area.w));
    const double sy1 = SDL_min(SDL_round(top + dh * c->zoom), (double)(c->area.y + c->area.h));
    if (sx1 <= sx0 || sy1 <= sy0) { SDL_SetRenderClipRect(c->r, NULL); return false; }
    const SDL_FRect vis = { (float)sx0, (float)sy0, (float)(sx1 - sx0), (float)(sy1 - sy0) };
    if (c->checker) SDL_RenderTextureTiled(c->r, c->checker, NULL, 1.0f, &vis);

    /* The coarsest level that still has a pixel for every screen pixel. */
    int level = 0;
    double span = IE_TILE_SIZE;                   /* document pixels per tile */
    while (level > ie_doc_min_level(d) && c->zoom * (span / IE_TILE_SIZE) * 2.0 <= 1.0) { level--; span *= 2.0; }

    const int tx0 = (int)SDL_floor(SDL_max((sx0 - left) / c->zoom, 0.0) / span);
    const int ty0 = (int)SDL_floor(SDL_max((sy0 - top) / c->zoom, 0.0) / span);
    const int tx1 = (int)SDL_ceil(SDL_min((sx1 - left) / c->zoom, (double)dw) / span);
    const int ty1 = (int)SDL_ceil(SDL_min((sy1 - top) / c->zoom, (double)dh) / span);
    const uint64_t deadline = SDL_GetTicksNS() + FRAME_BUDGET_NS;
    const SDL_ScaleMode mode = c->zoom >= 2.0 ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR;
    bool pending = false;
    for (int ty = ty0; ty < ty1; ty++) {
        for (int tx = tx0; tx < tx1; tx++) {
            slot *s = find(c, level, tx, ty, true);
            if (!s) continue;                            /* more tiles than slots */
            s->frame = c->frame;
            if (!refresh(c, d, s, deadline)) pending = true;
            if (s->empty) continue;
            /* Round shared edges the same way so tiles neither gap nor overlap. */
            const double x0 = tx * span, y0 = ty * span;
            const double x1 = SDL_min(x0 + span, (double)dw), y1 = SDL_min(y0 + span, (double)dh);
            const double px0 = SDL_round(left + x0 * c->zoom), py0 = SDL_round(top + y0 * c->zoom);
            const double px1 = SDL_round(left + x1 * c->zoom), py1 = SDL_round(top + y1 * c->zoom);
            const SDL_FRect src = { 0, 0, (float)((x1 - x0) * IE_TILE_SIZE / span), (float)((y1 - y0) * IE_TILE_SIZE / span) };
            const SDL_FRect dst = { (float)px0, (float)py0, (float)(px1 - px0), (float)(py1 - py0) };
            if (dst.w <= 0 || dst.h <= 0) continue;
            SDL_SetTextureScaleMode(s->tex, mode);
            SDL_RenderTexture(c->r, s->tex, &src, &dst);
        }
    }
    SDL_SetRenderClipRect(c->r, NULL);
    return pending;
}
