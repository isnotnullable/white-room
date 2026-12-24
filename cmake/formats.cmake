# SPDX-License-Identifier: MIT
# Vendored image format libraries, built without our warnings.

# libwebp picks its SSE2 or NEON code from the compiler's target by itself.
file(GLOB IE_WEBP_SOURCES CONFIGURE_DEPENDS
  third_party/libwebp/src/dec/*.c third_party/libwebp/src/enc/*.c third_party/libwebp/src/dsp/*.c
  third_party/libwebp/src/demux/*.c third_party/libwebp/src/utils/*.c third_party/libwebp/sharpyuv/*.c)
add_library(ie_webp STATIC ${IE_WEBP_SOURCES})
target_include_directories(ie_webp SYSTEM PUBLIC third_party/libwebp)

file(GLOB IE_SVG_SOURCES CONFIGURE_DEPENDS
  third_party/lunasvg/source/*.cpp third_party/lunasvg/plutovg/source/*.c)
add_library(ie_svg STATIC ${IE_SVG_SOURCES})
# Its font lookup needs more than plain C11 from the system headers.
set_target_properties(ie_svg PROPERTIES C_EXTENSIONS ON)
target_include_directories(ie_svg SYSTEM PUBLIC third_party/lunasvg/include PRIVATE third_party/lunasvg/plutovg/include)
target_compile_definitions(ie_svg PUBLIC LUNASVG_BUILD_STATIC PRIVATE LUNASVG_BUILD PLUTOVG_BUILD PLUTOVG_BUILD_STATIC)

if(MSVC)
  target_compile_options(ie_webp PRIVATE /w)
  target_compile_options(ie_svg PRIVATE /w /utf-8)
else()
  target_compile_options(ie_webp PRIVATE -w)
  target_compile_options(ie_svg PRIVATE -w)
endif()
if(UNIX)
  target_link_libraries(ie_svg PUBLIC m)
endif()
