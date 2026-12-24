# The embedding project's CMP0155 setting (module scanning by default), read before this file's own
# cmake_minimum_required resets the policies; empty when unknown or set.
if(CMAKE_VERSION VERSION_LESS "3.31")
    message(FATAL_ERROR
        "WebFront requires CMake 3.31 or newer (found ${CMAKE_VERSION}). "
        "See README.md#build-tools-on-lts-distributions for installation instructions.")
endif()
cmake_policy(GET CMP0155 WEBFRONT_PARENT_CMP0155)
cmake_minimum_required (VERSION 3.31)

# Top-level detection must precede project(): an embedding parent project owns global settings.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WEBFRONT_IS_TOP_LEVEL ON)
else()
    set(WEBFRONT_IS_TOP_LEVEL OFF)
endif()

option(BUILD_SHARED_LIBS "Enable compilation of shared libraries" OFF)
option(WEBFRONT_BUILD_EXAMPLES "Build the example applications" ${WEBFRONT_IS_TOP_LEVEL})
option(WEBFRONT_ENABLE_NATIVE_RENDERING "Build the native rendering example and the surface adapters whose dependencies are found (docs/NATIVE_RENDERING.md)" OFF)
option(WEBFRONT_DISTRIBUTION "Require WebKitGTK sandboxing for distribution (development disables it by default)" OFF)
option(WEBFRONT_GZIP_DIFFERENTIAL "Build test-only gzip/zlib differential checks" OFF)
option(WEBFRONT_USE_MDDLOG "Use the compiled mddlog diagnostic adapter" OFF)
# The experimental gate must be selected before project() probes the compiler.
if(WEBFRONT_USE_MDDLOG)
    include(cmake/MddlogPreProject.cmake)
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/webfront/WebFront.hpp")
set(VERSION_STRING_REGEX "inline constexpr std::string_view version = \"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/webfront/WebFront.hpp" VERSION_STRING REGEX ${VERSION_STRING_REGEX})
string(REGEX MATCH "([0-9]+\\.[0-9]+\\.[0-9]+)" VERSION_STRING "${VERSION_STRING}")
project(WebFront LANGUAGES CXX VERSION ${VERSION_STRING})
# After project(): a toolchain file's variables are then visible, as they were to the former option() calls.
include(cmake/WebFrontTestOptions.cmake)
webfront_declare_test_options(${WEBFRONT_IS_TOP_LEVEL})

# The examples are desktop applications (a console, a window, the system browser): a mobile target builds the library only.
if(WEBFRONT_BUILD_EXAMPLES AND CMAKE_SYSTEM_NAME MATCHES "^(Android|iOS)$")
    message(STATUS "WebFront: the examples are desktop applications and are not built for ${CMAKE_SYSTEM_NAME}")
    set(WEBFRONT_BUILD_EXAMPLES OFF)
endif()

include(cmake/Frontends.cmake)
# Applications need no -DWEBFRONT_EMBED_* option: unless the user decided, this platform's native window
# engine is enabled when its dependencies are present. Test and fuzzing builds keep explicit selection.
if(NOT WEBFRONT_ENABLE_TESTING AND NOT WEBFRONT_ENABLE_FUZZING)
    set(WEBFRONT_AUTODETECT_NATIVE_DEFAULT ON)
else()
    set(WEBFRONT_AUTODETECT_NATIVE_DEFAULT OFF)
endif()
option(WEBFRONT_AUTODETECT_NATIVE "Enable the native window engine of this platform when its dependencies are found" ${WEBFRONT_AUTODETECT_NATIVE_DEFAULT})
if(WEBFRONT_AUTODETECT_NATIVE)
    webfront_autodetect_native_frontends()
endif()
webfront_declare_frontend_options()

# The library requires threads; consumers inherit the flag through the WebFront target.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_library(WebFront INTERFACE)
add_library(WebFront::WebFront ALIAS WebFront)
# The public test framework (WebFront::Bdd, webfront_bdd_discover_tests), which WebFront's own tests use.
include(cmake/WebFrontBddTarget.cmake)
if(WEBFRONT_DISTRIBUTION)
    target_compile_definitions(WebFront INTERFACE WEBFRONT_DISTRIBUTION=1)
endif()
include(cmake/WebFrontDistribution.cmake)
if(WEBFRONT_EMBED_WEBKITGTK AND WEBFRONT_IS_TOP_LEVEL)
    if(WEBFRONT_DISTRIBUTION)
        message(NOTICE "WebFront WebKitGTK: DISTRIBUTION mode, sandbox required. Package the application profile; see docs/WEBKITGTK.md.")
    else()
        message(NOTICE "WebFront WebKitGTK default: DEVELOPMENT (per-target distribution may override), sandbox disabled for native views. Select -DWEBFRONT_DISTRIBUTION=ON for distribution; see docs/WEBKITGTK.md.")
    endif()
