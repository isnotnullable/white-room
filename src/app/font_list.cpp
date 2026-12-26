/* SPDX-License-Identifier: MIT */
#include "font_list.h"

#include "fonts.h"
#include "ie/ie_font.h"
#include "imgui.h"

/* A name as a picture. Fonts are read from disk for this, so it is done only
 * for what is in view, and for a few of them in each frame. */
struct Row {
    bool used, bad;       /* bad: not a font that we can draw */
    bool plain;           /* the name is not readable in this font: the picture is a sample of it */
    int font, w, h, seen; /* seen: the last frame that showed it */
    SDL_Texture *tex;
};

/* The characters of the font under the pointer. */
struct Sheet {
    bool on, bad;
    int font, count, first; /* first: of the page in the picture */
    uint32_t *chars;
    SDL_Texture *tex;
    int cols, rows, cell, drawn, w, h;
};

static struct {
    Row rows[96];
    Sheet sheet;
    bool busy;
    Uint64 since; /* start of this frame's work */
    int frame;
} g;

static const uint8_t *bytes(int font, size_t *len, int *index) {
    if (font >= 0) return fonts_peek(font, len, index);
    const ImVector<ImFontConfig> &src = ImGui::GetIO().Fonts->Sources;
    if (src.Size == 0 || !src[0].FontData) return NULL;
    *len = (size_t)src[0].FontDataSize;
    *index = (int)src[0].FontNo;
    return (const uint8_t *)src[0].FontData;
}

static ie_font *open_font(int font) {
    size_t len = 0;
    int index = 0;
    const uint8_t *p = bytes(font, &len, &index);
    return p ? ie_font_open(p, len, index) : NULL;
}

/* White, with the coverage as alpha, so that it takes any text colour. */
static SDL_Texture *upload(SDL_Renderer *ren, const uint8_t *cov, int w, int h) {
    SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    uint8_t *px = t ? (uint8_t *)SDL_malloc((size_t)w * (size_t)h * 4) : NULL;
    bool ok = false;
    if (px) {
        SDL_memset(px, 255, (size_t)w * (size_t)h * 4);
        for (size_t i = 0, n = (size_t)w * (size_t)h; i < n; i++) px[i * 4 + 3] = cov[i];
        ok = SDL_UpdateTexture(t, NULL, px, w * 4) && SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    }
    SDL_free(px);
    if (!ok) {
        SDL_DestroyTexture(t);
        t = NULL;
    }
    return t;
}

static void put(ImDrawList *dl, SDL_Texture *t, ImVec2 at, int w, int h, float density, ImU32 colour) {
    /* On whole pixels, or it blurs. */
    at.x = SDL_roundf(at.x * density) / density;
    at.y = SDL_roundf(at.y * density) / density;
    dl->AddImage((ImTextureID)(intptr_t)t, at, ImVec2(at.x + (float)w / density, at.y + (float)h / density),
                 ImVec2(0, 0), ImVec2(1, 1), colour);
}

static const char *name_of(int font) { return font >= 0 ? fonts_name(font) : "Built in"; }

static void draw_row(SDL_Renderer *ren, Row *r, float size) {
    uint8_t *cov = (uint8_t *)SDL_calloc((size_t)r->w, (size_t)r->h);
    ie_font *f = open_font(r->font);
    r->bad = !f || !cov;
    if (!r->bad) {
        char some[64] = "";
        const char *text = name_of(r->font);
        r->plain = !ie_font_can_write(f, text);
        if (r->plain) {
            uint32_t c[12];
            const size_t n = SDL_min(ie_font_chars(f, c, SDL_arraysize(c)), SDL_arraysize(c));
            char *p = some;
            for (size_t i = 0; i < n; i++) p = SDL_UCS4ToUTF8(c[i], p);
            *p = 0;
            text = some;
            r->bad = n == 0;
        }
        /* A little room on the left, for letters that reach back. */
        const float end = r->bad ? 0 : ie_font_line(f, size, text, size * 0.15f, cov, r->w, r->h, r->w);
        if (!r->plain && end > (float)r->w) { /* a long name: smaller, down to a point */
            SDL_memset(cov, 0, (size_t)r->w * (size_t)r->h);
            ie_font_line(f, size * SDL_max(0.6f, (float)r->w / (end + 2)), text, size * 0.15f, cov, r->w, r->h, r->w);
        }
        if (!r->bad) r->tex = upload(ren, cov, r->w, r->h);
    }
    ie_font_close(f);
    SDL_free(cov);
}

