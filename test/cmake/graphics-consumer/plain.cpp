// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/cmake
// Role: An ordinary application, without graphics: it compiles and links as before the component existed.
// Thread: ui-loop | Alloc: unrestricted
// LLM: consumer fixture of the portability tier; never include a graphics header here

#include <webfront/WebFront.hpp>

void registerPage(webfront::BridgeFunctions& functions);

int main(int argc, char**) {
    if (argc > 1) {  // never taken by the test: it only proves that the application compiles and links
        webfront::WebFront app;
        auto               functions = webfront::bridgeFunctions(app);
        registerPage(functions);
        app.show("index.html");
    }
    return 0;
}
