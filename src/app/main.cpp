/* SPDX-License-Identifier: MIT */
/* The application window: menus, tools, panels and input. C-style C++, only
 * because Dear ImGui is C++. All image logic lives in the C core. */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "imgui.h"
#include "imgui_internal.h"     /* InputEventsQueue */
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include "ai_ui.h"
#include "canvas.h"
#include "colour_panel.h"
#include "edit_tools.h"
#include "files.h"
#include "font_list.h"
#include "gfx.h"
#include "gpu_warm.h"
#include "material_ws.h"
#include "startup.h"
#include "theme.h"
#include "titlebar.h"
#include "print_ui.h"
#include "touch.h"
#if defined(IE_MOBILE)
#include "mobile.h"
#include "phone_files.h"
#endif
#include "ie/ie_doc.h"
#include "ie/ie_io.h"
#include "ie/ie_print.h"
#include "ie/ie_run.h"

#ifndef IE_VERSION
#define IE_VERSION "dev"
#endif
#define APP_NAME "White Room"
#define APP_ID "io.github.isnotnullable.whiteroom"

enum Tool { TOOL_BRUSH, TOOL_ERASER, TOOL_FILL, TOOL_PICKER, TOOL_PAN,
            TOOL_EDIT, /* the first tool of edit_tools.h; the others follow in its order */
            TOOL_MASK = TOOL_EDIT + ED_TOOL_COUNT, TOOL_COUNT };
static const struct { const char *name, *key, *help; } TOOLS[TOOL_COUNT] = {
    { "Brush",  "B", "Paint on the active layer" },
    { "Eraser", "E", "Make the active layer transparent" },
    { "Fill",   "G", "Fill an area of similar colour on the active layer" },
    { "Picker", "I", "Take a colour from the image. Also Alt+click with any tool" },
    { "Pan",    "H", "Move the view. Also Space+drag or middle-mouse drag" },
    { "Rectangle", "R", "Select a rectangle" },
    { "Ellipse",   "O", "Select an ellipse" },
    { "Lasso",     "L", "Select an area by drawing around it" },
    { "Wand",      "W", "Select an area of similar colour" },
    { "Move",      "V", "Move the layer or the selected pixels" },
    { "Transform", "T", "Scale, turn and move the layer or the selected pixels" },
    { "Crop",      "C", "Cut the image down to a rectangle" },
    { "Gradient",  "D", "Drag out a blend between two colours" },
    { "Clone",     "S", "Paint with pixels from another place. Alt+click sets the place" },
    { "Text",      "X", "Write text, or click a text to change it" },
    { "AI mask", "K", "Mark the area that the AI tools should replace" },
};
static const char *const BLENDS[IE_BLEND_COUNT] = { "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten" };

/* What to do once unsaved changes have been dealt with. */
enum Next { NEXT_NONE, NEXT_NEW, NEXT_OPEN, NEXT_OPEN_PATH, NEXT_INFINITE, NEXT_AI_RESULT, NEXT_QUIT };
enum Dialog { DIALOG_NONE, DIALOG_OPEN, DIALOG_SAVE, DIALOG_IMPORT };
enum Popup { POPUP_NONE, POPUP_NEW, POPUP_UNSAVED, POPUP_ERROR, POPUP_PATH, POPUP_OVERWRITE, POPUP_ABOUT };

struct App {
    SDL_Window   *win;
    SDL_Renderer *ren;
    canvas       *view;
    matws        *material;        /* the 3D and shader workspace */
    ie_doc       *doc;
    Editor       *ed;
    char         *path;            /* file the document belongs to, or NULL */
    bool          simplified;      /* that file holds more than the document does */
    Uint32        ev_dialog;       /* event type for file dialog results */

    Tool     tool;
    ie_brush brush;
    float    colour[3];            /* sRGB 0..1 */
    ColourPanel colours;
    bool     sampling;             /* the picker goes back to sample_back after one pick */
    Tool     sample_back;
    int      fill_tolerance;

    SDL_FRect area;                /* canvas, in window coordinates */
    float    mx, my;               /* mouse, in window coordinates */
    float    pen_pressure;
    float    canvas_share;         /* the rest of the area is the material workspace */
    bool     masking;              /* painting the mask, from (mask_x, mask_y) */
    double   mask_x, mask_y;
    bool     panning, space, picking, fit_wanted, popup_open;
    int      cursor;

    Next     next;
    char    *next_path;
    Dialog   dialog;               /* a system file dialog is showing */
    Popup    want_popup;
    char     message[512];
    char     path_input[1024];
    char    *overwrite_path;
    char    *save_path;            /* write this file after the next frame */
    char     status[256];
    int      new_w, new_h, new_bg, new_kind, new_dpi;
    int      new_paper;            /* see ie_paper_at; -1 = a size in pixels */
    bool     new_landscape;
    int      rename;               /* layer being renamed, or -1 */
    bool     rename_focus;
    char     rename_text[IE_LAYER_NAME_MAX];
    bool     running, quit_wanted;
    bool     drawing;              /* inside frame() */
    bool     asleep;               /* in the background */
    int      drawn_w, drawn_h;     /* window size of the last frame */

