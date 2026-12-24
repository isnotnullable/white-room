# SPDX-License-Identifier: MIT
# What the phone versions add to the app target.
target_sources(img_edit_modern PRIVATE src/app/phone_files.cpp)
target_include_directories(img_edit_modern PRIVATE src/mobile src/app)
target_compile_definitions(img_edit_modern PRIVATE IE_MOBILE=1)
if(IE_PHONE_PREVIEW)
  target_sources(img_edit_modern PRIVATE src/mobile/mobile_preview.c)
endif()
