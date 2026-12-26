/* SPDX-License-Identifier: MIT */
/* The application window: menus, tools, panels and input. C-style C++, only
 * because Dear ImGui is C++. All image logic lives in the C core. */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "imgui.h"
#include "imgui_internal.h" /* InputEventsQueue */
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include "action_ui.h"
#include "ai_settings.h"
#include "ai_ui.h"
#include "autosave.h"
#include "brush_presets.h"
#include "brush_ui.h"
#include "canvas.h"
#include "clipboard.h"
#include "colour_panel.h"
#include "colour_ui.h"
#include "style_ui.h"
#include "effects_ui.h"
#include "edit_tools.h"
#include "files.h"
#include "font_list.h"
#include "gfx.h"
#include "gpu_warm.h"
#include "material_ws.h"
#include "settings.h"
#include "settings_ui.h"
#include "startup.h"
#include "theme.h"
#include "titlebar.h"
#include "print_ui.h"
#include "touch.h"
#if defined(IE_MOBILE)
#  include "mobile.h"
#  include "phone_files.h"
#endif
#include "ie/ie_layout.h"
#include "ie/ie_doc.h"
#include "ie/ie_examples.h"
#include "ie/ie_io.h"
#include "ie/ie_print.h"
#include "ie/ie_run.h"

#ifndef IE_VERSION
#  define IE_VERSION "dev"
#endif
#define APP_NAME "White Room"
#define APP_ID   "io.github.isnotnullable.whiteroom"

enum Tool {
    TOOL_BRUSH,
    TOOL_ERASER,
    TOOL_FILL,
    TOOL_PICKER,
    TOOL_PAN,
    TOOL_EDIT, /* the first tool of edit_tools.h; the others follow in its order */
    TOOL_MASK = TOOL_EDIT + ED_TOOL_COUNT,
    TOOL_COUNT
};
static const struct {
    const char *name, *key, *help;
} TOOLS[TOOL_COUNT] = {
    { "Brush", "B", "Paint on the active layer" },
    { "Eraser", "E", "Make the active layer transparent" },
    { "Fill", "G", "Fill an area of similar colour on the active layer" },
    { "Picker", "I", "Take a colour from the image. Also Alt+click with any tool" },
    { "Pan", "H", "Move the view. Also Space+drag or middle-mouse drag" },
    { "Rectangle", "R", "Select a rectangle" },
    { "Ellipse", "O", "Select an ellipse" },
    { "Lasso", "L", "Select an area by drawing around it" },
    { "Wand", "W", "Select an area of similar colour" },
    { "AI select", "A", "Click an object to select it. Runs on this computer" },
    { "Move", "V", "Move the layer or the selected pixels" },
    { "Transform", "T", "Scale, turn, skew, warp and move the layer or the selected pixels" },
    { "Crop", "C", "Cut the image down to a rectangle" },
    { "Gradient", "D", "Drag out a blend between two colours" },
    { "Text", "X", "Write text, or click a text to change it" },
    { "Shape", "U", "Drag out rectangles, ellipses, polygons, stars and lines that stay editable" },
    { "Pen", "P", "Draw paths with straight and curved pieces, or change the points of a shape" },
    { "Clone", "S", "Paint with pixels from another place. Alt+click sets the place" },
    { "Heal", "J", "Paint over spots and scratches to replace them with fitting texture" },
    { "Smudge", "M", "Drag the picture along, like a finger through wet paint" },
    { "Dodge", "Y", "Make parts of the picture lighter" },
    { "Burn", "N", "Make parts of the picture darker" },
    { "AI mask", "K", "Mark the area that the AI tools should replace" },
};
static const struct {
    const char *name, *help;
} BLENDS[IE_BLEND_COUNT] = {
    { "Normal", "Covers what is below" },
    { "Multiply", "Darkens, like two slides on top of each other. White changes nothing" },
    { "Screen", "Brightens, like two projectors on one wall. Black changes nothing" },
    { "Overlay", "Multiply in the shadows and Screen in the lights of what is below" },
    { "Darken", "Keeps the darker value of each colour channel" },
    { "Lighten", "Keeps the lighter value of each colour channel" },
    { "Colour dodge", "Brightens what is below, up to glaring highlights" },
    { "Colour burn", "Darkens what is below and makes its colours stronger" },
    { "Hard light", "Like a harsh lamp in the colour of this layer" },
    { "Soft light", "Like a soft lamp in the colour of this layer" },
    { "Difference", "How far the two colours are apart. White inverts what is below" },
    { "Exclusion", "Like Difference with less contrast" },
    { "Hue", "The hue of this layer, all else from below" },
    { "Saturation", "The saturation of this layer, all else from below" },
    { "Colour", "The hue and saturation of this layer, the brightness from below" },
    { "Luminosity", "The brightness of this layer, the colour from below" },
    { "Dissolve", "Turns see-through parts into grain" },
    { "Linear burn", "Darkens by taking away light. White changes nothing" },
    { "Add", "Adds the light of both, also called linear dodge. Good for fire and glow" },
    { "Darker colour", "Keeps the darker of the two colours as a whole" },
    { "Lighter colour", "Keeps the lighter of the two colours as a whole" },
    { "Vivid light", "Colour burn below middle grey, Colour dodge above it" },
    { "Linear light", "Takes away light below middle grey, adds light above it" },
    { "Pin light", "Darken below middle grey, Lighten above it" },
    { "Hard mix", "Leaves only the eight strongest colours" },
    { "Subtract", "Takes this layer's light away from what is below" },
    { "Divide", "Brightens by this layer. Removes a colour cast or uneven light" },
    { "Soft darken", "Like Darken, with a gentle change where the two meet" },
    { "Soft lighten", "Like Lighten, with a gentle change where the two meet" },
    { "Exposure", "Paint light: brighter grey opens up by two stops, darker closes. Highlights are never cut off" },
    { "Local contrast", "Paint contrast: brighter grey raises it, darker grey lowers it" },
    { "Shade", "Darkens by how light this layer looks and leaves the hue and saturation alone" },
    { "Tint", "The colour of this layer, with the lightness the eye sees kept from below" },
    { "Tone", "The lightness the eye sees from this layer, the colour from below" },
};
/* In the order of the list. A name starts a new part. */
static const struct {
    const char *part;
    ie_blend mode;
} BLEND_LIST[] = {
    { NULL, IE_BLEND_NORMAL },
    { NULL, IE_BLEND_DISSOLVE },
    { "Darker", IE_BLEND_DARKEN },
    { NULL, IE_BLEND_MULTIPLY },
    { NULL, IE_BLEND_COLOUR_BURN },
    { NULL, IE_BLEND_LINEAR_BURN },
    { NULL, IE_BLEND_DARKER_COLOUR },
    { NULL, IE_BLEND_SOFT_DARKEN },
    { NULL, IE_BLEND_SHADE },
    { "Lighter", IE_BLEND_LIGHTEN },
    { NULL, IE_BLEND_SCREEN },
    { NULL, IE_BLEND_COLOUR_DODGE },
    { NULL, IE_BLEND_ADD },
    { NULL, IE_BLEND_LIGHTER_COLOUR },
    { NULL, IE_BLEND_SOFT_LIGHTEN },
    { "Contrast and light", IE_BLEND_OVERLAY },
    { NULL, IE_BLEND_SOFT_LIGHT },
    { NULL, IE_BLEND_HARD_LIGHT },
    { NULL, IE_BLEND_VIVID_LIGHT },
    { NULL, IE_BLEND_LINEAR_LIGHT },
    { NULL, IE_BLEND_PIN_LIGHT },
    { NULL, IE_BLEND_HARD_MIX },
    { NULL, IE_BLEND_EXPOSURE },
    { NULL, IE_BLEND_CONTRAST },
    { "Compare", IE_BLEND_DIFFERENCE },
    { NULL, IE_BLEND_EXCLUSION },
    { NULL, IE_BLEND_SUBTRACT },
    { NULL, IE_BLEND_DIVIDE },
    { "Colour", IE_BLEND_HUE },
    { NULL, IE_BLEND_SATURATION },
    { NULL, IE_BLEND_COLOUR },
    { NULL, IE_BLEND_LUMINOSITY },
    { NULL, IE_BLEND_TINT },
    { NULL, IE_BLEND_TONE },
};
static_assert(SDL_arraysize(BLEND_LIST) == IE_BLEND_COUNT, "every blend mode is in the list once");

/* What to do once unsaved changes have been dealt with. */
enum Next { NEXT_NONE, NEXT_INFINITE, NEXT_CLOSE, NEXT_QUIT };
enum Dialog { DIALOG_NONE, DIALOG_OPEN, DIALOG_SAVE, DIALOG_IMPORT, DIALOG_BRUSH_TIP, DIALOG_BRUSH_TEXTURE };
enum Popup {
    POPUP_NONE,
    POPUP_NEW,
    POPUP_UNSAVED,
    POPUP_ERROR,
    POPUP_PATH,
    POPUP_OVERWRITE,
    POPUP_ABOUT,
    POPUP_RECOVER,
    POPUP_NOTE /* what a file did not keep; uses App.message */
};

/* An open document. While it shows, App has what is marked with *, and the
 * modules of the program have the rest. */
struct Tab {
    int id;                  /* never used twice */
    ie_doc *doc;             /* always right */
    char *path;              /* * */
    bool simplified;         /* * */
    bool fitted, fit_wanted; /* * */
    int number;              /* tells images without a file apart */
    bool fresh;              /* nobody asked for it: the empty image of the start */
    bool given_up;           /* quitting: its changes are not wanted */
    bool material;           /* the material workspace was open */
    canvas_place place;
    colour_ui_view colours; /* * */
    ai_ui_doc *ai;
    autosave_doc *kept; /* always right */
};
enum { MAX_TABS = 64 };

struct Opening {
    char *path;
    bool layer;
}; /* a file to open, or to import as a layer */

struct App {
    SDL_Window *win;
    SDL_Renderer *ren;
    canvas *view;
    matws *material; /* the 3D and shader workspace */
    ie_doc *doc;
    Editor *ed;
    Tab tabs[MAX_TABS];
    int tab_count, tab;    /* tabs[tab].doc == doc */
    int tab_ids;           /* the last one given out */
    int tab_drawn;         /* id of the one that the strip has as chosen, 0 = not known */
    int example;           /* the one to open after the frame, + 1 */
    int go_tab, close_tab; /* ids that were clicked, dealt with after the frame */
    char *path;            /* file the document belongs to, or NULL */
    bool simplified;       /* that file holds more than the document does */
    Uint32 ev_dialog;      /* event type for file dialog results */

    Tool tool;
    ie_brush brush;
    float smoothing; /* of the brush and eraser, 0..1 */
    float colour[3]; /* sRGB 0..1 */
    ColourPanel colours;
    bool sampling; /* the picker goes back to sample_back after one pick */
    Tool sample_back;
    int fill_tolerance;

    SDL_FRect area; /* canvas, in window coordinates */
    float mx, my;   /* mouse, in window coordinates */
    float pen_pressure;
    float canvas_share; /* the rest of the area is the material workspace */
    bool masking;       /* painting the mask, from (mask_x, mask_y) */
    double mask_x, mask_y;
    bool panning, space, picking, fit_wanted, popup_open;
    int cursor;

    Next next;
    Opening *opening; /* files that wait for their turn */
    int opening_count, opening_at;
    int opening_failed;
    char opening_why[1500]; /* one line for each that failed */
    int deleting;           /* the copy that Delete was pressed for once, or -1 */
    Dialog dialog;          /* a system file dialog is showing */
    Popup want_popup;
    char message[1500];
    char path_input[1024];
    char *overwrite_path;
    char *save_path; /* write this file after the next frame */
    char status[256];
    int new_w, new_h, new_bg, new_kind, new_dpi, new_deep;
    int new_paper; /* see ie_paper_at; -1 = a size in pixels */
    bool new_landscape;
    int rename; /* layer being renamed, or -1 */
    bool rename_focus;
    char rename_text[IE_LAYER_NAME_MAX];
    bool running, quit_wanted;
    bool drawing;         /* inside frame() */
    bool asleep;          /* in the background */
    bool keeping;         /* unsaved work is still being put away */
    int drawn_w, drawn_h; /* window size of the last frame */

    touch fingers;
    bool pen_seen;
    bool menus_open, menu_used;
    bool fitted;       /* the whole picture shows, and should go on showing */
    bool touch_ui;     /* sizes for fingers */
    int sheet;         /* the phone layout's open panel, see phone_layout */
    ImRect sheet_hold; /* dragging here never scrolls */
    char told[256];    /* the status that shows over the picture, */
    Uint64 told_at;    /* and since when, in ms */
};

/* ---- small helpers ---- */

static void set_status(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    SDL_vsnprintf(a->status, sizeof a->status, fmt, ap);
    va_end(ap);
}

static void show_error(App *a, const char *text) {
    SDL_strlcpy(a->message, text, sizeof a->message);
    a->want_popup = POPUP_ERROR;
}

static void show_note(App *a, const char *text) {
    SDL_strlcpy(a->message, text, sizeof a->message);
    a->want_popup = POPUP_NOTE;
}

static void set_path(char **dst, const char *src) {
    char *copy = src ? SDL_strdup(src) : NULL; /* src may be *dst */
    SDL_free(*dst);
    *dst = copy;
}

static float density(const App *a) {
    const float d = SDL_GetWindowPixelDensity(a->win);
    return d > 0.0f ? d : 1.0f;
}

static bool in_canvas(const App *a, float x, float y) {
    return x >= a->area.x && y >= a->area.y && x < a->area.x + a->area.w && y < a->area.y + a->area.h;
}

/* Flat enough for a picture file. With 32 bits the project comes first, because
 * common picture files hold less. */
static bool doc_is_flat(const App *a) { return ie_doc_is_flat(a->doc) && ie_doc_format(a->doc) != IE_FMT_RGBA32F; }
static bool endless(const App *a) { return ie_doc_mode(a->doc) == IE_CANVAS_INFINITE; }
/* The extension that keeps everything there is. */
static const char *full_ext(const App *a) { return endless(a) ? ".iem" : doc_is_flat(a) ? ".png" : ".ora"; }

static EditTool edit_tool(Tool t) { return t >= TOOL_EDIT && t != TOOL_MASK ? (EditTool)(t - TOOL_EDIT) : ED_NONE; }

/* Why a tool cannot be used on this document, or NULL. */
static const char *tool_problem(const App *a, Tool t) {
    if (!endless(a)) return NULL;
    return t == TOOL_MASK || edit_tool(t) == ED_SMART || edit_tool(t) == ED_SHAPE || edit_tool(t) == ED_PEN
               ? ED_NEEDS_SIZE
           : edit_tool(t) == ED_CROP ? ED_NO_EDGES
                                     : NULL;
}

static void pick_tool(App *a, Tool t) {
    if (ie_doc_in_stroke(a->doc)) return;
    if (const char *why = tool_problem(a, t)) {
        set_status(a, "%s", why);
        return;
    }
    a->tool = t;
    a->sampling = false;
    ed_set_tool(a->ed, edit_tool(t));
}

/* ---- documents and files ---- */

static void do_next(App *a);
static void make_infinite(App *a);
static void write_file(App *a, const char *path);
static void write_now(App *a);
static void end_stroke(App *a);
static void request(App *a, Next n);
static bool ask_about_rest(App *a);

static const struct {
    ie_format fmt;
    int bits;
    const char *name, *help;
} DEPTHS[3] = { { IE_FMT_RGBA8, 8, "8 bits per channel", "Smaller and faster, and enough for most pictures" },
                { IE_FMT_RGBA16, 16, "16 bits per channel",
                  "Smooth gradients through many edits. Takes twice the memory." },
                { IE_FMT_RGBA32F, 32, "32 bits per channel (HDR)",
                  "Light brighter than white, for HDR photos and renderings. Takes four times the memory." } };
static int bits_of(const ie_doc *d) {
    for (const auto &k : DEPTHS)
        if (k.fmt == ie_doc_format(d)) return k.bits;
    return 8;
}
static ie_format format_for_new(void) {
    for (const auto &k : DEPTHS)
        if (k.bits == settings()->new_bits) return k.fmt;
    return IE_FMT_RGBA8;
}
/* The most bits per channel that this kind of file keeps. */
static int bits_in_file(ie_file_kind kind) {
    switch (kind) {
    case IE_FILE_ORA:
    case IE_FILE_IEM:
    case IE_FILE_PSD:
    case IE_FILE_TIFF:
    case IE_FILE_EXR:
    case IE_FILE_HDR: return 32;
    case IE_FILE_PNG: return 16;
    default: return 8;
    }
}

static ie_doc *make_endless(bool transparent) {
    const uint8_t white[4] = { 255, 255, 255, 255 }, clear[4] = { 0, 0, 0, 0 };
    ie_doc *d = ie_doc_new_infinite(transparent ? clear : white);
    if (d && !(ie_doc_load_format(d, format_for_new()) && ie_doc_load_solid_layer(d, "Layer 1", clear))) {
        ie_doc_free(d);
        d = NULL;
    }
    if (d) {
        ie_doc_set_srgb_blending(d, ie_doc_format(d) != IE_FMT_RGBA32F); /* as other programs do */
        ie_doc_mark_saved(d);
    }
    return d;
}

static ie_doc *make_doc(int w, int h, bool transparent, bool wrap) {
    const uint8_t white[4] = { 255, 255, 255, 255 }, clear[4] = { 0, 0, 0, 0 };
    ie_doc *d = ie_doc_new(w, h);
    if (d && !(ie_doc_load_format(d, format_for_new()) && ie_doc_set_wrap(d, wrap) &&
               ie_doc_load_solid_layer(d, "Background", transparent ? clear : white))) {
        ie_doc_free(d);
        d = NULL;
    }
    if (d) {
        ie_doc_set_srgb_blending(d, ie_doc_format(d) != IE_FMT_RGBA32F); /* as other programs do */
        ie_doc_mark_saved(d);
    }
    return d;
}

static const char *tab_path(const App *a, int i) { return i == a->tab ? a->path : a->tabs[i].path; }
/* Valid until the next call. */
static const char *tab_name(const App *a, int i) {
    static char text[32];
    if (tab_path(a, i)) return app_basename(tab_path(a, i));
    if (a->tabs[i].number < 2) return "Untitled";
    SDL_snprintf(text, sizeof text, "Untitled %d", a->tabs[i].number);
    return text;
}

/* The lowest number that no other image without a file has. */
static int free_number(const App *a, int me) {
    for (int n = 1;; n++) {
        bool used = false;
        for (int i = 0; i < a->tab_count; i++) used = used || (i != me && !tab_path(a, i) && a->tabs[i].number == n);
        if (!used) return n;
    }
}

static void update_title(App *a) {
    static char last[1200];
    char t[1200];
    SDL_snprintf(t, sizeof t, "%s%s - %s %s", ie_doc_modified(a->doc) ? "*" : "", tab_name(a, a->tab), APP_NAME,
                 IE_VERSION);
    if (SDL_strcmp(t, last) != 0) {
        SDL_SetWindowTitle(a->win, t);
        SDL_strlcpy(last, t, sizeof last);
    }
}

