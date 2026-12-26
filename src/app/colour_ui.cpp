/* SPDX-License-Identifier: MIT */
#include "colour_ui.h"

#include "files.h"
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"
#include "imgui.h"
#include "settings.h"
#include "theme.h"

#include <math.h>
#include <stdlib.h>

/* A profile that was chosen from a list, or from a file. */
typedef struct pick {
    int id;           /* ie_profile_id, or FROM_FILE */
    ie_profile *file; /* the last one from a file */
} pick;
enum { FROM_FILE = -1 };

enum { ASK_NOTHING, ASK_TARGET, ASK_PROOF, ASK_PRINT, ASK_SAVE };

static struct {
    bool want_profile, want_print, proof_open;
    /* Image > Colour profile */
    pick target;
    bool assign;
    int intent;
    bool black_point;
    /* View > Soft proof and exposure */
    pick proof;
    bool proofing, warn, proof_black;
    int proof_intent;
    float exposure;
    ie_profile *proof_now; /* what `proof` stands for */
    /* File > Export for print */
    pick print;
    int print_intent;
    bool print_black;
    ie_doc *print_doc; /* the one to export; another may show by the time a file is chosen */
    char *save_path;   /* chosen, not written yet */
    int save_wait;     /* frames, for the status bar to say so */
    /* the screen */
    ie_profile *monitor;
    bool monitor_known;
    unsigned ink_version;
    /* colour entry; [0] ink, [1] Lab */
    ie_convert *from_rgb[2], *to_rgb[2];
    unsigned made_for;
    /* a system dialog, which may answer from another thread */
    SDL_AtomicInt asking;
    SDL_SpinLock lock;
    char *answer;
    bool no_dialog;
    char message[500];
} g = { false,
        false,
        false,
        { IE_PROFILE_DISPLAY_P3, NULL },
        false,
        IE_INTENT_RELATIVE,
        true,
        { IE_PROFILE_CMYK_EUROPE, NULL },
        false,
        false,
        true,
        IE_INTENT_RELATIVE,
        0,
        NULL,
        { IE_PROFILE_CMYK_EUROPE, NULL },
        IE_INTENT_RELATIVE,
        true,
        NULL,
        NULL,
        0,
        NULL,
        false,
        1,
        { NULL, NULL },
        { NULL, NULL },
        0,
        { 0 },
        0,
        NULL,
        false,
        "" };

static const char *const NAMES[IE_PROFILE_ID_COUNT] = { "sRGB",
                                                        "Display P3",
                                                        "Compatible with Adobe RGB (1998)",
                                                        "Rec. 2020",
                                                        "ProPhoto (ROMM RGB)",
                                                        "CMYK Europe, coated (FOGRA39)",
                                                        "CMYK US, coated (GRACoL)",
                                                        "Lab (D50)" };
static const char *const ABOUT[IE_PROFILE_ID_COUNT] = { "What ordinary screens and the web use",
                                                        "Newer phones, tablets and Macs: stronger red and green",
                                                        "Cameras and photo printing: stronger green",
                                                        "The colours of HDR video",
                                                        "All colours there are and more. Use it with 16 or 32 bits.",
                                                        "Offset printing on coated paper as it is usual in Europe",
                                                        "Offset printing on coated paper as it is usual in the US",
                                                        "Colours as people see them, for programs that ask for Lab" };

static ie_profile *profile_of(const pick *p) { /* NULL for sRGB; unref it */
    if (p->id == FROM_FILE) return ie_profile_ref(p->file);
    return p->id == IE_PROFILE_SRGB ? NULL : ie_profile_builtin((ie_profile_id)p->id);
}
static bool is_rgb(int id) { return id <= IE_PROFILE_PROPHOTO; }

/* ---- files ---- */

