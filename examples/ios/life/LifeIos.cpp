// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — examples
// Role: The Game of Life of the README walkthrough on iPhone and iPad: the compiled interface served from the embedded provider, no socket.
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/ios when WEBFRONT_LIFE_ASSETS names the LifeUI.hpp that wf embed generates; the interface is the one of LifeEmbedded.cpp;
// WEBFRONT_TEST_OUT makes it press the page's Step button, write what the page then shows to a file and exit, for the tests

#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/WebFront.hpp>
#include WEBFRONT_LIFE_ASSETS_HEADER
#include "../../life/Life.hpp"

#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>

#include <unistd.h>

namespace {
using App = webfront::BasicWF<webfront::NetProvider,
                              webfront::fs::DefaultFSWith<webfront::fs::LifeUI>,
                              webfront::http::DefaultBuffersPolicy,
                              webfront::frontend::UIKitWKWebViewFrontend>;
std::unique_ptr<App> application;

/// For the tests: the page takes one step as its user would, then says the generation and the living cells it shows. The file also has the
/// cells the application counted in its answer, so the two sides must agree.
void reportFirstStep(App& app, std::string directory) {
    const auto computed = std::make_shared<std::size_t>(0);
    app.cppFunction("life.step", [computed](const webfront::demo::LifeGrid& cells) {
        const auto next = webfront::demo::nextLife(cells);
        *computed       = next.count();
        return next;
    });
    app.cppFunction("report", [computed, directory = std::move(directory)](std::string shown) {
        std::ofstream(directory + "/life.txt") << shown << " computed=" << *computed;
        _exit(0);
    });
    app.onUIStarted([](App::UI ui) {
        ui.addScript(R"js((() => {
            const shown = (name) => document.querySelector(`[data-testid=${name}]`);
            let pressed = false;
            const timer = setInterval(() => {
                if (!pressed && shown("step")) { pressed = true; shown("step").click(); }
                if (!pressed || Number(shown("generation").textContent) !== 1) return;
                clearInterval(timer);
                webFront.cppFunction("report")(`generation=1 shown=${shown("population").textContent}`).catch(() => {});
            }, 50);
        })();)js");
    });
}
}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .directView = true, .listen = false});
        if (const char* out = std::getenv("WEBFRONT_TEST_OUT"))
            reportFirstStep(*application, out);
        else
            application->cppFunction("life.step", &webfront::demo::nextLife);
        webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
        application->show();
    });
}
