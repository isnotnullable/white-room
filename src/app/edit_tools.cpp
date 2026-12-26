/* SPDX-License-Identifier: MIT */
#include "guides_ui.h"
#include "settings.h"
#include "edit_tools.h"
#include "shape_ui.h"

#include "ai_select.h"
#include "effects_ui.h"
#include "theme.h"
#include "print_ui.h"

#include <stdlib.h>

#include "clipboard.h"
#include "font_list.h"
#include "fonts.h"
#include "ie/ie_histogram.h"
#include "imgui.h"

enum Drag {
    DRAG_NONE,
    DRAG_SHAPE,
    DRAG_LASSO,
    DRAG_MOVE,
    DRAG_HANDLE,
    DRAG_ROTATE,
    DRAG_LINE,
    DRAG_CROP,
    DRAG_CENTRE,
    DRAG_PICK,
    DRAG_CORNER, /* a corner or side of a skewed or distorted box */
    DRAG_POINT,  /* a control point of a warp */
    DRAG_BEND,   /* the warped picture itself */
    DRAG_VECTOR, /* the Shape and Pen tools */
    DRAG_GUIDE,
    DRAG_TEXT,       /* out a box for a new text, or the corner of one */
    DRAG_TEXT_SELECT /* over the letters, to select them */
};
/* What dragging does with the transform tool. */
enum TMode { T_FREE, T_SKEW, T_DISTORT, T_PERSPECTIVE, T_WARP };
enum { GRID = 32 }; /* cells along each side of a bent preview */
enum Ask { ASK_NONE, ASK_IMAGE_SIZE, ASK_CANVAS_SIZE, ASK_GROW, ASK_SHRINK, ASK_FEATHER };

struct Vec {
    double x, y;
};

/* A transform in progress, shown as a textured quad over the canvas while the
 * pixels themselves are lifted out of the picture. */
struct Session {
    bool on;
    double x0, y0, x1, y1;      /* the lifted pixels' box */
    double tx, ty, sx, sy, deg; /* scale, turn about the centre, move */
    /* Before those, the box can take another shape: its corners (top left, top
     * right, bottom right, bottom left), or a warp's control points once bent. */
    double quad[4][2], mesh[16][2];
    bool curved;
    double unit; /* moves go in steps of this: 1, or less when zoomed in further */
    SDL_Texture *tex;
    float u, v; /* used part of the texture */
};

/* A font that a text uses, kept while it may be drawn again. */
struct TextFace {
    char name[256];
    uint8_t *data;
    size_t len;
    int index;
};

struct Editor {
    EdHost h;
    Drag drag;
    Vec from, to;         /* drag start and current point, document pixels */
    SDL_Keymod mod;       /* at the start of the drag */
    float from_x, from_y; /* the same start in window coordinates */
    Vec repeat;           /* seamless: added to positions, so that work in any repeat is in the first */
    bool far;             /* moved enough to be a drag */
    double *path;         /* lasso */
    int path_n, path_cap;

    int sel_op;
    bool square, feather_on;
    float feather;
    int tolerance;
    bool connected, whole;

    Session s, s0;         /* now, and at the start of the drag */
    int hx, hy;            /* dragged handle, -1..1 each */
    TMode tmode, dmode;    /* chosen, and of the drag going on */
    int point;             /* dragged corner 0..3, side 4..7 or control point 0..15 */
    double bend_u, bend_v; /* where the warped picture was taken hold of */
    bool keep_ratio, nearest;

    bool crop_on, crop_cut;
    int crop[4], crop0[4]; /* x0, y0, x1, y1 */

    int grad_shape;
    float grad_to[4];

    bool clone_set, clone_fixed, clone_have;
    Vec clone_src, clone_by;           /* source, and the way from the brush to it */
    int32_t clone_node, clone_by_node; /* infinite: what they count from */
    bool heal_chosen;                  /* heal from clone_src instead of looking for a place */
    float smudge, exposure;            /* strength, 0..1 */
    int tones;                         /* ie_tones */
    bool keep_colour;

    ShapeUi *shapes; /* the Shape and Pen tools */

    /* Guides and snapping. */
    ie_snap lines;                 /* what the drag going on can stick to */
    double box[4];                 /* what a move drags, before it moves */
    bool stuck_x, stuck_y;         /* it sticks to a line now, */
    double stuck_at_x, stuck_at_y; /* this one */
    ie_guide guide;                /* the dragged guide, */
    int guide_index;               /* its number, -1 for a new one */
    float last_x, last_y;          /* where the drag is, window coordinates */

    bool text_on, text_focus;
    int text_layer; /* -1 until there is something to show */
    ie_text text;
    int font;              /* index in the font list, -1 = built in, for new text */
    int sel_from, sel_to;  /* bytes of the text that is selected */
    int sel_anchor, caret; /* the selection's two ends; the caret is where typing goes */
    bool set_caret;        /* put them into the field when it next runs */
    ie_text_caret *carets; /* IE_TEXT_MAX of them, made when first needed */
    int text_wake;         /* frames still to run so that the field gets the keys */
    double clicked_at;     /* for double clicks on the text */
    int clicked_on;
    int seen_from, seen_to;  /* and what the settings were last shown for */
    uint8_t text_colour[3];  /* the colour they showed */
    char typed[IE_TEXT_MAX]; /* what the text field edits */
    bool box_new;            /* the box being dragged out is a new one */
    TextFace faces[2 * IE_TEXT_MAX_FONTS];
    int nfaces;

    Ask ask;
    int ask_dpi;
    int ask_w, ask_h, ask_anchor, ask_px;
    float ask_feather;
    bool ask_keep, ask_nearest;

    /* Outline of the selection in renderer pixels. */
    SDL_FPoint *ants, *ants_a, *ants_b;
    int ants_n, ants_cap;
    uint32_t ants_version;
    const ie_doc *ants_doc;
    int32_t ants_node;
    double ants_ox, ants_oy, ants_zoom;
    SDL_FRect ants_area;

    bool histogram_on; /* show it without an adjustment layer too */
    bool counting;     /* the histogram is behind the picture */
    int adj_part;      /* the range or channel whose sliders are shown */
    ie_histogram hist;
};

static const char *const ADJ_NAMES[IE_ADJUST_COUNT] = { "Brightness and contrast",
                                                        "Levels",
                                                        "Curves",
                                                        "Hue and saturation",
                                                        "Invert",
                                                        "Threshold",
                                                        "Posterize",
                                                        "Colour balance",
                                                        "Vibrance",
                                                        "Exposure",
                                                        "White balance",
                                                        "Black and white",
                                                        "Photo filter",
                                                        "Channel mixer",
                                                        "Selective colour",
                                                        "Gradient map" };

/* ---- helpers ---- */

static void say(Editor *e, const char *text) { SDL_strlcpy(e->h.status, text, e->h.status_cap); }

static bool endless(const Editor *e) { return ie_doc_mode(e->h.doc) == IE_CANVAS_INFINITE; }

/* While a piece of work goes on in an infinite document, positions count from
 * where the view was at its start, wherever the view goes meanwhile. A view
 * position p is at p * k + (x, y). False when that is too far away by now. */
struct Frame {
    double k, x, y;
};
static bool frame(const Editor *e, Frame *f) {
    *f = Frame{ 1, 0, 0 };
    return !endless(e) || ie_view_from(e->h.doc, ie_doc_view(e->h.doc)->node, &f->k, &f->x, &f->y);
}
static void hold(Editor *e) {
    if (endless(e)) ie_doc_hold(e->h.doc, ie_doc_frame(e->h.doc));
}
static void let_go(Editor *e) {
    if (endless(e) && e->drag == DRAG_NONE && !e->s.on && !e->text_on) ie_doc_hold(e->h.doc, -1);
}

static Vec to_doc(const Editor *e, float x, float y) {
    Vec v;
    Frame f;
    if (!frame(e, &f)) return Vec{ 1e300, 1e300 };
    canvas_to_doc(e->h.view, e->h.doc, x * e->h.density, y * e->h.density, &v.x, &v.y);
    return Vec{ v.x * f.k + f.x + e->repeat.x, v.y * f.k + f.y + e->repeat.y };
}

/* Renderer pixels per document pixel. */
static double scale_now(const Editor *e) {
    Frame f;
    return frame(e, &f) ? canvas_zoom(e->h.view, e->h.doc) / f.k : 1;
}

static ImVec2 to_win(const Editor *e, double x, double y) {
    double ox, oy;
    Frame f;
    if (!frame(e, &f)) return ImVec2(-1e6f, -1e6f);
    canvas_to_doc(e->h.view, e->h.doc, 0, 0, &ox, &oy);
    const double z = canvas_zoom(e->h.view, e->h.doc);
    x = (x - e->repeat.x - f.x) / f.k;
    y = (y - e->repeat.y - f.y) / f.k;
    return ImVec2((float)((x - ox) * z / e->h.density), (float)((y - oy) * z / e->h.density));
}

/* The step for moves: whole pixels, or half, quarter... ones when the view of
 * an infinite canvas has been zoomed in since. */
static double move_unit(const Editor *e) {
    double u = 1;
    for (double z = scale_now(e); endless(e) && z > 1.001 && u > 1e-6; z /= 2) u /= 2;
    return u;
}
static double snap(double v, double unit) { return SDL_round(v / unit) * unit; }

static uint8_t to_byte(float v) { return (uint8_t)(SDL_clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

/* ---- guides and snapping ---- */

static GuideMap guide_map(const Editor *e) {
    GuideMap m;
    const ImVec2 at = to_win(e, e->repeat.x, e->repeat.y); /* the first repeat of a seamless picture */
    m.x = at.x;
    m.y = at.y;
    m.z = scale_now(e) / e->h.density;
    m.area = e->h.area;
    m.w = ie_doc_width(e->h.doc);
    m.h = ie_doc_height(e->h.doc);
    return m;
}

/* Gather what a drag can stick to. With `moving`, the picked layers are the
 * ones being dragged, so their own edges are left out, as is `skip`. */
static void snap_begin(Editor *e, bool moving, int skip) {
    const app_settings *s = settings();
    const ie_doc *d = e->h.doc;
    ie_snap_clear(&e->lines);
    e->stuck_x = e->stuck_y = false;
    if (!s->snap || endless(e)) return;
    if (s->snap_guides && s->show_guides) {
        ie_guide g[IE_MAX_GUIDES];
        const int n = ie_doc_guides(d, g, IE_MAX_GUIDES);
        for (int i = 0; i < n; i++)
            if (e->drag != DRAG_GUIDE || i != e->guide_index) ie_snap_line(&e->lines, g[i].vertical, g[i].at);
    }
    if (s->snap_canvas) ie_snap_box(&e->lines, 0, 0, ie_doc_width(d), ie_doc_height(d));
    if (s->snap_grid && s->show_grid) e->lines.grid = (double)s->grid_size / s->grid_parts;
    if (!s->snap_layers) return;
    for (int i = 0; i < ie_doc_layer_count(d); i++) {
        const ie_layer_kind kind = ie_doc_layer_kind(d, i);
        int x0, y0, x1, y1;
        if (i == skip || kind == IE_LAYER_GROUP || kind == IE_LAYER_ADJUST || !ie_doc_layer(d, i)->visible) continue;
        if (moving && ie_doc_layer_moves(d, i)) continue;
        if (ie_doc_layer_bounds(d, i, &x0, &y0, &x1, &y1)) ie_snap_box(&e->lines, x0, y0, x1, y1);
    }
}

/* Ctrl pressed during a drag places freely. */
static bool snap_off(const Editor *e, SDL_Keymod mod) {
    return (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && !(e->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI));
}

/* How far, in document pixels, a line pulls. */
static double snap_reach(const Editor *e) { return 8.0 * e->h.density / scale_now(e); }

/* The shift along one axis that puts one of the values on a line. */
static double snap_axis(Editor *e, bool vertical, const double *v, int n) {
    double shift = 0, at = 0;
    const bool found = ie_snap_find(&e->lines, vertical, v, n, snap_reach(e), &shift, &at);
    (vertical ? e->stuck_x : e->stuck_y) = found;
    (vertical ? e->stuck_at_x : e->stuck_at_y) = at;
    return shift;
}

static Vec snap_point(Editor *e, Vec p, SDL_Keymod mod) {
    e->stuck_x = e->stuck_y = false;
    if (snap_off(e, mod)) return p;
    p.x += snap_axis(e, true, &p.x, 1);
    p.y += snap_axis(e, false, &p.y, 1);
    return p;
}

float ed_ruler_size(const Editor *e) { return endless(e) ? 0.0f : guides_ruler_size(); }

/* The number of the guide that a press at (x, y) takes hold of, or -1. */
static int guide_under(const Editor *e, float x, float y, ie_guide *out) {
    if (endless(e) || !settings()->show_guides || settings()->lock_guides) return -1;
    ie_guide g[IE_MAX_GUIDES];
    const int i = guides_at(guide_map(e), g, ie_doc_guides(e->h.doc, g, IE_MAX_GUIDES), x, y);
    if (i >= 0 && out) *out = g[i];
    return i;
}

int ed_over_guide(const Editor *e, float x, float y) {
    ie_guide g;
    if (e->drag == DRAG_GUIDE) return e->guide.vertical ? 1 : 2;
    if (e->h.tool != ED_MOVE || e->drag != DRAG_NONE || guide_under(e, x, y, &g) < 0) return 0;
    return g.vertical ? 1 : 2;
}

static void guide_begin(Editor *e, float x, float y) {
    e->drag = DRAG_GUIDE;
    e->mod = SDL_KMOD_NONE;
    e->last_x = x;
    e->last_y = y;
    snap_begin(e, false, -1);
}

bool ed_ruler_press(Editor *e, float x, float y) {
    bool top = false;
    if (ed_ruler_size(e) <= 0 || !guides_on_ruler(guide_map(e), x, y, &top)) return false;
    ie_guide g[IE_MAX_GUIDES];
    ed_settle(e);
    if (ie_doc_guides(e->h.doc, g, IE_MAX_GUIDES) >= IE_MAX_GUIDES) return true;
    if (!settings()->show_guides) guides_toggle(&settings()->show_guides);
    e->repeat = Vec{ 0, 0 };
    e->guide_index = -1;
    e->guide = ie_guide{ !top, -1 }; /* the top ruler gives horizontal ones */
    guide_begin(e, x, y);
    return true;
}

static void guide_motion(Editor *e, SDL_Keymod mod) {
    const Vec p = snap_point(e, e->to, mod);
    const bool stuck = e->guide.vertical ? e->stuck_x : e->stuck_y;
    const double at = e->guide.vertical ? p.x : p.y;
    e->guide.at = stuck ? at : SDL_round(at);
}

/* Dropped on a ruler or off the picture, the guide is gone. */
static bool guide_stays(const Editor *e) {
    const SDL_FRect &a = e->h.area;
    const int size = e->guide.vertical ? ie_doc_width(e->h.doc) : ie_doc_height(e->h.doc);
    return e->last_x >= a.x && e->last_y >= a.y && e->last_x < a.x + a.w && e->last_y < a.y + a.h && e->guide.at >= 0 &&
           e->guide.at <= size;
}

static void guide_release(Editor *e) {
    ie_guide g[IE_MAX_GUIDES + 1];
    int n = ie_doc_guides(e->h.doc, g, IE_MAX_GUIDES);
    const int i = e->guide_index;
    const bool stays = guide_stays(e);
    const char *label = i < 0 ? "Add guide" : stays ? "Move guide" : "Remove guide";
    if (i < 0) {
        if (!stays) return;
        g[n++] = e->guide;
    } else if (i < n) {
        if (stays)
            g[i] = e->guide;
        else
            SDL_memmove(g + i, g + i + 1, (size_t)(--n - i) * sizeof *g);
    }
    if (!ie_doc_set_guides(e->h.doc, g, n, label)) say(e, "The guide could not be changed.");
}

/* Why an operation that worked on whole areas failed. */
static void say_failed(Editor *e, const char *what) {
    char t[200];
    SDL_snprintf(t, sizeof t,
                 endless(e) ? "%s failed: the area is too large at this zoom. Zoom out and try again."
                            : "%s failed: out of memory.",
                 what);
    say(e, t);
}

static bool finite_vec(Vec v) { return SDL_fabs(v.x) < 1e6 && SDL_fabs(v.y) < 1e6; }

const char *ed_paint_problem(const ie_doc *d) {
    const int a = ie_doc_active(d);
    const ie_layer_props *p = ie_doc_layer(d, a);
    if (!p) return "There is no layer to paint on.";
    if (!p->visible) return "The active layer is hidden. Show it or pick another layer to paint on.";
    if (ie_doc_target(d) != IE_TARGET_NONE) return NULL;
    switch (ie_doc_layer_kind(d, a)) {
    case IE_LAYER_TEXT: return "This is a text layer. Use Layer > Turn text into pixels to paint on it.";
    case IE_LAYER_SHAPE: return "This is a shape layer. Use Layer > Turn shape into pixels to paint on it.";
    case IE_LAYER_GROUP: return "A group has no pixels. Pick a layer in it, or add a mask to the group.";
    default: return "An adjustment layer has no pixels. Add a mask to it to paint where it applies.";
    }
}

/* Choose the repeat that a new piece of work at (x, y) belongs to. */
static bool shape_tool(EditTool t) { return t == ED_SHAPE || t == ED_PEN; }
static ImVec2 shape_to_win(const void *e, double x, double y) { return to_win((const Editor *)e, x, y); }

static void set_repeat(Editor *e, float x, float y) {
    e->repeat = Vec{ 0, 0 };
    if (ie_doc_mode(e->h.doc) != IE_CANVAS_WRAP) return;
    const Vec v = to_doc(e, x, y);
    if (!finite_vec(v)) return;
    const double w = ie_doc_width(e->h.doc), h = ie_doc_height(e->h.doc);
    e->repeat = Vec{ -SDL_floor(v.x / w) * w, -SDL_floor(v.y / h) * h };
}

/* ---- making and dropping ---- */

Editor *ed_new(const EdHost *host) {
    Editor *e = (Editor *)SDL_calloc(1, sizeof *e);
    if (!e) return NULL;
    e->h = *host;
    e->shapes = shape_new();
    if (!e->shapes) {
        SDL_free(e);
        return NULL;
    }
    e->tolerance = 24;
    e->connected = true;
    e->feather = 5;
    e->keep_ratio = true;
    e->crop_cut = true;
    e->smudge = 0.7f;
    e->exposure = 0.5f;
    e->keep_colour = true;
    e->grad_to[0] = e->grad_to[1] = e->grad_to[2] = e->grad_to[3] = 1.0f;
    e->text_layer = -1;
    e->font = -2; /* not chosen yet */
    e->text.size = 72;
    e->text.line = 1;
    e->ask_px = 5;
    e->ask_feather = 5;
    e->ask_keep = true;
    return e;
}

static void drop_texture(Editor *e) {
    if (e->s.tex) SDL_DestroyTexture(e->s.tex);
    e->s.tex = NULL;
}

static void drop_faces(Editor *e);

void ed_free(Editor *e) {
    ai_select_drop();
    if (!e) return;
    fx_ui_abort();
    drop_texture(e);
    shape_free(e->shapes);
    drop_faces(e);
    SDL_free(e->carets);
    SDL_free(e->path);
    clipboard_quit();
    SDL_free(e->ants);
    SDL_free(e->ants_a);
    SDL_free(e->ants_b);
    SDL_free(e);
    font_list_forget();
    fonts_quit();
}

EdHost *ed_host(Editor *e) { return &e->h; }

void ed_reset(Editor *e, ie_doc *doc) {
    drop_texture(e);
    ai_select_drop();
    e->s.on = false;
    e->drag = DRAG_NONE;
    fx_ui_abort();
    e->crop_on = e->text_on = false;
    e->text_layer = -1;
    shape_reset(e->shapes);
    e->clone_have = e->clone_set = false;
    e->ants_doc = NULL;
    e->repeat = Vec{ 0, 0 };
    SDL_zero(e->hist);
    e->counting = false;
    e->h.doc = doc;
}

bool ed_dragging(const Editor *e) { return e->drag != DRAG_NONE; }

/* ---- transform sessions ---- */

static void session_axes(const Session *s, double *c, double *n) {
    const double q = s->deg / 90.0;
    if (SDL_fabs(q - SDL_round(q)) < 1e-9) { /* exact at quarter turns */
        static const double C[4] = { 1, 0, -1, 0 }, S[4] = { 0, 1, 0, -1 };
        const int k = (((int)SDL_round(q)) % 4 + 4) % 4;
        *c = C[k];
        *n = S[k];
        return;
    }
    const double r = s->deg * SDL_PI_D / 180.0;
    *c = SDL_cos(r);
    *n = SDL_sin(r);
}

static void session_matrix(const Session *s, double m[6]) {
    double c, n;
    session_axes(s, &c, &n);
    const double cx = (s->x0 + s->x1) / 2, cy = (s->y0 + s->y1) / 2;
    m[0] = c * s->sx;
    m[1] = -n * s->sy;
    m[3] = n * s->sx;
    m[4] = c * s->sy;
    m[2] = cx + s->tx - m[0] * cx - m[1] * cy;
    m[5] = cy + s->ty - m[3] * cx - m[4] * cy;
    /* A box with an odd size turns about half a pixel. Stay on whole ones. */
    if (SDL_fabs(SDL_fabs(m[0]) + SDL_fabs(m[1]) - 1) < 1e-9 && (c == 0 || n == 0) &&
        SDL_fabs(SDL_fabs(s->sy) - 1) < 1e-9) {
        m[2] = SDL_floor(m[2] / s->unit + 0.5) * s->unit;
        m[5] = SDL_floor(m[5] / s->unit + 0.5) * s->unit;
    }
}

static Vec apply(const double m[6], double x, double y) {
    Vec v = { m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5] };
    return v;
}

static void box_corners(const Session *s, double q[4][2]) {
    q[0][0] = q[3][0] = s->x0;
    q[1][0] = q[2][0] = s->x1;
    q[0][1] = q[1][1] = s->y0;
    q[2][1] = q[3][1] = s->y1;
}

static bool session_distorted(const Session *s) {
    double q[4][2];
    box_corners(s, q);
    if (s->curved) return true;
    for (int i = 0; i < 4; i++)
        if (s->quad[i][0] != q[i][0] || s->quad[i][1] != q[i][1]) return true;
    return false;
}

/* The box with its new shape, before scale, turn and move. */
static ie_warp session_shape(const Session *s) {
    ie_warp w;
    SDL_zero(w);
    w.box[0] = s->x0;
    w.box[1] = s->y0;
    w.box[2] = s->x1;
    w.box[3] = s->y1;
    w.curved = s->curved;
    SDL_memcpy(w.p, s->curved ? s->mesh : s->quad, s->curved ? sizeof s->mesh : sizeof s->quad);
    return w;
}

/* The same as it ends up in the document. */
static ie_warp session_warp(const Session *s) {
    ie_warp w = session_shape(s);
    double m[6];
    session_matrix(s, m);
    for (int i = 0; i < (w.curved ? 16 : 4); i++) {
        const Vec v = apply(m, w.p[i][0], w.p[i][1]);
        w.p[i][0] = v.x;
        w.p[i][1] = v.y;
    }
    return w;
}

/* The control points of the shape as it is, bent or not yet. */
static void session_mesh(const Session *s, double mesh[16][2]) {
    const ie_warp w = session_shape(s);
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            if (s->curved) {
                mesh[j * 4 + i][0] = s->mesh[j * 4 + i][0];
                mesh[j * 4 + i][1] = s->mesh[j * 4 + i][1];
            } else
                ie_warp_point(&w, i / 3.0, j / 3.0, &mesh[j * 4 + i][0], &mesh[j * 4 + i][1]);
        }
}

