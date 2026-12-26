// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests
// Role: The C++ side of a SwiftUI application: the page in the view controller that SwiftUI shows, hides and shows again (docs/IOS.md).
// Thread: ui-loop | Alloc: unrestricted
// LLM: run by RunIosSwiftUI.sh; it writes what it saw to WEBFRONT_TEST_OUT and exits

#include "Host.h"

#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::DefaultFS, webfront::frontend::UIKitWKWebViewFrontend>;
std::unique_ptr<App> application;
std::atomic<int>     pages{0}, appeared{0}, removed{0};

/// Waits for SwiftUI, which changes the screen after the call that asks for it. The report says what did not come.
void await(const std::atomic<int>& count, int expected) {
    for (const auto limit = std::chrono::steady_clock::now() + 10s; count < expected && std::chrono::steady_clock::now() < limit;)
        std::this_thread::sleep_for(20ms);
}

/// Hides the view of SwiftUI and shows it again, then asks the page what it kept.
void hideAndShow(App::UI ui, std::string first, void (*toggle)()) {
    await(appeared, 1);
    toggle();
    await(removed, 1);
    toggle();
    await(appeared, 2);  // back on screen: only then does the answer say something of the page that came back
    std::string again;
    try {
        auto answer = ui.jsFunction<int>("again")();
        again       = answer.wait_for(20s) == std::future_status::ready ? std::to_string(answer.get()) : "no answer";
    } catch (const std::exception& error) {
        again = error.what();
    }
    if (const char* out = std::getenv("WEBFRONT_TEST_OUT")) {
        std::ofstream(std::string(out) + "/swiftui.txt")
            << "twice=" << first << " again=" << again << " pages=" << pages << " appeared=" << appeared << " removed=" << removed << std::flush;
        _exit(0);
    }
}
}  // namespace

extern "C" void webfront_view_appeared(void) {
    ++appeared;
}

extern "C" void webfront_view_removed(void) {
    ++removed;
}

extern "C" void webfront_start(void* viewController, void (*toggle)(void)) {
    namespace objc       = webfront::frontend::detail::objc;
    const auto resources = objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath"));
    application          = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = resources, .directView = true, .listen = false});
    application->cppFunction("twice", [](int value) {
        return 2 * value;
    });
    application->cppFunction("report", [toggle](App::UI ui, std::string first) {
        std::thread(hideAndShow, std::move(ui), std::move(first), toggle).detach();  // ends with the process
    });
    application->onUIStarted([](App::UI) {
        ++pages;
    });
    webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
    application->show("index.html");
}
