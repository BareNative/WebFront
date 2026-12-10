# Standalone, like the PTY example (docs/APPLICATION_MCP.md):
#   cmake -S examples/mcp-measure -B build-measure -DCMAKE_BUILD_TYPE=Release && cmake --build build-measure
cmake_minimum_required(VERSION 3.31)
project(WebFrontMeasureExample LANGUAGES CXX)

add_subdirectory(../.. webfront)
add_executable(WebFrontMeasure Measure.cpp)
target_link_libraries(WebFrontMeasure PRIVATE WebFront::WebFront)
webfront_embed_directory(WebFrontMeasure ui CLASS MeasureUI NAMESPACE measure_example)
webfront_mcp_view(WebFrontMeasure NAME measure ENTRY ui/index.html)