/* The picture of a name, or NULL when it has to wait for a later frame. */
static Row *row_for(SDL_Renderer *ren, int font, int w, int h, float size) {
    Row *old = NULL;
    for (Row &r : g.rows) {
        if (r.used && r.font == font && r.w == w && r.h == h) {
            r.seen = g.frame;
            return &r;
        }
        if (r.used && r.seen >= g.frame - 1) continue; /* may be in a draw list */
        if (!old || (old->used && (!r.used || r.seen < old->seen))) old = &r;
    }
    if (!old || SDL_GetTicksNS() - g.since > 8 * SDL_NS_PER_MS) {
        g.busy = g.busy || old;
        return NULL;
    }
    SDL_DestroyTexture(old->tex);
    SDL_zerop(old);
    old->used = true;
    old->font = font;
    old->w = w;
    old->h = h;
    old->seen = g.frame;
    draw_row(ren, old, size);
    return old;
}

static void sheet_drop(void) {
    SDL_DestroyTexture(g.sheet.tex);
    SDL_free(g.sheet.chars);
    SDL_zero(g.sheet);
}

static void sheet_open(int font) {
    Sheet *s = &g.sheet;
    if (s->on && s->font == font) return;
    sheet_drop();
    s->on = true;
    s->font = font;
    ie_font *f = open_font(font);
    const size_t n = f ? ie_font_chars(f, NULL, 0) : 0;
    s->chars = n ? (uint32_t *)SDL_malloc(n * sizeof *s->chars) : NULL;
    if (s->chars) s->count = (int)ie_font_chars(f, s->chars, n);
    s->bad = !s->chars;
    ie_font_close(f);
}

static void sheet_draw(SDL_Renderer *ren, int cols, int rows, int cell) {
    Sheet *s = &g.sheet;
    if (s->tex && s->cols == cols && s->rows == rows && s->cell == cell && s->drawn == s->first) return;
    SDL_DestroyTexture(s->tex);
    s->tex = NULL;
    s->cols = cols;
    s->rows = rows;
    s->cell = cell;
    s->drawn = s->first;
    const int n = SDL_min(s->count - s->first, cols * rows);
    s->w = cols * cell;
    s->h = (n + cols - 1) / cols * cell;
    uint8_t *cov = (uint8_t *)SDL_calloc((size_t)s->w, (size_t)s->h);
    ie_font *f = cov ? open_font(s->font) : NULL;
    const int pad = SDL_max(1, cell / 16), in = cell - pad * 2;
    for (int i = 0; f && i < n; i++)
        ie_font_cell(f, (float)cell * 0.66f, s->chars[s->first + i],
                     cov + (size_t)(i / cols * cell + pad) * (size_t)s->w + (size_t)(i % cols * cell + pad), in, in,
                     s->w);
    if (f) s->tex = upload(ren, cov, s->w, s->h);
    ie_font_close(f);
    SDL_free(cov);
}

/* All characters of a font, beside the list at `min`..`max`. */
static void sheet_show(SDL_Renderer *ren, float density, int font, ImVec2 min, ImVec2 max) {
    Sheet *s = &g.sheet;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImGuiStyle &st = ImGui::GetStyle();
    const float em = ImGui::GetFontSize(), gap = st.ItemSpacing.x;
    const float left = min.x - vp->WorkPos.x, right = vp->WorkPos.x + vp->WorkSize.x - max.x;
    const bool on_left = left >= right;
    sheet_open(font);

    const int cell = SDL_max(8, (int)SDL_roundf(em * 3.0f * density));
    const float side = (float)cell / density;
    const float wide = SDL_min((on_left ? left : right) - gap * 2, em * 52.0f) - st.WindowPadding.x * 2;
    const float high = vp->WorkSize.y - gap * 2 - st.WindowPadding.y * 2 - ImGui::GetTextLineHeightWithSpacing() * 2 -
                       st.ItemSpacing.y;
    const int cols = SDL_max(1, (int)(wide / side)), rows = SDL_max(1, (int)(high / side)), page = cols * rows;
    if (s->count > page) {
        /* Dear ImGui turns the wheel sideways while Shift is down. */
        const ImGuiIO &io = ImGui::GetIO();
        const float turn = io.KeyShift ? io.MouseWheel + io.MouseWheelH : 0.0f;
        const int last = (s->count - 1) / page * page;
        s->first = s->first / page * page;
        if (turn < 0) s->first = SDL_min(s->first + page, last);
        if (turn > 0) s->first = SDL_max(s->first - page, 0);
    } else
        s->first = 0;
    if (!s->bad) sheet_draw(ren, cols, rows, cell);

    ImGui::SetNextWindowPos(ImVec2(on_left ? min.x - gap : max.x + gap, vp->WorkPos.y + gap), ImGuiCond_Always,
                            ImVec2(on_left ? 1.0f : 0.0f, 0.0f));
    if (!ImGui::BeginTooltip()) return;
    ImGui::TextUnformatted(name_of(font));
    if (s->bad || !s->tex)
        ImGui::TextDisabled("The editor cannot draw this font.");
    else {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2((float)s->w / density, (float)s->h / density));
        put(ImGui::GetWindowDrawList(), s->tex, at, s->w, s->h, density, ImGui::GetColorU32(ImGuiCol_Text));
        if (s->count > page)
            ImGui::TextDisabled("%d to %d of %d characters. Shift + mouse wheel shows the rest.", s->first + 1,
                                SDL_min(s->first + page, s->count), s->count);
        else
            ImGui::TextDisabled(s->count == 1 ? "1 character" : "%d characters", s->count);
    }
    ImGui::EndTooltip();
}

