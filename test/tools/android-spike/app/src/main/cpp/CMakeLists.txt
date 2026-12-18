# Native library of the Android prototype (#1081): the JNI echo of the direct mode and the library's server of the loopback
# mode. It is a spike: no public API, and the build of WebFront does not include it.
cmake_minimum_required(VERSION 3.31)
project(WebFrontAndroidSpike LANGUAGES CXX)
set(WEBFRONT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBFRONT_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../../../../../.." webfront)

add_library(spike SHARED spike.cpp)
target_link_libraries(spike PRIVATE WebFront::WebFront log)
