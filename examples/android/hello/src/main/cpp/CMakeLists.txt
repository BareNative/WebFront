# The application's native library, compiled by its own NDK build from the headers of the AAR (Prefab): nothing of WebFront is linked.
cmake_minimum_required(VERSION 3.22)
project(WebFrontHelloAndroid LANGUAGES CXX)

find_package(webfront REQUIRED CONFIG)

add_library(hello SHARED hello.cpp)
target_compile_features(hello PRIVATE cxx_std_23)
# What the headers need and a header-only Prefab module cannot carry: the application sets it (docs/ANDROID.md).
target_compile_definitions(hello PRIVATE STDNET_USE_STDEXEC=1 WEBFRONT_EMBED_ANDROID_WEBVIEW)
target_link_libraries(hello PRIVATE webfront::webfront)
