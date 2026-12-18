// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/mobile
// Role: A real iOS application whose page, resources and bridge go through the scheme of the direct origin, with no socket (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the simulator (RunUIKitDirectView.sh); the page reports through the bridge, this file writes what it said and exits

#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <dispatch/dispatch.h>

namespace {

using App = webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>,
                                          webfront::frontend::UIKitWKWebViewFrontend>;

std::unique_ptr<App> application;
std::string          resultFile;
std::mutex           sceneMutex;
void*                secondScene = nullptr;
std::string          sceneSaid;

/// The directory of the resources of the bundle, which the application serves as its document root.
std::string bundleResources() {
    namespace objc  = webfront::frontend::detail::objc;
    const auto path = objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath");
    return objc::utf8(path);
}

void finish(const std::string& report) {
    std::ofstream(resultFile) << report;
    // Leave the bridge call that carried the report before the process ends.
    dispatch_after_f(
        dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC),
        dispatch_get_main_queue(),
        nullptr,
        +[](void*) {
            std::exit(0);
        });
}

void start(void* viewController) {
    const char* output = std::getenv("WEBFRONT_TEST_OUT");
    resultFile         = std::string(output ? output : "/tmp") + "/uikit-direct-view.txt";
    application        = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = bundleResources(), .directView = true, .listen = false});
    auto& app          = *application;
    app.cppFunction("twice", [](int value) {
        return 2 * value;
    });
    app.cppFunction("echoBytes", [](std::vector<std::uint8_t> bytes) {
        return bytes;
    });
    app.cppFunction("echoText", [](std::string text) {
        return text;
    });
    app.cppFunction("fails", []() -> int {
        throw std::runtime_error("a callback that throws");
    });
    app.cppFunction("isEmbedded", [](App::UI ui) {
        return ui.isEmbeddedView();
    });
    app.cppFunction("poke", [](App::UI ui) {
        ui.jsFunction("cppSaid")(std::string{"from C++"});
    });
    app.cppFunction("pokeMe", [](App::UI ui) {
        ui.jsFunction("cppSaid")(std::string{"to the second scene"});
    });
    app.cppFunction("sceneTwo", [](std::string said) {
        const std::scoped_lock lock{sceneMutex};
        sceneSaid = said;
    });
    app.cppFunction("closeSecond", []() {
        dispatch_async_f(
            dispatch_get_main_queue(),
            nullptr,
            +[](void*) {
                webfront::frontend::UIKitWKWebViewFrontend::closeScene(secondScene);
            });
    });
    app.cppFunction("sceneState", []() {
        const std::scoped_lock lock{sceneMutex};
        return sceneSaid.empty() ? std::string{"waiting"} : sceneSaid;
    });
    app.cppFunction("report", [](std::string text) {
        finish(text);
    });
    static const auto echoRoute = app.addRoute(
        "/echo/",
        [](const webfront::http::RouteRequest& request) {
            webfront::http::RouteReply reply;
            reply.headers.emplace_back("Content-Type", "text/plain");
            reply.contentLength = request.body.size();
            reply.body          = [body = std::string(request.body), sent = false](std::span<char> out) mutable -> std::size_t {
                if (std::exchange(sent, true))
                    return 0;
                std::memcpy(out.data(), body.data(), body.size());
                return body.size();
            };
            return reply;
        },
        webfront::http::RouteOptions{.postBodyLimit = 1024});
    // The page's way to say what happened when the bridge itself failed to open.
    static const auto reportRoute = app.addRoute("/report/", [](const webfront::http::RouteRequest& request) {
        finish(webfront::uri::decode(request.query, false));
        return webfront::http::RouteReply{};
    });
    webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
    app.show("uikit-direct.html");
    // A second scene: a view controller of its own with its own page, and a second `UI` for the application.
    namespace objc = webfront::frontend::detail::objc;
    dispatch_async_f(
        dispatch_get_main_queue(),
        nullptr,
        +[](void*) {
            const auto second = objc::send(objc::send(objc::type("UIViewController"), "alloc"), "init");
            secondScene       = second;
            static_cast<void>(objc::send(second, "view"));
            webfront::frontend::UIKitWKWebViewFrontend::openScene(second, "uikit-second.html");
        });
}

}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        try {
            start(viewController);
        } catch (const std::exception& error) {
            finish(std::string("error=") + error.what());
        }
    });
}
