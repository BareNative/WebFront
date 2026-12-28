# What the pinned CEF hands to a windowless view on this machine (docs/CEF_OFFSCREEN.md): a project of its own, built only when
# someone probes a system, a driver or a new CEF version. Linux and macOS.
#   cmake -S test/tools/cef-offscreen-probe -B build-probe -DCMAKE_BUILD_TYPE=Release && cmake --build build-probe -j
cmake_minimum_required(VERSION 3.31)
project(WebFrontCefOffscreenProbe LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    message(FATAL_ERROR "The off-screen probe reads DMA-BUF planes or an IOSurface: it is written for Linux and macOS (docs/CEF_OFFSCREEN.md)")
endif()

set(WEBFRONT_EMBED_CEF ON CACHE BOOL "" FORCE)
set(WEBFRONT_CEF_REASON "probe of CEF itself" CACHE STRING "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." webfront)
if(NOT APPLE)
    find_package(Vulkan REQUIRED)
endif()

add_executable(WebFrontCefOffscreenProbe OffscreenProbe.cpp)
target_link_libraries(WebFrontCefOffscreenProbe PRIVATE WebFront::WebFront)
if(APPLE)
    # CEF looks for its framework in Contents/Frameworks of a bundle.
    set_target_properties(WebFrontCefOffscreenProbe PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_GUI_IDENTIFIER org.webfront.tests.cef-offscreen-probe)
    target_link_libraries(WebFrontCefOffscreenProbe PRIVATE "-framework AppKit" "-framework Metal" "-framework IOSurface")
else()
    target_link_libraries(WebFrontCefOffscreenProbe PRIVATE Vulkan::Vulkan)
endif()
setup_cef_for_target(WebFrontCefOffscreenProbe)
