# SPDX-License-Identifier: MIT
# Turns data/shader_highlighting.ini into a C string, at configure time.
function(ie_embed_highlighting out)
  set(file ${CMAKE_CURRENT_SOURCE_DIR}/data/shader_highlighting.ini)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
  file(READ ${file} hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "\\1;" bytes "${hex}")
  string(REPLACE "0d;0a;" "0a;" bytes "${bytes}")
  string(REGEX REPLACE "([0-9a-f][0-9a-f]);" "0x\\1," bytes "${bytes}")
  set(text "/* Made by cmake/embed_highlighting.cmake. */\n#include \"ie/ie_hlsl.h\"\n")
  string(APPEND text "const char ie_hlsl_style_default[] = { ${bytes}0 };\n")
  file(CONFIGURE OUTPUT ${out} CONTENT "${text}" @ONLY)
endfunction()