#if !defined(IE_MOBILE)
static void SDLCALL answered(void *, const char *const *files, int) {
    SDL_LockSpinlock(&g.lock);
    SDL_free(g.answer);
    g.answer = files && files[0] ? SDL_strdup(files[0]) : NULL;
    g.no_dialog = !files;
    if (!g.answer) SDL_SetAtomicInt(&g.asking, ASK_NOTHING);
    SDL_UnlockSpinlock(&g.lock);
}

static void ask_profile(SDL_Window *win, int what) {
    static const SDL_DialogFileFilter ICC[] = { { "Colour profiles (*.icc, *.icm)", "icc;icm" }, { "All files", "*" } };
    if (!SDL_CompareAndSwapAtomicInt(&g.asking, ASK_NOTHING, what)) return;
    SDL_ShowOpenFileDialog(answered, NULL, win, ICC, SDL_arraysize(ICC), NULL, false);
}
#endif

static void say(const char *text) { SDL_strlcpy(g.message, text, sizeof g.message); }

/* True when there is a problem to tell. */
static bool take_answer(void) {
    SDL_LockSpinlock(&g.lock);
    char *path = g.answer;
    const bool none = g.no_dialog;
    g.answer = NULL;
    g.no_dialog = false;
    SDL_UnlockSpinlock(&g.lock);
    if (none) {
        say("This system has no file dialog that White Room can use.");
        return true;
    }
    if (!path) return false;
    const int what = SDL_GetAtomicInt(&g.asking);
    SDL_SetAtomicInt(&g.asking, ASK_NOTHING);
    if (what == ASK_SAVE) {
        SDL_free(g.save_path);
        g.save_path = path;
        g.save_wait = 3;
        return false;
    }
    size_t n = 0;
    void *data = app_read_file(path, &n, g.message, sizeof g.message);
    SDL_free(path);
    if (!data) return true;
    ie_profile *p = ie_profile_from_bytes(data, n);
    SDL_free(data);
    pick *to = what == ASK_TARGET ? &g.target : what == ASK_PROOF ? &g.proof : &g.print;
    if (!p) {
        say("This file is not a colour profile for pictures.");
        return true;
    }
    if (what == ASK_TARGET && ie_profile_kind_of(p) != IE_PROFILE_RGB) {
        ie_profile_unref(p);
        say("A document needs an RGB profile. Profiles of printers are for soft proofs and for File > Export for print.");
        return true;
    }
    if (what == ASK_PROOF && ie_profile_kind_of(p) == IE_PROFILE_LAB) {
        ie_profile_unref(p);
        say("This profile stands for all colours, so there is nothing to proof.");
        return true;
    }
    ie_profile_unref(to->file);
    to->file = p;
    to->id = FROM_FILE;
    if (what == ASK_PROOF) g.ink_version++;
    return false;
}

/* ---- parts of the dialogs ---- */

/* A list of profiles. `rgb` and `print` say which of the built-in ones. */
static bool profile_combo(const char *label, pick *p, bool rgb, bool print, int ask, SDL_Window *win) {
    bool changed = false;
    if (!ImGui::BeginCombo(label, p->id == FROM_FILE ? ie_profile_name(p->file) : NAMES[p->id],
                           ImGuiComboFlags_HeightLarge)) {
        if (p->id != FROM_FILE) ImGui::SetItemTooltip("%s", ABOUT[p->id]);
        return false;
    }
    for (int i = 0; i < IE_PROFILE_ID_COUNT; i++) {
        if (is_rgb(i) ? !rgb : !print || (i == IE_PROFILE_LAB_D50 && ask == ASK_PROOF)) continue;
        if (ImGui::Selectable(NAMES[i], p->id == i)) {
            changed = p->id != i;
            p->id = i;
        }
        ImGui::SetItemTooltip("%s", ABOUT[i]);
    }
    if (p->file && ImGui::Selectable(ie_profile_name(p->file), p->id == FROM_FILE)) {
        changed = p->id != FROM_FILE;
        p->id = FROM_FILE;
    }
#if !defined(IE_MOBILE)
    ImGui::Separator();
    if (ImGui::Selectable("From a file...")) ask_profile(win, ask);
    ImGui::SetItemTooltip("An ICC profile (.icc or .icm), for instance from your print shop");
#else
    (void)win;
#endif
    ImGui::EndCombo();
    return changed;
}