/* The empty image of the start, as long as nothing was done to it. */
static bool untouched(const App *a) {
    return a->tabs[a->tab].fresh && !a->path && !ie_doc_modified(a->doc) && !ie_doc_can_undo(a->doc) &&
           !ie_doc_can_redo(a->doc);
}

/* There is an image that closing would take away. */
static bool can_close(const App *a) { return a->tab_count > 1 || !untouched(a); }

/* The modules go on with a->doc, which is another one than before. */
static void doc_shows(App *a) {
    a->rename = -1;
    a->picking = a->panning = a->masking = false;
    canvas_reset(a->view);
    matws_document_changed(a->material, a->doc);
    if (tool_problem(a, a->tool)) pick_tool(a, TOOL_BRUSH);
}

/* Put this document in the place of the one that shows, which is gone then. */
static void replace_doc(App *a, ie_doc *d, const char *path) {
    ed_reset(a->ed, d);
    colour_ui_doc_closes(a->doc);
    ie_doc_free(a->doc);
    a->doc = a->tabs[a->tab].doc = d;
    a->tabs[a->tab].fresh = false;
    if (a->path || !a->tabs[a->tab].number) a->tabs[a->tab].number = free_number(a, a->tab);
    set_path(&a->path, path);
    a->simplified = false;
    ai_ui_doc_replaced();
    colour_ui_set_view(NULL);
    doc_shows(a);
    a->fit_wanted = !endless(a); /* infinite documents open where they were left */
    autosave_forget();
    autosave_file_is(path);
}

/* ---- tabs ---- */

static int tab_by_id(const App *a, int id) {
    for (int i = 0; id && i < a->tab_count; i++)
        if (a->tabs[i].id == id) return i;
    return -1;
}

static int tab_with_path(const App *a, const char *path) {
    for (int i = 0; i < a->tab_count; i++) {
        const char *p = tab_path(a, i);
#if defined(_WIN32)
        if (p && !SDL_strcasecmp(p, path)) return i;
#else
        if (p && !SDL_strcmp(p, path)) return i;
#endif
    }
    return -1;
}

/* Bring what is in progress to an end, so that another document can show.
 * False when the user has to deal with something first. */
static bool leave_doc(App *a) {
    if (ie_doc_in_stroke(a->doc)) end_stroke(a);
    ed_settle(a->ed);
    const bool going = a->save_path && a->next != NEXT_NONE;
    if (a->save_path) write_now(a); /* that save is about this document */
    if (going || !a->running || a->want_popup != POPUP_NONE) return false;
    matws_flush(a->material, a->doc);
    return true;
}

/* Put aside all that belongs to the document that shows. */
static void put_away(App *a) {
    Tab *t = &a->tabs[a->tab];
    ie_doc_commit_preview(a->doc, NULL);
    t->path = a->path;
    a->path = NULL;
    t->simplified = a->simplified;
    t->fitted = a->fitted;
    t->fit_wanted = a->fit_wanted;
    t->material = matws_is_open(a->material);
    t->place = canvas_get_place(a->view);
    t->colours = colour_ui_get_view();
    t->ai = ai_ui_doc_take();
}

/* The other way round. Nothing shows at the moment. */
static void bring_back(App *a, int i) {
    Tab *t = &a->tabs[i];
    a->tab = i;
    a->doc = t->doc;
    a->status[0] = 0;
    a->path = t->path;
    t->path = NULL;
    a->simplified = t->simplified;
    ed_reset(a->ed, a->doc);
    ai_ui_doc_back(t->ai);
    t->ai = NULL;
    colour_ui_set_view(&t->colours);
    autosave_use(t->kept);
    doc_shows(a);
    if (matws_is_open(a->material) != t->material) matws_toggle(a->material);
    a->canvas_share = matws_canvas_share(a->material); /* no reason to fit it into the window again */
    canvas_set_place(a->view, &t->place);
    a->fitted = t->fitted;
    a->fit_wanted = t->fit_wanted;
}

static bool show_tab(App *a, int i) {
    if (i == a->tab) return true;
    if (!leave_doc(a)) return false;
    put_away(a);
    bring_back(a, i);
    return true;
}

/* Show a new document in a tab of its own. Takes it over; false when that is
 * not possible, and the user has been told. */
static bool add_doc(App *a, ie_doc *d, const char *path) {
    if (!leave_doc(a)) {
        ie_doc_free(d);
        return false;
    }
    if (untouched(a)) {
        replace_doc(a, d, path);
        return true;
    }
    autosave_doc *kept = a->tab_count < MAX_TABS ? autosave_new() : NULL;
    if (!kept) {
        ie_doc_free(d);
        show_error(a, a->tab_count < MAX_TABS ? "Out of memory." : "Too many images are open. Close one first.");
        return false;
    }
    put_away(a);
    const int at = a->tab + 1;
    SDL_memmove(&a->tabs[at + 1], &a->tabs[at], (size_t)(a->tab_count - at) * sizeof a->tabs[0]);
    a->tab_count++;
    Tab *t = &a->tabs[at];
    SDL_zerop(t);
    t->id = ++a->tab_ids;
    t->doc = d;
    t->path = path ? SDL_strdup(path) : NULL;
    a->tab = at; /* the old one has its path itself now */
    t->number = free_number(a, at);
    t->kept = kept;
    t->material = matws_is_open(a->material) && ie_doc_mode(d) != IE_CANVAS_INFINITE;
    t->material = t->material || ie_doc_extras_besides_guides(d) > 0;
    t->fit_wanted = ie_doc_mode(d) != IE_CANVAS_INFINITE;
    t->place = canvas_get_place(a->view);
    bring_back(a, at);
    autosave_file_is(path);
    return true;
}

/* The tab goes away, and what is not saved with it. */
static void drop_tab(App *a, int i) {
    if (a->tab_count == 1) { /* there is always one */
        ie_doc *d = make_doc(1920, 1080, false, false);
        if (!d) {
            show_error(a, "Out of memory.");
            return;
        }
        replace_doc(a, d, NULL);
        a->tabs[0].fresh = true;
        a->status[0] = 0; /* it was about the image that is gone */
        return;
    }
    const bool shows = i == a->tab;
    if (shows) put_away(a);
    Tab t = a->tabs[i];
    a->tab_count--;
    SDL_memmove(&a->tabs[i], &a->tabs[i + 1], (size_t)(a->tab_count - i) * sizeof a->tabs[0]);
    if (shows)
        bring_back(a, SDL_min(i, a->tab_count - 1));
    else if (i < a->tab)
        a->tab--;
    ai_ui_doc_free(t.ai);
    autosave_free(t.kept);
    colour_ui_doc_closes(t.doc);
    ie_doc_free(t.doc);
    SDL_free(t.path);
}

static void close_tab(App *a, int i) {
    if (i != a->tab && !ie_doc_modified(a->tabs[i].doc))
        drop_tab(a, i);
    else if (show_tab(a, i))
        request(a, NEXT_CLOSE);
}

static void step_tab(App *a, int by) { show_tab(a, (a->tab + by + a->tab_count) % a->tab_count); }

#if defined(IE_MOBILE)
static bool path_taken(void *user, const char *path) { return tab_with_path((const App *)user, path) >= 0; }
#endif

/* False, with the reason, when the file cannot be opened. */
static bool open_path(App *a, const char *path, char *why, size_t cap) {
    char err[800] = "";
    bool simplified = false;
    why[0] = 0;
    const int there = tab_with_path(a, path);
    if (there >= 0) {
        if (show_tab(a, there)) set_status(a, "%s is open already", app_basename(path));
        return true;
    }
    ie_doc *d = app_load(path, &simplified, err, sizeof err);
    if (!d) {
        SDL_strlcpy(why, err, cap);
        return false;
    }
#if defined(IE_MOBILE)
    char home[1400]; /* a file that was brought in gets a place of its own */
    phone_files_home(path, path_taken, a, home, sizeof home);
    path = home;
#endif
    if (!add_doc(a, d, path)) return true; /* the user knows why */
    a->simplified = simplified;
    if (err[0])
    {
        set_status(a, "Opened %s. %s", app_basename(path), err); /* a remark, not an error */
        /* Layers that came in changed are worth more than a line that goes. */
        if (simplified && ie_io_kind_from_path(path) == IE_FILE_PSD) show_note(a, err);
    }
    else if (simplified)
        set_status(a, "Opened %s, simplified: some of its features are not supported.", app_basename(path));
    else
        set_status(a, "Opened %s", app_basename(path));
    return true;
}

/* ---- several files, one after the other ---- */

static void open_later(App *a, const char *path, bool layer) {
    Opening *o = (Opening *)SDL_realloc(a->opening, (size_t)(a->opening_count + 1) * sizeof *o);
    if (!o) return;
    a->opening = o;
    char *copy = SDL_strdup(path);
    if (copy) o[a->opening_count++] = Opening{ copy, layer };
}

/* True when there is a file to open, and nothing in the way. */
static bool can_open_next(const App *a) {
    return a->opening_at < a->opening_count && a->next == NEXT_NONE && a->dialog == DIALOG_NONE &&
           a->want_popup == POPUP_NONE && !a->popup_open && !a->save_path && !ie_doc_in_stroke(a->doc) &&
           !ed_dragging(a->ed);
}

static void say_opening(App *a) {
    const char *name = app_basename(a->opening[a->opening_at].path);
    if (a->opening_count > 1)
        set_status(a, "Opening %d of %d: %s...", a->opening_at + 1, a->opening_count, name);
    else
        set_status(a, "Opening %s...", name);
}

static void open_next(App *a) {
    const Opening o = a->opening[a->opening_at++];
    char why[400] = "";
    bool ok;
    a->status[0] = 0;
    if (o.layer) {
        a->rename = -1; /* the layers shift */
        ed_settle(a->ed);
        ok = app_import_layer(a->doc, o.path, why, sizeof why);
        if (ok)
            set_status(a, why[0] ? "Imported %s as a layer. %s" : "Imported %s as a layer", app_basename(o.path), why);
    } else
        ok = open_path(a, o.path, why, sizeof why);
    if (!ok) {
        a->opening_failed++;
        if (a->opening_why[0]) SDL_strlcat(a->opening_why, "\n", sizeof a->opening_why);
        if (a->opening_count > 1 && !SDL_strstr(why, app_basename(o.path))) {
            SDL_strlcat(a->opening_why, app_basename(o.path), sizeof a->opening_why);
            SDL_strlcat(a->opening_why, ": ", sizeof a->opening_why);
        }
        SDL_strlcat(a->opening_why, why, sizeof a->opening_why);
    }
    SDL_free(o.path);
    if (a->opening_at < a->opening_count) return;
    if (a->opening_count > 1)
        set_status(a, o.layer ? "Imported %d of %d files" : "Opened %d of %d files",
                   a->opening_count - a->opening_failed, a->opening_count);
    if (a->opening_failed && a->want_popup == POPUP_NONE) show_error(a, a->opening_why);
    a->opening_count = a->opening_at = a->opening_failed = 0;
    a->opening_why[0] = 0;
}

/* Go on with work from before a crash. */
static bool open_copy(App *a, int i) {
    char err[400] = "";
    if (i >= autosave_found_count()) return false;
    const autosave_found f = *autosave_found_at(i);
    ie_doc *d = autosave_load(i, err, sizeof err);
    if (!d) {
        show_error(a, err);
        return false;
    }
    /* An update of an iPhone app moves its files. The file may be open too. */
    const bool there = f.path[0] && app_file_exists(f.path) && tab_with_path(a, f.path) < 0;
    if (!add_doc(a, d, there ? f.path : NULL)) return false;
    a->simplified = f.simplified;
    ie_doc_mark_unsaved(d);
    autosave_adopt(i, d);
    set_status(a, "Recovered \"%s\". It is not saved yet.", f.name);
    return true;
}

/* The newest one comes last, and shows. */
static void open_copies(App *a) {
    int done = 0;
    for (int i = autosave_found_count() - 1; i >= 0; i--) {
        if (!open_copy(a, i)) break;
        done++;
    }
    if (done > 1) set_status(a, "Recovered %d images. They are not saved yet.", done);
}

/* ---- pasting ---- */

static void paste_file(void *user, const char *path) { open_later((App *)user, path, false); }

static void paste_new(App *a) {
    char note[400];
    ie_doc *d = NULL;
    if (a->next != NEXT_NONE || !leave_doc(a)) return;
    switch (clipboard_open(&d, paste_file, a, note, sizeof note)) {
    case CLIP_FAILED: set_status(a, "%s", note[0] ? note : "The clipboard could not be read."); return;
    case CLIP_NOTHING:
        set_status(
            a, "%s",
            clipboard_shared()
                ? "There is no picture on the clipboard."
                : "Nothing was copied in White Room yet. Pasting from other programs is off in Edit > Settings.");
        return;
    case CLIP_PASTED: break;
    }
    if (!d) return; /* files, which open like any others */
    ie_doc_mark_unsaved(d);
    if (!add_doc(a, d, NULL)) return;
    if (note[0])
        set_status(a, "%s", note);
    else if (endless(a))
        set_status(a, "Pasted as a new image. It is not saved yet.");
    else
        set_status(a, "Pasted as a new image, %d x %d. It is not saved yet.", ie_doc_width(a->doc),
                   ie_doc_height(a->doc));
}

static const SDL_DialogFileFilter OPEN_FILTERS[] = {
    { "Images and projects", "ora;iem;psd;psb;png;jpg;jpeg;webp;tif;tiff;exr;hdr;svg;svgz;gif;bmp;tga;"
                             "dng;cr2;cr3;nef;nrw;arw;sr2;raf;orf;rw2;pef;srw;3fr;iiq;x3f;mrw;erf;kdc;rwl" },
    { "Raw photos", "dng;cr2;cr3;nef;nrw;arw;sr2;raf;orf;rw2;pef;srw;3fr;iiq;x3f;mrw;erf;kdc;rwl" },
    { "All files", "*" }
};
/* The list repeats its first entry at the end. Documents with layers use
 * entries 0-11 (project first), flat ones 1-12 (PNG first), so that the type
 * shown in the dialog matches the suggested name. */
static const SDL_DialogFileFilter SAVE_FILTERS[] = { { "OpenRaster project, keeps layers (*.ora)", "ora" },
                                                     { "PNG image (*.png)", "png" },
                                                     { "JPEG image (*.jpg)", "jpg;jpeg" },
                                                     { "PSD document, keeps layers (*.psd)", "psd" },
                                                     { "TIFF image (*.tif)", "tif;tiff" },
                                                     { "OpenEXR image, 32-bit light (*.exr)", "exr" },
                                                     { "Radiance HDR image (*.hdr)", "hdr" },
                                                     { "WebP image, lossless (*.webp)", "webp" },
                                                     { "GIF image, 256 colours (*.gif)", "gif" },
                                                     { "BMP image (*.bmp)", "bmp" },
                                                     { "TGA image (*.tga)", "tga" },
                                                     { "PDF document, one page (*.pdf)", "pdf" },
                                                     { "OpenRaster project, keeps layers (*.ora)", "ora" } };
static const char *const SAVE_EXT[] = { ".ora",  ".png", ".jpg", ".psd", ".tif", ".exr", ".hdr",
                                        ".webp", ".gif", ".bmp", ".tga", ".pdf", ".ora" };
enum { SAVE_TYPES = 12 };
/* Infinite canvases: the project, or a picture of the current view. */
static const SDL_DialogFileFilter SAVE_FILTERS_ENDLESS[] = {
    { "Infinite canvas project (*.iem)", "iem" },        { "PNG image of the view (*.png)", "png" },
    { "JPEG image of the view (*.jpg)", "jpg;jpeg" },    { "PSD image of the view (*.psd)", "psd" },
    { "TIFF image of the view (*.tif)", "tif;tiff" },    { "OpenEXR image of the view (*.exr)", "exr" },
    { "Radiance HDR image of the view (*.hdr)", "hdr" }, { "WebP image of the view (*.webp)", "webp" },
    { "GIF image of the view (*.gif)", "gif" },          { "BMP image of the view (*.bmp)", "bmp" },
    { "TGA image of the view (*.tga)", "tga" },          { "PDF document of the view (*.pdf)", "pdf" }
};
static const char *const SAVE_EXT_ENDLESS[] = { ".iem", ".png",  ".jpg", ".psd", ".tif", ".exr",
                                                ".hdr", ".webp", ".gif", ".bmp", ".tga", ".pdf" };

/* Dialog results may arrive on another thread, so they travel as events:
 * code = filter index, data1 = path (NULL when cancelled), data2 = failed.
 * Each file is an event, with windowID = how many more there are. */
static void SDLCALL dialog_done(void *user, const char *const *files, int filter) {
    int n = 0;
    while (files && files[n]) n++;
    for (int i = 0; i < SDL_max(n, 1); i++) {
        SDL_Event e;
        SDL_zero(e);
        e.type = ((App *)user)->ev_dialog;
        e.user.code = filter;
        e.user.windowID = (Uint32)SDL_max(0, n - 1 - i);
        e.user.data1 = n ? SDL_strdup(files[i]) : NULL;
        e.user.data2 = files ? NULL : user;
        SDL_PushEvent(&e);
    }
}

/* The current path, with an extension that keeps everything there is. */
static void suggest_name(const App *a, char *out, size_t cap) {
    SDL_strlcpy(out, a->path ? a->path : tab_name(a, a->tab), cap - 10);
    char *dot = SDL_strrchr(out + (app_basename(out) - out), '.');
    if (dot) *dot = 0;
    if (a->simplified) SDL_strlcat(out, " copy", cap);
    SDL_strlcat(out, full_ext(a), cap);
}

static void start_dialog(App *a, Dialog kind) {
    if (a->dialog != DIALOG_NONE) return;
    ed_settle(a->ed);
    a->dialog = kind;
#if defined(IE_MOBILE)
    if (kind != DIALOG_SAVE) {
        phone_files_open(a->ev_dialog);
        return;
    }
    char name[1024];
    suggest_name(a, name, sizeof name);
    if (endless(a))
        phone_files_save(a->ev_dialog, name, SAVE_FILTERS_ENDLESS, SAVE_EXT_ENDLESS, SAVE_TYPES);
    else
        phone_files_save(a->ev_dialog, name, SAVE_FILTERS + (doc_is_flat(a) ? 1 : 0),
                         SAVE_EXT + (doc_is_flat(a) ? 1 : 0), SAVE_TYPES);
    return;
#endif
    if (kind != DIALOG_SAVE) {
        SDL_ShowOpenFileDialog(dialog_done, a, a->win, OPEN_FILTERS, SDL_arraysize(OPEN_FILTERS), a->path, true);
        return;
    }
    char start[1024];
    suggest_name(a, start, sizeof start);
    SDL_ShowSaveFileDialog(dialog_done, a, a->win,
                           endless(a) ? SAVE_FILTERS_ENDLESS : SAVE_FILTERS + (doc_is_flat(a) ? 1 : 0), SAVE_TYPES,
                           start);
}

