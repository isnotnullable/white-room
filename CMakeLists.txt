# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.24)
project(img_edit_modern VERSION 0.1.0 LANGUAGES C CXX)

option(IE_BUILD_APP   "Build the SDL3 application"                 ON)
option(IE_BUILD_TESTS "Build unit tests"                           ON)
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

# ---- core: no OS windowing or GPU calls ----
add_library(ie_core STATIC
  src/core/tile.c
  src/core/undo.c
  src/core/composite.c
  src/core/coords.c
  src/core/doc.c
  src/core/paint.c
  src/core/io.c
  src/core/material.c
  src/core/mesh.c
  src/core/mesh_io.c
  src/core/mesh_paint.c
  src/core/bake.c
  src/platform/dynlib.c)
target_include_directories(ie_core PUBLIC include PRIVATE src/core)
target_compile_options(ie_core PRIVATE ${IE_WARNINGS})

# ---- vendored codecs and model readers, kept apart so our warnings do not apply ----
add_library(ie_stb STATIC src/core/stb_impl.c src/core/deflate.c src/core/mesh_vendor.c
  third_party/ufbx/ufbx.c third_party/mikktspace/mikktspace.c)
target_include_directories(ie_stb SYSTEM PUBLIC third_party)
if(NOT MSVC)
  # Its random number generator shifts by 32 bits, which compilers rotate as meant.
  set_source_files_properties(third_party/mikktspace/mikktspace.c PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
endif()
target_link_libraries(ie_core PRIVATE ie_stb)
if(UNIX)
  target_link_libraries(ie_core PUBLIC m ${CMAKE_DL_LIBS})
endif()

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
  enable_testing()
  add_executable(ie_tests tests/test_main.c)
  target_link_libraries(ie_tests PRIVATE ie_core)
  target_compile_options(ie_tests PRIVATE ${IE_WARNINGS})
  add_dependencies(ie_tests ie_classic_maps)
  add_test(NAME core_and_plugin COMMAND ie_tests $<TARGET_FILE:ie_classic_maps>)

  add_executable(ie_doc_tests tests/test_doc.c)
  target_link_libraries(ie_doc_tests PRIVATE ie_core)
  target_compile_options(ie_doc_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME documents_and_files COMMAND ie_doc_tests)

  add_executable(ie_material_tests tests/test_material.c)
  target_link_libraries(ie_material_tests PRIVATE ie_core)
  target_compile_options(ie_material_tests PRIVATE ${IE_WARNINGS})
  add_test(NAME materials_and_models COMMAND ie_material_tests)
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
    set(IMGUI third_party/imgui)
    add_library(ie_imgui STATIC
      ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
      ${IMGUI}/imgui_impl_sdl3.cpp ${IMGUI}/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(ie_imgui SYSTEM PUBLIC ${IMGUI})
    target_compile_definitions(ie_imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(ie_imgui PUBLIC SDL3::SDL3)

    add_executable(img_edit_modern WIN32 src/app/main.cpp src/app/files.c src/app/canvas.c)
    target_compile_options(img_edit_modern PRIVATE ${IE_WARNINGS})
    target_compile_definitions(img_edit_modern PRIVATE IE_VERSION="${PROJECT_VERSION}-alpha")
    target_link_libraries(img_edit_modern PRIVATE ie_core ie_imgui SDL3::SDL3)
    if(MINGW)
      target_link_options(img_edit_modern PRIVATE -static)
    endif()
    if(APPLE)
      set_target_properties(img_edit_modern PROPERTIES MACOSX_BUNDLE ON)
    endif()
    install(TARGETS img_edit_modern RUNTIME DESTINATION . BUNDLE DESTINATION .)
    install(FILES LICENSE THIRD_PARTY.md docs/ALPHA_TESTING.md DESTINATION .)
  else()
    message(FATAL_ERROR "SDL3 not found. Install it, set IE_FETCH_DEPS=ON, or set IE_BUILD_APP=OFF.")
  endif()
endif()
