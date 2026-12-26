/* SPDX-License-Identifier: MIT */
#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* What the user chose in Edit > Settings, kept in settings.json. To add a
 * setting: a field here, a row in the table in settings.c, and a control in
 * settings_ui.cpp. (AI connections and the graphics driver have files of their
 * own.) */
typedef struct app_settings {
    /* autosave.h */
    bool autosave; /* keep a recovery copy of unsaved work */
    int autosave_minutes;
    bool autosave_file;         /* save to the document's own file as well */
    int autosave_keep_days;     /* 0 = until the user deletes them */
    char autosave_folder[1024]; /* "" = the usual one */
    /* clipboard.h */
    bool clipboard_share; /* copy and paste with other programs */
    int new_bits;         /* bits per channel of new images: 8, 16 or 32 */
    /* colour_ui.h */
    bool screen_profile; /* fit the colours of pictures to the profile of the screen */
    /* guides_ui.h: the View menu */
    bool show_rulers, show_grid, show_guides, lock_guides;
    int grid_size, grid_parts; /* document pixels between lines, and parts between them */
    bool snap, snap_guides, snap_grid, snap_canvas, snap_layers;
} app_settings;

/* Read settings.json in this folder, which ends with a separator. What is
 * missing or makes no sense gets its default. */
void settings_open(const char *folder);
/* The settings in use. Change them directly, then save. */
app_settings *settings(void);
/* False when the file could not be written. Entries that this version does not
 * know stay in the file. */
bool settings_save(void);
void settings_reset(void); /* all defaults, not saved yet */

#ifdef __cplusplus
}
#endif
#endif