/* Saving a large image takes seconds, so show a frame that says so first;
 * the main loop then calls write_now. */
static void save_to(App *a, const char *path) {
    ed_settle(a->ed);
    const int other = tab_with_path(a, path);
    if (other >= 0 && other != a->tab) { /* two of them would overwrite each other */
        a->next = NEXT_NONE;
        char text[400];
        SDL_snprintf(text, sizeof text,
                     "\"%.200s\" is open in another tab. Close it there first, or choose another name.",
                     app_basename(path));
        show_error(a, text);
        return;
    }
    set_path(&a->save_path, path);
    set_status(a, "Saving %s...", app_basename(path));
}

static void write_now(App *a) {
    char *path = a->save_path;
    a->save_path = NULL;
    write_file(a, path);
    SDL_free(path);
}

static void write_file(App *a, const char *path) {
    char err[800] = "";
    const ie_file_kind kind = ie_io_kind_from_path(path);
    ie_doc_commit_preview(a->doc, NULL);
    matws_flush(a->material, a->doc);
    bool complete = false;
    ie_doc *shot = NULL; /* flat formats get what the view shows */
    if (endless(a) && kind != IE_FILE_IEM && kind != IE_FILE_ORA) {
        shot = ie_doc_view_snapshot(a->doc);
        if (!shot) {
            a->next = NEXT_NONE;
            a->status[0] = 0;
            show_error(a, "Out of memory.");
            return;
        }
    }
    autosave_cancel(); /* it may be writing an earlier state to the same file */
    const bool saved = app_save(shot ? shot : a->doc, path, kind, &complete, err, sizeof err);
    if (shot) {
        ie_doc_free(shot);
        complete = false;
    }
    if (!saved) {
        a->next = NEXT_NONE;
        a->status[0] = 0;
        show_error(a, err);
        return;
    }
#if defined(IE_MOBILE)
    if (phone_files_is_export(path)) { /* where it ends up is not known here, so this is only a copy */
        if (phone_files_export(path))
            set_status(a, "Exporting %s", app_basename(path));
        else {
            a->status[0] = 0;
            show_error(a, "This device could not take the file.");
        }
        if (a->next != NEXT_NONE) a->want_popup = POPUP_UNSAVED;
        return;
    }
#endif
    if (complete) {
        ie_doc_mark_saved(a->doc);
        autosave_forget();
        autosave_file_is(path);
        a->simplified = false;
        set_path(&a->path, path);
        set_status(a, "Saved %s", app_basename(path));
        if (err[0] && a->next == NEXT_NONE) show_note(a, err);
        do_next(a);
    } else {
        /* The layers or the transparency exist only in memory still, so this
         * does not count as saving the document. */
        const int most = bits_in_file(kind);
        set_status(
            a,
            bits_of(a->doc) > most
                ? most == 8
                      ? "Exported %s with 8 bits per channel, all that it can hold. Save as %s to keep everything."
                      : "Exported %s with 16 bits per channel, all that it can hold. Save as %s to keep everything."
            : endless(a) ? "Exported the view to %s. Save as %s to keep everything."
            : kind == IE_FILE_PSD
                ? "Exported a copy to %s, without what a PSD cannot hold. Save as %s to keep everything."
                : "Exported a flat copy to %s. Save as %s to keep everything.",
            app_basename(path), kind == IE_FILE_PSD && !endless(a) ? ".ora" : full_ext(a));
        if (a->next != NEXT_NONE)
            a->want_popup = POPUP_UNSAVED;
        else if (err[0])
            show_note(a, err);
    }
}

/* Check the name that came from a dialog, then save. */
static void save_chosen(App *a, const char *chosen, int filter) {
    if (ie_io_kind_from_path(chosen) != IE_FILE_UNKNOWN) {
        save_to(a, chosen);
        return;
    }
    const int pick = filter >= 0 && filter < SAVE_TYPES ? filter : 0;
    const char *ext = endless(a) ? SAVE_EXT_ENDLESS[pick] : SAVE_EXT[(doc_is_flat(a) ? 1 : 0) + pick];
    char *full = NULL;
    if (SDL_asprintf(&full, "%s%s", chosen, ext) < 0 || !full) {
        show_error(a, "Out of memory.");
        return;
    }
    if (app_file_exists(full)) { /* the dialog asked about another name */
        set_path(&a->overwrite_path, full);
        a->want_popup = POPUP_OVERWRITE;
    } else
        save_to(a, full);
    SDL_free(full);
}

/* Would saving to the document's own file lose nothing? */
static bool file_keeps_all(const ie_doc *d, const char *path, bool simplified) {
    const ie_file_kind kind = path ? ie_io_kind_from_path(path) : IE_FILE_UNKNOWN;
    /* Ctrl+S writes straight to the file only when nothing would be lost. */
    const bool keeps_flat = bits_of(d) <= bits_in_file(kind) &&
                            (kind == IE_FILE_PNG || kind == IE_FILE_TIFF || kind == IE_FILE_WEBP ||
                             (kind == IE_FILE_EXR && !ie_doc_profile(d)));
    const bool keeps = ie_doc_mode(d) == IE_CANVAS_INFINITE
                           ? kind == IE_FILE_IEM
                           : kind == IE_FILE_ORA || kind == IE_FILE_PSD || (keeps_flat && ie_doc_is_flat(d));
    return !simplified && keeps;
}

static void save(App *a, bool as) {
    if (ie_doc_in_stroke(a->doc)) return;
    ed_settle(a->ed);
    if (!as && file_keeps_all(a->doc, a->path, a->simplified))
        save_to(a, a->path);
    else
        start_dialog(a, DIALOG_SAVE);
}

static void start_print(App *a) {
    if (a->dialog != DIALOG_NONE || ie_doc_in_stroke(a->doc)) return;
    ed_settle(a->ed);
    ie_doc_commit_preview(a->doc, NULL);
    matws_flush(a->material, a->doc);
    print_ui_open(a->ren, a->doc, tab_name(a, a->tab));
}

static void do_next(App *a) {
    const Next n = a->next;
    a->next = NEXT_NONE;
    switch (n) {
    case NEXT_INFINITE: make_infinite(a); break;
    case NEXT_CLOSE: drop_tab(a, a->tab); break;
    case NEXT_QUIT:
        if (ask_about_rest(a)) break;
        for (int i = 0; i < a->tab_count; i++) {
            autosave_use(a->tabs[i].kept);
            autosave_forget();
        }
        autosave_use(a->tabs[a->tab].kept);
        a->running = false;
        break;
    case NEXT_NONE: break;
    }
}

static bool to_ask(const App *a, int i) { return !a->tabs[i].given_up && ie_doc_modified(a->tabs[i].doc); }

static int unsaved_count(const App *a) {
    int n = 0;
    for (int i = 0; i < a->tab_count; i++) n += to_ask(a, i);
    return n;
}

/* Quitting: show the next document with unsaved changes and ask about it. */
static bool ask_about_rest(App *a) {
    for (int k = 0; k < a->tab_count; k++) {
        const int i = (a->tab + k) % a->tab_count; /* the one that shows comes first */
        if (!to_ask(a, i)) continue;
        if (!show_tab(a, i)) return true;
        a->next = NEXT_QUIT;
        a->want_popup = POPUP_UNSAVED;
        return true;
    }
    return false;
}

/* Every action that would drop a document goes through here. */
static void request(App *a, Next n) {
    if (a->dialog != DIALOG_NONE || (a->next != NEXT_NONE && n != NEXT_QUIT) || !leave_doc(a)) return;
    a->next = n;
    for (int i = 0; i < a->tab_count; i++) a->tabs[i].given_up = false;
    if (n != NEXT_QUIT && ie_doc_modified(a->doc))
        a->want_popup = POPUP_UNSAVED;
    else
        do_next(a);
}

/* Windows of the app that lead to another document. */
static void ask_new(App *a) {
    if (a->dialog == DIALOG_NONE && leave_doc(a)) a->want_popup = POPUP_NEW;
}
static void ask_open(App *a) {
    if (a->dialog == DIALOG_NONE && leave_doc(a)) start_dialog(a, DIALOG_OPEN);
}

/* After the frame: the material workspace asks for it while it draws the old one. */
static void want_example(void *user, int i) { ((App *)user)->example = i + 1; }
static void want_upscale(void *) { ai_ui_show_upscale(); }

static void open_example(App *a, int i) {
    if (a->next != NEXT_NONE || a->dialog != DIALOG_NONE) return; /* still asking about something else */
    ie_doc *d = matws_example(a->material, i);
    if (!d) {
        show_error(a, "Out of memory.");
        return;
    }
    if (add_doc(a, d, NULL)) set_status(a, "%s", ie_example_at(i)->about);
}

static void dialog_result(App *a, char *path, int filter, bool failed, bool more = false) {
    const Dialog kind = a->dialog;
    if (failed) { /* no system dialog here: ask in the app */
        SDL_Log("File dialog unavailable: %s", SDL_GetError());
        a->path_input[0] = 0;
        if (kind == DIALOG_SAVE) suggest_name(a, a->path_input, sizeof a->path_input);
        a->want_popup = POPUP_PATH; /* keeps a->dialog until it is answered */
        return;
    }
    if (!more) a->dialog = DIALOG_NONE;
    if (!path) {
        a->next = NEXT_NONE;
        return;
    }
    switch (kind) {
    case DIALOG_OPEN: open_later(a, path, false); break;
    case DIALOG_SAVE: save_chosen(a, path, filter); break;
    case DIALOG_IMPORT: open_later(a, path, true); break;
    case DIALOG_BRUSH_TIP:
    case DIALOG_BRUSH_TEXTURE: {
        char err[256];
        if (!brush_ui_add(kind == DIALOG_BRUSH_TEXTURE, path, &a->brush, err, sizeof err)) show_error(a, err);
        break;
    }
    case DIALOG_NONE: break;
    }
}

/* ---- editing ---- */

static bool paint_target_ok(App *a) {
    const char *why = ed_paint_problem(a->doc);
    if (why) set_status(a, "%s", why);
    return !why;
}

static void doc_pos(const App *a, float x, float y, double *dx, double *dy) {
    const float k = density(a);
    canvas_to_doc(a->view, a->doc, x * k, y * k, dx, dy);
}

/* Only bounded images have an outside. */
static bool on_doc(const App *a, double x, double y) {
    return ie_doc_mode(a->doc) != IE_CANVAS_BOUNDED ||
           (x >= 0 && y >= 0 && x < ie_doc_width(a->doc) && y < ie_doc_height(a->doc));
}

static void pick_at(App *a, float x, float y) {
    double dx, dy;
    uint8_t c[4];
    doc_pos(a, x, y, &dx, &dy);
    dx = SDL_floor(dx);
    dy = SDL_floor(dy);
    if (!on_doc(a, dx, dy)) return;
    if (ie_doc_pick(a->doc, (int)dx, (int)dy, c) && c[3] > 0)
        for (int i = 0; i < 3; i++) a->colour[i] = (float)c[i] / 255.0f;
}

static void host_status(void *user, const char *text) { set_status((App *)user, "%s", text); }
static void host_error(void *user, const char *text) { show_error((App *)user, text); }

