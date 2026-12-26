// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — test/web
// Role: The input latency of the three routing paths on Linux, from an event of the compositor to the frame GTK paints with its answer (#1003).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measure run by hand under test/tools/WithGnomeShell.sh, never by CTest; the window and engine of the example; docs/INPUT_ROUTING_MEASURE.md

#pragma once

#include "../../examples/native-rendering/GtkWindow.hpp"
#include "InputLatency.hpp"
#include "ShellPointer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <dlfcn.h>

namespace inputlatency {

namespace gtk = webfront::frontend::gtksurface;
using namespace std::chrono_literals;

/// The stamps of the press in flight, in the clock of `now()`, written by the threads that see it pass. 0: not yet.
struct Stamps {
    std::atomic<std::int64_t>  received{0}, delivered{0}, submitted{0}, completed{0};
    std::atomic<std::uint64_t> revision{0};  ///< Of the settings the press asked for: the first frame made with them answers it.
    std::atomic<bool>          armed{false};

    static void once(std::atomic<std::int64_t>& stamp, std::int64_t value) {
        std::int64_t none = 0;
        stamp.compare_exchange_strong(none, value);
    }
    void clear() {
        for (auto* stamp : {&received, &delivered, &submitted, &completed})
            *stamp = 0;
        revision = 0;
    }
};

struct Cell {
    std::vector<double> receive, deliver, submit, complete, paint;
    int                 late{0}, lost{0};
    std::string         visibility;
};

constexpr auto answerLimit = 3s;
constexpr auto lateLimit   = 20s;

/// Turns the window's loop until `done`: it looks again every tenth of a millisecond, which bounds what the measure adds to a stamp.
template <typename Done>
bool turn(gtk::Window& window, Done done, std::chrono::milliseconds within) {
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!done()) {
        if (std::chrono::steady_clock::now() > limit)
            return false;
        if (!window.pump())
            std::this_thread::sleep_for(100us);
    }
    return true;
}

/// The widget of the window of the stage, the only one of this process, taken from GTK: the adapter does not lend it.
inline void* onlyWindow() {
    void* library = dlopen("libgtk-4.so.1", RTLD_NOW | RTLD_NOLOAD);
    if (!library)
        return nullptr;
    const auto windows = reinterpret_cast<void* (*)()>(dlsym(library, "gtk_window_get_toplevels"));
    const auto item    = reinterpret_cast<void* (*)(void*, unsigned)>(dlsym(library, "g_list_model_get_item"));
    const auto unref   = reinterpret_cast<void (*)(void*)>(dlsym(library, "g_object_unref"));
    void*      window  = windows && item && unref ? item(windows(), 0) : nullptr;
    if (window)
        unref(window);  // GTK holds it as long as it is open
    dlclose(library);
    return window;
}

/// What each event and each press of the window runs, for the C callbacks of GTK.
struct Handlers {
    std::function<void()> received, pressed;
};

