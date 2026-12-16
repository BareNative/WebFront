// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — examples
// Role: The Linux stage of the native rendering example: a GTK 4 window, the Vulkan engine and the page that drives the scene.
// Thread: ui-loop | Alloc: unrestricted
// LLM: example; the window, the presenter and the engine are the real ones, the page is served by WebFront to the WebKitGTK view of the window

#pragma once

#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK) && defined(WEBFRONT_VULKAN_ENGINE)

    #include "Presenter.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include "ServerOnlyFrontend.hpp"
    #include "VulkanDmabufEngine.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/frontend/WebKitGTKSurface.hpp>
    #include <webfront/WebFront.hpp>

    #include <chrono>
    #include <condition_variable>
    #include <cstdio>
    #include <functional>
    #include <iostream>
    #include <memory>
    #include <mutex>
    #include <string>
    #include <thread>
    #include <vector>

namespace nativerender {

namespace gtkstage {

struct Options {
    double        seconds{0};  ///< 0: until the window is closed.
    std::uint32_t load{1};
    double        rate{60};
    bool          cpuCopy{false};  ///< Asks for the CPU copy instead of the import.
    int           width{1100};     ///< The window, the panel included.
    int           height{640};
};

/// What a test drives: the window, the controls of the scene, the engine and the session of the stage.
struct Stage {
    webfront::frontend::gtksurface::Window& window;
    Controls&                               controls;
    VulkanDmabufEngine&                     engine;
    webfront::graphics::Session&            session;
};

/// Returns the reason the run failed, empty when it succeeded.
using Drive = std::function<std::string(Stage&)>;

inline void pumpFor(webfront::frontend::gtksurface::Window& window, std::chrono::milliseconds duration) {
    for (const auto until = std::chrono::steady_clock::now() + duration; std::chrono::steady_clock::now() < until;)
        if (!window.pump())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

/// Offers `imageImport` to the window if one of the formats the device exports is imported and read back as rendered. The reason
/// when none is.
inline std::expected<VulkanDmabufEngine::Format, std::string> validate(webfront::frontend::gtksurface::Window& window, VulkanDmabufEngine& engine) {
    using Probe = webfront::frontend::gtksurface::Window::Probe;
    std::string why;
    if (!engine.canExport(&why))
        return std::unexpected(why);
    for (std::size_t index = 0;; ++index) {
        VulkanDmabufEngine::Format tried{};
        bool                       more = false;
        const auto result = window.validateImport([&](const std::vector<VulkanDmabufEngine::Format>& accepted) -> std::expected<Probe, std::string> {
            const auto formats = engine.exportableFormats(accepted);
            if (index >= formats.size())
                return std::unexpected("the device and the display share no format and modifier");
            tried      = formats[index];
            more       = index + 1 < formats.size();
            auto image = engine.renderProbe(tried);
            if (!image)
                return std::unexpected(image.error());
            return Probe{image->image, image->centre, std::move(image->released)};
        });
        if (result)
            return tried;
        if (!more)
            return std::unexpected(result.error());
    }
}

}  // namespace gtkstage

/// Runs the scene in a GTK 4 window beside its WebKitGTK panel. 0 when frames were presented and the window was given back; 77
/// when this machine lacks GTK 4, WebKitGTK 6, a display or a Vulkan device (a skipped run, not a failure of the example).
///
/// `drive`, when given, replaces the wait: it runs once the page can be loaded, on the interface thread (a test of the page's
/// commands drives the real page this way).
inline int runGtkWindow(const gtkstage::Options& run, const gtkstage::Drive& drive = {}) {
    using namespace std::chrono_literals;
    namespace gfx = webfront::graphics;
    namespace gtk = webfront::frontend::gtksurface;
    using App     = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

    VulkanDmabufEngine engine;
    if (const auto why = engine.probe(); !why.empty()) {
        std::cerr << "no Vulkan: " << why << '\n';
        return 77;
    }
    gtk::Options windowOptions;
    windowOptions.title  = "WebFront native rendering (Vulkan)";
    windowOptions.width  = run.width;
    windowOptions.height = run.height;
    std::shared_ptr<gtk::Window> window;
    try {
        window = gtk::Window::create(windowOptions);
    } catch (const std::exception& error) {
        std::cerr << "no window: " << error.what() << '\n';
        return 77;
    }
    window->holdSurface(true);  // the surface is made once the presentation is chosen
    window->show();
    // GTK has its renderer once the window has drawn.
    for (const auto limit = std::chrono::steady_clock::now() + 10s;
         std::chrono::steady_clock::now() < limit && (window->pictureSize().first <= 0 || window->environment().renderer.empty());)
        gtkstage::pumpFor(*window, 20ms);
    const auto environment = window->environment();
    std::cout << "GTK " << environment.gtkMajor << '.' << environment.gtkMinor << " on " << gtk::toString(environment.backend) << ", renderer "
              << environment.renderer << ", Vulkan device " << engine.deviceName() << '\n';

    std::optional<VulkanDmabufEngine::Format> format;
    if (!run.cpuCopy) {
        if (const auto validated = gtkstage::validate(*window, engine); validated)
            format = *validated;
        else
            std::cout << "imageImport is not offered: " << validated.error() << "\nThe pixels are copied by the CPU (cpuImageCopy).\n";
    }
    window->holdSurface(false);

    Controls                      controls{Settings{.load = run.load}};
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

    gfx::AttachOptions       attach;
    const gfx::Configuration copy{gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit};
    if (format)
        attach.capabilities = {
            .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::imageImport, gfx::InputRouting::toolkit},
            .fallbacks = {copy}
        };
    else
        attach.capabilities = {.preferred = copy, .fallbacks = {}};
    attach.url     = "http://127.0.0.1:" + port + "/";
    attach.proofs  = app.viewProofs();
    auto attaching = gfx::attachDesktop(window->interfaceLoop().executor(), window, std::move(attach));
    while (attaching.wait_for(0s) != std::future_status::ready)
        gtkstage::pumpFor(*window, 10ms);
    auto attached = attaching.get();
    if (!attached) {
        std::cerr << "no surface: " << attached.error().message << '\n';
        return 1;
    }
    const auto session      = std::make_shared<gfx::Session>(std::move(*attached));
    const auto presentation = session->selection().configuration.presentation;
    engine.presentAs(presentation == gfx::Presentation::imageImport ? format : std::nullopt);
    std::cout << "presentation: " << (presentation == gfx::Presentation::imageImport ? "imageImport (DMA-BUF)" : "cpuImageCopy") << '\n';
    {
        const std::scoped_lock lock{holder};
        current = session;
    }
    published.notify_all();