static uint8_t to_byte(float v) { return (uint8_t)(SDL_clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

static matws_host material_host(App *a) {
    static ie_brush b;
    b = a->brush;
    for (int i = 0; i < 3; i++) b.rgb[i] = to_byte(a->colour[i]);
    b.erase = a->tool == TOOL_ERASER;
    b.clone = false;
    matws_host h;
    h.doc = a->doc;
    h.path = a->path;
    h.brush = &b;
    h.can_paint = a->tool == TOOL_BRUSH || a->tool == TOOL_ERASER;
    h.busy = a->dialog != DIALOG_NONE || a->save_path;
    h.pressure = a->pen_pressure;
    h.status = host_status;
    h.error = host_error;
    h.example = want_example;
    h.upscale = want_upscale;
    h.user = a;
    return h;
}

static void canvas_press(App *a, const SDL_MouseButtonEvent *b, float pressure) {
    /* A click that ends text entry does only that; the field keeps its text. A
     * text on the picture is different: clicks in it move its caret. */
    if (ImGui::GetIO().WantTextInput && !(a->tool == TOOL_EDIT + ED_TEXT && ed_pending(a->ed))) {
        ed_settle(a->ed);
        return;
    } /* Dear ImGui sees the click too and ends it */
    if (b->button == SDL_BUTTON_MIDDLE || (b->button == SDL_BUTTON_LEFT && (a->space || a->tool == TOOL_PAN))) {
        if (!ie_doc_in_stroke(a->doc)) a->panning = true;
        return;
    }
    if (b->button != SDL_BUTTON_LEFT || a->panning) return;
    if (ed_wants_clicks()) {
        ed_press(a->ed, b->x, b->y, SDL_GetModState(), pressure);
        return;
    }
    if (a->tool == TOOL_PICKER ||
        (edit_tool(a->tool) != ED_CLONE && edit_tool(a->tool) != ED_HEAL && (SDL_GetModState() & SDL_KMOD_ALT))) {
        a->picking = true;
        pick_at(a, b->x, b->y);
        return;
    }
    if (a->tool >= TOOL_EDIT && a->tool != TOOL_MASK) {
        ed_press(a->ed, b->x, b->y, SDL_GetModState(), pressure);
        return;
    }
    double x, y;
    doc_pos(a, b->x, b->y, &x, &y);
    if (a->tool == TOOL_MASK) {
        a->masking = true;
        a->mask_x = x;
        a->mask_y = y;
        ai_ui_mask_stroke(a->doc, x, y, x, y, a->brush.size, (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
        return;
    }
    if (!paint_target_ok(a)) return;
    if (a->tool == TOOL_FILL) {
        const uint8_t c[4] = { to_byte(a->colour[0]), to_byte(a->colour[1]), to_byte(a->colour[2]),
                               to_byte(a->brush.opacity) };
        x = SDL_floor(x);
        y = SDL_floor(y);
        if (!on_doc(a, x, y)) return;
        if (!ie_doc_fill(a->doc, (int)x, (int)y, c, a->fill_tolerance))
            show_error(a, "The fill failed: out of memory.");
        else if (endless(a))
            set_status(a, "Filled what is in view. The canvas goes on, the fill does not.");
        return;
    }
    for (int i = 0; i < 3; i++) a->brush.rgb[i] = to_byte(a->colour[i]);
    a->brush.erase = a->tool == TOOL_ERASER;
    ie_brush b2 = a->brush;
    if (endless(a)) b2.size = (float)(b2.size / canvas_zoom(a->view, a->doc)); /* a size on screen */
    /* The string is as long on the screen at any zoom. */
    b2.smoothing = (float)(a->smoothing * BRUSH_STRING_MAX * density(a) / canvas_zoom(a->view, a->doc));
    matws_before_stroke(a->material, a->doc);
    ie_doc_stroke_begin(a->doc, &b2, x, y, pressure);
}

static void end_stroke(App *a) {
    if (!ie_doc_stroke_end(a->doc)) show_error(a, "Healing failed: out of memory. Try a shorter stroke.");
}

static void resize_brush(App *a, float dir) {
    const float step = SDL_max(1.0f, SDL_roundf(a->brush.size * 0.1f));
    a->brush.size = SDL_clamp(SDL_roundf(a->brush.size) + dir * step, 1.0f, 1000.0f);
}

static void zoom_centre(App *a, double factor) {
    a->fitted = false;
    const float k = density(a);
    canvas_zoom_by(a->view, a->doc, factor, (a->area.x + a->area.w * 0.5f) * k, (a->area.y + a->area.h * 0.5f) * k);
}

static void toggle_wrap(App *a) {
    const bool on = ie_doc_mode(a->doc) != IE_CANVAS_WRAP;
    ed_settle(a->ed);
    if (!ie_doc_set_wrap(a->doc, on)) return;
    a->fit_wanted = true;
    set_status(a, on ? "Seamless: the edges join up. The frame marks one tile." : "Seamless mode is off");
}

/* The image becomes the first thing on a canvas without limits. */
static void make_infinite(App *a) {
    ie_doc_commit_preview(a->doc, NULL);
    ie_doc *d = ie_doc_to_infinite(a->doc);
    if (!d) {
        show_error(a, "Out of memory.");
        return;
    }
    replace_doc(a, d, NULL);
    a->fit_wanted = true;
    set_status(a, "Infinite canvas: scroll to zoom without limit");
}

static void set_depth(App *a, ie_format fmt) {
    if (fmt == ie_doc_format(a->doc)) return;
    a->rename = -1;
    ed_settle(a->ed);
    if (!ie_doc_set_format(a->doc, fmt)) {
        show_error(a, "There is not enough memory to change the colour depth of this image.");
        return;
    }
    set_status(a, "Changed to %d bits per channel. Undo goes back.", bits_of(a->doc));
}

static void undo(App *a) {
    a->rename = -1;
    const bool trying = ed_wants_clicks(); /* a filter that is not applied yet: only drop that */
    ed_abort(a->ed);
    if (!trying && !ie_doc_undo(a->doc)) set_status(a, "Nothing to undo");
}
static void redo(App *a) {
    a->rename = -1;
    ed_abort(a->ed);
    if (!ie_doc_redo(a->doc)) set_status(a, "Nothing to redo");
}

static void merge_down(App *a, int i) {
    a->rename = -1;
    ed_settle(a->ed);
    if (ie_doc_layer_kind(a->doc, i) == IE_LAYER_GROUP) {
        if (!ie_doc_merge_group(a->doc, i)) set_status(a, "This group is empty, or holds several texture channels.");
        return;
    }
    if (ie_doc_merge_down(a->doc, i)) return;
    set_status(
        a,
        ie_doc_can_merge_down(a->doc, i)
            ? "The merge failed: out of memory."
            : "Not merged: that would change the picture. Merge the layers further down first, or use Image > Flatten image.");
}

static void add_layer(App *a) {
    char name[32];
    ed_settle(a->ed);
    SDL_snprintf(name, sizeof name, "Layer %d", ie_doc_layer_count(a->doc) + 1);
    if (!ie_doc_add_layer(a->doc, name)) set_status(a, "The layer could not be added");
}

/* ---- input ---- */

static void key_down(App *a, const SDL_KeyboardEvent *e) {
    const bool cmd = (e->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0, shift = (e->mod & SDL_KMOD_SHIFT) != 0;
    if (e->key == SDLK_ESCAPE && ie_doc_in_stroke(a->doc)) {
        ie_doc_stroke_cancel(a->doc);
        return;
    }
    if (e->key == SDLK_F6 && !e->repeat) {
        if (endless(a))
            set_status(a, "%s", ED_NEEDS_SIZE);
        else
            matws_toggle(a->material);
    }
    if (ie_doc_in_stroke(a->doc)) return; /* the document is busy until the button is released */
    if (ed_key(a->ed, e)) {
        a->rename = -1;
        return;
    }
    if (e->key == SDLK_TAB && (e->mod & SDL_KMOD_CTRL)) {
        step_tab(a, shift ? -1 : 1);
        return;
    }
    if (cmd) {
        if (e->repeat && e->key != SDLK_Z && e->key != SDLK_Y && e->key != SDLK_EQUALS && e->key != SDLK_MINUS) return;
        switch (e->key) {
        case SDLK_N:
            if (shift)
                add_layer(a);
            else
                ask_new(a);
            break;
        case SDLK_O: ask_open(a); break;
        case SDLK_V:
            if (shift) paste_new(a);
            break;
        case SDLK_W: request(a, NEXT_CLOSE); break;
        case SDLK_S: save(a, shift); break;
        case SDLK_P: start_print(a); break;
        case SDLK_Q: request(a, NEXT_QUIT); break;
        case SDLK_COMMA:
            ed_settle(a->ed);
            settings_ui_open();
            break;
        case SDLK_Z:
            if (shift)
                redo(a);
            else
                undo(a);
            break;
        case SDLK_Y: redo(a); break;
        case SDLK_0: a->fit_wanted = true; break;
        case SDLK_1: {
            a->fitted = false;
            canvas_actual_size(a->view, a->doc);
        } break;
        case SDLK_EQUALS:
        case SDLK_PLUS:
        case SDLK_KP_PLUS: zoom_centre(a, 1.25); break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS: zoom_centre(a, 0.8); break;
        default: break;
        }
        return;
    }
    switch (e->key) {
    case SDLK_B: pick_tool(a, TOOL_BRUSH); break;
    case SDLK_E: pick_tool(a, TOOL_ERASER); break;
    case SDLK_G: pick_tool(a, TOOL_FILL); break;
    case SDLK_I: pick_tool(a, TOOL_PICKER); break;
    case SDLK_H: pick_tool(a, TOOL_PAN); break;
    case SDLK_K: pick_tool(a, TOOL_MASK); break;
    case SDLK_R:
    case SDLK_O:
    case SDLK_L:
    case SDLK_W:
    case SDLK_A:
    case SDLK_V:
    case SDLK_T:
    case SDLK_C:
    case SDLK_D:
    case SDLK_S:
    case SDLK_X:
    case SDLK_J:
    case SDLK_M:
    case SDLK_Y:
    case SDLK_N:
    case SDLK_U:
    case SDLK_P:
        for (int i = TOOL_EDIT; i < TOOL_COUNT; i++)
            if (TOOLS[i].key[0] - 'A' + 'a' == (int)e->key) pick_tool(a, (Tool)i);
        break;
    case SDLK_LEFTBRACKET: resize_brush(a, -1.0f); break;
    case SDLK_RIGHTBRACKET: resize_brush(a, 1.0f); break;
    case SDLK_SPACE: a->space = true; break;
    default: break;
    }
}

/* ---- touch ---- */

static void handle_event(App *a, const SDL_Event *e);
static void finger_mouse(void *user, const SDL_Event *e) { handle_event((App *)user, e); }

static bool finger_on_canvas(void *user, float x, float y) {
    const App *a = (const App *)user;
    /* In the material workspace the 3D view is next door and takes a mouse. */
    if (!in_canvas(a, x, y) || a->popup_open || a->want_popup != POPUP_NONE || ai_ui_covers(x, y) ||
        action_ui_covers(x, y))
        return false;
    const ImGuiWindow *w = NULL;
    ImGui::FindHoveredWindowEx(ImVec2(x, y), false, (ImGuiWindow **)&w, NULL);
    return !w;
}

static void finger_view(void *user, float dx, float dy, float zoom, float cx, float cy) {
    App *a = (App *)user;
    const float k = density(a);
    a->fitted = false;
    canvas_pan(a->view, a->doc, dx * k, dy * k);
    if (zoom != 1.0f) canvas_zoom_by(a->view, a->doc, zoom, cx * k, cy * k);
}

static void finger_cancel(void *user) {
    App *a = (App *)user;
    if (ie_doc_in_stroke(a->doc)) ie_doc_stroke_cancel(a->doc);
    if (ed_dragging(a->ed)) ed_abort(a->ed);
    a->panning = a->picking = a->masking = false;
}

static void finger_tap(void *user, int fingers) {
    App *a = (App *)user;
    if (a->dialog != DIALOG_NONE || a->popup_open) return;
    if (fingers == 2)
        undo(a);
    else
        redo(a);
}

/* Drag a panel with a finger to scroll it, as on any phone. */
static void finger_scroll(App *a) {
    static ImGuiID moving;
    static bool across;
    const ImGuiIO &io = ImGui::GetIO();
    if (!io.MouseDown[0]) {
        moving = 0;
        return;
    }
    if (!moving) {
        const ImVec2 from = io.MouseClickedPos[0], d(io.MousePos.x - from.x, io.MousePos.y - from.y);
        const float far = SDL_max(SDL_fabsf(d.x), SDL_fabsf(d.y));
        if (far < a->fingers.slop || a->fingers.mode != TOUCH_UI || a->sheet_hold.Contains(from) || io.WantTextInput)
            return;
        across = SDL_fabsf(d.x) > SDL_fabsf(d.y);
        ImGuiWindow *w = NULL;
        ImGui::FindHoveredWindowEx(from, false, &w, NULL);
        while (w && (across ? w->ScrollMax.x : w->ScrollMax.y) <= 0 && (w->Flags & ImGuiWindowFlags_ChildWindow))
            w = w->ParentWindow;
        if (!w || (across ? w->ScrollMax.x : w->ScrollMax.y) <= 0) return;
        moving = w->ID;
        ImGui::ClearActiveID(); /* so that the button under the finger does nothing */
    }
    ImGuiWindow *w = ImGui::FindWindowByID(moving);
    if (!w) return;
    if (across)
        ImGui::SetScrollX(w, w->Scroll.x - io.MouseDelta.x);
    else
        ImGui::SetScrollY(w, w->Scroll.y - io.MouseDelta.y);
}

/* Dialogs and tool windows may be made for a larger screen. */
static void keep_inside(void) {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImVec2 lo = vp->WorkPos, hi(lo.x + vp->WorkSize.x, lo.y + vp->WorkSize.y);
    for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows) {
        const bool menu = (w->Flags & ImGuiWindowFlags_Popup) && !(w->Flags & ImGuiWindowFlags_Modal);
        if (!w->Active || menu ||
            (w->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_Tooltip)))
            continue;
        const ImVec2 size(SDL_min(w->SizeFull.x, vp->WorkSize.x), SDL_min(w->SizeFull.y, vp->WorkSize.y));
        if (size.x < w->SizeFull.x || size.y < w->SizeFull.y) ImGui::SetWindowSize(w, size);
        const ImVec2 at(SDL_max(lo.x, SDL_min(w->Pos.x, hi.x - size.x)),
                        SDL_max(lo.y, SDL_min(w->Pos.y, hi.y - size.y)));
        if (at.x != w->Pos.x || at.y != w->Pos.y) ImGui::SetWindowPos(w, at);
    }
}

/* A menu that opens under the finger must not take its lifting as a choice.
 * Dear ImGui opens submenus as soon as something points at them, which may be a
 * frame before it hears that the finger is down. */
static void hold_finger(void) {
    static int open;
    static double since;
    const int now = ImGui::GetCurrentContext()->OpenPopupStack.Size;
    if (now > open) since = ImGui::GetTime();
    if (now > 0 && ImGui::GetTime() - since < 0.2 &&
        (now > open ? ImGui::GetIO().MouseDown[0] : ImGui::GetIO().MouseClicked[0]))
        ImGui::SetKeyOwner(ImGuiKey_MouseLeft, ImHashStr("finger"), ImGuiInputFlags_LockUntilRelease);
    open = now;
}

static void go_back(App *a) {
    if (a->popup_open) { /* every dialog takes Escape as a no */
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    } else if (a->menus_open)
        a->menus_open = false;
    else if (a->sheet)
        a->sheet = 0;
    else if (!ed_abort(a->ed)) {
#if defined(IE_MOBILE)
        mobile_leave(a->win);
#endif
    }
}

/* Forget every texture and draw with this renderer from now on. NULL: with none
 * for the moment. */
static void use_renderer(App *a, SDL_Renderer *ren) {
    a->ren = ren;
    canvas_rebuild(a->view, ren);
    matws_textures_lost(a->material, ren);
    print_ui_textures_lost(ren);
    ai_ui_textures_lost(ren);
    brush_ui_textures_lost();
    ed_host(a->ed)->ren = ren;
    font_list_forget();
}

static void handle_event(App *a, const SDL_Event *e) {
    colour_ui_event(e);
    if (e->type >= SDL_EVENT_FINGER_DOWN && e->type <= SDL_EVENT_FINGER_CANCELED) {
        int w = 0, h = 0;
        SDL_GetWindowSize(a->win, &w, &h);
        const EditTool t = edit_tool(a->tool);
        a->fingers.tap_only = a->tool == TOOL_FILL || t == ED_WAND || t == ED_TEXT;
        touch_event(&a->fingers, e, (float)w, (float)h);
        return;
    }
    if (e->type == a->ev_dialog) {
        dialog_result(a, (char *)e->user.data1, e->user.code, e->user.data2 != NULL, e->user.windowID > 0);
        SDL_free(e->user.data1);
        return;
    }
    const matws_host host = material_host(a);
    if (matws_event(a->material, &host, e)) return;
    ImGui_ImplSDL3_ProcessEvent(e);
    const ImGuiIO &io = ImGui::GetIO();
    switch (e->type) {
    case SDL_EVENT_QUIT:
        if (a->popup_open && a->next == NEXT_QUIT) break;
        if (a->dialog != DIALOG_NONE) {
            a->quit_wanted = true;
            break;
        } /* ask when it closes */
        if (a->want_popup == POPUP_NONE) request(a, NEXT_QUIT);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        /* The button release may never arrive. Keep what was painted. */
        end_stroke(a);
        if (ed_dragging(a->ed)) ed_release(a->ed);
        a->panning = a->picking = a->masking = a->space = false;
        touch_reset(&a->fingers);
        break;
    case SDL_EVENT_DROP_FILE:
        if (e->drop.data && !a->popup_open && a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE) {
            ed_settle(a->ed);
            if (!matws_drop(a->material, &host, e->drop.data)) open_later(a, e->drop.data, false);
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (e->key.key == SDLK_AC_BACK) {
            go_back(a);
            break;
        }
        if (!io.WantTextInput && !a->popup_open && a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE)
            key_down(a, &e->key);
        break;
    case SDL_EVENT_KEY_UP:
        if (e->key.key == SDLK_SPACE) a->space = false;
        break;
    case SDL_EVENT_PEN_AXIS:
        if (e->paxis.axis == SDL_PEN_AXIS_PRESSURE) a->pen_pressure = e->paxis.value;
        break;
    case SDL_EVENT_PEN_DOWN:
        /* Whoever has a pen rests a hand on the screen. The View menu can undo this. */
        if (a->touch_ui && !a->pen_seen) {
            a->pen_seen = true;
            a->fingers.draw = false;
            touch_reset(&a->fingers);
            set_status(a, "The pen draws now, and fingers move the view");
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        a->mx = e->button.x;
        a->my = e->button.y;
        if (in_canvas(a, e->button.x, e->button.y) && !ai_ui_covers(e->button.x, e->button.y) &&
            !ed_covers(e->button.x, e->button.y) && !style_ui_covers(e->button.x, e->button.y) &&
            !action_ui_covers(e->button.x, e->button.y) && !a->popup_open && a->want_popup == POPUP_NONE &&
            a->dialog == DIALOG_NONE)
            canvas_press(a, &e->button, e->button.which == SDL_PEN_MOUSEID ? a->pen_pressure : 1.0f);
        else if (e->button.button == SDL_BUTTON_LEFT && !io.WantCaptureMouse && !a->popup_open && !a->panning &&
                 a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE && !ie_doc_in_stroke(a->doc) &&
                 !ed_wants_clicks())
            ed_ruler_press(a->ed, e->button.x, e->button.y);
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        const float k = density(a);
        a->mx = e->motion.x;
        a->my = e->motion.y;
        if (a->panning)
            a->fitted = false, canvas_pan(a->view, a->doc, e->motion.xrel * k, e->motion.yrel * k);
        else if (a->picking)
            pick_at(a, e->motion.x, e->motion.y);
        else if (a->masking) {
            double x, y;
            doc_pos(a, e->motion.x, e->motion.y, &x, &y);
            ai_ui_mask_stroke(a->doc, a->mask_x, a->mask_y, x, y, a->brush.size,
                              (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            a->mask_x = x;
            a->mask_y = y;
        } else if (ed_dragging(a->ed))
            ed_motion(a->ed, e->motion.x, e->motion.y, SDL_GetModState());
        else if (ie_doc_in_stroke(a->doc)) {
            double x, y;
            doc_pos(a, e->motion.x, e->motion.y, &x, &y);
            /* The pixels are made once for each frame, however many reports there are. */
            ie_doc_stroke_add(a->doc, x, y, e->motion.which == SDL_PEN_MOUSEID ? a->pen_pressure : 1.0f);
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button == SDL_BUTTON_LEFT) {
            end_stroke(a);
            if (ed_dragging(a->ed)) ed_release(a->ed);
            if (a->picking && a->sampling) pick_tool(a, a->sample_back);
            a->picking = a->masking = false;
        }
        if (e->button.button == SDL_BUTTON_LEFT || e->button.button == SDL_BUTTON_MIDDLE) a->panning = false;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (in_canvas(a, e->wheel.mouse_x, e->wheel.mouse_y) && !ai_ui_covers(e->wheel.mouse_x, e->wheel.mouse_y) &&
            !ed_covers(e->wheel.mouse_x, e->wheel.mouse_y) && !style_ui_covers(e->wheel.mouse_x, e->wheel.mouse_y) &&
            !action_ui_covers(e->wheel.mouse_x, e->wheel.mouse_y) && !a->popup_open && !ie_doc_in_stroke(a->doc) &&
            !ed_dragging(a->ed)) {
            const float k = density(a);
            canvas_zoom_by(a->view, a->doc, SDL_pow(1.2, (double)e->wheel.y), e->wheel.mouse_x * k,
                           e->wheel.mouse_y * k);
        }
        break;
    case SDL_EVENT_RENDER_TARGETS_RESET:
    case SDL_EVENT_RENDER_DEVICE_RESET:
        use_renderer(a, a->ren);
        ImGui_ImplSDLRenderer3_DestroyDeviceObjects();
        break;
    default: break;
    }
}

/* ---- user interface ---- */

static void graphics_menu(App *a) {
    if (!ImGui::BeginMenu("Graphics")) return;
    for (int i = 0; i < gfx_count(); i++) {
        const char *d = gfx_driver(i);
        if (!ImGui::MenuItem(gfx_name(d), NULL, !SDL_strcmp(d, gfx_choice())) || !SDL_strcmp(d, gfx_choice())) continue;
        if (gfx_choose(d))
            set_status(a, "Graphics: %s, from the next start on.", gfx_name(d));
        else
            set_status(a, "The graphics setting could not be saved.");
    }
    ImGui::Separator();
    ImGui::TextDisabled("In use: %s", gfx_name(SDL_GetRendererName(a->ren)));
    ImGui::EndMenu();
}

static void menus(App *a) {
    const bool idle = a->dialog == DIALOG_NONE;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New...", KEY_CTRL "+N", false, idle)) ask_new(a);
        if (ImGui::MenuItem("Open...", KEY_CTRL "+O", false, idle)) ask_open(a);
        if (ImGui::MenuItem("Recover unsaved work...", NULL, false, idle && autosave_found_count() > 0))
            a->want_popup = POPUP_RECOVER;
        if (ImGui::BeginMenu("Example materials", idle)) {
            const int i = matws_example_menu();
            if (i >= 0) want_example(a, i);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Import as layer...", NULL, false, idle)) start_dialog(a, DIALOG_IMPORT);
        ImGui::Separator();
        if (ImGui::MenuItem("Save", KEY_CTRL "+S", false, idle)) save(a, false);
        if (ImGui::MenuItem("Save as / Export...", KEY_CTRL "+Shift+S", false, idle)) save(a, true);
        if (ImGui::MenuItem("Close", KEY_CTRL "+W", false, idle && can_close(a))) a->close_tab = a->tabs[a->tab].id;
#if !defined(IE_MOBILE)
        if (ImGui::MenuItem("Batch process...")) action_ui_show_batch();
        ImGui::SetItemTooltip("Run an action over many files, or convert or shrink them");
        if (ImGui::MenuItem("Export for print...", NULL, false, idle)) {
            ed_settle(a->ed);
            colour_ui_open_print();
        }
        ImGui::SetItemTooltip("A TIFF file in CMYK, Lab or another profile");
        ImGui::Separator();
        if (ImGui::MenuItem("Print...", KEY_CTRL "+P", false, idle)) start_print(a);
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", KEY_CTRL "+Q", false, idle)) request(a, NEXT_QUIT);
#endif
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        char label[160];
        const char *what = ie_doc_undo_label(a->doc);
        SDL_snprintf(label, sizeof label, what ? "Undo %s###undo" : "Undo###undo", what);
        if (ImGui::MenuItem(label, KEY_CTRL "+Z", false, idle && ie_doc_can_undo(a->doc))) undo(a);
        if (ImGui::MenuItem("Redo", KEY_CTRL "+Y", false, idle && ie_doc_can_redo(a->doc))) redo(a);
        ImGui::BeginDisabled(!idle);
        bool new_image = false;
        ed_edit_menu(a->ed, &new_image);
        if (new_image) paste_new(a);
        ImGui::EndDisabled();
        ImGui::Separator();
        if (ImGui::MenuItem("Actions...", NULL, false, idle)) action_ui_show_actions();
        ImGui::SetItemTooltip("Record edits and make them again on another picture");
        if (ImGui::MenuItem("Settings...", KEY_CTRL "+,", false, idle)) {
            ed_settle(a->ed);
            settings_ui_open();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Image", idle)) {
        if (ImGui::MenuItem("Seamless texture", NULL, ie_doc_mode(a->doc) == IE_CANVAS_WRAP, !endless(a)))
            toggle_wrap(a);
        ImGui::SetItemTooltip("Join the edges, so that painting and filling carry on across them");
        if (ImGui::MenuItem("Turn into infinite canvas", NULL, false, !endless(a))) request(a, NEXT_INFINITE);
        if (ImGui::BeginMenu("Colour depth")) {
            for (const auto &k : DEPTHS) {
                if (ImGui::MenuItem(k.name, NULL, k.fmt == ie_doc_format(a->doc))) set_depth(a, k.fmt);
                ImGui::SetItemTooltip("%s", k.help);
            }
            ImGui::EndMenu();
        }
        colour_ui_image_items(a->doc);
        ImGui::Separator();
        ed_image_menu(a->ed);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Layer", idle)) {
        const int i = ie_doc_active(a->doc), n = ie_doc_layer_count(a->doc);
        if (ImGui::MenuItem("New layer", KEY_CTRL "+Shift+N")) add_layer(a);
        const int picked = ie_doc_picked_count(a->doc);
        if (ImGui::MenuItem("Duplicate")) {
            ed_settle(a->ed);
            ie_doc_duplicate_picked(a->doc);
        }
        if (ImGui::MenuItem("Merge down", NULL, false, i > 0 && ie_doc_layer(a->doc, i - 1)->visible)) merge_down(a, i);
        if (ImGui::MenuItem("Delete", NULL, false, n > 1)) {
            ed_settle(a->ed);
            ie_doc_delete_picked(a->doc);
        }
        if (ImGui::MenuItem("Group the picked layers", KEY_CTRL "+G", false, picked > 1)) {
            ed_settle(a->ed);
            ie_doc_group_picked(a->doc, "Group");
        }
        if (ImGui::MenuItem("Layer effects...", NULL, false, style_ui_possible(a->doc))) {
            ed_settle(a->ed);
            style_ui_open();
        }
        ed_layer_menu(a->ed);
        ImGui::EndMenu();
    }
    ImGui::BeginDisabled(!idle);
    ed_filter_menu(a->ed);
    ed_select_menu(a->ed);
    ImGui::EndDisabled();
    ai_ui_menu(a->doc);
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Fit in window", KEY_CTRL "+0")) a->fit_wanted = true;
        if (ImGui::MenuItem("Actual size", KEY_CTRL "+1")) {
            a->fitted = false;
            canvas_actual_size(a->view, a->doc);
        }
        if (ImGui::MenuItem("Go to start", NULL, false, endless(a))) ie_view_home(a->doc);
        if (ImGui::MenuItem("Zoom in", KEY_CTRL "++")) zoom_centre(a, 1.25);
        if (ImGui::MenuItem("Zoom out", KEY_CTRL "+-")) zoom_centre(a, 0.8);
        colour_ui_view_items();
        ed_view_items(a->ed);
        if (a->touch_ui) { /* there is no room for a Help menu */
            ImGui::MenuItem("Draw with fingers", NULL, &a->fingers.draw);
            if (ImGui::MenuItem("Gestures and version")) a->want_popup = POPUP_ABOUT;
        }
        ImGui::Separator();
        graphics_menu(a);
        if (ImGui::MenuItem("Material and shader workspace", "F6", matws_is_open(a->material), !endless(a)))
            matws_toggle(a->material);
        ImGui::EndMenu();
    }
    if (!a->touch_ui && ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Shortcuts and version")) a->want_popup = POPUP_ABOUT;
        ImGui::EndMenu();
    }
}

static void menu_bar(App *a) {
    if (!titlebar_begin()) return;
    menus(a);
    titlebar_end();
}

static const ImGuiWindowFlags PANEL = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;

static void tool_panel(App *a) {
    const ImGuiStyle &st = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, SDL_floorf(st.ItemSpacing.y * 0.4f)));
    for (int i = 0; i < TOOL_COUNT; i++) {
        const bool on = a->tool == i;
        /* Painting, looking, selecting, changing, adding, retouching, AI. */
        if (i == TOOL_PICKER || i == TOOL_EDIT || edit_tool((Tool)i) == ED_MOVE || edit_tool((Tool)i) == ED_GRADIENT ||
            edit_tool((Tool)i) == ED_CLONE || i == TOOL_MASK)
            ImGui::Dummy(ImVec2(0, st.ItemSpacing.y));
        theme_push_choice(on);
        const char *off = tool_problem(a, (Tool)i);
        ImGui::BeginDisabled(off != NULL);
        if (ImGui::Button(TOOLS[i].name, ImVec2(-1, ImGui::GetFrameHeight() * 1.2f))) pick_tool(a, (Tool)i);
        ImGui::EndDisabled();
        theme_pop_choice();
        if (!off)
            ImGui::SetItemTooltip("%s (%s)", TOOLS[i].help, TOOLS[i].key);
        else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", off);
    }
    ImGui::PopStyleVar(2);
}

static bool percent_slider(const char *label, float *v, float lo) {
    float p = *v * 100.0f;
    if (!ImGui::SliderFloat(label, &p, lo, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) return false;
    *v = SDL_roundf(p) / 100.0f;
    return true;
}

static void colour_section(App *a) {
    const Tool shown = a->sampling ? a->sample_back : a->tool;
    const EditTool et = edit_tool(shown);
    const bool opacity_used = shown == TOOL_BRUSH || shown == TOOL_ERASER || shown == TOOL_FILL || et == ED_GRADIENT ||
                              et == ED_CLONE || et == ED_HEAL;
    if (colour_panel(&a->colours, a->colour, &a->brush.opacity, opacity_used, a->tool == TOOL_PICKER)) {
        if (a->tool == TOOL_PICKER) {
            if (a->sampling) pick_tool(a, a->sample_back);
        } else {
            const Tool back = a->tool;
            pick_tool(a, TOOL_PICKER);
            if (a->tool == TOOL_PICKER) {
                a->sampling = true;
                a->sample_back = back;
            }
        }
    }
}

static void tool_section(App *a) {
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    switch (a->tool) {
    case TOOL_BRUSH:
    case TOOL_ERASER:
        switch (brush_ui(a->ren, &a->brush, &a->smoothing)) {
        case BRUSH_ASK_TIP: start_dialog(a, DIALOG_BRUSH_TIP); break;
        case BRUSH_ASK_TEXTURE: start_dialog(a, DIALOG_BRUSH_TEXTURE); break;
        case BRUSH_ASK_NOTHING: break;
        }
        break;
    case TOOL_FILL:
        ImGui::SliderInt("Tolerance", &a->fill_tolerance, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
        break;
    case TOOL_PICKER:
        ImGui::TextWrapped(a->touch_ui ? "Tap the image to take a colour." : "Click the image to take a colour.");
        break;
    case TOOL_PAN:
        ImGui::TextWrapped(a->touch_ui ? "Drag to move. Pinch to zoom." : "Drag to move. Scroll to zoom.");
        break;
    case TOOL_MASK:
        ImGui::SliderFloat("Size", &a->brush.size, 1.0f, 1000.0f, "%.0f px",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        ai_ui_mask_options(a->doc);
        break;
    default: ed_options(a->ed); break;
    }
    ImGui::PopItemWidth();
}

static void colour_and_brush(App *a) {
    ImGui::SeparatorText("Colour");
    colour_section(a);
    ImGui::SeparatorText(TOOLS[a->tool].name);
    tool_section(a);
}

static void layer_panel(App *a) {
    ie_doc *d = a->doc;
    /* A click here is about another layer or another setting. */
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        ImGui::GetMousePos().y > ImGui::GetCursorScreenPos().y)
        ed_settle(a->ed);
    const int act = ie_doc_active(d), n = ie_doc_layer_count(d);
    ie_layer_props p = *ie_doc_layer(d, act);
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo("Blend", BLENDS[p.blend].name, ImGuiComboFlags_HeightLargest)) {
        for (const auto &b : BLEND_LIST) {
            if (b.part) ImGui::SeparatorText(b.part);
            const bool on = p.blend == b.mode;
            if (ImGui::Selectable(BLENDS[b.mode].name, on) && !on) {
                p.blend = b.mode;
                ie_doc_set_props(d, act, &p, "Blend mode");
            }
            ImGui::SetItemTooltip("%s", BLENDS[b.mode].help);
            if (on && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
        }
        ImGui::EndCombo();
    } else
        ImGui::SetItemTooltip("%s", BLENDS[p.blend].help);
    if (percent_slider("Opacity##layer", &p.opacity, 0.0f)) ie_doc_preview_props(d, act, &p);
    if (ImGui::IsItemDeactivated()) ie_doc_commit_preview(d, "Layer opacity");
    ImGui::PopItemWidth();

    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float bw = (ImGui::GetContentRegionAvail().x - gap * 2) / 3;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ImGui::GetStyle().FramePadding.x * 0.5f, ImGui::GetStyle().FramePadding.y));
    enum { DO_NONE, DO_DUP, DO_DEL, DO_UP, DO_DOWN, DO_MERGE } act_on = DO_NONE;
    if (ImGui::Button("Add", ImVec2(bw, 0))) {
        add_layer(a);
        a->rename = -1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate", ImVec2(bw, 0))) act_on = DO_DUP;
    ImGui::SameLine();
    ImGui::BeginDisabled(n < 2);
    if (ImGui::Button("Delete", ImVec2(bw, 0))) act_on = DO_DEL;
    ImGui::EndDisabled();
    ImGui::BeginDisabled(act >= n - 1);
    if (ImGui::Button("Up", ImVec2(bw, 0))) act_on = DO_UP;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(act < 1 && ie_doc_layer_depth(d, act) == 0);
    if (ImGui::Button("Down", ImVec2(bw, 0))) act_on = DO_DOWN;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(act < 1 || !ie_doc_layer(d, act - 1)->visible);
    if (ImGui::Button("Merge", ImVec2(bw, 0))) act_on = DO_MERGE;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Merge the active layer into the one below, or a group into one layer");
    ImGui::BeginDisabled(!style_ui_possible(d));
    if (ImGui::Button("Effects...", ImVec2(-1, 0))) {
        ed_settle(a->ed);
        style_ui_open();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Shadows, glows, outline and bevel that stay editable");
    ImGui::PopStyleVar();
    switch (act_on) {
    case DO_DUP: ie_doc_duplicate_picked(d); break;
    case DO_DEL: ie_doc_delete_picked(d); break;
    case DO_UP: ie_doc_move_layer_step(d, act, true); break;
    case DO_DOWN: ie_doc_move_layer_step(d, act, false); break;
    case DO_MERGE: merge_down(a, act); break;
    case DO_NONE: break;
    }
    if (act_on != DO_NONE) a->rename = -1;
    const int count = ie_doc_layer_count(d);
    ed_layer_panel(a->ed);
    if (ie_doc_layer_count(d) != count) a->rename = -1;

    if (ImGui::BeginChild(
            "list", ImVec2(0, SDL_max(ImGui::GetContentRegionAvail().y, ImGui::GetFrameHeightWithSpacing() * 3.0f)),
            ImGuiChildFlags_Borders)) {
        for (int i = ie_doc_layer_count(d) - 1; i >= 0; i--) {
            ie_layer_props q = *ie_doc_layer(d, i);
            ImGui::PushID(i);
            ed_row_begin(a->ed, i);
            if (ImGui::Checkbox("##visible", &q.visible)) {
                if (ie_doc_picked_count(d) > 1 && ie_doc_layer_picked(d, i))
                    ie_doc_show_picked(d, q.visible);
                else
                    ie_doc_set_props(d, i, &q, q.visible ? "Show layer" : "Hide layer");
            }
            ImGui::SetItemTooltip("Show or hide this layer");
            ImGui::SameLine();
            if (a->rename == i) {
                if (a->rename_focus) {
                    ImGui::SetKeyboardFocusHere();
                    a->rename_focus = false;
                }
                ImGui::SetNextItemWidth(-1);
                const bool enter = ImGui::InputText("##name", a->rename_text, sizeof a->rename_text,
                                                    ImGuiInputTextFlags_EnterReturnsTrue |
                                                        ImGuiInputTextFlags_AutoSelectAll);
                if (enter || ImGui::IsItemDeactivated()) {
                    if (!ImGui::IsKeyPressed(ImGuiKey_Escape) && a->rename_text[0]) {
                        SDL_strlcpy(q.name, a->rename_text, sizeof q.name);
                        ie_doc_set_props(d, i, &q, "Rename layer");
                    }
                    a->rename = -1;
                }
            } else {
                char row[IE_LAYER_NAME_MAX + 8];
                SDL_snprintf(row, sizeof row, "%s###row", q.name);
                if (ImGui::Selectable(row, ie_doc_layer_picked(d, i),
                                      ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
                    const SDL_Keymod mod = SDL_GetModState();
                    const bool ctrl = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
                    if (ctrl)
                        ie_doc_pick_layer(d, i, !ie_doc_layer_picked(d, i));
                    else if (mod & SDL_KMOD_SHIFT)
                        ie_doc_pick_range(d, i);
                    else
                        ie_doc_set_active(d, i);
                    if (!ctrl && !(mod & SDL_KMOD_SHIFT) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        a->rename = i;
                        a->rename_focus = true;
                        SDL_strlcpy(a->rename_text, q.name, sizeof a->rename_text);
                    }
                }
                const char *recipe = ie_doc_layer_recipe(d, i);
                ImGui::SetItemTooltip("%s%sDouble-click to rename. " KEY_CTRL " or Shift+click picks several.",
                                      recipe ? ai_ui_recipe_text(recipe) : "", recipe ? "\n" : "");
                ed_row_end(a->ed, i);
            }
            fx_ui_rows(ed_host(a->ed), i);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

static void status_bar(App *a) {
    double x, y;
    doc_pos(a, a->mx, a->my, &x, &y);
    char pos[64] = "";
    if (ie_doc_mode(a->doc) == IE_CANVAS_WRAP) { /* the place in the texture, whichever repeat this is */
        const double w = ie_doc_width(a->doc), h = ie_doc_height(a->doc);
        x -= SDL_floor(x / w) * w;
        y -= SDL_floor(y / h) * h;
    }
    if (in_canvas(a, a->mx, a->my)) SDL_snprintf(pos, sizeof pos, "   %.0f, %.0f", SDL_floor(x), SDL_floor(y));
    char zoom[48];
    canvas_zoom_text(a->view, a->doc, zoom, sizeof zoom);
    char colours[200];
    colour_ui_describe(a->doc, colours, sizeof colours);
    const int bits = bits_of(a->doc);
    if (endless(a))
        ImGui::Text("Infinite   %d-bit%s   %s", bits, colours, zoom);
    else
        ImGui::Text("%d x %d%s   %d-bit%s   %s%s", ie_doc_width(a->doc), ie_doc_height(a->doc),
                    ie_doc_mode(a->doc) == IE_CANVAS_WRAP ? " seamless" : "", bits, colours, zoom, pos);
    ImGui::SameLine(0, ImGui::GetFontSize() * 2.0f);
    ImGui::SetCursorPosX(SDL_max(ImGui::GetCursorPosX(), ImGui::GetFontSize() * 24.0f));
    ImGui::TextUnformatted(a->status);
}

/* The first button of a dialog, which does what the dialog is about. */
static float dialog_button_width(void) {
    return SDL_min(ImGui::GetFontSize() * 7.0f, ImGui::GetMainViewport()->WorkSize.x * 0.27f);
}
static bool dialog_main(const char *label) { return theme_primary(label, ImVec2(dialog_button_width(), 0)); }
static bool dialog_button(const char *label) { return ImGui::Button(label, ImVec2(dialog_button_width(), 0)); }

static void recover_popup(App *a, bool esc) {
    const float em = ImGui::GetFontSize();
    const int n = autosave_found_count();
    int open = -1, drop = -1;
    if (ImGui::IsWindowAppearing()) a->deleting = -1;
    ImGui::PushTextWrapPos(SDL_min(em * 48, ImGui::GetMainViewport()->WorkSize.x - em * 3));
    ImGui::TextUnformatted("White Room ended before this work was saved:");
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(em * 0.6f, em * 0.15f));
    const float wide = SDL_min(em * 48, ImGui::GetMainViewport()->WorkSize.x - em * 3);
    const ImGuiTableColumnFlags extra = wide < em * 36 ? ImGuiTableColumnFlags_Disabled : 0;
    if (ImGui::BeginTable("copies", 4, ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                          ImVec2(wide, (ImGui::GetFrameHeight() + em * 0.3f) * (float)SDL_min(n, 8) + 1))) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("when", extra);
        ImGui::TableSetupColumn("size", extra);
        for (int i = 0; i < n; i++) {
            const autosave_found *f = autosave_found_at(i);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(f->name);
            if (f->path[0]) ImGui::SetItemTooltip("%s", f->path);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f->when);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f->size);
            ImGui::TableNextColumn();
            if (ImGui::Button("Open")) open = i;
            ImGui::SameLine();
            if (ImGui::Button(a->deleting == i ? "Really delete?###delete" : "Delete###delete", ImVec2(em * 8, 0))) {
                if (a->deleting == i)
                    drop = i;
                else
                    a->deleting = i;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::Spacing();
    ImGui::TextDisabled(
        "Your own files were not changed. What stays here is offered again next time,\nand under File > Recover unsaved work.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (drop >= 0) {
        a->deleting = -1;
        if (!autosave_delete(drop)) set_status(a, "The copy could not be deleted: %s", SDL_GetError());
    }
    bool all = false;
    if (n > 1) {
        all = dialog_main("Open all");
        ImGui::SameLine();
    }
    const bool later = n > 1 ? dialog_button("Later") : dialog_main("Later");
    if (all)
        open_copies(a);
    else if (open >= 0)
        open_copy(a, open); /* the rest stays on offer */
    if (later || esc || autosave_found_count() == 0 || a->want_popup != POPUP_NONE) ImGui::CloseCurrentPopup();
}

static void popups(App *a) {
    static const char *const NAMES[] = { NULL,        "New image",     "Unsaved changes", "Something went wrong",
                                         "File path", "Replace file?", "About " APP_NAME, "Recover unsaved work",
                                         "Please note" };
    if (a->want_popup != POPUP_NONE) {
        ImGui::OpenPopup(NAMES[a->want_popup]);
        a->want_popup = POPUP_NONE;
    }
    const ImGuiWindowFlags fl = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    const ImVec2 mid = ImGui::GetMainViewport()->GetCenter();
    const float em = ImGui::GetFontSize();
    const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape, false), enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false);

    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_NEW], NULL, fl)) {
        static const char *const KINDS[] = { "Fixed size", "Seamless texture", "Infinite" },
                                 *const PAPERS[] = { "White", "Transparent" },
                                 *const TURNS[] = { "Portrait", "Landscape" },
                                 *const BITS[] = { "8 bits", "16 bits", "32 bits" };
        if (ImGui::IsWindowAppearing()) a->new_deep = settings()->new_bits / 16;
        theme_segments("##canvas", KINDS, 3, &a->new_kind, 0);
        ImGui::Spacing();
        const bool sized = a->new_kind != 2;
        if (sized) {
            char text[96];
            paper_label(a->new_paper, text, sizeof text);
            bool changed = false;
            if (ImGui::BeginCombo("Size", text, ImGuiComboFlags_HeightLarge)) {
                for (int i = -1; i < ie_paper_count(); i++) {
                    paper_label(i, text, sizeof text);
                    if (ImGui::Selectable(text, i == a->new_paper)) {
                        a->new_paper = i;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (dpi_input("Resolution", &a->new_dpi)) changed = true;
            const ie_paper *p = ie_paper_at(a->new_paper);
            if (p) {
                int turn = a->new_landscape;
                if (theme_segments("##turn", TURNS, 2, &turn, ImGui::CalcItemWidth())) {
                    a->new_landscape = turn == 1;
                    changed = true;
                }
                if (changed && a->new_dpi > 0) {
                    a->new_w = ie_mm_to_px(a->new_landscape ? p->h : p->w, a->new_dpi);
                    a->new_h = ie_mm_to_px(a->new_landscape ? p->w : p->h, a->new_dpi);
                }
            }
            ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true); /* Enter creates at once */
            if (ImGui::InputInt("Width", &a->new_w, 0)) a->new_paper = -1;
            if (ImGui::InputInt("Height", &a->new_h, 0)) a->new_paper = -1;
            ImGui::PopItemFlag();
        } else
            ImGui::TextUnformatted("No size and no zoom limit.");
        theme_segments("Background", PAPERS, 2, &a->new_bg, ImGui::CalcItemWidth());
        theme_segments("Colour depth", BITS, 3, &a->new_deep, ImGui::CalcItemWidth());
        ImGui::SetItemTooltip(
            "Bits for each of red, green, blue and transparency. 16 bits keep gradients\nsmooth through many edits, and take twice the memory. 32 bits also hold light\nbrighter than white, and take four times the memory.");
        const bool ok = !sized || ie_doc_size_ok(a->new_w, a->new_h);
        if (sized && ok && a->new_dpi > 0) {
            char size[96];
            paper_size_text(a->new_w * 25.4 / a->new_dpi, a->new_h * 25.4 / a->new_dpi, size, sizeof size);
            ImGui::TextDisabled("Prints at %s", size);
        }
        if (!ok)
            ImGui::TextWrapped("Sizes run from 1 to %d pixels, up to %d megapixels.%s", IE_DOC_MAX_SIDE,
                               IE_DOC_MAX_PIXELS / 1000000,
                               a->new_paper >= 0 ? " Choose a lower resolution for this paper." : "");
        ImGui::BeginDisabled(!ok);
        if (dialog_main("Create") || (enter && ok)) {
            const int bits = a->new_deep ? a->new_deep * 16 : 8;
            if (bits != settings()->new_bits) {
                settings()->new_bits = bits;
                settings_save();
            } /* the next one starts with it */
            ie_doc *d = sized ? make_doc(a->new_w, a->new_h, a->new_bg == 1, a->new_kind == 1)
                              : make_endless(a->new_bg == 1);
            if (d) {
                if (sized) {
                    ie_doc_set_dpi(d, a->new_dpi);
                    ie_doc_mark_saved(d);
                }
                if (add_doc(a, d, NULL)) set_status(a, "New image");
            } else
                show_error(a, "There is not enough memory for an image of this size.");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_UNSAVED], NULL, fl)) {
        ImGui::Text("\"%s\" has changes that are not saved.", tab_name(a, a->tab));
        const int unsaved = a->next == NEXT_QUIT ? unsaved_count(a) : 1;
        if (unsaved == 2)
            ImGui::TextDisabled("So does 1 more image.");
        else if (unsaved > 2)
            ImGui::TextDisabled("So do %d more images.", unsaved - 1);
        ImGui::Spacing();
        if (dialog_main("Save")) {
            ImGui::CloseCurrentPopup();
            save(a, false);
        }
        ImGui::SameLine();
        if (dialog_button("Don't save")) {
            ImGui::CloseCurrentPopup();
            a->tabs[a->tab].given_up = true;
            do_next(a);
        }
        ImGui::SameLine();
        if (unsaved > 1) {
            if (dialog_button("Save none")) {
                ImGui::CloseCurrentPopup();
                for (int i = 0; i < a->tab_count; i++) a->tabs[i].given_up = true;
                do_next(a);
            }
            ImGui::SameLine();
        }
        if (dialog_button("Cancel") || esc) {
            ImGui::CloseCurrentPopup();
            a->next = NEXT_NONE;
        }
        ImGui::EndPopup();
    }
    static const int MESSAGES[2] = { POPUP_ERROR, POPUP_NOTE };
    for (const int which : MESSAGES) { /* a message and OK */
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[which], NULL, fl)) {
        ImGui::PushTextWrapPos(SDL_min(em * 30.0f, ImGui::GetMainViewport()->WorkSize.x - em * 3));
        ImGui::TextUnformatted(a->message);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (dialog_main("OK") || esc || enter) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_PATH], NULL, fl)) {
        const bool saving = a->dialog == DIALOG_SAVE;
        ImGui::TextUnformatted(
            !saving ? "Open this path:"
            : endless(a)
                ? "Save to this path (.iem keeps everything; .png, .jpg, .webp, .tif, .pdf and others show the view):"
                : "Save to this path (.ora and .psd keep layers; .png, .jpg, .webp, .tif, .gif, .bmp, .tga, .pdf are flat):");
        ImGui::SetNextItemWidth(em * 34.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool go = ImGui::InputText("##path", a->path_input, sizeof a->path_input,
                                         ImGuiInputTextFlags_EnterReturnsTrue);
        if ((dialog_main("OK") || go) && a->path_input[0]) {
            ImGui::CloseCurrentPopup();
            char chosen[sizeof a->path_input];
            SDL_strlcpy(chosen, a->path_input, sizeof chosen);
            if (saving && ie_io_kind_from_path(chosen) != IE_FILE_UNKNOWN && app_file_exists(chosen) &&
                !(a->path && !SDL_strcmp(a->path, chosen))) {
                a->dialog = DIALOG_NONE;
                set_path(&a->overwrite_path, chosen);
                a->want_popup = POPUP_OVERWRITE;
            } else
                dialog_result(a, chosen, -1, false);
        }
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc || a->quit_wanted) {
            ImGui::CloseCurrentPopup();
            dialog_result(a, NULL, -1, false);
        }
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_OVERWRITE], NULL, fl)) {
        ImGui::Text("\"%s\" already exists. Replace it?", a->overwrite_path ? app_basename(a->overwrite_path) : "");
        ImGui::Spacing();
        if (dialog_main("Replace")) {
            ImGui::CloseCurrentPopup();
            if (a->overwrite_path) save_to(a, a->overwrite_path);
        }
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc) {
            ImGui::CloseCurrentPopup();
            a->next = NEXT_NONE;
        }
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_RECOVER], NULL, fl)) {
        recover_popup(a, esc);
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_ABOUT], NULL, fl)) {
        ImGui::Text("%s %s   (graphics: %s)", APP_NAME, IE_VERSION, gfx_name(SDL_GetRendererName(a->ren)));
        ImGui::Text("Started in %.2f seconds", startup_total() / 1000.0);
        ImGui::SetItemTooltip("%s", startup_report());
        ImGui::TextWrapped(
            "MIT licence. Uses SDL3, Dear ImGui, stb, cgltf, ufbx, MikkTSpace, glslang, SPIRV-Cross and yyjson.");
        static const char *const TAPS[][2] = { { "Two fingers", "Move and zoom" },
                                               { "Tap with two", "Undo" },
                                               { "Tap with three", "Redo" },
                                               { "Tap the tool again", "Its settings" },
                                               { "Pen", "Draws, while fingers move the view" } };
        ImGui::SeparatorText(a->touch_ui ? "Gestures" : "Shortcuts");
        for (int i = 0; a->touch_ui && i < (int)SDL_arraysize(TAPS); i++) {
            ImGui::TextUnformatted(TAPS[i][0]);
            ImGui::SameLine(em * 8.5f);
            ImGui::TextWrapped("%s", TAPS[i][1]);
        }
        static const char *const KEYS[][2] = { { "B  E  G  I  H", "Brush, eraser, fill, picker, pan" },
                                               { "R  O  L  W", "Select: rectangle, ellipse, lasso, wand" },
                                               { "V  T  C", "Move, transform, crop" },
                                               { "D  X  K", "Gradient, text, AI mask" },
                                               { "S  J  M  Y  N", "Clone, heal, smudge, dodge, burn" },
                                               { "Shift, " KEY_CTRL, "Add to, subtract from the selection" },
                                               { KEY_CTRL "+A, D, Shift+I", "Select all, none, invert" },
                                               { KEY_CTRL "+C, X, V", "Copy, cut, paste as layer" },
                                               { KEY_CTRL "+Shift+V", "Paste as new image" },
                                               { "Ctrl+Tab, " KEY_CTRL "+W", "Next image, close image" },
                                               { KEY_CTRL "+J, " KEY_CTRL "+G", "Copy to new layer, group" },
                                               { KEY_CTRL "+Alt+G", "Clip to layer below, or release" },
                                               { "Enter, Esc", "Apply or drop a transform, crop or filter" },
                                               { "[  and  ]", "Brush size" },
                                               { "Alt+click", "Pick a colour" },
                                               { "Scroll wheel", "Zoom at the pointer" },
                                               { "Space+drag", "Move the view (also middle-mouse drag)" },
                                               { KEY_CTRL "+0, " KEY_CTRL "+1", "Fit, actual size" },
                                               { KEY_CTRL "+Z, " KEY_CTRL "+Y", "Undo, redo" },
                                               { KEY_CTRL "+P", "Print" },
                                               { KEY_CTRL "+,", "Settings" },
                                               { KEY_CTRL "+F", "Repeat the last filter" },
                                               { "F6", "Material and shader workspace" },
                                               { "Esc in a stroke", "Cancel the stroke" } };
        for (int i = 0; !a->touch_ui && i < (int)SDL_arraysize(KEYS); i++) {
            ImGui::TextUnformatted(KEYS[i][0]);
            ImGui::SameLine(em * 11.0f);
            ImGui::TextUnformatted(KEYS[i][1]);
        }
        if (dialog_main("Close") || esc) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void set_cursor(App *a, bool over) {
    static SDL_Cursor *cur[5];
    ImGuiIO &io = ImGui::GetIO();
    int want = 0;
    if (over || a->panning) want = (a->panning || a->space || a->tool == TOOL_PAN) ? 2 : 1;
    if (want == 1) {
        const int guide = ed_over_guide(a->ed, a->mx, a->my);
        if (guide) want = guide == 1 ? 3 : 4;
    }
    if (want)
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    if (want == a->cursor) return;
    a->cursor = want;
    if (!cur[1]) {
        cur[0] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
        cur[1] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
        cur[2] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
        cur[3] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
        cur[4] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    }
    if (cur[want]) SDL_SetCursor(cur[want]);
}

static void settle(void *user) { ed_settle(((App *)user)->ed); }

/* The whole window without a rectangle. */
static void fill(SDL_Renderer *ren, ImU32 colour, const SDL_FRect *where) {
    SDL_SetRenderDrawColor(ren, (Uint8)(colour >> IM_COL32_R_SHIFT), (Uint8)(colour >> IM_COL32_G_SHIFT),
                           (Uint8)(colour >> IM_COL32_B_SHIFT), 255);
    if (where)
        SDL_RenderFillRect(ren, where);
    else
        SDL_RenderClear(ren);
}

/* The open documents, along the top of `room`, which loses that part. There for
 * a single one too, so that it can be closed. What was clicked is dealt with
 * after the frame. */
static void tab_strip(App *a, SDL_FRect *room) {
    const float gap = theme_gap(), h = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(room->x, room->y));
    ImGui::SetNextWindowSize(ImVec2(SDL_max(1.0f, room->w), h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    const bool open = ImGui::Begin("documents", NULL, PANEL | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2); /* not for the tooltips */
    ImGui::PushStyleVar(ImGuiStyleVar_TabBarBorderSize, 0.0f);
    if (open &&
        ImGui::BeginTabBar("##documents", ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_TabListPopupButton |
                                              ImGuiTabBarFlags_NoTooltip)) {
        ImGui::BeginDisabled(a->dialog != DIALOG_NONE);
        const int now = a->tabs[a->tab].id;
        const bool behind = a->tab_drawn != now; /* the strip learns of a change one frame later */
        int chosen = 0;
        for (int i = 0; i < a->tab_count; i++) {
            const Tab *t = &a->tabs[i];
            char label[300];
            bool stay = true;
            SDL_snprintf(label, sizeof label, "%.200s###%d", tab_name(a, i), t->id);
            const ImGuiTabItemFlags fl = (ie_doc_modified(t->doc) ? ImGuiTabItemFlags_UnsavedDocument : 0) |
                                         (behind && t->id == now ? ImGuiTabItemFlags_SetSelected : 0);
            if (ImGui::BeginTabItem(label, can_close(a) ? &stay : NULL, fl)) {
                chosen = t->id;
                ImGui::EndTabItem();
            }
            if (tab_path(a, i)) ImGui::SetItemTooltip("%s", tab_path(a, i));
            if (!stay) a->close_tab = t->id;
        }
        if (behind) {
            if (chosen == now) a->tab_drawn = now;
        } else if (chosen && chosen != now)
            a->go_tab = chosen;
        ImGui::EndDisabled();
        ImGui::EndTabBar();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    room->y += h + gap;
    room->h = SDL_max(1.0f, room->h - h - gap);
}

/* Between frames: what was clicked in the strip. */
static void tab_clicks(App *a) {
    const int go = tab_by_id(a, a->go_tab), close = tab_by_id(a, a->close_tab);
    a->go_tab = a->close_tab = 0;
    if (a->dialog != DIALOG_NONE || a->want_popup != POPUP_NONE || a->next != NEXT_NONE) {
        a->tab_drawn = 0;
        return;
    }
    if (close >= 0)
        close_tab(a, close);
    else if (go >= 0)
        show_tab(a, go);
    if (go >= 0 && go != a->tab) a->tab_drawn = 0;
}

static void desk_layout(App *a) {
    menu_bar(a);
    const ImGuiIO &io = ImGui::GetIO();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize(),
                bar = SDL_ceilf(SDL_max(ImGui::GetFrameHeight() * 1.2f, ImGui::GetStyle().WindowMinSize.y)),
                gap = theme_gap();
    const ImVec2 o = vp->WorkPos, s = vp->WorkSize;
    const float lw = SDL_roundf(em * 7.5f), rw = SDL_roundf(em * 19.0f);
    /* Cards with gaps between them. The space for the picture is what is left. */
    const float tall = SDL_max(1.0f, s.y - bar - gap * 3), across = SDL_max(1.0f, s.x - lw - rw - gap * 4);
    ImGui::SetNextWindowPos(ImVec2(o.x + gap, o.y + gap));
    ImGui::SetNextWindowSize(ImVec2(lw, tall));
    if (ImGui::Begin("tools", NULL, PANEL)) tool_panel(a);
    ImGui::End();
    ImGui::SetNextWindowPos(ImVec2(o.x + s.x - rw - gap, o.y + gap));
    ImGui::SetNextWindowSize(ImVec2(rw, tall));
    /* Keep room for the scroll bar: if it narrowed the panel, the colours would
     * shrink, everything would fit again and the bar would flicker. */
    const float side_pad = ImGui::GetStyle().WindowPadding.x;
    ImGui::SetNextWindowContentSize(
        ImVec2(rw - side_pad - SDL_max(side_pad, ImGui::GetStyle().ScrollbarSize + side_pad * 0.4f), 0));
    if (ImGui::Begin("side", NULL, PANEL)) {
        ImGui::BeginDisabled(ie_doc_in_stroke(a->doc) || a->dialog != DIALOG_NONE);
        /* An adjustment's settings come first, so that they are in sight. */
        ed_properties(a->ed);
        if (!ed_adjusting(a->ed) || ImGui::CollapsingHeader("Colour and tool settings")) colour_and_brush(a);
        ImGui::SeparatorText("Layers");
        layer_panel(a);
        ImGui::EndDisabled();
    }
    ImGui::End();
    ImGui::SetNextWindowPos(ImVec2(o.x + gap, o.y + s.y - bar - gap));
    ImGui::SetNextWindowSize(ImVec2(SDL_max(1.0f, s.x - gap * 2), bar));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(ImGui::GetStyle().WindowPadding.x * 1.3f, SDL_floorf((bar - em) * 0.5f)));
    if (ImGui::Begin("status", NULL, PANEL | ImGuiWindowFlags_NoScrollbar)) status_bar(a);
    ImGui::End();
    ImGui::PopStyleVar();
    if (matws_is_open(a->material) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !a->popup_open &&
        !in_canvas(a, io.MousePos.x, io.MousePos.y) && io.MousePos.x < o.x + s.x - rw - gap &&
        io.MousePos.x >= o.x + lw + gap)
        ed_settle(a->ed);
    a->area = SDL_FRect{ o.x + lw + gap * 2, o.y + gap, across, tall };
    tab_strip(a, &a->area);
}

/* ---- the phone layout ---- */

static bool compact(void) {
    const ImVec2 s = ImGui::GetMainViewport()->Size;
    const float em = ImGui::GetFontSize();
    return s.x < em * 45 || s.y < em * 30;
}

/* Keep clear of rounded corners, cameras and system bars. */
static void inset(App *a) {
    SDL_Rect safe;
    int w = 0, h = 0;
    if (!a->touch_ui || !SDL_GetWindowSafeArea(a->win, &safe) || !SDL_GetWindowSize(a->win, &w, &h)) return;
    ImGuiViewportP *vp = (ImGuiViewportP *)ImGui::GetMainViewport();
    vp->BuildWorkInsetMin = ImVec2((float)safe.x, (float)safe.y);
    vp->BuildWorkInsetMax = ImVec2((float)SDL_max(0, w - safe.x - safe.w), (float)SDL_max(0, h - safe.y - safe.h));
}

enum Sheet { SHEET_NONE, SHEET_TOOL, SHEET_COLOUR, SHEET_LAYERS };

static void card(const char *name, float x, float y, float w, float h, ImGuiWindowFlags more) {
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(SDL_max(1.0f, w), SDL_max(1.0f, h)));
    ImGui::Begin(name, NULL, PANEL | more);
}

static bool sheet_button(App *a, const char *label, Sheet which, float width) {
    theme_push_choice(a->sheet == which);
    const bool hit = ImGui::Button(label, ImVec2(width, 0));
    theme_pop_choice();
    if (hit) a->sheet = a->sheet == which ? SHEET_NONE : which;
    return hit;
}

static void phone_bar(App *a) {
    const bool idle = a->dialog == DIALOG_NONE && !ie_doc_in_stroke(a->doc);
    const float em = ImGui::GetFontSize();
    const ImGuiStyle &st = ImGui::GetStyle();
    const auto button = [&](const char *text) { return ImGui::CalcTextSize(text).x + st.FramePadding.x * 2; };
    const float layers = button("Layers"), swatch = em * 2.6f;
    /* Narrow screens leave out what two and three fingers do as well. */
    const float room = ImGui::GetContentRegionAvail().x - button("Menu") - layers - swatch - st.ItemSpacing.x * 3;
    const bool undo_fits = room >= button("Undo"),
               redo_fits = room >= button("Undo") + button("Redo") + st.ItemSpacing.x;
    theme_push_choice(a->menus_open);
    if (ImGui::Button("Menu")) {
        a->menus_open = !a->menus_open;
        a->menu_used = false;
    }
    theme_pop_choice();
    if (undo_fits) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!idle || !ie_doc_can_undo(a->doc));
        if (ImGui::Button("Undo")) undo(a);
        ImGui::EndDisabled();
    }
    if (redo_fits) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!idle || !ie_doc_can_redo(a->doc));
        if (ImGui::Button("Redo")) redo(a);
        ImGui::EndDisabled();
    }
    /* The colour in use and the layers, at the right. */
    ImGui::SameLine(ImGui::GetWindowWidth() - st.WindowPadding.x - layers - swatch - st.ItemSpacing.x);
    if (ImGui::ColorButton("Colour", ImVec4(a->colour[0], a->colour[1], a->colour[2], 1),
                           ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(swatch, ImGui::GetFrameHeight())))
        a->sheet = a->sheet == SHEET_COLOUR ? SHEET_NONE : SHEET_COLOUR;
    ImGui::SameLine();
    sheet_button(a, "Layers", SHEET_LAYERS, 0);
}

