// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// WebFront — test tools
// Role: The smallest embedded window: the floor against which start-up time and memory are measured (docs/PERFORMANCE.md).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measuring baseline, not a tutorial; keep its pages free of frameworks

#include <StartupBaselineUI.hpp>
#include <webfront/WebFront.hpp>

#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    using App = webfront::BasicWF<webfront::NetProvider,
                                  webfront::fs::DefaultFSWith<startup_baseline::StartupBaselineUI>,
                                  webfront::http::DefaultBuffersPolicy,
                                  webfront::frontend::NativeOrBrowserFrontend>;
    if (argc > 2) {
        std::cerr << "Usage: WebFrontStartupBaseline [index.html | canvas.html]; WEBFRONT_PORT chooses the port\n";
        return 2;
    }
    try {
        App app;
        app.show(argc == 2 ? std::string_view{argv[1]} : std::string_view{"index.html"});
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
