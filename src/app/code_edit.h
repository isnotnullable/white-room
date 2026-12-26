/* SPDX-License-Identifier: MIT */
/* The text box of the shader editor: ImGui's own editing, with line numbers,
 * coloured HLSL, and a swatch for every colour the text names. */
#ifndef APP_CODE_EDIT_H
#define APP_CODE_EDIT_H
#include "ie/ie_hlsl.h"
#include "ie/ie_shader.h"
#include "imgui.h"

/* A line to point out, such as the one of a colour picked from the list. */
struct code_mark {
    int line;  /* from 1; 0 for none */
    bool jump; /* bring it into view, once */
};

/* True when the text changed. `shader` (may be NULL) gives the settings, whose
 * colours show on their names. `error_line` counts from 1; 0 for none. The mark
 * goes away when the text changes or is clicked.
 * `style` says which words and colours; NULL leaves the text plain.
 * Like any item, it can be asked IsItemActive afterwards. */
bool code_edit(const char *id, char *text, size_t cap, ImVec2 size, const ie_hlsl_style *style, const ie_shader *shader,
               int error_line, code_mark *mark);

/* Every colour of the shader in one list: the colour settings with what they
 * are set to, then the colours written in the text, each once. Picking one
 * marks its line. */
void code_colours(const char *text, const ie_shader *shader, code_mark *mark);

#endif