static void phone_tools(App *a, bool column) {
    for (int i = 0; i < TOOL_COUNT; i++) {
        const bool on = a->tool == i;
        if (i && !column) ImGui::SameLine();
        theme_push_choice(on);
        ImGui::BeginDisabled(tool_problem(a, (Tool)i) != NULL);
        if (ImGui::Button(TOOLS[i].name, ImVec2(column ? -1.0f : 0.0f, 0))) {
            if (on)
                a->sheet = a->sheet == SHEET_TOOL ? SHEET_NONE : SHEET_TOOL; /* a second tap shows its settings */
            else
                pick_tool(a, (Tool)i);
        }
        ImGui::EndDisabled();
        theme_pop_choice();
    }
}

static void phone_sheet(App *a) {
    static const char *const TITLES[] = { "", "Tool", "Colour", "Layers" };
    const float close = ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(a->sheet == SHEET_TOOL ? TOOLS[a->tool].name : TITLES[a->sheet]);
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - close);
    const bool done = ImGui::Button("Close");
    ImGui::BeginChild("body");
    ImGui::BeginDisabled(ie_doc_in_stroke(a->doc) || a->dialog != DIALOG_NONE);
    a->sheet_hold = ImRect();
    switch (a->sheet) {
    case SHEET_TOOL: tool_section(a); break;
    case SHEET_COLOUR:
        ImGui::BeginGroup();
        colour_section(a);
        ImGui::EndGroup();
        a->sheet_hold = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        break;
    default:
        ed_properties(a->ed);
        layer_panel(a);
        break;
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    if (done) a->sheet = SHEET_NONE;
}