static bool intent_combo(const char *label, int *intent) {
    static const struct {
        const char *name, *help;
    } INTENTS[IE_INTENT_COUNT] = {
        { "Perceptual", "All colours move a little, so that the steps between them stay. For photographs." },
        { "Relative colorimetric", "Colours that fit stay exact, others become the nearest one. The usual choice." },
        { "Saturation", "Strong colours stay strong, even if they are not right. For charts." },
        { "Absolute colorimetric", "As relative, but the tint of the paper shows too." }
    };
    bool changed = false;
    if (ImGui::BeginCombo(label, INTENTS[*intent].name)) {
        for (int i = 0; i < IE_INTENT_COUNT; i++) {
            if (ImGui::Selectable(INTENTS[i].name, *intent == i)) {
                changed = *intent != i;
                *intent = i;
            }
            ImGui::SetItemTooltip("%s", INTENTS[i].help);
        }
        ImGui::EndCombo();
    } else
        ImGui::SetItemTooltip("What happens to colours that do not fit.\n%s", INTENTS[*intent].help);
    return changed;
}

static bool black_box(bool *on) {
    const bool changed = ImGui::Checkbox("Match the darkest black", on);
    ImGui::SetItemTooltip("Black point compensation: keeps detail in the shadows when black ink is not quite black");
    return changed;
}