    touch    fingers;
    bool     pen_seen;
    bool     menus_open, menu_used;
    bool     fitted;               /* the whole picture shows, and should go on showing */
    bool     touch_ui;             /* sizes for fingers */
    int      sheet;                /* the phone layout's open panel, see phone_layout */
    ImRect   sheet_hold;           /* dragging here never scrolls */
    char     told[256];            /* the status that shows over the picture, */
    Uint64   told_at;              /* and since when, in ms */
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

static void set_path(char **dst, const char *src) {
    char *copy = src ? SDL_strdup(src) : NULL;      /* src may be *dst */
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

static bool doc_is_flat(const App *a) { return ie_doc_is_flat(a->doc); }
static bool endless(const App *a) { return ie_doc_mode(a->doc) == IE_CANVAS_INFINITE; }
/* The extension that keeps everything there is. */
static const char *full_ext(const App *a) { return endless(a) ? ".iem" : doc_is_flat(a) ? ".png" : ".ora"; }

static void update_title(App *a) {
    static char last[1200];
    char t[1200];
    SDL_snprintf(t, sizeof t, "%s%s - %s %s", ie_doc_modified(a->doc) ? "*" : "",
                 a->path ? app_basename(a->path) : "Untitled", APP_NAME, IE_VERSION);
    if (SDL_strcmp(t, last) != 0) { SDL_SetWindowTitle(a->win, t); SDL_strlcpy(last, t, sizeof last); }
}

static EditTool edit_tool(Tool t) { return t >= TOOL_EDIT && t != TOOL_MASK ? (EditTool)(t - TOOL_EDIT) : ED_NONE; }

/* Why a tool cannot be used on this document, or NULL. */
static const char *tool_problem(const App *a, Tool t) {
    if (!endless(a)) return NULL;
    return t == TOOL_MASK ? ED_NEEDS_SIZE : edit_tool(t) == ED_CROP ? ED_NO_EDGES : NULL;
}

static void pick_tool(App *a, Tool t) {
    if (ie_doc_in_stroke(a->doc)) return;
    if (const char *why = tool_problem(a, t)) { set_status(a, "%s", why); return; }
    a->tool = t;
    a->sampling = false;
    ed_set_tool(a->ed, edit_tool(t));
}

/* ---- documents and files ---- */

static void use_doc(App *a, ie_doc *d, const char *path) {
    ed_reset(a->ed, d);
    ie_doc_free(a->doc);
    a->doc = d;
    set_path(&a->path, path);
    a->simplified = false;
    a->rename = -1;
    a->picking = a->panning = a->masking = false;
    ai_ui_doc_replaced();
    canvas_reset(a->view);
    matws_document_changed(a->material, d);
    if (tool_problem(a, a->tool)) pick_tool(a, TOOL_BRUSH);
    a->fit_wanted = !endless(a);           /* infinite documents open where they were left */
}

static ie_doc *make_endless(bool transparent) {
    const uint8_t white[4] = { 255, 255, 255, 255 }, clear[4] = { 0, 0, 0, 0 };
    ie_doc *d = ie_doc_new_infinite(transparent ? clear : white);
    if (d && !ie_doc_load_solid_layer(d, "Layer 1", clear)) { ie_doc_free(d); d = NULL; }
    return d;
}

static ie_doc *make_doc(int w, int h, bool transparent, bool wrap) {
    const uint8_t white[4] = { 255, 255, 255, 255 }, clear[4] = { 0, 0, 0, 0 };
    ie_doc *d = ie_doc_new(w, h);
    if (d && !(ie_doc_set_wrap(d, wrap) && ie_doc_load_solid_layer(d, "Background", transparent ? clear : white))) { ie_doc_free(d); d = NULL; }
    return d;
}

static void open_path(App *a, const char *path) {
    char err[400] = "";
    bool simplified = false;
    ie_doc *d = app_load(path, &simplified, err, sizeof err);
    if (!d) { show_error(a, err); return; }
#if defined(IE_MOBILE)
    char home[1400];                       /* a file that was brought in gets a place of its own */
    phone_files_home(path, home, sizeof home);
    path = home;
#endif
    use_doc(a, d, path);
    a->simplified = simplified;
    if (err[0]) set_status(a, "Opened %s. %s", app_basename(path), err);         /* a remark, not an error */
    else if (simplified) set_status(a, "Opened %s, simplified: some of its features are not supported.", app_basename(path));
    else set_status(a, "Opened %s", app_basename(path));
}

static const SDL_DialogFileFilter OPEN_FILTERS[] = {
    { "Images and projects", "ora;iem;psd;psb;png;jpg;jpeg;webp;tif;tiff;svg;svgz;gif;bmp;tga;"
                             "dng;cr2;cr3;nef;nrw;arw;sr2;raf;orf;rw2;pef;srw;3fr;iiq;x3f;mrw;erf;kdc;rwl" },
    { "Raw photos", "dng;cr2;cr3;nef;nrw;arw;sr2;raf;orf;rw2;pef;srw;3fr;iiq;x3f;mrw;erf;kdc;rwl" }, { "All files", "*" } };
/* The list repeats its first entry at the end. Documents with layers use
 * entries 0-8 (project first), flat ones 1-9 (PNG first), so that the type
 * shown in the dialog matches the suggested name. */
static const SDL_DialogFileFilter SAVE_FILTERS[] = {
    { "OpenRaster project, keeps layers (*.ora)", "ora" }, { "PNG image (*.png)", "png" },
    { "JPEG image (*.jpg)", "jpg;jpeg" }, { "PSD document, keeps layers (*.psd)", "psd" }, { "TIFF image (*.tif)", "tif;tiff" },
    { "WebP image, lossless (*.webp)", "webp" }, { "GIF image, 256 colours (*.gif)", "gif" }, { "BMP image (*.bmp)", "bmp" }, { "TGA image (*.tga)", "tga" },
    { "OpenRaster project, keeps layers (*.ora)", "ora" } };
static const char *const SAVE_EXT[] = { ".ora", ".png", ".jpg", ".psd", ".tif", ".webp", ".gif", ".bmp", ".tga", ".ora" };
enum { SAVE_TYPES = 9 };
/* Infinite canvases: the project, or a picture of the current view. */
static const SDL_DialogFileFilter SAVE_FILTERS_ENDLESS[] = {
    { "Infinite canvas project (*.iem)", "iem" }, { "PNG image of the view (*.png)", "png" },
    { "JPEG image of the view (*.jpg)", "jpg;jpeg" }, { "PSD image of the view (*.psd)", "psd" }, { "TIFF image of the view (*.tif)", "tif;tiff" },
    { "WebP image of the view (*.webp)", "webp" }, { "GIF image of the view (*.gif)", "gif" }, { "BMP image of the view (*.bmp)", "bmp" }, { "TGA image of the view (*.tga)", "tga" } };
static const char *const SAVE_EXT_ENDLESS[] = { ".iem", ".png", ".jpg", ".psd", ".tif", ".webp", ".gif", ".bmp", ".tga" };

/* Dialog results may arrive on another thread, so they travel as events:
 * code = filter index, data1 = path (NULL when cancelled), data2 = failed. */
static void SDLCALL dialog_done(void *user, const char *const *files, int filter) {
    SDL_Event e;
    SDL_zero(e);
    e.type = ((App *)user)->ev_dialog;
    e.user.code = filter;
    e.user.data1 = files && files[0] ? SDL_strdup(files[0]) : NULL;
    e.user.data2 = files ? NULL : user;
    SDL_PushEvent(&e);
}

/* The current path, with an extension that keeps everything there is. */
static void suggest_name(const App *a, char *out, size_t cap) {
    SDL_strlcpy(out, a->path ? a->path : "Untitled", cap - 10);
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
    if (kind != DIALOG_SAVE) { phone_files_open(a->ev_dialog); return; }
    char name[1024];
    suggest_name(a, name, sizeof name);
    if (endless(a)) phone_files_save(a->ev_dialog, name, SAVE_FILTERS_ENDLESS, SAVE_EXT_ENDLESS, SAVE_TYPES);
    else phone_files_save(a->ev_dialog, name, SAVE_FILTERS + (doc_is_flat(a) ? 1 : 0), SAVE_EXT + (doc_is_flat(a) ? 1 : 0), SAVE_TYPES);
    return;
#endif
    if (kind != DIALOG_SAVE) {
        SDL_ShowOpenFileDialog(dialog_done, a, a->win, OPEN_FILTERS, SDL_arraysize(OPEN_FILTERS), a->path, false);
        return;
    }
    char start[1024];
    suggest_name(a, start, sizeof start);
    SDL_ShowSaveFileDialog(dialog_done, a, a->win, endless(a) ? SAVE_FILTERS_ENDLESS : SAVE_FILTERS + (doc_is_flat(a) ? 1 : 0), SAVE_TYPES, start);
}

static void do_next(App *a);
static void make_infinite(App *a);
static void write_file(App *a, const char *path);
static void write_now(App *a);

/* Saving a large image takes seconds, so show a frame that says so first;
 * the main loop then calls write_now. */
static void save_to(App *a, const char *path) {
    ed_settle(a->ed);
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
    char err[400] = "";
    const ie_file_kind kind = ie_io_kind_from_path(path);
    ie_doc_commit_preview(a->doc, NULL);
    matws_flush(a->material, a->doc);
    bool complete = false;
    ie_doc *shot = NULL;                   /* flat formats get what the view shows */
    if (endless(a) && kind != IE_FILE_IEM && kind != IE_FILE_ORA) {
        shot = ie_doc_view_snapshot(a->doc);
        if (!shot) { a->next = NEXT_NONE; a->status[0] = 0; show_error(a, "Out of memory."); return; }
    }
    const bool saved = app_save(shot ? shot : a->doc, path, kind, &complete, err, sizeof err);
    if (shot) { ie_doc_free(shot); complete = false; }
    if (!saved) { a->next = NEXT_NONE; a->status[0] = 0; show_error(a, err); return; }
#if defined(IE_MOBILE)
    if (phone_files_is_export(path)) {     /* where it ends up is not known here, so this is only a copy */
        if (phone_files_export(path)) set_status(a, "Exporting %s", app_basename(path));
        else { a->status[0] = 0; show_error(a, "This device could not take the file."); }
        if (a->next != NEXT_NONE) a->want_popup = POPUP_UNSAVED;
        return;
    }
#endif
    if (complete) {
        ie_doc_mark_saved(a->doc);
        a->simplified = false;
        set_path(&a->path, path);
        set_status(a, "Saved %s", app_basename(path));
        do_next(a);
    } else {
        /* The layers or the transparency exist only in memory still, so this
         * does not count as saving the document. */
        set_status(a, endless(a) ? "Exported the view to %s. Save as %s to keep everything." :
                      kind == IE_FILE_PSD ? "Exported a copy to %s, without what a PSD cannot hold. Save as %s to keep everything." : "Exported a flat copy to %s. Save as %s to keep everything.",
                   app_basename(path), kind == IE_FILE_PSD && !endless(a) ? ".ora" : full_ext(a));
        if (a->next != NEXT_NONE) a->want_popup = POPUP_UNSAVED;
    }
}

/* Check the name that came from a dialog, then save. */
static void save_chosen(App *a, const char *chosen, int filter) {
    if (ie_io_kind_from_path(chosen) != IE_FILE_UNKNOWN) { save_to(a, chosen); return; }
    const int pick = filter >= 0 && filter < SAVE_TYPES ? filter : 0;
    const char *ext = endless(a) ? SAVE_EXT_ENDLESS[pick] : SAVE_EXT[(doc_is_flat(a) ? 1 : 0) + pick];
    char *full = NULL;
    if (SDL_asprintf(&full, "%s%s", chosen, ext) < 0 || !full) { show_error(a, "Out of memory."); return; }
    if (app_file_exists(full)) {           /* the dialog asked about another name */
        set_path(&a->overwrite_path, full);
        a->want_popup = POPUP_OVERWRITE;
    } else save_to(a, full);
    SDL_free(full);
}

static void save(App *a, bool as) {
    if (ie_doc_in_stroke(a->doc)) return;
    ed_settle(a->ed);
    const ie_file_kind kind = a->path ? ie_io_kind_from_path(a->path) : IE_FILE_UNKNOWN;
    /* Ctrl+S writes straight to the file only when nothing would be lost. */
    const bool keeps_flat = kind == IE_FILE_PNG || kind == IE_FILE_TIFF || kind == IE_FILE_WEBP;
    const bool keeps = endless(a) ? kind == IE_FILE_IEM : kind == IE_FILE_ORA || kind == IE_FILE_PSD || (keeps_flat && doc_is_flat(a));
    if (!as && !a->simplified && keeps) save_to(a, a->path);
    else start_dialog(a, DIALOG_SAVE);
}

static void start_print(App *a) {
    if (a->dialog != DIALOG_NONE || ie_doc_in_stroke(a->doc)) return;
    ed_settle(a->ed);
    ie_doc_commit_preview(a->doc, NULL);
    matws_flush(a->material, a->doc);
    print_ui_open(a->ren, a->doc, a->path ? app_basename(a->path) : "Untitled");
}

static void do_next(App *a) {
    const Next n = a->next;
    a->next = NEXT_NONE;
    switch (n) {
    case NEXT_NEW:  a->want_popup = POPUP_NEW; break;
    case NEXT_OPEN: start_dialog(a, DIALOG_OPEN); break;
    case NEXT_OPEN_PATH: if (a->next_path) open_path(a, a->next_path); set_path(&a->next_path, NULL); break;
    case NEXT_AI_RESULT: if (ie_doc *d = ai_ui_take_doc()) { use_doc(a, d, NULL); set_status(a, "Opened the result. It is not saved yet."); } break;
    case NEXT_INFINITE: make_infinite(a); break;
    case NEXT_QUIT: a->running = false; break;
    case NEXT_NONE: break;
    }
}

/* Every action that would drop the document goes through here. */
static void request(App *a, Next n, const char *path) {
    if (a->dialog != DIALOG_NONE) return;
    if (ie_doc_in_stroke(a->doc)) ie_doc_stroke_end(a->doc);
    ed_settle(a->ed);
    if (a->save_path) {                    /* finish that save with this document */
        write_now(a);
        if (!a->running || a->want_popup != POPUP_NONE) return;
    }
    a->next = n;
    if (path) set_path(&a->next_path, path);
    matws_flush(a->material, a->doc);
    if (ie_doc_modified(a->doc)) a->want_popup = POPUP_UNSAVED;
    else do_next(a);
}

static void dialog_result(App *a, char *path, int filter, bool failed) {
    a->rename = -1;                        /* an import shifts the layers */
    const Dialog kind = a->dialog;
    if (failed) {                          /* no system dialog here: ask in the app */
        SDL_Log("File dialog unavailable: %s", SDL_GetError());
        a->path_input[0] = 0;
        if (kind == DIALOG_SAVE) suggest_name(a, a->path_input, sizeof a->path_input);
        a->want_popup = POPUP_PATH;        /* keeps a->dialog until it is answered */
        return;
    }
    a->dialog = DIALOG_NONE;
    if (!path) { a->next = NEXT_NONE; return; }
    char err[400] = "";
    switch (kind) {
    case DIALOG_OPEN: open_path(a, path); break;
    case DIALOG_SAVE: save_chosen(a, path, filter); break;
    case DIALOG_IMPORT:
        if (app_import_layer(a->doc, path, err, sizeof err)) set_status(a, err[0] ? "Imported %s as a layer. %s" : "Imported %s as a layer", app_basename(path), err);
        else show_error(a, err);
        break;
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
    dx = SDL_floor(dx); dy = SDL_floor(dy);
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
    h.doc = a->doc; h.path = a->path; h.brush = &b;
    h.can_paint = a->tool == TOOL_BRUSH || a->tool == TOOL_ERASER;
    h.busy = a->dialog != DIALOG_NONE || a->save_path;
    h.pressure = a->pen_pressure;
    h.status = host_status; h.error = host_error; h.user = a;
    return h;
}

static void canvas_press(App *a, const SDL_MouseButtonEvent *b, float pressure) {
    /* A click that ends text entry does only that; the field keeps its text. */
    if (ImGui::GetIO().WantTextInput) { ed_settle(a->ed); return; }  /* Dear ImGui sees the click too and ends it */
    if (b->button == SDL_BUTTON_MIDDLE || (b->button == SDL_BUTTON_LEFT && (a->space || a->tool == TOOL_PAN))) {
        if (!ie_doc_in_stroke(a->doc)) a->panning = true;
        return;
    }
    if (b->button != SDL_BUTTON_LEFT || a->panning) return;
    if (a->tool == TOOL_PICKER || (edit_tool(a->tool) != ED_CLONE && (SDL_GetModState() & SDL_KMOD_ALT))) {
        a->picking = true;
        pick_at(a, b->x, b->y);
        return;
    }
    if (a->tool >= TOOL_EDIT && a->tool != TOOL_MASK) { ed_press(a->ed, b->x, b->y, SDL_GetModState(), pressure); return; }
    double x, y;
    doc_pos(a, b->x, b->y, &x, &y);
    if (a->tool == TOOL_MASK) {
        a->masking = true;
        a->mask_x = x; a->mask_y = y;
        ai_ui_mask_stroke(a->doc, x, y, x, y, a->brush.size, (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
        return;
    }
    if (!paint_target_ok(a)) return;
    if (a->tool == TOOL_FILL) {
        const uint8_t c[4] = { to_byte(a->colour[0]), to_byte(a->colour[1]), to_byte(a->colour[2]), to_byte(a->brush.opacity) };
        x = SDL_floor(x); y = SDL_floor(y);
        if (!on_doc(a, x, y)) return;
        if (!ie_doc_fill(a->doc, (int)x, (int)y, c, a->fill_tolerance)) show_error(a, "The fill failed: out of memory.");
        else if (endless(a)) set_status(a, "Filled what is in view. The canvas goes on, the fill does not.");
        return;
    }
    for (int i = 0; i < 3; i++) a->brush.rgb[i] = to_byte(a->colour[i]);
    a->brush.erase = a->tool == TOOL_ERASER;
    ie_brush b2 = a->brush;
    if (endless(a)) b2.size = (float)(b2.size / canvas_zoom(a->view, a->doc));   /* a size on screen */
    matws_before_stroke(a->material, a->doc);
    ie_doc_stroke_begin(a->doc, &b2, x, y, pressure);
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
    if (!d) { show_error(a, "Out of memory."); return; }
    use_doc(a, d, NULL);
    a->fit_wanted = true;
    set_status(a, "Infinite canvas: scroll to zoom without limit");
}

static void undo(App *a) { a->rename = -1; ed_abort(a->ed); if (!ie_doc_undo(a->doc)) set_status(a, "Nothing to undo"); }
static void redo(App *a) { a->rename = -1; ed_abort(a->ed); if (!ie_doc_redo(a->doc)) set_status(a, "Nothing to redo"); }

static void merge_down(App *a, int i) {
    a->rename = -1;
    ed_settle(a->ed);
    if (ie_doc_layer_kind(a->doc, i) == IE_LAYER_GROUP) {
        if (!ie_doc_merge_group(a->doc, i)) set_status(a, "This group is empty, or holds several texture channels.");
        return;
    }
    if (ie_doc_merge_down(a->doc, i)) return;
    set_status(a, ie_doc_can_merge_down(a->doc, i) ? "The merge failed: out of memory."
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
    if (e->key == SDLK_ESCAPE && ie_doc_in_stroke(a->doc)) { ie_doc_stroke_cancel(a->doc); return; }
    if (e->key == SDLK_F6 && !e->repeat) {
        if (endless(a)) set_status(a, "%s", ED_NEEDS_SIZE); else matws_toggle(a->material);
    }
    if (ie_doc_in_stroke(a->doc)) return;  /* the document is busy until the button is released */
    if (ed_key(a->ed, e)) { a->rename = -1; return; }
    if (cmd) {
        if (e->repeat && e->key != SDLK_Z && e->key != SDLK_Y && e->key != SDLK_EQUALS && e->key != SDLK_MINUS) return;
        switch (e->key) {
        case SDLK_N: if (shift) add_layer(a); else request(a, NEXT_NEW, NULL); break;
        case SDLK_O: request(a, NEXT_OPEN, NULL); break;
        case SDLK_S: save(a, shift); break;
        case SDLK_P: start_print(a); break;
        case SDLK_Q: request(a, NEXT_QUIT, NULL); break;
        case SDLK_Z: if (shift) redo(a); else undo(a); break;
        case SDLK_Y: redo(a); break;
        case SDLK_0: a->fit_wanted = true; break;
        case SDLK_1: { a->fitted = false; canvas_actual_size(a->view, a->doc); } break;
        case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: zoom_centre(a, 1.25); break;
        case SDLK_MINUS: case SDLK_KP_MINUS: zoom_centre(a, 0.8); break;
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
    case SDLK_R: case SDLK_O: case SDLK_L: case SDLK_W: case SDLK_V: case SDLK_T: case SDLK_C: case SDLK_D: case SDLK_S: case SDLK_X:
        for (int i = TOOL_EDIT; i < TOOL_COUNT; i++) if (TOOLS[i].key[0] - 'A' + 'a' == (int)e->key) pick_tool(a, (Tool)i);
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
    if (!in_canvas(a, x, y) || a->popup_open || a->want_popup != POPUP_NONE || ai_ui_covers(x, y)) return false;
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
    if (fingers == 2) undo(a); else redo(a);
}

/* Drag a panel with a finger to scroll it, as on any phone. */
static void finger_scroll(App *a) {
    static ImGuiID moving;
    static bool across;
    const ImGuiIO &io = ImGui::GetIO();
    if (!io.MouseDown[0]) { moving = 0; return; }
    if (!moving) {
        const ImVec2 from = io.MouseClickedPos[0], d(io.MousePos.x - from.x, io.MousePos.y - from.y);
        const float far = SDL_max(SDL_fabsf(d.x), SDL_fabsf(d.y));
        if (far < a->fingers.slop || a->fingers.mode != TOUCH_UI || a->sheet_hold.Contains(from) || io.WantTextInput) return;
        across = SDL_fabsf(d.x) > SDL_fabsf(d.y);
        ImGuiWindow *w = NULL;
        ImGui::FindHoveredWindowEx(from, false, &w, NULL);
        while (w && (across ? w->ScrollMax.x : w->ScrollMax.y) <= 0 && (w->Flags & ImGuiWindowFlags_ChildWindow)) w = w->ParentWindow;
        if (!w || (across ? w->ScrollMax.x : w->ScrollMax.y) <= 0) return;
        moving = w->ID;
        ImGui::ClearActiveID();            /* so that the button under the finger does nothing */
    }
    ImGuiWindow *w = ImGui::FindWindowByID(moving);
    if (!w) return;
    if (across) ImGui::SetScrollX(w, w->Scroll.x - io.MouseDelta.x);
    else ImGui::SetScrollY(w, w->Scroll.y - io.MouseDelta.y);
}

static void go_back(App *a) {
    if (a->popup_open) {                   /* every dialog takes Escape as a no */
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    } else if (a->menus_open) a->menus_open = false;
    else if (a->sheet) a->sheet = 0;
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
    ed_host(a->ed)->ren = ren;
    font_list_forget();
}

static void handle_event(App *a, const SDL_Event *e) {
    if (e->type >= SDL_EVENT_FINGER_DOWN && e->type <= SDL_EVENT_FINGER_CANCELED) {
        int w = 0, h = 0;
        SDL_GetWindowSize(a->win, &w, &h);
        const EditTool t = edit_tool(a->tool);
        a->fingers.tap_only = a->tool == TOOL_FILL || t == ED_WAND || t == ED_TEXT;
        touch_event(&a->fingers, e, (float)w, (float)h);
        return;
    }
    if (e->type == a->ev_dialog) {
        dialog_result(a, (char *)e->user.data1, e->user.code, e->user.data2 != NULL);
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
        if (a->dialog != DIALOG_NONE) { a->quit_wanted = true; break; }    /* ask when it closes */
        if (a->want_popup == POPUP_NONE) request(a, NEXT_QUIT, NULL);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        /* The button release may never arrive. Keep what was painted. */
        ie_doc_stroke_end(a->doc);
        if (ed_dragging(a->ed)) ed_release(a->ed);
        a->panning = a->picking = a->masking = a->space = false;
        touch_reset(&a->fingers);
        break;
    case SDL_EVENT_DROP_FILE:
        if (e->drop.data && !a->popup_open && a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE) {
            ed_settle(a->ed);
            if (!matws_drop(a->material, &host, e->drop.data)) request(a, NEXT_OPEN_PATH, e->drop.data);
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (e->key.key == SDLK_AC_BACK) { go_back(a); break; }
        if (!io.WantTextInput && !a->popup_open && a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE) key_down(a, &e->key);
        break;
    case SDL_EVENT_KEY_UP:
        if (e->key.key == SDLK_SPACE) a->space = false;
        break;
    case SDL_EVENT_PEN_AXIS:
        if (e->paxis.axis == SDL_PEN_AXIS_PRESSURE) a->pen_pressure = e->paxis.value;
        break;
    case SDL_EVENT_PEN_DOWN:
        /* Whoever has a pen rests a hand on the screen. The View menu can undo this. */
        if (a->touch_ui && !a->pen_seen) { a->pen_seen = true; a->fingers.draw = false; touch_reset(&a->fingers); set_status(a, "The pen draws now, and fingers move the view"); }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        a->mx = e->button.x; a->my = e->button.y;
        if (in_canvas(a, e->button.x, e->button.y) && !ai_ui_covers(e->button.x, e->button.y) && !a->popup_open && a->want_popup == POPUP_NONE && a->dialog == DIALOG_NONE)
            canvas_press(a, &e->button, e->button.which == SDL_PEN_MOUSEID ? a->pen_pressure : 1.0f);
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        const float k = density(a);
        a->mx = e->motion.x; a->my = e->motion.y;
        if (a->panning) a->fitted = false, canvas_pan(a->view, a->doc, e->motion.xrel * k, e->motion.yrel * k);
        else if (a->picking) pick_at(a, e->motion.x, e->motion.y);
        else if (a->masking) {
            double x, y;
            doc_pos(a, e->motion.x, e->motion.y, &x, &y);
            ai_ui_mask_stroke(a->doc, a->mask_x, a->mask_y, x, y, a->brush.size, (SDL_GetModState() & SDL_KMOD_SHIFT) != 0);
            a->mask_x = x; a->mask_y = y;
        }
        else if (ed_dragging(a->ed)) ed_motion(a->ed, e->motion.x, e->motion.y, SDL_GetModState());
        else if (ie_doc_in_stroke(a->doc)) {
            double x, y;
            doc_pos(a, e->motion.x, e->motion.y, &x, &y);
            ie_doc_stroke_to(a->doc, x, y, e->motion.which == SDL_PEN_MOUSEID ? a->pen_pressure : 1.0f);
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button == SDL_BUTTON_LEFT) { ie_doc_stroke_end(a->doc); if (ed_dragging(a->ed)) ed_release(a->ed);
            if (a->picking && a->sampling) pick_tool(a, a->sample_back);
            a->picking = a->masking = false; }
        if (e->button.button == SDL_BUTTON_LEFT || e->button.button == SDL_BUTTON_MIDDLE) a->panning = false;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (in_canvas(a, e->wheel.mouse_x, e->wheel.mouse_y) && !ai_ui_covers(e->wheel.mouse_x, e->wheel.mouse_y) && !a->popup_open && !ie_doc_in_stroke(a->doc) && !ed_dragging(a->ed)) {
            const float k = density(a);
            canvas_zoom_by(a->view, a->doc, SDL_pow(1.2, (double)e->wheel.y),
                            e->wheel.mouse_x * k, e->wheel.mouse_y * k);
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
        if (gfx_choose(d)) set_status(a, "Graphics: %s, from the next start on.", gfx_name(d));
        else set_status(a, "The graphics setting could not be saved.");
    }
    ImGui::Separator();
    ImGui::TextDisabled("In use: %s", gfx_name(SDL_GetRendererName(a->ren)));
    ImGui::EndMenu();
}

static void menus(App *a) {
    const bool idle = a->dialog == DIALOG_NONE;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New...", KEY_CTRL "+N", false, idle)) request(a, NEXT_NEW, NULL);
        if (ImGui::MenuItem("Open...", KEY_CTRL "+O", false, idle)) request(a, NEXT_OPEN, NULL);
        if (ImGui::MenuItem("Import as layer...", NULL, false, idle)) start_dialog(a, DIALOG_IMPORT);
        ImGui::Separator();
        if (ImGui::MenuItem("Save", KEY_CTRL "+S", false, idle)) save(a, false);
        if (ImGui::MenuItem("Save as / Export...", KEY_CTRL "+Shift+S", false, idle)) save(a, true);
#if !defined(IE_MOBILE)
        ImGui::Separator();
        if (ImGui::MenuItem("Print...", KEY_CTRL "+P", false, idle)) start_print(a);
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", KEY_CTRL "+Q", false, idle)) request(a, NEXT_QUIT, NULL);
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
        ed_edit_menu(a->ed);
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Image", idle)) {
        if (ImGui::MenuItem("Seamless texture", NULL, ie_doc_mode(a->doc) == IE_CANVAS_WRAP, !endless(a))) toggle_wrap(a);
        ImGui::SetItemTooltip("Join the edges, so that painting and filling carry on across them");
        if (ImGui::MenuItem("Turn into infinite canvas", NULL, false, !endless(a))) request(a, NEXT_INFINITE, NULL);
        ImGui::Separator();
        ed_image_menu(a->ed);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Layer", idle)) {
        const int i = ie_doc_active(a->doc), n = ie_doc_layer_count(a->doc);
        if (ImGui::MenuItem("New layer", KEY_CTRL "+Shift+N")) add_layer(a);
        if (ImGui::MenuItem("Duplicate")) { ed_settle(a->ed); ie_doc_duplicate_layer(a->doc, i); }
        if (ImGui::MenuItem("Merge down", NULL, false, i > 0 && ie_doc_layer(a->doc, i - 1)->visible)) merge_down(a, i);
        if (ImGui::MenuItem("Delete", NULL, false, n > 1)) { ed_settle(a->ed); ie_doc_delete_layer(a->doc, i); }
        ed_layer_menu(a->ed);
        ImGui::EndMenu();
    }
    ImGui::BeginDisabled(!idle);
    ed_select_menu(a->ed);
    ImGui::EndDisabled();
    ai_ui_menu(a->doc);
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Fit in window", KEY_CTRL "+0")) a->fit_wanted = true;
        if (ImGui::MenuItem("Actual size", KEY_CTRL "+1")) { a->fitted = false; canvas_actual_size(a->view, a->doc); }
        if (ImGui::MenuItem("Go to start", NULL, false, endless(a))) ie_view_home(a->doc);
        if (ImGui::MenuItem("Zoom in", KEY_CTRL "++")) zoom_centre(a, 1.25);
        if (ImGui::MenuItem("Zoom out", KEY_CTRL "+-")) zoom_centre(a, 0.8);
        if (a->touch_ui) {                 /* there is no room for a Help menu */
            ImGui::MenuItem("Draw with fingers", NULL, &a->fingers.draw);
            if (ImGui::MenuItem("Gestures and version")) a->want_popup = POPUP_ABOUT;
        }
        ImGui::Separator();
        graphics_menu(a);
        if (ImGui::MenuItem("Material and shader workspace", "F6", matws_is_open(a->material), !endless(a))) matws_toggle(a->material);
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

static const ImGuiWindowFlags PANEL = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;

static void tool_panel(App *a) {
    const ImGuiStyle &st = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, SDL_floorf(st.ItemSpacing.y * 0.4f)));
    for (int i = 0; i < TOOL_COUNT; i++) {
        const bool on = a->tool == i;
        /* Painting, looking, selecting, changing, adding, AI. */
        if (i == TOOL_PICKER || i == TOOL_EDIT || edit_tool((Tool)i) == ED_MOVE || edit_tool((Tool)i) == ED_GRADIENT || i == TOOL_MASK)
            ImGui::Dummy(ImVec2(0, st.ItemSpacing.y));
        theme_push_choice(on);
        const char *off = tool_problem(a, (Tool)i);
        ImGui::BeginDisabled(off != NULL);
        if (ImGui::Button(TOOLS[i].name, ImVec2(-1, ImGui::GetFrameHeight() * 1.2f)) ) pick_tool(a, (Tool)i);
        ImGui::EndDisabled();
        theme_pop_choice();
        if (!off) ImGui::SetItemTooltip("%s (%s)", TOOLS[i].help, TOOLS[i].key);
        else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", off);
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
    const bool opacity_used = shown == TOOL_BRUSH || shown == TOOL_ERASER || shown == TOOL_FILL || et == ED_GRADIENT || et == ED_CLONE;
    if (colour_panel(&a->colours, a->colour, &a->brush.opacity, opacity_used, a->tool == TOOL_PICKER)) {
        if (a->tool == TOOL_PICKER) { if (a->sampling) pick_tool(a, a->sample_back); }
        else {
            const Tool back = a->tool;
            pick_tool(a, TOOL_PICKER);
            if (a->tool == TOOL_PICKER) { a->sampling = true; a->sample_back = back; }
        }
    }
}

static void tool_section(App *a) {
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    switch (a->tool) {
    case TOOL_BRUSH:
    case TOOL_ERASER:
        ImGui::SliderFloat("Size", &a->brush.size, 1.0f, 1000.0f, "%.0f px", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        percent_slider("Hardness", &a->brush.hardness, 0.0f);
        ImGui::Checkbox("Pen pressure: size", &a->brush.pressure_size);
        ImGui::Checkbox("Pen pressure: opacity", &a->brush.pressure_opacity);
        break;
    case TOOL_FILL:
        ImGui::SliderInt("Tolerance", &a->fill_tolerance, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
        break;
    case TOOL_PICKER: ImGui::TextWrapped(a->touch_ui ? "Tap the image to take a colour." : "Click the image to take a colour."); break;
    case TOOL_PAN: ImGui::TextWrapped(a->touch_ui ? "Drag to move. Pinch to zoom." : "Drag to move. Scroll to zoom."); break;
    case TOOL_MASK:
        ImGui::SliderFloat("Size", &a->brush.size, 1.0f, 1000.0f, "%.0f px", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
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
        ImGui::GetMousePos().y > ImGui::GetCursorScreenPos().y) ed_settle(a->ed);
    const int act = ie_doc_active(d), n = ie_doc_layer_count(d);
    ie_layer_props p = *ie_doc_layer(d, act);
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    int blend = p.blend;
    if (ImGui::Combo("Blend", &blend, BLENDS, IE_BLEND_COUNT)) { p.blend = (ie_blend)blend; ie_doc_set_props(d, act, &p, "Blend mode"); }
    if (percent_slider("Opacity##layer", &p.opacity, 0.0f)) ie_doc_preview_props(d, act, &p);
    if (ImGui::IsItemDeactivated()) ie_doc_commit_preview(d, "Layer opacity");
    ImGui::PopItemWidth();

    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float bw = (ImGui::GetContentRegionAvail().x - gap * 2) / 3;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x * 0.5f, ImGui::GetStyle().FramePadding.y));
    enum { DO_NONE, DO_DUP, DO_DEL, DO_UP, DO_DOWN, DO_MERGE } act_on = DO_NONE;
    if (ImGui::Button("Add", ImVec2(bw, 0))) { add_layer(a); a->rename = -1; }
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
    ImGui::PopStyleVar();
    switch (act_on) {
    case DO_DUP:   ie_doc_duplicate_layer(d, act); break;
    case DO_DEL:   ie_doc_delete_layer(d, act); break;
    case DO_UP:    ie_doc_move_layer_step(d, act, true); break;
    case DO_DOWN:  ie_doc_move_layer_step(d, act, false); break;
    case DO_MERGE: merge_down(a, act); break;
    case DO_NONE:  break;
    }
    if (act_on != DO_NONE) a->rename = -1;
    const int count = ie_doc_layer_count(d);
    ed_layer_panel(a->ed);
    if (ie_doc_layer_count(d) != count) a->rename = -1;

    if (ImGui::BeginChild("list", ImVec2(0, SDL_max(ImGui::GetContentRegionAvail().y, ImGui::GetFrameHeightWithSpacing() * 3.0f)), ImGuiChildFlags_Borders)) {
        for (int i = ie_doc_layer_count(d) - 1; i >= 0; i--) {
            ie_layer_props q = *ie_doc_layer(d, i);
            ImGui::PushID(i);
            ed_row_begin(a->ed, i);
            if (ImGui::Checkbox("##visible", &q.visible)) ie_doc_set_props(d, i, &q, q.visible ? "Show layer" : "Hide layer");
            ImGui::SetItemTooltip("Show or hide this layer");
            ImGui::SameLine();
            if (a->rename == i) {
                if (a->rename_focus) { ImGui::SetKeyboardFocusHere(); a->rename_focus = false; }
                ImGui::SetNextItemWidth(-1);
                const bool enter = ImGui::InputText("##name", a->rename_text, sizeof a->rename_text,
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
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
                if (ImGui::Selectable(row, i == ie_doc_active(d), ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
                    ie_doc_set_active(d, i);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        a->rename = i;
                        a->rename_focus = true;
                        SDL_strlcpy(a->rename_text, q.name, sizeof a->rename_text);
                    }
                }
                const char *recipe = ie_doc_layer_recipe(d, i);
                ImGui::SetItemTooltip("%s%sDouble-click to rename", recipe ? ai_ui_recipe_text(recipe) : "", recipe ? "\n" : "");
                ed_row_end(a->ed, i);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

static void status_bar(App *a) {
    double x, y;
    doc_pos(a, a->mx, a->my, &x, &y);
    char pos[64] = "";
    if (ie_doc_mode(a->doc) == IE_CANVAS_WRAP) {   /* the place in the texture, whichever repeat this is */
        const double w = ie_doc_width(a->doc), h = ie_doc_height(a->doc);
        x -= SDL_floor(x / w) * w;
        y -= SDL_floor(y / h) * h;
    }
    if (in_canvas(a, a->mx, a->my)) SDL_snprintf(pos, sizeof pos, "   %.0f, %.0f", SDL_floor(x), SDL_floor(y));
    char zoom[48];
    canvas_zoom_text(a->view, a->doc, zoom, sizeof zoom);
    if (endless(a)) ImGui::Text("Infinite   %s", zoom);
    else ImGui::Text("%d x %d%s   %s%s", ie_doc_width(a->doc), ie_doc_height(a->doc),
                     ie_doc_mode(a->doc) == IE_CANVAS_WRAP ? " seamless" : "", zoom, pos);
    ImGui::SameLine(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(a->status);
}

/* The first button of a dialog, which does what the dialog is about. */
static float dialog_button_width(void) { return SDL_min(ImGui::GetFontSize() * 7.0f, ImGui::GetMainViewport()->WorkSize.x * 0.27f); }
static bool dialog_main(const char *label) { return theme_primary(label, ImVec2(dialog_button_width(), 0)); }
static bool dialog_button(const char *label) { return ImGui::Button(label, ImVec2(dialog_button_width(), 0)); }

static void popups(App *a) {
    static const char *const NAMES[] = { NULL, "New image", "Unsaved changes", "Something went wrong", "File path",
                                         "Replace file?", "About " APP_NAME };
    if (a->want_popup != POPUP_NONE) { ImGui::OpenPopup(NAMES[a->want_popup]); a->want_popup = POPUP_NONE; }
    const ImGuiWindowFlags fl = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    const ImVec2 mid = ImGui::GetMainViewport()->GetCenter();
    const float em = ImGui::GetFontSize();
    const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape, false), enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false);

    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_NEW], NULL, fl)) {
        static const char *const KINDS[] = { "Fixed size", "Seamless texture", "Infinite" }, *const PAPERS[] = { "White", "Transparent" }, *const TURNS[] = { "Portrait", "Landscape" };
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
                    if (ImGui::Selectable(text, i == a->new_paper)) { a->new_paper = i; changed = true; }
                }
                ImGui::EndCombo();
            }
            if (dpi_input("Resolution", &a->new_dpi)) changed = true;
            const ie_paper *p = ie_paper_at(a->new_paper);
            if (p) {
                int turn = a->new_landscape;
                if (theme_segments("##turn", TURNS, 2, &turn, ImGui::CalcItemWidth())) { a->new_landscape = turn == 1; changed = true; }
                if (changed && a->new_dpi > 0) {
                    a->new_w = ie_mm_to_px(a->new_landscape ? p->h : p->w, a->new_dpi);
                    a->new_h = ie_mm_to_px(a->new_landscape ? p->w : p->h, a->new_dpi);
                }
            }
            ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true);   /* Enter creates at once */
            if (ImGui::InputInt("Width", &a->new_w, 0)) a->new_paper = -1;
            if (ImGui::InputInt("Height", &a->new_h, 0)) a->new_paper = -1;
            ImGui::PopItemFlag();
        } else ImGui::TextUnformatted("No size and no zoom limit.");
        theme_segments("Background", PAPERS, 2, &a->new_bg, ImGui::CalcItemWidth());
        const bool ok = !sized || ie_doc_size_ok(a->new_w, a->new_h);
        if (sized && ok && a->new_dpi > 0) {
            char size[96];
            paper_size_text(a->new_w * 25.4 / a->new_dpi, a->new_h * 25.4 / a->new_dpi, size, sizeof size);
            ImGui::TextDisabled("Prints at %s", size);
        }
        if (!ok) ImGui::TextWrapped("Sizes run from 1 to %d pixels, up to %d megapixels.%s", IE_DOC_MAX_SIDE, IE_DOC_MAX_PIXELS / 1000000,
                                    a->new_paper >= 0 ? " Choose a lower resolution for this paper." : "");
        ImGui::BeginDisabled(!ok);
        if (dialog_main("Create") || (enter && ok)) {
            ie_doc *d = sized ? make_doc(a->new_w, a->new_h, a->new_bg == 1, a->new_kind == 1) : make_endless(a->new_bg == 1);
            if (d) { if (sized) { ie_doc_set_dpi(d, a->new_dpi); ie_doc_mark_saved(d); } use_doc(a, d, NULL); set_status(a, "New image"); }
            else show_error(a, "There is not enough memory for an image of this size.");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_UNSAVED], NULL, fl)) {
        ImGui::Text("\"%s\" has changes that are not saved.", a->path ? app_basename(a->path) : "Untitled");
        ImGui::Spacing();
        if (dialog_main("Save")) { ImGui::CloseCurrentPopup(); save(a, false); }
        ImGui::SameLine();
        if (dialog_button("Don't save")) { ImGui::CloseCurrentPopup(); do_next(a); }
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc) { ImGui::CloseCurrentPopup(); a->next = NEXT_NONE; }
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_ERROR], NULL, fl)) {
        ImGui::PushTextWrapPos(SDL_min(em * 30.0f, ImGui::GetMainViewport()->WorkSize.x - em * 3));
        ImGui::TextUnformatted(a->message);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (dialog_main("OK") || esc || enter) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_PATH], NULL, fl)) {
        const bool saving = a->dialog == DIALOG_SAVE;
        ImGui::TextUnformatted(!saving ? "Open this path:" : endless(a) ? "Save to this path (.iem keeps everything; .png, .jpg, .webp, .tif and others show the view):"
                                                                    : "Save to this path (.ora and .psd keep layers; .png, .jpg, .webp, .tif, .gif, .bmp, .tga are flat):");
        ImGui::SetNextItemWidth(em * 34.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool go = ImGui::InputText("##path", a->path_input, sizeof a->path_input, ImGuiInputTextFlags_EnterReturnsTrue);
        if ((dialog_main("OK") || go) && a->path_input[0]) {
            ImGui::CloseCurrentPopup();
            char chosen[sizeof a->path_input];
            SDL_strlcpy(chosen, a->path_input, sizeof chosen);
            if (saving && ie_io_kind_from_path(chosen) != IE_FILE_UNKNOWN && app_file_exists(chosen) &&
                !(a->path && !SDL_strcmp(a->path, chosen))) {
                a->dialog = DIALOG_NONE;
                set_path(&a->overwrite_path, chosen);
                a->want_popup = POPUP_OVERWRITE;
            } else dialog_result(a, chosen, -1, false);
        }
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc || a->quit_wanted) { ImGui::CloseCurrentPopup(); dialog_result(a, NULL, -1, false); }
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_OVERWRITE], NULL, fl)) {
        ImGui::Text("\"%s\" already exists. Replace it?", a->overwrite_path ? app_basename(a->overwrite_path) : "");
        ImGui::Spacing();
        if (dialog_main("Replace")) { ImGui::CloseCurrentPopup(); if (a->overwrite_path) save_to(a, a->overwrite_path); }
        ImGui::SameLine();
        if (dialog_button("Cancel") || esc) { ImGui::CloseCurrentPopup(); a->next = NEXT_NONE; }
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(NAMES[POPUP_ABOUT], NULL, fl)) {
        ImGui::Text("%s %s   (graphics: %s)", APP_NAME, IE_VERSION, gfx_name(SDL_GetRendererName(a->ren)));
        ImGui::Text("Started in %.2f seconds", startup_total() / 1000.0);
        ImGui::SetItemTooltip("%s", startup_report());
        ImGui::TextWrapped("MIT licence. Uses SDL3, Dear ImGui, stb, cgltf, ufbx, MikkTSpace, glslang, SPIRV-Cross and yyjson.");
        static const char *const TAPS[][2] = {
            { "Two fingers", "Move and zoom" }, { "Tap with two", "Undo" }, { "Tap with three", "Redo" },
            { "Tap the tool again", "Its settings" }, { "Pen", "Draws, while fingers move the view" } };
        ImGui::SeparatorText(a->touch_ui ? "Gestures" : "Shortcuts");
        for (int i = 0; a->touch_ui && i < (int)SDL_arraysize(TAPS); i++) {
            ImGui::TextUnformatted(TAPS[i][0]);
            ImGui::SameLine(em * 8.5f);
            ImGui::TextWrapped("%s", TAPS[i][1]);
        }
        static const char *const KEYS[][2] = {
            { "B  E  G  I  H", "Brush, eraser, fill, picker, pan" },
            { "R  O  L  W", "Select: rectangle, ellipse, lasso, wand" }, { "V  T  C", "Move, transform, crop" },
            { "D  S  X  K", "Gradient, clone, text, AI mask" }, { "Shift, " KEY_CTRL, "Add to, subtract from the selection" },
            { KEY_CTRL "+A, D, Shift+I", "Select all, none, invert" }, { KEY_CTRL "+C, X, V", "Copy, cut, paste as layer" },
            { KEY_CTRL "+J, " KEY_CTRL "+G", "Copy to new layer, group" }, { "Enter, Esc", "Apply or drop a transform or crop" }, { "[  and  ]", "Brush size" },
            { "Alt+click", "Pick a colour" }, { "Scroll wheel", "Zoom at the pointer" },
            { "Space+drag", "Move the view (also middle-mouse drag)" }, { KEY_CTRL "+0, " KEY_CTRL "+1", "Fit, actual size" },
            { KEY_CTRL "+Z, " KEY_CTRL "+Y", "Undo, redo" }, { KEY_CTRL "+P", "Print" }, { "F6", "Material and shader workspace" }, { "Esc in a stroke", "Cancel the stroke" } };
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
    static SDL_Cursor *cur[4];
    ImGuiIO &io = ImGui::GetIO();
    int want = 0;
    if (over || a->panning) want = (a->panning || a->space || a->tool == TOOL_PAN) ? 2 : 1;
    if (want) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    else      io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    if (want == a->cursor) return;
    a->cursor = want;
    if (!cur[1]) {
        cur[0] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
        cur[1] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
        cur[2] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
    }
    if (cur[want]) SDL_SetCursor(cur[want]);
}

