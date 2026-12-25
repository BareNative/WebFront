// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — test/web
// Role: The input latency of the three routing paths on macOS, from an injected event to the frame that answers it (#1003).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measure run by hand, never by CTest; events are given to AppKit's views, not made by a device; docs/INPUT_ROUTING_MEASURE.md

#pragma once

#include "../../examples/native-rendering/MetalEngine.hpp"
#include "../../examples/native-rendering/Presenter.hpp"
#include "../../examples/native-rendering/ServerOnlyFrontend.hpp"
#include "../driver/TestFrontend.hpp"
#include <webfront/components/graphics/Desktop.hpp>
#include <webfront/components/graphics/Measure.hpp>
#include <webfront/frontend/WKWebViewSurface.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace inputlatency {

namespace gfx   = webfront::graphics;
namespace cocoa = webfront::frontend::cocoasurface;
using namespace std::chrono_literals;

enum class Path : std::uint8_t { toolkit, page, regions };
enum class Load : std::uint8_t { idle, animated, blocked };

[[nodiscard]] inline std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// The stamps of the sample in flight, written by the threads that see it pass.
struct Stamps {
    std::atomic<std::int64_t> injected{0}, delivered{0}, submitted{0}, completed{0};
    std::atomic<double>       wanted{0};    ///< The camera distance that marks the frame answering the sample.
    std::atomic<int>          expected{0};  ///< The number of the press in flight, as the page counts them.

    /// The engine's side of the input: it changes what the next frame shows.
    void deliver(nativerender::Controls& controls) {
        std::int64_t none = 0;
        if (injected != 0 && delivered.compare_exchange_strong(none, now()))
            static_cast<void>(controls.post(nativerender::SetCamera{{.distance = wanted}}));
    }
};

/// The Metal engine, stamping the first frame made with what a sample asked for.
class StampingEngine final : public nativerender::TargetEngine {
public:
    explicit StampingEngine(Stamps& into) : stamps(into) { }
    void submit(const nativerender::Frame& frame, void* target, std::function<void()> done) override {
        std::int64_t none    = 0;
        const bool   answers = stamps.delivered != 0 && frame.settings.camera.distance == stamps.wanted && stamps.submitted.compare_exchange_strong(none, -1);
        if (answers)
            done = [this, inner = std::move(done)] {
                stamps.completed = now();
                inner();
            };
        metal.submit(frame, target, std::move(done));
        if (answers)
            stamps.submitted = now();
    }
    void interrupt() noexcept override {
        metal.interrupt();
    }

private:
    Stamps&                   stamps;
    nativerender::MetalEngine metal{nativerender::MetalEngine::Options{.shading = nativerender::MetalEngine::Shading::cpu}};
};

/// Where the mouse press of the toolkit path lands: a plain view over the scene, as an application without routing would write it.
struct ToolkitSink {
    Stamps*                 stamps{nullptr};
    nativerender::Controls* controls{nullptr};
};

inline ToolkitSink& toolkitSink() {
    static ToolkitSink sink;
    return sink;
}

inline id makeToolkitView(CGRect frame) {
    const auto cls = cocoa::detail::ownedClass(
        "WebFrontLatencyToolkit",
        [](Class created) {
            cocoa::detail::addMethod(
                created,
                "mouseDown:",
                +[](id, SEL, id) {
                    toolkitSink().stamps->deliver(*toolkitSink().controls);
                },
                "v@:@");
        },
        "NSView");
    return cocoa::msg(cocoa::msg(reinterpret_cast<id>(cls), "alloc"), "initWithFrame:", frame);
}

struct Cell {
    gfx::measure::Summary                    frames;
    std::optional<gfx::measure::Percentiles> delivery, submission;
    int                                      late{0};     ///< Answered only after the host then asked the page something, counted in no percentile.
    int                                      lost{0};     ///< Not answered even so.
    std::string                              visibility;  ///< What the page says of itself at the end of the cell.
};

constexpr auto answerLimit = 3s;
constexpr auto lateLimit   = 20s;

