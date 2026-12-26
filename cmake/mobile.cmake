# SPDX-License-Identifier: MIT
# What the phone versions add to the app target.
target_sources(whiteroom PRIVATE src/app/phone_files.cpp)
target_include_directories(whiteroom PRIVATE src/mobile src/app)
target_compile_definitions(whiteroom PRIVATE IE_MOBILE=1)
if(IE_PHONE_PREVIEW)
  target_sources(whiteroom PRIVATE src/mobile/mobile_preview.c)
endif()
if(ANDROID)
  target_sources(whiteroom PRIVATE src/mobile/mobile_android.c)
  target_link_libraries(whiteroom PRIVATE android log)
endif()
if(IOS)
  enable_language(OBJC)
  set(IE_APP_ICONS ${CMAKE_SOURCE_DIR}/ios/Assets.xcassets)
  set(IE_LAUNCH ${CMAKE_SOURCE_DIR}/ios/LaunchScreen.storyboard)
  set(IE_RESOURCES ${IE_APP_ICONS} ${IE_LAUNCH} data/ai_models.json LICENSE THIRD_PARTY.md)
  target_sources(whiteroom PRIVATE src/mobile/mobile_ios.m ${IE_RESOURCES} ${IE_GRAPHS})
  set_source_files_properties(${IE_RESOURCES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_source_files_properties(${IE_GRAPHS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/graphs)
  set_source_files_properties(src/mobile/mobile_ios.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(whiteroom PRIVATE "-framework Foundation" "-framework UIKit" "-framework Security"
    "-framework CoreFoundation" "-framework UniformTypeIdentifiers")
  set_target_properties(whiteroom PROPERTIES
    OUTPUT_NAME WhiteRoom
    MACOSX_BUNDLE ON
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/ios/Info.plist.in
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER io.github.isnotnullable.whiteroom
    XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME AppIcon
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic)
endif()
