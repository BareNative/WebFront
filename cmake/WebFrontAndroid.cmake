# webfront_link_android_webview(<target>): the Android frontend, AndroidWebViewFrontend (docs/ANDROID.md), an opt-in of the target.
#
# It needs the NDK's toolchain (CMAKE_SYSTEM_NAME Android, API 28 or later) and nothing else: the WebView is the system's, JNI is the NDK's,
# and no compiled WebFront code is added (ADR-033). The Java side is org.webfront.android.WebFrontView, in the AAR of the same version.
include_guard(GLOBAL)

function(webfront_link_android_webview target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
        message(FATAL_ERROR "webfront_link_android_webview(${target}): AndroidWebViewFrontend is for Android (CMAKE_SYSTEM_NAME is '${CMAKE_SYSTEM_NAME}'); see docs/CROSS_COMPILING.md")
    endif()
    if(CMAKE_SYSTEM_VERSION AND CMAKE_SYSTEM_VERSION VERSION_LESS "28")
        message(FATAL_ERROR "webfront_link_android_webview(${target}) requires Android API 28 or later (CMAKE_SYSTEM_VERSION is ${CMAKE_SYSTEM_VERSION})")
    endif()
    target_compile_definitions(${target} PUBLIC WEBFRONT_EMBED_ANDROID_WEBVIEW)
endfunction()
