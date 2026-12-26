# SPDX-License-Identifier: MIT
# The test that uses the app in a simulator. A project of its own, so that the
# app does not have to be built again with it.
cmake_minimum_required(VERSION 3.24)
set(CMAKE_OSX_DEPLOYMENT_TARGET 15.1 CACHE STRING "")
project(whiteroom_use LANGUAGES C OBJC)
add_library(use MODULE use.m)
target_compile_options(use PRIVATE -fobjc-arc -fmodules)
target_link_libraries(use PRIVATE "-framework XCTest" "-framework UIKit" "-framework Foundation")
set_target_properties(use PROPERTIES
  BUNDLE ON
  BUNDLE_EXTENSION xctest
  XCODE_PRODUCT_TYPE com.apple.product-type.bundle.ui-testing
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER io.github.isnotnullable.whiteroom.use
  XCODE_ATTRIBUTE_GENERATE_INFOPLIST_FILE YES
  XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