/* The upright rectangle around the shape, which the free handles hold. */
static void frame_box(const Session *s, double b[4]) {
    const ie_warp w = session_shape(s);
    b[0] = b[2] = w.p[0][0];
    b[1] = b[3] = w.p[0][1];
    for (int i = 1; i < (w.curved ? 16 : 4); i++) {
        b[0] = SDL_min(b[0], w.p[i][0]);
        b[1] = SDL_min(b[1], w.p[i][1]);
        b[2] = SDL_max(b[2], w.p[i][0]);
        b[3] = SDL_max(b[3], w.p[i][1]);
    }
}

static bool session_begin(Editor *e, bool quiet) {
    if (e->s.on) return true;
    int x0, y0, x1, y1, w = 0, h = 0, k = 1;
    hold(e);
    if (!ie_doc_lift_begin(e->h.doc)) {
        let_go(e);
        if (!quiet) say(e, "There is nothing to move here. Pick another layer or change the selection.");
        return false;
    }
    uint8_t *px = ie_doc_lift_image(e->h.doc, 2048, &w, &h, &k);
    if (!px || !ie_doc_lift_bounds(e->h.doc, &x0, &y0, &x1, &y1)) {
        free(px);
        ie_doc_lift_end(e->h.doc);
        let_go(e);
        if (!quiet)
            say(e, endless(e) ? "This reaches too far out to move it from here. Zoom out and try again."
                              : "The layer cannot be moved: out of memory.");
        return false;
    }
    drop_texture(e);
    SDL_zero(e->s);
    e->s.tex = SDL_CreateTexture(e->h.ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (e->s.tex) {
        SDL_SetTextureBlendMode(e->s.tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(e->s.tex, k == 1 && canvas_zoom(e->h.view, e->h.doc) >= 2.0 ? SDL_SCALEMODE_NEAREST
                                                                                            : SDL_SCALEMODE_LINEAR);
        SDL_UpdateTexture(e->s.tex, NULL, px, w * 4);
    }
    free(px);
    e->s.x0 = x0;
    e->s.y0 = y0;
    e->s.x1 = x1;
    e->s.y1 = y1;
    e->s.u = (float)(x1 - x0) / (float)(w * k);
    e->s.v = (float)(y1 - y0) / (float)(h * k);
    e->s.sx = e->s.sy = e->s.unit = 1;
    box_corners(&e->s, e->s.quad);
    e->s.on = true;
    return true;
}

static bool session_changed(const Session *s) {
    return s->tx != 0 || s->ty != 0 || s->sx != 1 || s->sy != 1 || s->deg != 0 || session_distorted(s);
}

static void session_end(Editor *e, bool apply_it) {
    if (!e->s.on) return;
    double m[6];
    session_matrix(&e->s, m);
    const bool changed = session_changed(&e->s), shaped = session_distorted(&e->s);
    const ie_warp w = session_warp(&e->s);
    const ie_filter f = e->nearest ? IE_FILTER_NEAREST : IE_FILTER_SMOOTH;
    e->s.on = false;
    drop_texture(e);
    ie_doc_lift_end(e->h.doc);
    if (apply_it && changed && !(shaped ? ie_doc_warp(e->h.doc, &w, f) : ie_doc_transform(e->h.doc, m, f)))
        say(e, "The transform failed: the result is too large, too far away or has no area.");
    let_go(e);
}

/* ---- text ---- */

static const char *const BUILT_IN = "Built in";

static const char *font_name(int i) { return i >= 0 ? fonts_name(i) : BUILT_IN; }

/* The bytes of the named font. One that is not installed, or cannot be read,
 * is stood in for by the font of the user interface, which is always there. */
static ie_font_data face_of(Editor *e, const char *name) {
    ie_font_data f = { NULL, 0, 0 };
    for (int i = 0; i < e->nfaces; i++)
        if (!SDL_strcmp(e->faces[i].name, name)) {
            f.data = e->faces[i].data;
            f.len = e->faces[i].len;
            f.index = e->faces[i].index;
            return f;
        }
    const int at = SDL_strcmp(name, BUILT_IN) ? fonts_find(name) : -1;
    size_t len = 0;
    int index = 0;
    const uint8_t *p = at >= 0 ? fonts_load(at, &len, &index) : NULL;
    if (p && ie_font_ok(p, len, index) && e->nfaces < (int)SDL_arraysize(e->faces)) {
        TextFace *t = &e->faces[e->nfaces];
        t->data = (uint8_t *)SDL_malloc(len);
        if (t->data) {
            SDL_memcpy(t->data, p, len);
            SDL_strlcpy(t->name, name, sizeof t->name);
            t->len = len;
            t->index = index;
            e->nfaces++;
            f.data = t->data;
            f.len = len;
            f.index = index;
            return f;
        }
    }
    const ImVector<ImFontConfig> &src = ImGui::GetIO().Fonts->Sources;
    if (src.Size && src[0].FontData) {
        f.data = (const uint8_t *)src[0].FontData;
        f.len = (size_t)src[0].FontDataSize;
        f.index = (int)src[0].FontNo;
    }
    return f;
}

static void drop_faces(Editor *e) {
    for (int i = 0; i < e->nfaces; i++) SDL_free(e->faces[i].data);
    e->nfaces = 0;
}

/* The turn and skew of a text, the identity when it has none. */
static void text_matrix(const ie_text *t, double m[4]) {
    const bool plain = !t->m[0] && !t->m[1] && !t->m[2] && !t->m[3];
    m[0] = plain ? 1 : t->m[0];
    m[1] = plain ? 0 : t->m[1];
    m[2] = plain ? 0 : t->m[2];
    m[3] = plain ? 1 : t->m[3];
}

/* A position of the box, from its top left corner, in the document. */
static Vec box_point(const ie_text *t, double x, double y) {
    double m[4];
    text_matrix(t, m);
    return Vec{ t->x + m[0] * x + m[1] * y, t->y + m[2] * x + m[3] * y };
}

static double box_tall(const ie_text *t) { return t->box_h > 0 ? t->box_h : t->size * 1.5; }

/* The carets of the text being written; how many there are. */
static int text_carets(Editor *e) {
    if (!e->carets) e->carets = (ie_text_caret *)SDL_malloc(IE_TEXT_MAX * sizeof *e->carets);
    if (!e->carets) return 0;
    if (e->nfaces > IE_TEXT_MAX_FONTS) drop_faces(e);
    ie_font_data f[IE_TEXT_MAX_FONTS];
    const int n = 1 + e->text.nfonts;
    for (int i = 0; i < n; i++) f[i] = face_of(e, ie_text_font_name(&e->text, i));
    return ie_text_carets(&e->text, f, n, e->carets, IE_TEXT_MAX);
}

static void text_select(Editor *e, int anchor, int caret) {
    e->sel_anchor = anchor;
    e->caret = caret;
    e->sel_from = SDL_min(anchor, caret);
    e->sel_to = SDL_max(anchor, caret);
    e->set_caret = true;
    e->text_wake = 6;
}

/* How far a point is from a caret, seen as a stroke. */
static double caret_distance(const ie_text_caret *c, Vec at) {
    const double x = c->bottom[0] - c->top[0], y = c->bottom[1] - c->top[1], len = x * x + y * y;
    const double u = len > 0 ? SDL_clamp(((at.x - c->top[0]) * x + (at.y - c->top[1]) * y) / len, 0.0, 1.0) : 0;
    const double dx = at.x - c->top[0] - u * x, dy = at.y - c->top[1] - u * y;
    /* A line that is level with the point beats a caret that is only near. */
    const double along = len > 0 ? ((at.x - c->top[0]) * x + (at.y - c->top[1]) * y) / len : 0;
    const double off = along < 0 ? -along : along > 1 ? along - 1 : 0;
    return SDL_sqrt(dx * dx + dy * dy) + 4 * off * SDL_sqrt(len);
}

/* The byte of the text a click at `at` means; -1 when it is away from the text
 * being written. */
static int text_hit(Editor *e, Vec at, bool anywhere) {
    const int n = text_carets(e);
    int best = -1;
    double least = 1e30;
    for (int i = 0; i < n; i++) {
        const double d = caret_distance(&e->carets[i], at);
        if (d < least) least = d, best = i;
    }
    if (best < 0) return -1;
    if (!anywhere) {
        const ie_text_caret *c = &e->carets[best];
        const double reach = SDL_max(SDL_sqrt((c->bottom[0] - c->top[0]) * (c->bottom[0] - c->top[0]) +
                                              (c->bottom[1] - c->top[1]) * (c->bottom[1] - c->top[1])) *
                                         0.6,
                                     8.0 * e->h.density / scale_now(e));
        bool inside = least <= reach;
        if (e->text.box_w > 0 && !e->text.path_n) { /* all of a box belongs to its text */
            double m[4];
            text_matrix(&e->text, m);
            const double det = m[0] * m[3] - m[1] * m[2], x = at.x - e->text.x, y = at.y - e->text.y;
            if (det) {
                const double u = (m[3] * x - m[1] * y) / det, v = (m[0] * y - m[2] * x) / det;
                inside |= u >= 0 && v >= 0 && u <= e->text.box_w && v <= box_tall(&e->text);
            }
        }
        if (!inside) return -1;
    }
    return e->carets[best].at;
}

/* A press on the text being written: put the caret there. */
static void text_click(Editor *e, int at, bool extend) {
    const double now = ImGui::GetTime();
    const bool twice = !extend && at == e->clicked_on && now - e->clicked_at < ImGui::GetIO().MouseDoubleClickTime;
    e->clicked_at = twice ? -10 : now;
    e->clicked_on = at;
    if (twice) { /* the word */
        int a = at, b = at;
        while (a > 0 && !SDL_isspace((unsigned char)e->text.text[a - 1])) a--;
        while (e->text.text[b] && !SDL_isspace((unsigned char)e->text.text[b])) b++;
        text_select(e, a, b);
    } else
        text_select(e, extend ? e->sel_anchor : at, at);
    e->text_focus = true;
}

/* Up, down, Home and End go by the lines of the picture, not of the field. */
static int caret_move(Editor *e, int from, ImGuiKey key) {
    const int n = text_carets(e);
    int here = -1;
    for (int i = 0; i < n && here < 0; i++)
        if (e->carets[i].at >= from) here = i;
    if (here < 0) return from;
    const ie_text_caret *c = &e->carets[here];
    const int line = c->line + (key == ImGuiKey_UpArrow ? -1 : key == ImGuiKey_DownArrow ? 1 : 0);
    const Vec mid = { (c->top[0] + c->bottom[0]) / 2, (c->top[1] + c->bottom[1]) / 2 };
    int to = -1;
    double least = 1e30;
    for (int i = 0; i < n; i++) {
        const ie_text_caret *q = &e->carets[i];
        if (q->line != line) continue;
        if (key == ImGuiKey_Home) return q->at;
        const double dx = (q->top[0] + q->bottom[0]) / 2 - mid.x, dy = (q->top[1] + q->bottom[1]) / 2 - mid.y;
        const double d = key == ImGuiKey_End ? -q->at : dx * dx + dy * dy;
        if (to < 0 || d < least) least = d, to = q->at;
    }
    if (to >= 0) return to;
    return key == ImGuiKey_UpArrow ? 0 : key == ImGuiKey_DownArrow ? (int)SDL_strlen(e->text.text) : from;
}

static void text_show(Editor *e) {
    if (!e->text_on || (e->text_layer < 0 && !e->text.text[0])) return;
    if (e->nfaces > IE_TEXT_MAX_FONTS) drop_faces(e);
    ie_font_data f[IE_TEXT_MAX_FONTS];
    const int n = 1 + e->text.nfonts;
    for (int i = 0; i < n; i++) f[i] = face_of(e, ie_text_font_name(&e->text, i));
    if (!f[0].data || !ie_doc_preview_text_fonts(e->h.doc, e->text_layer, &e->text, f, n)) {
        say(e, "This text cannot be drawn with this font or size.");
        return;
    }
    if (e->text_layer < 0) e->text_layer = ie_doc_active(e->h.doc);
}

static void text_end(Editor *e) {
    if (!e->text_on) return;
    e->text_on = false;
    ie_doc_commit_preview(e->h.doc, NULL);
    if (e->text_layer >= 0 && !e->text.text[0] && ie_doc_layer_count(e->h.doc) > 1)
        ie_doc_delete_layer(e->h.doc, e->text_layer);
    e->text_layer = -1;
    let_go(e);
}

/* Show the colour of the text at the selection in the colour panel. */
static void text_colour_from(Editor *e) {
    ie_text_style s;
    ie_text_style_at(&e->text, e->sel_from, &s);
    for (int c = 0; c < 3; c++) e->h.colour[c] = (float)s.rgb[c] / 255.0f;
    SDL_memcpy(e->text_colour, s.rgb, 3);
    e->seen_from = e->sel_from;
    e->seen_to = e->sel_to;
}

/* Go on with the text on layer i. */
static void text_open(Editor *e, int i) {
    e->text = *ie_doc_text(e->h.doc, i);
    e->text_layer = i;
    for (int f = 0; f <= e->text.nfonts; f++) {
        const char *name = ie_text_font_name(&e->text, f);
        if (SDL_strcmp(name, BUILT_IN) && fonts_find(name) < 0)
            say(e, "A font of this text is not installed here. It is shown in another one.");
    }
    const int end = (int)SDL_strlen(e->text.text);
    text_select(e, end, end);
    text_colour_from(e);
    e->text_on = e->text_focus = true;
}

/* A new text at a point, styled like the last one. */
static void text_new_at(Editor *e, Vec at) {
    ie_text *t = &e->text;
    ie_text_style s;
    ie_text_style_at(t, 0, &s);
    if (e->font == -2) e->font = fonts_default();
    t->text[0] = 0;
    t->nruns = t->nfonts = t->path_n = 0;
    t->box_w = t->box_h = t->path_offset = t->baseline = 0;
    t->path_flip = false;
    SDL_zeroa(t->m);
    SDL_strlcpy(t->font, font_name(e->font), sizeof t->font);
    t->size = s.size;
    t->spacing = s.spacing;
    t->flags = s.flags;
    for (int i = 0; i < 3; i++) t->rgb[i] = e->text_colour[i] = to_byte(e->h.colour[i]);
    t->x = SDL_round(at.x);
    t->y = SDL_round(at.y);
    e->text_layer = -1;
    text_select(e, 0, 0);
    e->seen_from = e->seen_to = 0;
    e->text_on = e->text_focus = true;
}

/* A click near the outline of a shape writes along it. */
static bool text_on_path(Editor *e, Vec at) {
    const double reach = 6.0 * e->h.density / scale_now(e);
    for (int i = ie_doc_layer_count(e->h.doc) - 1; i >= 0; i--) {
        const ie_shape *sh = ie_doc_shape(e->h.doc, i);
        if (!sh || !ie_doc_layer(e->h.doc, i)->visible) continue;
        int curve = 0;
        double t = 0;
        if (ie_path_nearest(sh->anchors, sh->n, at.x, at.y, &curve, &t) > reach) continue;
        hold(e);
        text_new_at(e, at);
        e->text.align = IE_ALIGN_LEFT;
        if (ie_text_follow(&e->text, sh->anchors, sh->n, curve, t)) return true;
        say(e, "This path has too many points for text to follow.");
        return true;
    }
    return false;
}

static void text_begin(Editor *e, Vec at) {
    /* On an existing text, from the top? Its box reaches a little further than its pixels. */
    if (endless(e)) {
        const int i = ie_doc_text_at(e->h.doc, at.x, at.y, 20.0 * e->h.density / scale_now(e));
        double k, x, y;
        if (i >= 0 && ie_view_from(e->h.doc, ie_doc_text_node(e->h.doc, i), &k, &x, &y)) {
            ie_doc_set_active(e->h.doc, i);
            ie_doc_hold(e->h.doc, ie_doc_text_node(e->h.doc, i)); /* its position counts from there */
            text_open(e, i);
            const int hit = text_hit(e, at, true);
            if (hit >= 0) text_click(e, hit, false);
            e->drag = DRAG_TEXT_SELECT;
            return;
        }
    } else
        for (int i = ie_doc_layer_count(e->h.doc) - 1; i >= 0; i--) {
            const ie_text *t = ie_doc_text(e->h.doc, i);
            if (!t || !ie_doc_layer(e->h.doc, i)->visible) continue;
            ie_text_style first;
            ie_text_style_at(t, 0, &first);
            double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
            const ie_tile_store *s = ie_doc_layer_store(e->h.doc, i);
            const int tx = (int)SDL_floor(at.x / IE_TILE_SIZE), ty = (int)SDL_floor(at.y / IE_TILE_SIZE);
            const double pad = SDL_max(4.0, first.size * 0.3);
            for (int qy = ty - 1; qy <= ty + 1; qy++)
                for (int qx = tx - 1; qx <= tx + 1; qx++) {
                    const ie_tile *tile = ie_tile_store_get(s, ie_key(0, qx, qy));
                    if (!tile) continue;
                    const uint8_t *p = (const uint8_t *)ie_tile_data(tile);
                    const ie_format fmt = ie_tile_format(tile);
                    for (int y = 0; y < IE_TILE_SIZE; y++)
                        for (int x = 0; x < IE_TILE_SIZE; x++) {
                            const int i3 = (y * IE_TILE_SIZE + x) * 4 + 3;
                            if (fmt == IE_FMT_RGBA32F  ? !(((const float *)(const void *)p)[i3] > 0)
                                : fmt == IE_FMT_RGBA16 ? !((const uint16_t *)(const void *)p)[i3]
                                                       : !p[i3])
                                continue;
                            const double px = qx * IE_TILE_SIZE + x + 0.5, py = qy * IE_TILE_SIZE + y + 0.5;
                            if (SDL_fabs(px - at.x) > pad || SDL_fabs(py - at.y) > pad) continue;
                            x0 = SDL_min(x0, px);
                            x1 = SDL_max(x1, px);
                            y0 = SDL_min(y0, py);
                            y1 = SDL_max(y1, py);
                        }
                }
            if (x0 > x1) continue;
            ie_doc_set_active(e->h.doc, i);
            text_open(e, i);
            const int hit = text_hit(e, at, true);
            if (hit >= 0) text_click(e, hit, false);
            e->drag = DRAG_TEXT_SELECT;
            return;
        }
    if (!endless(e) && text_on_path(e, at)) return;
    hold(e);
    text_new_at(e, at);
    e->box_new = true;
    e->drag = DRAG_TEXT;
}

static bool on_box_corner(const Editor *e, Vec at) {
    if (!e->text_on || !(e->text.box_w > 0)) return false;
    const Vec c = box_point(&e->text, e->text.box_w, box_tall(&e->text));
    const double r = 9.0 * e->h.density / scale_now(e);
    return (at.x - c.x) * (at.x - c.x) + (at.y - c.y) * (at.y - c.y) <= r * r;
}

/* While the button is down: the box follows the pointer. */
static void drag_text(Editor *e) {
    ie_text *t = &e->text;
    if (!e->far) return;
    if (e->box_new) {
        t->x = SDL_round(SDL_min(e->from.x, e->to.x));
        t->y = SDL_round(SDL_min(e->from.y, e->to.y));
        t->box_w = (float)SDL_max(1.0, SDL_round(SDL_fabs(e->to.x - e->from.x)));
        t->box_h = (float)SDL_max(1.0, SDL_round(SDL_fabs(e->to.y - e->from.y)));
        return;
    }
    double m[4];
    text_matrix(t, m);
    const double det = m[0] * m[3] - m[1] * m[2], x = e->to.x - t->x, y = e->to.y - t->y;
    if (!det) return;
    t->box_w = (float)SDL_clamp(SDL_round((m[3] * x - m[1] * y) / det), 1.0, 100000.0);
    t->box_h = (float)SDL_clamp(SDL_round((m[0] * y - m[2] * x) / det), 1.0, 100000.0);
    text_show(e);
}

static void text_drag_end(Editor *e) {
    if (!e->box_new) return;
    e->box_new = false;
    const double z = scale_now(e);
    if (e->far && e->text.box_w * z >= 16 && e->text.box_h * z >= 16) return;
    e->text.box_w = e->text.box_h = 0; /* a click: text from that point */
    e->text.x = SDL_round(e->from.x);
    e->text.y = SDL_round(e->from.y);
}

/* ---- finishing ---- */

void ed_settle(Editor *e) {
    if (e->drag == DRAG_MOVE && e->h.tool == ED_MOVE) e->drag = DRAG_NONE;
    if (e->drag == DRAG_CENTRE || e->drag == DRAG_GUIDE) e->drag = DRAG_NONE;
    fx_ui_settle(&e->h);
    if (e->s.on) {
        e->drag = DRAG_NONE;
        session_end(e, true);
    }
    text_end(e);
    if (e->drag == DRAG_TEXT || e->drag == DRAG_TEXT_SELECT) e->drag = DRAG_NONE;
    if (e->drag == DRAG_VECTOR) e->drag = DRAG_NONE;
    shape_settle(e->shapes, &e->h);
    let_go(e);
}

bool ed_has_texture(const Editor *e) { return e->s.tex != NULL; }
bool ed_pending(const Editor *e) {
    return e->drag != DRAG_NONE || e->text_on || shape_pending(e->shapes) || fx_ui_is_open() ||
           (e->s.on && session_changed(&e->s));
}

bool ed_abort(Editor *e) {
    if (fx_ui_abort()) {
        e->drag = DRAG_NONE;
        let_go(e);
        return true;
    }
    const bool shaped = shape_abort(e->shapes, &e->h);
    const bool busy = shaped || e->drag != DRAG_NONE || e->crop_on || e->text_on || (e->s.on && session_changed(&e->s));
    e->drag = DRAG_NONE;
    session_end(e, false);
    e->crop_on = false;
    text_end(e);
    let_go(e);
    return busy;
}

void ed_set_tool(Editor *e, EditTool t) {
    if (t == e->h.tool) return;
    ed_settle(e);
    if (e->h.tool == ED_SMART) ai_select_drop();
    e->drag = DRAG_NONE;
    e->crop_on = false;
    let_go(e);
    e->repeat = Vec{ 0, 0 };
    e->h.tool = t;
}

/* ---- filters ---- */

/* The middle of what is in view. */
static Vec view_middle(const Editor *e) {
    const Vec v = to_doc(e, e->h.area.x + e->h.area.w / 2, e->h.area.y + e->h.area.h / 2);
    return finite_vec(v) ? v : Vec{ 0, 0 };
}

static void open_filter(Editor *e, int type, bool again) {
    ed_settle(e);
    e->repeat = Vec{ 0, 0 };
    const Vec at = view_middle(e);
    fx_ui_open(&e->h, type, again, at.x, at.y);
}

static void move_centre(Editor *e) {
    Vec v = e->to;
    if (ie_doc_mode(e->h.doc) == IE_CANVAS_WRAP) { /* any repeat will do */
        const double w = ie_doc_width(e->h.doc), h = ie_doc_height(e->h.doc);
        v.x -= SDL_floor(v.x / w) * w;
        v.y -= SDL_floor(v.y / h) * h;
    }
    fx_ui_set_centre(v.x, v.y);
}

void ed_filter_menu(Editor *e) {
    int type;
    bool again;
    if (fx_ui_menu(&type, &again)) open_filter(e, type, again);
}

bool ed_covers(float x, float y) { return fx_ui_covers(x, y); }
bool ed_wants_clicks(void) { return fx_ui_is_open(); }

/* ---- clipboard and commands ---- */

static void copy(Editor *e, bool whole, bool cut) {
    ed_settle(e);
    if (cut && ie_doc_target(e->h.doc) != IE_TARGET_PIXELS) {
        say(e, "Cut works on pixel layers. Copy works on text layers too.");
        return;
    }
    int x, y, w, h;
    const ie_format fmt = ie_doc_format(e->h.doc);
    void *p = ie_doc_copy_selected_px(e->h.doc, whole, fmt, &x, &y, &w, &h);
    if (!p) {
        say(e, endless(e) ? "There is nothing to copy here, or it is too large at this zoom."
                          : "There is nothing to copy here.");
        return;
    }
    const bool shared = clipboard_put(p, fmt, x, y, w, h, ie_doc_profile(e->h.doc), ie_doc_local_only(e->h.doc));
    if (cut) ie_doc_clear_selected(e->h.doc);
    say(e, !shared ? "Copied, but only for White Room: the system's clipboard did not take it."
           : cut   ? "Cut"
                   : "Copied");
}

static void paste(Editor *e) {
    ed_settle(e);
    char note[400];
    switch (clipboard_import(e->h.doc, note, sizeof note)) {
    case CLIP_PASTED: say(e, note[0] ? note : "Pasted from another program"); return;
    case CLIP_FAILED: say(e, note[0] ? note : "The clipboard could not be read."); return;
    case CLIP_NOTHING: break;
    }
    const clip_image *c = clipboard_image();
    if (!c) {
        say(e, clipboard_shared()
                   ? "There is no picture on the clipboard."
                   : "Nothing was copied in White Room yet. Pasting from other programs is off in Edit > Settings.");
        return;
    }
    int x = c->x, y = c->y;
    if (endless(e)) { /* in the middle of the view */
        const ie_view *v = ie_doc_view(e->h.doc);
        x = (int)SDL_floor(v->x + v->w / v->zoom / 2) - c->w / 2;
        y = (int)SDL_floor(v->y + v->h / v->zoom / 2) - c->h / 2;
    } else {
        const int W = ie_doc_width(e->h.doc), H = ie_doc_height(e->h.doc);
        if (x >= W || y >= H) {
            x = (W - c->w) / 2;
            y = (H - c->h) / 2;
        } /* from a larger image */
    }
    if (!ie_doc_add_image_layer_from(e->h.doc, "Pasted", x, y, c->w, c->h, c->fmt, c->px, c->profile))
        say(e, "The layer could not be added");
}

static void clear(Editor *e) {
    ed_settle(e);
    const char *why = ed_paint_problem(e->h.doc);
    if (why)
        say(e, why);
    else
        ie_doc_clear_selected(e->h.doc);
}

static void turn_layer(Editor *e, double sx, double sy, double deg) {
    ed_settle(e);
    if (!session_begin(e, false)) return;
    e->s.sx = sx;
    e->s.sy = sy;
    e->s.deg = deg;
    session_end(e, true);
}

static void canvas_changed(Editor *e, bool ok) {
    if (ok)
        *e->h.fit_wanted = true;
    else
        say(e, "The image could not be changed: not enough memory, or the size is not allowed.");
}

static void crop_apply(Editor *e) {
    if (!e->crop_on) return;
    e->crop_on = false;
    const int *c = e->crop;
    if (c[2] - c[0] < 1 || c[3] - c[1] < 1) return;
    if (c[0] == 0 && c[1] == 0 && c[2] == ie_doc_width(e->h.doc) && c[3] == ie_doc_height(e->h.doc)) return;
    canvas_changed(e, ie_doc_set_canvas(e->h.doc, c[0], c[1], c[2] - c[0], c[3] - c[1], e->crop_cut, "Crop"));
}

/* ---- pointer ---- */

static ie_sel_op op_for(const Editor *e) {
    const bool shift = (e->mod & SDL_KMOD_SHIFT) != 0, ctrl = (e->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    if (shift && ctrl) return IE_SEL_INTERSECT;
    if (shift) return IE_SEL_ADD;
    if (ctrl) return IE_SEL_SUBTRACT;
    return (ie_sel_op)e->sel_op;
}

static void path_add(Editor *e, Vec p) {
    if (!finite_vec(p) || e->path_n >= 100000) return;
    if (e->path_n == e->path_cap) {
        const int cap = e->path_cap ? e->path_cap * 2 : 512;
        double *q = (double *)SDL_realloc(e->path, (size_t)cap * 2 * sizeof(double));
        if (!q) return;
        e->path = q;
        e->path_cap = cap;
    }
    e->path[e->path_n * 2] = p.x;
    e->path[e->path_n * 2 + 1] = p.y;
    e->path_n++;
}

static float dist(ImVec2 a, float x, float y) { return SDL_max(SDL_fabsf(a.x - x), SDL_fabsf(a.y - y)); }
static float handle_size(void) { return ImGui::GetFontSize() * 0.32f; }

/* Which of the eight handles of a box, given as centre and half axes, is at (x, y)? */
static bool find_handle(ImVec2 c, ImVec2 ax, ImVec2 ay, float x, float y, int *hx, int *hy) {
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            if (!i && !j) continue;
            const ImVec2 p(c.x + ax.x * (float)i + ay.x * (float)j, c.y + ax.y * (float)i + ay.y * (float)j);
            if (dist(p, x, y) <= handle_size() + 3.0f) {
                *hx = i;
                *hy = j;
                return true;
            }
        }
    return false;
}

static void session_frame(const Editor *e, ImVec2 *c, ImVec2 *ax, ImVec2 *ay) {
    double m[6], r[4];
    session_matrix(&e->s, m);
    frame_box(&e->s, r);
    const Vec a = apply(m, r[0], r[1]), b = apply(m, r[2], r[1]), d = apply(m, r[0], r[3]), f = apply(m, r[2], r[3]);
    const ImVec2 pa = to_win(e, a.x, a.y), pb = to_win(e, b.x, b.y), pd = to_win(e, d.x, d.y), pf = to_win(e, f.x, f.y);
    *c = ImVec2((pa.x + pf.x) / 2, (pa.y + pf.y) / 2);
    *ax = ImVec2((pb.x - pa.x) / 2, (pb.y - pa.y) / 2);
    *ay = ImVec2((pd.x - pa.x) / 2, (pd.y - pa.y) / 2);
}

static void crop_frame(const Editor *e, ImVec2 *c, ImVec2 *ax, ImVec2 *ay) {
    const ImVec2 a = to_win(e, e->crop[0], e->crop[1]), b = to_win(e, e->crop[2], e->crop[3]);
    *c = ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2);
    *ax = ImVec2((b.x - a.x) / 2, 0);
    *ay = ImVec2(0, (b.y - a.y) / 2);
}

/* An infinite canvas takes only what stays a parallelogram. */
static bool mode_ok(const Editor *e, TMode m) {
    if (m == T_FREE) return true;
    if (endless(e) && m != T_SKEW) return false;
    return !e->s.on || !e->s.curved || m == T_WARP;
}

/* Where the corners and then the middles of the sides are on screen. */
static void quad_points(const Editor *e, ImVec2 p[8]) {
    const ie_warp w = session_warp(&e->s);
    for (int i = 0; i < 4; i++) p[i] = to_win(e, w.p[i][0], w.p[i][1]);
    for (int i = 0; i < 4; i++) p[4 + i] = ImVec2((p[i].x + p[(i + 1) % 4].x) / 2, (p[i].y + p[(i + 1) % 4].y) / 2);
}

static int point_at(const ImVec2 *p, int n, float x, float y) {
    int best = -1;
    float near = handle_size() + 3.0f;
    for (int i = 0; i < n; i++)
        if (dist(p[i], x, y) <= near) {
            near = dist(p[i], x, y);
            best = i;
        }
    return best;
}

static bool in_quad(const ImVec2 p[4], float x, float y) {
    int sides = 0;
    for (int i = 0; i < 4; i++) {
        const ImVec2 a = p[i], b = p[(i + 1) % 4];
        sides += (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x) > 0 ? 1 : -1;
    }
    return sides == 4 || sides == -4;
}

static ImVec2 shape_at(const Editor *e, const ie_warp *w, double u, double v) {
    double x, y;
    ie_warp_point(w, u, v, &x, &y);
    return to_win(e, x, y);
}

/* The (u, v) of a warped picture under (x, y), if it is on it. */
static bool warp_hit(const Editor *e, float x, float y, double *u, double *v) {
    const ie_warp w = session_warp(&e->s);
    float near = 1e30f, cell = 0;
    for (int j = 0; j <= GRID; j++)
        for (int i = 0; i <= GRID; i++) {
            const ImVec2 p = shape_at(e, &w, (double)i / GRID, (double)j / GRID);
            const float d = dist(p, x, y);
            if (d >= near) continue;
            near = d;
            *u = (double)i / GRID;
            *v = (double)j / GRID;
            const ImVec2 q = shape_at(e, &w, (double)(i < GRID ? i + 1 : i - 1) / GRID,
                                      (double)(j < GRID ? j + 1 : j - 1) / GRID);
            cell = dist(p, q.x, q.y);
        }
    return near <= cell * 0.75f + 3.0f;
}

static void transform_press(Editor *e, float x, float y, SDL_Keymod mod) {
    if (!session_begin(e, false)) return;
    e->s0 = e->s;
    TMode mode = mode_ok(e, e->tmode) ? e->tmode : T_FREE;
    const bool ctrl = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    ImVec2 p[16];
    quad_points(e, p);
    /* With Ctrl the free handles distort; a side skews, and with Alt and Shift
     * a corner changes the perspective. */
    if (mode == T_FREE && ctrl && !e->s.curved) {
        const int i = point_at(p, 8, x, y);
        if (i >= 0) {
            const bool both = (mod & SDL_KMOD_ALT) && (mod & SDL_KMOD_SHIFT);
            const TMode m = i >= 4 ? T_SKEW : both ? T_PERSPECTIVE : T_DISTORT;
            if (mode_ok(e, m)) mode = m;
        }
    }
    e->dmode = mode;
    if (mode == T_WARP) {
        session_mesh(&e->s, e->s0.mesh);
        double m[6];
        session_matrix(&e->s, m);
        for (int i = 0; i < 16; i++) {
            const Vec v = apply(m, e->s0.mesh[i][0], e->s0.mesh[i][1]);
            p[i] = to_win(e, v.x, v.y);
        }
        e->point = point_at(p, 16, x, y);
        e->drag = e->point >= 0 ? DRAG_POINT : warp_hit(e, x, y, &e->bend_u, &e->bend_v) ? DRAG_BEND : DRAG_ROTATE;
        return;
    }
    if (mode != T_FREE) {
        e->point = point_at(p, 8, x, y);
        /* Only whole sides keep a parallelogram. */
        if (e->point >= 0 && (e->point >= 4 || !endless(e))) {
            e->drag = DRAG_CORNER;
            return;
        }
        e->drag = in_quad(p, x, y) ? DRAG_MOVE : DRAG_ROTATE;
        return;
    }
    ImVec2 c, ax, ay;
    session_frame(e, &c, &ax, &ay);
    if (find_handle(c, ax, ay, x, y, &e->hx, &e->hy))
        e->drag = DRAG_HANDLE;
    else {
        /* Inside the box: solve for the position along the two half axes. */
        const float det = ax.x * ay.y - ax.y * ay.x, qx = x - c.x, qy = y - c.y;
        const float u = det != 0 ? (qx * ay.y - qy * ay.x) / det : 2, v = det != 0 ? (ax.x * qy - ax.y * qx) / det : 2;
        e->drag = SDL_fabsf(u) <= 1 && SDL_fabsf(v) <= 1 ? DRAG_MOVE : DRAG_ROTATE;
    }
}

/* A way in the document as a way before scale and turn. */
static Vec undo_way(const Session *s, double dx, double dy) {
    double m[6];
    session_matrix(s, m);
    const double det = m[0] * m[4] - m[1] * m[3];
    if (det == 0) return Vec{ 0, 0 };
    return Vec{ (m[4] * dx - m[1] * dy) / det, (m[0] * dy - m[3] * dx) / det };
}

static void drag_corner(Editor *e, SDL_Keymod mod) {
    const Session *s0 = &e->s0;
    const ie_warp from = session_warp(s0);
    double dx = e->to.x - e->from.x, dy = e->to.y - e->from.y;
    if (mod & SDL_KMOD_SHIFT && e->dmode == T_DISTORT) {
        if (SDL_fabs(dx) > SDL_fabs(dy))
            dy = 0;
        else
            dx = 0;
    }
    dx = snap(dx, e->s.unit);
    dy = snap(dy, e->s.unit);
    double by[4][2] = { { 0 } };
    const int i = e->point;
    if (i >= 4) { /* a side: both its corners */
        const int a = i - 4, b = (a + 1) % 4;
        if (e->dmode != T_DISTORT) { /* slide it along itself */
            const double lx = from.p[b][0] - from.p[a][0], ly = from.p[b][1] - from.p[a][1], l = lx * lx + ly * ly;
            const double t = l > 0 ? (dx * lx + dy * ly) / l : 0;
            dx = lx * t;
            dy = ly * t;
        }
        by[a][0] = by[b][0] = dx;
        by[a][1] = by[b][1] = dy;
    } else if (e->dmode == T_DISTORT) {
        by[i][0] = dx;
        by[i][1] = dy;
    } else { /* along whichever of the two sides the drag follows */
        const int across = i ^ 1, down = 3 - i;
        int n = across;
        double best = -1, mx = 0, my = 0;
        for (int k = 0; k < 2; k++) {
            const int o = k ? down : across;
            const double lx = from.p[o][0] - from.p[i][0], ly = from.p[o][1] - from.p[i][1],
                         l = SDL_sqrt(lx * lx + ly * ly);
            const double t = l > 0 ? (dx * lx + dy * ly) / (l * l) : 0;
            if (SDL_fabs(t) * l <= best) continue;
            best = SDL_fabs(t) * l;
            n = o;
            mx = lx * t;
            my = ly * t;
        }
        by[i][0] = mx;
        by[i][1] = my;
        if (e->dmode == T_PERSPECTIVE) { /* the other end of that side mirrors it */
            by[n][0] = -mx;
            by[n][1] = -my;
        }
    }
    Session next = e->s;
    for (int k = 0; k < 4; k++) {
        const Vec v = undo_way(s0, by[k][0], by[k][1]);
        next.quad[k][0] = s0->quad[k][0] + v.x;
        next.quad[k][1] = s0->quad[k][1] + v.y;
    }
    const ie_warp w = session_shape(&next);
    if (ie_warp_valid(&w)) e->s = next; /* else the shape stays as it was */
}

static void drag_warp(Editor *e) {
    const Session *s0 = &e->s0;
    const Vec d = undo_way(s0, snap(e->to.x - e->from.x, e->s.unit), snap(e->to.y - e->from.y, e->s.unit));
    double share[16] = { 0 };
    if (e->drag == DRAG_POINT) {
        const int i = e->point % 4, j = e->point / 4;
        share[e->point] = 1;
        if ((i == 0 || i == 3) && (j == 0 || j == 3)) { /* a corner takes its handles along */
            const int ni = i ? 2 : 1, nj = j ? 2 : 1;
            share[j * 4 + ni] = share[nj * 4 + i] = share[nj * 4 + ni] = 1;
        }
    } else { /* the smallest change that moves the held point by d */
        const double u = e->bend_u, v = e->bend_v;
        const double bu[4] = { (1 - u) * (1 - u) * (1 - u), 3 * (1 - u) * (1 - u) * u, 3 * (1 - u) * u * u, u * u * u };
        const double bv[4] = { (1 - v) * (1 - v) * (1 - v), 3 * (1 - v) * (1 - v) * v, 3 * (1 - v) * v * v, v * v * v };
        double sum = 0;
        for (int k = 0; k < 16; k++) {
            share[k] = bu[k % 4] * bv[k / 4];
            sum += share[k] * share[k];
        }
        for (int k = 0; k < 16; k++) share[k] /= sum;
    }
    for (int k = 0; k < 16; k++) {
        e->s.mesh[k][0] = s0->mesh[k][0] + d.x * share[k];
        e->s.mesh[k][1] = s0->mesh[k][1] + d.y * share[k];
    }
    e->s.curved = true;
}

/* A position that was noted down while the frame was at another node. */
static bool from_node(const Editor *e, int32_t node, Vec v, Vec *out) {
    double k = 1, x = 0, y = 0;
    if (endless(e) && !ie_view_from(e->h.doc, node, &k, &x, &y)) return false;
    *out = Vec{ v.x * k + x, v.y * k + y };
    return finite_vec(*out);
}

/* The way from the brush to what it copies, in pixels of the view. */
static bool clone_way(const Editor *e, Vec *out) {
    double k = 1, x, y;
    if (endless(e) && !ie_view_from(e->h.doc, e->clone_by_node, &k, &x, &y)) return false;
    *out = Vec{ e->clone_by.x * k, e->clone_by.y * k };
    return finite_vec(*out);
}

/* The source of a clone or heal stroke that starts at e->from, or why there is none. */
static const char *clone_begin(Editor *e, ie_brush *b) {
    static const char *const FAR = "The place to copy from is too far away. Alt+click another one.";
    if (!e->clone_set) return "Alt+click the place to copy from first.";
    if (!(e->clone_have && e->clone_fixed)) {
        Vec src;
        if (!from_node(e, e->clone_node, e->clone_src, &src)) return FAR;
        e->clone_by = Vec{ src.x - e->from.x, src.y - e->from.y };
        e->clone_by_node = ie_doc_frame(e->h.doc);
        e->clone_have = true;
    }
    Vec by;
    if (!clone_way(e, &by)) return FAR;
    b->clone = true;
    b->clone_dx = (int)SDL_round(by.x);
    b->clone_dy = (int)SDL_round(by.y);
    return NULL;
}

static bool uses_source(const Editor *e) { return e->h.tool == ED_CLONE || (e->h.tool == ED_HEAL && e->heal_chosen); }

/* Clone and the retouching brushes. */
static void stroke_press(Editor *e, SDL_Keymod mod, float pressure) {
    ie_doc *d = e->h.doc;
    const EditTool t = e->h.tool;
    if ((t == ED_CLONE || t == ED_HEAL) && (mod & SDL_KMOD_ALT)) {
        e->clone_src = e->from;
        e->clone_node = ie_doc_frame(d);
        e->clone_set = true;
        e->clone_have = false;
        if (t == ED_HEAL) e->heal_chosen = true;
        return;
    }
    const char *why = ed_paint_problem(d);
    if (!why && ie_doc_target(d) != IE_TARGET_PIXELS && t == ED_CLONE) why = "Clone works on pixels, not on a mask.";
    if (!why && ie_doc_target(d) != IE_TARGET_PIXELS && t == ED_HEAL) why = "Heal works on pixels, not on a mask.";
    ie_brush b = *e->h.brush;
    /* These have no settings for the shape, so they stay round. */
    b.tip = b.texture = nullptr;
    b.spacing = b.roundness = b.scatter = b.size_jitter = b.angle_jitter = b.opacity_jitter = b.smoothing = 0;
    b.follow = false;
    b.erase = b.clone = false;
    if (!why && uses_source(e)) why = clone_begin(e, &b);
    if (why) {
        say(e, why);
        return;
    }
    switch (t) {
    case ED_HEAL: /* the colour only marks what will be healed */
        b.mode = IE_BRUSH_HEAL;
        b.rgb[0] = 230;
        b.rgb[1] = 70;
        b.rgb[2] = 70;
        break;
    case ED_SMUDGE:
        b.mode = IE_BRUSH_SMUDGE;
        b.opacity = e->smudge;
        break;
    case ED_DODGE:
    case ED_BURN:
        b.mode = t == ED_DODGE ? IE_BRUSH_DODGE : IE_BRUSH_BURN;
        b.opacity = e->exposure;
        b.tones = (ie_tones)e->tones;
        b.keep_colour = e->keep_colour;
        break;
    default: break;
    }
    if (endless(e)) b.size = (float)(b.size / canvas_zoom(e->h.view, d)); /* a size on screen */
    if (!ie_doc_stroke_begin(d, &b, e->from.x, e->from.y, pressure)) say(e, "Out of memory.");
}

void ed_press(Editor *e, float x, float y, SDL_Keymod mod, float pressure) {
    /* Not while something is on screen that was placed before. A brush stroke
     * goes on in main.cpp, with positions as they are. */
    if (!ed_strokes(e->h.tool) && e->h.tool != ED_TRANSFORM && !e->s.on && !e->crop_on && !e->text_on &&
        !shape_pending(e->shapes))
        set_repeat(e, x, y);
    e->from = e->to = to_doc(e, x, y);
    if (!finite_vec(e->from)) return;
    e->from_x = x;
    e->from_y = y;
    e->mod = mod;
    e->far = false;
    if (fx_ui_is_open()) {
        e->drag = DRAG_CENTRE;
        move_centre(e);
        return;
    }
    ie_doc *d = e->h.doc;
    const int px = (int)SDL_floor(e->from.x), py = (int)SDL_floor(e->from.y);
    const bool inside = px >= 0 && py >= 0 && px < ie_doc_width(d) && py < ie_doc_height(d);
    e->last_x = x;
    e->last_y = y;
    if (e->h.tool == ED_MOVE && !e->s.on) {
        const int g = guide_under(e, x, y, &e->guide);
        if (g >= 0) {
            e->guide_index = g;
            guide_begin(e, x, y);
            return;
        }
        /* Ctrl+click takes the layer under the pointer, with Shift as well it
         * adds that one to the picked ones or drops it. */
        const int i = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) ? ie_doc_layer_at(d, px, py) : -1;
        if (i >= 0 && (mod & SDL_KMOD_SHIFT)) {
            ie_doc_pick_layer(d, i, !ie_doc_layer_picked(d, i));
            return;
        }
        if (i >= 0 && !ie_doc_layer_moves(d, i)) ie_doc_set_active(d, i);
    }
    /* The tools that place edges and points stick to lines. The pen leaves a
     * press on a shape alone, or it could not take hold of its points. */
    const bool places = e->h.tool == ED_RECT || e->h.tool == ED_ELLIPSE || e->h.tool == ED_CROP ||
                        e->h.tool == ED_GRADIENT || e->h.tool == ED_SHAPE || e->h.tool == ED_PEN ||
                        e->h.tool == ED_TEXT;
    ie_snap_clear(&e->lines);
    e->stuck_x = e->stuck_y = false;
    if (places) {
        const int active = ie_doc_active(d);
        const bool shaped = ie_doc_layer_kind(d, active) == IE_LAYER_SHAPE;
        snap_begin(e, false, shape_tool(e->h.tool) && shaped ? active : -1);
        if (e->h.tool != ED_TEXT && e->h.tool != ED_CROP && !(e->h.tool == ED_PEN && shaped))
            e->from = e->to = snap_point(e, e->from, SDL_KMOD_NONE);
    }
    ImVec2 c, ax, ay;
    switch (e->h.tool) {
    case ED_RECT:
    case ED_ELLIPSE: e->drag = DRAG_SHAPE; break;
    case ED_LASSO:
        e->drag = DRAG_LASSO;
        e->path_n = 0;
        path_add(e, e->from);
        break;
    case ED_SMART: e->drag = DRAG_PICK; break;
    case ED_WAND:
        if ((inside || endless(e)) &&
            !ie_doc_select_similar(d, px, py, e->tolerance, e->connected, e->whole, op_for(e)))
            say_failed(e, "The selection");
        break;
    case ED_MOVE:
        if (session_begin(e, false)) {
            e->s0 = e->s;
            e->drag = DRAG_MOVE;
        }
        break;
    case ED_TRANSFORM: transform_press(e, x, y, mod); break;
    case ED_CROP:
        e->drag = DRAG_CROP;
        SDL_memcpy(e->crop0, e->crop, sizeof e->crop0);
        e->hx = e->hy = 2; /* 2 = a new rectangle, 0/0 = move */
        if (e->crop_on) {
            crop_frame(e, &c, &ax, &ay);
            if (!find_handle(c, ax, ay, x, y, &e->hx, &e->hy) && SDL_fabsf(x - c.x) <= ax.x &&
                SDL_fabsf(y - c.y) <= ay.y)
                e->hx = e->hy = 0;
        }
        if (e->hx == 2) e->from = e->to = snap_point(e, e->from, SDL_KMOD_NONE);
        break;
    case ED_GRADIENT: {
        const char *why = ed_paint_problem(d);
        if (why)
            say(e, why);
        else
            e->drag = DRAG_LINE;
        break;
    }
    case ED_CLONE:
    case ED_HEAL:
    case ED_SMUDGE:
    case ED_DODGE:
    case ED_BURN: stroke_press(e, mod, pressure); break;
    case ED_SHAPE:
    case ED_PEN:
        e->drag = DRAG_VECTOR;
        shape_press(e->shapes, &e->h, e->h.tool == ED_PEN, e->from.x, e->from.y, 7.0 * e->h.density / scale_now(e),
                    mod);
        break;
    case ED_TEXT:
        if (on_box_corner(e, e->from)) {
            e->box_new = false;
            e->drag = DRAG_TEXT;
        } else if (e->text_on) {
            const int hit = text_hit(e, e->from, false);
            if (hit >= 0) {
                text_click(e, hit, (mod & SDL_KMOD_SHIFT) != 0);
                e->drag = DRAG_TEXT_SELECT;
            } else
                text_end(e); /* the click only finishes that text */
        } else {
            text_begin(e, e->from);
            if (e->drag == DRAG_TEXT) { /* a new one starts on a line */
                e->from = e->to = snap_point(e, e->from, mod);
                e->text.x = SDL_round(e->from.x);
                e->text.y = SDL_round(e->from.y);
            }
        }
        break;
    default: break;
    }
    /* Moving and resizing a box stick with its edges and centre. */
    if (e->drag == DRAG_MOVE || e->drag == DRAG_HANDLE) {
        double m[6], b[4] = { 1e300, 1e300, -1e300, -1e300 };
        session_matrix(&e->s, m);
        for (int i = 0; i < 4; i++) {
            const Vec v = apply(m, e->s.quad[i][0], e->s.quad[i][1]);
            b[0] = SDL_min(b[0], v.x);
            b[1] = SDL_min(b[1], v.y);
            b[2] = SDL_max(b[2], v.x);
            b[3] = SDL_max(b[3], v.y);
        }
        SDL_memcpy(e->box, b, sizeof b);
        snap_begin(e, true, -1);
    }
    if (e->drag != DRAG_NONE) hold(e);
}