endif()
target_link_libraries(WebFront INTERFACE Threads::Threads)
# dlopen/dlsym: the frontends' run-time loaded toolkits and the system browser's UI loop (needs -ldl before glibc 2.34)
target_link_libraries(WebFront INTERFACE ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(WebFront INTERFACE shell32 bcrypt)
    # A unit that includes the library instantiates more templates than an object file holds by default with MSVC (error
    # C1128): the option belongs to whoever consumes the headers, as the installed package already says.
    if(MSVC)
        target_compile_options(WebFront INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/bigobj>")
    endif()
endif()

# Static linkage for CEF compatibility (a global setting: only the top-level project may choose it)
if(MSVC AND NOT WEBFRONT_USE_MDDLOG AND WEBFRONT_IS_TOP_LEVEL)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR}/cmake ${CMAKE_CURRENT_LIST_DIR}/js/core ${CMAKE_CURRENT_LIST_DIR}/test/cmake)
if(WEBFRONT_IS_TOP_LEVEL)
    include(StandardProjectSettings)
    include(PreventInSourceBuilds)
endif()
add_library(WebFront_options INTERFACE)
target_compile_features(WebFront_options INTERFACE cxx_std_23)
# The header-only library instantiates enough templates for the examples to exceed MSVC's default
# object-file section limit (error C1128).
target_compile_options(WebFront_options INTERFACE "$<$<CXX_COMPILER_ID:MSVC>:/bigobj>")
# Do not force-define __cpp_lib_format on the command line: unlike a header setting it after
# actually providing <format>, a command-line -D applies from the start of every translation
# unit, so other standard headers (e.g. <vector>) that gate their own <format> integration on
# this macro see it "on" before <format> has been included and fail to compile. Let each
# toolchain's own <version>/<format> define it accurately; include/webfront/details/C++20Support.hpp
# already falls back to a minimal std::format polyfill when a toolchain leaves it undefined.

add_library(WebFront_warnings INTERFACE)

include(Cache)

include(Linker)
configure_linker(WebFront_options)

include(CompilerWarnings)
set_project_warnings(WebFront_warnings)

include(Sanitizers)
enable_sanitizers(WebFront_options)

if(WEBFRONT_IS_TOP_LEVEL)
    include(Doxygen)
    enable_doxygen()

    include(StaticAnalyzers)
endif()
include(WebFrontDependencies)
# A package build (vcpkg, Conan) or a machine without network access gives the sources of the pinned dependencies; nothing is
# then downloaded, CPM included, unless a downloaded engine (CEF, the WebView2 SDK) is enabled (docs/DISTRIBUTION.md).
set(WEBFRONT_STDNET_SOURCE_DIR "" CACHE PATH "Sources of the pinned stdnet, instead of downloading them")
set(WEBFRONT_STDEXEC_SOURCE_DIR "" CACHE PATH "Sources of the pinned stdexec, instead of downloading them")
if(NOT WEBFRONT_STDNET_SOURCE_DIR OR WEBFRONT_EMBED_CEF OR (WEBFRONT_EMBED_WEBVIEW2 AND NOT WEBFRONT_WEBVIEW2_SDK_DIR))
    include(CPM)
endif()
if(WEBFRONT_STDEXEC_SOURCE_DIR)
    set(FETCHCONTENT_SOURCE_DIR_STDEXEC "${WEBFRONT_STDEXEC_SOURCE_DIR}")
endif()
# EXCLUDE_FROM_ALL: the install rules of stdnet would copy its headers beside WebFront's; WebFrontInstall.cmake installs them.
if(WEBFRONT_STDNET_SOURCE_DIR)
    add_subdirectory("${WEBFRONT_STDNET_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/stdnet" EXCLUDE_FROM_ALL)
    set(stdnet_SOURCE_DIR "${WEBFRONT_STDNET_SOURCE_DIR}")
else()
    CPMAddPackage(URI "gh:ambroise-leclerc/stdnet#${WEBFRONT_STDNET_REVISION}" EXCLUDE_FROM_ALL YES)
endif()
set(WEBFRONT_USAGE_TARGET WebFront)
webfront_include_frontend_support()

include(ModuleScan)
include(ApplicationUnit)
if(NOT WEBFRONT_IS_TOP_LEVEL)
    webfront_check_module_scan()
endif()

if(WEBFRONT_USE_MDDLOG)
    include(cmake/MddlogIntegration.cmake)
    webfront_add_mddlog()
