// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: Runs the image stream example's page in a real engine and checks the images it draws, in both formats.
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test; the CTest timeout ends a page that draws nothing

#include "../../examples/image-stream/ImageStreamHost.hpp"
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
            webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS>,
                                          webfront::testdriver::TestFrontend<WEBFRONT_TEST_FRONTEND>>
                app;
            imagestream::serve(app, source, raw, [&](std::uint32_t sequence, bool jpeg, std::uint32_t colour) {
                // The red corner, within what JPEG changes; images arrive in order, never twice.
                const bool red = (colour >> 16) > 200 && ((colour >> 8) & 0xff) < 60 && (colour & 0xff) < 60;
                if (!red || jpeg == raw || sequence <= previous) {
                    std::cerr << "unexpected image " << sequence << ", jpeg " << jpeg << ", colour " << std::hex << colour << std::dec << '\n';
                    failed = true;
                }
                previous = sequence;
                if (++frames == wanted)
                    app.requestClose();
            });
            app.show();
        }
        std::cout << frames << (raw ? " raw images" : " JPEG images") << " drawn\n";
        return !failed && frames >= wanted ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
