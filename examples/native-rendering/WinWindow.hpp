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

    #include "DesktopCapture.hpp"
    #include "Presenter.hpp"
    #include "RunReport.hpp"
    #include "RunTrace.hpp"
    #include "SceneControls.hpp"
    #include "SceneUI.hpp"
    #include "ServerOnlyFrontend.hpp"
    #include "VulkanEngine.hpp"
    #include <webfront/components/graphics/Desktop.hpp>
    #include <webfront/frontend/WebView2Surface.hpp>
    #include <webfront/WebFront.hpp>

    #include <algorithm>
    #include <chrono>
    #include <cmath>
    #include <condition_variable>
    #include <cstdint>
    #include <cstdio>
    #include <cstdlib>
    #include <functional>
    #include <iostream>
    #include <map>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>
    #include <utility>
    #include <vector>

namespace nativerender {

/// What a measured run of the window does.
struct WinMeasure {
    bool        report{false};        ///< Record the frames, the display's times and the camera changes, and summarize them.
    std::string output{};             ///< A directory for <mode>.json and <mode>.csv; empty: the summary is only printed.
    bool        blockJs{false};       ///< The page's script blocks for one second in the middle of the run.
    bool        minimize{false};      ///< The window is minimized for one second in the middle of the run.
    bool        changeScreen{false};  ///< The window spends one second of the middle of the run on another monitor.
    /// `engineOnly`: a window with no page; `panel`: the page beside the scene; `staticHud`, `animatedHud`: over it, once
    /// `qualifyOverlay()` measured that this machine can.
    Mode mode{Mode::panel};
    int  sceneWidth{0};  ///< Of the scene in every mode, in logical units; 0: what the default window leaves it beside the panel.
    int  sceneHeight{0};
};

namespace winstage {

inline std::int64_t steadyNanoseconds() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline double cpuSeconds() {
    FILETIME created{}, ended{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user);
    const auto seconds = [](const FILETIME& time) {
        return static_cast<double>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7;
    };
    return seconds(kernel) + seconds(user);
}

/// What the engine's threads record.
struct Recorder {
    std::mutex                      mutex;
    RunSamples                      samples;  ///< Under `mutex`.
    std::map<std::uint64_t, double> gpuMs;    ///< Under `mutex`: frame sequence, how long the GPU ran its command buffer.
};

/// What the middle of the measured window did to the run.
struct Disturbance {
    std::string           what{};                 ///< Empty: nothing.
    std::int64_t          from{0}, to{0};         ///< On the presenter's steady clock.
    unsigned              samples{0}, hidden{0};  ///< Looks at the window, and those that found it unseen for no reason of the run.
    std::optional<double> refreshHz{};            ///< Of the other monitor, as the published geometry gave it there.
};

/// Why the scene window cannot be seen at `place`, in its own pixels: empty when it is, else the desktop takes no input (locked,
/// secure desktop), the window is minimized, or what lies over it, by its window class.
inline std::string whyUnseenAt(HWND top, HWND scene, POINT place) {
    const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop)
        return "the session is locked or on a secure desktop";
    CloseDesktop(desktop);
    if (!IsWindowVisible(top))
        return "the window is hidden";
    if (IsIconic(top))
        return "the window is minimized";
    ClientToScreen(scene, &place);
    const auto at = WindowFromPoint(place);
    if (at && GetAncestor(at, GA_ROOT) == top)
        return {};
    char name[128]{};
    if (at)
        GetClassNameA(GetAncestor(at, GA_ROOT), name, sizeof(name));
    return at ? "a window of class " + std::string(name) + " lies over it" : std::string("it is off the screen there");
}

/// The same at the centre of the scene.
inline std::string whyUnseen(HWND top, HWND scene) {
    RECT area{};
    GetClientRect(scene, &area);
    return whyUnseenAt(top, scene, {(area.right - area.left) / 2, (area.bottom - area.top) / 2});
}

/// The window with no page, for `engine-only`: a session on it mounts a view that is nothing.
class SceneAlone final : public webfront::graphics::SurfaceContainer {
public:
    explicit SceneAlone(std::shared_ptr<webfront::graphics::SurfaceContainer> lent) : window(std::move(lent)) { }
    [[nodiscard]] webfront::graphics::Offer offer() override {
        return window->offer();
    }
    [[nodiscard]] std::unique_ptr<webfront::graphics::MountedView> mountView(const webfront::graphics::ViewRequest&) override {
        class NoView final : public webfront::graphics::MountedView { };
        return std::make_unique<NoView>();
    }
    [[nodiscard]] std::unique_ptr<webfront::graphics::Subscription> watch(std::weak_ptr<webfront::graphics::ContainerEvents> events) override {
        return window->watch(std::move(events));
    }

private:
    std::shared_ptr<webfront::graphics::SurfaceContainer> window;
};

/// Moves the window so that its scene starts on its monitor, where the marker of the frames is read. Windows may open a window
/// wider than the monitor (one turned upright) with its left edge outside: the far side is then what lies off the screen.
inline void bringSceneOnScreen(HWND top, HWND scene) {
    const webfront::frontend::win32surface::DpiScope dpi;
    MONITORINFO                                      monitor{.cbSize = sizeof(MONITORINFO)};
    RECT                                             frame{}, area{};
    POINT                                            origin{0, 0};
    if (!GetMonitorInfoW(MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST), &monitor) || !GetWindowRect(top, &frame) || !GetClientRect(scene, &area)
        || !ClientToScreen(scene, &origin))
        return;
    const auto& work = monitor.rcWork;
    // The far edge first, then the near one, which wins when both do not fit.
    const auto x = std::max(std::min(origin.x, work.right - area.right), work.left);
    const auto y = std::max(std::min(origin.y, work.bottom - area.bottom), work.top);
    if (x != origin.x || y != origin.y)
        SetWindowPos(top, nullptr, frame.left + x - origin.x, frame.top + y - origin.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/// The work area of a monitor the window is not on; empty when there is none.
inline std::optional<RECT> anotherMonitor(HWND top) {
    struct Search {
        HMONITOR            here;
        std::optional<RECT> found{};
    } search{MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST)};
    const webfront::frontend::win32surface::DpiScope dpi;
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto&       state = *reinterpret_cast<Search*>(data);
            MONITORINFO info{.cbSize = sizeof(MONITORINFO)};
            if (monitor == state.here || !GetMonitorInfoW(monitor, &info))
                return TRUE;
            state.found = info.rcWork;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

/// Moves the window to the top left of `area`, a work area, then its scene onto the monitor.
inline void moveToArea(HWND top, HWND scene, const RECT& area) {
    {
        const webfront::frontend::win32surface::DpiScope dpi;
        SetWindowPos(top, nullptr, area.left, area.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    bringSceneOnScreen(top, scene);
}

/// Why the scene is not `width` x `height` logical units, whole on its monitor; empty when it is. Runs are compared at the size asked for.
inline std::string whyNotOfSize(HWND scene, int width, int height) {
    const webfront::frontend::win32surface::DpiScope dpi;
    MONITORINFO                                      monitor{.cbSize = sizeof(MONITORINFO)};
    RECT                                             area{};
    POINT                                            origin{0, 0};
    if (!GetMonitorInfoW(MonitorFromWindow(scene, MONITOR_DEFAULTTONEAREST), &monitor) || !GetClientRect(scene, &area) || !ClientToScreen(scene, &origin))
        return "the size of the scene could not be read";
    const auto  scale  = static_cast<double>(GetDpiForWindow(scene)) / USER_DEFAULT_SCREEN_DPI;
    const auto& screen = monitor.rcMonitor;
    if (std::abs(area.right - width * scale) <= 1 && std::abs(area.bottom - height * scale) <= 1 && origin.x >= screen.left && origin.y >= screen.top
        && origin.x + area.right <= screen.right && origin.y + area.bottom <= screen.bottom)
        return {};
    return "a scene of " + std::to_string(width) + "x" + std::to_string(height) + " does not fit the monitor with its window: " + std::to_string(area.right)
           + "x" + std::to_string(area.bottom) + " pixels on " + std::to_string(screen.right - screen.left) + "x" + std::to_string(screen.bottom - screen.top);
}

/// Drives the measured window: a camera change every 100 ms, posted to the controls (not an event of the system), and the
/// disturbance in its middle. Returns why it could not, empty when it did.
inline std::string measuredWindow(webfront::frontend::win32surface::Window& window,
                                  Controls&                                 controls,
                                  Recorder&                                 recorder,
                                  const WinMeasure&                         measure,
                                  std::chrono::steady_clock::duration       length,
                                  Disturbance&                              disturbance) {
    using namespace std::chrono_literals;
    const auto began   = std::chrono::steady_clock::now();
    const auto finish  = began + length;
    const auto middle  = began + length / 2 - 500ms;
    bool       started = false, restored = false;
    const bool returns = measure.minimize || measure.changeScreen;
    RECT       home{};
    HMONITOR   homeMonitor = nullptr;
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
                disturbance.what = "the window was minimized";
                disturbance.from = steadyNanoseconds();
                ShowWindow(window.nativeWindow(), SW_MINIMIZE);
            } else if (measure.changeScreen) {
                const auto away = anotherMonitor(window.nativeWindow());
                if (!away)
                    return "the other monitor went away during the run";
                const webfront::frontend::win32surface::DpiScope dpi;
                GetWindowRect(window.nativeWindow(), &home);
                homeMonitor      = MonitorFromWindow(window.nativeWindow(), MONITOR_DEFAULTTONEAREST);
                disturbance.what = "the window was on another monitor";
                disturbance.from = steadyNanoseconds();
                moveToArea(window.nativeWindow(), window.sceneWindow(), *away);
            }
        }
        window.pumpFor(100ms);
        // A window another one covers, or a locked screen, is not presented: the run says it, the reader discards it. The second a
        // minimized window needs to come back is not counted.
        if (!(started && measure.minimize && std::chrono::steady_clock::now() < middle + 2s)) {
            ++disturbance.samples;
            disturbance.hidden += whyUnseen(window.nativeWindow(), window.sceneWindow()).empty() ? 0U : 1U;
        }
        if (started && returns && !restored && std::chrono::steady_clock::now() >= middle + 1s) {
            restored       = true;
            disturbance.to = steadyNanoseconds();
            if (measure.minimize)
                ShowWindow(window.nativeWindow(), SW_RESTORE);
            else {
                if (MonitorFromWindow(window.nativeWindow(), MONITOR_DEFAULTTONEAREST) == homeMonitor)
                    return "the window did not stay on the other monitor";
                if (const auto& there = window.publishedGeometry())
                    disturbance.refreshHz = there->refreshHz;
                const webfront::frontend::win32surface::DpiScope dpi;
                SetWindowPos(window.nativeWindow(), nullptr, home.left, home.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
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

}  // namespace winstage

/// Runs the scene in a Win32 window with a Vulkan swapchain, laid out as `measure.mode` says (beside the WebView2 panel by default), for `seconds` or until the
/// window is closed (0: until closed). 0 when frames were presented and the window was given back; 77 when this machine lacks the WebView2 runtime or a Vulkan
/// device (a skipped run, not a failure of the example).
///
/// `drive`, when given, replaces the wait: it runs once the page can be loaded, on the interface thread, with the window and the
/// controls, and returns the reason it failed, empty when it succeeded (a test of the page's commands drives the real page this way).
/// `measure.report` measures `seconds` of the window after one second of warm-up (docs/NATIVE_RENDERING_WINDOWS.md); 77 when no
/// window can be seen in this session.
inline int runWinWindow(double                                                                           seconds,
                        std::uint32_t                                                                    load,
                        double                                                                           rate,
                        std::function<std::string(webfront::frontend::win32surface::Window&, Controls&)> drive   = {},
                        VulkanEngine::Shading                                                            shading = VulkanEngine::Shading::gpu,
                        const WinMeasure&                                                                measure = {}) {
    using namespace std::chrono_literals;
    namespace gfx   = webfront::graphics;
    namespace win32 = webfront::frontend::win32surface;
    using App       = webfront::WebFrontWithFrontend<ServerOnlyFrontend>;

    if (measure.changeScreen && GetSystemMetrics(SM_CMONITORS) < 2) {
        std::cerr << "one monitor only: the window has no other screen to go to\n";
        return 77;
    }
    const auto            recorder = std::make_shared<winstage::Recorder>();
    VulkanEngine::Options drawing;
    drawing.shading = shading;
    drawing.marker  = measure.report;
    if (measure.report) {
        drawing.timed = [recorder](std::uint64_t sequence, double seconds) {
            const std::scoped_lock lock{recorder->mutex};
            recorder->gpuMs[sequence] = seconds * 1e3;
        };
    }
    VulkanEngine engine{std::move(drawing)};
    if (const auto why = engine.probe(); !why.empty()) {
        std::cerr << "no Vulkan: " << why << '\n';
        return 77;
    }
    // The options give the size of the scene, the same in every mode: the window is wider by the panel, when there is one.
    const auto     mode    = measure.mode;
    const bool     overlay = mode == Mode::staticHud || mode == Mode::animatedHud;
    const bool     hasPage = mode != Mode::engineOnly;
    win32::Options windowOptions;
    windowOptions.title  = L"WebFront native rendering (Vulkan)";
    windowOptions.layout = overlay ? win32::Layout::overlay : win32::Layout::panel;
    if (measure.sceneWidth > 0 && measure.sceneHeight > 0) {
        windowOptions.width  = measure.sceneWidth;
        windowOptions.height = measure.sceneHeight;
    }
    if (mode != Mode::panel)
        windowOptions.panelWidth = 0;
    auto       window      = win32::Window::create(windowOptions);
    const auto environment = window->environment();
    if (!environment.backend) {  // even with no page: the adapter lends no surface without it
        std::cerr << "no WebView2: " << environment.diagnostic << '\n';
        return 77;
    }
    std::cout << (hasPage ? "WebView2 " + environment.runtime : "no web view") << ", " << environment.dpi << " dpi (scale " << environment.scale << ")\n";
    window->show();
    // Nothing may cover what is measured, and the display must stay on: above the other windows, for the time of the run.
    struct Awake {
        bool held{false};
        ~Awake() {
            if (held)
                SetThreadExecutionState(ES_CONTINUOUS);
        }
    } awake;
    if (measure.report) {
        SetWindowPos(window->nativeWindow(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(window->nativeWindow());
        awake.held = SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) != 0;
    }

    if (overlay) {
        // Before any session: the proof shows its own scene and page in the window.
        if (const auto proof = window->qualifyOverlay(); !proof) {
            std::cerr << "the page cannot be drawn over the scene here: " << proof.error() << '\n';
            return 77;
        }
    }

    Controls controls{
        Settings{.load = load, .mode = mode}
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
                                           [](Mode asked) {
                               std::cout << "mode " << toString(asked) << '\n';
                                           },
                                           {mode}};  // the layout is chosen when the window is made
    TelemetryHub<App>             hub;
    App                           app{webfront::WebFrontConfig{.port = "0"}};
    install(app, commands, hub);
    app.onUIStarted([page = stagePage(mode, false)](App::UI ui) {
        ui.addScript(page);
    });
    app.start();  // the server only: the window is ours
    const auto port = ServerOnlyFrontend::port();
    if (port.empty()) {
        std::cerr << "the server did not report its port\n";
        return 1;
    }

    const std::shared_ptr<gfx::SurfaceContainer> sceneAlone = std::make_shared<winstage::SceneAlone>(window);
    gfx::AttachOptions                           attach;
    attach.capabilities = {
        .preferred = {overlay ? gfx::Composition::overlay : gfx::Composition::adjacentViewport,
                      gfx::Presentation::nativeTarget,
                      overlay ? gfx::InputRouting::page : gfx::InputRouting::toolkit},
        .fallbacks = {}
    };
    attach.url     = "http://127.0.0.1:" + port + "/";
    attach.proofs  = app.viewProofs();
    auto attaching = gfx::attachDesktop(window->interfaceLoop().executor(),
                                        hasPage ? std::shared_ptr<gfx::SurfaceContainer>{window} : sceneAlone,
                                        std::move(attach));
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
    if (measure.report)
        presenting.observe = [recorder](const FrameEvent& event) {
            const std::scoped_lock lock{recorder->mutex};
            recorder->samples.events.push_back(event);
        };
    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();

    const auto             limit = seconds > 0 ? std::chrono::steady_clock::now()
                                                     + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds))
                                               : std::chrono::steady_clock::time_point::max();
    std::string            drivenFailure;
    std::int64_t           measuredFrom = 0, measuredTo = 0;
    double                 cpuPercent = 0;
    DesktopCapture::Report captured;
    winstage::Disturbance  disturbance;
    std::int64_t           pageFrames = 0;  ///< Frames of the page's animation during the measured window.
    std::string            unseen;
    std::string            undated;         ///< Why the measured run has no display times, or only some of them.
    if (measure.report) {
        winstage::bringSceneOnScreen(window->nativeWindow(), window->sceneWindow());
        if (measure.sceneWidth > 0 && measure.sceneHeight > 0) {
            if (const auto why = winstage::whyNotOfSize(window->sceneWindow(), measure.sceneWidth, measure.sceneHeight); !why.empty()) {
                std::cerr << why << '\n';
                return 1;
            }
        }
        // Not a frame counts before the page that the run is about is there.
        const auto ready = std::chrono::steady_clock::now() + 20s;
        for (std::optional<std::string> there; hasPage && there != "true";) {
            if (std::chrono::steady_clock::now() > ready) {
                std::cerr << "the page of the scene did not load\n";
                return 1;
            }
            there = window->evaluate("String(document.querySelector('#native-scene') !== null)", 2s);
            window->pumpFor(20ms);
        }
        const auto hudTicks = [&]() -> std::int64_t {
            const auto ticks = mode == Mode::animatedHud ? window->evaluate("String(window.hudTicks)") : std::nullopt;
            return ticks ? std::strtoll(ticks->c_str(), nullptr, 10) : 0;
        };
        window->pumpFor(1s);  // the warm-up: the page is loaded and the first frames are shown
        // The scene window exists only once a session is attached: what covers it is asked now.
        unseen                = winstage::whyUnseen(window->nativeWindow(), window->sceneWindow());
        const auto     length = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
        const auto     cpu    = winstage::cpuSeconds();
        DesktopCapture capture{window->sceneWindow(), [recorder](std::uint64_t sequence, std::int64_t at) {
                                   const std::scoped_lock lock{recorder->mutex};
                                   recorder->samples.displayed.try_emplace(sequence, at);
                               }};
        pageFrames   = -hudTicks();
        measuredFrom = winstage::steadyNanoseconds();
        if (unseen.empty())
            drivenFailure = winstage::measuredWindow(*window, controls, *recorder, measure, length, disturbance);
        measuredTo  = winstage::steadyNanoseconds();
        cpuPercent  = 100.0 * (winstage::cpuSeconds() - cpu) * 1e9 / static_cast<double>(measuredTo - measuredFrom);
        pageFrames += hudTicks();
        window->pumpFor(200ms);  // the last frames reach the desktop after they were presented
        capture.stop();
        captured = capture.report();
    } else if (drive)
        drivenFailure = drive(*window, controls);
    else
        while (!window->closed() && std::chrono::steady_clock::now() < limit)
            window->pumpFor(20ms);
    const auto dpi         = window->environment().dpi;
    const auto refreshHz   = window->publishedGeometry() ? window->publishedGeometry()->refreshHz : std::nullopt;
    const auto scenePixels = window->publishedGeometry() ? window->publishedGeometry()->pixels() : gfx::PixelRect{};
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
    if (!unseen.empty()) {
        std::cerr << "the window cannot be seen (" << unseen << "): there is nothing to measure\n";
        return 77;
    }
    if (measure.report) {
        const std::scoped_lock lock{recorder->mutex};
        namespace m = webfront::graphics::measure;
        m::Trace   trace;
        const bool onCpu   = shading == VulkanEngine::Shading::cpu;
        const bool stamped = !recorder->samples.displayed.empty();
        trace.name       = "Windows " + std::string(toString(mode)) + " (Vulkan, " + (hasPage ? "WebView2, " : "") + (onCpu ? "CPU" : "GPU") + " ray tracing)";
        trace.clock      = "std::chrono::steady_clock (the performance counter)";
        trace.sources    = {m::Source::cpuClock, m::Source::cpuClock, m::Source::cpuClock, stamped ? m::Source::compositorFeedback : m::Source::none};
        trace.display    = declaredDisplay();
        trace.targetHz   = rate;
        trace.frames     = runFrames(recorder->samples, measuredFrom, measuredTo, stamped);
        trace.cpuPercent = cpuPercent;
        // The CPU's pixels, or the shader's, from their buffer into the swapchain image.
        trace.copiesPerFrame = 1;
        std::vector<std::string> notes{"scene " + std::to_string(scenePixels.width) + "x" + std::to_string(scenePixels.height) + " pixels, load "
                                           + std::to_string(load) + ", " + std::to_string(dpi) + " dpi, on " + engine.deviceName(),
                                       "the window was unseen at " + std::to_string(disturbance.hidden) + " of " + std::to_string(disturbance.samples)
                                           + " looks",
                                       "input: a camera change posted to the controls of the scene, not an event of the system"};
        if (refreshHz)
            notes.push_back("refresh rate of the monitor, as Windows gives it: " + std::to_string(std::lround(*refreshHz)) + " Hz");
        if (mode == Mode::animatedHud)
            notes.push_back(std::to_string(pageFrames) + " frames of the page's animation during the run");
        if (stamped) {
            notes.push_back("display stamps: DXGI desktop duplication, the time of the desktop composition that first showed the frame, read from a "
                            "marker drawn in it; "
                            + std::to_string(captured.missedUpdates) + " desktop updates came between two looks of the capture");
            notes.push_back("longest time without a new frame on the desktop: "
                            + std::to_string(longestWithoutDisplay(recorder->samples, measuredFrom, measuredTo) / 1'000'000) + " ms");
        } else
            notes.push_back("no display stamp: " + (captured.unavailable.empty() ? std::string("the capture read no frame") : captured.unavailable));
        // A capture lost in the middle of the run leaves the stamps of its start only.
        if (stamped && !captured.unavailable.empty())
            notes.push_back("the capture stopped before the end of the run: " + captured.unavailable);
        std::vector<double> gpu;
        for (const auto& frame : trace.frames)
            if (const auto timed = recorder->gpuMs.find(frame.sequence); timed != recorder->gpuMs.end())
                gpu.push_back(timed->second);
        if (!gpu.empty()) {
            char times[128];
            std::snprintf(times, sizeof(times), "p50 %.2f ms, p99 %.2f ms, max %.2f ms", quantileOf(gpu, 0.5), quantileOf(gpu, 0.99), quantileOf(gpu, 1.0));
            notes.push_back("GPU time of a command buffer (" + std::string(onCpu ? "copy only" : "shader and copy") + "): " + times);
        }
        if (!disturbance.what.empty())
            notes.push_back(disturbance.what + " for " + std::to_string((disturbance.to - disturbance.from) / 1'000'000) + " ms: "
                            + std::to_string(displayedBetween(recorder->samples, disturbance.from, disturbance.to)) + " frames reached the desktop meanwhile");
        if (disturbance.refreshHz)
            notes.push_back("refresh rate of the other monitor, as Windows gives it: " + std::to_string(std::lround(*disturbance.refreshHz)) + " Hz");
        if (!stamped || !captured.unavailable.empty())
            undated = captured.unavailable.empty() ? "the capture read no frame" : captured.unavailable;
        if (!writeRunReport(measure.output, trace, notes, toString(mode)))
            return 1;
    }
    if (done.completed == 0 || engine.failedFrames() != 0) {
        std::cerr << "frames failed: " << engine.lastFailure() << '\n';
        return 1;
    }
    if (!undated.empty()) {
        std::cerr << "the display was not measured: " << undated << '\n';
        return 77;
    }
    return 0;
}

}  // namespace nativerender

#endif
