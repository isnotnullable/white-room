# SPDX-License-Identifier: MIT
# Inference: the job runner, the model host and the bundled providers.

add_library(ie_yyjson STATIC third_party/yyjson/yyjson.c)
target_include_directories(ie_yyjson SYSTEM PUBLIC third_party)

add_library(ie_infer STATIC src/infer/image.c src/infer/run.c src/infer/host.c src/platform/process.c src/platform/http.c)
target_compile_options(ie_infer PRIVATE ${IE_WARNINGS})
target_link_libraries(ie_infer PUBLIC ie_core PRIVATE ie_yyjson)
if(WIN32)
  target_link_libraries(ie_infer PUBLIC winhttp)
endif()

add_library(ie_provider_common STATIC plugins/common/provider.c plugins/common/net.c)
target_compile_options(ie_provider_common PRIVATE ${IE_WARNINGS})
target_link_libraries(ie_provider_common PUBLIC ie_infer ie_yyjson ie_stb)

if(IE_MOBILE)
  # No plugin files and no second process: everything is in the program.
  target_sources(ie_infer PRIVATE src/platform/static_plugins.c)
  target_compile_definitions(ie_infer PRIVATE IE_MOBILE=1 $<$<BOOL:${IE_PHONE_PREVIEW}>:IE_PHONE_PREVIEW=1>)
endif()

set(IE_PROVIDERS builtin onnx_local sdapi ie_http comfyui openai_images google_images stability_images)
foreach(p ${IE_PROVIDERS})
  if(IE_MOBILE)
    add_library(ie_provider_${p} STATIC plugins/${p}/${p}.c)
    target_compile_options(ie_provider_${p} PRIVATE ${IE_WARNINGS})
    target_compile_definitions(ie_provider_${p} PRIVATE IE_STATIC_PLUGIN=${p})
    target_link_libraries(ie_provider_${p} PRIVATE ie_provider_common)
    target_link_libraries(ie_infer PUBLIC ie_provider_${p})
    list(APPEND IE_PROVIDER_TARGETS ie_provider_${p})
    continue()
  endif()
  add_library(ie_provider_${p} MODULE plugins/${p}/${p}.c)
  target_compile_options(ie_provider_${p} PRIVATE ${IE_WARNINGS})
  target_link_libraries(ie_provider_${p} PRIVATE ie_provider_common)
  set_target_properties(ie_provider_${p} PROPERTIES PREFIX "" SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}"
    OUTPUT_NAME ie_${p} C_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/plugins/$<0:>)
  if(MINGW)
    target_link_options(ie_provider_${p} PRIVATE -static)
  endif()
  list(APPEND IE_PROVIDER_TARGETS ie_provider_${p})
endforeach()
target_sources(ie_provider_onnx_local PRIVATE plugins/onnx_local/diffusion.c)
if(IOS)
  # Apps there cannot load a library that a person adds, so it is linked in.
  # Microsoft's package for .NET has the library for every system in it.
  include(FetchContent)
  FetchContent_Declare(onnxruntime
    URL https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.32.0/microsoft.ml.onnxruntime.1.32.0.nupkg
    URL_HASH SHA256=a9150bc2992cbbb6722070da9910e1ffa989a8bfc67bdd5bb8e745ca755641db
    DOWNLOAD_NAME onnxruntime.zip)
  FetchContent_MakeAvailable(onnxruntime)
  if(NOT EXISTS ${CMAKE_BINARY_DIR}/ort/onnxruntime.xcframework)
    file(ARCHIVE_EXTRACT INPUT ${onnxruntime_SOURCE_DIR}/runtimes/ios/native/onnxruntime.xcframework.zip DESTINATION ${CMAKE_BINARY_DIR}/ort)
  endif()
  target_link_libraries(ie_infer PUBLIC ${CMAKE_BINARY_DIR}/ort/onnxruntime.xcframework
    "-weak_framework CoreML" "-framework CoreFoundation" "-framework Foundation" "-framework Network"
    "-framework Security" "-framework SystemConfiguration" "-framework UIKit" c++ sqlite3 z)
endif()
configure_file(data/ai_models.json ${CMAKE_BINARY_DIR}/ai_models.json COPYONLY)
file(GLOB IE_GRAPHS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/data/graphs/*.onnx)
foreach(f ${IE_GRAPHS})
  get_filename_component(name ${f} NAME)
  configure_file(${f} ${CMAKE_BINARY_DIR}/graphs/${name} COPYONLY)
endforeach()

if(IE_BUILD_TESTS AND IE_MOBILE)
  add_executable(ie_ai_inside_tests tests/test_ai_inside.c src/app/ai_jobs.c)
  target_include_directories(ie_ai_inside_tests PRIVATE src/app)
  target_compile_definitions(ie_ai_inside_tests PRIVATE IE_MOBILE=1)
  target_compile_options(ie_ai_inside_tests PRIVATE ${IE_WARNINGS})
  target_link_libraries(ie_ai_inside_tests PRIVATE ie_infer ie_yyjson SDL3::SDL3)
  add_test(NAME ai_inside COMMAND ie_ai_inside_tests)
elseif(IE_BUILD_TESTS)
  add_executable(ie_ai_tests tests/test_ai.c plugins/onnx_local/diffusion.c)
  target_include_directories(ie_ai_tests PRIVATE plugins third_party)
  target_link_libraries(ie_ai_tests PRIVATE ie_infer)
  target_compile_options(ie_ai_tests PRIVATE ${IE_WARNINGS})
  add_dependencies(ie_ai_tests ${IE_PROVIDER_TARGETS})
  add_test(NAME ai_jobs COMMAND ie_ai_tests ${CMAKE_BINARY_DIR}/plugins)
  # Timings, to run by hand: tools/benchmark.ps1 does it all on Windows.
  add_executable(ie_benchmark tools/benchmark.c)
  target_link_libraries(ie_benchmark PRIVATE ie_infer)
  target_compile_options(ie_benchmark PRIVATE ${IE_WARNINGS})
  # The hosted adapters against a stand-in server that checks every request.
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME ai_hosted COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/fake_ai_server.py
      $<TARGET_FILE:ie_ai_tests> ${CMAKE_BINARY_DIR}/plugins --hosted)
    # Each request runs in a process that ends without tidying up, which is no
    # leak. Other sanitizer errors still fail the test.
    set_tests_properties(ai_hosted PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  endif()
  # The local models need files that are not part of this repository.
  set(IE_TEST_ORT "" CACHE FILEPATH "ONNX Runtime library for the local model test")
  set(IE_TEST_MODELS "" CACHE PATH "Folder with the model files for the local model test")
  if(IE_TEST_ORT AND IE_TEST_MODELS)
    add_test(NAME ai_local COMMAND ie_ai_tests ${CMAKE_BINARY_DIR}/plugins --local ${IE_TEST_ORT} ${IE_TEST_MODELS} ${CMAKE_SOURCE_DIR}/data/ai_models.json)
  endif()
endif()