static void settle(void *user) { ed_settle(((App *)user)->ed); }

/* The whole window without a rectangle. */
static void fill(SDL_Renderer *ren, ImU32 colour, const SDL_FRect *where) {
    SDL_SetRenderDrawColor(ren, (Uint8)(colour >> IM_COL32_R_SHIFT), (Uint8)(colour >> IM_COL32_G_SHIFT), (Uint8)(colour >> IM_COL32_B_SHIFT), 255);
    if (where) SDL_RenderFillRect(ren, where); else SDL_RenderClear(ren);
}

static void desk_layout(App *a) {
    menu_bar(a);
    const ImGuiIO &io = ImGui::GetIO();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize(), bar = SDL_ceilf(SDL_max(ImGui::GetFrameHeight() * 1.2f, ImGui::GetStyle().WindowMinSize.y)), gap = theme_gap();
    const ImVec2 o = vp->WorkPos, s = vp->WorkSize;
    const float lw = SDL_roundf(em * 7.5f), rw = SDL_roundf(em * 19.0f);
    /* Cards with gaps between them. The space for the picture is what is left. */
    const float tall = SDL_max(1.0f, s.y - bar - gap * 3), across = SDL_max(1.0f, s.x - lw - rw - gap * 4);
    ImGui::SetNextWindowPos(ImVec2(o.x + gap, o.y + gap)); ImGui::SetNextWindowSize(ImVec2(lw, tall));
    if (ImGui::Begin("tools", NULL, PANEL)) tool_panel(a);
    ImGui::End();
    ImGui::SetNextWindowPos(ImVec2(o.x + s.x - rw - gap, o.y + gap)); ImGui::SetNextWindowSize(ImVec2(rw, tall));
    /* Keep room for the scroll bar: if it narrowed the panel, the colours would
     * shrink, everything would fit again and the bar would flicker. */
    const float side_pad = ImGui::GetStyle().WindowPadding.x;
    ImGui::SetNextWindowContentSize(ImVec2(rw - side_pad - SDL_max(side_pad, ImGui::GetStyle().ScrollbarSize + side_pad * 0.4f), 0));
    if (ImGui::Begin("side", NULL, PANEL)) {
        ImGui::BeginDisabled(ie_doc_in_stroke(a->doc) || a->dialog != DIALOG_NONE);
        colour_and_brush(a);
        ImGui::SeparatorText("Layers");
        layer_panel(a);
        ImGui::EndDisabled();
    }
    ImGui::End();
    ImGui::SetNextWindowPos(ImVec2(o.x + gap, o.y + s.y - bar - gap)); ImGui::SetNextWindowSize(ImVec2(SDL_max(1.0f, s.x - gap * 2), bar));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetStyle().WindowPadding.x * 1.3f, SDL_floorf((bar - em) * 0.5f)));
    if (ImGui::Begin("status", NULL, PANEL | ImGuiWindowFlags_NoScrollbar)) status_bar(a);
    ImGui::End();
    ImGui::PopStyleVar();
    if (matws_is_open(a->material) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !a->popup_open && !in_canvas(a, io.MousePos.x, io.MousePos.y) &&
        io.MousePos.x < o.x + s.x - rw - gap && io.MousePos.x >= o.x + lw + gap) ed_settle(a->ed);
    a->area = SDL_FRect{ o.x + lw + gap * 2, o.y + gap, across, tall };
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
    const bool undo_fits = room >= button("Undo"), redo_fits = room >= button("Undo") + button("Redo") + st.ItemSpacing.x;
    theme_push_choice(a->menus_open);
    if (ImGui::Button("Menu")) { a->menus_open = !a->menus_open; a->menu_used = false; }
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
    if (ImGui::ColorButton("Colour", ImVec4(a->colour[0], a->colour[1], a->colour[2], 1), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(swatch, ImGui::GetFrameHeight()))) a->sheet = a->sheet == SHEET_COLOUR ? SHEET_NONE : SHEET_COLOUR;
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
            if (on) a->sheet = a->sheet == SHEET_TOOL ? SHEET_NONE : SHEET_TOOL;       /* a second tap shows its settings */
            else pick_tool(a, (Tool)i);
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
    default: layer_panel(a); break;
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    if (done) a->sheet = SHEET_NONE;
}