/// Everything of one path: the window, the session, the engine and, for the page path, the application that serves the page.
/// `configure` applies the tests' transparency control to the views of the overlay.
inline std::vector<Cell> measurePath(Path path, int samples, int blockedSamples, void (*configure)(void*)) {
    using App              = webfront::WebFrontWithFrontend<nativerender::ServerOnlyFrontend>;
    const bool     overlay = path != Path::toolkit;
    cocoa::Options options;
    options.title    = "WebFront input latency";
    options.layout   = overlay ? cocoa::Layout::overlay : cocoa::Layout::panel;
    options.discreet = webfront::testdriver::discreetWindows();
    if (overlay)
        options.configureView = configure;
    auto window = cocoa::Window::create(options);
    window->show();
    window->ignoreOcclusion(true);
    window->pumpFor(500ms);
    if (overlay)
        if (const auto proof = window->qualifyOverlay(); !proof)
            throw std::runtime_error("the overlay did not qualify: " + proof.error());

    Stamps                 stamps;
    nativerender::Controls controls{nativerender::Settings{.load = 2}};
    App                    app{webfront::WebFrontConfig{.port = "0"}};
    app.cppFunction("latency.input", [&stamps, &controls](int press) {
        if (press == stamps.expected)  // the answer to a press already given up is nobody's
            stamps.deliver(controls);
    });
    app.onUIStarted([](App::UI ui) {
        ui.addScript("document.body.style.cssText='margin:0;background:transparent';document.documentElement.style.background='transparent';"
                     "document.body.innerHTML=\"<div id='moving' style='position:absolute;left:10px;top:10px;width:40px;height:40px;background:#c33'></div>\";"
                     "addEventListener('pointerdown',()=>{if(window.relay)webFront.cppFunction('latency.input')(window.presses=(window.presses||0)+1)});"
                     "webFront.ready.then(()=>{window.ready=true});");
    });
    app.start();

    gfx::AttachOptions attach;
    attach.capabilities = {
        .preferred = overlay ? gfx::Configuration{gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}
                             : gfx::Configuration{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
        .fallbacks = {}
    };
    attach.url     = "http://127.0.0.1:" + nativerender::ServerOnlyFrontend::port() + "/";
    attach.proofs  = app.viewProofs();
    auto attaching = gfx::attachDesktop(window->interfaceLoop().executor(), window, std::move(attach));
    while (attaching.wait_for(0s) != std::future_status::ready)
        window->pumpFor(10ms);
    auto attached = attaching.get();
    if (!attached)
        throw std::runtime_error("no surface: " + attached.error().message);
    auto session = std::move(*attached);

    StampingEngine                   engine{stamps};
    nativerender::Presenter::Options presenting;
    presenting.frameInterval = std::chrono::microseconds{16667};
    nativerender::Presenter presenter{session.surface(), engine, controls, presenting};
    presenter.start();

    const auto wait = [&](auto done, std::chrono::milliseconds within) {
        const auto limit = std::chrono::steady_clock::now() + within;
        while (!done() && std::chrono::steady_clock::now() < limit)
            window->pumpFor(1ms);
        return done();
    };
    if (!wait(
            [&] {
                return window->evaluate("String(window.ready===true)").value_or("") == "true";
            },
            10s))
        throw std::runtime_error("the page never became ready");
    if (path == Path::page)
        static_cast<void>(window->evaluate("window.relay=true"));

    auto*      native  = window->nativeWindow();
    auto*      content = cocoa::msg(native, "contentView");
    const auto bounds  = cocoa::rectOf(content, "bounds").size;
    // A point of the scene: the middle of the pane it fills.
    const CGPoint at{overlay ? bounds.width / 2 : 100.0, bounds.height / 2};

    auto             queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter router{queue};
    id               toolkitView = nullptr;
    if (path == Path::toolkit) {
        toolkitSink() = {&stamps, &controls};
        toolkitView   = makeToolkitView({
            {  0,             0},
            {200, bounds.height}
        });
        cocoa::msg<void>(content, "addSubview:", toolkitView);
    } else if (path == Path::regions) {
        router.surface(1,
                       {
                           .bounds = {.x = 0, .y = 0, .width = bounds.width, .height = bounds.height}
        });
        router.view(1);
        gfx::RegionSet set{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = bounds.width, .viewportHeight = bounds.height};
        set.epoch   = router.epoch();
        set.regions = {
            {.x = 0, .y = 0, .width = bounds.width, .height = bounds.height, .kind = gfx::RegionKind::scene}
        };
        if (router.publish(set) != gfx::RegionsVerdict::accepted)
            throw std::runtime_error("the regions were refused");
        window->routeInputs({.router = &router, .synchronize = {}});
    }
    const auto press = [&](unsigned long type, id target) {
        const auto event = cocoa::msg(cocoa::classNamed("NSEvent"),
                                      "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                                      type,
                                      at,
                                      0UL,
                                      0.0,
                                      cocoa::msg<long>(native, "windowNumber"),
                                      static_cast<id>(nullptr),
                                      1L,
                                      1L,
                                      1.0F);
        cocoa::msg<void>(target, type == 1UL ? "mouseDown:" : "mouseUp:", event);
    };

    std::vector<Cell> cells;
    std::minstd_rand  random{1003};
    for (const auto load : {Load::idle, Load::animated, Load::blocked}) {
        if (load == Load::animated)
            static_cast<void>(
                window->evaluate("(function move(t){if(window.still)return;document.getElementById('moving').style.transform='translateX('+(t%1000)/5+'px)';"
                                 "requestAnimationFrame(move)})(0)"));
        if (load == Load::blocked)
            static_cast<void>(window->evaluate("window.still=true"));
        gfx::measure::Trace trace;
        trace.name                                                                 = "input latency";
        trace.clock                                                                = "std::chrono::steady_clock";
        trace.targetHz                                                             = 60;
        trace.sources[static_cast<std::size_t>(gfx::measure::Stage::submission)]   = gfx::measure::Source::cpuClock;
        trace.sources[static_cast<std::size_t>(gfx::measure::Stage::presentation)] = gfx::measure::Source::cpuClock;  // GPU completion seen by the CPU
        std::vector<double> delivery, submission;
        Cell                cell;
        const int           wanted = load == Load::blocked ? blockedSamples : samples;
        constexpr int       warmup = 10;  // the first presses of a cell, discarded
        for (int sample = -warmup; sample < wanted; ++sample) {
            // Not in step with the frames of the engine.
            window->pumpFor(std::chrono::milliseconds(20 + random() % 17));
            if (load == Load::blocked) {
                static_cast<void>(window->evaluate("setTimeout(()=>{const end=Date.now()+1000;while(Date.now()<end);},0);'ok'"));
                window->pumpFor(200ms);
            }
            stamps.wanted    = (sample + warmup) % 2 == 0 ? 7.0 : 6.5;
            stamps.delivered = 0;
            stamps.submitted = 0;
            stamps.completed = 0;
            if (path == Path::page)
                ++stamps.expected;
            stamps.injected = now();
            id target = path == Path::page ? cocoa::msg(content, "hitTest:", at) : path == Path::regions ? cocoa::msg(content, "hitTest:", at) : toolkitView;
            press(1UL, target);
            if (path == Path::regions) {
                // What the application's consumer does when the queue wakes it.
                if (!queue->drain().empty())
                    stamps.deliver(controls);
            }
            const auto completed = [&] {
                return stamps.completed != 0 && stamps.submitted > 0;
            };
            const bool answered = wait(completed, answerLimit);
            // Before the button goes up, the page is asked something: a press it was holding arrives with that, a lost one does not.
            if (!answered)
                static_cast<void>(window->evaluate("'awake'", 10s));
            const bool late = !answered && wait(completed, lateLimit - answerLimit);
            press(2UL, target);
            static_cast<void>(queue->drain());
            // A press the page never heard of would leave its count behind: take it again.
            if (!answered && path == Path::page)
                stamps.expected = std::stoi(window->evaluate("String(window.presses||0)", 10s).value_or("0"));
            if (sample < 0) {
                stamps.injected = 0;
                continue;
            }
            if (!answered) {
                ++(late ? cell.late : cell.lost);
                stamps.injected = 0;
                continue;
            }
            const std::int64_t began = stamps.injected;
            delivery.push_back(static_cast<double>(stamps.delivered - began) / 1e6);
            submission.push_back(static_cast<double>(stamps.submitted - began) / 1e6);
            gfx::measure::FrameRecord record{.sequence = static_cast<std::uint64_t>(sample), .input = gfx::measure::Nanoseconds{began}};
            record.at[static_cast<std::size_t>(gfx::measure::Stage::submission)]   = gfx::measure::Nanoseconds{stamps.submitted.load()};
            record.at[static_cast<std::size_t>(gfx::measure::Stage::presentation)] = gfx::measure::Nanoseconds{stamps.completed.load()};
            trace.frames.push_back(record);
            stamps.injected = 0;
        }
        cell.visibility = window->evaluate("document.visibilityState", 10s).value_or("unknown");
        cell.frames     = gfx::measure::summarize(trace);
        cell.delivery   = gfx::measure::percentiles(std::move(delivery));
        cell.submission = gfx::measure::percentiles(std::move(submission));
        cells.push_back(std::move(cell));
    }

    window->routeInputs({});
    if (toolkitView) {
        cocoa::msg<void>(toolkitView, "removeFromSuperview");
        cocoa::msg<void>(toolkitView, "release");
    }
    window->close();
    window->pump();
    static_cast<void>(presenter.stop());
    app.shutdown();
    static_cast<void>(session.awaitIdle(5s));
    return cells;
}

/// What routing itself costs with as many regions as a publication may hold, and publications in a burst.
inline void measureRouter() {
    auto             queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter router{queue};
    router.surface(1,
                   {
                       .bounds = {.x = 0, .y = 0, .width = 1000, .height = 1000}
    });
    router.view(1);
    gfx::RegionSet set{.view = 1, .generation = 1, .document = 1, .sequence = 0, .viewportWidth = 1000, .viewportHeight = 1000};
    set.epoch = router.epoch();
    for (std::size_t index = 0; index < gfx::maxRegions; ++index)
        set.regions.push_back({.x = static_cast<double>(index), .y = 0, .width = 1, .height = 1, .kind = gfx::RegionKind::page});
    std::vector<double> publish, locate;
    for (int round = 0; round < 10000; ++round) {
        set.sequence = static_cast<std::uint64_t>(round) + 1;
        auto start   = now();
        if (router.publish(set) != gfx::RegionsVerdict::accepted)
            throw std::runtime_error("a publication of the burst was refused");
        publish.push_back(static_cast<double>(now() - start) / 1e3);
        start                   = now();
        volatile const auto who = router.recipientAt({999, 999});  // no region: every one is looked at
        static_cast<void>(who);
        locate.push_back(static_cast<double>(now() - start) / 1e3);
    }
    const auto published = gfx::measure::percentiles(std::move(publish));
    const auto located   = gfx::measure::percentiles(std::move(locate));
    std::cout << "\nrouter, " << gfx::maxRegions << " regions, 10000 publications in a row (microseconds, p50 / p95 / p99)\n"
              << "publish: " << published->p50 << " / " << published->p95 << " / " << published->p99 << '\n'
              << "recipientAt, no region matching: " << located->p50 << " / " << located->p95 << " / " << located->p99 << '\n';
}

inline int run(int samples, void (*configure)(void*)) {
    const auto text = [](const std::optional<gfx::measure::Percentiles>& value) {
        if (!value)
            return std::string{"not measured"};
        std::ostringstream out;
        out << std::fixed << std::setprecision(1) << value->p50 << " / " << value->p95 << " / " << value->p99;
        return out.str();
    };
    std::cout << "input latency, ms from the injected event (p50 / p95 / p99); " << samples << " samples, a fifth of that with the page blocked\n"
              << "stamps the system does not give: reception of an injected event (the injection stands for it) and the display of a frame\n"
              << "| path | page | delivered to the engine | frame submitted | frame finished by the GPU | late | lost | page says |\n"
              << "| --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (const auto path : {Path::toolkit, Path::page, Path::regions}) {
        const auto cells = measurePath(path, samples, std::max(samples / 5, 5), configure);
        for (std::size_t load = 0; load < cells.size(); ++load)
            std::cout << "| "
                      << (path == Path::toolkit ? "toolkit"
                          : path == Path::page  ? "page"
                                                : "regions")
                      << " | "
                      << (load == 0   ? "idle"
                          : load == 1 ? "animated"
                                      : "blocked 1 s")
                      << " | " << text(cells[load].delivery) << " | " << text(cells[load].submission) << " | " << text(cells[load].frames.inputToImageMs)
                      << " | " << cells[load].late << " | " << cells[load].lost << " | " << cells[load].visibility << " |\n";
    }
    measureRouter();
    return 0;
}

}  // namespace inputlatency
