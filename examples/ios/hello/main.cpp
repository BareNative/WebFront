// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — examples
// Role: Hello World for iOS and iPadOS: a page in a WKWebView that calls the application, with no socket (docs/IOS.md).
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/ios and by the consumer project test/mobile/consumer; WEBFRONT_TEST_OUT makes it write its answer to a file and exit, for the tests

#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/WebFront.hpp>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>

#include <unistd.h>

namespace {
using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::DefaultFS, webfront::frontend::UIKitWKWebViewFrontend>;
std::unique_ptr<App> application;
}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        // The files of the page are those of the application bundle: nothing is downloaded and nothing listens.
        namespace objc       = webfront::frontend::detail::objc;
        const auto resources = objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath"));
        application          = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = resources, .directView = true, .listen = false});
        application->cppFunction("twice", [](int value) {
            return 2 * value;
        });
        application->cppFunction("report", [](std::string text) {
            if (const char* out = std::getenv("WEBFRONT_TEST_OUT")) {
                std::ofstream(std::string(out) + "/consumer.txt") << text;
                _exit(0);
            }
        });
        webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
        application->show("index.html");
    });
}