/* The menus in a row, so that each opens below its name and not under the finger. */
static void phone_menus(App *a, float x, float y, float w, float h) {
    const float em = ImGui::GetFontSize(), names = ImGui::CalcTextSize("FileEditImageLayerSelectAIView").x;
    const ImVec2 pad = ImGui::GetStyle().WindowPadding;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(SDL_clamp((w - pad.x * 2 - names) / 15, em * 0.1f, em * 1.4f), em * 1.1f));
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0, 0, 0, 0));
    card("menus", x, y, w, h, ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoScrollbar);
    if (ImGui::BeginMenuBar()) { menus(a); ImGui::EndMenuBar(); }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    /* Gone again once something was chosen, or the menu was left. */
    const bool open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (a->menu_used && !open) a->menus_open = false;
    a->menu_used = open;
}

/* What the desktop shows in the status bar appears over the picture for a while. */
static void phone_message(App *a) {
    if (SDL_strcmp(a->told, a->status) != 0) { SDL_strlcpy(a->told, a->status, sizeof a->told); a->told_at = SDL_GetTicks(); }
    if (!a->told[0]) return;
    if (SDL_GetTicks() - a->told_at > 4000) { a->told[0] = a->status[0] = 0; return; }
    const float em = ImGui::GetFontSize(), wrap = SDL_max(em, a->area.w - em * 3);
    const ImVec2 size = ImGui::CalcTextSize(a->told, NULL, false, wrap), pad(em * 0.8f, em * 0.5f);
    const ImVec2 at(SDL_roundf(a->area.x + (a->area.w - size.x) * 0.5f), SDL_roundf(a->area.y + em));
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(ImVec2(at.x - pad.x, at.y - pad.y), ImVec2(at.x + size.x + pad.x, at.y + size.y + pad.y), IM_COL32(19, 21, 24, 225), em * 0.8f);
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
        room.y += h + gap; room.h -= h + gap;
    }
    if (wide) {
        const float w = SDL_roundf(em * 7.5f);
        card("tools", room.x, room.y, w, room.h, 0);
        phone_tools(a, true);
        ImGui::End();
        room.x += w + gap; room.w -= w + gap;
    } else {
        ImGui::SetNextWindowContentSize(ImVec2(0, 0));
        card("strip", room.x, room.y + room.h - line, room.w, line, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar);
        phone_tools(a, false);
        ImGui::End();
        room.h -= line + gap;
    }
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
    a->drawing = true;
    SDL_GetWindowSize(a->win, &a->drawn_w, &a->drawn_h);
    ImGuiIO &io = ImGui::GetIO();
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    inset(a);
    if (compact()) phone_layout(a);
    else desk_layout(a);
    if (a->touch_ui) finger_scroll(a);

    const matws_host mat = material_host(a);
    const bool moving = matws_frame(a->material, &mat, a->area);
    popups(a);
    ed_popups(a->ed);
