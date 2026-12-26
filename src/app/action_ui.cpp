/* SPDX-License-Identifier: MIT */
#include "action_ui.h"
#include "batch_job.h"
#include "files.h"
#include "theme.h"

#include "imgui.h"

enum { NAME_MAX_LEN = 80, MAX_FILES = 10000 };
enum Picked { PICKED_FILES, PICKED_FOLDER, PICKED_OUTPUT };

static const struct {
    const char *name, *ext;
} FORMATS[] = { { "Same as the original", NULL },
                { "PNG", ".png" },
                { "JPEG", ".jpg" },
                { "WebP", ".webp" },
                { "TIFF", ".tif" },
                { "BMP", ".bmp" },
                { "Photoshop (PSD)", ".psd" },
                { "OpenRaster", ".ora" } };
/* What "Add folder" takes. */
static const char *const PICTURES[] = { "png", "jpg", "jpeg", "bmp", "tga", "webp", "tif", "tiff", "gif", "psd",
                                        "psb", "ora", "svg",  "exr", "hdr", "dng",  "cr2", "nef",  "arw" };

static struct {
    SDL_Window *win;
    char folder[1100]; /* of the saved actions, with a separator at the end */
    Uint32 wake;
    bool show_actions, show_batch;

    char **names; /* saved actions, without ".ini" */
    int name_count;
    bool listed;
    char chosen[NAME_MAX_LEN];
    ie_action *shown; /* the chosen one */
    char delete_armed[NAME_MAX_LEN];
    char new_name[NAME_MAX_LEN];
    char message[400];

    ie_recorder *recorder;
    ie_doc *recording; /* only compared, never used: it may be gone */

    ie_action *playing;
    ie_doc *play_on;
    int play_at;
    uint64_t play_mark;

    /* the batch */
    char **files;
    int file_count, file_cap;
    char output[1100];
    char batch_action[NAME_MAX_LEN]; /* "" = none */
    int format, longest;
    bool shrink, skip, overwrite, confirm;
    batch_job *job;
    char report[16384];

    SDL_Mutex *lock; /* for what the file dialogs hand over */
    char **inbox;
    int inbox_count;
    Picked inbox_kind;
    bool asking;

    ImVec4 rect[3]; /* where the windows are, x0 y0 x1 y1 */
} g;

enum { RECT_ACTIONS, RECT_BATCH, RECT_REMINDER };
/* Of the window that is open for drawing. */
static void keep_rect(int i) {
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    g.rect[i] = ImVec4(at.x, at.y, at.x + size.x, at.y + size.y);
}

/* ---- saved actions ---- */

static void action_path(const char *name, char *out, size_t cap) { SDL_snprintf(out, cap, "%s%s.ini", g.folder, name); }

