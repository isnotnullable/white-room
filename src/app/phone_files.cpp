/* SPDX-License-Identifier: MIT */
#include "phone_files.h"

#include "files.h"
#include "imgui.h"
#include "mobile.h"
#include "theme.h"

typedef struct entry {
    char *name;
    SDL_Time time;
} entry;

static struct {
    SDL_Window *win;
    char docs[1024], out[1024]; /* folders end with a slash */
    Uint32 event;
    bool want_open, want_save;
    entry *list;
    int count, remove; /* index to delete, once confirmed */
    char name[256];
    const SDL_DialogFileFilter *types;
    const char *const *ext;
    int type_count, type;
} g;

static void answer(const char *path) {
    SDL_Event e;
    SDL_zero(e);
    e.type = g.event;
    e.user.data1 = path ? SDL_strdup(path) : NULL;
    SDL_PushEvent(&e);
}

void phone_files_init(SDL_Window *win) {
    g.win = win;
    char *pref = SDL_GetPrefPath(NULL, "White Room");
    const char *docs = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS), *base = pref ? pref : "";
#if defined(SDL_PLATFORM_IOS)
    /* The Files app shows this one. */
    if (docs) SDL_strlcpy(g.docs, docs, sizeof g.docs);
#else
    (void)docs;
#endif
    if (!g.docs[0]) SDL_snprintf(g.docs, sizeof g.docs, "%sdocuments/", base);
    SDL_snprintf(g.out, sizeof g.out, "%sexport/", base);
    SDL_CreateDirectory(g.docs);
    SDL_CreateDirectory(g.out);
    SDL_free(pref);
}

bool phone_files_is_export(const char *path) { return SDL_strncmp(path, g.out, SDL_strlen(g.out)) == 0; }

bool phone_files_export(const char *path) {
    static const char *const MIME[][2] = { { ".png", "image/png" },
                                           { ".jpg", "image/jpeg" },
                                           { ".webp", "image/webp" },
                                           { ".tif", "image/tiff" },
                                           { ".gif", "image/gif" },
                                           { ".bmp", "image/bmp" },
                                           { ".psd", "image/vnd.adobe.photoshop" },
                                           { ".ora", "image/openraster" } };
    const char *dot = SDL_strrchr(path, '.'), *mime = "application/octet-stream";
    for (size_t i = 0; dot && i < SDL_arraysize(MIME); i++)
        if (!SDL_strcasecmp(dot, MIME[i][0])) mime = MIME[i][1];
    return mobile_export(g.win, path, mime);
}

void phone_files_home(const char *path, bool (*taken)(void *user, const char *path), void *user, char *out,
                      size_t cap) {
    if (!SDL_strncmp(path, g.docs, SDL_strlen(g.docs))) {
        SDL_strlcpy(out, path, cap);
        return;
    }
    char stem[256];
    SDL_strlcpy(stem, app_basename(path), sizeof stem);
    char *dot = SDL_strrchr(stem, '.');
    const char *ext = dot ? app_basename(path) + (dot - stem) : "";
    if (dot) *dot = 0;
    SDL_snprintf(out, cap, "%s%s%s", g.docs, stem, ext);
    for (int i = 2; (app_file_exists(out) || taken(user, out)) && i < 1000; i++)
        SDL_snprintf(out, cap, "%s%s %d%s", g.docs, stem, i, ext);
}

/* ---- the list of documents ---- */

static int SDLCALL newest(const void *a, const void *b) {
    const SDL_Time x = ((const entry *)a)->time, y = ((const entry *)b)->time;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void clear(void) {
    for (int i = 0; i < g.count; i++) SDL_free(g.list[i].name);
    SDL_free(g.list);
    g.list = NULL;
    g.count = 0;
    g.remove = -1;
}

static void scan(void) {
    clear();
    int n = 0;
    char **names = SDL_GlobDirectory(g.docs, NULL, 0, &n);
    g.list = (entry *)SDL_calloc((size_t)SDL_max(n, 1), sizeof *g.list);
    for (int i = 0; names && g.list && i < n; i++) {
        char path[1400];
        SDL_PathInfo info;
        SDL_snprintf(path, sizeof path, "%s%s", g.docs, names[i]);
        if (names[i][0] == '.' || !SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) continue;
        const char *dot = SDL_strrchr(names[i], '.');
        if (dot && !SDL_strcmp(dot, ".tmp")) continue; /* left by a save that was cut off */
        entry *e = &g.list[g.count];
        if (!(e->name = SDL_strdup(names[i]))) break;
        e->time = info.modify_time;
        g.count++;
    }
    SDL_free(names);
    if (g.list) SDL_qsort(g.list, (size_t)g.count, sizeof *g.list, newest);
}

void phone_files_open(Uint32 event) {
    g.event = event;
    scan();
    g.want_open = true;
}

void phone_files_save(Uint32 event, const char *name, const SDL_DialogFileFilter *types, const char *const *ext,
                      int count) {
    g.event = event;
    g.types = types;
    g.ext = ext;
    g.type_count = count;
    g.type = 0;
    SDL_strlcpy(g.name, app_basename(name), sizeof g.name);
    char *dot = SDL_strrchr(g.name, '.');
    for (int i = 0; dot && i < count; i++)
        if (!SDL_strcasecmp(dot, ext[i])) {
            g.type = i;
            *dot = 0;
            break;
        }
    g.want_save = true;
}

/* A dialog as wide as a phone allows, in the middle of what is free. */
static bool begin(const char *title, float wide) {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize(), w = SDL_min(em * wide, vp->WorkSize.x - em);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, vp->WorkSize.y - em));
    return ImGui::BeginPopupModal(
        title, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
}

