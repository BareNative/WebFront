// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The Windows stage of the native rendering example: a real window, the Vulkan engine and the page that drives the scene.
// Thread: ui-loop | Alloc: unrestricted
// LLM: example; the window, the presenter and the Vulkan engine are the real ones, the page is served by WebFront to the WebView2 of the window

#pragma once

#if defined(_WIN32) && defined(WEBFRONT_EMBED_WEBVIEW2) && defined(WEBFRONT_VULKAN_ENGINE)

    #include "Presenter.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include "ServerOnlyFrontend.hpp"
    #include "VulkanEngine.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/frontend/WebView2Surface.hpp>
    #include <webfront/WebFront.hpp>

    #include <chrono>
    #include <condition_variable>
    #include <cstdio>
    #include <functional>
    #include <iostream>
    #include <memory>
    #include <mutex>
    #include <string>

namespace nativerender {

/// Runs the scene in a Win32 window with a Vulkan swapchain beside the WebView2 panel, for `seconds` or until the window is closed (0:
/// until closed). 0 when frames were presented and the window was given back; 77 when this machine lacks the WebView2 runtime or a Vulkan
/// device (a skipped run, not a failure of the example).
///
/// `drive`, when given, replaces the wait: it runs once the page can be loaded, on the interface thread, with the window and the
/// controls, and returns the reason it failed, empty when it succeeded (a test of the page's commands drives the real page this way).
inline int runWinWindow(double                                                                           seconds,
                        std::uint32_t                                                                    load,
                        double                                                                           rate,
                        std::function<std::string(webfront::frontend::win32surface::Window&, Controls&)> drive   = {},
                        VulkanEngine::Shading                                                            shading = VulkanEngine::Shading::gpu) {
    using namespace std::chrono_literals;
    namespace gfx   = webfront::graphics;
    namespace win32 = webfront::frontend::win32surface;
    using App       = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

    VulkanEngine engine{VulkanEngine::Options{.shading = shading}};
    if (const auto why = engine.probe(); !why.empty()) {
        std::cerr << "no Vulkan: " << why << '\n';
        return 77;
    }
    win32::Options windowOptions;
    windowOptions.title    = L"WebFront native rendering (Vulkan)";
    auto       window      = win32::Window::create(windowOptions);
    const auto environment = window->environment();
    if (!environment.backend) {
        std::cerr << "no WebView2: " << environment.diagnostic << '\n';
        return 77;
    }
    std::cout << "WebView2 " << environment.runtime << ", " << environment.dpi << " dpi (scale " << environment.scale << ")\n";
    window->show();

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
    engine.retire();  // the swapchain and the surface go before the window does
    std::printf("%u frames submitted, %u finished, %llu accepted by the swapchain (device %s)\n",
                done.submitted,
                done.completed,
                static_cast<unsigned long long>(engine.presentedFrames()),
                engine.deviceName().c_str());
    if (!stopped || !idle || *idle != gfx::IdleStatus::idle) {
        std::cerr << "the engine did not give the window back\n";
        return 1;
    }
    if (!drivenFailure.empty()) {
        std::cerr << drivenFailure << '\n';
        return 1;
    }
    if (done.completed == 0 || engine.failedFrames() != 0) {
        std::cerr << "frames failed: " << engine.lastFailure() << '\n';
        return 1;
    }
    return 0;
}

}  // namespace nativerender

#endif