/* The menus in a row, so that each opens below its name and not under the finger. */
static void phone_menus(App *a, float x, float y, float w, float h) {
    const float em = ImGui::GetFontSize(), names = ImGui::CalcTextSize("FileEditImageLayerFiltersSelectAIView").x;
    const float room = w - ImGui::GetStyle().WindowPadding.x * 2, tight = em * 0.1f;
    /* Smaller letters where even the names alone are too wide. */
    const float shrink = SDL_min(1.0f, (room - tight * 17) / names);
    ImGui::PushFont(NULL, ImGui::GetStyle().FontSizeBase * shrink);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                        ImVec2(SDL_clamp((room - names * shrink) / 17, tight, em * 1.4f), em * 1.1f));
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0, 0, 0, 0));
    card("menus", x, y, w, h, ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoScrollbar);
    if (ImGui::BeginMenuBar()) {
        menus(a);
        ImGui::EndMenuBar();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopFont();
    /* Gone again once something was chosen, or the menu was left. */
    const bool open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (a->menu_used && !open) a->menus_open = false;
    a->menu_used = open;
}

/* What the desktop shows in the status bar appears over the picture for a while. */
static void phone_message(App *a) {
    if (SDL_strcmp(a->told, a->status) != 0) {
        SDL_strlcpy(a->told, a->status, sizeof a->told);
        a->told_at = SDL_GetTicks();
    }
    if (!a->told[0]) return;
    if (SDL_GetTicks() - a->told_at > 4000) {
        a->told[0] = a->status[0] = 0;
        return;
    }
    const float em = ImGui::GetFontSize(), wrap = SDL_max(em, a->area.w - em * 3);
    const ImVec2 size = ImGui::CalcTextSize(a->told, NULL, false, wrap), pad(em * 0.8f, em * 0.5f);
    const ImVec2 at(SDL_roundf(a->area.x + (a->area.w - size.x) * 0.5f), SDL_roundf(a->area.y + em));
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(at.x - pad.x, at.y - pad.y), ImVec2(at.x + size.x + pad.x, at.y + size.y + pad.y),
                      IM_COL32(19, 21, 24, 225), em * 0.8f);
    dl->AddText(NULL, 0, at, ImGui::GetColorU32(ImGuiCol_Text), a->told, NULL, wrap);
}