    Presenter::Options presenting;
    presenting.width         = 0;  // the size of the surface
    presenting.height        = 0;
    presenting.frameInterval = std::chrono::microseconds{static_cast<long>(1e6 / run.rate)};
    presenting.publish       = hub.publisher();
    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();

    std::string drivenFailure;
    if (drive) {
        gtkstage::Stage stage{*window, controls, engine, *session};
        drivenFailure = drive(stage);
    } else {
        const auto limit = run.seconds > 0 ? std::chrono::steady_clock::now()
                                                 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(run.seconds))
                                           : std::chrono::steady_clock::time_point::max();
        while (!window->closed() && std::chrono::steady_clock::now() < limit)
            gtkstage::pumpFor(*window, 20ms);
    }
    const auto done  = presenter.telemetry();
    const auto shown = window->images()->shownFrames();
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
    std::printf("%u frames submitted, %u finished, %llu accepted by the window, %llu shown by GTK, %llu dropped by the host (device %s)\n",
                done.submitted,
                done.completed,
                static_cast<unsigned long long>(engine.presentedFrames()),
                static_cast<unsigned long long>(shown),
                static_cast<unsigned long long>(engine.skippedFrames()),
                engine.deviceName().c_str());
    if (!stopped || !idle || *idle != gfx::IdleStatus::idle) {
        std::cerr << "the engine did not give the surface back\n";
        return 1;
    }
    if (!drivenFailure.empty()) {
        std::cerr << drivenFailure << '\n';
        return 1;
    }
    if (engine.presentedFrames() == 0 || shown == 0 || engine.failedFrames() != 0) {
        std::cerr << "frames failed: " << engine.lastFailure() << '\n';
        return 1;
    }
    return 0;
}

}  // namespace nativerender

#endif
