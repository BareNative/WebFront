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
    #include "RunReport.hpp"
    #include "RunTrace.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include "ServerOnlyFrontend.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/frontend/WKWebViewSurface.hpp>
    #include <webfront/WebFront.hpp>

    #include <algorithm>
    #include <atomic>
    #include <chrono>
    #include <cmath>
    #include <condition_variable>
    #include <cstdio>
    #include <functional>
    #include <iostream>
    #include <map>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>
    #include <string_view>

    #include <sys/resource.h>
    #include <time.h>

namespace nativerender {

/// @brief What a run of the window measures, beside what it always prints (docs/PRESENTATION_MEASURE.md).
struct MacMeasure {
    bool        report{false};        ///< Print the intervals and the latency of a measured window that starts after a warm-up of 1 s.
    std::string output{};             ///< Empty, or a directory where the summary (JSON) and the samples (CSV) are written.
    bool        blockJs{false};       ///< The page's script loops for 1 s in the middle of the window.
    bool        minimize{false};      ///< The window is miniaturized for 1 s in the middle of the window.
    bool        changeScreen{false};  ///< The window spends 1 s of the middle of the window on another screen.
};

namespace macstage {

/// Nanoseconds of mach_absolute_time, the clock of `presentedTime`.
inline std::int64_t uptimeNanoseconds() {
    return static_cast<std::int64_t>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW));
}
inline std::int64_t steadyNanoseconds() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
/// What to add to a mach_absolute_time instant to read it on the presenter's steady clock.
inline std::int64_t steadyMinusUptime() {
    return steadyNanoseconds() - uptimeNanoseconds();
}
inline double cpuSeconds() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    const auto seconds = [](const timeval& value) {
        return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_usec) * 1e-6;
    };
    return seconds(usage.ru_utime) + seconds(usage.ru_stime);
}
/// What the engine's and Metal's threads record.
struct Recorder {
    std::mutex                      mutex;
    RunSamples                      samples;  ///< Under `mutex`.
    std::map<std::uint64_t, double> gpuMs;    ///< Under `mutex`: frame sequence, how long the GPU ran its command buffer.
};

/// What the middle of the measured window did to the run.
struct Disturbance {
    std::string  what{};                 ///< Empty: nothing.
    std::int64_t from{0}, to{0};         ///< On the presenter's steady clock.
    unsigned     samples{0}, hidden{0};  ///< Looks at the window, and those that found it unseen for no reason of the run.
    std::string  screen{};               ///< The other screen, as the published geometry gave it there.
};

/// An NSScreen the window is not on, null when there is none.
inline id anotherScreen(webfront::frontend::cocoasurface::Window& window) {
    namespace cocoa    = webfront::frontend::cocoasurface;
    const auto screens = cocoa::msg(cocoa::classNamed("NSScreen"), "screens");
    const auto here    = cocoa::msg(window.nativeWindow(), "screen");
    const auto count   = cocoa::msg<unsigned long>(screens, "count");
    for (unsigned long index = 0; index < count; ++index)
        if (const auto screen = cocoa::msg(screens, "objectAtIndex:", index); !cocoa::msg<BOOL>(screen, "isEqual:", here))
            return screen;
    return nullptr;
}

/// Puts the top left of the window at that of the visible part of `screen`.
inline void moveToScreen(webfront::frontend::cocoasurface::Window& window, id screen) {
    namespace cocoa  = webfront::frontend::cocoasurface;
    const auto frame = cocoa::rectOf(screen, "visibleFrame");
    cocoa::msg<void, CGPoint>(window.nativeWindow(), "setFrameTopLeftPoint:", CGPoint{frame.origin.x, frame.origin.y + frame.size.height});
}

