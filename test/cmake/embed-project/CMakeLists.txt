# A parent project that takes WebFront with FetchContent, without its tests, and embeds an interface developed with wf when it
# is built: webfront-wf is compiled, runs `wf embed` with the web engine of the system, and the header is found (#1224).
cmake_minimum_required(VERSION 3.31)
project(WebFrontEmbedProjectConsumer LANGUAGES CXX)

set(WEBFRONT_SOURCE_DIR "" CACHE PATH "Path of the WebFront checkout")
set(UI_PROJECT "" CACHE PATH "The wf project of the interface")
if(CPM_MODULE)
    # A nested consumer configure reuses the already downloaded CPM module offline.
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/cmake")
    get_filename_component(cpm_filename "${CPM_MODULE}" NAME)
    file(COPY_FILE "${CPM_MODULE}" "${CMAKE_BINARY_DIR}/cmake/${cpm_filename}" ONLY_IF_DIFFERENT)
endif()
include(FetchContent)
FetchContent_Declare(WebFront SOURCE_DIR "${WEBFRONT_SOURCE_DIR}")
FetchContent_MakeAvailable(WebFront)

add_executable(embed_project main.cpp)
target_link_libraries(embed_project PRIVATE WebFront::WebFront)
webfront_embed_project(embed_project PROJECT "${UI_PROJECT}" PROVIDER GreetingUI)
