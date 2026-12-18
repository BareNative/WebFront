// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-19
//
// WebFront — frontend
// Role: The NativeWebView alias selecting the opt-in native web view of the current platform.
// Thread: ui-loop | Alloc: zero-hot-path
// LLM: aliases only; availability follows the WEBFRONT_EMBED_* options

#pragma once

#include "../Platform.hpp"
#include "Action.hpp"

#if WEBFRONT_TARGET_WINDOWS
    #include "WebView2.hpp"
#elif WEBFRONT_TARGET_MACOS
    #include "WKWebView.hpp"
#elif WEBFRONT_TARGET_LINUX
    #include "WebKitGTK.hpp"
#else
    #include <stdexcept>
    #include <string>
    #include <string_view>
#endif

// A platform that is none of the three desktops has no native alias to a desktop adapter: Android and iOS, which the
// compiler takes for a Linux and a Darwin, get a declared frontend that reports its absence (ADR-007).
namespace webfront::frontend {

/**
 * @brief True when this platform's native web view engine is compiled in (WEBFRONT_EMBED_WEBKITGTK on Linux,
 * WEBFRONT_EMBED_WEBVIEW2 on Windows, WEBFRONT_EMBED_WKWEBVIEW on macOS).
 *
 * It says nothing about the session: a native window can still fail at run time, for instance without a display.
 * NativeOrBrowserFrontend handles that case.
 */
#if (WEBFRONT_TARGET_WINDOWS && defined(WEBFRONT_EMBED_WEBVIEW2)) || (WEBFRONT_TARGET_MACOS && defined(WEBFRONT_EMBED_WKWEBVIEW))                              \
    || (WEBFRONT_TARGET_LINUX && defined(WEBFRONT_EMBED_WEBKITGTK))
inline constexpr bool nativeWebViewAvailable = true;
#else
inline constexpr bool nativeWebViewAvailable = false;
#endif

#if WEBFRONT_TARGET_WINDOWS
/** @brief Opt-in Windows web view; availability and options are those of WebView2Frontend. */
using NativeWebViewFrontend = WebView2Frontend;
#elif WEBFRONT_TARGET_MACOS
/** @brief Opt-in macOS web view; availability and options are those of WKWebViewFrontend. */
using NativeWebViewFrontend = WKWebViewFrontend;
#elif WEBFRONT_TARGET_LINUX
/** @brief Opt-in Linux web view; availability and options are those of WebKitGTKFrontend. */
using NativeWebViewFrontend = WebKitGTKFrontend;
#else
namespace detail {
/// Why no web view opens on a platform without a desktop adapter.
[[nodiscard]] inline std::string noNativeWebViewReason() {
    if (platform::mobile)
        return std::string("WebFront has no web view frontend for ") + platform::name
               + " yet: the desktop adapters (WebView2, WKWebView on AppKit, WebKitGTK) do not exist there";
    return "no native web view exists for this platform";
}
}  // namespace detail

/**
 * @brief The native web view of a platform that has none: declared, so that the aliases built on it exist everywhere,
 * and throwing its diagnostic when initialized or opened (ADR-007).
 */
struct NativeWebViewFrontend {
    static constexpr Action action{Action::closeServerAfterOpen};

    static void initialize() {
        throw std::runtime_error(detail::noNativeWebViewReason());
    }
    static void open(std::string_view, std::string_view) {
        initialize();
    }
};
#endif

}  // namespace webfront::frontend