inline std::string measurePath(Path path, int samples, int blockedSamples, Stamps& stamps, nativerender::gtkstage::Stage& stage, std::vector<Cell>& cells) {
    auto&      window = stage.window;
    auto&      g      = gtk::detail::gtk();
    const auto script = [&](const std::string& text) {
        return window.evaluate(text).value_or("");
    };
    if (!turn(
            window,
            [&] {
                return script("String(typeof webFront === 'object' && document.querySelector('#native-scene') !== null)") == "true";
            },
            20s))
        return "the page never became ready";
    shellinject::Pointer pointer{[&window](std::chrono::milliseconds time) {
                                     turn(
                                         window,
                                         [] {
                                             return false;
                                         },
                                         time);
                                 },
                                 [&window](const std::string& text) {
                                     return window.evaluate(text);
                                 }};
    const bool           over = path != Path::toolkit;
    // The page tells where it is; the presses then go to the middle of the scene.
    if (auto why = pointer.calibrate(over ? 300 : window.pictureSize().first + 100, 250); !why.empty())
        return why;
    const auto [sceneWidth, sceneHeight] = window.pictureSize();
    const double atX = over ? sceneWidth / 2. : -sceneWidth / 2., atY = sceneHeight / 2.;

    // The toolkit's events of the window: what the application receives, and the press of a scene without routing.
    Handlers handlers;
    handlers.received = [&stamps] {
        if (stamps.armed)
            Stamps::once(stamps.received, now());
    };
    double     distance = 7;
    const auto deliver  = [&] {
        if (!stamps.armed || stamps.delivered != 0)
            return;
        Stamps::once(stamps.delivered, now());
        if (const auto posted = stage.controls.post(nativerender::SetCamera{{.distance = distance}}))
            stamps.revision = *posted;
    };
    handlers.pressed = deliver;
    auto* native     = onlyWindow();
    if (!native)
        return "GTK does not give the window of the stage";
    const auto controller = g.legacyNew();
    g.controllerPhase(controller, 1 /*GTK_PHASE_CAPTURE*/);
    gtk::webkitgtk::api().connect(controller,
                                  "event",
                                  reinterpret_cast<gtk::webkitgtk::Api::Callback>(+[](void*, void* event, void* data) -> int {
                                      if (gtk::detail::gtk().eventType(event) == 2 /*GDK_BUTTON_PRESS*/)
                                          static_cast<Handlers*>(data)->received();
                                      return 0;
                                  }),
                                  &handlers,
                                  nullptr,
                                  0);
    g.addController(native, controller);
    void* click = nullptr;
    if (path == Path::toolkit) {
        click = g.legacyNew();
        gtk::webkitgtk::api().connect(click,
                                      "event",
                                      reinterpret_cast<gtk::webkitgtk::Api::Callback>(+[](void*, void* event, void* data) -> int {
                                          if (gtk::detail::gtk().eventType(event) == 2)
                                              static_cast<Handlers*>(data)->pressed();
                                          return 0;
                                      }),
                                      &handlers,
                                      nullptr,
                                      0);
        g.addController(native, click);  // the bubble phase: after the widget under the pointer, as an application would
    }

    auto             queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter router{queue};
    if (path == Path::regions) {
        const double width = sceneWidth, height = sceneHeight;
        router.surface(1,
                       {
                           .bounds = {.x = 0, .y = 0, .width = width, .height = height}
        });
        router.view(1);
        gfx::RegionSet set{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
        set.epoch   = router.epoch();
        set.regions = {
            {.x = 0, .y = 0, .width = width, .height = height, .kind = gfx::RegionKind::scene}
        };
        if (router.publish(set) != gfx::RegionsVerdict::accepted)
            return "the regions were refused";
        window.routeInputs({.router = &router, .synchronize = {}});
    }
    static_cast<void>(
        script("window.asked=0;window.relay=" + std::string(path == Path::page ? "true" : "false")
               + ";addEventListener('pointerdown',()=>{if(window.relay)webFront.cppFunction('scene.camera')(0,0.35,window.distance)},true);'ok'"));

    std::minstd_rand random{1003};
    std::string      why;
    for (const auto load : {Load::idle, Load::animated, Load::blocked}) {
        if (load == Load::animated)
            static_cast<void>(script("window.box=document.createElement('div');box.style.cssText='position:fixed;left:10px;bottom:10px;width:40px;height:40px;"
                                     "background:#c33;pointer-events:none';document.body.append(box);(function move(t){if(window.still)return;"
                                     "box.style.transform='translateX('+(t%1000)/5+'px)';requestAnimationFrame(move)})(0);'ok'"));
        if (load == Load::blocked)
            static_cast<void>(script("window.still=true;'ok'"));
        Cell          cell;
        const int     wanted = load == Load::blocked ? blockedSamples : samples;
        constexpr int warmup = 10;  // the first presses of a cell, discarded
        for (int sample = -warmup; sample < wanted; ++sample) {
            pointer.moveTo(atX + (sample & 1), atY);
            stamps.clear();
            distance = distance == 7 ? 6.5 : 7;
            if (path == Path::page)
                static_cast<void>(script("window.distance=" + std::to_string(distance) + ";'ok'"));
            // Not in step with the frames of the engine.
            pointer.pump(std::chrono::milliseconds(20 + random() % 17));
            if (load == Load::blocked) {
                static_cast<void>(script("setTimeout(()=>{const end=Date.now()+1000;while(Date.now()<end);},0);'ok'"));
                pointer.pump(200ms);
            }
            const auto before = stage.controls.snapshot().second;
            stamps.armed      = true;
            // The compositor is asked from another thread: the loop of the window goes on turning, as it would for a user.
            auto       made     = std::async(std::launch::async, [&pointer] {
                return pointer.stamped(true);
            });
            const auto answered = [&] {
                if (path == Path::regions)
                    for (const auto& routed : queue->drain())  // the moves of the pointer come here too
                        if (const auto* contact = std::get_if<gfx::ScenePointer>(&routed); contact && contact->event.phase == gfx::PointerPhase::began)
                            deliver();
                if (path == Path::page && stamps.delivered == 0)
                    if (const auto revision = stage.controls.snapshot().second; revision != before) {
                        Stamps::once(stamps.delivered, now());  // seen by looking: at most a tenth of a millisecond late
                        stamps.revision = revision;
                    }
                return stamps.completed != 0 && made.wait_for(0s) == std::future_status::ready;
            };
            const bool inTime = turn(window, answered, answerLimit);
            // Before the button goes up, the page is asked something: a press it was holding arrives with that, a lost one does not.
            if (!inTime)
                static_cast<void>(script("'awake'"));
            const bool   late      = !inTime && turn(window, answered, lateLimit - answerLimit);
            const auto   start     = made.get() * 1000;
            const auto   completed = stamps.completed.load();
            std::int64_t painted   = 0;
            if (inTime)
                turn(
                    window,
                    [&] {
                        const auto& frames = window.frameTimings();
                        const auto  found  = std::ranges::find_if(frames, [&](const gtk::FrameTiming& frame) {
                            return frame.painted * 1000 >= completed;
                        });
                        if (found != frames.end())
                            painted = found->painted * 1000;
                        return painted != 0;
                    },
                    500ms);
            stamps.armed = false;
            static_cast<void>(pointer.stamped(false));
            pointer.pump(10ms);
            static_cast<void>(queue->drain());
            window.recordFrameTimings(true);
            if (sample < 0)
                continue;
            if (!inTime) {
                ++(late ? cell.late : cell.lost);
                continue;
            }
            const auto since = [&](std::int64_t stamp) {
                return static_cast<double>(stamp - start) / 1e6;
            };
            cell.receive.push_back(since(stamps.received));
            cell.deliver.push_back(since(stamps.delivered));
            cell.submit.push_back(since(stamps.submitted));
            cell.complete.push_back(since(completed));
            if (painted != 0)
                cell.paint.push_back(since(painted));
        }
        cell.visibility = script("document.visibilityState");
        cells.push_back(std::move(cell));
    }
    window.routeInputs({});
    g.removeController(native, controller);
    if (click)
        g.removeController(native, click);
    return why;
}

inline int run(int samples) {
    if (!std::getenv("WEBFRONT_TEST_GNOME_SHELL")) {
        std::cerr << "run it under test/tools/WithGnomeShell.sh: the events are made by a compositor of its own\n";
        return 77;
    }
    std::cout << "input latency, ms from the event made by the compositor (p50 / p95 / p99); " << samples << " samples, a fifth of that with the page blocked\n"
              << "the last stage is the first frame GTK began to paint once the GPU had finished the image: nothing observes a display\n";
    std::vector<std::string> rows;
    for (const auto path : {Path::toolkit, Path::page, Path::regions}) {
        Stamps                          stamps;
        std::vector<Cell>               cells;
        nativerender::gtkstage::Options options;
        options.mode    = path == Path::toolkit ? nativerender::Mode::panel : nativerender::Mode::staticHud;
        options.load    = 2;
        options.observe = [&stamps](const nativerender::FrameEvent& frame) {
            const auto revision = stamps.revision.load();
            if (revision == 0 || frame.settingsRevision < revision)
                return;
            Stamps::once(stamps.submitted, frame.submitted);
            Stamps::once(stamps.completed, frame.completed);
        };
        const int status = nativerender::runGtkWindow(options, [&](nativerender::gtkstage::Stage& stage) {
            stage.window.recordFrameTimings(true);
            return measurePath(path, samples, std::max(samples / 5, 5), stamps, stage, cells);
        });
        if (status != 0)
            return status;
        for (std::size_t load = 0; load < cells.size(); ++load) {
            auto&      cell   = cells[load];
            const auto column = [](std::vector<double>& values) {
                return text(gfx::measure::percentiles(std::move(values)));
            };
            std::ostringstream row;
            row << "| " << toString(path) << " | " << toString(static_cast<Load>(load));
            for (auto* values : {&cell.receive, &cell.deliver, &cell.submit, &cell.complete, &cell.paint})
                row << " | " << column(*values);
            row << " | " << cell.late << " | " << cell.lost << " | " << cell.visibility << " |";
            rows.push_back(row.str());
        }
    }
    std::cout
        << "| path | page | received by the window | delivered to the engine | frame submitted | frame finished by the GPU | painted by GTK | late | lost "
           "| page says |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (const auto& row : rows)
        std::cout << row << '\n';
    measureRouter();
    return 0;
}

}  // namespace inputlatency
