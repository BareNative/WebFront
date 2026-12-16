// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The macOS stage of the native rendering example: a real window, the Metal engine and the page that drives the scene.
// Thread: ui-loop | Alloc: unrestricted
// LLM: example; the window, the presenter and the Metal engine are the real ones, the page is served by WebFront to the web view of the window

#pragma once

#if defined(__APPLE__) && defined(WEBFRONT_EMBED_WKWEBVIEW)

    #include "MetalEngine.hpp"
    #include "Presenter.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/frontend/WKWebViewSurface.hpp>
    #include <webfront/WebFront.hpp>

    #include <atomic>
    #include <chrono>
    #include <condition_variable>
    #include <cstdio>
    #include <functional>
    #include <iostream>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>

namespace nativerender {

/// A frontend that only serves: the window belongs to the example, and the page is loaded by the web view the session mounts.
struct ServerOnlyFrontend {
    static constexpr webfront::frontend::Action action = webfront::frontend::Action::keepServerRunning;
    static void                                 initialize() { }
    static void                                 open(std::string_view, std::string_view) { }
    static void                                 launch(std::string_view, std::string_view port, std::string_view) {
        const std::scoped_lock lock{mutex};
        bound = std::string(port);
    }
    static inline std::mutex  mutex;
    static inline std::string bound;
    static std::string        port() {
        const std::scoped_lock lock{mutex};
        return bound;
    }
};

/// Runs the scene in an AppKit window with a Metal layer beside the web panel, for `seconds` or until the window is closed (0: until
/// closed). 0 when frames were presented and the layer was given back.
///
/// `drive`, when given, replaces the wait: it runs once the page can be loaded, on the interface thread, with the window and the
/// controls, and returns the reason it failed, empty when it succeeded (a test of the page's commands drives the real page this way).
inline int
runMacWindow(double seconds, std::uint32_t load, double rate, std::function<std::string(webfront::frontend::cocoasurface::Window&, Controls&)> drive = {}) {
    using namespace std::chrono_literals;
    namespace gfx   = webfront::graphics;
    namespace cocoa = webfront::frontend::cocoasurface;
    using App       = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

    cocoa::Options windowOptions;
    windowOptions.title    = "WebFront native rendering (Metal)";
    auto       window      = cocoa::Window::create(windowOptions);
    const auto environment = window->environment();
    if (!environment.metal) {
        std::cerr << "no Metal: " << environment.diagnostic << '\n';
        return 77;  // skipped: a machine without a GPU is not a failure of the example
    }
    std::cout << "Metal device " << environment.device << ", scale " << environment.scale << '\n';
    window->show();
    // A locked screen, a sleeping display or a runner nobody sees leaves every window occluded: the example then presents anyway and
    // says that the display shows none of the frames.
    for (const auto settled = std::chrono::steady_clock::now() + 2s; window->environment().occluded && std::chrono::steady_clock::now() < settled;)
        window->pumpFor(20ms);
    if (window->environment().occluded) {
        std::cout << "No window can be seen in this session (locked screen, sleeping display): frames are presented anyway and the display shows none.\n";
        window->ignoreOcclusion(true);
    }

    Controls                      controls{Settings{.load = load}};
    std::mutex                    holder;
    std::condition_variable       published;
    std::shared_ptr<gfx::Session> current;  // what the commands of the page use; each keeps it while it runs
    SceneCommands                 commands{[&] {
                               // The page may connect while the window is still attaching: its command waits for the session.
                               std::unique_lock lock{holder};
                               published.wait_for(lock, 10s, [&] {
                                   return current != nullptr;
                               });
                               return current;
                                           },
                                           controls,
                                           [](Mode mode) {
                               std::cout << "mode " << toString(mode) << ": this window lays the page out beside the scene (the panel)\n";
                                           },
                                           {Mode::panel}};
    TelemetryHub<App>             hub;
    App                           app{webfront::WebFrontConfig{.port = "0"}};
    install(app, commands, hub);
    app.onUIStarted([](App::UI ui) {
        ui.addScript(scenePage);
    });
    app.start();  // the server only: the window is ours
    const auto port = ServerOnlyFrontend::port();
    if (port.empty()) {
        std::cerr << "the server did not report its port\n";
        return 1;
    }

    gfx::AttachOptions attach;
    attach.capabilities = {
        .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
        .fallbacks = {}
    };
    attach.url     = "http://127.0.0.1:" + port + "/";
    attach.proofs  = app.viewProofs();
    auto attaching = gfx::attachDesktop(window->interfaceLoop().executor(), window, std::move(attach));
    while (attaching.wait_for(0s) != std::future_status::ready)
        window->pumpFor(10ms);
    auto attached = attaching.get();
    if (!attached) {
        std::cerr << "no surface: " << attached.error().message << '\n';
        return 1;
    }
    const auto session = std::make_shared<gfx::Session>(std::move(*attached));
    {
        const std::scoped_lock lock{holder};
        current = session;
    }
    published.notify_all();

    MetalEngine        engine;
    Presenter::Options presenting;
    presenting.frameInterval = std::chrono::microseconds{static_cast<long>(1e6 / rate)};
    presenting.publish       = hub.publisher();
    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();

    const auto  limit = seconds > 0 ? std::chrono::steady_clock::now()
                                          + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds))
                                    : std::chrono::steady_clock::time_point::max();
    std::string drivenFailure;
    if (drive)
        drivenFailure = drive(*window, controls);
    else
        while (!window->closed() && std::chrono::steady_clock::now() < limit)
            window->pumpFor(20ms);
    const auto done = presenter.telemetry();
    window->close();
    window->pump();
    const bool stopped = presenter.stop();
    // The server first: a command of the page that is running has finished, and none starts, before the session is let go.
    app.shutdown();
    {
        const std::scoped_lock lock{holder};
        current.reset();
    }
    const auto idle = session->awaitIdle(5s);
    std::printf("%u frames submitted, %u finished, %u shown by the display\n", done.submitted, done.completed, static_cast<unsigned>(engine.presentedFrames()));
    if (!stopped || !idle || *idle != gfx::IdleStatus::idle) {
        std::cerr << "the engine did not give the layer back\n";
        return 1;
    }
    if (!drivenFailure.empty()) {
        std::cerr << drivenFailure << '\n';
        return 1;
    }
    return done.completed > 0 && engine.failedFrames() == 0 ? 0 : 1;
}

}  // namespace nativerender

#endif
