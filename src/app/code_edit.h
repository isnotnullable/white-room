/* SPDX-License-Identifier: MIT */
/* The text box of the shader editor: ImGui's own editing, with line numbers,
 * coloured HLSL, and a swatch for every colour the text names. */
#ifndef APP_CODE_EDIT_H
#define APP_CODE_EDIT_H
#include "ie/ie_shader.h"
#include "imgui.h"

/* True when the text changed. `shader` (may be NULL) gives the settings, whose
 * colours show on their names. `error_line` counts from 1; 0 for none.
 * Like any item, it can be asked IsItemActive afterwards. */
bool code_edit(const char *id, char *text, size_t cap, ImVec2 size, const ie_shader *shader, int error_line);

#endif
