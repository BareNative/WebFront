# A consuming project of the installed WebFront package (find_package), as installed by cmake --install, by the vcpkg overlay
# port or by the Conan recipe: it builds Hello World and uses the public helpers of the package (docs/DISTRIBUTION.md).
cmake_minimum_required(VERSION 3.31)
project(WebFrontPackageConsumer LANGUAGES CXX VERSION 1.0.0)

set(HELLO_WORLD_SOURCE "" CACHE FILEPATH "examples/hello-world/HelloWorld.cpp of a WebFront checkout")
find_package(WebFront CONFIG REQUIRED)

add_executable(HelloWorld "${HELLO_WORLD_SOURCE}")
target_link_libraries(HelloWorld PRIVATE WebFront::WebFront)
webfront_use_native_window(HelloWorld)

# The helpers of the package work without a WebFront checkout.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/interface/index.html" "<!doctype html><title>x</title>\n")
webfront_embed_directory(HelloWorld "${CMAKE_CURRENT_BINARY_DIR}/interface" CLASS ConsumerAssets NAMESPACE consumer)
webfront_write_sbom(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/consumer.spdx.json" NAME consumer VERSION 1.0.0)
