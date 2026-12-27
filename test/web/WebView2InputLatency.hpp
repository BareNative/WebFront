// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-27
//
// WebFront — test/web
// Role: The input latency of the three routing paths on Windows, from an injected click to the frame the desktop shows with its answer (#1265).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measure run by hand, never by CTest, on an unlocked session nobody touches meanwhile: it moves the pointer; docs/INPUT_ROUTING_MEASURE.md

#pragma once

#include "../../examples/native-rendering/DesktopCapture.hpp"
#include "../../examples/native-rendering/Presenter.hpp"
#include "../../examples/native-rendering/ServerOnlyFrontend.hpp"
#include "../../examples/native-rendering/VulkanEngine.hpp"
#include "../../examples/native-rendering/WinWindow.hpp"
#include "InputLatency.hpp"
#include <webfront/components/graphics/Desktop.hpp>
#include <webfront/components/graphics/Measure.hpp>
#include <webfront/frontend/WebView2Surface.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace inputlatency {

namespace win32 = webfront::frontend::win32surface;
using namespace std::chrono_literals;

/// The stamps of the press in flight, in the clock of `now()`, written by the threads that see it pass. 0: not yet.
struct Stamps {
    std::atomic<std::int64_t>  system{0}, received{0}, delivered{0}, submitted{0}, completed{0};
    std::atomic<std::uint64_t> revision{0};  ///< Of the settings the press asked for: the first frame made with them answers it.
    std::atomic<std::uint64_t> sequence{0};  ///< Of that frame.
    std::atomic<bool>          armed{false};

    static void once(std::atomic<std::int64_t>& stamp, std::int64_t value) {
        std::int64_t none = 0;
        stamp.compare_exchange_strong(none, value);
    }
    void clear() {
        for (auto* stamp : {&system, &received, &delivered, &submitted, &completed})
            *stamp = 0;
        revision = 0;
        sequence = 0;
    }
};

/// What the hooks and the window procedure of the toolkit path write to: they are C callbacks, one measure at a time.
struct Watched {
    Stamps*               stamps{nullptr};
    std::function<void()> pressed;  ///< What the toolkit path does with a press on the scene window.
    WNDPROC               sceneProcedure{nullptr};
};

inline Watched& watched() {
    static Watched value;
    return value;
}

inline bool isPress(WPARAM message) {
    return message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK;
}

