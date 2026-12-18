# webfront_link_uikit(<target>): the iOS and iPadOS frontend, UIKitWKWebViewFrontend (docs/IOS.md), an opt-in of the target.
#
# It needs Xcode's Clang, an iOS deployment target of 16.4 or later, and links UIKit and WebKit: nothing is downloaded and no
# compiled WebFront code is added (ADR-033). webfront_uikit_bundle(<target> IDENTIFIER <id>) makes the target an application bundle
# with the Info.plist that declares the scene of frontend/UIKitHost.hpp.
include_guard(GLOBAL)

function(webfront_link_uikit target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        message(FATAL_ERROR "webfront_link_uikit(${target}): UIKitWKWebViewFrontend is for iOS and iPadOS (CMAKE_SYSTEM_NAME is '${CMAKE_SYSTEM_NAME}'); see cmake/toolchains/ios.cmake")
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "webfront_link_uikit(${target}) requires Clang with Apple Blocks support")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "16.4")
        message(FATAL_ERROR "webfront_link_uikit(${target}) requires CMAKE_OSX_DEPLOYMENT_TARGET >= 16.4")
    endif()
    find_library(WEBFRONT_UIKIT_FRAMEWORK UIKit REQUIRED)
    find_library(WEBFRONT_UIKIT_WEBKIT_FRAMEWORK WebKit REQUIRED)
    find_library(WEBFRONT_UIKIT_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    target_compile_definitions(${target} PUBLIC WEBFRONT_EMBED_UIKIT)
    target_compile_options(${target} PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:-fblocks>")
    target_link_libraries(${target} PUBLIC "${WEBFRONT_UIKIT_FRAMEWORK}" "${WEBFRONT_UIKIT_WEBKIT_FRAMEWORK}" "${WEBFRONT_UIKIT_FOUNDATION_FRAMEWORK}")
endfunction()

function(webfront_uikit_bundle target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "IDENTIFIER;NAME;ALLOW_LOCAL_NETWORKING" "")
    if(NOT ARG_IDENTIFIER)
        message(FATAL_ERROR "webfront_uikit_bundle(${target}) requires IDENTIFIER <reverse-dns bundle identifier>")
    endif()
    if(NOT ARG_NAME)
        set(ARG_NAME "${target}")
    endif()
    set(WEBFRONT_UIKIT_BUNDLE_NAME "${ARG_NAME}")
    set(WEBFRONT_UIKIT_ATS "")
    if(ARG_ALLOW_LOCAL_NETWORKING)
        set(WEBFRONT_UIKIT_ATS "<key>NSAppTransportSecurity</key><dict><key>NSAllowsLocalNetworking</key><true/></dict>")
    endif()
    set(plist "${CMAKE_CURRENT_BINARY_DIR}/${target}-Info.plist")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WebFrontUIKitInfo.plist.in" "${plist}" @ONLY)
    set_target_properties(${target} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_IDENTIFIER}"
        MACOSX_BUNDLE_INFO_PLIST "${plist}")
endfunction()
