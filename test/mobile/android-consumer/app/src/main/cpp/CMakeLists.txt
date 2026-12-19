# The application's native library, compiled by its own NDK build from the headers of the AAR (Prefab): nothing of WebFront is linked.
cmake_minimum_required(VERSION 3.22)
project(WebFrontAndroidConsumer LANGUAGES CXX)

find_package(webfront REQUIRED CONFIG)

add_library(consumer SHARED consumer.cpp)
target_compile_features(consumer PRIVATE cxx_std_23)
# What the headers need and a header-only Prefab module cannot carry: the application sets it (docs/DISTRIBUTION.md).
target_compile_definitions(consumer PRIVATE STDNET_USE_STDEXEC=1)
target_link_libraries(consumer PRIVATE webfront::webfront)
