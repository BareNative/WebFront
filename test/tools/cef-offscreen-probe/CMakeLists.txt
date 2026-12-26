# What the pinned CEF hands to a windowless view on this machine (docs/CEF_OFFSCREEN.md): a project of its own, built only when
# someone probes a system, a driver or a new CEF version. Linux only so far.
#   cmake -S test/tools/cef-offscreen-probe -B build-probe -DCMAKE_BUILD_TYPE=Release && cmake --build build-probe -j
cmake_minimum_required(VERSION 3.31)
project(WebFrontCefOffscreenProbe LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The off-screen probe reads DMA-BUF planes: it is written for Linux only (docs/CEF_OFFSCREEN.md)")
endif()

set(WEBFRONT_EMBED_CEF ON CACHE BOOL "" FORCE)
set(WEBFRONT_CEF_REASON "probe of CEF itself" CACHE STRING "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." webfront)
find_package(Vulkan REQUIRED)

add_executable(WebFrontCefOffscreenProbe OffscreenProbe.cpp)
target_link_libraries(WebFrontCefOffscreenProbe PRIVATE WebFront::WebFront Vulkan::Vulkan)
setup_cef_for_target(WebFrontCefOffscreenProbe)
