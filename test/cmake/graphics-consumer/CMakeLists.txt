# A project outside WebFront's tree that uses the graphics contract (ADR-031) with a host of its own: no graphics SDK,
# JNI, UIKit nor CEF. Beside it, a unit that includes webfront/Bridge.hpp alone and an application without graphics.
cmake_minimum_required(VERSION 3.31)
project(WebFrontGraphicsConsumer LANGUAGES CXX)

set(WEBFRONT_SOURCE_DIR "" CACHE PATH "Path of the WebFront checkout")
if(CPM_MODULE)
    # A nested consumer configure reuses the already downloaded CPM module offline.
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/cmake")
    get_filename_component(cpm_filename "${CPM_MODULE}" NAME)
    file(COPY_FILE "${CPM_MODULE}" "${CMAKE_BINARY_DIR}/cmake/${cpm_filename}" ONLY_IF_DIFFERENT)
endif()
add_subdirectory("${WEBFRONT_SOURCE_DIR}" webfront)

# The feature stays optional: no header outside the component includes it, but its adapters (frontend/*Surface.hpp) and the window over them.
file(GLOB_RECURSE headers "${WEBFRONT_SOURCE_DIR}/include/webfront/*.hpp")
foreach(header IN LISTS headers)
    if(header MATCHES "/components/graphics/")
        continue()
    endif()
    # The adapters that are the graphics component's own: each joins it to a toolkit, and nothing includes them.
    if(header MATCHES "/frontend/(AndroidInput|AndroidScene|AndroidSurface|CEFOffscreen|CEFOffscreenInput|SceneWindow|UIKitScene|UIKitSurface|WebKitGTKSurface|WKWebViewSurface|WebView2Surface)\\.hpp$")
        continue()
    endif()
    file(STRINGS "${header}" includes REGEX "#[ \t]*include.*graphics/")
    if(includes)
        message(FATAL_ERROR "${header} includes the optional graphics component: ${includes}")
    endif()
endforeach()

add_executable(graphics_consumer host.cpp)
target_link_libraries(graphics_consumer PRIVATE WebFront::WebFront)

add_executable(plain_consumer plain.cpp bridge.cpp)
target_link_libraries(plain_consumer PRIVATE WebFront::WebFront)
