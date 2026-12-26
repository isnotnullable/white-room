/* SPDX-License-Identifier: MIT */
#include "shape_ui.h"

#include "theme.h"

enum { KIND_RECT, KIND_ELLIPSE, KIND_POLYGON, KIND_STAR, KIND_LINE };
enum Grab { GRAB_NONE, GRAB_BOX, GRAB_NEW, GRAB_ANCHOR, GRAB_IN, GRAB_OUT };

struct ShapeUi {
    ie_shape_style style; /* what the options show: of the shape in hand, else `next` */
    ie_shape_style next;  /* for new shapes, as last chosen */
    int kind, sides;
    float radius, inner;

    ie_anchor a[IE_SHAPE_MAX_ANCHORS]; /* of the shape being made or changed */
    int n;
    Grab grab;
    int picked;    /* the anchor last taken hold of, or -1 */
    bool drawing;  /* the pen is adding to a path */
    bool closing;  /* the press was on the first point */
    bool dirty;    /* the drag moved on since the shape was last drawn */
    bool far;      /* the drag went somewhere */
    int layer;     /* of the shape being made, -1 before there is one */
    double x0, y0; /* where the drag began */

    /* What the options were last read from. */
    const ie_doc *seen_doc;
    const ie_shape *seen;
    int seen_layer;
    bool changing; /* a preview of a style change is open */
};