/// Drives the measured window: a camera change every 100 ms, posted to the controls (not an event of the system), and the
/// disturbance in its middle. Returns why it could not, empty when it did.
inline std::string measuredWindow(webfront::frontend::cocoasurface::Window& window,
                                  Controls&                                 controls,
                                  Recorder&                                 recorder,
                                  const MacMeasure&                         measure,
                                  std::chrono::steady_clock::duration       length,
                                  Disturbance&                              disturbance) {
    using namespace std::chrono_literals;
    namespace cocoa    = webfront::frontend::cocoasurface;
    const auto began   = std::chrono::steady_clock::now();
    const auto finish  = began + length;
    const auto middle  = began + length / 2 - 500ms;
    bool       started = false, restored = false;
    const bool returns = measure.minimize || measure.changeScreen;
    CGPoint    home{};
    id         homeScreen = nullptr;  // AppKit keeps the screens; compared only
    for (unsigned step = 0; std::chrono::steady_clock::now() < finish; ++step) {
        if (window.closed())
            return "the window was closed before the end of the measure";
        const auto stamp = steadyNanoseconds();
        if (const auto posted = controls.post(SetCamera{
                {0.4 + 0.01 * (step % 50), 0.35, 6.0}
        })) {
            const std::scoped_lock lock{recorder.mutex};
            recorder.samples.inputs[*posted] = stamp;
        }
        if (!started && std::chrono::steady_clock::now() >= middle) {
            started = true;
            if (measure.blockJs) {
                if (!window.evaluate("setTimeout(() => { const from = Date.now(); while (Date.now() < from + 1000); window.stalled = from; }, 0); 'armed'"))
                    return "the page did not take the script that blocks it";
            } else if (measure.minimize) {
                disturbance.what = "the window was miniaturized";
                disturbance.from = steadyNanoseconds();
                cocoa::msg<void>(window.nativeWindow(), "miniaturize:", static_cast<id>(nullptr));
            } else if (measure.changeScreen) {
                const auto away = anotherScreen(window);
                if (!away)
                    return "the other screen went away during the run";
                home             = cocoa::rectOf(window.nativeWindow(), "frame").origin;
                homeScreen       = cocoa::msg(window.nativeWindow(), "screen");
                disturbance.what = "the window was on another screen";
                disturbance.from = steadyNanoseconds();
                moveToScreen(window, away);
            }
        }
        window.pumpFor(100ms);
        // A window another one covers, or a screen that sleeps, is not presented: the run says it, the reader discards it. The
        // second a miniaturized window needs to come back is not counted.
        if (!(started && measure.minimize && std::chrono::steady_clock::now() < middle + 2s)) {
            ++disturbance.samples;
            disturbance.hidden += window.environment().occluded ? 1U : 0U;
        }
        if (started && returns && !restored && std::chrono::steady_clock::now() >= middle + 1s) {
            restored       = true;
            disturbance.to = steadyNanoseconds();
            if (measure.minimize)
                cocoa::msg<void>(window.nativeWindow(), "deminiaturize:", static_cast<id>(nullptr));
            else {
                if (cocoa::msg<BOOL>(cocoa::msg(window.nativeWindow(), "screen"), "isEqual:", homeScreen))
                    return "the window did not stay on the other screen";
                if (const auto& there = window.publishedGeometry())
                    disturbance.screen = "scale " + std::to_string(there->scale) + ", at most " + std::to_string(std::lround(there->refreshHz.value_or(0)))
                                         + " Hz";
                cocoa::msg<void, CGPoint>(window.nativeWindow(), "setFrameOrigin:", home);
            }
        }
    }
    if (measure.blockJs) {
        const auto ran = window.evaluate("String(window.stalled || '')");
        if (!ran || ran->empty())
            return "the script that blocks the page did not run";
        // The page's clock is the system's: brought to the steady clock, to the millisecond.
        const auto wall  = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const auto from  = std::stoll(*ran) * 1'000'000 + (steadyNanoseconds() - wall);
        disturbance.what = "the page's script was blocked";
        disturbance.from = from;
        disturbance.to   = from + 1'000'000'000;
    }
    return {};
}

}  // namespace macstage


