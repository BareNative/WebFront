// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — examples
// Role: Shows a stream of images of the host in the page: JPEG frames, or pixels with --raw or without a JPEG library.
// Thread: multi-thread | Alloc: unrestricted
// LLM: example; see ImageStreamHost.hpp and docs/IMAGE_STREAMS.md

#include "../PortOption.hpp"
#include "ImageStreamHost.hpp"

#include <string_view>

int main(int argc, char** argv) {
    if (!webfront::demo::applyPortOption(argc, argv))
        return 2;
    const bool raw = argc == 2 && std::string_view(argv[1]) == "--raw";
    if (argc > 1 && !raw) {
        std::cerr << "usage: WebFrontImageStream [--raw] [--port <n>]\n";
        return 2;
    }
    imagestream::Source source;  // before the application: its callbacks read it
    webfront::WebFront  app;
    imagestream::serve(app, source, raw);
    app.show();
    return 0;
}