static uint8_t to_byte(float v) { return (uint8_t)(SDL_clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }
static void say(const EdHost *h, const char *text) { SDL_strlcpy(h->status, text, h->status_cap); }

ShapeUi *shape_new(void) {
    ShapeUi *s = (ShapeUi *)SDL_calloc(1, sizeof *s);
    if (!s) return NULL;
    s->next.fill = true;
    s->next.stroke_rgba[3] = 255;
    s->next.fill_rgba[3] = 255;
    s->next.width = 4;
    s->style = s->next;
    s->sides = 5;
    s->inner = 0.45f;
    shape_reset(s);
    return s;
}

void shape_free(ShapeUi *s) { SDL_free(s); }

void shape_reset(ShapeUi *s) {
    s->grab = GRAB_NONE;
    s->drawing = s->changing = s->dirty = false;
    s->n = 0;
    s->picked = s->layer = s->seen_layer = -1;
    s->seen = NULL;
    s->seen_doc = NULL;
}

bool shape_pending(const ShapeUi *s) { return s->drawing || s->grab != GRAB_NONE; }

/* The options now speak of layer `layer` as it is. */
static void remember(ShapeUi *s, const EdHost *h) {
    s->seen_doc = h->doc;
    s->seen_layer = ie_doc_active(h->doc);
    s->seen = ie_doc_shape(h->doc, s->seen_layer);
    /* A path on the way may look like a line only because it is short so far. */
    s->style = s->seen && !s->drawing ? s->seen->style : s->next;
}

static void set_colour(ie_shape_style *st, const float *rgb) {
    for (int c = 0; c < 3; c++) st->fill_rgba[c] = to_byte(rgb[c]);
}

/* Show the anchors in hand with `style` on layer s->layer, or on a new one. */
static bool show(ShapeUi *s, const EdHost *h, const ie_shape_style *style) {
    const ie_shape shape = { *style, s->n, s->a };
    if (s->n < 1 || !ie_doc_preview_shape(h->doc, s->layer, &shape)) {
        say(h, "This shape cannot be drawn: it is too large.");
        return false;
    }
    if (s->layer < 0) s->layer = ie_doc_active(h->doc);
    remember(s, h);
    return true;
}

static void commit(ShapeUi *s, const EdHost *h) {
    ie_doc_commit_preview(h->doc, NULL);
    s->changing = false;
    remember(s, h);
}

/* The style of a new shape. A line, or a path with nothing inside, has only its
 * outline to be seen, in the colour that is chosen. */
static ie_shape_style new_style(const ShapeUi *s, const EdHost *h, bool line) {
    ie_shape_style st = s->next;
    set_colour(&st, h->colour);
    st.fill_rgba[3] = 255;
    if (line) {
        st.fill = false;
        st.stroke = true;
        SDL_memcpy(st.stroke_rgba, st.fill_rgba, 3);
    }
    if (!st.fill && !st.stroke) st.fill = true;
    return st;
}

static ie_shape_style drawing_style(const ShapeUi *s, const EdHost *h) {
    return new_style(s, h, s->n < 3 && !(s->n && (s->a[0].flags & IE_ANCHOR_CLOSED)));
}

/* A drag is drawn once for each picture, however often the pointer moved. */
static void flush(ShapeUi *s, const EdHost *h) {
    if (!s->dirty) return;
    s->dirty = false;
    ie_shape_style st;
    if (s->grab == GRAB_BOX)
        st = new_style(s, h, s->kind == KIND_LINE);
    else {
        const ie_shape *now = s->layer < 0 ? NULL : ie_doc_shape(h->doc, s->layer);
        st = s->drawing || !now ? drawing_style(s, h) : now->style;
    }
    show(s, h, &st);
}

static void finish_path(ShapeUi *s, const EdHost *h) {
    flush(s, h);
    s->drawing = false;
    s->grab = GRAB_NONE;
    s->picked = -1;
    if (s->layer >= 0) commit(s, h);
}

static void add_anchor(ShapeUi *s, double x, double y, uint8_t flags) {
    const ie_anchor a = { x, y, x, y, x, y, flags };
    s->a[s->n++] = a;
}

/* Take up the path of the active layer to change it. */
static bool take(ShapeUi *s, const EdHost *h) {
    const int i = ie_doc_active(h->doc);
    const ie_shape *shape = ie_doc_shape(h->doc, i);
    if (!shape || !ie_doc_layer(h->doc, i)->visible) return false;
    SDL_memcpy(s->a, shape->anchors, (size_t)shape->n * sizeof *s->a);
    s->n = shape->n;
    s->layer = i;
    return true;
}

static bool within(double x, double y, double px, double py, double reach) {
    return SDL_fabs(x - px) <= reach && SDL_fabs(y - py) <= reach;
}

static void toggle_smooth(ShapeUi *s, int i) {
    ie_anchor *a = &s->a[i];
    if (a->in_x != a->x || a->in_y != a->y || a->out_x != a->x || a->out_y != a->y) {
        a->in_x = a->out_x = a->x;
        a->in_y = a->out_y = a->y;
        a->flags &= (uint8_t)~IE_ANCHOR_SMOOTH;
        return;
    }
    /* Handles along the line from the anchor before to the one after. */
    int before = -1;
    for (int k = 0; k < s->n; k++)
        if (ie_path_next(s->a, s->n, k) == i) before = k;
    const int after = ie_path_next(s->a, s->n, i);
    const ie_anchor *p = before < 0 ? a : &s->a[before], *q = after < 0 ? a : &s->a[after];
    const double dx = (q->x - p->x) / 6, dy = (q->y - p->y) / 6;
    a->in_x = a->x - dx;
    a->in_y = a->y - dy;
    a->out_x = a->x + dx;
    a->out_y = a->y + dy;
    a->flags |= IE_ANCHOR_SMOOTH;
}

/* A press of the pen on the path of the active layer. */
static bool edit_press(ShapeUi *s, const EdHost *h, double x, double y, double reach, SDL_Keymod mod) {
    const int was = s->layer;
    if (!take(s, h)) return false;
    if (was != s->layer || s->picked >= s->n) s->picked = -1;
    if (s->picked >= 0) { /* the handles of the picked anchor come first */
        const ie_anchor *a = &s->a[s->picked];
        if ((a->out_x != a->x || a->out_y != a->y) && within(x, y, a->out_x, a->out_y, reach)) s->grab = GRAB_OUT;
        if ((a->in_x != a->x || a->in_y != a->y) && within(x, y, a->in_x, a->in_y, reach)) s->grab = GRAB_IN;
        if (s->grab != GRAB_NONE) return true;
    }
    for (int i = s->n - 1; i >= 0; i--)
        if (within(x, y, s->a[i].x, s->a[i].y, reach)) {
            s->picked = i;
            if (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
                const ie_shape_style st = ie_doc_shape(h->doc, s->layer)->style;
                toggle_smooth(s, i);
                if (show(s, h, &st)) commit(s, h);
            } else
                s->grab = GRAB_ANCHOR;
            return true;
        }
    int i;
    double t;
    if (ie_path_nearest(s->a, s->n, x, y, &i, &t) <= reach && s->n < IE_SHAPE_MAX_ANCHORS &&
        ie_path_split(s->a, &s->n, i, t)) {
        const ie_shape_style st = ie_doc_shape(h->doc, s->layer)->style;
        s->picked = i + 1;
        s->grab = GRAB_ANCHOR;
        show(s, h, &st);
        return true;
    }
    return false;
}

void shape_press(ShapeUi *s, const EdHost *h, bool pen, double x, double y, double reach, SDL_Keymod mod) {
    s->x0 = x;
    s->y0 = y;
    s->far = false;
    if (ie_doc_mode(h->doc) == IE_CANVAS_INFINITE) {
        say(h, ED_NEEDS_SIZE);
        return;
    }
    if (!pen) {
        ie_doc_commit_preview(h->doc, NULL);
        s->grab = GRAB_BOX;
        s->layer = -1;
        s->n = 0;
        s->picked = -1;
        return;
    }
    if (s->drawing) {
        s->closing = s->n > 1 && within(x, y, s->a[0].x, s->a[0].y, reach);
        if (s->closing) {
            s->a[0].flags |= IE_ANCHOR_CLOSED;
            s->picked = 0;
        } else {
            if (s->n >= IE_SHAPE_MAX_ANCHORS) return;
            add_anchor(s, x, y, 0);
            s->picked = s->n - 1;
        }
        s->grab = GRAB_NEW;
    } else {
        ie_doc_commit_preview(h->doc, NULL);
        if (edit_press(s, h, x, y, reach, mod)) return;
        s->drawing = true;
        s->closing = false;
        s->layer = -1;
        s->n = 0;
        add_anchor(s, x, y, IE_ANCHOR_MOVE);
        s->picked = 0;
        s->grab = GRAB_NEW;
    }
    if (s->n > 1) {
        const ie_shape_style st = drawing_style(s, h);
        show(s, h, &st);
    }
}

/* The shape of the Shape tool dragged from (x0, y0) to (x, y). */
static void box_shape(ShapeUi *s, double x, double y, SDL_Keymod mod) {
    double x0 = SDL_round(s->x0), y0 = SDL_round(s->y0);
    x = SDL_round(x);
    y = SDL_round(y);
    const bool same = (mod & SDL_KMOD_SHIFT) != 0;
    if (s->kind == KIND_LINE) {
        if (same) { /* to the nearest eighth of a turn */
            const double len = SDL_sqrt((x - x0) * (x - x0) + (y - y0) * (y - y0)),
                         turn = SDL_round(SDL_atan2(y - y0, x - x0) / (SDL_PI_D / 4)) * (SDL_PI_D / 4);
            x = x0 + SDL_cos(turn) * len;
            y = y0 + SDL_sin(turn) * len;
        }
        s->n = x == x0 && y == y0 ? 0 : ie_path_line(s->a, IE_SHAPE_MAX_ANCHORS, x0, y0, x, y);
    } else {
        if (same) {
            const double side = SDL_max(SDL_fabs(x - x0), SDL_fabs(y - y0));
            x = x0 + (x < x0 ? -side : side);
            y = y0 + (y < y0 ? -side : side);
        }
        if (x == x0 || y == y0)
            s->n = 0;
        else if (s->kind == KIND_RECT)
            s->n = ie_path_rect(s->a, IE_SHAPE_MAX_ANCHORS, x0, y0, x, y, s->radius);
        else if (s->kind == KIND_ELLIPSE)
            s->n = ie_path_ellipse(s->a, IE_SHAPE_MAX_ANCHORS, x0, y0, x, y);
        else
            s->n = ie_path_polygon(s->a, IE_SHAPE_MAX_ANCHORS, x0, y0, x, y, s->sides,
                                   s->kind == KIND_STAR ? s->inner : 0);
    }
    if (s->n) s->dirty = true;
}

/* Put one handle at (x, y); the other stays in line with it on a smooth anchor. */
static void move_handle(ie_anchor *a, bool out, double x, double y) {
    double *hx = out ? &a->out_x : &a->in_x, *hy = out ? &a->out_y : &a->in_y;
    double *ox = out ? &a->in_x : &a->out_x, *oy = out ? &a->in_y : &a->out_y;
    *hx = x;
    *hy = y;
    if (!(a->flags & IE_ANCHOR_SMOOTH)) return;
    const double len = SDL_sqrt((x - a->x) * (x - a->x) + (y - a->y) * (y - a->y)),
                 other = SDL_sqrt((*ox - a->x) * (*ox - a->x) + (*oy - a->y) * (*oy - a->y));
    if (len < 1e-9) return;
    *ox = a->x - (x - a->x) / len * other;
    *oy = a->y - (y - a->y) / len * other;
}

void shape_motion(ShapeUi *s, const EdHost *h, double x, double y, SDL_Keymod mod) {
    (void)h;
    if (s->grab == GRAB_NONE) return;
    if (!s->far && SDL_fabs(x - s->x0) + SDL_fabs(y - s->y0) < 1.0) return;
    s->far = true;
    if (s->grab == GRAB_BOX) {
        box_shape(s, x, y, mod);
        return;
    }
    if (s->picked < 0 || s->picked >= s->n) return;
    ie_anchor *a = &s->a[s->picked];
    switch (s->grab) {
    case GRAB_NEW: { /* dragging out the handles of the new point */
        const double dx = x - s->x0, dy = y - s->y0;
        a->in_x = a->x - dx;
        a->in_y = a->y - dy;
        if (!s->closing) {
            a->out_x = a->x + dx;
            a->out_y = a->y + dy;
            a->flags |= IE_ANCHOR_SMOOTH;
        }
        break;
    }
    case GRAB_ANCHOR: {
        const double dx = SDL_round(x - a->x), dy = SDL_round(y - a->y);
        if (!dx && !dy) return;
        a->x += dx;
        a->y += dy;
        a->in_x += dx;
        a->in_y += dy;
        a->out_x += dx;
        a->out_y += dy;
        break;
    }
    case GRAB_IN:
    case GRAB_OUT:
        if (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) a->flags &= (uint8_t)~IE_ANCHOR_SMOOTH; /* bend one side only */
        move_handle(a, s->grab == GRAB_OUT, x, y);
        break;
    default: break;
    }
    if (s->n > 1) s->dirty = true;
}

void shape_release(ShapeUi *s, const EdHost *h) {
    const Grab was = s->grab;
    flush(s, h);
    s->grab = GRAB_NONE;
    if (was == GRAB_NONE) return;
    if (was == GRAB_BOX) {
        if (s->layer >= 0) commit(s, h);
    } else if (s->drawing) {
        if (s->closing) finish_path(s, h);
    } else if (s->layer >= 0)
        commit(s, h);
}

void shape_settle(ShapeUi *s, const EdHost *h) {
    if (s->drawing)
        finish_path(s, h);
    else if (s->grab != GRAB_NONE)
        shape_release(s, h);
    if (s->changing) commit(s, h);
}

bool shape_abort(ShapeUi *s, const EdHost *h) {
    if (s->grab == GRAB_BOX) {
        s->grab = GRAB_NONE;
        s->dirty = false;
        if (s->layer >= 0) {
            commit(s, h);
            ie_doc_undo(h->doc);
        }
        return true;
    }
    if (!shape_pending(s)) return false;
    shape_settle(s, h);
    return true;
}

static void remove_picked(ShapeUi *s, const EdHost *h) {
    const ie_shape_style st = ie_doc_shape(h->doc, s->layer)->style;
    ie_path_remove(s->a, &s->n, s->picked);
    s->picked = -1;
    if (s->n < 2) {
        if (ie_doc_layer_count(h->doc) > 1) ie_doc_delete_layer(h->doc, s->layer);
        return;
    }
    if (show(s, h, &st)) commit(s, h);
}

bool shape_key(ShapeUi *s, const EdHost *h, SDL_Keycode key) {
    if (s->grab != GRAB_NONE) return true;
    const bool enter = key == SDLK_RETURN || key == SDLK_KP_ENTER, back = key == SDLK_BACKSPACE || key == SDLK_DELETE;
    if (s->drawing) {
        if (enter) {
            finish_path(s, h);
            return true;
        }
        if (!back) return false;
        if (s->n <= 2) { /* nothing left worth a layer */
            if (s->layer >= 0) {
                commit(s, h);
                ie_doc_undo(h->doc);
            }
            s->drawing = false;
            s->n = 0;
            s->picked = -1;
        } else {
            s->n--;
            s->picked = s->n - 1;
            const ie_shape_style st = drawing_style(s, h);
            show(s, h, &st);
        }
        return true;
    }
    if (back && s->picked >= 0 && s->layer == ie_doc_active(h->doc) && take(s, h) && s->picked < s->n) {
        remove_picked(s, h);
        return true;
    }
    return false;
}

void shape_update(ShapeUi *s, const EdHost *h, bool idle) {
    flush(s, h);
    ie_doc *d = h->doc;
    const int a = ie_doc_active(d);
    const ie_shape *shape = ie_doc_shape(d, a);
    if (s->drawing) {
        /* The layer was taken away, or another one chosen. */
        if (s->layer >= 0 && (a != s->layer || !shape)) {
            s->drawing = false;
            s->grab = GRAB_NONE;
            s->picked = -1;
        } else if (s->layer >= 0 && s->grab == GRAB_NONE && idle) { /* options or colour changed on the way */
            const ie_shape_style st = drawing_style(s, h);
            if (SDL_memcmp(&st, &shape->style, sizeof st)) show(s, h, &st);
        }
        return;
    }
    if (s->grab != GRAB_NONE) return;
    if (s->seen_doc != d || s->seen_layer != a || s->seen != shape) {
        /* Another layer, or this one changed: the options show what it has. */
        if (s->seen_layer != a || s->seen_doc != d) {
            s->picked = -1;
            s->layer = -1;
        }
        s->changing = false;
        remember(s, h);
        return;
    }
    if (!shape || !idle) return;
    if (SDL_memcmp(&s->style, &shape->style, sizeof s->style) && take(s, h)) {
        const ie_shape_style st = s->style;
        if (show(s, h, &st)) s->changing = true;
    }
    if (s->changing && !ImGui::IsAnyMouseDown()) commit(s, h);
}

void shape_options(ShapeUi *s, const EdHost *h, bool pen) {
    if (ie_doc_mode(h->doc) == IE_CANVAS_INFINITE) {
        ImGui::TextWrapped("%s", ED_NEEDS_SIZE);
        return;
    }
    ie_shape_style *st = &s->style;
    const ie_shape_style was = s->style;
    if (!pen) {
        ImGui::Combo("Shape", &s->kind, "Rectangle\0Ellipse\0Polygon\0Star\0Line\0");
        if (s->kind == KIND_RECT)
            ImGui::SliderFloat("Corners", &s->radius, 0, 500, "%.0f px",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if (s->kind == KIND_POLYGON || s->kind == KIND_STAR)
            ImGui::SliderInt(s->kind == KIND_STAR ? "Points" : "Sides", &s->sides, 3, 40, "%d",
                             ImGuiSliderFlags_AlwaysClamp);
        if (s->kind == KIND_STAR) ImGui::SliderFloat("Depth", &s->inner, 0.05f, 0.95f, "%.2f");
    }
    ImGui::Checkbox("Fill", &st->fill);
    ImGui::SetItemTooltip("New shapes are filled with the colour chosen above");
    ImGui::SameLine();
    ImGui::Checkbox("Outline", &st->stroke);
    if (st->fill && !s->drawing && ie_doc_shape(h->doc, ie_doc_active(h->doc))) { /* of the shape in hand */
        float c[4];
        for (int i = 0; i < 4; i++) c[i] = (float)st->fill_rgba[i] / 255.0f;
        if (ImGui::ColorEdit4("Fill colour", c,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar |
                                  ImGuiColorEditFlags_AlphaPreviewHalf))
            for (int i = 0; i < 4; i++) st->fill_rgba[i] = to_byte(c[i]);
    }
    if (st->fill) ImGui::Checkbox("Parts inside make holes", &st->even_odd);
    if (st->stroke) {
        float c[4];
        for (int i = 0; i < 4; i++) c[i] = (float)st->stroke_rgba[i] / 255.0f;
        if (ImGui::ColorEdit4("Outline colour", c,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar |
                                  ImGuiColorEditFlags_AlphaPreviewHalf))
            for (int i = 0; i < 4; i++) st->stroke_rgba[i] = to_byte(c[i]);
        ImGui::SliderFloat("Width", &st->width, 0.5f, 500, "%.1f px",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Dash", &st->dash, 0, 200, st->dash < 0.5f ? "none" : "%.0f px",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if (st->dash >= 0.5f)
            ImGui::SliderFloat("Gap", &st->gap, 0, 200, st->gap < 0.5f ? "as the dash" : "%.0f px",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::Combo("Ends", &st->cap, "Flat\0Round\0Square\0");
        ImGui::Combo("Corners##join", &st->join, "Sharp\0Round\0Cut off\0");
    }
    if (SDL_memcmp(&was, st, sizeof was)) s->next = *st; /* new shapes look like the last choice */
    if (!pen)
        ImGui::TextWrapped("Drag to draw a shape. Shift keeps the sides equal. The Pen tool changes its points.");
    else if (s->drawing) {
        ImGui::TextWrapped("Click for corners, drag for curves. Click the first point to close the path. "
                           "Backspace takes a point back.");
        if (theme_primary("Done", ImVec2(0, 0))) finish_path(s, h);
    } else if (ie_doc_shape(h->doc, ie_doc_active(h->doc)))
        ImGui::TextWrapped("Drag points and handles. Click the path to add a point, Delete removes it. " KEY_CTRL
                           "+click turns a corner into a curve and back.");
    else
        ImGui::TextWrapped("Click to start a path, drag to make it curve.");
}

static void line2(ImDrawList *dl, ImVec2 p, ImVec2 q) {
    dl->AddLine(p, q, IM_COL32(0, 0, 0, 150), 3.0f);
    dl->AddLine(p, q, IM_COL32(255, 255, 255, 220), 1.0f);
}

static void dot(ImDrawList *dl, ImVec2 p, float r, bool square, bool picked) {
    const ImU32 in = picked ? IM_COL32(60, 130, 230, 255) : IM_COL32(255, 255, 255, 255);
    if (square) {
        dl->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), in);
        dl->AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(0, 0, 0, 200));
    } else {
        dl->AddCircleFilled(p, r * 0.9f, in);
        dl->AddCircle(p, r * 0.9f, IM_COL32(0, 0, 0, 200));
    }
}

void shape_overlay(ShapeUi *s, const EdHost *h, bool pen, ImDrawList *dl, ShapeToWin to_win, const void *ctx, float mx,
                   float my) {
    if (!pen) return; /* the shape itself is the preview */
    const ie_anchor *a = s->a;
    int n = s->n;
    if (!s->drawing && s->grab == GRAB_NONE) {
        const int i = ie_doc_active(h->doc);
        const ie_shape *shape = ie_doc_shape(h->doc, i);
        if (!shape || !ie_doc_layer(h->doc, i)->visible) return;
        a = shape->anchors;
        n = shape->n;
    }
    const float r = ImGui::GetFontSize() * 0.28f;
    for (int i = 0; i < n; i++) {
        const int j = ie_path_next(a, n, i);
        if (j < 0) continue;
        const ImVec2 p0 = to_win(ctx, a[i].x, a[i].y), p1 = to_win(ctx, a[i].out_x, a[i].out_y),
                     p2 = to_win(ctx, a[j].in_x, a[j].in_y), p3 = to_win(ctx, a[j].x, a[j].y);
        dl->AddBezierCubic(p0, p1, p2, p3, IM_COL32(0, 0, 0, 150), 3.0f);
        dl->AddBezierCubic(p0, p1, p2, p3, IM_COL32(60, 130, 230, 255), 1.0f);
    }
    if (s->drawing && s->grab == GRAB_NONE && n) { /* the piece the next click would add */
        const ImVec2 p0 = to_win(ctx, a[n - 1].x, a[n - 1].y), p1 = to_win(ctx, a[n - 1].out_x, a[n - 1].out_y);
        dl->AddBezierCubic(p0, p1, ImVec2(mx, my), ImVec2(mx, my), IM_COL32(60, 130, 230, 170), 1.0f);
    }
    if (s->picked >= 0 && s->picked < n) {
        const ie_anchor *q = &a[s->picked];
        const ImVec2 p = to_win(ctx, q->x, q->y);
        if (q->in_x != q->x || q->in_y != q->y) {
            const ImVec2 in = to_win(ctx, q->in_x, q->in_y);
            line2(dl, p, in);
            dot(dl, in, r, false, false);
        }
        if (q->out_x != q->x || q->out_y != q->y) {
            const ImVec2 out = to_win(ctx, q->out_x, q->out_y);
            line2(dl, p, out);
            dot(dl, out, r, false, false);
        }
    }
    for (int i = 0; i < n; i++) dot(dl, to_win(ctx, a[i].x, a[i].y), r, true, i == s->picked);
}
