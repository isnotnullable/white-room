# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.24)
# The oldest macOS the program starts on. Has no effect elsewhere.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(CMAKE_OSX_DEPLOYMENT_TARGET 15.1 CACHE STRING "Oldest supported iOS")
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 11.0 CACHE STRING "Oldest supported macOS")
project(whiteroom VERSION 0.17.0 LANGUAGES C CXX)

option(IE_BUILD_APP   "Build the SDL3 application"                 ON)
option(IE_BUILD_TESTS "Build unit tests"                           ON)
option(IE_PHONE_PREVIEW "Build the phone version as a desktop program, to try it" OFF)
option(IE_FETCH_DEPS  "Download missing dependencies (SDL3) at configure time" ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# No separate Visual C++ runtime to install. Must come before SDL is fetched.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
  set(IE_WARNINGS /W4 /permissive- /wd4100)
else()
  set(IE_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
endif()

if(ANDROID OR IOS OR IE_PHONE_PREVIEW)
  set(IE_MOBILE ON)
endif()
if(IOS)
  add_compile_definitions(IE_MSL_IOS=1 IE_ORT_LINKED=1)
endif()

# ---- core: no OS windowing or GPU calls ----
add_library(ie_core STATIC
  src/core/tile.c
  src/core/undo.c
  src/core/composite.c
  src/core/coords.c
  src/core/doc.c
  src/core/effects.c
  src/core/effects_doc.c
  src/core/filters.c
  src/core/brushes.c
  src/core/paint.c
  src/core/retouch.c
  src/core/infinite.c
  src/core/infinite_edit.c
  src/core/infinite_io.c
  src/core/adjust.c
  src/core/histogram.c
  src/core/compose.c src/core/style.c
  src/core/geometry.c
  src/core/warp.c
  src/core/layers.c
  src/core/layout.c
  src/core/select.c
  src/core/shape.c
  src/core/text.c
  src/core/text_style.c
  src/core/font.c
  src/core/io.c
  src/core/formats.c
  src/core/ccitt.c
  src/core/dib.c
  src/core/gif.c
  src/core/icc.c
  src/core/hdr.c
  src/core/ljpeg.c
  src/core/pdf.c
  src/core/print.c
  src/core/psd.c
  src/core/psd_desc.c
  src/core/psd_fx.c
  src/core/psd_text.c
  src/core/raw.c
  src/core/svg.cpp
  src/core/svg_guard.c
  src/core/tiff.c
  src/core/webp.c
  src/core/wheel.c
  src/core/manage.c
  src/core/material.c src/core/material_upscale.c
  src/core/mesh.c
  src/core/mesh_io.c
  src/core/mesh_paint.c
  src/core/bake.c
  src/core/shader_src.c
  src/core/hlsl.c
  src/core/examples.c
  src/core/export.c
  src/core/action.c src/core/record.c
  src/platform/dynlib.c
  src/platform/lock.c)
target_sources(ie_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/icc_data.c) # by cmake/formats.cmake
include(cmake/embed_highlighting.cmake)
ie_embed_highlighting(${CMAKE_CURRENT_BINARY_DIR}/highlighting_data.c)
target_sources(ie_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/highlighting_data.c)
target_include_directories(ie_core PUBLIC include PRIVATE src/core)
target_compile_options(ie_core PRIVATE ${IE_WARNINGS})

if(IE_BUILD_TESTS)
  enable_testing()
endif()

include(cmake/formats.cmake)

# The threads that share out work, used by the codecs too.
add_library(ie_parallel STATIC src/platform/parallel.c)
target_include_directories(ie_parallel PUBLIC include)
target_compile_options(ie_parallel PRIVATE ${IE_WARNINGS})
if(NOT WIN32)
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads REQUIRED)
  target_link_libraries(ie_parallel PUBLIC Threads::Threads)
endif()

# ---- vendored codecs and model readers, kept apart so our warnings do not apply ----
add_library(ie_stb STATIC src/core/stb_impl.c src/core/deflate.c src/core/truetype.c
  src/core/mesh_vendor.c third_party/ufbx/ufbx.c third_party/mikktspace/mikktspace.c)
target_include_directories(ie_stb SYSTEM PUBLIC third_party)
target_link_libraries(ie_stb PUBLIC ie_parallel)
if(NOT MSVC)
  # Both rely on how processors shift by a whole word or more, and mask the result.
  set_source_files_properties(third_party/mikktspace/mikktspace.c third_party/ufbx/ufbx.c PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
endif()
target_link_libraries(ie_core PRIVATE ie_stb ie_webp ie_svg ie_lcms ie_exr)
target_link_libraries(ie_core PUBLIC ie_parallel)
if(UNIX)
  target_link_libraries(ie_core PUBLIC m ${CMAKE_DL_LIBS})
endif()

# ---- inference: job runner, model host and bundled providers ----
include(cmake/ai.cmake)

# ---- example provider plugin ----
add_library(ie_classic_maps MODULE plugins/classic_maps/classic_maps.c)
target_include_directories(ie_classic_maps PRIVATE include)
target_compile_options(ie_classic_maps PRIVATE ${IE_WARNINGS})
set_target_properties(ie_classic_maps PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
if(UNIX)
  target_link_libraries(ie_classic_maps PRIVATE m)
endif()

# ---- tests ----
if(IE_BUILD_TESTS)
  add_executable(ie_tests tests/test_main.c)
  target_link_libraries(ie_tests PRIVATE ie_core)
  target_compile_options(ie_tests PRIVATE ${IE_WARNINGS})
  add_dependencies(ie_tests ie_classic_maps)
  add_test(NAME core_and_plugin COMMAND ie_tests $<TARGET_FILE:ie_classic_maps>)

  add_executable(ie_doc_tests tests/test_doc.c)
  target_link_libraries(ie_doc_tests PRIVATE ie_core)
  target_compile_options(ie_doc_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME documents_and_files COMMAND ie_doc_tests)

  add_executable(ie_layout_tests tests/test_layout.c)
  target_link_libraries(ie_layout_tests PRIVATE ie_core)
  target_compile_options(ie_layout_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME guides_and_picked_layers COMMAND ie_layout_tests)

  add_executable(ie_brush_tests tests/test_brush.c)
  target_link_libraries(ie_brush_tests PRIVATE ie_core)
  target_compile_options(ie_brush_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME brushes COMMAND ie_brush_tests)

  add_executable(ie_material_tests tests/test_material.c)
  target_link_libraries(ie_material_tests PRIVATE ie_core)
  target_compile_options(ie_material_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME materials_and_models COMMAND ie_material_tests)
  add_executable(ie_canvas_tests tests/test_canvas.c)
  target_link_libraries(ie_canvas_tests PRIVATE ie_core)
  target_compile_options(ie_canvas_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME canvas_modes COMMAND ie_canvas_tests)
  add_executable(ie_shape_tests tests/test_shape.c)
  target_link_libraries(ie_shape_tests PRIVATE ie_core)
  target_compile_options(ie_shape_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME shapes COMMAND ie_shape_tests)
  add_executable(ie_edit_tests tests/test_edit.c)
  target_link_libraries(ie_edit_tests PRIVATE ie_core)
  target_compile_options(ie_edit_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME editing_tools COMMAND ie_edit_tests)
  add_executable(ie_blend_tests tests/test_blend.c)
  target_link_libraries(ie_blend_tests PRIVATE ie_core)
  target_compile_options(ie_blend_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME blending_and_clipping COMMAND ie_blend_tests)
  add_executable(ie_retouch_tests tests/test_retouch.c)
  target_link_libraries(ie_retouch_tests PRIVATE ie_core)
  target_compile_options(ie_retouch_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME retouching COMMAND ie_retouch_tests)
  add_executable(ie_format_tests tests/test_formats.c)
  target_link_libraries(ie_format_tests PRIVATE ie_core)
  target_compile_options(ie_format_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME image_formats COMMAND ie_format_tests)
  add_executable(ie_deep_tests tests/test_deep.c)
  target_link_libraries(ie_deep_tests PRIVATE ie_core)
  target_compile_options(ie_deep_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME sixteen_bits COMMAND ie_deep_tests)
  add_executable(ie_float_tests tests/test_float.c)
  target_link_libraries(ie_float_tests PRIVATE ie_core)
  target_compile_options(ie_float_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME thirty_two_bits COMMAND ie_float_tests)
  add_executable(ie_colour_tests tests/test_colour.c)
  target_link_libraries(ie_colour_tests PRIVATE ie_core)
  target_compile_options(ie_colour_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME colour_profiles COMMAND ie_colour_tests)
  add_executable(ie_colour_file_tests tests/test_colour_files.c)
  target_link_libraries(ie_colour_file_tests PRIVATE ie_core)
  target_compile_options(ie_colour_file_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME colour_in_files COMMAND ie_colour_file_tests)
  add_executable(ie_print_tests tests/test_print.c)
  target_link_libraries(ie_print_tests PRIVATE ie_core)
  target_compile_options(ie_print_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME paper_and_printing COMMAND ie_print_tests)
  add_executable(ie_wheel_tests tests/test_wheel.c)
  target_link_libraries(ie_wheel_tests PRIVATE ie_core)
  target_compile_options(ie_wheel_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME colour_wheel COMMAND ie_wheel_tests)
  add_executable(ie_richtext_tests tests/test_richtext.c)
  target_link_libraries(ie_richtext_tests PRIVATE ie_core)
  target_compile_options(ie_richtext_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME rich_text COMMAND ie_richtext_tests)
  add_executable(ie_effect_tests tests/test_effects.c)
  target_link_libraries(ie_effect_tests PRIVATE ie_core)
  target_compile_options(ie_effect_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME filters COMMAND ie_effect_tests)
  add_executable(ie_style_tests tests/test_style.c)
  target_link_libraries(ie_style_tests PRIVATE ie_core)
  target_compile_options(ie_style_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME layer_effects COMMAND ie_style_tests)
  add_executable(ie_psd_tests tests/test_psd.c)
  target_link_libraries(ie_psd_tests PRIVATE ie_core)
  target_compile_options(ie_psd_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME psd_keeps COMMAND ie_psd_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/from-ag-psd.psd)
  add_executable(ie_filter_tests tests/test_filters.c)
  target_link_libraries(ie_filter_tests PRIVATE ie_core)
  target_compile_options(ie_filter_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME editable_filters COMMAND ie_filter_tests)
  add_executable(ie_action_tests tests/test_action.c)
  target_link_libraries(ie_action_tests PRIVATE ie_core)
  target_compile_options(ie_action_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME recorded_actions COMMAND ie_action_tests)
  if(MINGW)                                # the SVG reader is C++
    foreach(t ie_action_tests ie_richtext_tests ie_filter_tests ie_shape_tests ie_style_tests ie_effect_tests ie_tests ie_doc_tests ie_material_tests ie_canvas_tests ie_edit_tests ie_retouch_tests ie_format_tests ie_deep_tests ie_float_tests ie_colour_tests ie_print_tests ie_wheel_tests ie_ai_tests)
      target_link_options(${t} PRIVATE -static)
    endforeach()
  endif()
endif()

# ---- app ----
if(IE_BUILD_APP)
  find_package(SDL3 CONFIG QUIET)
  if(NOT SDL3_FOUND AND IE_FETCH_DEPS)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON  CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG        release-3.4.22
      GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(SDL3)
  endif()
  if(TARGET SDL3::SDL3)
    if(IE_BUILD_TESTS)
      add_executable(ie_touch_tests tests/test_touch.c src/app/touch.c)
      target_include_directories(ie_touch_tests PRIVATE src/app)
      target_link_libraries(ie_touch_tests PRIVATE SDL3::SDL3)
      target_compile_options(ie_touch_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_touch_tests PRIVATE -static)
      endif()
      add_test(NAME touch_gestures COMMAND ie_touch_tests)
    endif()
    set(IMGUI third_party/imgui)
    add_library(ie_imgui STATIC
      ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
      ${IMGUI}/imgui_impl_sdl3.cpp ${IMGUI}/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(ie_imgui SYSTEM PUBLIC ${IMGUI})
    target_compile_definitions(ie_imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(ie_imgui PUBLIC SDL3::SDL3)

    # ---- 3D view and shader lab: SDL's GPU interface, separate from the 2D renderer ----
    include(cmake/embed_shaders.cmake)
    ie_embed_shaders(${CMAKE_CURRENT_BINARY_DIR}/shader_library.c)
    add_library(ie_render3d STATIC src/render3d/render3d.c src/render3d/shader_compile.cpp
      ${CMAKE_CURRENT_BINARY_DIR}/shader_library.c)
    target_include_directories(ie_render3d PUBLIC src/render3d)
    target_compile_options(ie_render3d PRIVATE ${IE_WARNINGS})
    if(NOT MSVC)
      # COM interfaces have no virtual destructor by design.
      target_compile_options(ie_render3d PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wno-non-virtual-dtor>)
    endif()
    include(cmake/shader_tools.cmake)
    target_link_libraries(ie_render3d PUBLIC ie_core SDL3::SDL3 PRIVATE ie_glslang)
    # Metal's half of the compiler. Built everywhere, so that it is tested
    # everywhere, but only part of the program on Apple systems.
    add_library(ie_spirv_msl STATIC src/render3d/spirv_msl.cpp)
    target_include_directories(ie_spirv_msl PUBLIC src/render3d)
    target_compile_options(ie_spirv_msl PRIVATE ${IE_WARNINGS} $<$<CXX_COMPILER_ID:MSVC>:/EHsc>)
    target_link_libraries(ie_spirv_msl PRIVATE ie_spirv_cross)
    if(APPLE)
      target_link_libraries(ie_render3d PRIVATE ie_spirv_msl)
    endif()
    if(IE_BUILD_TESTS)
      add_executable(ie_render3d_tests tests/test_render3d.c)
      target_link_libraries(ie_render3d_tests PRIVATE ie_render3d)
      target_compile_options(ie_render3d_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_render3d_tests PRIVATE -static)
      endif()
      # Skipped where there is no graphics device or shader compiler.
      add_test(NAME render3d COMMAND ie_render3d_tests)
      set_tests_properties(render3d PROPERTIES SKIP_RETURN_CODE 77)
      add_executable(ie_metal_tests tests/test_metal.c)
      target_link_libraries(ie_metal_tests PRIVATE ie_render3d ie_spirv_msl)
      target_compile_options(ie_metal_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_metal_tests PRIVATE -static)
      endif()
      add_test(NAME metal_shaders COMMAND ie_metal_tests)
    endif()

    if(ANDROID)                            # the Java side loads libmain.so
      add_library(whiteroom SHARED)
      set_target_properties(whiteroom PROPERTIES OUTPUT_NAME main)
    else()
      add_executable(whiteroom WIN32)
    endif()
    target_sources(whiteroom PRIVATE src/app/main.cpp src/app/files.c src/app/clipboard.c src/app/canvas.c src/app/gfx.c
      src/app/colour_panel.cpp src/app/colour_ui.cpp src/app/theme.cpp src/app/titlebar.cpp
      src/app/edit_tools.cpp src/app/guides_ui.cpp src/app/shape_ui.cpp src/app/effects_ui.cpp src/app/style_ui.cpp src/app/effect_job.c src/app/fonts.c src/app/font_list.cpp src/app/material_ws.cpp src/app/code_edit.cpp src/app/bake_job.c
      src/app/ai_ui.cpp src/app/ai_select.cpp src/app/ai_jobs.c src/app/ai_settings.c src/app/secrets.c
      src/app/print_ui.cpp src/app/print_job.c src/app/startup.c src/app/gpu_warm.c src/app/touch.c
      src/app/settings.c src/app/settings_ui.cpp src/app/autosave.c
      src/app/brush_presets.c src/app/brush_ui.cpp src/app/action_ui.cpp src/app/batch_job.c)
    target_compile_options(whiteroom PRIVATE ${IE_WARNINGS})
    target_compile_definitions(whiteroom PRIVATE IE_VERSION="${PROJECT_VERSION}-alpha")
    if(IE_MOBILE)
      include(cmake/mobile.cmake)
    endif()
    target_link_libraries(whiteroom PRIVATE ie_core ie_infer ie_yyjson ie_render3d ie_imgui SDL3::SDL3)
    add_dependencies(whiteroom ${IE_PROVIDER_TARGETS})
    if(IE_BUILD_TESTS)
      add_executable(ie_preset_tests tests/test_presets.c src/app/brush_presets.c src/app/files.c)
      target_include_directories(ie_preset_tests PRIVATE src/app)
      target_link_libraries(ie_preset_tests PRIVATE ie_core ie_yyjson SDL3::SDL3)
      target_compile_options(ie_preset_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_preset_tests PRIVATE -static)
      endif()
      add_test(NAME brush_presets COMMAND $<TARGET_FILE:ie_preset_tests>)

      add_executable(ie_autosave_tests tests/test_autosave.c src/app/autosave.c src/app/settings.c src/app/files.c)
      target_include_directories(ie_autosave_tests PRIVATE src/app)
      target_link_libraries(ie_autosave_tests PRIVATE ie_core ie_yyjson SDL3::SDL3)
      target_compile_options(ie_autosave_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_autosave_tests PRIVATE -static)
      endif()
      add_test(NAME autosave COMMAND $<TARGET_FILE:ie_autosave_tests>)

      add_executable(ie_batch_tests tests/test_batch.c src/app/batch_job.c src/app/files.c)
      target_include_directories(ie_batch_tests PRIVATE src/app)
      target_link_libraries(ie_batch_tests PRIVATE ie_core SDL3::SDL3)
      target_compile_options(ie_batch_tests PRIVATE ${IE_WARNINGS})
      if(MINGW)
        target_link_options(ie_batch_tests PRIVATE -static)
      endif()
      add_test(NAME batch_files COMMAND $<TARGET_FILE:ie_batch_tests>)
    endif()
    if(WIN32)
      set_target_properties(whiteroom PROPERTIES OUTPUT_NAME WhiteRoom)
      target_sources(whiteroom PRIVATE src/app/whiteroom.rc)
      set_source_files_properties(src/app/whiteroom.rc PROPERTIES COMPILE_DEFINITIONS
        "IE_VER_MAJOR=${PROJECT_VERSION_MAJOR};IE_VER_MINOR=${PROJECT_VERSION_MINOR};IE_VER_PATCH=${PROJECT_VERSION_PATCH}")
      target_link_libraries(whiteroom PRIVATE comdlg32 winspool gdi32 dwmapi shell32)
    endif()
    if(MINGW)
      target_link_options(whiteroom PRIVATE -static)
    endif()
    if(APPLE AND NOT IOS)
      set_target_properties(whiteroom PROPERTIES MACOSX_BUNDLE ON OUTPUT_NAME "White Room"
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in
        MACOSX_BUNDLE_BUNDLE_NAME "White Room"
        MACOSX_BUNDLE_GUI_IDENTIFIER io.github.isnotnullable.whiteroom
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
      target_link_libraries(whiteroom PRIVATE "-framework Security" "-framework CoreFoundation")
      set(IE_DATA_DIR "White Room.app/Contents/Resources")
    else()
      set(IE_DATA_DIR .)
    endif()
    install(TARGETS whiteroom RUNTIME DESTINATION . BUNDLE DESTINATION .)
    if(NOT IE_MOBILE)
    install(TARGETS ${IE_PROVIDER_TARGETS} LIBRARY DESTINATION ${IE_DATA_DIR}/plugins RUNTIME DESTINATION ${IE_DATA_DIR}/plugins)
    endif()
    install(FILES data/ai_models.json DESTINATION ${IE_DATA_DIR})
    install(DIRECTORY data/graphs DESTINATION ${IE_DATA_DIR})
    install(FILES LICENSE THIRD_PARTY.md docs/ALPHA_TESTING.md docs/AI_MODELS.md docs/AI_SERVER.md docs/FILE_FORMATS.md DESTINATION .)
    if(APPLE AND NOT IOS)
      # Apple silicon starts only signed programs. This signature names nobody;
      # it has to come last, as it covers the plugins and data in the bundle.
      install(CODE [[
        get_filename_component(app "${CMAKE_INSTALL_PREFIX}/White Room.app" ABSOLUTE)
        execute_process(COMMAND codesign --force --deep --sign - "${app}" COMMAND_ERROR_IS_FATAL ANY)]])
    endif()
  else()
    message(FATAL_ERROR "SDL3 not found. Install it, set IE_FETCH_DEPS=ON, or set IE_BUILD_APP=OFF.")
  endif()
endif()
