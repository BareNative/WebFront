// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — core
// Role: Names the target platform once: desktop Windows, macOS and Linux, or the mobile Android and iOS family.
// Thread: thread-safe | Alloc: zero-hot-path
// LLM: Android defines __linux__ and iOS __APPLE__; frontend selection tests these macros, never the compiler's own

#pragma once

#if defined(__APPLE__)
    #include <TargetConditionals.h>
#endif

// Exactly one WEBFRONT_TARGET_* is 1, or none on a platform WebFront does not name. A mobile target is decided first:
// Android is a Linux and iOS a Darwin for the compiler, and neither has the desktop's windows, toolkits or commands.
//
// WEBFRONT_TARGET_ANDROID and WEBFRONT_TARGET_IOS may be defined beforehand by a build that checks the mobile guards
// on a desktop host; an application never defines them.
#if !defined(WEBFRONT_TARGET_ANDROID)
    #if defined(__ANDROID__)
        #define WEBFRONT_TARGET_ANDROID 1
    #else
        #define WEBFRONT_TARGET_ANDROID 0
    #endif
#endif

// iOS, iPadOS and the other systems of that family (TARGET_OS_IPHONE also covers tvOS, watchOS, visionOS and Catalyst).
#if !defined(WEBFRONT_TARGET_IOS)
    #if defined(__APPLE__) && TARGET_OS_IPHONE
        #define WEBFRONT_TARGET_IOS 1
    #else
        #define WEBFRONT_TARGET_IOS 0
    #endif
#endif

#if WEBFRONT_TARGET_ANDROID && WEBFRONT_TARGET_IOS
    #error "WEBFRONT_TARGET_ANDROID and WEBFRONT_TARGET_IOS cannot both be set"
#endif

#if WEBFRONT_TARGET_ANDROID || WEBFRONT_TARGET_IOS
    #define WEBFRONT_TARGET_MOBILE  1
    #define WEBFRONT_TARGET_WINDOWS 0
    #define WEBFRONT_TARGET_MACOS   0
    #define WEBFRONT_TARGET_LINUX   0
#else
    #define WEBFRONT_TARGET_MOBILE 0
    #if defined(_WIN32)
        #define WEBFRONT_TARGET_WINDOWS 1
    #else
        #define WEBFRONT_TARGET_WINDOWS 0
    #endif
    #if defined(__APPLE__)
        #define WEBFRONT_TARGET_MACOS 1
    #else
        #define WEBFRONT_TARGET_MACOS 0
    #endif
    #if defined(__linux__)
        #define WEBFRONT_TARGET_LINUX 1
    #else
        #define WEBFRONT_TARGET_LINUX 0
    #endif
#endif

// The three desktops whose native web view and system browser WebFront opens.
#if WEBFRONT_TARGET_WINDOWS || WEBFRONT_TARGET_MACOS || WEBFRONT_TARGET_LINUX
    #define WEBFRONT_TARGET_DESKTOP 1
#else
    #define WEBFRONT_TARGET_DESKTOP 0
#endif

namespace webfront::platform {

inline constexpr bool android = WEBFRONT_TARGET_ANDROID;
inline constexpr bool ios     = WEBFRONT_TARGET_IOS;
/// Android or iOS: the system owns the main loop and the application's view, and no desktop frontend exists.
inline constexpr bool mobile  = WEBFRONT_TARGET_MOBILE;
inline constexpr bool windows = WEBFRONT_TARGET_WINDOWS;
inline constexpr bool macos   = WEBFRONT_TARGET_MACOS;
/// Desktop and embedded Linux, never Android.
inline constexpr bool linux_  = WEBFRONT_TARGET_LINUX;
inline constexpr bool desktop = WEBFRONT_TARGET_DESKTOP;

/// The name used in diagnostics.
inline constexpr const char* name = android ? "Android" : ios ? "iOS" : windows ? "Windows" : macos ? "macOS" : linux_ ? "Linux" : "this platform";

}  // namespace webfront::platform