/* A bar on top, the tools along the bottom, or down the side when the phone
 * lies flat, and one panel at a time over part of the picture's room. */
static void phone_layout(App *a) {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->WorkPos, s = vp->WorkSize;
    const ImGuiStyle &st = ImGui::GetStyle();
    const float em = ImGui::GetFontSize(), gap = theme_gap(), line = ImGui::GetFrameHeight() + st.WindowPadding.y * 2;
    const bool wide = s.x > s.y;
    SDL_FRect room = { o.x + gap, o.y + line + gap * 2, s.x - gap * 2, s.y - line - gap * 3 };
    card("bar", o.x + gap, o.y + gap, s.x - gap * 2, line, ImGuiWindowFlags_NoScrollbar);
    phone_bar(a);
    ImGui::End();
    if (a->menus_open) {
        const float h = ImGui::GetFrameHeight();
        phone_menus(a, room.x, room.y, room.w, h);
        room.y += h + gap;
        room.h -= h + gap;
    }
    if (wide) {
        const float w = SDL_roundf(em * 7.5f);
        card("tools", room.x, room.y, w, room.h, 0);
        phone_tools(a, true);
        ImGui::End();
        room.x += w + gap;
        room.w -= w + gap;
    } else {
        ImGui::SetNextWindowContentSize(ImVec2(0, 0));
        card("strip", room.x, room.y + room.h - line, room.w, line,
             ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar);
        phone_tools(a, false);
        ImGui::End();
        room.h -= line + gap;
    }
    tab_strip(a, &room);
    if (a->sheet) {
        if (wide) {
            const float w = SDL_roundf(SDL_min(em * 20, room.w * 0.55f));
            card("sheet", room.x + room.w - w, room.y, w, room.h, 0);
            room.w -= w + gap;
        } else {
            const float h = SDL_roundf(SDL_min(em * 24, room.h * 0.5f));
            card("sheet", room.x, room.y + room.h - h, room.w, h, 0);
            room.h -= h + gap;
        }
        phone_sheet(a);
        ImGui::End();
    }
    const SDL_FRect area = { room.x, room.y, SDL_max(1.0f, room.w), SDL_max(1.0f, room.h) };
    if (a->fitted && !endless(a) && (area.w != a->area.w || area.h != a->area.h)) a->fit_wanted = true;
    a->area = area;
    phone_message(a);
}

/* Build and draw one frame. Returns true when another one is needed soon.
 * `show`: false only works out where everything goes. */
static bool frame(App *a, bool show = true) {
    canvas_frame_began(a->view);
    if (a->doc) ie_doc_stroke_flush(a->doc);
    a->drawing = true;
    SDL_GetWindowSize(a->win, &a->drawn_w, &a->drawn_h);
    ImGuiIO &io = ImGui::GetIO();
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    inset(a);
    if (compact())
        phone_layout(a);
    else
        desk_layout(a);
    if (a->touch_ui) finger_scroll(a);

    const matws_host mat = material_host(a);
    const bool moving = matws_frame(a->material, &mat, a->area);
    style_ui_frame(a->doc, a->area);
    popups(a);
    if (const char *text = settings_ui_frame(a->win)) set_status(a, "%s", text);
    bool failed = false;
    if (const char *text = colour_ui_frame(a->win, a->doc, a->path, &failed)) {
        if (failed)
            show_error(a, text);
        else
            set_status(a, "%s", text);
    }
    ed_popups(a->ed);
#if defined(IE_MOBILE)
    phone_files_frame();
#endif
    const char *acted = NULL;
    const bool acting = action_ui_frame(a->doc, settle, a, &acted);
    if (acted) {
        set_status(a, "%s", acted);
        a->fit_wanted = true; /* the size may have changed */
    }
    print_ui_frame(a->doc);
    if (print_ui_waiting()) set_status(a, "Printing...");
    ai_ui_windows(a->doc,
                  a->dialog == DIALOG_NONE && !a->save_path && a->want_popup == POPUP_NONE && !ed_dragging(a->ed),
                  ed_pending(a->ed), settle, a);
    if (const char *text = ai_ui_status()) set_status(a, "%s", text);
    if (a->touch_ui) {
        keep_inside();
        hold_finger();
    }
    a->popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

    const float share = matws_canvas_share(a->material), gap = theme_gap();
    if (share != a->canvas_share) {
        a->canvas_share = share;
        a->fit_wanted = true;
    }
    a->area.w = SDL_max(1.0f, a->area.w * share - (share < 1.0f ? gap : 0));
    const float ruler = ed_ruler_size(a->ed);
    if (ruler > 0 && a->area.w > ruler * 4 && a->area.h > ruler * 4) {
        a->area.x += ruler;
        a->area.y += ruler;
        a->area.w -= ruler;
        a->area.h -= ruler;
    }
    /* The view follows the active layer: a normal layer shows the normal map. */
    const ie_layer_props *active = ie_doc_layer(a->doc, ie_doc_active(a->doc));
    if (active) ie_doc_set_view_channel(a->doc, ie_doc_layer_channel(a->doc, ie_doc_active(a->doc)));
    const float k = density(a);
    canvas_set_area(a->view, a->doc,
                    SDL_FRect{ SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k), SDL_roundf(a->area.w * k),
                               SDL_roundf(a->area.h * k) });
    EdHost *host = ed_host(a->ed);
    host->area = a->area;
    host->density = k;
    if (a->fit_wanted) {
        canvas_fit(a->view, a->doc);
        a->fit_wanted = false;
        a->fitted = true;
    }

    const bool over = in_canvas(a, a->mx, a->my) && !a->popup_open && !io.WantCaptureMouse &&
                      SDL_GetMouseFocus() == a->win;
    set_cursor(a, over);
    ed_update(a->ed, !a->popup_open && a->dialog == DIALOG_NONE && !a->save_path && !matws_waiting(a->material));
    ed_overlay(a->ed, a->mx, a->my, over);
    if ((over || ie_doc_in_stroke(a->doc)) && !a->panning &&
        (a->tool == TOOL_BRUSH || a->tool == TOOL_ERASER || a->tool == TOOL_MASK || ed_strokes(edit_tool(a->tool)))) {
        /* Outline of the brush, dark and light so it shows on any colour. */
        const float r = (float)(a->brush.size * 0.5 * (endless(a) ? 1.0 : canvas_zoom(a->view, a->doc))) / k;
        ImDrawList *dl = ImGui::GetBackgroundDrawList();
        dl->PushClipRect(ImVec2(a->area.x, a->area.y), ImVec2(a->area.x + a->area.w, a->area.y + a->area.h));
        if (r >= 2.0f) {
            dl->AddCircle(ImVec2(a->mx, a->my), r + 1.0f, IM_COL32(0, 0, 0, 160));
            dl->AddCircle(ImVec2(a->mx, a->my), r, IM_COL32(255, 255, 255, 200));
        }
        dl->PopClipRect();
    }
    if (share > 0.0f)
        theme_round_corners(ImGui::GetBackgroundDrawList(), ImVec2(a->area.x, a->area.y),
                            ImVec2(a->area.x + a->area.w, a->area.y + a->area.h));
    ImGui::Render();
    if (!show) {
        a->drawing = false;
        return true;
    }

    SDL_SetRenderScale(a->ren, 1.0f, 1.0f);
    fill(a->ren, theme_backdrop(), NULL);
    const SDL_FRect picture = { SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k), SDL_roundf(a->area.w * k),
                                SDL_roundf(a->area.h * k) };
    if (share > 0.0f) fill(a->ren, theme_canvas(), &picture);
    const bool pending = canvas_draw(a->view, a->doc);
    ai_ui_draw(a->view, a->doc,
               SDL_FRect{ SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k), SDL_roundf(a->area.w * k),
                          SDL_roundf(a->area.h * k) });
    ed_draw_selection(a->ed);
    SDL_SetRenderScale(a->ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), a->ren);
    if (SDL_RenderPresent(a->ren)) gfx_shown();
    update_title(a);
    a->drawing = false;
    return pending || moving || acting || print_ui_waiting() || font_list_busy();
}

/* While the border is dragged, Windows keeps the main loop waiting. Draw from
 * here, or the old picture would be stretched to the new size. */
static bool SDLCALL while_resizing(void *user, SDL_Event *e) {
    App *a = (App *)user;
    if (e->type != SDL_EVENT_WINDOW_EXPOSED || e->window.data1 != 1 || a->drawing || !a->running) return true;
    int w = 0, h = 0;
    SDL_GetWindowSize(a->win, &w, &h);
    if (w != a->drawn_w || h != a->drawn_h) frame(a);
    return true;
}

#if defined(IE_MOBILE)
static void keep_going(App *a) {
    bool &on = settings()->autosave, more = false;
    const bool was = on;
    on = true;
    for (int i = 0; i < a->tab_count; i++) {
        const Tab *t = &a->tabs[i];
        autosave_use(t->kept);
        autosave_tick(t->doc, tab_path(a, i), false, i == a->tab ? a->simplified : t->simplified);
        more = autosave_wanted() || more;
    }
    autosave_use(a->tabs[a->tab].kept);
    on = was;
    if (!more) {
        a->keeping = false;
        mobile_kept();
    }
}

/* The system may end the app without a word once it is in the background. So put
 * unsaved work away before that, whatever the autosave settings say. If that
 * takes longer than `ms`, the main loop waits for the rest: an iPhone ends apps
 * that do not let go. */
static void keep(App *a, Uint64 ms) {
    const Uint64 start = SDL_GetTicks();
    mobile_keeping();
    a->keeping = true;
    end_stroke(a);
    if (!ed_pending(a->ed)) matws_flush(a->material, a->doc);
    for (int i = 0; i < a->tab_count; i++) {
        autosave_use(a->tabs[i].kept);
        autosave_hurry();
    }
    autosave_use(a->tabs[a->tab].kept);
    do {
        SDL_Delay(1);
        keep_going(a);
    } while (a->keeping && SDL_GetTicks() - start < ms);
}

/* These have to be dealt with before the system's call returns. */
static bool SDLCALL app_moved(void *user, SDL_Event *e) {
    App *a = (App *)user;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND || e->type == SDL_EVENT_TERMINATING) {
        touch_reset(&a->fingers);
#  if defined(SDL_PLATFORM_IOS)
        const Uint64 ms = e->type == SDL_EVENT_TERMINATING ? 4500 : 3000;
#  else
        const Uint64 ms = SDL_MAX_UINT64; /* the main loop stops when this returns */
#  endif
        if (!a->drawing)
            keep(a, ms);
        else
            mobile_kept();
        a->asleep = true;
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND)
        a->asleep = false;
    return true;
}
#endif

static void apply_scale(App *a) {
    /* Window coordinates already include the pixel density on some systems. */
    const float s = SDL_GetWindowDisplayScale(a->win) / density(a);
    ImGuiStyle st;
    theme_apply(&st);
    st.FontSizeBase = 15.0f;
    if (a->touch_ui) theme_for_fingers(&st);
    a->fingers.slop = 8 * SDL_max(1.0f, s);
    if (s > 0.0f) {
        st.ScaleAllSizes(s);
        st.FontScaleDpi = s;
    }
    ImGui::GetStyle() = st;
}

/* From the first renderer, which needs no driver, to the graphics card. */
static bool switch_renderer(App *a) {
    a->drawing = true; /* nothing to draw with in between */
    SDL_Renderer *old = a->ren;
    ImGui_ImplSDLRenderer3_Shutdown();
    use_renderer(a, NULL);
    SDL_DestroyRenderer(old);
    SDL_Renderer *ren = gfx_open(a->win, NULL);
    if (!ren) return false;
    SDL_Log("Now with renderer %s", SDL_GetRendererName(ren));
    SDL_SetRenderVSync(ren, 1);
    use_renderer(a, ren);
    ImGui_ImplSDLRenderer3_Init(a->ren);
    a->drawing = false;
    return true;
}

static int fatal(const char *what) {
    char msg[512];
    SDL_snprintf(msg, sizeof msg, "%s\n\n%s", what, SDL_GetError());
    SDL_Log("%s", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, APP_NAME, msg, NULL);
    SDL_Quit();
    return 1;
}