#if defined(IE_MOBILE)
    phone_files_frame();
#endif
    print_ui_frame(a->doc);
    if (print_ui_waiting()) set_status(a, "Printing...");
    ai_ui_windows(a->doc, a->dialog == DIALOG_NONE && !a->save_path && a->want_popup == POPUP_NONE && !ed_dragging(a->ed),
                  ed_pending(a->ed), settle, a);
    if (const char *text = ai_ui_status()) set_status(a, "%s", text);
    a->popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

    const float share = matws_canvas_share(a->material), gap = theme_gap();
    if (share != a->canvas_share) { a->canvas_share = share; a->fit_wanted = true; }
    a->area.w = SDL_max(1.0f, a->area.w * share - (share < 1.0f ? gap : 0));
    /* The view follows the active layer: a normal layer shows the normal map. */
    const ie_layer_props *active = ie_doc_layer(a->doc, ie_doc_active(a->doc));
    if (active) ie_doc_set_view_channel(a->doc, ie_doc_layer_channel(a->doc, ie_doc_active(a->doc)));
    const float k = density(a);
    canvas_set_area(a->view, a->doc, SDL_FRect{ SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k),
                                        SDL_roundf(a->area.w * k), SDL_roundf(a->area.h * k) });
    EdHost *host = ed_host(a->ed);
    host->area = a->area;
    host->density = k;
    if (a->fit_wanted) { canvas_fit(a->view, a->doc); a->fit_wanted = false; a->fitted = true; }

    const bool over = in_canvas(a, a->mx, a->my) && !a->popup_open && !io.WantCaptureMouse && SDL_GetMouseFocus() == a->win;
    set_cursor(a, over);
    ed_update(a->ed, !a->popup_open && a->dialog == DIALOG_NONE && !a->save_path && !matws_waiting(a->material));
    ed_overlay(a->ed, a->mx, a->my, over);
    if ((over || ie_doc_in_stroke(a->doc)) && !a->panning &&
        (a->tool == TOOL_BRUSH || a->tool == TOOL_ERASER || a->tool == TOOL_MASK || edit_tool(a->tool) == ED_CLONE)) {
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
    if (share > 0.0f) theme_round_corners(ImGui::GetBackgroundDrawList(), ImVec2(a->area.x, a->area.y), ImVec2(a->area.x + a->area.w, a->area.y + a->area.h));
    ImGui::Render();
    if (!show) { a->drawing = false; return true; }

    SDL_SetRenderScale(a->ren, 1.0f, 1.0f);
    fill(a->ren, theme_backdrop(), NULL);
    const SDL_FRect picture = { SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k), SDL_roundf(a->area.w * k), SDL_roundf(a->area.h * k) };
    if (share > 0.0f) fill(a->ren, theme_canvas(), &picture);
    const bool pending = canvas_draw(a->view, a->doc);
    ai_ui_draw(a->view, a->doc, SDL_FRect{ SDL_roundf(a->area.x * k), SDL_roundf(a->area.y * k), SDL_roundf(a->area.w * k), SDL_roundf(a->area.h * k) });
    ed_draw_selection(a->ed);
    SDL_SetRenderScale(a->ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), a->ren);
    if (SDL_RenderPresent(a->ren)) gfx_shown();
    update_title(a);
    a->drawing = false;
    return pending || moving || print_ui_waiting() || font_list_busy();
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
/* The system may end an app in the background without a word, so unsaved work
 * goes to a file first and comes back at the next start. */
