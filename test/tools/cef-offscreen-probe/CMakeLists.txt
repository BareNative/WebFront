# What the pinned CEF hands to a windowless view on this machine (docs/CEF_OFFSCREEN.md): a project of its own, built only when
# someone probes a system, a driver or a new CEF version. Linux, macOS and Windows.
#   cmake -S test/tools/cef-offscreen-probe -B build-probe -DCMAKE_BUILD_TYPE=Release && cmake --build build-probe -j
cmake_minimum_required(VERSION 3.31)
project(WebFrontCefOffscreenProbe LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin|Windows)$")
    message(FATAL_ERROR "The off-screen probe reads DMA-BUF planes, an IOSurface or a D3D11 texture: it is written for Linux, macOS and Windows (docs/CEF_OFFSCREEN.md)")
endif()

# CEF's wrapper is built with the static runtime; WebFront chooses it for its own build only.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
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
    if(WIN32)
        target_link_libraries(WebFrontCefOffscreenProbe PRIVATE d3d11 dxgi)
    endif()
endif()
setup_cef_for_target(WebFrontCefOffscreenProbe)