static void drag_handle(Editor *e, SDL_Keymod mod) {
    const Session *s0 = &e->s0;
    double r[4];
    frame_box(s0, r);
    const double w = r[2] - r[0], h = r[3] - r[1], cx = (s0->x0 + s0->x1) / 2, cy = (s0->y0 + s0->y1) / 2;
    const double fx = (r[0] + r[2]) / 2, fy = (r[1] + r[3]) / 2;
    double c, n, m[6];
    session_axes(s0, &c, &n);
    session_matrix(s0, m);
    Vec p = e->to;
    if (s0->deg == 0) {
        p.x = snap(p.x, e->s.unit);
        p.y = snap(p.y, e->s.unit);
    } /* straight boxes keep whole-pixel edges */
    const double ox = fx - e->hx * w / 2, oy = fy - e->hy * h / 2;
    const Vec a = apply(m, ox, oy); /* the opposite handle stays put */
    const double dx = p.x - a.x, dy = p.y - a.y;
    double sx = e->hx ? (dx * c + dy * n) * e->hx / w : s0->sx, sy = e->hy ? (dy * c - dx * n) * e->hy / h : s0->sy;
    if (e->hx && e->hy && (e->keep_ratio != ((mod & SDL_KMOD_SHIFT) != 0))) {
        const double k = (SDL_fabs(sx / s0->sx) + SDL_fabs(sy / s0->sy)) / 2;
        sx = SDL_fabs(s0->sx) * k * (sx < 0 ? -1 : 1);
        sy = SDL_fabs(s0->sy) * k * (sy < 0 ? -1 : 1);
    }
    const double least = e->s.unit;
    if (SDL_fabs(sx) * w < least) sx = (sx < 0 ? -least : least) / w;
    if (SDL_fabs(sy) * h < least) sy = (sy < 0 ? -least : least) / h;
    const double lx = (ox - cx) * sx, ly = (oy - cy) * sy;
    e->s.sx = sx;
    e->s.sy = sy;
    e->s.tx = a.x - (lx * c - ly * n) - cx;
    e->s.ty = a.y - (lx * n + ly * c) - cy;
}