static void keep(App *a) {
    char err[400] = "";
    bool complete = false;
    const bool inf = endless(a);
    if (ie_doc_in_stroke(a->doc)) ie_doc_stroke_end(a->doc);
    if (!ie_doc_modified(a->doc)) {
        SDL_RemovePath(phone_files_recovery(false));
        SDL_RemovePath(phone_files_recovery(true));
        return;
    }
    if (app_save(a->doc, phone_files_recovery(inf), inf ? IE_FILE_IEM : IE_FILE_ORA, &complete, err, sizeof err)) SDL_RemovePath(phone_files_recovery(!inf));
    else SDL_Log("Unsaved work could not be kept: %s", err);
}

static void recover(App *a) {
    for (int i = 0; i < 2; i++) {
        const char *path = phone_files_recovery(i == 1);
        char err[400] = "";
        if (!app_file_exists(path)) continue;
        ie_doc *d = app_load(path, NULL, err, sizeof err);
        if (!d) { SDL_Log("Unsaved work could not be read: %s", err); continue; }
        use_doc(a, d, NULL);
        ie_doc_mark_unsaved(d);
        a->fit_wanted = true;
        set_status(a, "Your unsaved work is back");
        return;
    }
}

/* These have to be dealt with before the system's call returns. */
static bool SDLCALL app_moved(void *user, SDL_Event *e) {
    App *a = (App *)user;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND || e->type == SDL_EVENT_TERMINATING) {
        touch_reset(&a->fingers);
        if (!a->drawing) keep(a);
        mobile_kept();
        a->asleep = true;
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) a->asleep = false;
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
    if (s > 0.0f) { st.ScaleAllSizes(s); st.FontScaleDpi = s; }
    ImGui::GetStyle() = st;
}

