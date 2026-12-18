// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests
// Role: Hello World iOS application built from an installed WebFront, outside the repository.
// Thread: ui-loop | Alloc: unrestricted
// LLM: its page calls the application, which writes the answer to a file (RunIosConsumer.sh)

// A WebFront application for iOS that includes only the installed headers: Hello World, which reports the answer of a call to a file.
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
        namespace objc       = webfront::frontend::detail::objc;
        const auto resources = objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath"));
        application          = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = resources, .directView = true, .listen = false});
        application->cppFunction("twice", [](int value) {
            return 2 * value;
        });
        application->cppFunction("report", [](std::string text) {
            const char* out = std::getenv("WEBFRONT_TEST_OUT");
            std::ofstream(std::string(out ? out : "/tmp") + "/consumer.txt") << text;
            _exit(0);
        });
        webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
        application->show("index.html");
    });
}
