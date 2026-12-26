/* SPDX-License-Identifier: MIT */
#include "settings_ui.h"

#include "clipboard.h"
#include "imgui.h"
#include "settings.h"
#include "theme.h"

static struct {
    bool wanted;
    SDL_AtomicInt asking; /* the folder dialog is showing */
    SDL_SpinLock lock;    /* its answer may come from another thread */
    char *folder;
    bool no_dialog;
} g;

#if !defined(IE_MOBILE)
static void SDLCALL folder_chosen(void *, const char *const *files, int) {
    SDL_LockSpinlock(&g.lock);
    if (files && files[0]) {
        SDL_free(g.folder);
        g.folder = SDL_strdup(files[0]);
    }
    g.no_dialog = !files;
    SDL_UnlockSpinlock(&g.lock);
    SDL_SetAtomicInt(&g.asking, 0);
}
#endif

static bool take_folder(app_settings *s) {
    SDL_LockSpinlock(&g.lock);
    char *f = g.folder;
    g.folder = NULL;
    SDL_UnlockSpinlock(&g.lock);
    if (!f) return false;
    SDL_strlcpy(s->autosave_folder, f, sizeof s->autosave_folder);
    SDL_free(f);
    return true;
}

/* ---- one function for each section; true when something changed ---- */

static bool autosave_section(app_settings *s, SDL_Window *win) {
    const float em = ImGui::GetFontSize();
    bool changed = take_folder(s);
    if (ImGui::Checkbox("Keep recovery copies of unsaved work", &s->autosave)) changed = true;
    ImGui::SetItemTooltip(
        "After a crash or a power cut, White Room offers them at the next start.\nYour own files are not touched.");
    ImGui::BeginDisabled(!s->autosave);
    ImGui::PushItemWidth(em * 11);
    ImGui::SliderInt("Time between copies", &s->autosave_minutes, 1, 60,
                     s->autosave_minutes == 1 ? "%d minute" : "%d minutes",
                     ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    static const struct {
        int days;
        const char *name;
    } KEEP[] = { { 7, "7 days" }, { 30, "30 days" }, { 90, "90 days" }, { 0, "No limit" } };
    char now[32];
    SDL_snprintf(now, sizeof now, "%d days", s->autosave_keep_days);
    if (ImGui::BeginCombo("Keep unopened copies for", s->autosave_keep_days ? now : KEEP[3].name)) {
        for (const auto &k : KEEP)
            if (ImGui::Selectable(k.name, k.days == s->autosave_keep_days)) {
                s->autosave_keep_days = k.days;
                changed = true;
            }
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();
#if !defined(IE_MOBILE) /* apps there have a folder of their own, and no other */
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Folder:");
    ImGui::SameLine();
    const bool asking = SDL_GetAtomicInt(&g.asking) != 0;
    ImGui::BeginDisabled(asking);
    if (ImGui::Button("Choose...")) {
        SDL_SetAtomicInt(&g.asking, 1);
        g.no_dialog = false;
        SDL_ShowOpenFolderDialog(folder_chosen, NULL, win, s->autosave_folder[0] ? s->autosave_folder : NULL, false);
    }
    ImGui::SetItemTooltip("Copies of large pictures can take hundreds of megabytes");
    if (s->autosave_folder[0]) {
        ImGui::SameLine();
        if (ImGui::Button("Use the usual one")) {
            s->autosave_folder[0] = 0;
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (g.no_dialog) { /* no system dialog here: type it */
        ImGui::SetNextItemWidth(em * 28);
        ImGui::InputText("##folder", s->autosave_folder, sizeof s->autosave_folder);
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    } else
        ImGui::TextDisabled("%s", s->autosave_folder[0] ? s->autosave_folder : "With White Room's own settings");
#else
    (void)win;
#endif
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (ImGui::Checkbox("Also save to the file itself", &s->autosave_file)) changed = true;
    ImGui::SetItemTooltip(
        "For pictures that you have saved or opened, when their file type keeps everything.\nThis replaces the earlier version of your file without asking.");
    return changed;
}

static bool clipboard_section(app_settings *s) {
    const bool changed = ImGui::Checkbox("Copy and paste with other programs", &s->clipboard_share);
    ImGui::SetItemTooltip(
        "Off: copied pixels stay in White Room, and pasting ignores what other programs copied.\nText fields use the system's clipboard either way.");
    return changed;
}

static bool image_section(app_settings *s) {
    static const char *const DEPTHS[] = { "8 bits", "16 bits", "32 bits" };
    int deep = s->new_bits / 16;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14);
    const bool changed = theme_segments("Colour depth, per channel", DEPTHS, 3, &deep, ImGui::CalcItemWidth());
    ImGui::PopItemWidth();
    if (changed) s->new_bits = deep ? deep * 16 : 8;
    ImGui::TextDisabled(
        "16 bits keep gradients smooth through many edits, and take twice the memory.\n32 bits also hold light brighter than white (HDR), and take four times the memory.\nImage > Colour depth changes the image that is open.");
    return changed;
}

#if !defined(__APPLE__) && !defined(IE_MOBILE) /* there the system does it */
static bool screen_section(app_settings *s) {
    const bool changed = ImGui::Checkbox("Use the screen's colour profile", &s->screen_profile);
    ImGui::SetItemTooltip(
        "Shows pictures in their right colours on a screen that was measured, or that has\nstronger colours than usual. The profile comes from the system's display settings.");
    return changed;
}
#endif

/* ---- the dialog ---- */

void settings_ui_open(void) { g.wanted = true; }

const char *settings_ui_frame(SDL_Window *win) {
    if (g.wanted) {
        ImGui::OpenPopup("Settings");
        g.wanted = false;
    }
    const float em = ImGui::GetFontSize();
    bool changed = false;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const ImVec2 most(ImGui::GetMainViewport()->WorkSize.x - theme_gap() * 2,
                      ImGui::GetMainViewport()->WorkSize.y - theme_gap() * 2);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), most);
    if (!ImGui::BeginPopupModal("Settings", NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return NULL;
    ImGui::PushTextWrapPos(SDL_min(most.x - ImGui::GetStyle().WindowPadding.x, em * 42));
    app_settings *s = settings();
    ImGui::SeparatorText("Autosave");
    changed |= autosave_section(s, win);
    ImGui::SeparatorText("Clipboard");
    changed |= clipboard_section(s);
    ImGui::Spacing();
    ImGui::SeparatorText("New images");
    changed |= image_section(s);
    ImGui::Spacing();
#if !defined(__APPLE__) && !defined(IE_MOBILE)
    ImGui::SeparatorText("Screen");
    changed |= screen_section(s);
    ImGui::Spacing();
#endif
    ImGui::Separator();
    if (theme_primary("Close", ImVec2(em * 7, 0)) ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive()))
        ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (ImGui::Button("Reset all")) {
        settings_reset();
        changed = true;
    }
    ImGui::SetItemTooltip("Put every setting in this window back to how it was at first");
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
    if (changed) clipboard_share(s->clipboard_share);
    return changed && !settings_save() ? "The settings could not be saved." : NULL;
}