static bool begin_dialog(const char *name, bool *wanted) {
    if (*wanted) {
        ImGui::OpenPopup(name);
        *wanted = false;
    }
    const float em = ImGui::GetFontSize(), wide = ImGui::GetMainViewport()->WorkSize.x - theme_gap() * 2;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(name, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return false;
    ImGui::PushTextWrapPos(SDL_min(wide, em * 32));
    ImGui::PushItemWidth(SDL_min(wide * 0.6f, em * 20));
    return true;
}
/* The two buttons at the end; true for the first. */
static bool end_dialog(const char *yes, bool can) {
    const float em = ImGui::GetFontSize();
    ImGui::PopItemWidth();
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::BeginDisabled(!can || SDL_GetAtomicInt(&g.asking) != ASK_NOTHING);
    const bool go = theme_primary(yes, ImVec2(em * 7, 0));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (go || ImGui::Button("Cancel", ImVec2(em * 7, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return go;
}

/* ---- the document's profile ---- */

void colour_ui_image_items(const ie_doc *d) {
    if (ImGui::MenuItem("Colour profile...")) g.want_profile = true;
    ImGui::SetItemTooltip("Now: %s", ie_profile_name(ie_doc_profile(d)));
}

/* What went wrong or was done. */
static const char *profile_dialog(SDL_Window *win, ie_doc *d, bool *failed) {
    static const char *const HOW[] = { "Convert", "Assign" };
    if (!begin_dialog("Colour profile", &g.want_profile)) return NULL;
    ImGui::Text("This document: %s", ie_profile_name(ie_doc_profile(d)));
    ImGui::Spacing();
    int how = g.assign;
    if (theme_segments("##how", HOW, 2, &how, 0)) g.assign = how == 1;
    ImGui::TextDisabled(
        "%s", g.assign ? "The numbers stay, and the picture looks different. For files that lost their profile."
                       : "The picture keeps its look, and the numbers change to fit.");
    profile_combo("To", &g.target, true, false, ASK_TARGET, win);
    if (!g.assign) {
        intent_combo("Colours that do not fit", &g.intent);
        black_box(&g.black_point);
    }
    if (g.target.id == IE_PROFILE_PROPHOTO && ie_doc_format(d) == IE_FMT_RGBA8)
        ImGui::TextWrapped("With 8 bits, gradients will show steps in this profile. Image > Colour depth gives more.");
    if (!end_dialog(g.assign ? "Assign" : "Convert", true)) return NULL;
    ie_doc_commit_preview(d, NULL);
    ie_profile *p = profile_of(&g.target);
    const bool ok = g.assign ? ie_doc_assign_profile(d, p)
                             : ie_doc_convert_profile(d, p, (ie_intent)g.intent, g.black_point);
    ie_profile_unref(p);
    *failed = !ok;
    if (ok)
        SDL_snprintf(g.message, sizeof g.message, "The document's colours are now %s. Undo goes back.",
                     ie_profile_name(ie_doc_profile(d)));
    else
        say("There is not enough memory to change the colours of this image.");
    return g.message;
}

/* ---- how it is shown ---- */

void colour_ui_view_items(void) {
    ImGui::MenuItem("Soft proof and exposure", NULL, &g.proof_open);
    ImGui::SetItemTooltip("See what a print will look like, or look into the lights and shadows of a 32-bit image");
}

static void proof_window(SDL_Window *win) {
    if (!g.proof_open) return;
    const float em = ImGui::GetFontSize();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y - em * 4),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 1));
    if (ImGui::Begin("Soft proof and exposure", &g.proof_open,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoCollapse)) {
        ImGui::PushItemWidth(SDL_min(vp->WorkSize.x * 0.5f, em * 18));
        ImGui::SliderFloat("Exposure", &g.exposure, -8, 8, "%+.1f stops");
        ImGui::SetItemTooltip("Only for looking: the picture does not change.\nOne stop is twice as much light.");
        ImGui::SameLine();
        ImGui::BeginDisabled(g.exposure == 0);
        if (ImGui::Button("0")) g.exposure = 0;
        ImGui::EndDisabled();
        if (ImGui::Checkbox("Show it as it will print", &g.proofing)) g.ink_version++;
        ImGui::BeginDisabled(!g.proofing);
        if (profile_combo("Printer and paper", &g.proof, false, true, ASK_PROOF, win)) g.ink_version++;
        intent_combo("Colours that do not fit", &g.proof_intent);
        black_box(&g.proof_black);
        ImGui::Checkbox("Mark what cannot be printed in grey", &g.warn);
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
    }
    ImGui::End();
}

static void show_as_chosen(SDL_Window *win, ie_doc *d) {
    static unsigned proof_version;
    if (proof_version != g.ink_version) {
        proof_version = g.ink_version;
        ie_profile_unref(g.proof_now);
        g.proof_now = g.proofing ? profile_of(&g.proof) : NULL;
    }
    if (!settings()->screen_profile) {
        ie_profile_unref(g.monitor);
        g.monitor = NULL;
        g.monitor_known = false;
    } else if (!g.monitor_known) {
        size_t n = 0;
        void *icc = SDL_GetWindowICCProfile(win, &n);
        ie_profile_unref(g.monitor);
        g.monitor = icc ? ie_profile_from_bytes(icc, n) : NULL;
        SDL_free(icc);
        g.monitor_known = true;
    }
    ie_look l;
    SDL_zero(l);
    l.exposure = SDL_fabsf(g.exposure) < 0.05f ? 0 : g.exposure;
    l.proof = g.proof_now;
    l.intent = (ie_intent)g.proof_intent;
    l.black_point = g.proof_black;
    l.gamut_warning = g.warn;
    l.monitor = g.monitor;
    ie_doc_set_look(d, &l); /* does nothing when it is the same */
}

colour_ui_view colour_ui_get_view(void) { return { g.exposure, g.proofing }; }

void colour_ui_set_view(const colour_ui_view *v) {
    const colour_ui_view plain = { 0, false };
    if (!v) v = &plain;
    g.exposure = v->exposure;
    if (g.proofing != v->proofing) g.ink_version++;
    g.proofing = v->proofing;
}

void colour_ui_doc_closes(const ie_doc *d) {
    if (g.print_doc == d) g.print_doc = NULL;
}

void colour_ui_event(const SDL_Event *e) {
    if (e->type == SDL_EVENT_WINDOW_ICCPROF_CHANGED || e->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED)
        g.monitor_known = false;
}

void colour_ui_describe(const ie_doc *d, char *out, size_t cap) {
    const ie_look *l = ie_doc_look(d);
    const ie_profile *p = ie_doc_profile(d);
    out[0] = 0;
    if (p) SDL_snprintf(out, cap, "   %s", ie_profile_name(p));
    const size_t n = SDL_strlen(out);
    if (l->proof)
        SDL_snprintf(out + n, cap - n, "   Soft proof");
    else if (l->exposure != 0)
        SDL_snprintf(out + n, cap - n, "   %+.1f stops", (double)l->exposure);
}

/* ---- files for print ---- */

void colour_ui_open_print(void) { g.want_print = true; }

static void print_dialog(SDL_Window *win, ie_doc *d, const char *path) {
    if (!begin_dialog("Export for print", &g.want_print)) return;
    ImGui::TextUnformatted("Makes a flat TIFF file in the colours of a printing press. Your document stays as it is.");
    ImGui::Spacing();
    profile_combo("Printer and paper", &g.print, true, true, ASK_PRINT, win);
    intent_combo("Colours that do not fit", &g.print_intent);
    black_box(&g.print_black);
    ImGui::TextDisabled("Ask the print shop which profile it wants. View > Soft proof and exposure shows the result.");
    const char *name = path ? app_basename(path) : "Untitled";
    const char *dot = SDL_strrchr(name, '.');
    char start[1100];
    SDL_snprintf(start, sizeof start, "%.*s for print.tif", dot ? (int)SDL_min(dot - name, (ptrdiff_t)900) : 900, name);
    (void)d;
#if !defined(IE_MOBILE)
    static const SDL_DialogFileFilter TIFF[] = { { "TIFF image (*.tif)", "tif;tiff" } };
    if (end_dialog("Export...", true) && SDL_CompareAndSwapAtomicInt(&g.asking, ASK_NOTHING, ASK_SAVE)) {
        g.print_doc = d;
        SDL_ShowSaveFileDialog(answered, NULL, win, TIFF, 1, start);
    }
#else
    (void)end_dialog("Export...", false);
#endif
}

static const char *print_write(bool *failed) {
    if (!g.save_path) return NULL;
    if (--g.save_wait > 0) return "Exporting for print...";
    char *path = g.save_path, *full = NULL;
    ie_doc *d = g.print_doc;
    g.save_path = NULL;
    g.print_doc = NULL;
    if (!d) {
        SDL_free(path);
        say("The image was closed before it could be exported for print.");
        *failed = true;
        return g.message;
    }
    const char *dot = SDL_strrchr(app_basename(path), '.');
    const bool named = dot && (!SDL_strcasecmp(dot, ".tif") || !SDL_strcasecmp(dot, ".tiff"));
    if (!named && SDL_asprintf(&full, "%s.tif", path) < 0) full = NULL;
    const char *to = named ? path : full;
    ie_doc *shot = NULL, *from = d;
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE) from = shot = ie_doc_view_snapshot(d);
    ie_profile *p = profile_of(&g.print);
    ie_buf b;
    SDL_zero(b);
    char err[400] = "Out of memory.";
    const bool ok = to && from &&
                    (named || !app_file_exists(to) ||
                     (SDL_strlcpy(err, "A file with this name and .tif at its end exists already. Choose another name.",
                                  sizeof err),
                      false)) &&
                    ie_io_encode_print(from, p, (ie_intent)g.print_intent, g.print_black, &b, err, sizeof err) &&
                    app_write_file(to, b.data, b.len, err, sizeof err);
    if (ok)
        SDL_snprintf(g.message, sizeof g.message, "Exported %s in %s", app_basename(to), ie_profile_name(p));
    else
        say(err);
    *failed = !ok;
    ie_buf_free(&b);
    ie_profile_unref(p);
    ie_doc_free(shot);
    SDL_free(path);
    SDL_free(full);
    return g.message;
}

