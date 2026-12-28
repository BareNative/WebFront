# The shared Jasmine specs of test/web over the direct view of Android, against the same C++ callbacks (#1079). WebFront comes from the AAR
# (Prefab); the sources of the callbacks are those of the repository, WEBFRONT_SOURCES.
cmake_minimum_required(VERSION 3.31)
project(WebFrontAndroidJasmine LANGUAGES CXX)

find_package(webfront REQUIRED CONFIG)

set(WEBFRONT_SOURCES "" CACHE PATH "the repository of WebFront")
set(_web "${WEBFRONT_SOURCES}/test/web")
if(NOT EXISTS "${_web}/JasmineFixture.hpp")
    message(FATAL_ERROR "pass -PwebfrontSources=<repository>")
endif()
add_library(jasmine SHARED jasmine.cpp "${_web}/JasmineCore.cpp" "${_web}/JasmineCallbacks.cpp" "${_web}/JasmineLists.cpp"
    "${_web}/JasmineBitsets.cpp" "${_web}/JasmineRoutes.cpp" "${_web}/RestartableServer.cpp" "${WEBFRONT_SOURCES}/test/unit/BridgeLightPage.cpp")
target_compile_features(jasmine PRIVATE cxx_std_23)
target_include_directories(jasmine PRIVATE "${_web}")
target_compile_definitions(jasmine PRIVATE STDNET_USE_STDEXEC=1 WEBFRONT_EMBED_ANDROID_WEBVIEW
    WEBFRONT_TEST_FRONTEND=webfront::frontend::AndroidWebViewFrontend WEBFRONT_TEST_SECONDS=300
    WEBFRONT_TEST_MEDIA_FILE="/data/data/org.webfront.jasmine/files/suite/seek.webm")
target_link_libraries(jasmine PRIVATE webfront::webfront log)
include("${WEBFRONT_SOURCES}/cmake/WebFrontMcpView.cmake")
webfront_mcp_view(jasmine NAME probe ENTRY "${_web}/fixtures/mcp-view/view.html")
