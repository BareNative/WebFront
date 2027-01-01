// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-31
//
// WebFront — tests/unit
// Role: The frontend that serves without a window: its wait, its end from another thread and its use as a fallback.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a real server on a port of the system; std::cerr is captured on the thread of the test

#include <webfront/frontend/Headless.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/UIThread.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

using namespace webfront::bdd;

namespace {
using namespace webfront;
using frontend::HeadlessFrontend;

struct NoDisplay {
    static constexpr frontend::Action action{frontend::Action::closeServerAfterOpen};
    static void                       initialize() {
        throw std::runtime_error("no display");
    }
    static void open(std::string_view, std::string_view) {
        initialize();
    }
    static bool requestClose() {
        return false;
    }
};
using WindowOrServer = frontend::NativeOrBrowserFrontendFor<NoDisplay, HeadlessFrontend>;

static_assert(frontend::FrontendType<HeadlessFrontend>);
static_assert(!frontend::requiresMainThread<HeadlessFrontend>);
static_assert(frontend::endsOnRequest<HeadlessFrontend>);
static_assert(frontend::endsOnRequest<WindowOrServer>);

/// What `run` wrote on std::cerr.
template <typename Run>
std::string errorsOf(Run&& run) {
    std::ostringstream captured;
    struct Restore {
        std::streambuf* previous;
        ~Restore() {
            std::cerr.rdbuf(previous);
        }
    } restore{std::cerr.rdbuf(captured.rdbuf())};
    run();
    return captured.str();
}

/// show(), ended from another thread once the server answered a task.
template <typename App>
std::string showUntilServed(App& app, std::atomic<bool>& served) {
    return errorsOf([&] {
        std::jthread host([&] {
            app.post([&] { served = true; });
            (void)waitUntil([&] { return served.load(); });
            (void)waitUntil([&] { return app.requestClose(); });
        });
        app.show("folder/a b.html");
    });
}

std::string pageOf(const auto& app) {
    return "http://127.0.0.1:" + std::string(app.port()) + "/folder/a%20b.html";
}
}  // namespace

const Scenario headlessFrontend{"HeadlessFrontend serves without a window until it is asked to end (#498)", [] {
                                    given("an application without a screen", [&] {
                                        WebFrontWithFrontend<HeadlessFrontend> app{WebFrontConfig{.port = "0"}};
                                        std::atomic<bool>                      served{false};
                                        then("a close request made while nothing is shown reaches nothing", [&] {
                                            check(!app.requestClose());
                                            check(!HeadlessFrontend::requestClose());
                                        });
                                        then("show() says where the page is, serves, and returns when asked to", [&] {
                                            const auto printed = showUntilServed(app, served);
                                            check(served.load());
                                            checkEqual(printed, "WebFront: serving " + pageOf(app) + "\n");
                                            check(!app.requestClose());
                                        });
                                        then("start() says where the page is and returns", [&] {
                                            const auto printed = errorsOf([&] { app.start("folder/a b.html"); });
                                            checkEqual(printed, "WebFront: serving " + pageOf(app) + "\n");
                                            app.shutdown();
                                        });
                                    });
                                    given("a wildcard bind", [&] {
                                        then("the address printed is the one whose origin the bridge admits", [&] {
                                            const auto printed = errorsOf([] { HeadlessFrontend::launch("0.0.0.0", "9002", "index.html"); });
                                            checkEqual(printed, std::string("WebFront: serving http://127.0.0.1:9002/index.html\n"));
                                        });
                                    });
                                    given("an application that declares public origins", [&] {
                                        WebFrontWithFrontend<HeadlessFrontend> app{
                                            WebFrontConfig{.port     = "0",
                                                           .exposure = NetworkExposure{.publicOrigins = {"https://Panel.example", "https://10.0.0.5:8443"},
                                                                                       .clients       = ClientAdmission::byDeployment,
                                                                                       .transport     = RemoteFileTransport::httpsByDeployment}}
                                        };
                                        std::atomic<bool> served{false};
                                        const std::string lines = "WebFront: serving https://panel.example/folder/a%20b.html\n"
                                                                  "WebFront: serving https://10.0.0.5:8443/folder/a%20b.html\n";
                                        then("show() prints them, not the address it listens on", [&] { checkEqual(showUntilServed(app, served), lines); });
                                        then("start() too", [&] {
                                            checkEqual(errorsOf([&] { app.start("folder/a b.html"); }), lines);
                                            app.shutdown();
                                        });
                                    });
                                    given("an HTTPS server", [&] {
                                        then("the address is the HTTPS one", [&] {
                                            const auto printed = errorsOf([] { HeadlessFrontend::launchHttps("127.0.0.1", "9002", "index.html"); });
                                            checkEqual(printed, std::string("WebFront: serving https://127.0.0.1:9002/index.html\n"));
                                        });
                                    });
                                    given("a window that cannot open", [&] {
                                        std::string notice;
                                        notice = errorsOf([] { WindowOrServer::initialize(); });
                                        WebFrontWithFrontend<WindowOrServer> app{
                                            WebFrontConfig{.port = "0", .deferFrontend = true}
                                        };
                                        std::atomic<bool> served{false};
                                        then("the same application serves without it, and says why", [&] {
                                            check(notice.find("WebFront: serving without a window: no display") != std::string::npos);
                                            const auto printed = showUntilServed(app, served);
                                            check(served.load());
                                            check(printed.find("WebFront: serving " + pageOf(app)) != std::string::npos);
                                        });
                                    });
                                    given("a host that keeps its own thread", [&] {
                                        std::atomic<bool> served{false};
                                        then("UIThread runs it and stops it", [&] {
                                            const auto printed = errorsOf([&] {
                                                UIThread<WebFrontWithFrontend<HeadlessFrontend>> ui(WebFrontConfig{.port = "0"},
                                                                                                    [&](auto& app) { app.post([&] { served = true; }); });
                                                (void)waitUntil([&] { return served.load(); });
                                                ui.stop();
                                            });
                                            check(served.load());
                                            check(printed.find("WebFront: serving ") != std::string::npos);
                                        });
                                    });
                                }};