/// Runs the scene in an AppKit window with a Metal layer beside the web panel, for `seconds` or until the window is closed (0: until
/// closed). 0 when frames were presented and the layer was given back.
///
/// `drive`, when given, replaces the wait: it runs once the page can be loaded, on the interface thread, with the window and the
/// controls, and returns the reason it failed, empty when it succeeded (a test of the page's commands drives the real page this way).
///
/// With `measure.report`, the run lasts `seconds` after a warm-up of one second and prints what docs/PRESENTATION_MEASURE.md
/// defines; it returns 77 when no window can be seen, as nothing would be displayed.
inline int runMacWindow(double                                                                           seconds,
                        std::uint32_t                                                                    load,
                        double                                                                           rate,
                        std::function<std::string(webfront::frontend::cocoasurface::Window&, Controls&)> drive    = {},
                        const MacMeasure&                                                                measure  = {},
                        MetalEngine::Shading                                                             shading  = MetalEngine::Shading::gpu,
                        bool                                                                             discreet = false) {
    using namespace std::chrono_literals;
    namespace gfx   = webfront::graphics;
    namespace cocoa = webfront::frontend::cocoasurface;
    using App       = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

    if (measure.changeScreen && cocoa::msg<unsigned long>(cocoa::msg(cocoa::classNamed("NSScreen"), "screens"), "count") < 2) {
        std::cerr << "one screen only: the window has no other one to go to\n";
        return 77;
    }
    cocoa::Options windowOptions;
    windowOptions.title    = "WebFront native rendering (Metal)";
    windowOptions.discreet = discreet;  // for the tests, on a machine someone is using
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
    if (window->environment().occluded && measure.report) {
        std::cerr << "no window can be seen in this session: there is nothing to measure\n";
        return 77;
    }
    if (window->environment().occluded) {
        std::cout << "No window can be seen in this session (locked screen, sleeping display): frames are presented anyway and the display shows none.\n";
        window->ignoreOcclusion(true);
    }

    if (measure.report) {
        // Nothing may cover what is measured: above the other windows (NSFloatingWindowLevel), and on every Space, a
        // full-screen application's included (CanJoinAllSpaces and FullScreenAuxiliary).
        cocoa::msg<void, long>(window->nativeWindow(), "setLevel:", 3L);
        cocoa::msg<void, unsigned long>(window->nativeWindow(), "setCollectionBehavior:", (1UL << 0) | (1UL << 8));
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

    const auto           recorder = std::make_shared<macstage::Recorder>();
    const auto           offset   = macstage::steadyMinusUptime();
    MetalEngine::Options drawing;
    drawing.shading = shading;
    Presenter::Options presenting;
    if (measure.report) {
        drawing.displayed = [recorder, offset](std::uint64_t sequence, double seconds) {
            const std::scoped_lock lock{recorder->mutex};
            recorder->samples.displayed[sequence] = static_cast<std::int64_t>(seconds * 1e9) + offset;
        };
        drawing.timed = [recorder](std::uint64_t sequence, double seconds) {
            const std::scoped_lock lock{recorder->mutex};
            recorder->gpuMs[sequence] = seconds * 1e3;
        };
        presenting.observe = [recorder](const FrameEvent& event) {
            const std::scoped_lock lock{recorder->mutex};
            recorder->samples.events.push_back(event);
        };
    }
    MetalEngine engine{std::move(drawing)};
    presenting.frameInterval = std::chrono::microseconds{static_cast<long>(1e6 / rate)};
    presenting.publish       = hub.publisher();
    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();

    const auto            limit = seconds > 0 ? std::chrono::steady_clock::now()
                                                    + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds))
                                              : std::chrono::steady_clock::time_point::max();
    std::string           drivenFailure;
    std::int64_t          measuredFrom = 0, measuredTo = 0;
    double                cpuPercent = 0;
    macstage::Disturbance disturbance;
    if (measure.report) {
        window->pumpFor(1s);  // the warm-up: the page is loaded and the first frames are shown
        const auto length = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
        const auto cpu    = macstage::cpuSeconds();
        measuredFrom      = macstage::steadyNanoseconds();
        drivenFailure     = macstage::measuredWindow(*window, controls, *recorder, measure, length, disturbance);
        measuredTo        = macstage::steadyNanoseconds();
        cpuPercent        = 100.0 * (macstage::cpuSeconds() - cpu) * 1e9 / static_cast<double>(measuredTo - measuredFrom);
        window->pumpFor(200ms);  // the display reports the last frames after they were shown
    } else if (drive)
        drivenFailure = drive(*window, controls);
    else
        while (!window->closed() && std::chrono::steady_clock::now() < limit)
            window->pumpFor(20ms);
    const auto environment_ = window->environment();
    const auto scenePixels  = window->publishedGeometry() ? window->publishedGeometry()->pixels() : gfx::PixelRect{};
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
    std::printf("%u frames submitted, %u finished, %u shown by the display\n", done.submitted, done.completed, static_cast<unsigned>(engine.presentedFrames()));
    if (!stopped || !idle || *idle != gfx::IdleStatus::idle) {
        std::cerr << "the engine did not give the layer back\n";
        return 1;
    }
    if (!drivenFailure.empty()) {
        std::cerr << drivenFailure << '\n';
        return 1;
    }
    if (measure.report) {
        const std::scoped_lock lock{recorder->mutex};
        namespace m = webfront::graphics::measure;
        m::Trace   trace;
        const bool onCpu = shading == MetalEngine::Shading::cpu;
        trace.name       = std::string("macOS panel (Metal, WKWebView, ") + (onCpu ? "CPU" : "GPU") + " ray tracing)";
        trace.clock      = "std::chrono::steady_clock; display stamps converted from mach_absolute_time";
        trace.sources    = {m::Source::cpuClock, m::Source::cpuClock, m::Source::cpuClock, m::Source::compositorFeedback};
        trace.display    = declaredDisplay();
        trace.targetHz   = rate;
        trace.frames     = runFrames(recorder->samples, measuredFrom, measuredTo);
        trace.cpuPercent = cpuPercent;
        // The CPU's pixels into a Metal buffer and that buffer into the drawable, or the shader's buffer into the drawable.
        trace.copiesPerFrame = onCpu ? 2 : 1;
        std::vector<std::string> notes{
            "scene " + std::to_string(scenePixels.width) + "x" + std::to_string(scenePixels.height) + " pixels, load " + std::to_string(load),
            "maximum refresh of the screen reported by AppKit: " + std::to_string(environment_.maxFramesPerSecond) + " Hz, on " + environment_.device,
            "longest time without a new frame on the display: " + std::to_string(longestWithoutDisplay(recorder->samples, measuredFrom, measuredTo) / 1'000'000)
                + " ms",
            "the window was unseen at " + std::to_string(disturbance.hidden) + " of " + std::to_string(disturbance.samples) + " looks",
            "input: a camera change posted to the controls of the scene, not an event of the system",
            "clock offset drift over the run: " + std::to_string((macstage::steadyMinusUptime() - offset) / 1000) + " us"};
        std::vector<double> gpu;
        for (const auto& frame : trace.frames)
            if (const auto timed = recorder->gpuMs.find(frame.sequence); timed != recorder->gpuMs.end())
                gpu.push_back(timed->second);
        char times[128];
        std::snprintf(times, sizeof(times), "p50 %.2f ms, p99 %.2f ms, max %.2f ms", quantileOf(gpu, 0.5), quantileOf(gpu, 0.99), quantileOf(gpu, 1.0));
        notes.push_back("GPU time of a command buffer (" + std::string(onCpu ? "copies only" : "shader and copy") + "): " + times);
        if (!disturbance.what.empty())
            notes.push_back(disturbance.what + " for " + std::to_string((disturbance.to - disturbance.from) / 1'000'000)
                            + " ms: " + std::to_string(displayedBetween(recorder->samples, disturbance.from, disturbance.to)) + " frames displayed meanwhile");
        if (!disturbance.screen.empty())
            notes.push_back("the other screen, as AppKit gives it: " + disturbance.screen);
        if (!writeRunReport(measure.output, trace, notes))
            return 1;
    }
    return done.completed > 0 && engine.failedFrames() == 0 ? 0 : 1;
}

}  // namespace nativerender

#endif