static void open_window(void) {
    if (!begin("Open", 26)) return;
    const ImVec2 full(-1, 0);
    if (theme_primary("From this device...", full)) {
        ImGui::CloseCurrentPopup();
        clear();
        mobile_pick(g.win, g.event);
    }
    ImGui::SeparatorText("In White Room");
    if (!g.count) ImGui::TextWrapped("Pictures you save appear here.");
    const float row = ImGui::GetFrameHeightWithSpacing(), cross = ImGui::GetFrameHeight();
    const float room = ImGui::GetMainViewport()->WorkSize.y * 0.5f;
    const bool list = g.count > 0;
    if (list) {
        ImGui::BeginChild("list",
                          ImVec2(0, SDL_min(room, row * (float)g.count + ImGui::GetStyle().WindowPadding.y * 2)),
                          ImGuiChildFlags_Borders);
        for (int i = 0; i < g.count; i++) {
            char path[1400];
            SDL_snprintf(path, sizeof path, "%s%s", g.docs, g.list[i].name);
            ImGui::PushID(i);
            if (g.remove == i) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Delete for good?");
                ImGui::SameLine();
                if (ImGui::Button("Delete")) {
                    SDL_RemovePath(path);
                    ImGui::PopID();
                    scan();
                    break;
                }
                ImGui::SameLine();
                if (ImGui::Button("Keep")) g.remove = -1;
            } else {
                ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
                theme_push_choice(false);
                const bool hit = ImGui::Button(
                    g.list[i].name,
                    ImVec2(SDL_max(1.0f, ImGui::GetContentRegionAvail().x - cross - ImGui::GetStyle().ItemSpacing.x),
                           0));
                theme_pop_choice();
                ImGui::PopStyleVar();
                ImGui::SameLine();
                if (ImGui::Button("x", ImVec2(cross, 0))) g.remove = i;
                if (hit) {
                    answer(path);
                    ImGui::CloseCurrentPopup();
                    ImGui::PopID();
                    clear();
                    break;
                }
            }
            ImGui::PopID();
        }
    }
    if (list) ImGui::EndChild();
    if (ImGui::Button("Cancel", full) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        answer(NULL);
        clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static bool name_ok(const char *s) { return s[0] && s[0] != '.' && !SDL_strpbrk(s, "/\\:*?\"<>|"); }

static void save_window(void) {
    if (!begin("Save", 26)) return;
    ImGui::TextUnformatted("Name");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##name", g.name, sizeof g.name);
    ImGui::TextUnformatted("Type");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##type", g.types[g.type].name, ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < g.type_count; i++)
            if (ImGui::Selectable(g.types[i].name, i == g.type)) g.type = i;
        ImGui::EndCombo();
    }
    char path[1400];
    SDL_snprintf(path, sizeof path, "%s%s%s", g.docs, g.name, g.ext[g.type]);
    const bool ok = name_ok(g.name), there = ok && app_file_exists(path);
    if (!ok && g.name[0]) ImGui::TextWrapped("A name cannot begin with a dot or contain / \\ : * ? \" < > |");
    if (there) ImGui::TextWrapped("There is a picture with this name already.");
    ImGui::Spacing();
    const ImVec2 full(-1, 0);
    ImGui::BeginDisabled(!ok);
    if (theme_primary(there ? "Replace it" : "Save in White Room", full)) {
        answer(path);
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::Button("Export a copy...", full)) {
        SDL_snprintf(path, sizeof path, "%s%s%s", g.out, g.name, g.ext[g.type]);
        answer(path);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (ImGui::Button("Cancel", full) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        answer(NULL);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void phone_files_frame(void) {
    if (g.want_open) {
        ImGui::OpenPopup("Open");
        g.want_open = false;
    }
    if (g.want_save) {
        ImGui::OpenPopup("Save");
        g.want_save = false;
    }
    open_window();
    save_window();
}