static int by_name(const void *a, const void *b) {
    return SDL_strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

static void list_actions(void) {
    for (int i = 0; i < g.name_count; i++) SDL_free(g.names[i]);
    SDL_free(g.names);
    g.names = NULL;
    g.name_count = 0;
    g.listed = true;
    int n = 0;
    char **found = SDL_GlobDirectory(g.folder, "*.ini", SDL_GLOB_CASEINSENSITIVE, &n);
    g.names = found ? (char **)SDL_calloc((size_t)n + 1, sizeof *g.names) : NULL;
    for (int i = 0; g.names && i < n; i++) {
        const size_t len = SDL_strlen(found[i]);
        if (len <= 4 || len - 4 >= NAME_MAX_LEN) continue;
        char *name = SDL_strndup(found[i], len - 4);
        if (name) g.names[g.name_count++] = name;
    }
    SDL_free(found);
    if (g.name_count) SDL_qsort(g.names, (size_t)g.name_count, sizeof *g.names, by_name);
}

/* The text of a saved action, SDL_free'd by the caller. */
static char *action_text(const char *name, size_t *len, char *err, size_t errlen) {
    char path[1300];
    action_path(name, path, sizeof path);
    return (char *)app_read_file(path, len, err, errlen);
}

static void choose(const char *name) {
    SDL_strlcpy(g.chosen, name, sizeof g.chosen);
    ie_action_free(g.shown);
    g.shown = NULL;
    g.message[0] = 0;
    g.delete_armed[0] = 0;
    if (!g.chosen[0]) return;
    size_t len = 0;
    char *text = action_text(g.chosen, &len, g.message, sizeof g.message);
    if (text) g.shown = ie_action_read(text, len, g.message, sizeof g.message);
    SDL_free(text);
}

static bool save_action(const ie_action *a, const char *name) {
    char path[1300];
    action_path(name, path, sizeof path);
    ie_buf out;
    SDL_zero(out);
    SDL_CreateDirectory(g.folder);
    const bool ok = ie_action_write(a, &out) && app_write_file(path, out.data, out.len, g.message, sizeof g.message);
    ie_buf_free(&out);
    return ok;
}

/* A name that makes a file everywhere, and is not taken. */
static void free_name(const char *wanted, char *out, size_t cap) {
    char base[NAME_MAX_LEN - 8];
    size_t n = 0;
    for (const char *p = wanted; *p && n < sizeof base - 1; p++)
        base[n++] = SDL_strchr("<>:\"/\\|?*[]", *p) || (unsigned char)*p < 32 ? '-' : *p;
    while (n && (base[n - 1] == ' ' || base[n - 1] == '.')) n--;
    base[n] = 0;
    if (!base[0]) SDL_strlcpy(base, "Action", sizeof base);
    char path[1300];
    for (int k = 1;; k++) {
        if (k == 1)
            SDL_strlcpy(out, base, cap);
        else
            SDL_snprintf(out, cap, "%s %d", base, k);
        action_path(out, path, sizeof path);
        if (!app_file_exists(path)) return;
    }
}

/* ---- recording and playing ---- */

static void stop_recording(void) {
    char which[160] = "";
    for (int i = 0; i < ie_record_count(g.recorder); i++)
        if (!ie_record_can_replay(g.recorder, i)) {
            if (which[0]) SDL_strlcat(which, ", ", sizeof which);
            SDL_strlcat(which, ie_record_title(g.recorder, i), sizeof which);
        }
    int left_out = 0;
    ie_action *a = ie_record_stop(g.recorder, &left_out);
    g.recorder = NULL;
    g.recording = NULL;
    if (!a) {
        SDL_strlcpy(g.message, "Out of memory: the action was not saved.", sizeof g.message);
        return;
    }
    if (!ie_action_count(a)) {
        SDL_strlcpy(g.message,
                    left_out ? "Nothing was saved: none of those changes can be replayed." : "Nothing was recorded.",
                    sizeof g.message);
    } else {
        char name[NAME_MAX_LEN];
        free_name(g.new_name, name, sizeof name);
        if (save_action(a, name)) {
            list_actions();
            choose(name);
            g.new_name[0] = 0;
            if (left_out)
                SDL_snprintf(g.message, sizeof g.message,
                             "Saved, without what cannot be replayed: %s. Try it on one picture before a batch.",
                             which);
        }
    }
    ie_action_free(a);
}

static void stop_playing(void) {
    ie_action_free(g.playing);
    g.playing = NULL;
    g.play_on = NULL;
}

bool action_ui_playing(void) { return g.playing != NULL; }

/* One step a frame, so that the window keeps up between steps. */
static void play_frame(ie_doc *d, const char **status) {
    static char line[200];
    if (d != g.play_on) { /* the picture was closed */
        stop_playing();
        return;
    }
    const ImVec2 mid = ImGui::GetMainViewport()->GetCenter();
    if (!ImGui::IsPopupOpen("Playing the action")) ImGui::OpenPopup("Playing the action");
    ImGui::SetNextWindowPos(mid, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Playing the action", NULL,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    const int n = ie_action_count(g.playing);
    ImGui::Text("Step %d of %d: %s", g.play_at + 1 < n ? g.play_at + 1 : n, n, ie_action_title(g.playing, g.play_at));
    ImGui::ProgressBar(n ? (float)g.play_at / (float)n : 1.0f, ImVec2(ImGui::GetFontSize() * 18.0f, 0), "");
    bool done = false;
    if (ImGui::Button("Stop") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ie_action_revert(d, g.play_mark);
        *status = "The action was stopped and taken back.";
        done = true;
    } else if (!ImGui::IsWindowAppearing()) {
        char err[300];
        if (g.play_at < n && !ie_action_step(g.playing, g.play_at, d, err, sizeof err)) {
            ie_action_revert(d, g.play_mark);
            SDL_strlcpy(g.message, err, sizeof g.message);
            g.show_actions = true;
            done = true;
        } else if (++g.play_at >= n) {
            ie_action_group(d, g.play_mark, "Play action");
            SDL_snprintf(line, sizeof line, "Played %d step%s. One undo takes them all back.", n, n == 1 ? "" : "s");
            *status = line;
            done = true;
        }
    }
    if (done) {
        ImGui::CloseCurrentPopup();
        stop_playing();
    }
    ImGui::EndPopup();
}

/* ---- the window for actions ---- */

static void actions_window(ie_doc *d, void (*settle)(void *), void *user) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(em * 26.0f, em * 30.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Actions", &g.show_actions, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    keep_rect(RECT_ACTIONS);
    if (!g.listed) list_actions();
    if (g.recorder) {
        const bool here = d == g.recording;
        ImGui::TextWrapped(here ? "Recording. Every edit of this picture becomes a step, and Undo takes one out."
                                : "Recording another picture. Go back to it to add steps.");
        if (theme_primary("Stop and save", ImVec2(em * 9.0f, 0))) {
            if (here) settle(user);
            stop_recording();
        }
        ImGui::SameLine();
        if (ImGui::Button("Throw away") && g.recorder) {
            ie_action_free(ie_record_stop(g.recorder, NULL));
            g.recorder = NULL;
            g.recording = NULL;
        }
        ImGui::SetNextItemWidth(em * 14.0f);
        ImGui::InputTextWithHint("Name", "Action", g.new_name, sizeof g.new_name);
        for (int i = 0; g.recorder && i < ie_record_count(g.recorder); i++) {
            if (ie_record_can_replay(g.recorder, i))
                ImGui::Text("%d. %s", i + 1, ie_record_title(g.recorder, i));
            else
                ImGui::TextDisabled("%d. %s (cannot be replayed, left out)", i + 1, ie_record_title(g.recorder, i));
        }
    } else {
        if (theme_primary("Record a new action", ImVec2(em * 12.0f, 0))) {
            settle(user);
            g.recorder = ie_record_start(d);
            g.recording = g.recorder ? d : NULL;
            g.message[0] = 0;
        }
        ImGui::SetItemTooltip("Brush strokes, text, shapes, pasting and AI results cannot be replayed");
        ImGui::SeparatorText("Saved");
        if (!g.name_count) ImGui::TextDisabled("No actions yet.");
        for (int i = 0; i < g.name_count; i++)
            if (ImGui::Selectable(g.names[i], !SDL_strcmp(g.chosen, g.names[i]))) choose(g.names[i]);
        if (g.chosen[0]) {
            ImGui::SeparatorText(g.chosen);
            ImGui::BeginDisabled(!g.shown || !ie_action_count(g.shown));
            if (ImGui::Button("Play on this picture")) {
                settle(user);
                size_t len = 0;
                char *text = action_text(g.chosen, &len, g.message, sizeof g.message);
                g.playing = text ? ie_action_read(text, len, g.message, sizeof g.message) : NULL;
                SDL_free(text);
                if (g.playing) {
                    g.play_on = d;
                    g.play_at = 0;
                    g.play_mark = ie_action_mark(d);
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool armed = !SDL_strcmp(g.delete_armed, g.chosen);
            if (ImGui::Button(armed ? "Press again to delete" : "Delete")) {
                if (armed) {
                    char path[1300];
                    action_path(g.chosen, path, sizeof path);
                    SDL_RemovePath(path);
                    list_actions();
                    choose("");
                } else
                    SDL_strlcpy(g.delete_armed, g.chosen, sizeof g.delete_armed);
            }
            int remove = -1;
            for (int i = 0; i < ie_action_count(g.shown); i++) {
                ImGui::PushID(i);
                if (ImGui::SmallButton("x")) remove = i;
                ImGui::SetItemTooltip("Take this step out");
                ImGui::SameLine();
                ImGui::Text("%d. %s", i + 1, ie_action_title(g.shown, i));
                ImGui::PopID();
            }
            if (remove >= 0) {
                ie_action_remove(g.shown, remove);
                save_action(g.shown, g.chosen);
            }
        }
        ImGui::Spacing();
        if (ImGui::SmallButton("Open the folder of actions")) {
            SDL_CreateDirectory(g.folder);
            char url[1200];
            SDL_snprintf(url, sizeof url, "file://%s%s", g.folder[0] == '/' ? "" : "/", g.folder);
            SDL_OpenURL(url);
        }
        ImGui::SetItemTooltip("Each action is an INI file that you can edit or share");
    }
    if (g.message[0]) ImGui::TextWrapped("%s", g.message);
    ImGui::End();
}

/* ---- the window for batches ---- */

static void SDLCALL picked(void *user, const char *const *files, int filter) {
    (void)filter;
    int n = 0;
    while (files && files[n]) n++;
    SDL_LockMutex(g.lock);
    g.inbox = n ? (char **)SDL_calloc((size_t)n, sizeof *g.inbox) : NULL;
    g.inbox_count = 0;
    for (int i = 0; g.inbox && i < n; i++)
        if ((g.inbox[g.inbox_count] = SDL_strdup(files[i])) != NULL) g.inbox_count++;
    g.inbox_kind = (Picked)(intptr_t)user;
    g.asking = false;
    SDL_UnlockMutex(g.lock);
    SDL_Event e;
    SDL_zero(e);
    e.type = g.wake;
    SDL_PushEvent(&e);
}

static void ask(Picked what) {
    g.asking = true;
    if (what == PICKED_FILES)
        SDL_ShowOpenFileDialog(picked, (void *)(intptr_t)what, g.win, NULL, 0, NULL, true);
    else
        SDL_ShowOpenFolderDialog(picked, (void *)(intptr_t)what, g.win, NULL, false);
}

static void add_file(const char *path) {
    for (int i = 0; i < g.file_count; i++)
        if (!SDL_strcmp(g.files[i], path)) return;
    if (g.file_count == MAX_FILES) return;
    if (g.file_count == g.file_cap) {
        const int cap = g.file_cap ? g.file_cap * 2 : 64;
        char **f = (char **)SDL_realloc(g.files, (size_t)cap * sizeof *f);
        if (!f) return;
        g.files = f;
        g.file_cap = cap;
    }
    if ((g.files[g.file_count] = SDL_strdup(path)) != NULL) g.file_count++;
}

/* The pictures in a folder, without those in folders inside it. */
static void add_folder(const char *folder) {
    int n = 0;
    char **found = SDL_GlobDirectory(folder, NULL, 0, &n);
    const size_t len = SDL_strlen(folder);
    const bool slash = len && (folder[len - 1] == '/' || folder[len - 1] == '\\');
    if (found && n > 1) SDL_qsort(found, (size_t)n, sizeof *found, by_name);
    for (int i = 0; found && i < n; i++) {
        const char *dot = SDL_strrchr(found[i], '.');
        if (!dot || SDL_strchr(found[i], '/') || SDL_strchr(found[i], '\\')) continue;
        for (size_t k = 0; k < SDL_arraysize(PICTURES); k++)
            if (!SDL_strcasecmp(dot + 1, PICTURES[k])) {
                char *path = NULL;
                if (SDL_asprintf(&path, "%s%s%s", folder, slash ? "" : "/", found[i]) >= 0 && path) add_file(path);
                SDL_free(path);
                break;
            }
    }
    SDL_free(found);
}

static void take_picked(void) {
    SDL_LockMutex(g.lock);
    for (int i = 0; i < g.inbox_count; i++) {
        if (g.inbox_kind == PICKED_FILES)
            add_file(g.inbox[i]);
        else if (g.inbox_kind == PICKED_FOLDER)
            add_folder(g.inbox[i]);
        else
            SDL_strlcpy(g.output, g.inbox[i], sizeof g.output);
        SDL_free(g.inbox[i]);
    }
    SDL_free(g.inbox);
    g.inbox = NULL;
    g.inbox_count = 0;
    SDL_UnlockMutex(g.lock);
}

static void start_batch(void) {
    batch_job_free(g.job);
    g.job = NULL;
    g.report[0] = 0;
    size_t len = 0;
    char err[300] = "";
    char *text = g.batch_action[0] ? action_text(g.batch_action, &len, err, sizeof err) : NULL;
    if (!g.batch_action[0] || text) {
        batch_desc d;
        SDL_zero(d);
        d.files = g.files;
        d.count = g.file_count;
        d.action = text;
        d.folder = g.output;
        d.ext = FORMATS[g.format].ext;
        d.longest = g.shrink ? g.longest : 0;
        d.skip = g.skip;
        d.overwrite = g.overwrite;
        d.wake = g.wake;
        g.job = batch_job_start(&d, err, sizeof err);
    }
    if (!g.job) SDL_strlcpy(g.report, err, sizeof g.report);
    SDL_free(text);
}

static void batch_window(void) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(em * 32.0f, em * 34.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Batch process", &g.show_batch, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    keep_rect(RECT_BATCH);
    if (!g.listed) list_actions();
    batch_state s;
    SDL_zero(s);
    if (g.job) s = batch_job_state(g.job);
    ImGui::BeginDisabled(s.running);

    ImGui::BeginDisabled(g.asking);
    if (ImGui::Button("Add files...")) ask(PICKED_FILES);
    ImGui::SameLine();
    if (ImGui::Button("Add folder...")) ask(PICKED_FOLDER);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        for (int i = 0; i < g.file_count; i++) SDL_free(g.files[i]);
        g.file_count = 0;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%d file%s", g.file_count, g.file_count == 1 ? "" : "s");
    if (ImGui::BeginChild("files", ImVec2(0, em * 7.0f), ImGuiChildFlags_Borders)) {
        ImGuiListClipper clip;
        clip.Begin(g.file_count);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                ImGui::TextUnformatted(app_basename(g.files[i]));
                ImGui::SetItemTooltip("%s", g.files[i]);
            }
    }
    ImGui::EndChild();

    ImGui::PushItemWidth(em * 16.0f);
    if (ImGui::BeginCombo("Action", g.batch_action[0] ? g.batch_action : "None, only convert")) {
        if (ImGui::Selectable("None, only convert", !g.batch_action[0])) g.batch_action[0] = 0;
        for (int i = 0; i < g.name_count; i++)
            if (ImGui::Selectable(g.names[i], !SDL_strcmp(g.batch_action, g.names[i])))
                SDL_strlcpy(g.batch_action, g.names[i], sizeof g.batch_action);
        ImGui::EndCombo();
    }
    ImGui::Checkbox("Shrink large pictures", &g.shrink);
    if (g.shrink) {
        ImGui::InputInt("Longest side, pixels", &g.longest, 0);
        g.longest = SDL_clamp(g.longest, 16, IE_DOC_MAX_SIDE);
    }
    ImGui::BeginDisabled(g.overwrite);
    if (ImGui::BeginCombo("Format", FORMATS[g.format].name)) {
        for (int i = 0; i < (int)SDL_arraysize(FORMATS); i++)
            if (ImGui::Selectable(FORMATS[i].name, i == g.format)) g.format = i;
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(g.asking);
    if (ImGui::Button("Choose folder...")) ask(PICKED_OUTPUT);
    ImGui::EndDisabled();
    if (g.output[0]) {
        ImGui::SameLine();
        if (ImGui::Button("Use the usual one")) g.output[0] = 0;
        ImGui::TextWrapped("Results go to %s", g.output);
    } else
        ImGui::TextWrapped("Results go to a folder \"" BATCH_SUBFOLDER "\" next to the originals.");
    int existing = g.skip ? 1 : 0;
    if (ImGui::Combo("If a result is there", &existing, "Add a number\0Skip the file\0")) g.skip = existing == 1;
    ImGui::EndDisabled();
    ImGui::PopItemWidth();
    ImGui::Checkbox("Overwrite the original files", &g.overwrite);
    if (g.overwrite)
        ImGui::TextWrapped("The originals are replaced, in their own formats, and cannot be brought back.");

    ImGui::BeginDisabled(!g.file_count);
    if (theme_primary("Start", ImVec2(em * 7.0f, 0))) {
        if (g.overwrite)
            g.confirm = true;
        else
            start_batch();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    if (g.confirm) ImGui::OpenPopup("Overwrite the originals?");
    g.confirm = false;
    if (ImGui::BeginPopupModal("Overwrite the originals?", NULL,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::Text("%d original file%s will be replaced.", g.file_count, g.file_count == 1 ? "" : "s");
        if (ImGui::Button("Replace them")) {
            start_batch();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (g.job) {
        s = batch_job_state(g.job);
        ImGui::Separator();
        char line[80];
        SDL_snprintf(line, sizeof line, "%d of %d", s.done, s.total);
        ImGui::ProgressBar(s.total ? (float)s.done / (float)s.total : 0, ImVec2(-1, 0), line);
        ImGui::Text("%s: %d written, %d skipped, %d failed", s.running ? "Working" : "Finished", s.written, s.skipped,
                    s.failed);
        if (s.running && ImGui::Button("Cancel")) batch_job_cancel(g.job);
        batch_job_report(g.job, g.report, sizeof g.report);
    }
    if (g.report[0]) ImGui::TextWrapped("%s", g.report);
    ImGui::End();
}

/* ---- the whole ---- */

void action_ui_open(SDL_Window *win, const char *settings_folder) {
    g.win = win;
    SDL_snprintf(g.folder, sizeof g.folder, "%sactions/", settings_folder);
    g.lock = SDL_CreateMutex();
    g.wake = SDL_RegisterEvents(1);
    g.longest = 2048;
}

void action_ui_close(void) {
    batch_job_free(g.job);
    g.job = NULL;
    stop_playing();
    if (g.recorder) ie_action_free(ie_record_stop(g.recorder, NULL));
    g.recorder = NULL;
}

void action_ui_show_actions(void) {
    g.show_actions = true;
    g.listed = false;
    ImGui::SetWindowFocus("Actions");
}
void action_ui_show_batch(void) {
    g.show_batch = true;
    g.listed = false;
    ImGui::SetWindowFocus("Batch process");
}

bool action_ui_covers(float x, float y) {
    for (const ImVec4 &r : g.rect)
        if (x >= r.x && y >= r.y && x < r.z && y < r.w) return true;
    return false;
}

bool action_ui_frame(ie_doc *d, void (*settle)(void *user), void *user, const char **status) {
    *status = NULL;
    take_picked();
    for (ImVec4 &r : g.rect) r = ImVec4(0, 0, 0, 0);
    if (g.show_actions) actions_window(d, settle, user);
    if (g.show_batch) batch_window();
    if (g.playing) play_frame(d, status);
    if (g.recorder && !g.show_actions) { /* a reminder that stays */
        const ImGuiViewport *v = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(v->GetCenter().x, v->Pos.y + v->Size.y - ImGui::GetFontSize() * 2.0f),
                                ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        if (ImGui::Begin("##recording", NULL,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
            keep_rect(RECT_REMINDER);
            if (ImGui::Button("Recording an action")) action_ui_show_actions();
        }
        ImGui::End();
    }
    return g.playing != NULL;
}