void ed_motion(Editor *e, float x, float y, SDL_Keymod mod) {
    if (e->drag == DRAG_NONE) return;
    e->to = to_doc(e, x, y);
    if (!finite_vec(e->to)) {
        e->to = e->from;
        return;
    }
    if (SDL_fabsf(x - e->from_x) + SDL_fabsf(y - e->from_y) >= 3) e->far = true;
    e->last_x = x;
    e->last_y = y;
    if (e->drag == DRAG_GUIDE) {
        guide_motion(e, mod);
        return;
    }
    if (e->drag == DRAG_SHAPE || e->drag == DRAG_LINE || e->drag == DRAG_VECTOR || e->drag == DRAG_TEXT ||
        (e->drag == DRAG_CROP && e->hx == 2) || (e->drag == DRAG_HANDLE && e->s0.deg == 0))
        e->to = snap_point(e, e->to, mod);
    const double dx = e->to.x - e->from.x, dy = e->to.y - e->from.y;
    if (e->s.on) e->s.unit = SDL_min(e->s.unit, move_unit(e));
    switch (e->drag) {
    case DRAG_VECTOR: shape_motion(e->shapes, &e->h, e->to.x, e->to.y, mod); break;
    case DRAG_TEXT: drag_text(e); break;
    case DRAG_TEXT_SELECT:
        if (e->far) {
            const int hit = text_hit(e, e->to, true);
            if (hit >= 0) text_select(e, e->sel_anchor, hit);
        }
        break;
    case DRAG_CENTRE: move_centre(e); break;
    case DRAG_LASSO: path_add(e, e->to); break;
    case DRAG_MOVE: {
        if (!e->far) break;
        /* Shift keeps to the direction that the drag mostly goes. */
        const bool across = !(mod & SDL_KMOD_SHIFT) || SDL_fabs(dx) > SDL_fabs(dy);
        const bool down = !(mod & SDL_KMOD_SHIFT) || !across;
        double mx = across ? snap(dx, e->s.unit) : 0, my = down ? snap(dy, e->s.unit) : 0;
        e->stuck_x = e->stuck_y = false;
        if (!snap_off(e, mod)) {
            const double *b = e->box;
            const double xs[3] = { b[0] + mx, (b[0] + b[2]) / 2 + mx, b[2] + mx },
                         ys[3] = { b[1] + my, (b[1] + b[3]) / 2 + my, b[3] + my };
            if (across) mx = snap(mx + snap_axis(e, true, xs, 3), e->s.unit);
            if (down) my = snap(my + snap_axis(e, false, ys, 3), e->s.unit);
        }
        e->s.tx = e->s0.tx + mx;
        e->s.ty = e->s0.ty + my;
        break;
    }
    case DRAG_HANDLE:
        if (e->far) drag_handle(e, mod);
        break;
    case DRAG_CORNER:
        if (e->far) drag_corner(e, mod);
        break;
    case DRAG_POINT:
    case DRAG_BEND:
        if (e->far) drag_warp(e);
        break;
    case DRAG_ROTATE: {
        if (!e->far) break;
        const double cx = (e->s0.x0 + e->s0.x1) / 2 + e->s0.tx, cy = (e->s0.y0 + e->s0.y1) / 2 + e->s0.ty;
        double a = SDL_atan2(e->to.y - cy, e->to.x - cx) - SDL_atan2(e->from.y - cy, e->from.x - cx);
        a = e->s0.deg + a * 180.0 / SDL_PI_D;
        a = (mod & SDL_KMOD_SHIFT) ? SDL_round(a / 15.0) * 15.0 : SDL_round(a * 10.0) / 10.0;
        while (a > 180) a -= 360;
        while (a <= -180) a += 360;
        e->s.deg = a;
        break;
    }
    case DRAG_CROP: {
        if (!e->far) break;
        const int W = ie_doc_width(e->h.doc), H = ie_doc_height(e->h.doc);
        int r[4];
        if (e->hx == 2) {
            r[0] = (int)SDL_round(SDL_min(e->from.x, e->to.x));
            r[2] = (int)SDL_round(SDL_max(e->from.x, e->to.x));
            r[1] = (int)SDL_round(SDL_min(e->from.y, e->to.y));
            r[3] = (int)SDL_round(SDL_max(e->from.y, e->to.y));
        } else {
            int ix = (int)SDL_round(dx), iy = (int)SDL_round(dy);
            SDL_memcpy(r, e->crop0, sizeof r);
            e->stuck_x = e->stuck_y = false;
            if (!snap_off(e, mod)) { /* the sides that move stick to lines */
                double xs[3], ys[3];
                int nx = 0, ny = 0;
                if (e->hx <= 0) xs[nx++] = r[0] + ix;
                if (e->hx >= 0) xs[nx++] = r[2] + ix;
                if (e->hy <= 0) ys[ny++] = r[1] + iy;
                if (e->hy >= 0) ys[ny++] = r[3] + iy;
                if (e->hx || !e->hy) ix += (int)SDL_round(snap_axis(e, true, xs, nx));
                if (e->hy || !e->hx) iy += (int)SDL_round(snap_axis(e, false, ys, ny));
            }
            if (!e->hx && !e->hy) { /* move, staying on the canvas */
                ix = SDL_clamp(ix, SDL_min(-r[0], 0), SDL_max(W - r[2], 0));
                iy = SDL_clamp(iy, SDL_min(-r[1], 0), SDL_max(H - r[3], 0));
                r[0] += ix;
                r[2] += ix;
                r[1] += iy;
                r[3] += iy;
            }
            if (e->hx < 0) r[0] = SDL_min(r[0] + ix, r[2] - 1);
            if (e->hx > 0) r[2] = SDL_max(r[2] + ix, r[0] + 1);
            if (e->hy < 0) r[1] = SDL_min(r[1] + iy, r[3] - 1);
            if (e->hy > 0) r[3] = SDL_max(r[3] + iy, r[1] + 1);
        }
        r[0] = SDL_clamp(r[0], 0, W);
        r[2] = SDL_clamp(r[2], 0, W);
        r[1] = SDL_clamp(r[1], 0, H);
        r[3] = SDL_clamp(r[3], 0, H);
        if (r[2] > r[0] && r[3] > r[1]) {
            SDL_memcpy(e->crop, r, sizeof r);
            e->crop_on = true;
        }
        break;
    }
    default: break;
    }
}

/* The dragged rectangle on whole pixels. */
static void shape_box(const Editor *e, double b[4]) {
    double x1 = e->to.x, y1 = e->to.y;
    const double x0 = SDL_round(e->from.x), y0 = SDL_round(e->from.y);
    if (e->square) {
        const double s = SDL_max(SDL_fabs(x1 - x0), SDL_fabs(y1 - y0));
        x1 = x0 + (x1 < x0 ? -s : s);
        y1 = y0 + (y1 < y0 ? -s : s);
    }
    x1 = SDL_round(x1);
    y1 = SDL_round(y1);
    b[0] = SDL_min(x0, x1);
    b[1] = SDL_min(y0, y1);
    b[2] = SDL_max(x0, x1);
    b[3] = SDL_max(y0, y1);
}

