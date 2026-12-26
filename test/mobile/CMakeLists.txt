# The unit tests that a mobile target runs, a project of its own (docs/CROSS_COMPILING.md, ADR-022):
#
#   cmake -S test/mobile -B build-ios-sim -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake
#   cmake --build build-ios-sim
#   xcrun simctl spawn booted build-ios-sim/webfront_mobile_tests
#
# The main project's tests need what a phone has not (a process to start, the repository's files, a browser), and its
# WEBFRONT_ENABLE_TESTING downloads tools of the build machine. This project builds the scenarios that exercise the
# library alone, from the same sources as test/unit: a scenario that does not compile or does not pass on a mobile target
# is listed in the table of docs/CROSS_COMPILING.md rather than hidden here.
cmake_minimum_required(VERSION 3.31)
project(WebFrontMobileTests LANGUAGES CXX)

set(WEBFRONT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBFRONT_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../.." webfront)

set(_unit "${CMAKE_CURRENT_LIST_DIR}/../unit")
set(MOBILE_TESTS
    Main.cpp
    TlsTests.cpp ContentPolicyTests.cpp HTTPServerTests.cpp HTTPEncodingTests.cpp GzipExecutorTests.cpp AcceptEncodingTests.cpp
    GzipTests.cpp ModuleHTTPServerTests.cpp HTTPRoutesTests.cpp HTTPKeepAliveTests.cpp HTTPRangeTests.cpp EncodingsTests.cpp
    WebSocketTests.cpp MimeTypeTests.cpp JSFunctionTests.cpp TypeErasedFunctionTests.cpp MessagesTests.cpp
    BridgeContainersTests.cpp BridgeStructsTests.cpp BridgeBindingsTests.cpp IndexFSTests.cpp FileSystemTests.cpp
    UISubscribersTests.cpp ReadBindingTests.cpp ViewAssociationTests.cpp BridgeStateTests.cpp BroadcastTests.cpp SpaceTests.cpp
    WebLinkTests.cpp ChannelTransportTests.cpp DirectResourcesTests.cpp DirectBridgeTests.cpp JsFunctionSenderTests.cpp
    ApplicationTaskTests.cpp DeferredCallTests.cpp StructuredShutdownTests.cpp BridgeLightTests.cpp BridgeLightPage.cpp
    EmbeddedCoreAssetsTests.cpp GraphicsMobileTests.cpp UIKitFrontendTests.cpp AndroidSessionTests.cpp AndroidSceneTests.cpp AndroidInputTests.cpp
    UIKitSceneTests.cpp AndroidFrontendTests.cpp)
list(TRANSFORM MOBILE_TESTS PREPEND "${_unit}/")

add_executable(webfront_mobile_tests ${MOBILE_TESTS})
target_link_libraries(webfront_mobile_tests PRIVATE WebFront::Bdd WebFront_warnings WebFront_options WebFront)
target_include_directories(webfront_mobile_tests PRIVATE "${_unit}")
# Where the scenarios read the repository's files (js/core, test/web/fixtures/tls). A device has not the build machine's paths:
# pass -DWEBFRONT_MOBILE_SOURCE_DIR=<directory on the device> and copy those files there (test/mobile/run-android.sh).
set(WEBFRONT_MOBILE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "Directory holding the repository's files, as seen by the tests")
target_compile_definitions(webfront_mobile_tests PRIVATE WEBFRONT_SOURCE_DIR="${WEBFRONT_MOBILE_SOURCE_DIR}")
set_target_properties(webfront_mobile_tests PROPERTIES MACOSX_BUNDLE OFF)

# GCC 15 for riscv64 reports, inside the standard library, accesses that these two files do not make (#498).
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv64")
  set_source_files_properties("${_unit}/MessagesTests.cpp" PROPERTIES COMPILE_OPTIONS "-Wno-error=null-dereference")
  set_source_files_properties("${_unit}/WebSocketTests.cpp" PROPERTIES COMPILE_OPTIONS "-Wno-error=array-bounds")
endif()

# A real application on the simulator: the page, resources and bridge of UIKitWKWebViewFrontend with no socket (RunUIKitDirectView.sh).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  add_executable(webfront_uikit_direct_view app/UIKitDirectView.cpp
      app/uikit-direct.html app/uikit-direct.mjs app/uikit-frame.html app/uikit-second.html app/uikit-second.mjs)
  set_source_files_properties(app/uikit-direct.html app/uikit-direct.mjs app/uikit-frame.html app/uikit-second.html app/uikit-second.mjs PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_link_libraries(webfront_uikit_direct_view PRIVATE WebFront WebFront_warnings WebFront_options)
  webfront_link_uikit(webfront_uikit_direct_view)
  webfront_uikit_bundle(webfront_uikit_direct_view IDENTIFIER org.webfront.tests.uikit-direct-view)
endif()

# Lifecycle on the simulator: a lost web content process, a pending call, the background and the memory warning (RunUIKitLifecycle.sh).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  add_executable(webfront_uikit_lifecycle app/UIKitLifecycle.cpp app/uikit-lifecycle.html app/uikit-lifecycle.mjs)
  set_source_files_properties(app/uikit-lifecycle.html app/uikit-lifecycle.mjs PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_link_libraries(webfront_uikit_lifecycle PRIVATE WebFront WebFront_warnings WebFront_options)
  webfront_link_uikit(webfront_uikit_lifecycle)
  webfront_uikit_bundle(webfront_uikit_lifecycle IDENTIFIER org.webfront.tests.uikit-lifecycle)
endif()

# A native scene with the page over it or beside it, drawn by the Metal engine of the example (UIKitSurface.hpp, RunUIKitScene.sh).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  configure_file("${CMAKE_CURRENT_LIST_DIR}/../../js/regions/index.mjs" "${CMAKE_CURRENT_BINARY_DIR}/scene/regions.mjs" COPYONLY)
  set(_scene_page app/uikit-scene.html app/uikit-scene.mjs "${CMAKE_CURRENT_BINARY_DIR}/scene/regions.mjs")
  add_executable(webfront_uikit_scene app/UIKitScene.cpp ${_scene_page})
  set_source_files_properties(${_scene_page} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_include_directories(webfront_uikit_scene PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../examples")
  target_link_libraries(webfront_uikit_scene PRIVATE WebFront WebFront_warnings WebFront_options)
  webfront_link_uikit(webfront_uikit_scene)
  webfront_uikit_bundle(webfront_uikit_scene IDENTIFIER org.webfront.tests.uikit-scene)
endif()

# The C++ of a SwiftUI application, which RunIosSwiftUI.sh links with its Swift (docs/IOS.md).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  add_library(webfront_swiftui_host STATIC swiftui/Host.cpp)
  target_link_libraries(webfront_swiftui_host PRIVATE WebFront WebFront_warnings WebFront_options)
  webfront_link_uikit(webfront_swiftui_host)
endif()

# The shared Jasmine specs of test/web over the direct view, against the same C++ callbacks (RunUIKitJasmine.sh, #1131).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(_web "${CMAKE_CURRENT_LIST_DIR}/../web")
  add_executable(webfront_uikit_jasmine app/UIKitJasmine.cpp "${_web}/JasmineCore.cpp" "${_web}/JasmineCallbacks.cpp" "${_web}/JasmineLists.cpp"
      "${_web}/JasmineBitsets.cpp" "${_web}/JasmineRoutes.cpp" "${_web}/RestartableServer.cpp" "${_unit}/BridgeLightPage.cpp")
  target_compile_definitions(webfront_uikit_jasmine PRIVATE WEBFRONT_TEST_FRONTEND=webfront::frontend::UIKitWKWebViewFrontend WEBFRONT_TEST_SECONDS=300
      WEBFRONT_TEST_MEDIA_FILE="${_web}/fixtures/media/seek.webm")
  target_link_libraries(webfront_uikit_jasmine PRIVATE WebFront WebFront_warnings WebFront_options)
  webfront_mcp_view(webfront_uikit_jasmine NAME probe ENTRY "${_web}/fixtures/mcp-view/view.html")
  webfront_link_uikit(webfront_uikit_jasmine)
  webfront_uikit_bundle(webfront_uikit_jasmine IDENTIFIER org.webfront.tests.uikit-jasmine)
endif()