endif()

# Warnings, sanitizers, coverage and linker choices (WebFront_warnings, WebFront_options) are opt-in per
# internal target, so they never leak into consuming projects; consumers only inherit the C++ standard.
target_compile_features(WebFront INTERFACE cxx_std_23)
target_link_libraries(WebFront INTERFACE stdnet::stdnet)
target_include_directories(WebFront INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
# Only define Windows version macros when building on Windows.
# Defining _WIN32_WINNT on non-Windows (e.g. WSL/Linux) breaks libstdc++ headers.
if (WIN32)
  # Prefer Windows 10 (0x0A00). Allow user override by predefining WINVER/_WIN32_WINNT.
  if (NOT DEFINED WINVER AND NOT DEFINED _WIN32_WINNT)
    target_compile_definitions(WebFront INTERFACE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  endif()
endif()

# Embedded asset regeneration target and CTest freshness checks.
include(WebFrontAssets)
webfront_add_embedded_assets()
# Opt-in consumer test registration; inclusion alone downloads nothing and registers no tests.
include(WebFrontJasmine)
# webfront_embed_directory(): an application's interface directory embedded as a provider, in pure CMake.
include(WebFrontEmbedDirectory)
include(WebFrontMcpView)
# webfront_embed_project(), webfront_add_wf_driver(): an interface developed with wf, compiled by the build of the application.
include(WebFrontEmbedProject)

# The webfront-agent launcher is gone (ADR-025): an application that enables automation serves MCP itself.
if(DEFINED WEBFRONT_BUILD_AUTOMATION OR DEFINED WEBFRONT_AUTOMATION_FRONTEND)
    message(WARNING "WEBFRONT_BUILD_AUTOMATION and WEBFRONT_AUTOMATION_FRONTEND no longer build anything: webfront-agent was removed. "
        "An application that calls webfront::automation::enableAutomation serves MCP itself (docs/AUTOMATION.md).")
endif()
# What an agent configuring a project must learn at once: the development model, and how it runs wf itself.
include(WebFrontAgentGuide)
webfront_announce_agent_support()
# webfront_write_sbom(): an application's SPDX bill of materials (docs/DISTRIBUTION.md).
include(WebFrontSbom)
# webfront_package(): an application's installer with CPack (docs/DISTRIBUTION.md).
include(WebFrontPackage)
# webfront_use_updater(): the optional verified updater, outside the core (docs/DISTRIBUTION.md).
include(WebFrontUpdater)
# webfront_link_video(): what the optional hardware video encoders need (docs/VIDEO.md).
include(WebFrontVideo)
# webfront_use_native_rendering(), webfront_link_graphics(): native rendering surfaces, opt in (docs/NATIVE_RENDERING.md).
include(WebFrontGraphics)
# webfront_link_uikit(): the iOS frontend, opt in (docs/IOS.md).
include(WebFrontUIKit)
# webfront_link_android_webview(): the Android frontend, opt in (docs/ANDROID.md).
include(WebFrontAndroid)
include(WebFrontSharedImages)

if(WEBFRONT_ENABLE_TESTING OR WEBFRONT_ENABLE_FUZZING)
  include(TestHardening)
endif()

if(WEBFRONT_ENABLE_FUZZING)
  add_subdirectory(test/fuzz)
endif()

# The host-loop example and its tests share one optional CUDA unit; the language is enabled here, above both.
if(WEBFRONT_ENABLE_TESTING OR WEBFRONT_BUILD_EXAMPLES)
  include(BoingCuda)
  webfront_enable_host_loop_cuda()
endif()

if(WEBFRONT_ENABLE_TESTING)
  enable_testing()
  add_subdirectory(test/unit)
  add_subdirectory(test/web)
endif()

if(WEBFRONT_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

# webfront-wf, which runs wf commands without interaction, for a project that uses the developer environment
# (docs/DEVELOPER_ENVIRONMENT.md). WebFront's tests already build theirs.
option(WEBFRONT_BUILD_WF_DRIVER "Build webfront-wf, the non-interactive driver of the developer environment" OFF)
if(WEBFRONT_BUILD_WF_DRIVER)
    webfront_add_wf_driver()
    set_target_properties(webfront-wf PROPERTIES EXCLUDE_FROM_ALL OFF)
endif()

# install() and find_package(WebFront): an embedding project owns its own installation (docs/DISTRIBUTION.md).
option(WEBFRONT_INSTALL "Generate the install rules of the WebFront package" ${WEBFRONT_IS_TOP_LEVEL})
if(WEBFRONT_INSTALL)
  include(WebFrontInstall)
endif()
