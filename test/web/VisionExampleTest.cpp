// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — tests/web
// Role: Runs the --vision page of the image stream example in a real engine: each image is drawn with its own results.
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test; the CTest timeout ends a page that draws nothing

#include "../../examples/image-stream/VisionHost.hpp"
#include "../driver/TestFrontend.hpp"

#include <iostream>
#include <string_view>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

int main(int argc, char** argv) {
    try {
        WEBFRONT_TEST_FRONTEND::initialize();  // CEF: a child process runs and ends here
        const bool raw = argc == 2 && std::string_view(argv[1]) == "--raw";
        if constexpr (!imagestream::encodesJpeg) {
            if (!raw) {
                std::cout << "skipped: built without a JPEG library\n";
                return 77;  // SKIP_RETURN_CODE: the case must not pass on pixels
            }
        }
        constexpr int wanted   = 5;
        int           frames   = 0;
        bool          failed   = false;
        std::uint32_t previous = 0;
        {
            imagestream::Source source;
            vision::Analyser    analyser(source);
            webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS>,
                                          webfront::testdriver::TestFrontend<WEBFRONT_TEST_FRONTEND>>
                app;
            vision::serve(app, analyser, raw, [&](std::uint32_t sequence, bool jpeg, std::vector<float> detections, std::vector<std::uint32_t> edges) {
                // The source paints an image from its number alone: the results the page drew must be those of that very image.
                const auto own   = vision::pack(vision::detect(imagestream::Source::paint(sequence).pixels));
                const bool drawn = edges == std::vector<std::uint32_t>{0xff00ff, 0x00ffff};
                if (detections != own || !drawn || jpeg == raw || sequence <= previous) {
                    std::cerr << "unexpected image " << sequence << ", jpeg " << jpeg << ", its own results " << (detections == own) << ", edges" << std::hex;
                    for (const auto edge : edges)
                        std::cerr << ' ' << edge;
                    std::cerr << std::dec << '\n';
                    failed = true;
                }
                previous = sequence;
                if (++frames == wanted)
                    app.requestClose();
            });
            app.show();
        }
        std::cout << frames << (raw ? " raw images" : " JPEG images") << " drawn with their results\n";
        return !failed && frames >= wanted ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
