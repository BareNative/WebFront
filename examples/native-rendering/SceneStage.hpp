// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The stage of the native rendering example, one source for the three systems: a window, the engine of the scene and the page that drives it.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the code to copy into an application; nothing here names a system (ADR-034), and SceneEngine is the only choice, Vulkan or Metal

#pragma once

#include "GlassPanel.hpp"
#include "Presenter.hpp"
#include "SceneControls.hpp"
#include "SceneEngine.hpp"
#include "SceneUI.hpp"
#include <StageUI.hpp>  // ui/ and @webfront/regions, embedded by webfront_embed_directory()
#include <webfront/components/graphics/RegionChannel.hpp>
#include <webfront/frontend/SceneWindow.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/services/window/WindowService.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <utility>

namespace nativerender {

struct StageOptions {
    double        seconds{0};  ///< 0: until the window is closed.
    std::uint32_t load{1};
    double        rate{60};
    Mode          mode{Mode::panel};     ///< `panel`, or `staticHud` / `animatedHud`: the page over the scene, where the window proves it can.
    bool          panelFallback{false};  ///< The panel where the overlay is refused, instead of ending the run.
    bool          cpuCopy{false};        ///< Linux: the images copied by the CPU without trying the import first.
    /// Who takes the inputs of an overlay: the page here, whose commands move the scene. With the regions the router has them.
    webfront::graphics::InputRouting overlayInput{webfront::graphics::InputRouting::page};
    /// Told why the window was refused, or the overlay before its fallback: a run that ends with 77 for want of an engine never calls it.
    std::function<void(const webfront::scene::Refused&)> refused{};
    /// The last word on the options of the adapter, for the tests.
    std::function<void(webfront::scene::adapter::Options&)> adapt{};
};

/// The application, which serves the files of `ui/` besides its own.
using StageApp = webfront::
    BasicWF<webfront::NetProvider, webfront::fs::DefaultFSWith<StageUI>, webfront::http::DefaultBuffersPolicy, webfront::frontend::ServerOnlyFrontend>;

/// What a test drives.
struct SceneStage {
    StageApp&                 app;
    webfront::scene::Window&  window;
    Controls&                 controls;
    SceneEngine&              engine;
    webfront::scene::Regions& regions;
};
/// Returns the reason the run failed, empty when it succeeded.
using DriveStage = std::function<std::string(SceneStage&)>;

/// Set by Ctrl+C or by a request to end: a signal handler writes nothing else.
inline volatile std::sig_atomic_t stageInterrupted = 0;

/// Looks, on the loop of the interface and 20 times a second, whether the run is over, and then asks the window to close.
inline webfront::Task closeWhenOver(webfront::frontend::UIExecutor loop, std::chrono::steady_clock::time_point limit, std::stop_source ended) {
    while (stageInterrupted == 0 && std::chrono::steady_clock::now() < limit)
        co_await loop.scheduleAfter(std::chrono::milliseconds(50));
    ended.request_stop();
}

/// What the commands of the page find: the window, once it is open.
class StageAccess {
    std::mutex               mutex;
    std::condition_variable  opened;
    webfront::scene::Window* current{nullptr};

public:
    void open(webfront::scene::Window& window) {
        {
            const std::scoped_lock lock{mutex};
            current = &window;
        }
        opened.notify_all();
    }
    /// The page may connect while the window is still opening: its command waits. Not owned: the server stops before the window goes.
    [[nodiscard]] std::shared_ptr<webfront::graphics::Session> session() {
        std::unique_lock lock{mutex};
        opened.wait_for(lock, std::chrono::seconds(10), [&] {
            return current != nullptr;
        });
        return sessionOf(current);
    }
    /// The session, or null while there is none.
    [[nodiscard]] std::shared_ptr<webfront::graphics::Session> sessionNow() {
        const std::scoped_lock lock{mutex};
        return sessionOf(current);
    }
    [[nodiscard]] webfront::scene::Window* window() {
        const std::scoped_lock lock{mutex};
        return current;
    }

private:
    static std::shared_ptr<webfront::graphics::Session> sessionOf(webfront::scene::Window* window) {
        return window ? std::shared_ptr<webfront::graphics::Session>{std::shared_ptr<void>{}, &window->session()} : nullptr;
    }
};

/// The command of the button "Full screen". The window is the interface thread's: the call completes there.
inline webfront::ResultTask<void> toggleFullscreen(webfront::frontend::UIExecutor loop, webfront::scene::Window& window) {
    co_await loop.schedule();
    if (!window.closed())
        window.setFullscreen(!window.isFullscreen());
}

/// Runs the scene in a window of the system, its page beside it or over it. 0 when frames were presented and the surface was given back; 77
/// when this machine lacks the web engine, a display or a device (a skipped run, not a failure of the example).
///
/// `drive`, when given, replaces the wait: it runs on the interface thread once the window is open (a test drives the real page this way).
inline int runSceneStage(const StageOptions& options, const DriveStage& drive = {}) {
    using namespace std::chrono_literals;
    namespace gfx   = webfront::graphics;
    namespace scene = webfront::scene;
    using App       = StageApp;

    // 1. The engine of the application, on a device of its own.
    SceneEngine engine;
    if (const auto why = engine.prepare(); !why.empty()) {
        std::cerr << "no engine: " << why << '\n';
        return 77;
    }

    // 2. The page and its commands, served by the application.
    const auto refused = [&](const scene::Refused& refusal) {
        std::cout << "refused (" << toString(refusal.step) << "): " << refusal.reason << '\n';
        if (options.refused)
            options.refused(refusal);
    };
    Controls controls{
        Settings{.load = options.load, .mode = options.mode}
    };
    StageAccess       access;
    SceneCommands     commands{[&] {
                               return access.session();
                               },
                               controls,
                               [](Mode mode) {
                               std::cout << "mode " << toString(mode) << '\n';
                               },
                               {options.mode}};  // the layout is chosen when the window is made
    TelemetryHub<App> hub;
    const bool        over = options.mode == Mode::staticHud || options.mode == Mode::animatedHud;
    App               app{webfront::WebFrontConfig{.port = "0"}};
    // The regions of the page, made on the application before it starts: the window will hold them. What they say of the panels
    // is where the engine draws the glass over the scene. Where the page keeps the inputs, they are only judged.
    scene::Regions regions{app};
    regions.onRegions([&](const gfx::RegionSet* published, const gfx::Geometry& geometry) {
        const auto* const window = access.window();
        engine.setGlass(window && window->layout() == scene::Layout::overlay ? glassPanels(published, geometry) : std::vector<GlassPanel>{});
    });
    install(app, commands, hub);
    // The page places its window, names it and opens others beside it with `@webfront/services`: nothing else to write.
    const webfront::services::Window windowService{app};
    app.cppFunction("window.fullscreen", [&access](App::UI ui) -> webfront::ResultTask<void> {
        // Only the view this application mounted moves its window: not a browser that reaches the server.
        auto* const window = ui.isEmbeddedView() ? access.window() : nullptr;
        if (!window)
            throw std::runtime_error("only the view of the window can change it");
        return toggleFullscreen(window->executor(), *window);
    });
    app.onUIStarted([&controls, over](App::UI ui) {
        ui.addScript(stagePage(controls.snapshot().first.mode));
        if (over)
            ui.addScript(glassPage);
    });
    app.start();  // the server only: the window is ours

    // 3. The window. What this system must prove first is asked in the same call.
    scene::Options wanted;
    wanted.title           = "WebFront native rendering";
    wanted.layout          = over ? scene::Layout::overlay : scene::Layout::panel;
    wanted.url             = "http://127.0.0.1:" + std::string(app.port()) + "/";
    wanted.proofs          = app.viewProofs();
    wanted.importProbe     = options.cpuCopy ? gfx::ImportProbe{} : engine.importProbe();
    wanted.cpuCopyFallback = true;  // Linux only; said when it happens
    wanted.panelFallback   = options.panelFallback;
    wanted.overlayInput    = options.overlayInput;
    wanted.adapt           = options.adapt;
    wanted.regions         = regions;
    auto opened            = scene::Window::open(std::move(wanted));
    if (!opened) {
        refused(opened.error());
        app.shutdown();
        return 77;
    }
    auto& window = *opened;
    std::ranges::for_each(window.refused(), refused);
    engine.presentAs(window.configuration().presentation);
    std::cout << "device " << engine.deviceName() << ", layout " << (window.layout() == scene::Layout::overlay ? "overlay" : "panel") << ", presentation "
              << toString(window.configuration().presentation) << '\n';
    access.open(window);

    // 4. The loop of the engine, on a thread of its own.
    Presenter::Options presenting;
    presenting.width         = 0;  // the size of the surface
    presenting.height        = 0;
    presenting.frameInterval = std::chrono::microseconds{static_cast<long>(1e6 / options.rate)};
    presenting.publish       = hub.publisher();
    Presenter presenter{window.surface(), engine, controls, presenting};
    presenter.start();

    std::string failure;
    if (drive) {
        SceneStage stage{app, window, controls, engine, regions};
        failure = drive(stage);
    } else {
        const auto limit = options.seconds > 0
                               ? std::chrono::steady_clock::now()
                                     + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(options.seconds))
                               : std::chrono::steady_clock::time_point::max();
        const auto end   = [](int) {
            stageInterrupted = 1;
        };
        stageInterrupted             = 0;
        const auto       onInterrupt = std::signal(SIGINT, end);
        const auto       onTerminate = std::signal(SIGTERM, end);
        std::stop_source ended;
        auto             watch = app.spawn(closeWhenOver(window.executor(), limit, ended));
        window.runUntilClosed(ended.get_token());
        watch.requestStop();  // the window closed first
        std::signal(SIGINT, onInterrupt);
        std::signal(SIGTERM, onTerminate);
    }

    // 5. The end: the window, the engine, the server whose commands use the window, then what the engine had borrowed.
    window.close();
    const bool stopped = presenter.stop();
    app.shutdown();
    const bool returned = window.shutdown(5s);
    const auto counts   = engine.statistics();
    std::printf("%llu frames presented, %llu dropped, %llu failed\n",
                static_cast<unsigned long long>(counts.presented),
                static_cast<unsigned long long>(counts.dropped),
                static_cast<unsigned long long>(engine.failedFrames()));
    if (!stopped || !returned)
        failure = failure.empty() ? "the engine did not give the surface back" : failure;
    else if (failure.empty() && (counts.presented == 0 || engine.failedFrames() != 0))
        failure = "frames failed: " + engine.lastFailure();
    if (!failure.empty()) {
        std::cerr << failure << '\n';
        return 1;
    }
    return 0;
}

}  // namespace nativerender
