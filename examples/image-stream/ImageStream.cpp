// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — examples
// Role: Shows a stream of images of the host in the page, as JPEG or pixels, and with --vision the results of a detector.
// Thread: thread-safe | Alloc: unrestricted
// LLM: example; see ImageStreamHost.hpp, VisionHost.hpp and docs/IMAGE_STREAMS.md

#include "../PortOption.hpp"
#include "ImageStreamHost.hpp"
#include "VisionHost.hpp"

#include <memory>
#include <string_view>

int main(int argc, char** argv) {
    if (!webfront::demo::applyPortOption(argc, argv))
        return 2;
    bool raw = false, analyse = false;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--raw")
            raw = true;
        else if (argument == "--vision")
            analyse = true;
        else {
            std::cerr << "usage: WebFrontImageStream [--vision] [--raw] [--port <n>]\n";
            return 2;
        }
    }
    // What the callbacks read comes before the application: the source, then the analyser that reads it.
    imagestream::Source                     source;
    const std::unique_ptr<vision::Analyser> analyser = analyse ? std::make_unique<vision::Analyser>(source) : nullptr;
    webfront::WebFront                      app;
    if (analyser)
        vision::serve(app, *analyser, raw);
    else
        imagestream::serve(app, source, raw);
    app.show();
    return 0;
}