static int by_time(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* ---- --shader-time: whole frames with each example shader on show ---- */

static void shader_time(App *a, const char *to) {
    char report[8192];
    size_t n = 0;
    SDL_MaximizeWindow(a->win);
    SDL_SyncWindow(a->win);
    SDL_SetRenderVSync(a->ren, 0);
    for (int i = 0; i < ie_example_count() && n < sizeof report - 200; i++) {
        const ie_example *e = ie_example_at(i);
        if (!e->group) continue; /* the materials all use the standard shader */
        ie_doc *d = matws_example(a->material, i);
        if (!d) continue;
        replace_doc(a, d, NULL);
        int state = 0;
        for (const Uint64 end = SDL_GetTicks() + 30000; !state && SDL_GetTicks() < end;) {
            SDL_PumpEvents();
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            frame(a);
            state = matws_preview_state(a->material);
            SDL_Delay(1);
        }
        double ms[120], sum = 0;
        int w = 0, h = 0, over = 0, k = 0;
        /* Some frames first, so the graphics card is at its working speed. Two
         * seconds of measuring at most, for a slow shader. */
        for (int f = 0; state == 1 && f < 30; f++) {
            matws_preview_redraw(a->material, &w, &h);
            frame(a);
        }
        const Uint64 until = SDL_GetTicks() + 2000;
        while (state == 1 && k < 120 && (k < 10 || SDL_GetTicks() < until)) {
            SDL_PumpEvents();
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            matws_preview_redraw(a->material, &w, &h);
            const Uint64 t = SDL_GetTicksNS();
            frame(a);
            ms[k] = (double)(SDL_GetTicksNS() - t) / 1e6;
            sum += ms[k];
            over += ms[k++] > 1000.0 / 60;
        }
        if (k) {
            SDL_qsort(ms, (size_t)k, sizeof *ms, by_time);
            n += (size_t)SDL_snprintf(report + n, sizeof report - n,
                                      "%s\t%d x %d\taverage %.1f ms\t95%% %.1f ms\tover 16.7 ms: %d of %d\n", e->name,
                                      w, h, sum / k, ms[k * 95 / 100], over, k);
        } else
            n += (size_t)SDL_snprintf(report + n, sizeof report - n, "%s\t%s\n", e->name,
                                      state < 0 ? "FAILED to draw" : "not ready after 30 s");
        SDL_SaveFile(to, report, n); /* as far as it got */
    }
}

/* ---- --paint-time: whole frames while painting, in the real window ---- */

enum { TIMED_FRAMES = 240 };

static ie_doc *paint_time_picture(ie_format fmt) {
    const int w = 6000, h = 4000;
    ie_doc *d = ie_doc_new(w, h);
    uint8_t *px = (uint8_t *)SDL_malloc((size_t)w * (size_t)h * 4);
    bool ok = d && px && ie_doc_load_format(d, fmt);
    for (size_t i = 0; ok && i < (size_t)w * (size_t)h; i++) {
        const int x = (int)(i % (size_t)w), y = (int)(i / (size_t)w);
        px[i * 4] = (uint8_t)(x / 24);
        px[i * 4 + 1] = (uint8_t)(y / 16 + (x & 15));
        px[i * 4 + 2] = (uint8_t)(200 - y / 32);
        px[i * 4 + 3] = 255;
    }
    if (ok) ie_doc_set_srgb_blending(d, fmt != IE_FMT_RGBA32F);
    for (int l = 0; ok && l < 5; l++) {
        ok = ie_doc_add_image_layer(d, "Layer", 0, 0, w, h, px);
        if (!ok || !l) continue;
        ie_layer_props p = *ie_doc_layer(d, l);
        p.opacity = 0.5f;
        p.blend = l & 1 ? IE_BLEND_NORMAL : IE_BLEND_MULTIPLY;
        ok = ie_doc_set_props(d, l, &p, "Opacity");
    }
    SDL_free(px);
    if (ok) return d;
    ie_doc_free(d);
    return NULL;
}

/* Frames until nothing is left to compute. */
static void settle(App *a) {
    for (int i = 0; i < 2000; i++) {
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        if (!frame(a) && i > 4) break;
    }
}

static void paint_time(App *a, const char *to) {
    static const struct {
        ie_format fmt;
        const char *name;
    } DEPTH[] = { { IE_FMT_RGBA8, "8-bit" }, { IE_FMT_RGBA16, "16-bit" }, { IE_FMT_RGBA32F, "32-bit" } };
    static const float SIZE[] = { 30, 200, 1000 };
    char report[4096];
    size_t n = 0;
    SDL_MaximizeWindow(a->win);
    SDL_SyncWindow(a->win);
    SDL_SetRenderVSync(a->ren, 0); /* what a frame takes, not how long the screen makes it wait */
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(a->win, &pw, &ph);
    n += (size_t)SDL_snprintf(report + n, sizeof report - n, "window %d x %d, renderer %s, 6000 x 4000, 5 layers\n", pw,
                              ph, SDL_GetRendererName(a->ren));
    for (int k = 0; k < 3 && n < sizeof report; k++) {
        ie_doc *d = paint_time_picture(DEPTH[k].fmt);
        if (!d) {
            n += (size_t)SDL_snprintf(report + n, sizeof report - n, "%s\tFAILED: out of memory\n", DEPTH[k].name);
            continue;
        }
        replace_doc(a, d, NULL);
        for (int whole = 0; whole < 2; whole++) {
            settle(a);
            if (!whole)
                canvas_actual_size(a->view, a->doc);
            else
                canvas_fit(a->view, a->doc);
            settle(a);
            for (int s = 0; s < 3 && n < sizeof report; s++) {
                ie_brush b = a->brush;
                b.size = SIZE[s];
                b.hardness = 0.5f;
                b.opacity = 0.8f;
                b.pressure_size = false;
                b.rgb[0] = 200;
                double ms[TIMED_FRAMES], sum = 0;
                int over = 0, unfinished = 0;
                if (!ie_doc_stroke_begin(a->doc, &b, 2100, 2000, 1.0f)) continue;
                for (int i = 0; i < TIMED_FRAMES; i++) {
                    SDL_PumpEvents();
                    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                    const Uint64 t = SDL_GetTicksNS();
                    for (int j = 1; j <= 8; j++) { /* a mouse that reports 8 times a frame, 12 pixels in all */
                        const double at = i + j / 8.0;
                        ie_doc_stroke_add(a->doc, 2100 + at * 7.5, 2000 + 250 * SDL_sin(at * 0.05), 1.0f);
                    }
                    if (frame(a)) unfinished++;
                    ms[i] = (double)(SDL_GetTicksNS() - t) / 1e6;
                    sum += ms[i];
                    if (ms[i] > 1000.0 / 60) over++;
                }
                ie_doc_stroke_end(a->doc);
                ie_doc_undo(a->doc);
                SDL_qsort(ms, TIMED_FRAMES, sizeof ms[0], by_time);
                n += (size_t)SDL_snprintf(
                    report + n, sizeof report - n,
                    "%s\t%s\t%4.0f px\taverage %.1f ms\t95%% %.1f ms\tworst %.1f ms\tover 16.7 ms: %d\tunfinished: %d\n",
                    DEPTH[k].name, whole ? "whole picture" : "at 100%", (double)SIZE[s], sum / TIMED_FRAMES,
                    ms[TIMED_FRAMES * 95 / 100], ms[TIMED_FRAMES - 1], over, unfinished);
            }
        }
        ie_doc_mark_saved(a->doc);
    }
    if (!SDL_SaveFile(to, report, SDL_strlen(report))) SDL_Log("%s", SDL_GetError());
}

int main(int argc, char **argv) {
    /* Models run in a second process of this program, see src/infer/host.c. */
    if (argc > 1 && !SDL_strcmp(argv[1], "--ai-host")) return ie_host_main();
    startup_step("program loaded");
    const char *time_to = NULL, *paint_to = NULL, *shader_to = NULL;
    const char *driver = NULL;
    static App app;
    int phone_w = 0, phone_h = 0; /* a window that looks like a phone, for trying that layout */
    bool aside = false;           /* --other-monitor: for timing runs that should not be in the way */
    for (int i = 1; i < argc; i++) {
        if (!SDL_strcmp(argv[i], "--renderer") && i + 1 < argc)
            driver = argv[++i];
        else if (!SDL_strcmp(argv[i], "--startup-time") && i + 1 < argc)
            time_to = argv[++i];
        else if (!SDL_strcmp(argv[i], "--paint-time") && i + 1 < argc)
            paint_to = argv[++i];
        else if (!SDL_strcmp(argv[i], "--shader-time") && i + 1 < argc)
            shader_to = argv[++i];
        else if (!SDL_strcmp(argv[i], "--other-monitor"))
            aside = true;
        else if (!SDL_strcmp(argv[i], "--phone") && i + 2 < argc) {
            phone_w = SDL_atoi(argv[i + 1]);
            phone_h = SDL_atoi(argv[i + 2]);
            i += 2;
        } else if (app_is_absolute(argv[i]))
            open_later(&app, argv[i], false);
        else { /* so that the same file has the same name later */
            char *here = SDL_GetCurrentDirectory(), *full = NULL;
            const bool ok = here && SDL_asprintf(&full, "%s%s", here, argv[i]) >= 0 && full;
            open_later(&app, ok ? full : argv[i], false);
            SDL_free(full);
            SDL_free(here);
        }
    }
    SDL_SetAppMetadata(APP_NAME, IE_VERSION, APP_ID);
#if defined(IE_MOBILE)
    touch_hints();
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");
#endif
    bool waiting = !driver && gfx_is_automatic() && gpu_warm_start(); /* for the graphics driver */
    if (!SDL_Init(SDL_INIT_VIDEO)) return fatal("Could not start the graphics system.");
    startup_step("SDL");
    char folder[1024];
    ai_settings_folder(folder, sizeof folder);
    settings_open(folder);
    clipboard_share(settings()->clipboard_share);

    App *a = &app;
    a->ev_dialog = SDL_RegisterEvents(1);
    action_ui_open(a->win, folder);
#if defined(IE_MOBILE)
    a->touch_ui = true;
    mobile_init();
#endif
    /* The panels grow with the display scale, so the window must too. */
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    SDL_Rect room;
    if (!SDL_GetDisplayUsableBounds(display, &room)) room = SDL_Rect{ 0, 0, 1280, 800 };
    float scale = SDL_max(1.0f, SDL_GetDisplayContentScale(display));
    a->win = SDL_CreateWindow(APP_NAME, SDL_min((int)(1280 * scale), room.w), SDL_min((int)(800 * scale), room.h),
                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!a->win) return fatal("Could not open a window.");
    if (density(a) > 1.0f) { /* sizes are in points here, already scaled */
        scale = SDL_max(1.0f, scale / density(a));
        SDL_SetWindowSize(a->win, SDL_min((int)(1280 * scale), room.w), SDL_min((int)(800 * scale), room.h));
    }
    SDL_SetWindowMinimumSize(a->win, SDL_min((int)(720 * scale), room.w), SDL_min((int)(480 * scale), room.h));
    if (phone_w > 0 && phone_h > 0) {
        a->touch_ui = true;
        SDL_SetWindowMinimumSize(a->win, 1, 1);
        SDL_SetWindowSize(a->win, phone_w, phone_h);
        SDL_SyncWindow(a->win);
    } else
        titlebar_init(a->win);
    const touch_host fingers = { a, finger_mouse, finger_view, finger_cancel, finger_tap, finger_on_canvas };
    touch_init(&a->fingers, &fingers, SDL_GetWindowID(a->win));
#if defined(IE_MOBILE)
    phone_files_init(a->win);
#endif
    startup_step("window");
    /* While the driver loads, draw without the graphics card. */
    a->ren = waiting ? SDL_CreateRenderer(a->win, "software") : NULL;
    if (!a->ren) {
        a->ren = gfx_open(a->win, driver);
        waiting = false;
        gpu_warm_end();
    }
    if (!a->ren) return fatal("Could not draw in the window.");
    if (!waiting) SDL_SetRenderVSync(a->ren, 1);
    SDL_Log("%s %s, renderer %s", APP_NAME, IE_VERSION, SDL_GetRendererName(a->ren));
    startup_step("renderer");

    a->view = canvas_new(a->ren);
    a->material = matws_new(a->win, a->ren);
    a->doc = make_doc(1920, 1080, false, false);
    if (!a->view || !a->doc || !a->material) return fatal("Out of memory.");
    matws_document_changed(a->material, a->doc);
    a->tabs[0].id = a->tab_ids = 1;
    a->tabs[0].doc = a->doc;
    a->tabs[0].fresh = true;
    a->tabs[0].number = 1;
    a->tab_count = 1;
    a->canvas_share = 1;
    colour_panel_init(&a->colours);
    a->colour[0] = 0.10f;
    a->colour[1] = 0.35f;
    a->colour[2] = 0.85f;
    a->brush.size = 24;
    a->brush.hardness = 0.8f;
    a->brush.opacity = 1;
    a->brush.pressure_size = true;
    brushes_open(folder);
    brush_ui_init(&a->brush, &a->smoothing);
    a->pen_pressure = 1.0f;
    a->fill_tolerance = 16;
    a->new_w = 1920;
    a->new_h = 1080;
    a->new_dpi = 300;
    a->new_paper = -1;
    a->rename = -1;
    a->running = a->fit_wanted = true;
    EdHost host;
    SDL_zero(host);
    host.ren = a->ren;
    host.view = a->view;
    host.doc = a->doc;
    host.density = density(a);
    host.colour = a->colour;
    host.brush = &a->brush;
    host.status = a->status;
    host.status_cap = sizeof a->status;
    host.fit_wanted = &a->fit_wanted;
    host.tool = ED_NONE;
    host.touch = a->touch_ui; /* set before this and not changed */
    a->ed = ed_new(&host);
    if (!a->ed) return fatal("Out of memory.");
    ai_ui_init(a->ren);
    startup_step("editor");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = NULL;
    ImGui::GetIO().Fonts->AddFontDefaultVector();
    apply_scale(a);
    ImGui_ImplSDL3_InitForSDLRenderer(a->win, a->ren);
    ImGui_ImplSDLRenderer3_Init(a->ren);
    /* Panels follow the menu bar, and the zoom shown follows the panels, each one
     * frame later. Get that over with before anyone looks. */
    for (int i = 0; i < 2; i++) {
        a->fit_wanted = true;
        frame(a, false);
    }
    update_title(a);
    startup_step("interface");
    if (aside) {
        /* A monitor other than the main one, and without taking the keyboard. */
        int n = 0;
        SDL_DisplayID *ids = SDL_GetDisplays(&n);
        for (int i = 0; ids && i < n; i++) {
            if (ids[i] == SDL_GetPrimaryDisplay()) continue;
            SDL_SetWindowPosition(a->win, SDL_WINDOWPOS_CENTERED_DISPLAY(ids[i]),
                                  SDL_WINDOWPOS_CENTERED_DISPLAY(ids[i]));
            SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
            break;
        }
        SDL_free(ids);
    }
    SDL_ShowWindow(a->win);
    startup_step("show window");
    SDL_AddEventWatch(while_resizing, a);
    const bool file = a->opening_count > 0;
    if (file) {
        /* Something to look at while a large file loads. */
        say_opening(a);
        frame(a);
        startup_step("empty window");
        a->fit_wanted = true;
        open_next(a);
        startup_step("open the file");
    }
#if defined(IE_MOBILE)
    SDL_AddEventWatch(app_moved, a);
#endif
    if (gfx_note())
        set_status(a, "%s Now using %s. See View > Graphics.", gfx_note(), gfx_name(SDL_GetRendererName(a->ren)));

    if (!time_to && !paint_to && !shader_to) autosave_start(folder);
    a->tabs[0].kept = autosave_new();
    if (!a->tabs[0].kept) return fatal("Out of memory.");
    autosave_use(a->tabs[0].kept);
    autosave_file_is(a->path);
    bool offer = !paint_to && !shader_to && autosave_found_count() > 0;
#if defined(IE_MOBILE)
    if (offer && !file) {
        open_copies(a);
        offer = false;
    } /* no question: nobody chose to end the app */
#endif

    int frames = 5; /* frames to draw before sleeping */
    while (a->running) {
        SDL_Event e;
        bool got = frames > 0 ? SDL_PollEvent(&e)
                              : SDL_WaitEventTimeout(&e, ed_counting(a->ed)   ? 16
                                                         : ed_animated(a->ed) ? 120
                                                                              : 500);
        for (; a->running && got; got = a->running && SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) apply_scale(a);
            handle_event(a, &e);
            frames = 3;
        }
        if (!a->running) break;
#if defined(IE_MOBILE)
        if (a->keeping) keep_going(a);
#endif
        if (a->asleep) {
            SDL_Delay(50);
            continue;
        } /* iPhones end apps that draw in the background */
        touch_tick(&a->fingers, SDL_GetTicksNS());
        if (touch_waiting(&a->fingers)) frames = SDL_max(frames, 2);
        if (a->told[0]) frames = SDL_max(frames, 2); /* until the message has gone */
        if (frame(a))
            frames = 3;
        else
            frames--;
        if (!(startup_total() > 0)) {
            startup_step("first picture");
            startup_done();
        }
        if (waiting && gpu_warm_ready() && !ed_has_texture(a->ed) && !ie_doc_in_stroke(a->doc)) {
            waiting = false;
            startup_step("graphics driver, in the background");
            const bool ok = switch_renderer(a);
            gpu_warm_end();
            if (!ok) return fatal("Could not draw in the window.");
            frame(a);
            frames = 3;
            startup_step("switch to the graphics card");
        }
        if (paint_to && !waiting) {
            paint_time(a, paint_to);
            break;
        }
        if (shader_to && !waiting) {
            shader_time(a, shader_to);
            break;
        }
        if (time_to && !waiting) { /* write how long it took, then end */
            const char *text = startup_report();
            if (!SDL_SaveFile(time_to, text, SDL_strlen(text))) SDL_Log("%s", SDL_GetError());
            break;
        }
        if (a->save_path) {
            write_now(a);
            frames = 3;
        }
        if (a->go_tab || a->close_tab) {
            tab_clicks(a);
            frames = 3;
        }
        if (a->example) {
            const int i = a->example - 1;
            a->example = 0;
            open_example(a, i);
            frames = 3;
        }
        for (int i = 0; !time_to && i < a->tab_count; i++) {
            const Tab *t = &a->tabs[i];
            const bool shows = i == a->tab, simplified = shows ? a->simplified : t->simplified;
            autosave_use(t->kept);
            if (!autosave_due() || ie_doc_in_stroke(t->doc)) continue;
            if (shows && !autosave_busy() && !ed_pending(a->ed)) matws_flush(a->material, a->doc);
            /* While the user is asked whether to save, the file is not touched. */
            const char *path = tab_path(a, i),
                       *text = autosave_tick(
                           t->doc, path, file_keeps_all(t->doc, path, simplified) && a->next == NEXT_NONE, simplified);
            if (text) {
                set_status(a, "%s", text);
                frames = SDL_max(frames, 1);
            }
        }
        autosave_use(a->tabs[a->tab].kept);
        if (can_open_next(a)) { /* one, then a frame that shows it and names the next */
            open_next(a);
            if (a->opening_at < a->opening_count) say_opening(a);
            frames = 3;
        }
        if (offer && a->want_popup == POPUP_NONE && !a->popup_open) {
            offer = false;
            a->want_popup = POPUP_RECOVER;
            frames = 3;
        }
        if (print_ui_ready()) {
            char said[400];
            if (print_ui_run(a->win, a->doc, said, sizeof said))
                set_status(a, "%s", said);
            else {
                a->status[0] = 0;
                show_error(a, said);
            }
            frames = 3;
        }
        if (ai_ui_doc_wanted() && a->dialog == DIALOG_NONE && !a->popup_open && a->want_popup == POPUP_NONE) {
            ie_doc *d = ai_ui_take_doc();
            if (d && add_doc(a, d, NULL)) set_status(a, "Opened the result. It is not saved yet.");
            frames = 3;
        }
        /* Dear ImGui may hold typed keys back for the next frame. */
        if (ImGui::GetCurrentContext()->InputEventsQueue.Size > 0) frames = SDL_max(frames, 2);
        if (a->quit_wanted && a->dialog == DIALOG_NONE && !a->popup_open && a->want_popup == POPUP_NONE) {
            a->quit_wanted = false;
            request(a, NEXT_QUIT);
            frames = 3;
        }
    }

    SDL_RemoveEventWatch(while_resizing, a);
    SDL_HideWindow(a->win); /* a copy that is being made may take a moment to end */
    autosave_end();
    matws_free(a->material);
    action_ui_close();
    ai_ui_shutdown();
    print_ui_shutdown();
    brush_ui_shutdown();
    brushes_close();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    ed_free(a->ed);
    colour_ui_quit();
    canvas_free(a->view);
    for (int i = 0; i < a->tab_count; i++) {
        ie_doc_free(a->tabs[i].doc);
        SDL_free(a->tabs[i].path);
        ai_ui_doc_free(a->tabs[i].ai);
    }
    for (int i = a->opening_at; i < a->opening_count; i++) SDL_free(a->opening[i].path);
    SDL_free(a->opening);
    SDL_free(a->path);
    SDL_free(a->overwrite_path);
    SDL_DestroyRenderer(a->ren);
    SDL_DestroyWindow(a->win);
    SDL_Quit();
    return 0;
}