/* ---- every frame ---- */

const char *colour_ui_frame(SDL_Window *win, ie_doc *d, const char *path, bool *failed) {
    *failed = false;
    const char *text = NULL;
    if (take_answer()) {
        *failed = true;
        text = g.message;
    }
    proof_window(win);
    show_as_chosen(win, d);
    if (const char *t = profile_dialog(win, d, failed)) text = t;
    print_dialog(win, d, path);
    if (const char *t = print_write(failed)) text = t;
    return text;
}

static void drop_converters(void) {
    for (int i = 0; i < 2; i++) {
        ie_convert_free(g.from_rgb[i]);
        ie_convert_free(g.to_rgb[i]);
        g.from_rgb[i] = g.to_rgb[i] = NULL;
    }
}

void colour_ui_quit(void) {
    drop_converters();
    ie_profile_unref(g.target.file);
    ie_profile_unref(g.proof.file);
    ie_profile_unref(g.print.file);
    ie_profile_unref(g.proof_now);
    ie_profile_unref(g.monitor);
    SDL_free(g.save_path);
    g.target.file = g.proof.file = g.print.file = g.proof_now = g.monitor = NULL;
    g.save_path = NULL;
}

/* ---- a single colour ---- */

unsigned colour_ui_ink_version(void) { return g.ink_version; }

