# Prototype of the iOS frontend (#1091), a project of its own, for the simulator or a device:
#
#   cmake -S test/tools/ios-spike -B build-ios-spike -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake
#   cmake --build build-ios-spike
#   test/tools/ios-spike/run.sh build-ios-spike/WebFrontIosSpike.app direct   # or loopback
#
# It is a spike: no public API, and the build of WebFront does not include it.
cmake_minimum_required(VERSION 3.31)
project(WebFrontIosSpike LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    message(FATAL_ERROR "The spike is an iOS application: pass -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake")
endif()
set(WEBFRONT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." webfront)

add_executable(WebFrontIosSpike MACOSX_BUNDLE Spike.cpp spike.html module.js)
set_source_files_properties(spike.html module.js PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_link_libraries(WebFrontIosSpike PRIVATE WebFront::WebFront "-framework UIKit" "-framework WebKit" "-framework Foundation")
set_target_properties(WebFrontIosSpike PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.webfront.IosSpike"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "org.webfront.IosSpike")
