# The floor of the start-up and memory measurements (docs/PERFORMANCE.md), a project of its own so that it is built only
# when someone measures: cmake -S test/tools/startup-baseline -B build-baseline -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.31)
project(WebFrontStartupBaseline LANGUAGES CXX)

add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." webfront)

add_executable(WebFrontStartupBaseline StartupBaseline.cpp)
target_link_libraries(WebFrontStartupBaseline PRIVATE WebFront::WebFront)
webfront_embed_directory(WebFrontStartupBaseline ui CLASS StartupBaselineUI NAMESPACE startup_baseline)
