# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.24)
project(imageeditor VERSION 0.0.1 LANGUAGES C)

option(IE_BUILD_APP   "Build the SDL3 application"                 ON)
option(IE_BUILD_TESTS "Build unit tests"                           ON)
option(IE_FETCH_DEPS  "Download missing dependencies (SDL3) at configure time" ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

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
  src/platform/dynlib.c)
target_include_directories(ie_core PUBLIC include)
target_compile_options(ie_core PRIVATE ${IE_WARNINGS})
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
    add_executable(imageeditor WIN32 src/app/main.c)
    target_link_libraries(imageeditor PRIVATE ie_core SDL3::SDL3)
    if(APPLE)
      set_target_properties(imageeditor PROPERTIES MACOSX_BUNDLE ON)
    endif()
  else()
    message(WARNING "SDL3 not found: skipping the app. Install SDL3 or set IE_FETCH_DEPS=ON.")
  endif()
endif()
