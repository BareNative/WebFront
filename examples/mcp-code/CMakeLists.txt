# Standalone, like the measure example (docs/APPLICATION_MCP.md, "Where an agent's script runs"):
#   cmake -S examples/mcp-code -B build-code -DCMAKE_BUILD_TYPE=Release && cmake --build build-code
# A script runs only in a window of the application, so build with a native engine (WebKitGTK on Linux, WKWebView, WebView2) or CEF.
cmake_minimum_required(VERSION 3.31)
project(WebFrontMcpCodeExample LANGUAGES CXX)

add_subdirectory(../.. webfront)
add_executable(WebFrontMcpCode McpCode.cpp)
target_link_libraries(WebFrontMcpCode PRIVATE WebFront::WebFront)
webfront_setup_frontends_for_target(WebFrontMcpCode)
