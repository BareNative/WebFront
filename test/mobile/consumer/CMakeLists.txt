# A minimal iOS application built from an installed WebFront, outside the repository (docs/IOS.md, ADR-033, RunIosConsumer.sh):
#
#   cmake -S test/mobile/consumer -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<prefix>/share/cmake/WebFront/toolchains/ios.cmake \
#         -DWebFront_DIR=<prefix>/share/cmake/WebFront
cmake_minimum_required(VERSION 3.31)
project(WebFrontIosConsumer LANGUAGES CXX)

find_package(WebFront CONFIG REQUIRED)

# The sources are those of the Hello World example: this project builds them from an installation, outside the repository's own build.
set(_hello "${CMAKE_CURRENT_LIST_DIR}/../../../examples/ios/hello")
add_executable(consumer "${_hello}/main.cpp" "${_hello}/index.html" "${_hello}/index.mjs")
set_source_files_properties("${_hello}/index.html" "${_hello}/index.mjs" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_compile_features(consumer PRIVATE cxx_std_23)
target_link_libraries(consumer PRIVATE WebFront::WebFront)
webfront_link_uikit(consumer)
webfront_uikit_bundle(consumer IDENTIFIER org.webfront.tests.consumer PRIVACY_MANIFEST)