/* The converters for the paper that is proofed, or else the usual one. */
static bool converters(int i) {
    if (g.made_for != g.ink_version) drop_converters();
    g.made_for = g.ink_version;
    if (g.from_rgb[i] && g.to_rgb[i]) return true;
    ie_profile *p = i                                                    ? ie_profile_builtin(IE_PROFILE_LAB_D50)
                    : ie_profile_kind_of(g.proof_now) == IE_PROFILE_CMYK ? ie_profile_ref(g.proof_now)
                                                                         : ie_profile_builtin(IE_PROFILE_CMYK_EUROPE);
    const ie_intent how = i ? IE_INTENT_RELATIVE : (ie_intent)g.proof_intent;
    if (p) {
        g.from_rgb[i] = ie_convert_new(NULL, IE_FMT_RGBA16, p, IE_FMT_RGBA16, how, true);
        g.to_rgb[i] = ie_convert_new(p, IE_FMT_RGBA16, NULL, IE_FMT_RGBA16, IE_INTENT_RELATIVE, true);
    }
    ie_profile_unref(p);
    return g.from_rgb[i] && g.to_rgb[i];
}

static uint16_t to16(float v) { return (uint16_t)(SDL_clamp(v, 0.0f, 1.0f) * 65535 + 0.5f); }

/* a and b have their zero at 32896 and steps of 1/257. */
void colour_ui_from_rgb(ie_profile_kind kind, const float rgb[3], float v[4]) {
    const int lab = kind == IE_PROFILE_LAB;
    const uint16_t in[4] = { to16(rgb[0]), to16(rgb[1]), to16(rgb[2]), 65535 };
    uint16_t o[4] = { 0, 0, 0, 0 };
    if (converters(lab)) ie_convert_row(g.from_rgb[lab], o, in, 1);
    for (int i = 0; i < 4; i++) v[i] = lab && i ? (float)o[i] / 257 - 128 : (float)o[i] / 655.35f;
}

void colour_ui_to_rgb(ie_profile_kind kind, const float v[4], float rgb[3]) {
    const int lab = kind == IE_PROFILE_LAB;
    uint16_t in[4], o[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 4; i++) in[i] = to16(lab && i ? (v[i] + 128) / 255 : v[i] / 100);
    if (converters(lab)) ie_convert_row(g.to_rgb[lab], o, in, 1);
    for (int i = 0; i < 3; i++) rgb[i] = (float)o[i] / 65535;
}