void ed_release(Editor *e) {
    const Drag was = e->drag;
    e->drag = DRAG_NONE;
    ie_doc *d = e->h.doc;
    bool ok = true;
    if (was == DRAG_GUIDE)
        guide_release(e);
    else if (was == DRAG_VECTOR)
        shape_release(e->shapes, &e->h);
    else if (was == DRAG_TEXT)
        text_drag_end(e);
    else if (was == DRAG_PICK) {
        const bool shift = (e->mod & SDL_KMOD_SHIFT) != 0, ctrl = (e->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
        const int W = ie_doc_width(d), H = ie_doc_height(d);
        double b[4] = { SDL_clamp(SDL_min(e->from.x, e->to.x), 0.0, (double)W),
                        SDL_clamp(SDL_min(e->from.y, e->to.y), 0.0, (double)H),
                        SDL_clamp(SDL_max(e->from.x, e->to.x), 0.0, (double)W),
                        SDL_clamp(SDL_max(e->from.y, e->to.y), 0.0, (double)H) };
        const double z = scale_now(e); /* a shaky click is still a click */
        if (e->far && (b[2] - b[0]) * z >= 8 && (b[3] - b[1]) * z >= 8)
            ai_select_box(d, b, op_for(e));
        else if (e->from.x >= 0 && e->from.y >= 0 && e->from.x < W && e->from.y < H)
            ai_select_click(d, e->from.x, e->from.y, shift && !ctrl, ctrl && !shift, op_for(e));
    } else if (was == DRAG_SHAPE || was == DRAG_LASSO) {
        const ie_sel_op op = op_for(e);
        double b[4];
        shape_box(e, b);
        const bool empty = !e->far || (was == DRAG_SHAPE ? b[0] == b[2] || b[1] == b[3] : e->path_n < 3);
        if (empty) {
            if (op == IE_SEL_REPLACE) ie_doc_select_none(d);
            let_go(e);
            return;
        }
        if (was == DRAG_LASSO)
            ok = ie_doc_select_polygon(d, e->path, e->path_n, op);
        else if (e->h.tool == ED_ELLIPSE)
            ok = ie_doc_select_ellipse(d, b[0], b[1], b[2], b[3], op);
        else
            ok = ie_doc_select_rect(d, b[0], b[1], b[2], b[3], op);
        if (ok && !ie_doc_has_selection(d)) say(e, "Nothing is selected.");
        if (!ok)
            say_failed(e, "The selection");
        else if (e->feather_on && ie_doc_has_selection(d))
            ie_doc_select_feather(d, e->feather);
    } else if (was == DRAG_MOVE && e->h.tool == ED_MOVE)
        session_end(e, true);
    else if (was == DRAG_LINE && e->far) {
        ie_gradient g;
        SDL_zero(g);
        g.shape = (ie_gradient_shape)e->grad_shape;
        g.x0 = e->from.x;
        g.y0 = e->from.y;
        g.x1 = e->to.x;
        g.y1 = e->to.y;
        for (int i = 0; i < 3; i++) {
            g.from[i] = to_byte(e->h.colour[i]);
            g.to[i] = to_byte(e->grad_to[i]);
        }
        g.from[3] = 255;
        g.to[3] = to_byte(e->grad_to[3]);
        g.opacity = e->h.brush->opacity;
        if (!ie_doc_gradient(d, &g))
            say_failed(e, "The gradient");
        else if (endless(e) && !ie_doc_has_selection(d))
            say(e, "The gradient covers what is in view. The canvas goes on, the gradient does not.");
    }
    let_go(e);
}

static void toggle_clip(Editor *e) {
    ie_doc *d = e->h.doc;
    const int a = ie_doc_active(d);
    ed_settle(e);
    if (ie_doc_layer(d, a)->clip)
        ie_doc_set_clip(d, a, false);
    else if (!ie_doc_can_clip(d, a))
        say(e, "There is no layer below that this one can be clipped to.");
    else
        ie_doc_set_clip(d, a, true);
}

bool ed_key(Editor *e, const SDL_KeyboardEvent *k) {
    const bool cmd = (k->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0, shift = (k->mod & SDL_KMOD_SHIFT) != 0;
    ie_doc *d = e->h.doc;
    if (k->key == SDLK_ESCAPE) return ed_abort(e);
    if (e->text_on && !cmd) {
        e->text_focus = true;
        return true;
    } /* typing belongs to the text */
    if (e->drag != DRAG_NONE) return true; /* busy until the button is released */
    if (!cmd && shape_tool(e->h.tool) && shape_key(e->shapes, &e->h, k->key)) return true;
    if (cmd) {
        if (k->repeat) return false;
        switch (k->key) {
        case SDLK_A:
            ed_settle(e);
            ie_doc_select_all(d);
            return true;
        case SDLK_D:
            ed_settle(e);
            ie_doc_select_none(d);
            return true;
        case SDLK_R:
        case SDLK_APOSTROPHE:
        case SDLK_SEMICOLON:
            if (endless(e)) return false;
            guides_toggle(k->key == SDLK_R            ? &settings()->show_rulers
                          : k->key == SDLK_APOSTROPHE ? &settings()->show_grid
                          : shift                     ? &settings()->snap
                                                      : &settings()->show_guides);
            return true;
        case SDLK_I:
            if (!shift) return false;
            ed_settle(e);
            ie_doc_select_invert(d);
            return true;
        case SDLK_C: copy(e, shift, false); return true;
        case SDLK_F:
            if (fx_ui_last() < 0)
                say(e, "No filter was used yet.");
            else
                open_filter(e, fx_ui_last(), true);
            return true;
        case SDLK_X: copy(e, false, true); return true;
        case SDLK_V:
            if (shift) return false;
            paste(e);
            return true; /* with Shift: a new image, see main.cpp */
        case SDLK_J:
            ed_settle(e);
            if (!ie_doc_layer_from_selected(d, shift)) say(e, "There is nothing to copy here.");
            return true;
        case SDLK_G:
            ed_settle(e);
            if (k->mod & SDL_KMOD_ALT)
                toggle_clip(e);
            else if (shift)
                ie_doc_ungroup(d, ie_doc_active(d));
            else
                ie_doc_group_picked(d, "Group");
            return true;
        default: return false;
        }
    }
    switch (k->key) {
    case SDLK_DELETE:
    case SDLK_BACKSPACE:
        if (!k->repeat) clear(e);
        return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (fx_ui_is_open()) {
            fx_ui_accept();
            return true;
        }
        if (e->crop_on) {
            crop_apply(e);
            return true;
        }
        if (e->s.on) {
            session_end(e, true);
            return true;
        }
        return false;
    case SDLK_LEFT:
    case SDLK_RIGHT:
    case SDLK_UP:
    case SDLK_DOWN: {
        const double by = shift ? 10 : 1;
        const double dx = k->key == SDLK_LEFT    ? -by
                          : k->key == SDLK_RIGHT ? by
                                                 : 0,
                     dy = k->key == SDLK_UP     ? -by
                          : k->key == SDLK_DOWN ? by
                                                : 0;
        if (e->h.tool == ED_TRANSFORM && e->s.on) {
            e->s.unit = SDL_min(e->s.unit, move_unit(e));
            e->s.tx += dx * e->s.unit;
            e->s.ty += dy * e->s.unit;
            return true;
        }
        if (e->h.tool != ED_MOVE) return false;
        const double m[6] = { 1, 0, dx, 0, 1, dy };
        if (!ie_doc_transform(d, m, IE_FILTER_SMOOTH)) say(e, "There is nothing to move here.");
        return true;
    }
    default: return false;
    }
}

/* ---- menus ---- */

void ed_edit_menu(Editor *e, bool *new_image) {
    ImGui::Separator();
    if (ImGui::MenuItem("Cut", KEY_CTRL "+X")) copy(e, false, true);
    if (ImGui::MenuItem("Copy", KEY_CTRL "+C")) copy(e, false, false);
    if (ImGui::MenuItem("Copy all layers", KEY_CTRL "+Shift+C")) copy(e, true, false);
    if (ImGui::MenuItem("Paste as new layer", KEY_CTRL "+V", false, clipboard_any())) paste(e);
    if (ImGui::MenuItem("Paste as new image", KEY_CTRL "+Shift+V", false, clipboard_any())) *new_image = true;
    if (ImGui::MenuItem("Clear", "Del")) clear(e);
}

static void add_adjustment(Editor *e, int type) {
    ed_settle(e);
    const ie_adjust a = ie_adjust_default((ie_adjust_type)type);
    if (!ie_doc_add_adjustment(e->h.doc, ADJ_NAMES[type], &a)) say(e, "The layer could not be added");
}

static void adjustment_items(Editor *e) {
    static const int ORDER[] = { /* -1: a line between groups */
                                 IE_ADJUST_BRIGHTNESS,
                                 IE_ADJUST_LEVELS,
                                 IE_ADJUST_CURVES,
                                 IE_ADJUST_EXPOSURE,
                                 -1,
                                 IE_ADJUST_HUE,
                                 IE_ADJUST_VIBRANCE,
                                 IE_ADJUST_BALANCE,
                                 IE_ADJUST_WHITE,
                                 IE_ADJUST_FILTER,
                                 -1,
                                 IE_ADJUST_MONO,
                                 IE_ADJUST_MIXER,
                                 IE_ADJUST_SELECTIVE,
                                 IE_ADJUST_GRADIENT,
                                 -1,
                                 IE_ADJUST_INVERT,
                                 IE_ADJUST_THRESHOLD,
                                 IE_ADJUST_POSTERIZE
    };
    static_assert(SDL_arraysize(ORDER) == IE_ADJUST_COUNT + 3, "every adjustment is in the menu");
    for (int i = 0; i < (int)SDL_arraysize(ORDER); i++) {
        if (ORDER[i] < 0)
            ImGui::Separator();
        else if (ImGui::MenuItem(ADJ_NAMES[ORDER[i]]))
            add_adjustment(e, ORDER[i]);
    }
}

static void mask_items(Editor *e) {
    ie_doc *d = e->h.doc;
    const int a = ie_doc_active(d);
    const bool has = ie_doc_has_mask(d, a);
    const ie_layer_kind kind = ie_doc_layer_kind(d, a);
    enum { M_NONE, M_SHOW, M_HIDE, M_SEL, M_INV, M_OFF, M_APPLY, M_DELETE } pick = M_NONE;
    if (ImGui::MenuItem("Add, showing everything", NULL, false, !has)) pick = M_SHOW;
    if (ImGui::MenuItem("Add, hiding everything", NULL, false, !has)) pick = M_HIDE;
    if (ImGui::MenuItem("Add from selection", NULL, false, !has && ie_doc_has_selection(d))) pick = M_SEL;
    ImGui::Separator();
    if (ImGui::MenuItem("Invert", NULL, false, has)) pick = M_INV;
    if (ImGui::MenuItem("Turn off", NULL, has && ie_doc_layer(d, a)->mask_off, has)) pick = M_OFF;
    if (ImGui::MenuItem("Apply to pixels", NULL, false, has && kind != IE_LAYER_GROUP && kind != IE_LAYER_ADJUST))
        pick = M_APPLY;
    if (ImGui::MenuItem("Delete", NULL, false, has)) pick = M_DELETE;
    if (pick == M_NONE) return;
    ed_settle(e);
    bool ok = true;
    switch (pick) {
    case M_SHOW: ok = ie_doc_add_mask(d, a, IE_MASK_SHOW_ALL); break;
    case M_HIDE: ok = ie_doc_add_mask(d, a, IE_MASK_HIDE_ALL); break;
    case M_SEL: ok = ie_doc_add_mask(d, a, IE_MASK_FROM_SELECTION); break;
    case M_INV: ok = ie_doc_invert_mask(d, a); break;
    case M_OFF: {
        ie_layer_props p = *ie_doc_layer(d, a);
        p.mask_off = !p.mask_off;
        ok = ie_doc_set_props(d, a, &p, "Layer mask on or off");
        break;
    }
    case M_APPLY: ok = ie_doc_remove_mask(d, a, true); break;
    case M_DELETE: ok = ie_doc_remove_mask(d, a, false); break;
    case M_NONE: break;
    }
    if (!ok)
        say(e, "The mask could not be changed: out of memory.");
    else if (pick == M_SHOW || pick == M_HIDE || pick == M_SEL)
        say(e, "Painting now changes the mask: light shows, dark hides. Click M in the layer list to switch.");
}

void ed_layer_menu(Editor *e) {
    ie_doc *d = e->h.doc;
    const int a = ie_doc_active(d);
    const ie_layer_kind kind = ie_doc_layer_kind(d, a);
    const bool full = kind == IE_LAYER_GROUP && ie_doc_layer_first(d, a) < a;
    ImGui::Separator();
    if (ImGui::MenuItem("Copy to new layer", KEY_CTRL "+J")) {
        ed_settle(e);
        if (!ie_doc_layer_from_selected(d, false)) say(e, "There is nothing to copy here.");
    }
    if (ImGui::MenuItem("Cut to new layer", KEY_CTRL "+Shift+J", false, kind == IE_LAYER_RASTER)) {
        ed_settle(e);
        if (!ie_doc_layer_from_selected(d, true)) say(e, "There is nothing to cut here.");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Group", KEY_CTRL "+G")) {
        ed_settle(e);
        ie_doc_group_layer(d, a, "Group");
    }
    if (ImGui::MenuItem("Ungroup", KEY_CTRL "+Shift+G", false, full)) {
        ed_settle(e);
        ie_doc_ungroup(d, a);
    }
    if (ImGui::MenuItem("Merge group", NULL, false, full)) {
        ed_settle(e);
        if (!ie_doc_merge_group(d, a)) say(e, "This group holds several texture channels.");
    }
    if (ImGui::MenuItem("Clip to layer below", KEY_CTRL "+Alt+G", ie_doc_layer(d, a)->clip,
                        ie_doc_layer(d, a)->clip || ie_doc_can_clip(d, a)))
        toggle_clip(e);
    if (ImGui::BeginMenu("New adjustment")) {
        adjustment_items(e);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Mask")) {
        mask_items(e);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem(kind == IE_LAYER_SHAPE ? "Turn shape into pixels" : "Turn text into pixels", NULL, false,
                        kind == IE_LAYER_TEXT || kind == IE_LAYER_SHAPE)) {
        ed_settle(e);
        ie_doc_rasterize(d, a);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Flip left to right")) turn_layer(e, -1, 1, 0);
    if (ImGui::MenuItem("Flip top to bottom")) turn_layer(e, 1, -1, 0);
    if (ImGui::MenuItem("Turn right")) turn_layer(e, 1, 1, 90);
    if (ImGui::MenuItem("Turn left")) turn_layer(e, 1, 1, -90);
}

static void ask(Editor *e, Ask what) {
    ed_settle(e);
    e->ask = what;
    e->ask_w = ie_doc_width(e->h.doc);
    e->ask_dpi = (int)SDL_lround(ie_doc_dpi(e->h.doc));
    e->ask_h = ie_doc_height(e->h.doc);
    e->ask_anchor = 4;
}

void ed_select_menu(Editor *e) {
    ie_doc *d = e->h.doc;
    if (ImGui::BeginMenu("Select")) {
        const bool has = ie_doc_has_selection(d);
        if (ImGui::MenuItem("All", KEY_CTRL "+A")) {
            ed_settle(e);
            ie_doc_select_all(d);
        }
        if (ImGui::MenuItem("None", KEY_CTRL "+D", false, has)) {
            ed_settle(e);
            ie_doc_select_none(d);
        }
        if (ImGui::MenuItem("Invert", KEY_CTRL "+Shift+I")) {
            ed_settle(e);
            ie_doc_select_invert(d);
        }
        if (ImGui::MenuItem("Layer's pixels")) {
            ed_settle(e);
            ie_doc_select_layer(d, ie_doc_active(d), IE_SEL_REPLACE);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Grow...", NULL, false, has)) ask(e, ASK_GROW);
        if (ImGui::MenuItem("Shrink...", NULL, false, has)) ask(e, ASK_SHRINK);
        if (ImGui::MenuItem("Feather...", NULL, false, has)) ask(e, ASK_FEATHER);
        ImGui::EndMenu();
    }
}

void ed_image_menu(Editor *e) {
    ie_doc *d = e->h.doc;
    /* These are about the size and the edges, and an infinite canvas has none. */
    ImGui::BeginDisabled(endless(e));
    if (ImGui::MenuItem("Image size...")) ask(e, ASK_IMAGE_SIZE);
    if (ImGui::MenuItem("Canvas size...")) ask(e, ASK_CANVAS_SIZE);
    if (ImGui::MenuItem("Crop to selection", NULL, false, ie_doc_has_selection(d))) {
        ed_settle(e);
        int b[4];
        if (ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) &&
            (b[2] - b[0] != ie_doc_width(d) || b[3] - b[1] != ie_doc_height(d)))
            canvas_changed(e, ie_doc_set_canvas(d, b[0], b[1], b[2] - b[0], b[3] - b[1], true, "Crop"));
    }
    ImGui::Separator();
    static const char *const TURNS[] = { "Turn left", "Turn right", "Turn upside down", "Flip left to right",
                                         "Flip top to bottom" };
    for (int i = 0; i < 5; i++)
        if (ImGui::MenuItem(TURNS[i])) {
            ed_settle(e);
            canvas_changed(e, ie_doc_turn_image(d, (ie_turn)i));
        }
    ImGui::EndDisabled();
    if (endless(e)) ImGui::TextDisabled("An infinite canvas has no size or edges.");
    ImGui::Separator();
    if (ImGui::BeginMenu("Blend layers in")) {
        const bool srgb = ie_doc_srgb_blending(d);
        if (ImGui::MenuItem("sRGB values", NULL, srgb)) {
            ed_settle(e);
            ie_doc_set_srgb_blending(d, true);
        }
        ImGui::SetItemTooltip("As most other editors do. Middle grey is neutral in Overlay, Soft light and the like.");
        if (ImGui::MenuItem("Linear light", NULL, !srgb)) {
            ed_settle(e);
            ie_doc_set_srgb_blending(d, false);
        }
        ImGui::SetItemTooltip("As real light mixes. Soft edges between strong colours look cleaner.");
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Flatten image")) {
        ed_settle(e);
        if (!ie_doc_flatten_layers(d)) say(e, "The image could not be flattened: out of memory.");
    }
}

/* ---- dialogs ---- */

static bool button(const char *label) { return ImGui::Button(label, ImVec2(ImGui::GetFontSize() * 7.0f, 0)); }

void ed_popups(Editor *e) {
    const Vec at = view_middle(e);
    fx_ui_frame(&e->h, at.x, at.y);
    static const char *const NAMES[] = {
        NULL, "Image size", "Canvas size", "Grow selection", "Shrink selection", "Feather selection"
    };
    ie_doc *d = e->h.doc;
    if (e->ask != ASK_NONE && !ImGui::IsPopupOpen(NAMES[e->ask])) ImGui::OpenPopup(NAMES[e->ask]);
    for (int i = 1; i < (int)SDL_arraysize(NAMES); i++) {
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(NAMES[i], NULL,
                                    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
            continue;
        const int w = ie_doc_width(d), h = ie_doc_height(d);
        bool ok = true;
        ImGui::PushItemWidth(ImGui::GetFontSize() * 10.0f);
        if (i == ASK_IMAGE_SIZE || i == ASK_CANVAS_SIZE) {
            /* Values must follow every key: the other side depends on them, and Enter closes at once. */
            ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true);
            const bool cw = ImGui::InputInt("Width", &e->ask_w, 0), ch = ImGui::InputInt("Height", &e->ask_h, 0);
            ImGui::PopItemFlag();
            if (i == ASK_IMAGE_SIZE) {
                ImGui::Checkbox("Keep proportions", &e->ask_keep);
                if (e->ask_keep && cw && e->ask_w > 0)
                    e->ask_h = SDL_max(1, (int)SDL_round((double)SDL_min(e->ask_w, IE_DOC_MAX_SIDE) * h / w));
                if (e->ask_keep && ch && e->ask_h > 0)
                    e->ask_w = SDL_max(1, (int)SDL_round((double)SDL_min(e->ask_h, IE_DOC_MAX_SIDE) * w / h));
                ImGui::Checkbox("Hard pixels (for pixel art)", &e->ask_nearest);
                dpi_input("Resolution", &e->ask_dpi);
                if (e->ask_dpi > 0 && e->ask_w > 0 && e->ask_h > 0) {
                    char size[96];
                    paper_size_text(e->ask_w * 25.4 / e->ask_dpi, e->ask_h * 25.4 / e->ask_dpi, size, sizeof size);
                    ImGui::TextDisabled("Prints at %s", size);
                }
            } else {
                ImGui::TextUnformatted("Keep the picture at:");
                for (int k = 0; k < 9; k++) {
                    if (k % 3) ImGui::SameLine();
                    ImGui::PushID(k);
                    if (ImGui::RadioButton("##at", e->ask_anchor == k)) e->ask_anchor = k;
                    ImGui::PopID();
                }
            }
            ok = ie_doc_size_ok(e->ask_w, e->ask_h);
            if (!ok)
                ImGui::TextWrapped("Sizes run from 1 to %d pixels, up to %d megapixels.", IE_DOC_MAX_SIDE,
                                   IE_DOC_MAX_PIXELS / 1000000);
        } else if (i == ASK_FEATHER)
            ImGui::SliderFloat("Radius", &e->ask_feather, 1, 250, "%.0f px",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        else
            ImGui::SliderInt("Distance", &e->ask_px, 1, 500, "%d px",
                             ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopItemWidth();
        ImGui::BeginDisabled(!ok);
        if (theme_primary("OK", ImVec2(ImGui::GetFontSize() * 7.0f, 0)) ||
            (ok && ImGui::IsKeyPressed(ImGuiKey_Enter, false))) {
            bool done = true;
            switch (i) {
            case ASK_IMAGE_SIZE:
                if (e->ask_dpi != (int)SDL_lround(ie_doc_dpi(d))) ie_doc_set_dpi(d, e->ask_dpi);
                if (e->ask_w != w || e->ask_h != h)
                    canvas_changed(e, ie_doc_scale_image(d, e->ask_w, e->ask_h,
                                                         e->ask_nearest ? IE_FILTER_NEAREST : IE_FILTER_SMOOTH));
                break;
            case ASK_CANVAS_SIZE: {
                const int x = -((e->ask_w - w) * (e->ask_anchor % 3) / 2),
                          y = -((e->ask_h - h) * (e->ask_anchor / 3) / 2);
                if (e->ask_w != w || e->ask_h != h)
                    canvas_changed(e, ie_doc_set_canvas(d, x, y, e->ask_w, e->ask_h, false, "Canvas size"));
                break;
            }
            case ASK_GROW: done = ie_doc_select_grow(d, e->ask_px); break;
            case ASK_SHRINK: done = ie_doc_select_grow(d, -e->ask_px); break;
            case ASK_FEATHER: done = ie_doc_select_feather(d, e->ask_feather); break;
            default: break;
            }
            if (!done) say_failed(e, "The change to the selection");
            e->ask = ASK_NONE;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            e->ask = ASK_NONE;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

/* ---- panels ---- */

static void percent(const char *label, float *v) {
    float p = *v * 100.0f;
    if (ImGui::SliderFloat(label, &p, 1, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) *v = SDL_roundf(p) / 100.0f;
}

static void transform_options(Editor *e) {
    Session *s = &e->s;
    if (!s->on) {
        ImGui::TextWrapped("This layer has nothing to transform.");
        return;
    }
    static const char *const MODES[] = { "Free", "Skew", "Distort", "Perspective", "Warp" };
    static const char *const HINTS[] = {
        "Drag a handle to scale, inside to move, outside to turn. With Ctrl a corner distorts and a side skews.",
        "Drag a side to slant it, or a corner along one of its sides.", "Drag each corner or side anywhere.",
        "Drag a corner along a side: the other end of that side mirrors it.",
        "Drag a point, or the picture itself, to bend it."
    };
    if (!mode_ok(e, e->tmode)) e->tmode = T_FREE;
    const ImGuiStyle &style = ImGui::GetStyle();
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < 5; i++) {
        const float width = ImGui::CalcTextSize(MODES[i]).x + style.FramePadding.x * 2;
        if (i && ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right) ImGui::SameLine();
        const bool on = e->tmode == (TMode)i, ok = mode_ok(e, (TMode)i);
        ImGui::BeginDisabled(!ok);
        if (on) theme_push_choice(true);
        if (ImGui::Button(MODES[i])) e->tmode = (TMode)i;
        if (on) theme_pop_choice();
        ImGui::EndDisabled();
        if (!ok)
            ImGui::SetItemTooltip("%s", endless(e) ? "Not on an infinite canvas yet" : "Apply or reset the warp first");
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", HINTS[e->tmode]);
    ImGui::PopStyleColor();
    float pos[2] = { (float)s->tx, (float)s->ty }, size[2] = { (float)(s->sx * 100), (float)(s->sy * 100) },
          deg = (float)s->deg;
    if (ImGui::DragFloat2("Move", pos, 1.0f, -20000, 20000, "%.0f px")) {
        s->tx = SDL_round(pos[0]);
        s->ty = SDL_round(pos[1]);
    }
    if (ImGui::DragFloat2("Size", size, 0.5f, -5000, 5000, "%.1f%%")) {
        const bool x = SDL_fabs(size[0] / 100 - s->sx) > 1e-6;
        double nx = size[0] / 100, ny = size[1] / 100;
        if (e->keep_ratio) {
            if (x)
                ny = s->sy * nx / s->sx;
            else
                nx = s->sx * ny / s->sy;
        }
        if (SDL_fabs(nx) >= 0.001 && SDL_fabs(ny) >= 0.001) {
            s->sx = nx;
            s->sy = ny;
        }
    }
    if (ImGui::DragFloat("Angle", &deg, 0.5f, -180, 180, "%.1f deg", ImGuiSliderFlags_AlwaysClamp)) s->deg = deg;
    ImGui::Checkbox("Keep proportions", &e->keep_ratio);
    ImGui::SetItemTooltip("Shift does the opposite while dragging a corner");
    ImGui::Checkbox("Hard pixels", &e->nearest);
    if (theme_primary("Apply", ImVec2(0, 0))) session_end(e, true);
    ImGui::SameLine();
    if (ImGui::Button("Reset")) session_end(e, false);
}

static int text_selection(ImGuiInputTextCallbackData *data) {
    Editor *e = (Editor *)data->UserData;
    static const ImGuiKey KEYS[4] = { ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End };
    ImGuiKey moved = ImGuiKey_None;
    for (ImGuiKey k : KEYS)
        if (ImGui::IsKeyPressed(k) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper) moved = k;
    if (moved != ImGuiKey_None && !e->set_caret) {
        const int to = caret_move(e, SDL_min(e->caret, data->BufTextLen), moved);
        text_select(e, ImGui::GetIO().KeyShift ? e->sel_anchor : to, to);
    }
    if (e->set_caret) { /* chosen on the picture */
        data->CursorPos = SDL_clamp(e->caret, 0, data->BufTextLen);
        data->SelectionStart = SDL_clamp(e->sel_anchor, 0, data->BufTextLen);
        data->SelectionEnd = data->CursorPos;
        e->set_caret = false;
    } else {
        e->caret = data->CursorPos;
        e->sel_anchor = data->SelectionStart == data->SelectionEnd ? data->CursorPos
                        : data->SelectionStart == data->CursorPos  ? data->SelectionEnd
                                                                   : data->SelectionStart;
        e->sel_from = SDL_min(e->caret, e->sel_anchor);
        e->sel_to = SDL_max(e->caret, e->sel_anchor);
    }
    return 0;
}

/* Change the style of the selected characters, or of all of them. */
static bool text_restyle(Editor *e, unsigned what, const ie_text_style *s) {
    const bool some = e->sel_to > e->sel_from;
    if (ie_text_set_style(&e->text, some ? e->sel_from : 0, some ? e->sel_to : (int)SDL_strlen(e->text.text), what, s))
        return true;
    say(e, "This text has too many changes of style.");
    return false;
}

static bool style_switch(Editor *e, const char *label, ie_text_style *s, uint8_t flag, unsigned what) {
    bool on = (s->flags & flag) != 0;
    if (!ImGui::Checkbox(label, &on)) return false;
    s->flags = (uint8_t)(on ? s->flags | flag : s->flags & ~flag);
    return text_restyle(e, what, s);
}

static bool text_character(Editor *e) {
    bool changed = false;
    ie_text_style s;
    ie_text_style_at(&e->text, e->sel_from, &s);
    int chars = 0;
    for (int i = e->sel_from; i < e->sel_to && e->text.text[i]; i++) chars += (e->text.text[i] & 0xC0) != 0x80;
    if (chars)
        ImGui::TextDisabled("For the %d selected character%s:", chars, chars == 1 ? "" : "s");
    else
        ImGui::TextDisabled("For all the text:");
    ImGui::SetItemTooltip("Select a part in the field above to style only that");

    const char *name = ie_text_font_name(&e->text, s.font);
    int font = SDL_strcmp(name, BUILT_IN) ? fonts_find(name) : -1;
    if (font_list(e->h.ren, e->h.density, &font)) {
        const int f = ie_text_font(&e->text, font_name(font));
        if (f < 0)
            say(e, "This text has as many fonts as it can hold.");
        else {
            s.font = (uint8_t)f;
            changed |= text_restyle(e, IE_TEXT_SET_FONT, &s);
            e->font = font;
        }
    }
    if (ImGui::SliderFloat("Size", &s.size, 4, 1000, "%.0f px",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
        changed |= text_restyle(e, IE_TEXT_SET_SIZE, &s);
    changed |= style_switch(e, "Bold", &s, IE_TEXT_BOLD, IE_TEXT_SET_BOLD);
    ImGui::SameLine();
    changed |= style_switch(e, "Italic", &s, IE_TEXT_ITALIC, IE_TEXT_SET_ITALIC);
    changed |= style_switch(e, "Underline", &s, IE_TEXT_UNDERLINE, IE_TEXT_SET_UNDERLINE);
    ImGui::SameLine();
    changed |= style_switch(e, "Strike out", &s, IE_TEXT_STRIKE, IE_TEXT_SET_STRIKE);
    if (ImGui::DragFloat("Letter spacing", &s.spacing, 2, -500, 2000, "%.0f", ImGuiSliderFlags_AlwaysClamp))
        changed |= text_restyle(e, IE_TEXT_SET_SPACING, &s);
    ImGui::SetItemTooltip("In thousandths of the size");
    if (ImGui::DragFloat("Raise", &s.baseline, 0.5f, -1000, 1000, "%.0f px", ImGuiSliderFlags_AlwaysClamp))
        changed |= text_restyle(e, IE_TEXT_SET_BASELINE, &s);
    ImGui::SetItemTooltip("Above the line, or below it");

    /* The colour comes from the colour panel. */
    if (e->sel_from != e->seen_from || e->sel_to != e->seen_to)
        text_colour_from(e);
    else {
        for (int i = 0; i < 3; i++) s.rgb[i] = to_byte(e->h.colour[i]);
        if (SDL_memcmp(s.rgb, e->text_colour, 3)) {
            SDL_memcpy(e->text_colour, s.rgb, 3);
            changed |= text_restyle(e, IE_TEXT_SET_COLOUR, &s);
        }
    }
    return changed;
}

/* Lines, the box and the path. */
static bool text_layout(Editor *e) {
    ie_text *t = &e->text;
    bool changed = false;
    ImGui::Separator();
    changed |= ImGui::Combo("Align", &t->align, "Left\0Centre\0Right\0Justify\0");
    ImGui::SetItemTooltip("Justify fills the lines of a box from side to side");
    changed |= ImGui::SliderFloat("Line height", &t->line, 0.5f, 3, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::DragFloat("Paragraph gap", &t->paragraph, 0.5f, 0, 1000, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    if (!t->path_n) {
        bool boxed = t->box_w > 0;
        if (ImGui::Checkbox("Wrap in a box", &boxed)) {
            /* A box hangs from its top, a plain text stands on its first line. */
            const Vec to = box_point(t, 0, boxed ? -0.8 * t->size : 0.8 * t->size);
            t->x = SDL_round(to.x);
            t->y = SDL_round(to.y);
            t->box_w = boxed ? SDL_roundf(t->size * 8) : 0;
            t->box_h = 0;
            changed = true;
        }
        ImGui::SetItemTooltip("Or drag out a box on the image to start a text in it");
        if (t->box_w > 0) {
            changed |= ImGui::DragFloat("Width", &t->box_w, 2, 1, 100000, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
            changed |= ImGui::DragFloat("Height", &t->box_h, 2, 0, 100000, t->box_h > 0 ? "%.0f px" : "As needed",
                                        ImGuiSliderFlags_AlwaysClamp);
        }
    }
    if (endless(e)) return changed;
    if (ImGui::BeginCombo("Path", t->path_n ? "On a path" : "Straight")) {
        if (ImGui::Selectable("Straight", !t->path_n) && t->path_n) {
            t->x = SDL_round(t->path[0].x);
            t->y = SDL_round(t->path[0].y);
            t->path_n = 0;
            changed = true;
        }
        for (int i = ie_doc_layer_count(e->h.doc) - 1; i >= 0; i--) {
            const ie_shape *sh = ie_doc_shape(e->h.doc, i);
            if (!sh) continue;
            char label[IE_LAYER_NAME_MAX + 32];
            SDL_snprintf(label, sizeof label, "Along %s##%d", ie_doc_layer(e->h.doc, i)->name, i);
            if (ImGui::Selectable(label)) {
                if (ie_text_follow(t, sh->anchors, sh->n, 0, 0))
                    changed = true;
                else
                    say(e, "Text cannot follow this path: it has no curve or too many points.");
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Draw a path with the Pen or Shape tool, or click near one with this tool");
    if (t->path_n) {
        changed |= ImGui::DragFloat("Start", &t->path_offset, 2, -100000, 100000, "%.0f px",
                                    ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::Checkbox("Other side", &t->path_flip);
    }
    return changed;
}

static void text_options(Editor *e) {
    if (!e->text_on) {
        ImGui::TextWrapped("Click the image to write, drag to write in a box, or click a text to change it.");
        return;
    }
    bool changed = false;
    /* What is typed goes to the field, so it takes the keys back once another
     * control has been used. Not on a touch screen, where that would bring up
     * the keyboard again. */
    if (!e->h.touch && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(NULL, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        e->text_focus = true;
    /* The press of a click on the canvas takes the focus away, so wait for that
     * frame to pass. A held button does no harm after it. */
    if (e->text_focus && !ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        !ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        ImGui::SetKeyboardFocusHere();
        e->text_focus = false;
        e->set_caret = true; /* where it was, not all of the text */
    }
    /* Escape means "done" here; the field would take it as "put the old text back". */
    const bool done = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    SDL_strlcpy(e->typed, e->text.text, sizeof e->typed);
    const bool typed = ImGui::InputTextMultiline(
        "##text", e->typed, sizeof e->typed, ImVec2(-1, ImGui::GetTextLineHeight() * 4.5f),
        ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_WordWrap, text_selection, e);
    if (done && ImGui::IsItemDeactivated()) {
        text_end(e);
        return;
    }
    if (typed) {
        ie_text_replace(&e->text, e->typed);
        e->seen_from = e->sel_from; /* typing moves the caret: keep the chosen colour */
        e->seen_to = e->sel_to;
        changed = true;
    }
    changed |= text_character(e);
    changed |= text_layout(e);
    if (changed) text_show(e);
    if (theme_primary("Done", ImVec2(0, 0))) text_end(e);
}

static void stroke_options(Editor *e) {
    ie_brush *b = e->h.brush;
    const EditTool t = e->h.tool;
    ImGui::SliderFloat("Size", &b->size, 1.0f, 1000.0f, "%.0f px",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    percent("Hardness", &b->hardness);
    if (t == ED_SMUDGE) {
        percent("Strength", &e->smudge);
        ImGui::SetItemTooltip("How far the picture is dragged along");
    }
    if (t == ED_DODGE || t == ED_BURN) {
        percent("Exposure", &e->exposure);
        ImGui::SetItemTooltip("The most that one stroke changes. More strokes add up");
        ImGui::Combo("Tones", &e->tones, "Midtones\0Shadows\0Highlights\0");
        ImGui::SetItemTooltip("What changes most");
        ImGui::Checkbox("Keep the colour", &e->keep_colour);
        ImGui::SetItemTooltip("Change the brightness, not the hue");
    }
    if (t == ED_HEAL) {
        int from = e->heal_chosen;
        if (ImGui::Combo("Source", &from, "Automatic\0Chosen place\0")) e->heal_chosen = from != 0;
        ImGui::SetItemTooltip("Automatic looks for fitting texture nearby. Alt+click chooses a place");
    }
    if (uses_source(e)) {
        ImGui::Checkbox("Keep the distance", &e->clone_fixed);
        ImGui::SetItemTooltip("Otherwise each stroke starts again at the source");
        if (!e->clone_set) ImGui::TextWrapped("Alt+click the place to copy from.");
    } else if (t == ED_HEAL)
        ImGui::TextWrapped("Paint over a spot or scratch, a little wider than it is.");
    ImGui::Checkbox("Pen pressure: size", &b->pressure_size);
    ImGui::Checkbox(t == ED_SMUDGE || t == ED_DODGE || t == ED_BURN ? "Pen pressure: strength###pressure"
                                                                    : "Pen pressure: opacity###pressure",
                    &b->pressure_opacity);
}

void ed_options(Editor *e) {
    switch (e->h.tool) {
    case ED_RECT:
    case ED_ELLIPSE:
    case ED_LASSO:
    case ED_WAND:
    case ED_SMART:
        ImGui::Combo("Mode", &e->sel_op, "New\0Add\0Subtract\0Intersect\0");
        ImGui::SetItemTooltip("Shift adds, " KEY_CTRL " subtracts, both together intersect");
        if (e->h.tool == ED_SMART) {
            ai_select_options();
            break;
        }
        if (e->h.tool == ED_WAND) {
            ImGui::SliderInt("Tolerance", &e->tolerance, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox("Connected area only", &e->connected);
            ImGui::Checkbox("Look at all layers", &e->whole);
            if (endless(e)) ImGui::TextWrapped("On an infinite canvas this looks at what is in view.");
            break;
        }
        if (e->h.tool != ED_LASSO) ImGui::Checkbox(e->h.tool == ED_RECT ? "Square" : "Circle", &e->square);
        ImGui::Checkbox("Soft edge", &e->feather_on);
        if (e->feather_on)
            ImGui::SliderFloat("Radius", &e->feather, 1, 250, "%.0f px",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        break;
    case ED_MOVE:
        ImGui::TextWrapped(
            "Drag to move the layer, or only what is selected. Arrow keys move by 1 pixel, with Shift by 10.");
        ImGui::TextWrapped("To move several layers, pick them in the list with " KEY_CTRL
                           " or Shift+click, or here with " KEY_CTRL "+click and " KEY_CTRL "+Shift+click.");
        break;
    case ED_TRANSFORM: transform_options(e); break;
    case ED_CROP:
        if (!e->crop_on)
            ImGui::TextWrapped("Drag over the part to keep.");
        else {
            int wh[2] = { e->crop[2] - e->crop[0], e->crop[3] - e->crop[1] };
            if (ImGui::InputInt2("Size", wh)) {
                e->crop[2] = SDL_clamp(e->crop[0] + SDL_clamp(wh[0], 1, IE_DOC_MAX_SIDE), e->crop[0] + 1,
                                       ie_doc_width(e->h.doc));
                e->crop[3] = SDL_clamp(e->crop[1] + SDL_clamp(wh[1], 1, IE_DOC_MAX_SIDE), e->crop[1] + 1,
                                       ie_doc_height(e->h.doc));
            }
        }
        ImGui::Checkbox("Delete what is cut off", &e->crop_cut);
        ImGui::SetItemTooltip("Otherwise it stays in the layers, outside the canvas");
        ImGui::BeginDisabled(!e->crop_on);
        if (theme_primary("Crop", ImVec2(0, 0))) crop_apply(e);
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) e->crop_on = false;
        ImGui::EndDisabled();
        break;
    case ED_GRADIENT:
        ImGui::Combo("Shape", &e->grad_shape, "Linear\0Radial\0Mirrored\0");
        ImGui::ColorEdit4("End colour", e->grad_to,
                          ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar |
                              ImGuiColorEditFlags_AlphaPreviewHalf);
        ImGui::SetItemTooltip("It starts with the colour above. Alpha 0 fades out.");
        break;
    case ED_CLONE:
    case ED_HEAL:
    case ED_SMUDGE:
    case ED_DODGE:
    case ED_BURN: stroke_options(e); break;
    case ED_TEXT: text_options(e); break;
    case ED_SHAPE:
    case ED_PEN: shape_options(e->shapes, &e->h, e->h.tool == ED_PEN); break;
    default: break;
    }
}

static void curve_editor(ie_doc *d, int layer, ie_layer_props *p) {
    static int held = -1;
    ie_adjust *a = &p->adjust;
    const float side = SDL_min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 11.0f);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("curve", ImVec2(side, side),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 m = ImGui::GetIO().MousePos;
    const float x = SDL_clamp((m.x - o.x) / side, 0.0f, 1.0f), y = SDL_clamp(1 - (m.y - o.y) / side, 0.0f, 1.0f);
    int near_i = -1;
    for (int i = 0; i < a->npts; i++)
        if (SDL_fabsf(a->px[i] - x) < 0.05f && SDL_fabsf(a->py[i] - y) < 0.08f) near_i = i;
    bool changed = false;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        held = near_i;
        if (held < 0 && a->npts < IE_CURVE_MAX) {
            int k = a->npts++;
            for (; k > 0 && a->px[k - 1] > x; k--) {
                a->px[k] = a->px[k - 1];
                a->py[k] = a->py[k - 1];
            }
            a->px[k] = x;
            a->py[k] = y;
            held = k;
            changed = true;
        }
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && near_i > 0 && near_i < a->npts - 1) {
        a->npts--;
        for (int k = near_i; k < a->npts; k++) {
            a->px[k] = a->px[k + 1];
            a->py[k] = a->py[k + 1];
        }
        changed = true;
        held = -1;
    }
    if (ImGui::IsItemActive() && held >= 0 && held < a->npts && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
        const float lo = held ? a->px[held - 1] + 0.01f : 0, hi = held < a->npts - 1 ? a->px[held + 1] - 0.01f : 1;
        a->px[held] = SDL_clamp(x, lo, SDL_max(lo, hi));
        a->py[held] = y;
        changed = true;
    }
    if (changed) ie_doc_preview_props(d, layer, p);
    if (ImGui::IsItemDeactivated()) {
        held = -1;
        ie_doc_commit_preview(d, "Edit curve");
    }
    ImGui::SetItemTooltip("Click to add a point, drag to move it, right-click to remove it");

    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + side, o.y + side), ImGui::GetColorU32(ImGuiCol_FrameBg),
                      ImGui::GetStyle().FrameRounding);
    for (int i = 1; i < 4; i++) {
        const float t = side * (float)i / 4;
        dl->AddLine(ImVec2(o.x + t, o.y), ImVec2(o.x + t, o.y + side), ImGui::GetColorU32(ImGuiCol_Separator));
        dl->AddLine(ImVec2(o.x, o.y + t), ImVec2(o.x + side, o.y + t), ImGui::GetColorU32(ImGuiCol_Separator));
    }
    /* The drawn line comes from the real thing: run a grey ramp through it. */
    static ie_adjust shown;
    static float ramp[65];
    static bool have = false;
    if (!have || SDL_memcmp(&shown, a, sizeof shown)) {
        ie_adjust_prog *prog = ie_adjust_prepare(a);
        for (int i = 0; prog && i <= 64; i++) {
            const float v = ie_srgb_to_linear((float)i / 64);
            float px[4] = { v, v, v, 1 };
            ie_adjust_span(prog, px, 1, NULL, 1, IE_BLEND_NORMAL);
            ramp[i] = ie_linear_to_srgb(px[0]);
        }
        ie_adjust_free(prog);
        shown = *a;
        have = prog != NULL;
    }
    ImVec2 line[65];
    for (int i = 0; i <= 64; i++) line[i] = ImVec2(o.x + side * (float)i / 64, o.y + side * (1 - ramp[i]));
    dl->AddPolyline(line, 65, IM_COL32(230, 230, 230, 255), 1.5f);
    for (int i = 0; i < a->npts; i++)
        dl->AddCircleFilled(ImVec2(o.x + a->px[i] * side, o.y + (1 - a->py[i]) * side), 4,
                            ImGui::GetColorU32(ImGuiCol_CheckboxSelectedBg));
}

/* A slider for v[at], shown as v[at] * unit. */
static void adj_slider(ie_doc *d, int layer, ie_layer_props *p, const char *label, int at, float lo, float hi,
                       float unit, const char *fmt, bool logarithmic = false) {
    float v = p->adjust.v[at] * unit;
    if (ImGui::SliderFloat(label, &v, lo, hi, fmt,
                           ImGuiSliderFlags_AlwaysClamp | (logarithmic ? ImGuiSliderFlags_Logarithmic : 0))) {
        p->adjust.v[at] = v / unit;
        ie_doc_preview_props(d, layer, p);
    }
    if (ImGui::IsItemDeactivated()) ie_doc_commit_preview(d, "Edit adjustment");
}

static void adj_check(Editor *e, int layer, ie_layer_props *p, const char *label, int at) {
    bool on = p->adjust.v[at] > 0.5f;
    if (!ImGui::Checkbox(label, &on)) return;
    p->adjust.v[at] = on ? 1.0f : 0.0f;
    ed_settle(e);
    ie_doc_set_props(e->h.doc, layer, p, "Edit adjustment");
}

static void adj_colour(ie_doc *d, int layer, ie_layer_props *p, const char *label, int at) {
    if (ImGui::ColorEdit3(label, &p->adjust.v[at], ImGuiColorEditFlags_NoInputs)) ie_doc_preview_props(d, layer, p);
    if (ImGui::IsItemDeactivated()) ie_doc_commit_preview(d, "Edit adjustment");
}

static void gradient_editor(Editor *e, int layer, ie_layer_props *p) {
    ie_doc *d = e->h.doc;
    ie_adjust *a = &p->adjust;
    /* The bar runs the greys through the real thing. */
    const float w = SDL_min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 11.0f), h = ImGui::GetFontSize();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    static ie_adjust shown;
    static ImU32 bar[65];
    static bool have = false;
    if (!have || SDL_memcmp(&shown, a, sizeof shown)) {
        ie_adjust_prog *prog = ie_adjust_prepare(a);
        for (int i = 0; prog && i <= 64; i++) {
            const float v = ie_srgb_to_linear((float)i / 64);
            float px[4] = { v, v, v, 1 };
            ie_adjust_span(prog, px, 1, NULL, 1, IE_BLEND_NORMAL);
            bar[i] = IM_COL32(to_byte(ie_linear_to_srgb(px[0])), to_byte(ie_linear_to_srgb(px[1])),
                              to_byte(ie_linear_to_srgb(px[2])), 255);
        }
        ie_adjust_free(prog);
        shown = *a;
        have = prog != NULL;
    }
    for (int i = 0; i < 64; i++)
        dl->AddRectFilledMultiColor(ImVec2(o.x + w * (float)i / 64, o.y),
                                    ImVec2(o.x + w * (float)(i + 1) / 64, o.y + h), bar[i], bar[i + 1], bar[i + 1],
                                    bar[i]);
    ImGui::Dummy(ImVec2(w, h));

    int drop = -1;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    for (int i = 0; i < a->npts; i++) {
        ImGui::PushID(i);
        adj_colour(d, layer, p, "##colour", i * 3);
        ImGui::SameLine();
        /* A stop stays between its neighbours. */
        const float lo = i ? a->px[i - 1] * 100 : 0, hi = i + 1 < a->npts ? a->px[i + 1] * 100 : 100;
        float at = a->px[i] * 100;
        if (ImGui::SliderFloat("##at", &at, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
            a->px[i] = SDL_clamp(at, lo, hi) / 100;
            ie_doc_preview_props(d, layer, p);
        }
        if (ImGui::IsItemDeactivated()) ie_doc_commit_preview(d, "Edit adjustment");
        if (a->npts > 2) {
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) drop = i;
            ImGui::SetItemTooltip("Remove this colour");
        }
        ImGui::PopID();
    }
    ImGui::PopItemWidth();
    bool add = false;
    if (a->npts < IE_CURVE_MAX) add = ImGui::Button("Add a colour");
    if (add) { /* in the middle of the widest gap, with the colour already there */
        int k = 0;
        for (int i = 1; i + 1 < a->npts; i++)
            if (a->px[i + 1] - a->px[i] > a->px[k + 1] - a->px[k]) k = i;
        SDL_memmove(a->px + k + 2, a->px + k + 1, (size_t)(a->npts - k - 1) * sizeof a->px[0]);
        SDL_memmove(a->v + k * 3 + 6, a->v + k * 3 + 3, (size_t)(a->npts - k - 1) * 3 * sizeof a->v[0]);
        a->px[k + 1] = (a->px[k] + a->px[k + 2]) / 2;
        for (int c = 0; c < 3; c++) a->v[k * 3 + 3 + c] = (a->v[k * 3 + c] + a->v[k * 3 + 6 + c]) / 2;
        a->npts++;
    }
    if (drop >= 0) {
        SDL_memmove(a->px + drop, a->px + drop + 1, (size_t)(a->npts - drop - 1) * sizeof a->px[0]);
        SDL_memmove(a->v + drop * 3, a->v + drop * 3 + 3, (size_t)(a->npts - drop - 1) * 3 * sizeof a->v[0]);
        a->npts--;
    }
    if (add || drop >= 0) {
        ed_settle(e);
        ie_doc_set_props(d, layer, p, "Edit adjustment");
    }
    adj_check(e, layer, p, "Reverse", 24);
}

static void adjustment_panel(Editor *e, int i) {
    ie_doc *d = e->h.doc;
    ie_layer_props p = *ie_doc_layer(d, i);
    ie_adjust *a = &p.adjust;
    ImGui::SeparatorText(ADJ_NAMES[a->type]);
    if (a->type == IE_ADJUST_INVERT) return;
    if (a->type == IE_ADJUST_CURVES) {
        curve_editor(d, i, &p);
        return;
    }
    static const struct {
        int type, v;
        const char *label;
        float lo, hi, unit;
        const char *fmt;
    } ROWS[] = { { IE_ADJUST_BRIGHTNESS, 0, "Brightness", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_BRIGHTNESS, 1, "Contrast", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_LEVELS, 0, "Black point", 0, 255, 255, "%.0f" },
                 { IE_ADJUST_LEVELS, 1, "White point", 0, 255, 255, "%.0f" },
                 { IE_ADJUST_LEVELS, 2, "Midtones", 0.1f, 10, 1, "%.2f" },
                 { IE_ADJUST_LEVELS, 3, "Darkest out", 0, 255, 255, "%.0f" },
                 { IE_ADJUST_LEVELS, 4, "Lightest out", 0, 255, 255, "%.0f" },
                 { IE_ADJUST_HUE, 0, "Hue", -180, 180, 1, "%.0f deg" },
                 { IE_ADJUST_HUE, 1, "Saturation", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_HUE, 2, "Lightness", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_THRESHOLD, 0, "Level", 0, 255, 255, "%.0f" },
                 { IE_ADJUST_POSTERIZE, 0, "Steps", 2, 64, 1, "%.0f" },
                 { IE_ADJUST_VIBRANCE, 0, "Vibrance", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_VIBRANCE, 1, "Saturation", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_EXPOSURE, 0, "Stops", -5, 5, 1, "%+.2f" },
                 { IE_ADJUST_EXPOSURE, 1, "Offset", -100, 100, 1000, "%.0f" },
                 { IE_ADJUST_EXPOSURE, 2, "Gamma", 0.1f, 10, 1, "%.2f" },
                 { IE_ADJUST_WHITE, 0, "Temperature", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_WHITE, 1, "Tint", -100, 100, 100, "%.0f" },
                 { IE_ADJUST_MONO, 0, "Reds", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 1, "Yellows", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 2, "Greens", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 3, "Cyans", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 4, "Blues", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 5, "Magentas", -200, 300, 100, "%.0f%%" },
                 { IE_ADJUST_MONO, 6, "Tint hue", 0, 360, 1, "%.0f deg" },
                 { IE_ADJUST_MONO, 7, "Tint amount", 0, 100, 100, "%.0f%%" } };
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    for (int k = 0; k < (int)SDL_arraysize(ROWS); k++) {
        if (ROWS[k].type != a->type) continue;
        adj_slider(d, i, &p, ROWS[k].label, ROWS[k].v, ROWS[k].lo, ROWS[k].hi, ROWS[k].unit, ROWS[k].fmt,
                   ROWS[k].fmt[1] == '.' && ROWS[k].lo > 0); /* the two gammas */
    }
    switch (a->type) {
    case IE_ADJUST_BALANCE: {
        e->adj_part = SDL_clamp(e->adj_part, 0, 2);
        ImGui::Combo("Tones", &e->adj_part, "Shadows\0Midtones\0Highlights\0");
        const int at = e->adj_part * 3;
        adj_slider(d, i, &p, "Cyan / red", at, -100, 100, 100, "%.0f");
        adj_slider(d, i, &p, "Magenta / green", at + 1, -100, 100, 100, "%.0f");
        adj_slider(d, i, &p, "Yellow / blue", at + 2, -100, 100, 100, "%.0f");
        adj_check(e, i, &p, "Keep brightness", 9);
        break;
    }
    case IE_ADJUST_FILTER:
        adj_colour(d, i, &p, "Colour", 0);
        adj_slider(d, i, &p, "Density", 3, 0, 100, 100, "%.0f%%");
        adj_check(e, i, &p, "Keep brightness", 4);
        break;
    case IE_ADJUST_MIXER: {
        const bool mono = a->v[12] > 0.5f;
        e->adj_part = mono ? 0 : SDL_clamp(e->adj_part, 0, 2);
        ImGui::BeginDisabled(mono);
        ImGui::Combo("Output", &e->adj_part, mono ? "Grey\0" : "Red\0Green\0Blue\0");
        ImGui::EndDisabled();
        const int row = e->adj_part;
        adj_slider(d, i, &p, "From red", row * 3, -200, 200, 100, "%.0f%%");
        adj_slider(d, i, &p, "From green", row * 3 + 1, -200, 200, 100, "%.0f%%");
        adj_slider(d, i, &p, "From blue", row * 3 + 2, -200, 200, 100, "%.0f%%");
        adj_slider(d, i, &p, "Constant", 9 + row, -100, 100, 100, "%.0f%%");
        adj_check(e, i, &p, "Monochrome", 12);
        break;
    }
    case IE_ADJUST_SELECTIVE: {
        e->adj_part = SDL_clamp(e->adj_part, 0, 8);
        ImGui::Combo("Colours", &e->adj_part,
                     "Reds\0Yellows\0Greens\0Cyans\0Blues\0Magentas\0Whites\0Neutrals\0Blacks\0");
        const int at = e->adj_part * 4;
        adj_slider(d, i, &p, "Cyan", at, -100, 100, 100, "%.0f%%");
        adj_slider(d, i, &p, "Magenta", at + 1, -100, 100, 100, "%.0f%%");
        adj_slider(d, i, &p, "Yellow", at + 2, -100, 100, 100, "%.0f%%");
        adj_slider(d, i, &p, "Black", at + 3, -100, 100, 100, "%.0f%%");
        adj_check(e, i, &p, "Absolute amounts", 36);
        break;
    }
    case IE_ADJUST_GRADIENT: gradient_editor(e, i, &p); break;
    default: break;
    }
    ImGui::PopItemWidth();
}

/* Counts for a few milliseconds of each frame until it matches the picture. */
static void histogram_work(Editor *e) {
    ie_doc *d = e->h.doc;
    e->counting = !ie_doc_in_stroke(d);
    const Uint64 until = SDL_GetTicksNS() + 4 * SDL_NS_PER_MS;
    while (e->counting && SDL_GetTicksNS() < until) e->counting = !ie_histogram_step(&e->hist, d, 1);
}

static void histogram_plot(Editor *e) {
    const ie_histogram *h = &e->hist;
    const float w = SDL_min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 16.0f),
                high = ImGui::GetFontSize() * 4.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, high));
    ImGui::SetItemTooltip("How much of the picture has each level, black on the left: red, green, blue and "
                          "brightness");
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + high), ImGui::GetColorU32(ImGuiCol_FrameBg),
                      ImGui::GetStyle().FrameRounding);
    /* The two ends often hold far more than the rest, so they do not set the scale. */
    uint32_t most = 1;
    for (int v = 1; v < 255; v++) most = SDL_max(most, SDL_max(h->l[v], SDL_max(h->r[v], SDL_max(h->g[v], h->b[v]))));
    const uint32_t *const bins[4] = { h->l, h->r, h->g, h->b };
    static const ImU32 COL[4] = { IM_COL32(170, 170, 170, 255), IM_COL32(235, 80, 80, 210), IM_COL32(80, 200, 100, 210),
                                  IM_COL32(90, 140, 255, 210) };
    for (int c = 0; c < 4; c++) {
        ImVec2 line[256];
        for (int v = 0; v < 256; v++) {
            const float y = SDL_min((float)bins[c][v] / (float)most, 1.0f);
            line[v] = ImVec2(o.x + w * (float)v / 255, o.y + high - y * (high - 1));
            if (c == 0 && y > 0)
                dl->AddLine(line[v], ImVec2(line[v].x, o.y + high), IM_COL32(150, 150, 150, 90), w / 256 + 1);
        }
        dl->AddPolyline(line, 256, COL[c], 1.0f);
    }
}

void ed_view_items(Editor *e) {
    ImGui::MenuItem("Histogram", NULL, &e->histogram_on, !endless(e));
    ImGui::Separator();
    guides_menu(e->h.doc);
}

bool ed_counting(Editor *e) {
    const bool more = e->counting; /* said again by every frame that shows it */
    e->counting = false;
    if (e->text_on && e->text_wake > 0) {
        e->text_wake--;
        return true;
    }
    return more;
}

bool ed_adjusting(const Editor *e) { return ie_doc_layer_kind(e->h.doc, ie_doc_active(e->h.doc)) == IE_LAYER_ADJUST; }

void ed_properties(Editor *e) {
    const bool adjusting = ed_adjusting(e);
    if (endless(e) ? !adjusting : !adjusting && !e->histogram_on) return;
    ImGui::PushID("properties");
    if (!endless(e)) {
        histogram_work(e);
        histogram_plot(e);
    }
    if (adjusting) adjustment_panel(e, ie_doc_active(e->h.doc));
    ImGui::PopID();
}

void ed_layer_panel(Editor *e) {
    ie_doc *d = e->h.doc;
    const int a = ie_doc_active(d);
    if (ie_doc_layer_kind(d, a) == IE_LAYER_GROUP) {
        ie_layer_props p = *ie_doc_layer(d, a);
        if (ImGui::Checkbox("Blend with layers below", &p.pass_through)) {
            ed_settle(e);
            ie_doc_set_props(d, a, &p, "Group blending");
        }
    }
    const float gap = ImGui::GetStyle().ItemSpacing.x, bw = (ImGui::GetContentRegionAvail().x - gap * 3) / 4;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ImGui::GetStyle().FramePadding.x * 0.5f, ImGui::GetStyle().FramePadding.y));
    if (ImGui::Button("Group", ImVec2(bw, 0))) {
        ed_settle(e);
        ie_doc_add_group(d, "Group");
    }
    ImGui::SetItemTooltip("Add an empty group. " KEY_CTRL "+G puts the active layer into a new one.");
    ImGui::SameLine();
    const bool clip = ie_doc_layer(d, a)->clip;
    ImGui::BeginDisabled(!clip && !ie_doc_can_clip(d, a));
    if (clip) theme_push_choice(true);
    if (ImGui::Button("Clip", ImVec2(bw, 0))) toggle_clip(e);
    if (clip) theme_pop_choice();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Show this layer only where the layer below has pixels. Press again to release it.");
    ImGui::SameLine();
    if (ImGui::Button("Mask", ImVec2(bw, 0))) ImGui::OpenPopup("mask");
    ImGui::SameLine();
    if (ImGui::Button("Adjust", ImVec2(bw, 0))) ImGui::OpenPopup("adjust");
    ImGui::SetItemTooltip("Add an adjustment layer. With a selection it starts out limited to it.");
    ImGui::PopStyleVar();
    if (ImGui::BeginPopup("mask")) {
        mask_items(e);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("adjust")) {
        adjustment_items(e);
        ImGui::EndPopup();
    }
}

/* Children stand further right than their group, clipped layers than their base. */
static float row_indent(const ie_doc *d, int i) {
    return ((float)ie_doc_layer_depth(d, i) + (ie_doc_clip_base(d, i) >= 0 ? 1.0f : 0.0f)) * ImGui::GetFontSize() *
           0.9f;
}

void ed_row_begin(Editor *e, int i) {
    const float indent = row_indent(e->h.doc, i), em = ImGui::GetFontSize();
    if (indent > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
    if (ie_doc_clip_base(e->h.doc, i) < 0) return;
    /* A small arrow down to the layer it is clipped to. */
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float x = at.x - em * 0.5f, y = at.y + ImGui::GetFrameHeight() * 0.5f, s = em * 0.22f,
                line = SDL_max(1.0f, em * 0.09f);
    const ImU32 col = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImVec2 bend[3] = { ImVec2(x + s * 1.4f, y - s * 1.2f), ImVec2(x, y - s * 1.2f), ImVec2(x, y + s * 1.6f) };
    const ImVec2 tip[3] = { ImVec2(x - s, y + s * 0.6f), ImVec2(x, y + s * 1.6f), ImVec2(x + s, y + s * 0.6f) };
    ImGui::GetWindowDrawList()->AddPolyline(bend, 3, col, line);
    ImGui::GetWindowDrawList()->AddPolyline(tip, 3, col, line);
}

void ed_row_end(Editor *e, int i) {
    static const char *const KIND[] = { "", "group", "adjust", "text", "shape" };
    ie_doc *d = e->h.doc;
    const ie_layer_kind kind = ie_doc_layer_kind(d, i);
    const bool mask = ie_doc_has_mask(d, i);
    const float em = ImGui::GetFontSize(), right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float kx = right - (mask ? em * 1.8f : 0) - ImGui::CalcTextSize(KIND[kind]).x;
    const float name_end = ImGui::GetCursorPosX() + row_indent(d, i) + ImGui::GetFrameHeightWithSpacing() +
                           ImGui::CalcTextSize(ie_doc_layer(d, i)->name).x + em * 0.5f;
    if (kind != IE_LAYER_RASTER && name_end < kx) { /* a long name goes first */
        ImGui::SameLine(kx);
        ImGui::TextDisabled("%s", KIND[kind]);
    }
    if (!mask) return;
    ImGui::SameLine(right - em * 1.3f);
    const bool on = i == ie_doc_active(d) && ie_doc_target(d) == IE_TARGET_MASK;
    if (on) theme_push_choice(true);
    if (ImGui::SmallButton(ie_doc_layer(d, i)->mask_off ? "-" : "M")) {
        ed_settle(e);
        ie_doc_set_active(d, i);
        ie_doc_edit_mask(d, !on);
    }
    if (on) theme_pop_choice();
    ImGui::SetItemTooltip(on ? "Painting changes the mask. Click to paint on the layer."
                             : "Click to paint on the mask");
}

/* ---- per frame ---- */

void ed_update(Editor *e, bool idle) {
    idle = idle && !fx_ui_is_open();
    /* The transform tool always has the active layer in hand. */
    if (idle && e->h.tool == ED_TRANSFORM && !e->s.on && !ie_doc_in_stroke(e->h.doc) && !ImGui::IsAnyMouseDown() &&
        !ImGui::IsAnyItemActive())
        session_begin(e, true);
    /* Untouched and by now a very different zoom: take it up again from here. */
    Frame f;
    if (idle && e->s.on && e->drag == DRAG_NONE && !session_changed(&e->s) &&
        (!frame(e, &f) || f.k > 16 || f.k < 1.0 / 16))
        session_end(e, false);
    if (shape_tool(e->h.tool)) shape_update(e->shapes, &e->h, idle && !ie_doc_in_stroke(e->h.doc));
    if (e->h.tool == ED_SMART)
        if (const char *text = ai_select_update(e->h.doc, idle && !ie_doc_in_stroke(e->h.doc))) say(e, text);
}

static void two_lines(ImDrawList *dl, const ImVec2 *p, int n, bool closed) {
    const ImDrawFlags f = closed ? ImDrawFlags_Closed : ImDrawFlags_None;
    dl->AddPolyline(p, n, IM_COL32(0, 0, 0, 170), 3.0f, f);
    dl->AddPolyline(p, n, IM_COL32(255, 255, 255, 230), 1.0f, f);
}

static void handles(ImDrawList *dl, ImVec2 c, ImVec2 ax, ImVec2 ay) {
    const float r = handle_size();
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            if (!i && !j) continue;
            const ImVec2 p(c.x + ax.x * (float)i + ay.x * (float)j, c.y + ax.y * (float)i + ay.y * (float)j);
            dl->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(255, 255, 255, 255));
            dl->AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(0, 0, 0, 255));
        }
}

/* The lifted pixels in their new shape. */
static void preview(const Editor *e, ImDrawList *dl, const ie_warp *w) {
    const bool flat = !w->curved && SDL_fabs(w->p[0][0] + w->p[2][0] - w->p[1][0] - w->p[3][0]) < 1e-6 &&
                      SDL_fabs(w->p[0][1] + w->p[2][1] - w->p[1][1] - w->p[3][1]) < 1e-6;
    const int n = flat ? 1 : GRID;
    dl->PushTexture((ImTextureID)(intptr_t)e->s.tex);
    dl->PrimReserve(n * n * 6, (n + 1) * (n + 1));
    const ImDrawIdx first = (ImDrawIdx)dl->_VtxCurrentIdx;
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) {
            const double u = (double)i / n, v = (double)j / n;
            dl->PrimWriteVtx(shape_at(e, w, u, v), ImVec2((float)u * e->s.u, (float)v * e->s.v), IM_COL32_WHITE);
        }
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            const ImDrawIdx a = (ImDrawIdx)(first + j * (n + 1) + i), b = (ImDrawIdx)(a + 1),
                            d = (ImDrawIdx)(a + n + 1), c = (ImDrawIdx)(d + 1);
            const ImDrawIdx six[6] = { a, b, c, a, c, d };
            for (int k = 0; k < 6; k++) dl->PrimWriteIdx(six[k]);
        }
    dl->PopTexture();
}

/* A line across the shape at a fixed u (down) or v (across). */
static void shape_line(const Editor *e, ImDrawList *dl, const ie_warp *w, double at, bool down) {
    ImVec2 p[GRID + 1];
    for (int i = 0; i <= GRID; i++) {
        const double t = (double)i / GRID;
        p[i] = shape_at(e, w, down ? at : t, down ? t : at);
    }
    two_lines(dl, p, GRID + 1, false);
}

static void knob(ImDrawList *dl, ImVec2 p, float r, bool round) {
    if (round) {
        dl->AddCircleFilled(p, r, IM_COL32(255, 255, 255, 255));
        dl->AddCircle(p, r, IM_COL32(0, 0, 0, 255));
    } else {
        dl->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(255, 255, 255, 255));
        dl->AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(0, 0, 0, 255));
    }
}

/* The outline and handles of the transform tool. */
static void shape_overlay(const Editor *e, ImDrawList *dl, const ie_warp *w) {
    const TMode mode = e->drag != DRAG_NONE ? e->dmode : mode_ok(e, e->tmode) ? e->tmode : T_FREE;
    for (int i = 0; i < 2; i++) {
        shape_line(e, dl, w, i, true);
        shape_line(e, dl, w, i, false);
    }
    if (mode == T_WARP) {
        for (int i = 1; i < 3; i++) {
            shape_line(e, dl, w, i / 3.0, true);
            shape_line(e, dl, w, i / 3.0, false);
        }
        double mesh[16][2], m[6];
        session_mesh(&e->s, mesh);
        session_matrix(&e->s, m);
        ImVec2 p[16];
        for (int i = 0; i < 16; i++) {
            const Vec v = apply(m, mesh[i][0], mesh[i][1]);
            p[i] = to_win(e, v.x, v.y);
        }
        static const int CORNERS[4] = { 0, 3, 12, 15 };
        for (int corner : CORNERS) { /* lines to the corner's handles */
            const ImVec2 a[2] = { p[corner], p[corner % 4 ? corner - 1 : corner + 1] },
                         b[2] = { p[corner], p[corner / 4 ? corner - 4 : corner + 4] };
            two_lines(dl, a, 2, false);
            two_lines(dl, b, 2, false);
        }
        for (int i = 0; i < 16; i++) knob(dl, p[i], handle_size() * ((i % 4) % 3 || (i / 4) % 3 ? 0.8f : 1.0f), true);
    } else if (mode != T_FREE) {
        ImVec2 p[8];
        quad_points(e, p);
        for (int i = 0; i < 8; i++) knob(dl, p[i], handle_size(), false);
    } else {
        ImVec2 c, ax, ay;
        session_frame(e, &c, &ax, &ay);
        if (session_distorted(&e->s)) {
            const ImVec2 q[4] = { ImVec2(c.x - ax.x - ay.x, c.y - ax.y - ay.y),
                                  ImVec2(c.x + ax.x - ay.x, c.y + ax.y - ay.y),
                                  ImVec2(c.x + ax.x + ay.x, c.y + ax.y + ay.y),
                                  ImVec2(c.x - ax.x + ay.x, c.y - ax.y + ay.y) };
            two_lines(dl, q, 4, true);
        }
        handles(dl, c, ax, ay);
    }
}

/* The box, the path, or where the text starts. */
static void text_overlay(Editor *e, ImDrawList *dl) {
    const ie_text *t = &e->text;
    const int n = text_carets(e);
    int caret = -1;
    for (int i = 0; i < n; i++) {
        const ie_text_caret *c = &e->carets[i];
        if (caret < 0 && c->at >= e->caret) caret = i;
        if (c->at >= e->sel_from && c->at < e->sel_to)
            dl->AddQuadFilled(to_win(e, c->top[0], c->top[1]), to_win(e, c->far_top[0], c->far_top[1]),
                              to_win(e, c->far_bottom[0], c->far_bottom[1]), to_win(e, c->bottom[0], c->bottom[1]),
                              IM_COL32(70, 140, 255, 90));
    }
    if (caret >= 0) {
        const ie_text_caret *c = &e->carets[caret];
        const ImVec2 p[2] = { to_win(e, c->top[0], c->top[1]), to_win(e, c->bottom[0], c->bottom[1]) };
        two_lines(dl, p, 2, false);
    }
    if (t->path_n > 1) {
        const bool closed = (t->path[0].flags & IE_ANCHOR_CLOSED) != 0;
        for (int i = 0; i + 1 < t->path_n + (closed ? 1 : 0); i++) {
            const ie_anchor *a = &t->path[i], *b = &t->path[(i + 1) % t->path_n];
            ImVec2 p[33];
            for (int k = 0; k <= 32; k++) {
                const double u = k / 32.0, v = 1 - u;
                const double w0 = v * v * v, w1 = 3 * v * v * u, w2 = 3 * v * u * u, w3 = u * u * u;
                p[k] = to_win(e, w0 * a->x + w1 * a->out_x + w2 * b->in_x + w3 * b->x,
                              w0 * a->y + w1 * a->out_y + w2 * b->in_y + w3 * b->y);
            }
            two_lines(dl, p, 33, false);
        }
    } else if (t->box_w > 0) {
        const double w = t->box_w, h = box_tall(t);
        const double corner[5][2] = { { 0, 0 }, { w, 0 }, { w, h }, { 0, h }, { 0, 0 } };
        ImVec2 p[5];
        for (int i = 0; i < 5; i++) {
            const Vec v = box_point(t, corner[i][0], corner[i][1]);
            p[i] = to_win(e, v.x, v.y);
        }
        two_lines(dl, p, 5, false);
        knob(dl, p[2], handle_size(), false);
    }
}

static void guides_overlay(const Editor *e, const GuideMap &map, ImDrawList *dl) {
    guides_draw_grid(map, dl);
    if (settings()->show_guides) {
        ie_guide g[IE_MAX_GUIDES];
        const int n = ie_doc_guides(e->h.doc, g, IE_MAX_GUIDES);
        guides_draw_lines(map, dl, g, n, e->drag == DRAG_GUIDE ? e->guide_index : -1);
    }
    if (e->drag != DRAG_NONE && e->drag != DRAG_GUIDE) {
        if (e->stuck_x) guides_draw_snap(map, dl, true, e->stuck_at_x);
        if (e->stuck_y) guides_draw_snap(map, dl, false, e->stuck_at_y);
    }
    if (e->drag == DRAG_GUIDE && guide_stays(e)) guides_draw_guide(map, dl, e->guide);
}

void ed_overlay(Editor *e, float mx, float my, bool over) {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const SDL_FRect &a = e->h.area;
    dl->PushClipRect(ImVec2(a.x, a.y), ImVec2(a.x + a.w, a.y + a.h));
    ImVec2 c, ax, ay;
    Vec mid;
    if (fx_ui_centre(&mid.x, &mid.y)) {
        const ImVec2 p = to_win(e, mid.x, mid.y);
        const float r = handle_size() * 2;
        const ImVec2 h[2] = { ImVec2(p.x - r, p.y), ImVec2(p.x + r, p.y) },
                     v[2] = { ImVec2(p.x, p.y - r), ImVec2(p.x, p.y + r) };
        two_lines(dl, h, 2, false);
        two_lines(dl, v, 2, false);
    }
    if (e->h.tool == ED_SMART) {
        if (e->drag == DRAG_PICK && e->far) { /* the box being dragged */
            const ImVec2 p = to_win(e, e->from.x, e->from.y), q = to_win(e, e->to.x, e->to.y);
            const ImVec2 box[4] = { p, ImVec2(q.x, p.y), q, ImVec2(p.x, q.y) };
            two_lines(dl, box, 4, true);
        }
        double xy[32][2];
        bool in[32];
        const int n = ai_select_points(e->h.doc, xy, in, 32);
        for (int i = 0; i < n; i++) { /* green takes a place in, red leaves it out */
            const ImVec2 p = to_win(e, xy[i][0], xy[i][1]);
            dl->AddCircleFilled(p, handle_size() * 0.8f, IM_COL32(255, 255, 255, 230));
            dl->AddCircleFilled(p, handle_size() * 0.55f,
                                in[i] ? IM_COL32(40, 170, 70, 255) : IM_COL32(210, 50, 50, 255));
        }
    }
    if (e->s.on) {
        const ie_warp w = session_warp(&e->s);
        if (e->s.tex) preview(e, dl, &w);
    }
    /* Over the picture that is being dragged, under the handles. */
    const GuideMap map = endless(e) ? GuideMap{} : guide_map(e);
    if (!endless(e)) guides_overlay(e, map, dl);
    if (e->s.on && e->h.tool == ED_TRANSFORM) {
        const ie_warp w = session_warp(&e->s);
        shape_overlay(e, dl, &w);
    }
    if (e->drag == DRAG_SHAPE && e->far) {
        double b[4];
        shape_box(e, b);
        const ImVec2 p = to_win(e, b[0], b[1]), q = to_win(e, b[2], b[3]);
        ImVec2 pts[64];
        int n = 4;
        if (e->h.tool == ED_ELLIPSE)
            for (n = 0; n < 64; n++) {
                const float t = (float)n * SDL_PI_F / 32;
                pts[n] = ImVec2((p.x + q.x) / 2 + (q.x - p.x) / 2 * SDL_cosf(t),
                                (p.y + q.y) / 2 + (q.y - p.y) / 2 * SDL_sinf(t));
            }
        else {
            pts[0] = p;
            pts[1] = ImVec2(q.x, p.y);
            pts[2] = q;
            pts[3] = ImVec2(p.x, q.y);
        }
        two_lines(dl, pts, n, true);
    }
    if (e->drag == DRAG_LASSO && e->path_n > 1) {
        dl->PathClear();
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < e->path_n; i++) dl->PathLineTo(to_win(e, e->path[i * 2], e->path[i * 2 + 1]));
            dl->PathStroke(pass ? IM_COL32(255, 255, 255, 230) : IM_COL32(0, 0, 0, 170), pass ? 1.0f : 3.0f);
        }
    }
    if (e->drag == DRAG_LINE && e->far) {
        const ImVec2 p[2] = { to_win(e, e->from.x, e->from.y), to_win(e, e->to.x, e->to.y) };
        two_lines(dl, p, 2, false);
        dl->AddCircleFilled(p[0], 5,
                            IM_COL32(to_byte(e->h.colour[0]), to_byte(e->h.colour[1]), to_byte(e->h.colour[2]), 255));
        dl->AddCircle(p[0], 6, IM_COL32(255, 255, 255, 255));
        dl->AddCircleFilled(p[1], 5,
                            IM_COL32(to_byte(e->grad_to[0]), to_byte(e->grad_to[1]), to_byte(e->grad_to[2]), 255));
        dl->AddCircle(p[1], 6, IM_COL32(255, 255, 255, 255));
    }
    if (e->crop_on) {
        const ImVec2 p = to_win(e, e->crop[0], e->crop[1]), q = to_win(e, e->crop[2], e->crop[3]);
        const ImU32 dark = IM_COL32(0, 0, 0, 140);
        dl->AddRectFilled(ImVec2(a.x, a.y), ImVec2(a.x + a.w, p.y), dark);
        dl->AddRectFilled(ImVec2(a.x, q.y), ImVec2(a.x + a.w, a.y + a.h), dark);
        dl->AddRectFilled(ImVec2(a.x, p.y), ImVec2(p.x, q.y), dark);
        dl->AddRectFilled(ImVec2(q.x, p.y), ImVec2(a.x + a.w, q.y), dark);
        const ImVec2 r[4] = { p, ImVec2(q.x, p.y), q, ImVec2(p.x, q.y) };
        two_lines(dl, r, 4, true);
        crop_frame(e, &c, &ax, &ay);
        handles(dl, c, ax, ay);
    }
    if (uses_source(e) && e->clone_set) {
        Vec src, by;
        ImVec2 s(-1e6f, -1e6f);
        if (from_node(e, e->clone_node, e->clone_src, &src)) s = to_win(e, src.x, src.y);
        const bool stroke = ie_doc_in_stroke(e->h.doc);
        if ((stroke || (e->clone_fixed && e->clone_have)) && (over || stroke) && clone_way(e, &by)) {
            const double z = canvas_zoom(e->h.view, e->h.doc) / e->h.density;
            s = ImVec2(mx + (float)(by.x * z), my + (float)(by.y * z));
        }
        const ImVec2 h[2] = { ImVec2(s.x - 7, s.y), ImVec2(s.x + 7, s.y) },
                     v[2] = { ImVec2(s.x, s.y - 7), ImVec2(s.x, s.y + 7) };
        two_lines(dl, h, 2, false);
        two_lines(dl, v, 2, false);
    }
    if (shape_tool(e->h.tool)) shape_overlay(e->shapes, &e->h, e->h.tool == ED_PEN, dl, shape_to_win, e, mx, my);
    if (e->text_on) text_overlay(e, dl);
    dl->PopClipRect();
    if (ed_ruler_size(e) > 0) guides_draw_rulers(map, dl, mx, my);
}

/* ---- the selection's outline ---- */

bool ed_animated(const Editor *e) { return ie_doc_has_selection(e->h.doc); }

/* Find the screen pixels on the inside of the edge, one sample per pixel. */
static void find_outline(Editor *e, const SDL_FRect &area) {
    const int w = (int)area.w, h = (int)area.h;
    const double z = canvas_zoom(e->h.view, e->h.doc);
    double ox, oy;
    canvas_to_doc(e->h.view, e->h.doc, area.x + 0.5f, area.y + 0.5f, &ox, &oy);
    const int dw = ie_doc_width(e->h.doc), dh = ie_doc_height(e->h.doc);
    const bool wrap = ie_doc_mode(e->h.doc) == IE_CANVAS_WRAP; /* show it in every repeat */
    const ie_tile_store *sel = ie_doc_selection(e->h.doc);
    e->ants_n = 0;
    uint8_t *seen = NULL; /* infinite: the selection in view */
    const double seen_x = SDL_floor(ox), seen_y = SDL_floor(oy);
    const int seen_w = (int)(SDL_floor(ox + (w - 1) / z) - seen_x) + 1,
              seen_h = (int)(SDL_floor(oy + (h - 1) / z) - seen_y) + 1;
    if (endless(e)) {
        seen = (uint8_t *)SDL_malloc((size_t)seen_w * (size_t)seen_h);
        if (!seen || !ie_doc_read_selection(e->h.doc, (int64_t)seen_x, (int64_t)seen_y, seen_w, seen_h, seen)) {
            SDL_free(seen);
            return;
        }
    }
    uint8_t *rows = (uint8_t *)SDL_calloc(3, (size_t)w + 2); /* above, this one, below; one clear pixel each side */
    int *col = (int *)SDL_malloc((size_t)w * sizeof(int));
    if (rows && col) {
        if (seen)
            for (int x = 0; x < w; x++) col[x] = (int)(SDL_floor(ox + x / z) - seen_x);
        else
            for (int x = 0; x < w; x++) {
                double v = SDL_floor(ox + x / z);
                if (wrap) v -= SDL_floor(v / dw) * dw;
                col[x] = v >= 0 && v < dw ? (int)v : -1;
            }
        uint8_t *up = rows, *at = rows + w + 2, *dn = rows + (w + 2) * 2;
        for (int y = -1; y <= h; y++) {
            /* dn becomes row y + 1; afterwards at is row y. */
            double v = SDL_floor(oy + (y + 1) / z);
            if (wrap) v -= SDL_floor(v / dh) * dh;
            SDL_memset(dn, 0, (size_t)w + 2);
            if (seen && y + 1 < h) {
                const uint8_t *t = seen + (size_t)(v - seen_y) * (size_t)seen_w;
                for (int x = 0; x < w; x++) dn[x + 1] = t[col[x]] >= 128;
            } else if (y + 1 < h && v >= 0 && v < dh) {
                const int sy = (int)v;
                int have = -1;
                const uint8_t *t = NULL;
                for (int x = 0; x < w; x++) {
                    if (col[x] < 0) continue;
                    if (col[x] / IE_TILE_SIZE != have) {
                        have = col[x] / IE_TILE_SIZE;
                        const ie_tile *tile = ie_tile_store_get(sel, ie_key(0, have, sy / IE_TILE_SIZE));
                        t = tile ? (const uint8_t *)ie_tile_data(tile) + (sy % IE_TILE_SIZE) * IE_TILE_SIZE : NULL;
                    }
                    dn[x + 1] = t && t[col[x] % IE_TILE_SIZE] >= 128;
                }
            }
            for (int x = 1; y >= 0 && y < h && x <= w; x++) {
                if (!at[x] || (at[x - 1] && at[x + 1] && up[x] && dn[x])) continue;
                if (e->ants_n == e->ants_cap) {
                    const int cap = e->ants_cap ? e->ants_cap * 2 : 8192;
                    if (cap > 1 << 20) break;
                    SDL_FPoint *p = (SDL_FPoint *)SDL_realloc(e->ants, (size_t)cap * sizeof *p);
                    if (p) e->ants = p;
                    SDL_FPoint *q = (SDL_FPoint *)SDL_realloc(e->ants_a, (size_t)cap * sizeof *q);
                    if (q) e->ants_a = q;
                    SDL_FPoint *r = (SDL_FPoint *)SDL_realloc(e->ants_b, (size_t)cap * sizeof *r);
                    if (r) e->ants_b = r;
                    if (!p || !q || !r) break;
                    e->ants_cap = cap;
                }
                e->ants[e->ants_n++] = SDL_FPoint{ area.x + (float)(x - 1), area.y + (float)y };
            }
            uint8_t *t = up;
            up = at;
            at = dn;
            dn = t;
        }
    }
    SDL_free(seen);
    SDL_free(rows);
    SDL_free(col);
}

void ed_draw_selection(Editor *e) {
    if (!ie_doc_has_selection(e->h.doc) || e->s.on) return;
    const float k = e->h.density;
    const SDL_FRect area = { SDL_roundf(e->h.area.x * k), SDL_roundf(e->h.area.y * k), SDL_roundf(e->h.area.w * k),
                             SDL_roundf(e->h.area.h * k) };
    double ox, oy;
    canvas_to_doc(e->h.view, e->h.doc, 0, 0, &ox, &oy);
    const double z = canvas_zoom(e->h.view, e->h.doc);
    const uint32_t v = ie_doc_selection_version(e->h.doc);
    const int32_t node = endless(e) ? ie_doc_view(e->h.doc)->node : 0;
    if (e->ants_node != node || e->ants_doc != e->h.doc || e->ants_version != v || e->ants_ox != ox ||
        e->ants_oy != oy || e->ants_zoom != z || SDL_memcmp(&area, &e->ants_area, sizeof area)) {
        find_outline(e, area);
        e->ants_doc = e->h.doc;
        e->ants_version = v;
        e->ants_node = node;
        e->ants_ox = ox;
        e->ants_oy = oy;
        e->ants_zoom = z;
        e->ants_area = area;
    }
    const int phase = (int)(SDL_GetTicks() / 120 % 8);
    int na = 0, nb = 0;
    for (int i = 0; i < e->ants_n; i++) {
        const SDL_FPoint p = e->ants[i];
        if (((int)p.x + (int)p.y + 8 - phase) % 8 < 4)
            e->ants_a[na++] = p;
        else
            e->ants_b[nb++] = p;
    }
    SDL_SetRenderDrawColor(e->h.ren, 0, 0, 0, 255);
    if (na) SDL_RenderPoints(e->h.ren, e->ants_a, na);
    SDL_SetRenderDrawColor(e->h.ren, 255, 255, 255, 255);
    if (nb) SDL_RenderPoints(e->h.ren, e->ants_b, nb);
}
