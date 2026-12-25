// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: the one application type of code_engine_tests, with the window that --hidden keeps hidden (#976).
// Thread: ui-loop | Alloc: unrestricted
// LLM: both case files are one unit: declare App, UI and Frontend here only, a second declaration fails where a hidden view exists
#pragma once

#include "../driver/TestFrontend.hpp"
#include <webfront/WebFront.hpp>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace code_engine {

/// `--hidden` keeps the window hidden, on the frontends that have such a mode (WKWebView, WebView2).
inline bool hiddenWindow = false;

#if defined(WEBFRONT_TEST_HIDDEN_VIEW)
struct ViewChoice {
    static webfront::frontend::ViewOptions get() {
        webfront::frontend::ViewOptions options;
        options.visible  = !hiddenWindow;
        options.discreet = webfront::testdriver::discreetWindows();
    #if defined(_WIN32)
        options.startupTimeout = webfront::testdriver::webView2StartDelay;
    #endif
        return options;
    }
};
    #if defined(__APPLE__)
using Frontend = webfront::frontend::WKWebViewFrontendWithOptions<ViewChoice>;
    #else
using Frontend = webfront::frontend::WebView2FrontendWithOptions<ViewChoice>;
    #endif
#else
using Frontend = WEBFRONT_TEST_FRONTEND;
#endif

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS>, Frontend>;
using UI  = App::UI;

}  // namespace code_engine
