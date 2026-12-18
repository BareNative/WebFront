// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — examples
// Role: The Game of Life of the README walkthrough on iPhone and iPad: the compiled interface served from the embedded provider, no socket.
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/ios when WEBFRONT_LIFE_ASSETS names the LifeUI.hpp that wf embed generates; the interface is the one of LifeEmbedded.cpp

#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/WebFront.hpp>
#include WEBFRONT_LIFE_ASSETS_HEADER
#include "../../life/Life.hpp"

#include <memory>

namespace {
using App = webfront::BasicWF<webfront::NetProvider,
                              webfront::fs::DefaultFSWith<webfront::fs::LifeUI>,
                              webfront::http::DefaultBuffersPolicy,
                              webfront::frontend::UIKitWKWebViewFrontend>;
std::unique_ptr<App> application;
}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .directView = true, .listen = false});
        application->cppFunction("life.step", &webfront::demo::nextLife);
        webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
        application->show();
    });
}