/// The reception of the event by the system, as a low-level mouse hook sees it, on a thread of its own: the hook holds every input until it
/// returns. Only injected events are stamped, which is what these are.
class SystemStamp {
public:
    SystemStamp() {
        std::promise<DWORD> started;
        auto                id = started.get_future();
        thread                 = std::jthread([&started] {
            MSG message;
            PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // the queue exists before anyone posts to it
            const auto hook = SetWindowsHookExW(WH_MOUSE_LL, &SystemStamp::seen, GetModuleHandleW(nullptr), 0);
            started.set_value(hook ? GetCurrentThreadId() : 0);
            while (hook && GetMessageW(&message, nullptr, 0, 0) > 0)
                DispatchMessageW(&message);
            if (hook)
                UnhookWindowsHookEx(hook);
        });
        identifier             = id.get();
        if (identifier == 0)
            throw std::runtime_error("the low-level mouse hook was refused");
    }
    ~SystemStamp() {
        PostThreadMessageW(identifier, WM_QUIT, 0, 0);
    }
    SystemStamp(const SystemStamp&)            = delete;
    SystemStamp& operator=(const SystemStamp&) = delete;

private:
    static LRESULT CALLBACK seen(int code, WPARAM wParam, LPARAM lParam) {
        const auto* event = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (code == HC_ACTION && wParam == WM_LBUTTONDOWN && (event->flags & LLMHF_INJECTED) && watched().stamps && watched().stamps->armed)
            Stamps::once(watched().stamps->system, now());
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    DWORD        identifier{0};
    std::jthread thread;  ///< Last: it is joined while the rest still stands.
};

/// The reception of the message by the window: taken out of the queue of the interface thread, before it is dispatched.
inline LRESULT CALLBACK windowStamp(int code, WPARAM wParam, LPARAM lParam) {
    const auto* message = reinterpret_cast<const MSG*>(lParam);
    if (code == HC_ACTION && wParam == PM_REMOVE && isPress(message->message) && watched().stamps && watched().stamps->armed)
        Stamps::once(watched().stamps->received, now());
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

/// The toolkit path: the scene window of the adapter, subclassed as an application without routing would.
inline LRESULT CALLBACK toolkitProcedure(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
    if (isPress(message) && watched().pressed)
        watched().pressed();
    return CallWindowProcW(watched().sceneProcedure, handle, message, wParam, lParam);
}

struct Cell {
    std::vector<double> system, window, deliver, submit, complete, shown;
    int                 late{0}, lost{0};
    std::string         visibility;
};

constexpr auto answerLimit = 3s;
constexpr auto lateLimit   = 20s;

/// Turns the loop of the window until `done`: it wakes at once for a message, and looks again every millisecond otherwise.
template <typename Done>
bool turn(win32::Window& window, Done done, std::chrono::milliseconds within) {
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!done()) {
        if (std::chrono::steady_clock::now() > limit)
            return false;
        if (!window.pump())
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
    }
    return true;
}

inline void sleepTurning(win32::Window& window, std::chrono::milliseconds time) {
    turn(
        window,
        [] {
            return false;
        },
        time);
}

inline bool mouseButton(DWORD flags) {
    INPUT input{};
    input.type       = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

/// Everything of one path: the window, the session, the engine, the capture of the desktop and the application that serves the page.
/// Empty when the cells were measured, else why not.
inline std::string measurePath(Path path, int samples, int blockedSamples, std::vector<Cell>& cells, std::string& uncaptured) {
    using App           = webfront::WebFrontWithFrontend<nativerender::ServerOnlyFrontend>;
    const bool     over = path != Path::toolkit;
    win32::Options options;
    options.title  = L"WebFront input latency";
    options.layout = over ? win32::Layout::overlay : win32::Layout::panel;
    auto window    = win32::Window::create(options);
    window->show();
    window->pumpFor(500ms);
    if (over)
        if (const auto proof = window->qualifyOverlay(); !proof)
            return "the overlay did not qualify: " + proof.error();

    Stamps                 stamps;
    nativerender::Controls controls{nativerender::Settings{.load = 2}};
    double                 distance = 7;
    const auto             deliver  = [&] {
        if (!stamps.armed || stamps.delivered != 0)
            return;
        Stamps::once(stamps.delivered, now());
        if (const auto posted = controls.post(nativerender::SetCamera{{.distance = distance}}))
            stamps.revision = *posted;
    };
    std::atomic<int> expected{0}, press{0};
    App              app{webfront::WebFrontConfig{.port = "0"}};
    app.cppFunction("latency.input", [&](int heard) {
        if (heard == expected)  // the answer to a press already given up is nobody's
            deliver();
    });
    app.onUIStarted([](App::UI ui) {
        ui.addScript(
            "document.body.style.cssText='margin:0;background:transparent';document.documentElement.style.background='transparent';"
            "document.body.innerHTML=\"<div id='moving' style='position:absolute;left:10px;bottom:10px;width:40px;height:40px;background:#c33'></div>\";"
            "addEventListener('pointerdown',()=>{if(window.relay)webFront.cppFunction('latency.input')(window.presses=(window.presses||0)+1)},true);"
            "webFront.ready.then(()=>{window.ready=true});");
    });
    app.start();

    gfx::AttachOptions attach;
    attach.capabilities = {
        .preferred = over ? gfx::Configuration{gfx::Composition::overlay,
                                               gfx::Presentation::nativeTarget,
                                               path == Path::page ? gfx::InputRouting::page : gfx::InputRouting::regions}
                          : gfx::Configuration{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
        .fallbacks = {}
    };
    attach.url     = "http://127.0.0.1:" + nativerender::ServerOnlyFrontend::port() + "/";
    attach.proofs  = app.viewProofs();
    auto attaching = gfx::attachDesktop(window->interfaceLoop().executor(), window, std::move(attach));
    if (!turn(
            *window,
            [&] {
                return attaching.wait_for(0s) == std::future_status::ready;
            },
            20s))
        return "the attachment never completed";
    auto attached = attaching.get();
    if (!attached)
        return "no surface: " + attached.error().message;
    auto session = std::move(*attached);

    nativerender::VulkanEngine::Options drawing;
    drawing.marker = true;  // the capture of the desktop reads which frame it shows
    nativerender::VulkanEngine engine{std::move(drawing)};
    if (const auto why = engine.probe(); !why.empty())
        return why;
    std::mutex                            shownMutex;
    std::map<std::uint64_t, std::int64_t> shown;
    nativerender::Presenter::Options      presenting;
    presenting.width         = 0;
    presenting.height        = 0;
    presenting.frameInterval = std::chrono::microseconds{16667};
    presenting.observe       = [&stamps](const nativerender::FrameEvent& frame) {
        const auto revision = stamps.revision.load();
        if (revision == 0 || frame.settingsRevision < revision || stamps.completed != 0)
            return;
        stamps.sequence = frame.sequence;
        Stamps::once(stamps.submitted, frame.submitted);
        Stamps::once(stamps.completed, frame.completed);
    };
    nativerender::Presenter presenter{session.surface(), engine, controls, presenting};
    presenter.start();

    const auto script = [&](const std::string& text) {
        return window->evaluate(text).value_or("");
    };
    if (!turn(
            *window,
            [&] {
                return script("String(window.ready===true)") == "true";
            },
            20s))
        return "the page never became ready";
    if (path == Path::page)
        static_cast<void>(script("window.relay=true"));

    const HWND top   = window->nativeWindow();
    const HWND scene = window->sceneWindow();
    // Above the others while it is measured: a press goes to whatever lies under the pointer.
    SetWindowPos(top, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(top);
    nativerender::winstage::bringSceneOnScreen(top, scene);
    sleepTurning(*window, 500ms);
    if (const auto why = nativerender::winstage::whyUnseen(top, scene); !why.empty())
        return "the scene cannot be seen: " + why;

    const win32::DpiScope dpiScope;
    RECT                  area{};
    GetClientRect(scene, &area);
    POINT centre{(area.right - area.left) / 2, (area.bottom - area.top) / 2};
    ClientToScreen(scene, &centre);
    POINT before{};
    GetCursorPos(&before);

    watched().stamps  = &stamps;
    watched().pressed = {};
    if (path == Path::toolkit) {
        watched().pressed        = deliver;
        watched().sceneProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(scene, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&toolkitProcedure)));
    }
    auto             queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter router{queue};
    if (path == Path::regions) {
        const auto&  geometry = *session.surface().snapshot().geometry;
        const double width = geometry.bounds.width, height = geometry.bounds.height;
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
        window->routeInputs({.router = &router, .synchronize = {}});
    }

    SystemStamp system;
    const auto  hook = SetWindowsHookExW(WH_GETMESSAGE, &windowStamp, nullptr, GetCurrentThreadId());
    if (!hook)
        return "the message hook was refused";
    nativerender::DesktopCapture capture{scene, [&](std::uint64_t sequence, std::int64_t at) {
                                             const std::scoped_lock lock{shownMutex};
                                             shown.try_emplace(sequence, at);
                                         }};

    std::string      why;
    std::minstd_rand random{1003};
    for (const auto load : {Load::idle, Load::animated, Load::blocked}) {
        if (load == Load::animated)
            static_cast<void>(
                script("(function move(t){if(window.still)return;document.getElementById('moving').style.transform='translateX('+(t%1000)/5+'px)';"
                       "requestAnimationFrame(move)})(0);'ok'"));
        if (load == Load::blocked)
            static_cast<void>(script("window.still=true;'ok'"));
        Cell          cell;
        const int     wanted = load == Load::blocked ? blockedSamples : samples;
        constexpr int warmup = 10;  // the first presses of a cell, discarded
        for (int sample = -warmup; sample < wanted && why.empty(); ++sample) {
            // Never twice at the same place in a row: that would be a double click.
            SetCursorPos(centre.x + (sample & 1) * 40, centre.y);
            stamps.clear();
            distance = distance == 7 ? 6.5 : 7;
            // Not in step with the frames of the engine.
            sleepTurning(*window, std::chrono::milliseconds(20 + random() % 17));
            if (load == Load::blocked) {
                static_cast<void>(script("setTimeout(()=>{const end=Date.now()+1000;while(Date.now()<end);},0);'ok'"));
                sleepTurning(*window, 200ms);
            }
            POINT at{};
            GetCursorPos(&at);
            const HWND under = WindowFromPoint(at);
            if (!under || GetAncestor(under, GA_ROOT) != top) {
                why = "another window came over the scene, or the pointer was moved: nothing more is measured";
                break;
            }
            if (path == Path::page)
                expected = ++press;
            stamps.armed        = true;
            const auto injected = now();
            if (!mouseButton(MOUSEEVENTF_LEFTDOWN)) {
                why = "Windows refused the injected press";
                break;
            }
            const auto answered = [&] {
                for (const auto& routed : queue->drain())  // the moves of the pointer come here too
                    if (const auto* contact = std::get_if<gfx::ScenePointer>(&routed); contact && contact->event.phase == gfx::PointerPhase::began)
                        deliver();
                return stamps.completed != 0;
            };
            const bool inTime = turn(*window, answered, answerLimit);
            if (!inTime)
                static_cast<void>(script("'awake'"));
            const bool   late    = !inTime && turn(*window, answered, lateLimit - answerLimit);
            std::int64_t display = 0;
            if (inTime)
                turn(
                    *window,
                    [&] {
                        const std::scoped_lock lock{shownMutex};
                        // The frame of the answer, or the first shown after it when the capture missed its update.
                        const auto found = shown.lower_bound(stamps.sequence);
                        if (found != shown.end())
                            display = found->second;
                        return display != 0;
                    },
                    500ms);
            stamps.armed = false;
            mouseButton(MOUSEEVENTF_LEFTUP);
            sleepTurning(*window, 10ms);
            static_cast<void>(queue->drain());
            // A press the page never heard of would leave its count behind: take it again.
            if (!inTime && path == Path::page) {
                const auto counted = script("String(window.presses||0)");
                press              = counted.empty() ? press.load() : std::stoi(counted);
            }
            if (sample < 0)
                continue;
            if (!inTime) {
                ++(late ? cell.late : cell.lost);
                continue;
            }
            const auto since = [injected](std::int64_t stamp) {
                return static_cast<double>(stamp - injected) / 1e6;
            };
            if (stamps.system != 0)
                cell.system.push_back(since(stamps.system));
            if (stamps.received != 0)
                cell.window.push_back(since(stamps.received));
            cell.deliver.push_back(since(stamps.delivered));
            cell.submit.push_back(since(stamps.submitted));
            cell.complete.push_back(since(stamps.completed));
            if (display != 0)
                cell.shown.push_back(since(display));
        }
        cell.visibility = script("document.visibilityState");
        cells.push_back(std::move(cell));
        if (!why.empty())
            break;
    }

    SetCursorPos(before.x, before.y);
    capture.stop();
    uncaptured = capture.report().unavailable;
    UnhookWindowsHookEx(hook);
    window->routeInputs({});
    if (path == Path::toolkit)
        SetWindowLongPtrW(scene, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(watched().sceneProcedure));
    watched() = {};
    static_cast<void>(presenter.stop());
    engine.retire();
    window->close();
    window->pump();
    app.shutdown();
    static_cast<void>(session.awaitIdle(5s));
    return why;
}

/// The exit status: 0 when every cell was measured, 1 when something stopped the measure.
inline int run(int samples) {
    std::cout << "input latency, ms from the injected press (p50 / p95 / p99); " << samples << " samples, a fifth of that with the page blocked\n"
              << "the press is injected by SendInput, not made by a device; shown: the first update of the desktop with the answering frame\n";
    std::vector<std::string> rows;
    std::string              unobserved;  ///< Why the desktop was not captured, when it was not.
    for (const auto path : {Path::toolkit, Path::page, Path::regions}) {
        std::vector<Cell> cells;
        std::string       uncaptured;
        const auto        why = measurePath(path, samples, std::max(samples / 5, 5), cells, uncaptured);
        if (!why.empty()) {
            std::cerr << toString(path) << ": " << why << '\n';
            return 1;
        }
        if (!uncaptured.empty())
            unobserved = uncaptured;
        for (std::size_t load = 0; load < cells.size(); ++load) {
            auto&      cell   = cells[load];
            const auto column = [](std::vector<double>& values) {
                return text(gfx::measure::percentiles(std::move(values)));
            };
            const auto         dated = cell.shown.size();
            std::ostringstream row;
            row << "| " << toString(path) << " | " << toString(static_cast<Load>(load));
            for (auto* values : {&cell.system, &cell.window, &cell.deliver, &cell.submit, &cell.complete, &cell.shown})
                row << " | " << column(*values);
            row << " | " << dated << " | " << cell.late << " | " << cell.lost << " | " << cell.visibility << " |";
            rows.push_back(row.str());
        }
    }
    std::cout << "| path | page | received by the system | received by the window | delivered to the engine | frame submitted | frame finished by the GPU | "
                 "shown on the desktop | dated | late | lost | page says |\n| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (const auto& row : rows)
        std::cout << row << '\n';
    if (!unobserved.empty())
        std::cout << "the desktop could not be captured (" << unobserved << "): the display times are not measured\n";
    measureRouter();
    return 0;
}

}  // namespace inputlatency