/* A name in its own font inside a box, or plain while there is no picture yet. */
static void name_in(SDL_Renderer *ren, float density, int font, ImVec2 min, ImVec2 max, int w, int h, float size) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 colour = ImGui::GetColorU32(ImGuiCol_Text);
    const float pad = ImGui::GetStyle().FramePadding.x, mid = (min.y + max.y) * 0.5f;
    const Row *r = font >= 0 ? row_for(ren, font, w, h, size) : NULL;
    const char *name = name_of(font);
    dl->PushClipRect(min, max, true);
    float x = min.x + pad;
    if (!r || !r->tex || r->plain) {
        dl->AddText(ImVec2(x, mid - ImGui::GetFontSize() * 0.5f),
                    r && r->bad ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : colour, name);
        x += ImGui::CalcTextSize(name).x + pad;
    } else
        x -= size * 0.15f / density;
    if (r && r->tex) put(dl, r->tex, ImVec2(x, mid - (float)h * 0.5f / density), w, h, density, colour);
    dl->PopClipRect();
}

bool font_list(SDL_Renderer *ren, float density, int *font) {
    bool changed = false;
    g.busy = false;
    g.since = SDL_GetTicksNS();
    g.frame = ImGui::GetFrameCount();
    const float em = ImGui::GetFontSize(), tall = SDL_roundf(em * 2.0f), wide = em * 24.0f;
    const float size = em * 1.35f * density;
    const ImGuiStyle &st = ImGui::GetStyle();
    const int w = (int)SDL_ceilf((wide - st.WindowPadding.x * 2 - st.ScrollbarSize - st.FramePadding.x) * density),
              h = (int)(tall * density);

    /* Tall enough for the larger letters. */
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, SDL_floorf(em * 0.42f)));
    ImGui::SetNextItemWidth(-1);
    const ImVec2 at = ImGui::GetCursorScreenPos(), box(ImGui::CalcItemWidth(), ImGui::GetFrameHeight());
    ImGui::SetNextWindowSizeConstraints(ImVec2(wide, 0), ImVec2(wide, tall * 12.0f));
    const bool open = ImGui::BeginCombo("##font", "");
    ImGui::PopStyleVar();
    if (open) {
        static char filter[64];
        const bool opened = ImGui::IsWindowAppearing();
        if (opened) filter[0] = 0;
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search fonts", filter, sizeof filter);
        const ImVec2 list = ImGui::GetWindowPos(),
                     end(list.x + ImGui::GetWindowSize().x, list.y + ImGui::GetWindowSize().y);
        int over = -2;
        for (int i = -1; i < fonts_count(); i++) {
            if (filter[0] && !SDL_strcasestr(name_of(i), filter)) continue;
            ImGui::PushID(i);
            if (ImGui::Selectable("##name", i == *font, 0, ImVec2(0, tall))) {
                *font = i;
                changed = true;
            }
            if (opened && i == *font) ImGui::SetScrollHereY();
            if (ImGui::IsItemVisible())
                name_in(ren, density, i, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), w, h, size);
            if (ImGui::IsItemHovered()) over = i;
            ImGui::PopID();
        }
        if (over != -2) sheet_show(ren, density, over, list, end);
        ImGui::EndCombo();
    } else
        sheet_drop();
    /* On top of the closed list, left of its arrow. */
    name_in(ren, density, *font, at, ImVec2(at.x + box.x - box.y, at.y + box.y), w, h, size);
    if (!g.sheet.on) fonts_peek_done();
    return changed;
}

bool font_list_busy(void) {
    const bool b = g.busy;
    g.busy = false;
    return b;
}

void font_list_forget(void) {
    for (Row &r : g.rows) SDL_DestroyTexture(r.tex);
    SDL_zeroa(g.rows);
    sheet_drop();
}
