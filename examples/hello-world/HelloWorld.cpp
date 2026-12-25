// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2022-02-03
//
// WebFront — examples
// Role: Minimal example: a C++ callback called from the browser, served by an embedded page.
// Thread: ui-loop | Alloc: unrestricted
// LLM: smallest complete application; the README quick start must stay in step with it

#include <webfront/WebFront.hpp>

// Switching to a native window with the web engine of the system only changes this alias; the engine is enabled at configure
// time when its dependencies are found (Linux: libwebkitgtk-6.0-dev):
//   using App = webfront::WebFrontWithFrontend<webfront::frontend::NativeWebViewFrontend>;
// CEFFrontend (an embedded Chromium, downloaded and shipped with the application) is a last resort: docs/FRONTENDS.md.
using App = webfront::WebFront;

// LCOV_EXCL_START - interactive example; its page is served and verified by the unit tests.
int main() {
    App app;
    app.show();
}
// LCOV_EXCL_STOP
