# SPDX-License-Identifier: MIT
# The shader compiler inside the program: glslang turns HLSL into SPIR-V for
# Vulkan, and SPIRV-Cross turns that into Metal's language. Built without our
# warnings, and with the exceptions SPIRV-Cross reports errors with.
set(GLSLANG third_party/glslang)
file(GLOB IE_GLSLANG_SOURCES CONFIGURE_DEPENDS
  ${GLSLANG}/glslang/GenericCodeGen/*.cpp ${GLSLANG}/glslang/HLSL/*.cpp
  ${GLSLANG}/glslang/MachineIndependent/*.cpp ${GLSLANG}/glslang/MachineIndependent/preprocessor/*.cpp
  ${GLSLANG}/glslang/ResourceLimits/*.cpp ${GLSLANG}/SPIRV/*.cpp)
add_library(ie_glslang STATIC ${IE_GLSLANG_SOURCES})
target_include_directories(ie_glslang SYSTEM PUBLIC ${GLSLANG} PRIVATE ${GLSLANG}/glslang)
target_compile_definitions(ie_glslang PUBLIC ENABLE_HLSL ENABLE_SPIRV)

file(GLOB IE_SPIRV_CROSS_SOURCES CONFIGURE_DEPENDS third_party/spirv_cross/*.cpp)
add_library(ie_spirv_cross STATIC ${IE_SPIRV_CROSS_SOURCES})
target_include_directories(ie_spirv_cross SYSTEM PUBLIC third_party/spirv_cross)

foreach(t ie_glslang ie_spirv_cross)
  if(MSVC)
    target_compile_options(${t} PRIVATE /w /EHsc /bigobj)
  else()
    target_compile_options(${t} PRIVATE -w)
  endif()
endforeach()
