// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-26
//
// WebFront — tests/driver
// Role: Frontend of the test driver: serves a project without opening a window.
// Thread: ui-loop | Alloc: heap-init
// LLM: test driver; satisfies FrontendType

#pragma once
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <type_traits>

namespace webfront::testdriver {
// Rendering stays visible in daily runs; repeated openings are reduced by sharing sessions, not by hiding windows.
inline constexpr bool visibleWindows = true;

// WEBFRONT_TEST_DISCREET_WINDOWS=1: the windows are drawn but transparent, and leave the keyboard and the front to the person
// using the machine (ViewOptions::discreet, WKWebView only). The macOS runner of a maintainer's own Mac sets it.
inline bool discreetWindows() {
    static const bool asked = [] {
#if defined(_MSC_VER)
        // std::getenv is deprecated for MSVC (C4996, an error with /WX); _dupenv_s copies the value.
        char*       value = nullptr;
        std::size_t size  = 0;
        if (_dupenv_s(&value, &size, "WEBFRONT_TEST_DISCREET_WINDOWS") != 0 || !value)
            return false;
        const bool discreet = std::string_view(value) == "1";
        std::free(value);
        return discreet;
#else
        const char* value = std::getenv("WEBFRONT_TEST_DISCREET_WINDOWS");
        return value && std::string_view(value) == "1";
#endif
    }();
    return asked;
}

// The start delay of WebView2 in the tests. They follow each other on one profile, and the engine gives no view before the browser
// of the previous one has ended: 10 s on a loaded machine, up to 32 s (#1115).
inline constexpr std::chrono::seconds webView2StartDelay{90};

template <typename Frontend>
struct TestFrontend : Frontend {
    using Frontend::open;
    static void open(std::string_view port, std::string_view page) {
        open("127.0.0.1", port, page, ContentPolicy{});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const ContentPolicy& policy = {}) {
        open(address, port, page, policy, WindowOptions{});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const ContentPolicy& policy, const WindowOptions& window) {
        open(address, port, page, policy, window, ViewLaunch{});
    }
    // The launch proof reaches the engine as it does in an application: the suite runs the same association.
    static void open(std::string_view     address,
                     std::string_view     port,
                     std::string_view     page,
                     const ContentPolicy& policy,
                     const WindowOptions& window,
                     const ViewLaunch&    launch) {
        // Rendering stays visible where the frontend can hide its window; the Linux engines use one Xvfb display around a
        // complete suite and their native windows stay real.
        if constexpr (requires { Frontend::startingOptions(); }) {
            auto options          = Frontend::startingOptions();  // the provider's settings, then the ones of the call
            options.contentPolicy = policy;
            options.window        = window;
            options.launch        = launch;
            if constexpr (requires { options.visible = visibleWindows; })
                options.visible = visibleWindows;
            if constexpr (requires { options.discreet = discreetWindows(); })
                options.discreet = discreetWindows();
            if constexpr (std::same_as<decltype(options), frontend::WebView2Options>)
                options.startupTimeout = std::max<std::chrono::milliseconds>(options.startupTimeout, webView2StartDelay);
            Frontend::open(address, port, page, options);
        } else {
            Frontend::open(address, port, page, policy, window, launch);
        }
    }
};
}  // namespace webfront::testdriver
