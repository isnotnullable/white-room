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

# Colour profiles.
file(GLOB IE_LCMS_SOURCES CONFIGURE_DEPENDS third_party/lcms2/src/*.c)
add_library(ie_lcms STATIC ${IE_LCMS_SOURCES})
target_include_directories(ie_lcms SYSTEM PUBLIC third_party/lcms2/include)
include(cmake/embed_profiles.cmake)
ie_embed_profiles(${CMAKE_CURRENT_BINARY_DIR}/icc_data.c)

# OpenEXR. It unpacks with stb_image, which ie_stb holds.
add_library(ie_exr STATIC src/core/exr_vendor.cpp)
target_include_directories(ie_exr PRIVATE src/core)
target_include_directories(ie_exr SYSTEM PRIVATE third_party)
target_link_libraries(ie_exr PRIVATE ie_stb)

if(MSVC)
  target_compile_options(ie_webp PRIVATE /w)
  target_compile_options(ie_svg PRIVATE /w /utf-8)
  target_compile_options(ie_lcms PRIVATE /w)
  target_compile_options(ie_exr PRIVATE /w /EHsc)
else()
  target_compile_options(ie_webp PRIVATE -w)
  target_compile_options(ie_svg PRIVATE -w)
  target_compile_options(ie_lcms PRIVATE -w -fwrapv) # its interpolation counts on numbers that wrap around
  target_compile_options(ie_exr PRIVATE -w -fwrapv)
endif()
if(UNIX)
  target_link_libraries(ie_svg PUBLIC m)
  target_link_libraries(ie_lcms PUBLIC m)
endif()
