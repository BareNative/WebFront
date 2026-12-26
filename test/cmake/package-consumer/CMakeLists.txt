# A consuming project of the installed WebFront package (find_package), as installed by cmake --install, by the vcpkg overlay
# port or by the Conan recipe: it builds Hello World, uses the public helpers of the package and builds an MCP Apps view,
# which the application's MCP serves (docs/DISTRIBUTION.md).
cmake_minimum_required(VERSION 3.31)
project(WebFrontPackageConsumer LANGUAGES CXX VERSION 1.0.0)

set(HELLO_WORLD_SOURCE "" CACHE FILEPATH "examples/hello-world/HelloWorld.cpp of a WebFront checkout")
find_package(WebFront CONFIG REQUIRED)

add_executable(HelloWorld "${HELLO_WORLD_SOURCE}")
target_link_libraries(HelloWorld PRIVATE WebFront::WebFront)
webfront_use_native_window(HelloWorld)

# The helpers of the package work without a WebFront checkout.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/interface/index.html" "<!doctype html><title>x</title>\n")
webfront_embed_directory(HelloWorld "${CMAKE_CURRENT_BINARY_DIR}/interface" CLASS ConsumerAssets NAMESPACE consumer
    PACKAGES regions services store)
webfront_write_sbom(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/consumer.spdx.json" NAME consumer VERSION 1.0.0)

# The view needs files of the package beside its headers (the bundling module and the view's script). Running the program
# opens the application's MCP with it, and closes: it listens on the loopback only, on a port of the system's choosing.
add_executable(McpView mcp.cpp)
target_link_libraries(McpView PRIVATE WebFront::WebFront)
webfront_mcp_view(McpView NAME ping ENTRY view.html)
if(NOT CMAKE_CROSSCOMPILING)
    add_custom_command(TARGET McpView POST_BUILD COMMAND McpView VERBATIM)
endif()