/* From the first renderer, which needs no driver, to the graphics card. */
static bool switch_renderer(App *a) {
    a->drawing = true;                      /* nothing to draw with in between */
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

int main(int argc, char **argv) {
    /* Models run in a second process of this program, see src/infer/host.c. */
    if (argc > 1 && !SDL_strcmp(argv[1], "--ai-host")) return ie_host_main();
    startup_step("program loaded");
    const char *time_to = NULL;
    const char *file = NULL, *driver = NULL;
    int phone_w = 0, phone_h = 0;          /* a window that looks like a phone, for trying that layout */
    for (int i = 1; i < argc; i++) {
        if (!SDL_strcmp(argv[i], "--renderer") && i + 1 < argc) driver = argv[++i];
        else if (!SDL_strcmp(argv[i], "--startup-time") && i + 1 < argc) time_to = argv[++i];
        else if (!SDL_strcmp(argv[i], "--phone") && i + 2 < argc) { phone_w = SDL_atoi(argv[i + 1]); phone_h = SDL_atoi(argv[i + 2]); i += 2; }
        else file = argv[i];
    }
    SDL_SetAppMetadata(APP_NAME, IE_VERSION, APP_ID);
#if defined(IE_MOBILE)
    touch_hints();
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");
#endif
    bool waiting = !driver && gfx_is_automatic() && gpu_warm_start();       /* for the graphics driver */
    if (!SDL_Init(SDL_INIT_VIDEO)) return fatal("Could not start the graphics system.");
    startup_step("SDL");

    static App app;
    App *a = &app;
    a->ev_dialog = SDL_RegisterEvents(1);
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
    if (density(a) > 1.0f) {               /* sizes are in points here, already scaled */
        scale = SDL_max(1.0f, scale / density(a));
        SDL_SetWindowSize(a->win, SDL_min((int)(1280 * scale), room.w), SDL_min((int)(800 * scale), room.h));
    }
    SDL_SetWindowMinimumSize(a->win, SDL_min((int)(720 * scale), room.w), SDL_min((int)(480 * scale), room.h));
    if (phone_w > 0 && phone_h > 0) {
        a->touch_ui = true;
        SDL_SetWindowMinimumSize(a->win, 1, 1);
        SDL_SetWindowSize(a->win, phone_w, phone_h);
    } else titlebar_init(a->win);
    const touch_host fingers = { a, finger_mouse, finger_view, finger_cancel, finger_tap, finger_on_canvas };
    touch_init(&a->fingers, &fingers, SDL_GetWindowID(a->win));
#if defined(IE_MOBILE)
    phone_files_init(a->win);
#endif
    startup_step("window");
    /* While the driver loads, draw without the graphics card. */
    a->ren = waiting ? SDL_CreateRenderer(a->win, "software") : NULL;
    if (!a->ren) { a->ren = gfx_open(a->win, driver); waiting = false; gpu_warm_end(); }
    if (!a->ren) return fatal("Could not draw in the window.");
    if (!waiting) SDL_SetRenderVSync(a->ren, 1);
    SDL_Log("%s %s, renderer %s", APP_NAME, IE_VERSION, SDL_GetRendererName(a->ren));
    startup_step("renderer");

    a->view = canvas_new(a->ren);
    a->material = matws_new(a->win, a->ren);
    a->doc = make_doc(1920, 1080, false, false);
    if (!a->view || !a->doc || !a->material) return fatal("Out of memory.");
    matws_document_changed(a->material, a->doc);
    a->canvas_share = 1;
    colour_panel_init(&a->colours);
    a->colour[0] = 0.10f; a->colour[1] = 0.35f; a->colour[2] = 0.85f;
    a->brush.size = 24; a->brush.hardness = 0.8f; a->brush.opacity = 1;
    a->brush.pressure_size = true;
    a->pen_pressure = 1.0f;
    a->fill_tolerance = 16;
    a->new_w = 1920; a->new_h = 1080; a->new_dpi = 300; a->new_paper = -1;
    a->rename = -1;
    a->running = a->fit_wanted = true;
    EdHost host;
    SDL_zero(host);
    host.ren = a->ren; host.view = a->view; host.doc = a->doc; host.density = density(a);
    host.colour = a->colour; host.brush = &a->brush;
    host.status = a->status; host.status_cap = sizeof a->status;
    host.fit_wanted = &a->fit_wanted; host.tool = ED_NONE;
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
    for (int i = 0; i < 2; i++) { a->fit_wanted = true; frame(a, false); }
    update_title(a);
    startup_step("interface");
    SDL_ShowWindow(a->win);
    startup_step("show window");
    SDL_AddEventWatch(while_resizing, a);
    if (file) {
        /* Something to look at while a large file loads. */
        set_status(a, "Opening %s...", app_basename(file));
        frame(a);
        startup_step("empty window");
        a->status[0] = 0;
        a->fit_wanted = true;
        open_path(a, file);
        startup_step("open the file");
    }
#if defined(IE_MOBILE)
    else recover(a);
    SDL_AddEventWatch(app_moved, a);
#endif
    if (gfx_note()) set_status(a, "%s Now using %s. See View > Graphics.", gfx_note(), gfx_name(SDL_GetRendererName(a->ren)));

    int frames = 5;                        /* frames to draw before sleeping */
    while (a->running) {
        SDL_Event e;
        bool got = frames > 0 ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, ed_animated(a->ed) ? 120 : 500);
        for (; a->running && got; got = a->running && SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) apply_scale(a);
            handle_event(a, &e);
            frames = 3;
        }
        if (!a->running) break;
        if (a->asleep) { SDL_Delay(50); continue; }       /* iPhones end apps that draw in the background */
        touch_tick(&a->fingers, SDL_GetTicksNS());
        if (touch_waiting(&a->fingers)) frames = SDL_max(frames, 2);
        if (a->told[0]) frames = SDL_max(frames, 2);      /* until the message has gone */
        if (frame(a)) frames = 3; else frames--;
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
        if (time_to && !waiting) {         /* write how long it took, then end */
            const char *text = startup_report();
            if (!SDL_SaveFile(time_to, text, SDL_strlen(text))) SDL_Log("%s", SDL_GetError());
            break;
        }
        if (a->save_path) { write_now(a); frames = 3; }
        if (print_ui_ready()) {
            char said[400];
            if (print_ui_run(a->win, a->doc, said, sizeof said)) set_status(a, "%s", said);
            else { a->status[0] = 0; show_error(a, said); }
            frames = 3;
        }
        if (ai_ui_doc_wanted() && a->dialog == DIALOG_NONE && !a->popup_open && a->want_popup == POPUP_NONE) {
            request(a, NEXT_AI_RESULT, NULL);
            frames = 3;
        }
        /* Dear ImGui may hold typed keys back for the next frame. */
        if (ImGui::GetCurrentContext()->InputEventsQueue.Size > 0) frames = SDL_max(frames, 2);
        if (a->quit_wanted && a->dialog == DIALOG_NONE && !a->popup_open && a->want_popup == POPUP_NONE) {
            a->quit_wanted = false;
            request(a, NEXT_QUIT, NULL);
            frames = 3;
        }
    }

    SDL_RemoveEventWatch(while_resizing, a);
    matws_free(a->material);
    ai_ui_shutdown();
    print_ui_shutdown();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    ed_free(a->ed);
    canvas_free(a->view);
    ie_doc_free(a->doc);
    SDL_free(a->path); SDL_free(a->next_path); SDL_free(a->overwrite_path);
    SDL_DestroyRenderer(a->ren);
    SDL_DestroyWindow(a->win);
    SDL_Quit();
    return 0;
}
