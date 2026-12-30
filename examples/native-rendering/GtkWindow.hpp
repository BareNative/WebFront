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

    #include "GtkMonitors.hpp"
    #include "Presenter.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include "ServerOnlyFrontend.hpp"
    #include "VulkanDmabufEngine.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/components/graphics/Measure.hpp>
    #include <webfront/frontend/WebKitGTKSurface.hpp>
    #include <webfront/WebFront.hpp>

    #include <algorithm>
    #include <chrono>
    #include <condition_variable>
    #include <cstdio>
    #include <cstdlib>
    #include <filesystem>
    #include <fstream>
    #include <functional>
    #include <iostream>
    #include <memory>
    #include <mutex>
    #include <string>
    #include <thread>
    #include <vector>

namespace nativerender {

namespace gtkstage {

using App = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

struct Options {
    double        seconds{0};  ///< 0: until the window is closed.
    std::uint32_t load{1};
    double        rate{60};
    bool          cpuCopy{false};  ///< Asks for the CPU copy instead of the import.
    int           width{1100};     ///< The window, the panel included.
    int           height{640};
    /// `panel`, or `staticHud` / `animatedHud`: the page over the scene, once `qualifyOverlay()` proved this display can.
    Mode mode{Mode::panel};
    /// A display that cannot draw the page over the scene gets the panel instead of ending the run. Only on request.
    bool        panelFallback{false};
    std::string probePage{};  ///< Replaces the page of the overlay's proof: for a test of its refusal.
    /// Told why when the proof refused the overlay: a run that ends with 77 for another reason never calls it.
    std::function<void(const std::string&)> refused{};
    /// Told each frame of the engine, on its own threads: for a measure.
    std::function<void(const FrameEvent&)> observe{};
    /// Prints the cadence of the engine and, where the compositor reports it, of the window.
    bool report{false};
    /// When above 0, the window's size without the panel, so that both layouts render a scene of the same size: the panel
    /// layout is widened by the panel. `width` and `height` are then ignored.
    int sceneWidth{0};
    int sceneHeight{0};
    /// Empty, or a directory where the measures of `report` are written as JSON and CSV (docs/PRESENTATION_MEASURE.md).
    std::string output{};
    /// The window spends 1 s of the middle of the run on another monitor; 77 when there is none.
    bool changeScreen{false};
    /// A directory whose `index.html` replaces the scene's interface, what follows its address, and the functions it calls.
    std::filesystem::path     documentRoot{};
    std::string               fragment{};
    std::function<void(App&)> functions{};
};

/// The command of that button. The window is the interface thread's: the call completes there.
inline webfront::ResultTask<void> toggleFullscreen(webfront::frontend::UIExecutor loop, std::weak_ptr<webfront::frontend::gtksurface::Window> target) {
    co_await loop.schedule();
    if (const auto window = target.lock())
        window->setFullscreen(!window->isFullscreen());
}

/// What a run measured, kept until the window is gone.
struct Measures {
    std::mutex                               mutex;
    std::vector<FrameEvent>                  frames;   ///< Under `mutex`: the engine's, from its own threads.
    webfront::graphics::measure::DisplayKind display{webfront::graphics::measure::DisplayKind::unknown};
    std::string                              visit{};  ///< When the window was on another monitor.
};

/// The kind of display, as `WEBFRONT_DISPLAY_KIND` declares it (the bench's values); unknown otherwise.
inline webfront::graphics::measure::DisplayKind declaredDisplay() {
    namespace measure            = webfront::graphics::measure;
    const char*            value = std::getenv("WEBFRONT_DISPLAY_KIND");
    const std::string_view kind  = value ? value : "";
    if (kind == "physical")
        return measure::DisplayKind::physical;
    if (kind == "virtual-machine")
        return measure::DisplayKind::virtualMachine;
    if (kind == "xvfb")
        return measure::DisplayKind::xvfb;
    return measure::DisplayKind::unknown;
}

/// The engine's frames (up to the hand-over to the window) and the frames GTK painted: two traces, because GTK does not say
/// which of the engine's frames a painted frame shows. `estimated` (Wayland) means GTK's presentation times are its own
/// estimates (`FrameTiming::presented`): they are then not recorded as display stamps. False when a requested file was not
/// written.
inline bool report(const Options&                                                  run,
                   Measures&                                                       measures,
                   const std::vector<webfront::frontend::gtksurface::FrameTiming>& timings,
                   bool                                                            imported,
                   std::pair<int, int>                                             scene,
                   bool                                                            estimated) {
    namespace measure = webfront::graphics::measure;
    measure::Trace engine;
    engine.name           = std::string(toString(run.mode)) + " engine";
    engine.clock          = "CLOCK_MONOTONIC";
    engine.sources        = {measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::none};
    engine.display        = measures.display;
    engine.targetHz       = run.rate;
    engine.copiesPerFrame = imported ? 0U : 1U;
    {
        const std::scoped_lock lock{measures.mutex};
        for (const auto& frame : measures.frames)
            engine.frames.push_back({
                .sequence = frame.sequence,
                .at       = {frame.produced, frame.submitted, frame.completed, std::nullopt}
            });
    }
    measure::Trace window;
    window.name       = std::string(toString(run.mode)) + " window";
    window.clock      = "CLOCK_MONOTONIC";
    window.display    = measures.display;
    window.targetHz   = run.rate;
    const auto source = estimated ? measure::Source::none : measure::Source::compositorFeedback;
    window.sources    = {measure::Source::none, measure::Source::none, measure::Source::none, source};
    for (const auto& timing : timings)
        if (timing.presented > 0 && !estimated)
            window.frames.push_back({
                .sequence = static_cast<std::uint64_t>(timing.counter),
                .at       = {std::nullopt, std::nullopt, std::nullopt, timing.presented * 1000}
            });
    bool written = true;
    for (const auto* trace : {&engine, &window}) {
        auto summary = measure::summarize(*trace);
        summary.notes.push_back("scene " + std::to_string(scene.first) + "x" + std::to_string(scene.second) + " logical units");
        if (trace == &window)
            summary.notes.push_back(std::to_string(timings.size()) + " frames painted by GTK, " + std::to_string(trace->frames.size()) + " with a display time"
                                    + (estimated ? " (on Wayland GTK only estimates them: read the compositor's wp_presentation feedback)" : ""));
        // Which screen the window was on shows in its refresh, when there are several.
        if (trace == &window && !estimated && !timings.empty())
            summary.notes.push_back("refresh interval reported: " + std::to_string(timings.back().refresh) + " us");
        for (const auto& item : summary.stages)
            if (item.intervalMs && (item.stage == measure::Stage::presentation || item.stage == measure::Stage::display))
                std::printf("%s: %zu frames, interval p50 %.2f ms, p95 %.2f ms, p99 %.2f ms, max %.2f ms\n",
                            summary.name.c_str(),
                            item.recorded,
                            item.intervalMs->p50,
                            item.intervalMs->p95,
                            item.intervalMs->p99,
                            item.intervalMs->max);
        if (trace == &window)
            std::printf("scene %dx%d, %zu frames painted by GTK, %zu with a display time\n", scene.first, scene.second, timings.size(), trace->frames.size());
        if (trace == &window && !measures.visit.empty())
            summary.notes.push_back(measures.visit);
        if (trace == &window && trace->frames.empty())
            std::printf("%s: the cadence on screen is not measured here: %s\n",
                        summary.name.c_str(),
                        estimated ? "on Wayland GTK only estimates presentation times (docs/NATIVE_RENDERING_LINUX.md)"
                                  : "nothing reported a presentation time");
        if (!run.output.empty()) {
            std::error_code ignored;  // the write below says whether the directory serves
            std::filesystem::create_directories(run.output, ignored);
            auto file = summary.name;
            std::ranges::replace(file, ' ', '-');
            const auto write = [&](const std::string& name, const std::string& content) {
                const auto    path = std::filesystem::path(run.output) / name;
                std::ofstream stream(path);
                stream << content;
                stream.close();
                if (!stream) {
                    std::fprintf(stderr, "the measures were not written to %s\n", path.string().c_str());
                    written = false;
                }
            };
            write(file + ".json", measure::toJson(summary));
            write(file + ".csv", measure::samplesCsv(*trace));
        }
    }
    return written;
}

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

/// Pumps the window for `length` and has it visit another monitor for 1 s in the middle. Says when, in nanoseconds of
/// CLOCK_MONOTONIC (the clock of the compositor's times), in `visit`. Returns why it could not, empty when it did.
inline std::string visitAnotherScreen(webfront::frontend::gtksurface::Window& window, std::chrono::steady_clock::duration length, std::string& visit) {
    using namespace std::chrono_literals;
    const auto now = [] {
        return std::to_string(std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    const auto finish = std::chrono::steady_clock::now() + length;
    pumpFor(window, std::chrono::duration_cast<std::chrono::milliseconds>(length / 2 - 500ms));
    const auto home = monitorOf(window);
    const auto away = anotherMonitor(window);
    const auto size = window.pictureSize();
    if (!away.handle)
        return "the other monitor went away during the run";
    const auto left = now();
    if (!moveToMonitor(window, away))
        return "the window did not go to the other monitor";
    const auto arrived = now();
    pumpFor(window, 1s);
    if (monitorOf(window).handle != away.handle)
        return "the window did not stay on the other monitor: it must fit on both (--size)";
    // The size is in logical units, the same at any scale but for a rounding: a scene cut to fit is not the one measured at home.
    if (const auto there = window.pictureSize(); std::abs(there.first - size.first) > 1 || std::abs(there.second - size.second) > 1)
        return "the scene was " + std::to_string(there.first) + "x" + std::to_string(there.second) + " on the other monitor instead of "
               + std::to_string(size.first) + "x" + std::to_string(size.second) + ": it must fit on both (--size)";
    const auto leaving = now();
    if (!moveToMonitor(window, home))
        return "the window did not come back to its monitor";
    const auto returned = now();
    pumpFor(window, std::chrono::duration_cast<std::chrono::milliseconds>(finish - std::chrono::steady_clock::now()));
    if (window.closed())
        return "the window was closed before the end of the measure";
    visit = "visit " + home.connector + " " + std::to_string(home.refreshHz) + " Hz to " + away.connector + " " + std::to_string(away.refreshHz) + " Hz, left "
            + left + " arrived " + arrived + " leaving " + leaving + " returned " + returned;
    return {};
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
inline int runGtkWindow(const gtkstage::Options& options, const gtkstage::Drive& drive = {}) {
    using namespace std::chrono_literals;
    namespace gfx = webfront::graphics;
    namespace gtk = webfront::frontend::gtksurface;
    using App     = gtkstage::App;

    auto               run = options;  // the mode becomes the panel's when the overlay is refused and a fallback was asked for
    gtkstage::Measures measures;       // before the engine and the presenter, which report into it
    measures.display = gtkstage::declaredDisplay();
    VulkanDmabufEngine engine;
    if (const auto why = engine.probe(); !why.empty()) {
        std::cerr << "no Vulkan: " << why << '\n';
        return 77;
    }
    gtk::Options windowOptions;
    windowOptions.title  = "WebFront native rendering (Vulkan)";
    windowOptions.width  = run.width;
    windowOptions.height = run.height;
    windowOptions.layout = run.mode == Mode::panel ? gtk::Layout::panel : gtk::Layout::overlay;
    std::shared_ptr<gtk::Window> window;
    const auto                   open = [&]() -> bool {
        if (run.sceneWidth > 0 && run.sceneHeight > 0) {
            windowOptions.width  = run.sceneWidth + (windowOptions.layout == gtk::Layout::panel ? windowOptions.panelWidth : 0);
            windowOptions.height = run.sceneHeight;
        }
        try {
            window = gtk::Window::create(windowOptions);
        } catch (const std::exception& error) {
            std::cerr << "no window: " << error.what() << '\n';
            return false;
        }
        window->holdSurface(true);  // the surface is made once the presentation is chosen
        window->show();
        // GTK has its renderer once the window has drawn.
        for (const auto limit = std::chrono::steady_clock::now() + 10s;
             std::chrono::steady_clock::now() < limit && (window->pictureSize().first <= 0 || window->environment().renderer.empty());)
            gtkstage::pumpFor(*window, 20ms);
        return true;
    };
    if (!open())
        return 77;
    if (run.changeScreen && !gtkstage::anotherMonitor(*window).handle) {
        std::cerr << "one monitor only: the window has no other screen to go to\n";
        return 77;
    }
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
    // Before any session: the proof shows its own scene and page in the window.
    if (run.mode != Mode::panel) {
        if (const auto proof = window->qualifyOverlay(run.probePage); !proof) {
            std::cout << "the page cannot be drawn over the scene here: " << proof.error() << '\n';
            if (run.refused)
                run.refused(proof.error());
            if (!run.panelFallback)
                return 77;
            std::cout << "Falling back to the panel beside the scene, as asked (--panel-fallback).\n";
            run.mode             = Mode::panel;
            windowOptions.layout = gtk::Layout::panel;
            window.reset();
            if (!open())
                return 77;
            if (format) {
                if (const auto again = gtkstage::validate(*window, engine); again)
                    format = *again;
                else
                    format.reset();
            }
        }
    }
    window->holdSurface(false);

    Controls controls{
        Settings{.load = run.load, .mode = run.mode}
    };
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
                               std::cout << "mode " << toString(mode) << '\n';
                                           },
                                           {run.mode}};  // the layout is chosen when the window is made
    TelemetryHub<App>             hub;
    App                           app{
        webfront::WebFrontConfig{.port = "0", .documentRoot = run.documentRoot}
    };
    install(app, commands, hub);
    if (run.functions)
        run.functions(app);
    app.cppFunction("window.fullscreen",
                    [loop = window->interfaceLoop().executor(), target = std::weak_ptr<gtk::Window>{window}](App::UI ui) -> webfront::ResultTask<void> {
                        // Only the view this application mounted moves its window: not a browser that reaches the server.
                        if (!ui.isEmbeddedView())
                            throw std::runtime_error("only the view of the window can change it");
                        return gtkstage::toggleFullscreen(loop, target);
                    });
    const auto page = stagePage(run.mode);
    if (run.documentRoot.empty())
        app.onUIStarted([page](App::UI ui) {  // a copy: the server outlives this scope's later objects
            ui.addScript(page);
        });
    app.start();  // the server only: the window is ours
    const auto port = ServerOnlyFrontend::port();
    if (port.empty()) {
        std::cerr << "the server did not report its port\n";
        return 1;
    }

    const auto composition = run.mode == Mode::panel ? gfx::Composition::adjacentViewport : gfx::Composition::overlay;
    // Over the scene the page covers it, so it receives the inputs and relays the scene's actions through the bridge.
    const auto               input = run.mode == Mode::panel ? gfx::InputRouting::toolkit : gfx::InputRouting::page;
    const gfx::Configuration copy{composition, gfx::Presentation::cpuImageCopy, input};
    gfx::AttachOptions       attach;
    if (format)
        attach.capabilities = {
            .preferred = {composition, gfx::Presentation::imageImport, input},
            .fallbacks = {copy}
        };
    else
        attach.capabilities = {.preferred = copy, .fallbacks = {}};
    attach.url     = "http://127.0.0.1:" + port + (run.documentRoot.empty() ? "/" : "/index.html") + run.fragment;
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
    if (run.observe)
        presenting.observe = run.observe;
    else if (run.report)
        presenting.observe = [&measures](const FrameEvent& event) {
            const std::scoped_lock lock{measures.mutex};
            if (measures.frames.size() < 100'000)
                measures.frames.push_back(event);
        };
    Presenter presenter{session->surface(), engine, controls, presenting};
    window->recordFrameTimings(run.report);
    presenter.start();

    std::string drivenFailure;
    if (drive) {
        gtkstage::Stage stage{*window, controls, engine, *session};
        drivenFailure = drive(stage);
    } else if (run.changeScreen) {
        drivenFailure = gtkstage::visitAnotherScreen(
            *window,
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(run.seconds)),
            measures.visit);
        if (!measures.visit.empty())
            std::cout << measures.visit << '\n';
    } else {
        const auto limit = run.seconds > 0 ? std::chrono::steady_clock::now()
                                                 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(run.seconds))
                                           : std::chrono::steady_clock::time_point::max();
        while (!window->closed() && std::chrono::steady_clock::now() < limit)
            gtkstage::pumpFor(*window, 20ms);
    }
    const auto shown   = window->images()->shownFrames();
    const auto timings = window->frameTimings();
    const auto scene   = window->pictureSize();
    window->close();
    window->pump();
    const bool stopped = presenter.stop();
    const auto done    = presenter.telemetry();  // after stop(), which waits for the frames still on the GPU: they count too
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
    const bool measured = !run.report
                          || gtkstage::report(run,
                                              measures,
                                              timings,
                                              presentation == gfx::Presentation::imageImport,
                                              scene,
                                              window->environment().backend == gtk::Backend::wayland);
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
    return measured ? 0 : 1;  // the measures asked for and not written
}

}  // namespace nativerender

#endif
