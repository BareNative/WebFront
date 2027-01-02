// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: A real Win32 window with a scene HWND and a WebView2 controller lends a window surface to the graphics contract (ADR-031, #926).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes overlay-qualify, overlay-refused, overlay-control, overlay-remembered (#1183), overlay-input, static-hud, animated-hud (#927), conformance, scene,
// window-controls, resize, zero-size, hide, scale, page, controller-failure, replaced-session, absent (no GPU), present, present-cpu, gpu-frame, display-times,
// measured-modes, swapchain, minimized-frame, close-in-flight, target-lost, command (Vulkan), input-latency (by hand), frozen-browser (#1253); exit 77 when the
// machine lacks the WebView2 runtime or a Vulkan device

#include "../../examples/native-rendering/WinWindow.hpp"
#include "../driver/BrowserStall.hpp"
#include "../driver/TestPort.hpp"
#include "InputRegression.hpp"
#if defined(WEBFRONT_VULKAN_ENGINE)
    #include "WebView2InputLatency.hpp"
#endif
#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/frontend/WebView2Surface.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace gfx   = webfront::graphics;
namespace win32 = webfront::frontend::win32surface;
using namespace std::chrono_literals;

struct Skip {
    std::string why;
};
struct Failure {
    std::string why;
};

void require(bool condition, const std::string& what) {
    if (!condition)
        throw Failure{what};
}

/// Turns the loop until `done` holds or `within` has passed.
template <typename Done>
bool pumpUntil(win32::Window& window, Done&& done, std::chrono::milliseconds within = 10s) {
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= limit)
            return false;
        window.pumpFor(10ms);
    }
    return true;
}

/// Suspends or resumes every thread of `process`, with a function of ntdll that no header of Windows declares.
bool changeProcess(const char* function, HANDLE process) {
    using Function     = LONG(NTAPI*)(HANDLE);
    const auto library = GetModuleHandleW(L"ntdll.dll");
    const auto address = library ? GetProcAddress(library, function) : nullptr;
    return process && address && reinterpret_cast<Function>(reinterpret_cast<void*>(address))(process) >= 0;
}

/// Holds the processes that the browser of this test started, the one of the page among them, until `resume()`: what a busy machine does to them.
class HeldPage {
    std::vector<HANDLE>     held;
    bool                    refused{false};    ///< One that still ran could not be held; one that ended since it was listed does not count.
    UINT_PTR                timer{0};
    static inline HeldPage* waiting{nullptr};  ///< The timer of a thread carries no pointer.

public:
    HeldPage() {
        DWORD browser = 0;
        for (const auto& one : webfront::testdriver::browserProcesses())
            if (one.parent == GetCurrentProcessId())
                browser = one.id;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = browser ? Process32FirstW(snapshot, &entry) : FALSE; more; more = Process32NextW(snapshot, &entry))
            if (entry.th32ParentProcessID == browser)
                if (const HANDLE process = OpenProcess(PROCESS_SUSPEND_RESUME | SYNCHRONIZE, FALSE, entry.th32ProcessID)) {
                    if (changeProcess("NtSuspendProcess", process))
                        held.push_back(process);
                    else {
                        refused = refused || WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
                        CloseHandle(process);
                    }
                } else
                    refused = refused || GetLastError() != ERROR_INVALID_PARAMETER;
        CloseHandle(snapshot);
    }
    ~HeldPage() {
        resume();
    }
    HeldPage(const HeldPage&)            = delete;
    HeldPage& operator=(const HeldPage&) = delete;
    void      resume() {
        for (const HANDLE process : held) {
            changeProcess("NtResumeProcess", process);
            CloseHandle(process);
        }
        held.clear();
        if (timer)
            KillTimer(nullptr, std::exchange(timer, 0));
        waiting = nullptr;
    }
    [[nodiscard]] bool complete() const noexcept {
        return !held.empty() && !refused;
    }
    [[nodiscard]] bool resumed() const noexcept {
        return held.empty() && !timer;
    }
    /// By a message of this thread, so not before its loop turns: a script that is sent before it waits for the answer is sent to a held page.
    void resumeAfter(std::chrono::milliseconds time) {
        waiting = this;
        timer   = SetTimer(nullptr, 0, static_cast<UINT>(time.count()), [](HWND, UINT, UINT_PTR, DWORD) {
            if (waiting)
                waiting->resume();
        });
        require(timer != 0, "the page could not be resumed by a timer");
    }
};

/// Waits for the page of `view`, longer than the view gives the runtime to make its controller: on a machine that has not started WebView2
/// yet, its processes alone take up to eight seconds, and the view says itself when they never come (#1115).
void awaitPage(win32::Window& window, win32::detail::View& view) {
    const bool loaded = pumpUntil(window, [&] { return (view.created() && !view.loading()) || !view.failure().empty(); }, view.makeTimeout + 10s);
    if (!view.failure().empty() && !view.created())
        webfront::testdriver::stallReport();  // a frozen browser process answers nothing, not even a refusal (#1253)
    require(view.failure().empty(), "the page never loaded: " + view.failure());
    require(loaded, view.created() ? "the page never loaded: its controller was made" : "the page never loaded: no controller was made");
}

/// Shows `window` and gives Windows a moment to call it visible.
void settle(win32::Window& window) {
    window.show();
    const auto limit = std::chrono::steady_clock::now() + 2s;
    while (!window.environment().visible && std::chrono::steady_clock::now() < limit)
        window.pumpFor(20ms);
    require(window.environment().visible, "the window never became visible (a session with no desktop?)");
}

/// The runtime a view needs; the tests that mount one skip on a machine without it.
void needBackend() {
    std::string why;
    if (webfront::frontend::win32surface::detail::runtimeVersion(why).empty())
        throw Skip{why};
}

#if defined(WEBFRONT_VULKAN_ENGINE)
/// A Vulkan engine that can present on this machine, or a skip.
std::unique_ptr<nativerender::VulkanEngine> makeEngine(nativerender::VulkanEngine::Shading shading = nativerender::VulkanEngine::Shading::gpu) {
    auto engine = std::make_unique<nativerender::VulkanEngine>(nativerender::VulkanEngine::Options{.shading = shading});
    if (const auto why = engine->probe(); !why.empty())
        throw Skip{why};
    return engine;
}

/// A software device (SwiftShader) waits for its queue to be empty when it presents: a command that a test holds on the queue would then
/// hold the thread that has to release it.
void skipSoftwareQueue(const nativerender::VulkanEngine& engine) {
    if (engine.softwareDevice())
        throw Skip{engine.deviceName() + " presents only once its queue is empty, so no command can be held in flight"};
}
#endif

/// The window of the contract, as the conformance fixture turns it.
class Win32Driver final : public gfx::AdapterDriver {
public:
    explicit Win32Driver(gfx::AdapterKind wanted) : kind(wanted) {
        win32::Options options;
        if (kind == gfx::AdapterKind::noGraphics)
            options.refuseSurface = "the test asks for a window that cannot present";
        window = win32::Window::create(std::move(options));
        window->holdSurface(true);  // the fixture decides when the surface is made
        settle(*window);
    }
    [[nodiscard]] std::shared_ptr<gfx::SurfaceContainer> container() override {
        return window;
    }
    [[nodiscard]] webfront::frontend::UIExecutor loop() override {
        return window->interfaceLoop().executor();
    }
    void pump() override {
        window->pump();
    }
    void deferSurface() override {
        window->deferSurface();
    }
    void completeSurface() override {
        window->completeSurface();
    }
    void refuseSurface(std::string why) override {
        window->failPendingSurface(std::move(why));
    }
    void loseTarget() override {
        window->dropTarget("the target was destroyed");
        window->holdSurface(true);
    }
    void resize(int width, int height) override {
        window->resize(width, height);
        pumpUntil(
            *window,
            [&] {
                const auto& now = window->publishedGeometry();
                return now && static_cast<int>(now->bounds.width) == width && static_cast<int>(now->bounds.height) == height;
            },
            5s);
    }
    void closeWindow() override {
        window->close();
    }
    void endLoop() override {
        window->interfaceLoop().close();
    }
    gfx::AdapterResources resources() override {
        gfx::AdapterResources result;
        const auto&           counts = *window->counters();
        result.views                 = counts.views.load();
        result.surfaces              = counts.surfaces.load();
        result.released              = counts.released.load();
        result.releasedTwice         = counts.releasedTwice.load();
        result.releasedAbroad        = counts.releasedAbroad.load();
        return result;
    }

private:
    gfx::AdapterKind               kind;
    std::shared_ptr<win32::Window> window;
};

gfx::AttachOptions attachOptions() {
    return {
        .capabilities = {.preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}, .fallbacks = {}},
        .url          = webfront::testdriver::unservedPage,
        .proofs       = {},
        .listener     = {}
    };
}

/// A window shown, a session attached and a surface announced and presentable: what an engine starts from.
struct Running {
    std::shared_ptr<win32::Window> window;
    gfx::Session                   session;
};

Running start(win32::Options options = {}) {
    auto window = win32::Window::create(std::move(options));
    settle(*window);
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, attachOptions());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never completed");
    auto outcome = attached.get();
    require(outcome.has_value(), "the attachment failed: " + (outcome ? std::string{} : outcome.error().message));
    auto session = std::move(*outcome);
    require(pumpUntil(*window, [&] { return session.surface().snapshot().presentable(); }), "the surface never became presentable");
    return {std::move(window), std::move(session)};
}

/// Ends the browser processes this test started. The conformance leaves about eight of them, one for each window, which go on closing beside the
/// next test: on a hosted runner, they made it wait for the disk, up to its time limits (#1253).
void endOwnBrowsers() {
    for (const auto& browser : webfront::testdriver::browserProcesses()) {
        if (browser.parent != GetCurrentProcessId())
            continue;
        if (const auto process = OpenProcess(PROCESS_TERMINATE, FALSE, browser.id)) {
            TerminateProcess(process, EXIT_FAILURE);
            CloseHandle(process);
        }
    }
}

int conformance() {
    needBackend();
    const auto failures = gfx::adapterConformance([](gfx::AdapterKind kind) { return std::make_unique<Win32Driver>(kind); });
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    endOwnBrowsers();
    return failures.empty() ? 0 : 1;
}

/// A browser process that stops answering while the view is made, as in #1253: the report names it and dumps it. The process is then ended, not
/// resumed: the view counts its time from before the freeze, and a busy hosted runner may need more than what is left of it to start a browser.
int frozenBrowser() {
    needBackend();
    // No session, whose own view would start the browser first: the only process is the one of the view below.
    const auto window = win32::Window::create({});
    settle(*window);
    auto       html    = window->mountHtml("<!doctype html><body>page</body>");
    auto&      view    = static_cast<win32::detail::View&>(*html);
    DWORD      id      = 0;
    bool       running = false;
    const auto limit   = std::chrono::steady_clock::now() + 10s;
    // One turn of the loop at a time, with no wait in it, until the process exists; then none, so that no answer of the runtime is taken while
    // the process starts. One suspended before it has a second thread cannot be dumped, only named.
    while (!running && std::chrono::steady_clock::now() < limit) {
        if (id == 0)
            window->pump();
        for (const auto& browser : webfront::testdriver::browserProcesses())
            if (browser.parent == GetCurrentProcessId()) {
                id      = browser.id;
                running = browser.threads > 1;
            }
    }
    require(running, id == 0 ? "the runtime started no browser process" : "the browser process never ran");
    struct Frozen {
        HANDLE process;
        bool   suspended{false};
        explicit Frozen(DWORD which) : process(OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_TERMINATE, FALSE, which)) {
            suspended = suspend();
        }
        ~Frozen() {
            if (!process)
                return;
            TerminateProcess(process, EXIT_FAILURE);
            CloseHandle(process);
        }
        Frozen(const Frozen&)            = delete;
        Frozen& operator=(const Frozen&) = delete;
        bool    suspend() const {
            return changeProcess("NtSuspendProcess", process);
        }
    };
    const auto directory = std::filesystem::temp_directory_path() / (L"webfront-stall-\u65e5-" + std::to_wstring(GetCurrentProcessId()));
    struct Remove {
        std::filesystem::path path;
        ~Remove() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } const remove{directory};
    std::string report;
    {
        const Frozen frozen{id};
        require(frozen.suspended, "the browser process could not be suspended");
        // Only a turn of the loop makes the view, and none ran since the process was found.
        require(!view.created(), "the view was made before the browser process was suspended");
        std::ostringstream text;
        webfront::testdriver::browserReport(text, directory);
        report = text.str();
    }
    const auto line = report.find("WebView2 browser " + std::to_string(id) + ", started by this process");
    require(line != std::string::npos, "the report does not name the browser: " + report);
    require(report.substr(line, report.find('\n', line) - line).contains(", 0 ms in the last half second"),
            "the report does not show that the browser is frozen: " + report);
    const auto      dump = directory / ("stall-" + std::to_string(GetCurrentProcessId()) + "-browser-" + std::to_string(id) + ".dmp");
    std::error_code missing;
    require(std::filesystem::file_size(dump, missing) > 0 && !missing, "the browser was not dumped: " + report);
    require(report.substr(line, report.find('\n', line) - line).contains(".dmp in "), "the report does not say how long the dump took: " + report);
    return 0;
}

/// The surface is a child window of its own, distinct from the web view's window, and the two do not overlap.
int scene() {
    needBackend();
    auto  run  = start();
    auto  html = run.window->mountHtml("<!doctype html><body style='margin:0'>page</body>");
    auto& view = static_cast<win32::detail::View&>(*html);
    awaitPage(*run.window, view);
    const auto snapshot = run.session.surface().snapshot();
    require(snapshot.generation != 0, "no surface");
    const auto top   = run.window->nativeWindow();
    const auto scene = run.window->sceneWindow();
    // An explicit throw rather than `require()`: the analyzer of the CI does not know that `require` does not return.
    if (scene == nullptr || scene == top || GetParent(scene) != top)
        throw Failure{"the scene is not a child window of its own"};
    wchar_t name[64]{};
    GetClassNameW(scene, name, 64);
    require(std::wstring_view{name} == win32::detail::sceneClass, "the scene window is not of the class of the adapter");
    // The web view's host window is another child of the top window, beside the scene: they never overlap.
    struct Found {
        HWND scene;
        HWND other{nullptr};
        RECT otherRect{};
    } found{scene};
    EnumChildWindows(
        top,
        [](HWND child, LPARAM data) -> BOOL {
            auto& state = *reinterpret_cast<Found*>(data);
            if (child != state.scene && GetParent(child) == GetAncestor(state.scene, GA_PARENT) && IsWindowVisible(child)) {
                state.other = child;
                GetWindowRect(child, &state.otherRect);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    require(found.other != nullptr, "the web view has no window of its own beside the scene");
    RECT sceneRect{};
    GetWindowRect(scene, &sceneRect);
    RECT overlap{};
    require(!IntersectRect(&overlap, &sceneRect, &found.otherRect), "the scene and the web view overlap");
    const auto [pixelsW, pixelsH] = run.window->scenePixels();
    const auto geometry           = *snapshot.geometry;
    require(geometry.pixels().width == pixelsW && geometry.pixels().height == pixelsH, "the geometry is not the scene in pixels");
    std::cout << "scene " << pixelsW << "x" << pixelsH << " px at scale " << geometry.scale << ", " << (geometry.refreshHz ? *geometry.refreshHz : 0)
              << " Hz\n";
    return 0;
}

bool sameColour(std::uint32_t found, std::uint32_t wanted) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 6)
            return false;
    return true;
}

/// The title, full screen and back, the theme, the background and the captured content of the window: the services the three
/// adapters give under the same names.
int windowControls() {
    needBackend();
    win32::Options options;
    options.title      = L"caf\u00E9";
    options.darkTheme  = true;
    options.background = 0x204060;
    auto  run          = start(std::move(options));
    auto& window       = *run.window;
    auto  html         = window.mountHtml("<!doctype html><body style='margin:0;background:#e01010'></body>");
    auto& view         = static_cast<win32::detail::View&>(*html);
    awaitPage(window, view);
    const auto titled = [&](std::wstring_view wanted) {
        wchar_t text[64]{};
        GetWindowTextW(window.nativeWindow(), text, 64);
        return std::wstring_view{text} == wanted;
    };
    require(titled(L"caf\u00E9"), "the title given at the start is not that of the window");
    window.setTitle("renomm\xC3\xA9");
    require(titled(L"renomm\u00E9"), "the title did not change");
    std::optional<std::string> dark;  // told to the browser process, which answers in its time
    require(pumpUntil(window,
                      [&] {
                          dark = view.evaluate("String(matchMedia('(prefers-color-scheme: dark)').matches)", 5s);
                          return dark == "true";
                      }),
            "the page does not see the dark theme: " + dark.value_or("no answer"));

    // The scene, which no engine has painted yet, and the page beside it.
    const auto scale   = run.session.surface().snapshot().geometry->scale;
    const auto capture = [&](const std::string& when) {
        std::string found;
        const bool  seen = pumpUntil(window, [&] {
            const auto drawn = window.renderContent(1s);
            if (!drawn) {
                found = drawn.error();
                return false;
            }
            const auto panel = window.panelRect();
            const auto scene = drawn->at(40, 40), page = drawn->at((panel.left + panel.right) / 2.0 / scale, (panel.top + panel.bottom) / 2.0 / scale);
            found = std::format("scene {:08X}, page {:08X} in {}x{}", scene, page, drawn->width, drawn->height);
            return sameColour(scene, 0x204060) && sameColour(page, 0xE01010);
        });
        require(seen, "the captured content is not the window's " + when + ": " + found);
    };
    capture("at the start");

    RECT before{};
    GetWindowRect(window.nativeWindow(), &before);
    const auto sizeBefore = run.session.surface().snapshot().geometry->pixels();
    window.setFullscreen(true);
    require(window.isFullscreen(), "the window is not in full screen");
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    RECT covered{};
    {
        const win32::DpiScope dpi;
        GetMonitorInfoW(MonitorFromWindow(window.nativeWindow(), MONITOR_DEFAULTTONEAREST), &monitor);
        GetWindowRect(window.nativeWindow(), &covered);
    }
    require(EqualRect(&covered, &monitor.rcMonitor) != 0, "the full-screen window does not cover its monitor");
    require(pumpUntil(window,
                      [&] {
                          const auto now = run.session.surface().snapshot().geometry->pixels();
                          return now.height == monitor.rcMonitor.bottom - monitor.rcMonitor.top && now.width == window.scenePixels().first;
                      }),
            "full screen did not reach the published geometry");
    capture("in full screen");
    window.setFullscreen(false);
    require(!window.isFullscreen(), "the window is still in full screen");
    require(pumpUntil(window, [&] { return run.session.surface().snapshot().geometry->pixels() == sizeBefore; }), "the scene did not get its size back");
    RECT after{};
    GetWindowRect(window.nativeWindow(), &after);
    require(EqualRect(&before, &after) != 0, "the window did not get its place back");
    require((GetWindowLongPtrW(window.nativeWindow(), GWL_STYLE) & WS_CAPTION) == WS_CAPTION, "the window did not get its frame back");
    html.reset();
    window.close();
    window.pump();
    window.setTitle("gone");
    window.setFullscreen(true);
    require(!window.isFullscreen(), "a closed window is in full screen");
    require(!window.renderContent(100ms), "a closed window gave a content");
    return 0;
}

/// The scene and the panel stay usable when the window is resized: the panel keeps its width, the scene takes the rest, the geometry is
/// republished at each size, and the page is laid out in the panel.
int resize() {
    needBackend();
    auto  run  = start();
    auto  page = run.window->mountHtml("<!doctype html><body style='margin:0'><input id='box'><button id='go'>go</button></body>");
    auto& view = static_cast<win32::detail::View&>(*page);
    awaitPage(*run.window, view);
    for (const auto [width, height] : {
             std::pair{600, 420}, // each fits a 1024-pixel desktop with the panel beside it: a window is never larger than the screen
             std::pair{540, 380},
             std::pair{480, 340}
    }) {
        run.window->resize(width, height);
        require(pumpUntil(*run.window,
                          [&] {
                              const auto g = run.session.surface().snapshot().geometry;
                              return g && static_cast<int>(g->bounds.width) == width && static_cast<int>(g->bounds.height) == height;
                          }),
                "the geometry of " + std::to_string(width) + "x" + std::to_string(height) + " was never published (the scene is "
                    + std::to_string(run.window->scenePixels().first) + "x" + std::to_string(run.window->scenePixels().second) + " pixels at scale "
                    + std::to_string(run.window->environment().scale) + ")");
        const auto panel = run.window->panelRect();
        const auto scale = run.session.surface().snapshot().geometry->scale;
        require(panel.right - panel.left == static_cast<int>(360 * scale + 0.5), "the panel does not keep its width");
        require(run.window->scenePixels().first == panel.left, "the panel is not beside the scene");
        const auto inner = pumpUntil(
            *run.window,
            [&] {
                const auto value = view.evaluate("String(window.innerWidth)", 2s);
                return value && *value == "360";
            },
            5s);
        require(inner, "the page is not laid out in the panel");
    }
    return 0;
}

/// A scene of no width: not presentable, borrows refused for that reason, and the same generation presents again once it has a size.
int zeroSize() {
    needBackend();
    auto       run        = start();
    const auto generation = run.session.surface().snapshot().generation;
    run.window->resize(0, 300);
    require(pumpUntil(*run.window,
                      [&] {
                          const auto snapshot = run.session.surface().snapshot();
                          return snapshot.geometry && !snapshot.presentable();
                      }),
            "a scene of no width stayed presentable");
    const auto refused = run.session.surface().borrow();
    require(!refused.has_value() && refused.error() == gfx::BorrowError::notPresentable, "a borrow was lent for a scene of no width");
    require(run.session.surface().snapshot().generation == generation, "a resize replaced the surface");
    run.window->resize(640, 400);
    require(pumpUntil(*run.window, [&] { return run.session.surface().snapshot().presentable(); }), "the surface did not present again");
    require(run.session.surface().snapshot().generation == generation, "the generation changed with the size");
    require(run.session.surface().borrow().has_value(), "no borrow after the scene came back");
    return 0;
}

/// Hiding or minimizing the window publishes that the surface is not visible, without replacing it; showing it again restores it.
int hide() {
    needBackend();
    auto       run        = start();
    const auto generation = run.session.surface().snapshot().generation;
    const auto top        = run.window->nativeWindow();
    for (const int how : {SW_HIDE, SW_MINIMIZE}) {
        ShowWindow(top, how);
        require(pumpUntil(*run.window,
                          [&] {
                              const auto snapshot = run.session.surface().snapshot();
                              return snapshot.geometry && !snapshot.geometry->visible;
                          }),
                how == SW_HIDE ? "a hidden window stayed visible" : "a minimized window stayed visible");
        const auto refused = run.session.surface().borrow();
        require(!refused.has_value(), "a borrow was lent while the window was not visible");
        ShowWindow(top, SW_SHOWNORMAL);
        require(pumpUntil(*run.window, [&] { return run.session.surface().snapshot().presentable(); }),
                "the surface did not present again when the window came back");
        require(run.session.surface().snapshot().generation == generation, "hiding the window replaced the surface");
    }
    return 0;
}

/// The geometry is what Windows reports, republished only when it changed.
int scale() {
    needBackend();
    auto       run   = start();
    const auto first = run.session.surface().snapshot();
    require(first.geometry.has_value(), "no geometry");
    const auto revision = first.revision;
    for (int turn = 0; turn < 5; ++turn) {
        run.window->refresh();  // what the notifications of a new monitor or scale run; nothing changed
        run.window->pump();
    }
    require(run.session.surface().snapshot().revision == revision, "an unchanged geometry was republished");
    const auto env = run.window->environment();
    require(first.geometry->scale == env.scale && env.scale >= 1.0 / 1.0 - 1e-9, "the scale of the geometry is not the DPI of the window over 96");
    require(static_cast<unsigned>(env.scale * 96.0 + 0.5) == GetDpiForWindow(run.window->nativeWindow()), "the scale is not the DPI of the window");
    // The scope a render thread of the host takes (#1170): per-monitor v2 while it lives, then the context the thread had.
    bool aware = false, restored = false;
    std::thread{[&] {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
        {
            const win32::DpiScope dpi;
            aware = AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE;
        }
        restored = AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_UNAWARE) != FALSE;
    }}.join();
    require(aware && restored, "the DPI scope of a render thread did not set and give back the thread's context");
    const int monitors = GetSystemMetrics(SM_CMONITORS);
    std::cout << monitors << " monitor(s), scale " << env.scale << " (" << env.dpi << " dpi)"
              << (monitors > 1 ? "" : "; a move between monitors is not exercised on one monitor") << '\n';
#if defined(WEBFRONT_VULKAN_ENGINE)
    if (const auto away = nativerender::winstage::anotherMonitor(run.window->nativeWindow())) {
        // On another monitor the same surface goes on, with the scale and the refresh rate that Windows gives there.
        const auto            top = run.window->nativeWindow();
        const win32::DpiScope dpiScope;
        nativerender::winstage::moveToArea(top, run.window->sceneWindow(), *away);
        run.window->pumpFor(300ms);
        const auto     there = run.session.surface().snapshot();
        MONITORINFOEXW info{};
        info.cbSize = sizeof info;
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        require(GetMonitorInfoW(MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST), &info) && EqualRect(&info.rcWork, &*away),
                "the window did not go to the other monitor");
        require(EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) != FALSE, "the mode of the other monitor cannot be read");
        require(there.presentable() && there.generation == first.generation, "the move to another monitor replaced the surface or hid it");
        require(there.geometry->scale == static_cast<double>(GetDpiForWindow(top)) / 96.0, "the geometry has not the scale of the other monitor");
        require(mode.dmDisplayFrequency <= 1 || there.geometry->refreshHz == static_cast<double>(mode.dmDisplayFrequency),
                "the geometry has not the refresh rate of the other monitor");
        std::cout << "moved to a monitor of scale " << there.geometry->scale << " at " << mode.dmDisplayFrequency << " Hz\n";
    }
#endif
    return 0;
}

/// The page's render window: what Windows would give the pointer to in a panel.
HWND renderWindow(win32::Window& window) {
    HWND target = nullptr;
    EnumChildWindows(
        window.nativeWindow(),
        [](HWND child, LPARAM data) -> BOOL {
            wchar_t name[128]{};
            GetClassNameW(child, name, 128);
            if (std::wstring_view{name} == L"Chrome_RenderWidgetHostHWND" && IsWindowVisible(child)) {
                *reinterpret_cast<HWND*>(data) = child;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&target));
    return target;
}

/// A click delivered to the render window of the web view reaches the page.
void click(win32::Window& window, int x, int y) {
    const HWND target = renderWindow(window);
    require(target != nullptr, "the web view has no render window to receive a click");

    const LPARAM at = MAKELPARAM(x, y);
    PostMessageW(target, WM_MOUSEMOVE, 0, at);
    PostMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, at);
    PostMessageW(target, WM_LBUTTONUP, 0, at);
}

/// What the page has in `window.<counter>` once it counted an input, or after 10 s. An input and a script take different ways to the page: when
/// its process gets no processor time, a script sent after the input is answered before it, whatever time went by in between (#1295).
std::string counted(win32::Window& window, win32::detail::View& view, const std::string& counter) {
    std::string value;
    static_cast<void>(pumpUntil(window, [&] {
        value = view.evaluate("String(window." + counter + ")", 5s).value_or("no answer");
        return value != "0" && value != "no answer";
    }));
    return value;
}

#if defined(WEBFRONT_VULKAN_ENGINE)
/// A drag of the primary button along `stops`, abscissas in the client area of `target`, made by the pointer of the session. While the
/// page holds the capture, Windows also sends it the moves of the real pointer, with the real state of the buttons: beside posted
/// messages, one of them says that no button is held, and the page ends the gesture. The messages are posted only where the pointer
/// cannot be moved over the window (a session without an input desktop), which sends none of its own either.
void drag(win32::Window& window, HWND target, int y, const std::vector<int>& stops) {
    const win32::DpiScope dpiScope;
    POINT                 before{};
    const auto            to = [&](int x) {
        POINT at{x, y};
        return ClientToScreen(target, &at) && SetCursorPos(at.x, at.y);
    };
    const auto button = [](DWORD flags) {
        INPUT input{};
        input.type       = INPUT_MOUSE;
        input.mi.dwFlags = flags;
        return SendInput(1, &input, sizeof(INPUT)) == 1;
    };
    POINT first{stops.front(), y};
    if (GetCursorPos(&before) && ClientToScreen(target, &first) && to(stops.front())) {
        window.pumpFor(100ms);
        const bool pressed = WindowFromPoint(first) == target && button(MOUSEEVENTF_LEFTDOWN);
        window.pumpFor(100ms);
        for (std::size_t stop = 1; pressed && stop < stops.size(); ++stop) {
            to(stops[stop]);
            window.pumpFor(100ms);
        }
        if (pressed)
            button(MOUSEEVENTF_LEFTUP);
        window.pumpFor(100ms);
        SetCursorPos(before.x, before.y);
        if (pressed)
            return;
    }
    const auto post = [&](UINT message, WPARAM buttons, int x) {
        PostMessageW(target, message, buttons, MAKELPARAM(x, y));
        window.pumpFor(100ms);
    };
    post(WM_MOUSEMOVE, 0, stops.front());
    post(WM_LBUTTONDOWN, MK_LBUTTON, stops.front());
    for (std::size_t stop = 1; stop < stops.size(); ++stop)
        post(WM_MOUSEMOVE, MK_LBUTTON, stops[stop]);
    post(WM_LBUTTONUP, 0, stops.back());
}
#endif

/// The page of the panel is usable beside the scene: the content policy applies, the page takes the pointer, a view that cannot be made
/// leaves nothing behind, and the view restored below a page is laid out again.
int page() {
    needBackend();
    auto run  = start();
    auto html = run.window->mountHtml(
        "<!doctype html><body style='margin:0'><button id='go' style='position:absolute;left:10px;top:10px;width:80px;height:40px'>go</button>"
        "<script>window.clicks=0;document.getElementById('go').onclick=()=>{window.clicks++};</script></body>");
    auto& view = static_cast<win32::detail::View&>(*html);
    awaitPage(*run.window, view);
    const auto scale = run.session.surface().snapshot().geometry->scale;
    // A click on the button, as the window of the web view receives it: the page counts it.
    click(*run.window, static_cast<int>(50 * scale), static_cast<int>(30 * scale));
    const auto clicks = counted(*run.window, view, "clicks");
    require(clicks == "1", "the click did not reach the page: " + clicks);
    // A view whose URL the policy refuses is not mounted and leaves nothing behind.
    {
        const auto       viewsBefore = run.window->counters()->views.load();
        gfx::ViewRequest request;
        request.url = "";
        bool thrown = false;
        try {
            static_cast<void>(run.window->mountView(request));
        } catch (const std::exception&) {
            thrown = true;
        }
        require(thrown, "a view with no URL was mounted");
        require(run.window->counters()->views == viewsBefore, "a failed mount left a view counted");
    }
    // The page cannot leave its origin.
    const auto before = view.refused();
    static_cast<void>(view.evaluate("location.href = 'https://example.invalid/'", 2s));
    pumpUntil(*run.window, [&] { return view.refused() > before; }, 5s);
    require(view.refused() > before, "a navigation outside the application's origin was not refused");
    // A page mounted over the session's view hides it, and the window is resized meanwhile: when the page goes, the view below is laid
    // out again for the new size.
    {
        run.window->resize(900, 560);
        run.window->pumpFor(300ms);
        const auto sizedOver = run.window->panelRect();
        html.reset();
        run.window->pumpFor(100ms);
        require(sizedOver.right > sizedOver.left && run.window->panelRect().left == sizedOver.left, "the panel moved when the page went");
        run.window->resize(1100, 640);
    }
    return 0;
}

/// A view whose controller cannot be made reports why, and the scene goes on: the window is not taken down with its panel.
int controllerFailure() {
    needBackend();
    // A profile folder that is a file: the runtime cannot make its environment there.
    const auto file = std::filesystem::temp_directory_path() / ("webfront-surface-file-" + std::to_string(GetCurrentProcessId()));
    { std::ofstream{file} << "not a folder"; }
    win32::Options options;
    options.profileFolder = file;
    auto  run             = start(options);
    auto  html            = run.window->mountHtml("<!doctype html><body>page</body>");
    auto& view            = static_cast<win32::detail::View&>(*html);
    // The runtime makes an environment there and never answers for the controller: the view says so at the end of its wait, which
    // need not be the 15 s an application gives a slow machine.
    view.makeTimeout         = 3s;
    const auto      reported = pumpUntil(*run.window, [&] { return !view.failure().empty(); }, 20s);
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    require(reported,
            std::string{"a view that cannot be made did not say so (controller made: "} + (view.created() ? "yes" : "no")
                + ", loaded: " + (view.loading() ? "no" : "yes") + ")");
    std::cout << "controller failure: " << view.failure() << '\n';
    require(!view.created(), "a controller was made in a folder that is a file");
    require(run.session.surface().snapshot().presentable(), "the scene stopped being presentable when the panel failed");
    return 0;
}

/// A second session on the window of a first one: the first loses its surface at once, and only the second serves the window.
int replacedSession() {
    needBackend();
    auto run   = start();
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto attached = gfx::attachDesktop(run.window->interfaceLoop().executor(), run.window, attachOptions());
    require(pumpUntil(*run.window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the second attachment never completed");
    auto second = attached.get();
    require(second.has_value(), "the second attachment failed");
    require(!lease->current(), "the lease of the replaced session is still current");
    require(!run.session.surface().snapshot().presentable(), "the replaced session still has a presentable surface");
    require(pumpUntil(*run.window, [&] { return second->surface().snapshot().presentable(); }), "the second session never got a surface");
    run.window->close();
    run.window->pump();
    require(!second->surface().snapshot().presentable(), "the surface outlived the close of the window");
    return 0;
}

int absent() {
    win32::Options options;
    options.withoutBackend = true;
    auto       window      = win32::Window::create(options);
    const auto offer       = window->offer();
    require(!offer.supportsGraphics() && offer.unavailable.find("WebView2") != std::string::npos,
            "a machine with no WebView2 offered a surface or did not say why: " + offer.unavailable);
    const auto refusal = gfx::negotiate(offer,
                                        {
                                            .preferred = {gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit},
                                            .fallbacks = {}
    });
    require(!refusal.has_value() && refusal.error().message().find("WebView2") != std::string::npos, "the refusal does not carry the diagnostic");
    window->show();
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, attachOptions());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never answered");
    const auto outcome = attached.get();
    require(!outcome.has_value() && outcome.error().error == gfx::AttachError::capabilities, "a session attached to a window with no WebView2 runtime");
    std::cout << "unavailable: " << offer.unavailable << '\n';
    return 0;
}

#if defined(WEBFRONT_VULKAN_ENGINE)

nativerender::Frame frameOf(std::uint64_t sequence, int width, int height) {
    return nativerender::frameAt(sequence, sequence, nativerender::Settings{}, width, height);
}

/// Submits a frame into the lease's window and hands the lease back when the fence of its command signaled.
void submitLeased(nativerender::VulkanEngine& engine, win32::Window& window, std::shared_ptr<gfx::Lease> lease, std::uint64_t sequence) {
    const auto [width, height] = window.scenePixels();
    engine.submit(frameOf(sequence, width, height), lease->native(), [lease] { lease->release(); });
}

/// A real Vulkan engine presents the scene into the window the adapter lent: frames complete on the GPU, the swapchain takes them, and
/// the lease goes back only after the fence.
/// The compute shader of the engine draws what boing::pixel(), its reference, computes: the opaque ball, and the glass one with
/// its beams under load.
int gpuFrame() {
    auto engine = makeEngine();
    int  status = 0;
    for (const bool glass : {false, true}) {
        const auto frame = nativerender::frameAt(1, 100, nativerender::Settings{.load = glass ? 8U : 1U}, 320, 240);
        require(frame.ball.glass == (glass ? 1 : 0), "the load of the frame did not choose the expected ball");  // glass from a load of 8
        const auto pixels = engine->renderToMemory(frame);
        require(pixels.has_value(), pixels ? std::string() : pixels.error());
        int wrong = 0;
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 320; ++x) {
                const auto rgba     = boing::pixel(frame.ball, x, y);
                const auto expected = 0xFF000000U | ((rgba & 0xFFU) << 16) | (rgba & 0xFF00U) | ((rgba >> 16) & 0xFFU);
                const auto found    = (*pixels)[static_cast<std::size_t>(y) * 320 + static_cast<std::size_t>(x)];
                for (int shift = 0; shift < 24; shift += 8)
                    if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > 12) {
                        ++wrong;
                        break;
                    }
            }
        std::cout << (glass ? "glass" : "opaque") << " ball: " << wrong << " of " << 320 * 240 << " pixels differ on " << engine->deviceName() << '\n';
        // Edges and the noisy haze of the glass ball round differently; a wrong port differs over whole areas.
        if (wrong > 320 * 240 / 50)
            status = 1;
    }
    return status;
}

int present(nativerender::VulkanEngine::Shading shading = nativerender::VulkanEngine::Shading::gpu) {
    needBackend();
    auto engine = makeEngine(shading);
    auto run    = start();
    for (std::uint64_t sequence = 1; sequence <= 12; ++sequence) {
        auto lease = run.session.surface().borrow();
        require(lease.has_value(), "no borrow of a presentable surface");
        require(lease->current() && lease->native() == run.window->sceneWindow(), "the borrow is not the scene window of the current generation");
        submitLeased(*engine, *run.window, std::make_shared<gfx::Lease>(std::move(*lease)), sequence);
        run.window->pump();
    }
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == 12; }), "the frames did not all complete: " + engine->lastFailure());
    require(engine->failedFrames() == 0, "a frame failed: " + engine->lastFailure());
    require(engine->presentedFrames() == 12, "the swapchain did not accept every frame: " + engine->lastFailure());
    std::cout << engine->completedFrames() << " frames completed on " << engine->deviceName() << ", " << engine->presentedFrames()
              << " accepted by the swapchain (not a count of frames seen on a screen)\n";
    // Everything given back before the window goes, and the swapchain before the window.
    engine->retire();
    run.window->close();
    run.window->pump();
    const auto idle = run.session.awaitIdle(2s);
    require(idle.has_value() && *idle == gfx::IdleStatus::idle, "the session never became idle");
    require(run.window->counters()->surfaces == 0, "a surface was left behind");
    return 0;
}

/// The GPU times every frame, and a duplication of the desktop reads in them which frame it shows: every frame is seen,
/// after its submission and in their order, also once the window moved in the middle. Each frame stays on the desktop until the capture
/// read it: the capture gives the latest image only, and on a loaded machine without a GPU one read lasts longer than several
/// frames (#1295). CTest runs it alone, and the window stays above those of other programs: a frame under one of them reaches the desktop
/// only once that window is gone. A failure says what happened to its frame. Skipped where no window can be seen or the desktop cannot be duplicated.
int displayTimes() {
    needBackend();
    std::mutex                            mutex;
    std::map<std::uint64_t, std::int64_t> shown, read, submitted;
    std::map<std::uint64_t, std::int64_t> returned;   // when the engine gave the thread back
    std::map<std::uint64_t, std::string>  unseenFor;  // what kept the marker of the frame from being seen while it was waited for
    std::map<std::uint64_t, unsigned>     restarts;   // of the capture, while the frame was waited for
    std::map<std::uint64_t, std::int64_t> completed;  // when the engine told the GPU time
    std::map<std::uint64_t, double>       gpu;
    nativerender::VulkanEngine::Options   options;
    options.marker = true;
    options.timed  = [&](std::uint64_t sequence, double seconds) {
        const std::scoped_lock lock{mutex};
        gpu[sequence]       = seconds;
        completed[sequence] = nativerender::winstage::steadyNanoseconds();
    };
    auto engine = std::make_unique<nativerender::VulkanEngine>(std::move(options));
    if (const auto why = engine->probe(); !why.empty())
        throw Skip{why};
    auto run = start();
    nativerender::winstage::bringSceneOnScreen(run.window->nativeWindow(), run.window->sceneWindow());
    require(SetWindowPos(run.window->nativeWindow(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != 0,
            "Windows refused to keep the window above the others");
    nativerender::DesktopCapture capture{run.window->sceneWindow(), [&](std::uint64_t sequence, std::int64_t at) {
                                             const std::scoped_lock lock{mutex};
                                             if (shown.try_emplace(sequence, at).second)
                                                 read[sequence] = nativerender::winstage::steadyNanoseconds();
                                         }};
    // A frame shown before the capture reads the desktop would get the time of its first look, on a loaded machine a second later.
    const auto watched = [&](unsigned moves) {
        const auto report = capture.report();
        return (report.watching && report.moves >= moves) || !report.unavailable.empty();
    };
    require(pumpUntil(*run.window, [&] { return watched(0); }), "the capture of the desktop did not start");
    const auto seen = [&](std::uint64_t sequence) {
        const std::scoped_lock lock{mutex};
        return shown.contains(sequence);
    };
    std::uint64_t sent = 0;
    for (std::uint64_t sequence = 1; sequence <= 30; ++sequence) {
        auto lease = run.session.surface().borrow();
        require(lease.has_value(), "no borrow of a presentable surface");
        {
            const std::scoped_lock lock{mutex};
            submitted[sequence] = nativerender::winstage::steadyNanoseconds();
        }
        const auto movesBefore = capture.report().moves;
        submitLeased(*engine, *run.window, std::make_shared<gfx::Lease>(std::move(*lease)), sequence);
        sent               = sequence;
        returned[sequence] = nativerender::winstage::steadyNanoseconds();
        const bool ended   = pumpUntil(*run.window, [&] {
            if (auto why = nativerender::winstage::whyUnseenAt(run.window->nativeWindow(), run.window->sceneWindow(), {0, 0}); !why.empty())
                unseenFor[sequence] = std::move(why);
            return seen(sequence) || !capture.report().unavailable.empty();
        });
        restarts[sequence] = capture.report().moves - movesBefore;
        // A frame that is not seen ends the run: the reason is looked for below.
        if (!ended)
            break;
        if (sequence == 15) {
            RECT frame{};
            GetWindowRect(run.window->nativeWindow(), &frame);
            SetWindowPos(run.window->nativeWindow(), nullptr, frame.left + 24, frame.top + 16, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            nativerender::winstage::bringSceneOnScreen(run.window->nativeWindow(), run.window->sceneWindow());
            RECT after{};
            GetWindowRect(run.window->nativeWindow(), &after);
            if (after.left != frame.left || after.top != frame.top)
                require(pumpUntil(*run.window, [&] { return watched(1); }), "the capture did not follow the window that moved");
        }
    }
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == sent; }), "the frames did not all complete: " + engine->lastFailure());
    const auto unseen = nativerender::winstage::whyUnseen(run.window->nativeWindow(), run.window->sceneWindow());
    capture.stop();
    require(engine->failedFrames() == 0, "a frame failed: " + engine->lastFailure());
    const std::scoped_lock lock{mutex};
    require(gpu.size() == sent, "the GPU did not time every frame");
    // The GPU works on a frame between its submission and its completion, however slow the machine is.
    for (const auto& [sequence, seconds] : gpu) {
        const auto elapsed = static_cast<double>(completed[sequence] - submitted[sequence]) * 1e-9;
        require(seconds > 0 && seconds <= elapsed,
                "the GPU time of frame " + std::to_string(sequence) + " is not one of a frame: " + std::to_string(seconds) + " s, and it completed "
                    + std::to_string(elapsed) + " s after its submission");
    }
    if (!unseen.empty())
        throw Skip{unseen + ": the display shows none of the frames"};
    if (const auto why = capture.report().unavailable; !why.empty())
        throw Skip{why};
    std::cout << shown.size() << " of 30 frames were seen on the desktop, " << capture.report().missedUpdates << " updates missed\n";
    // What happened to a frame, for a failure: every time counts from its submission.
    const auto story = [&](std::uint64_t sequence) {
        const auto since = [&](std::int64_t at) { return std::to_string((at - submitted[sequence]) / 1'000'000) + " ms"; };
        auto text = "the engine took it in " + since(returned[sequence]) + ", its GPU time is " + std::to_string(std::lround(gpu[sequence] * 1000)) + " ms";
        if (shown.contains(sequence))
            text += ", the desktop showed it after " + since(shown[sequence]) + ", the capture read it after " + since(read[sequence]);
        text += ", the capture started again " + std::to_string(restarts[sequence]) + " times meanwhile";
        return text + (unseenFor.contains(sequence) ? ", and while it was waited for: " + unseenFor[sequence] : ", and nothing was found over it");
    };
    require(shown.size() == 30, "frame " + std::to_string(sent) + " was not seen on the desktop, although no other frame followed it: " + story(sent));
    std::int64_t previous = 0;
    for (const auto& [sequence, at] : shown) {
        require(submitted.contains(sequence), "the capture read a frame that was never submitted");
        require(at >= submitted[sequence], "a frame was shown before it was submitted");
        require(at - submitted[sequence] < 1'000'000'000,
                "frame " + std::to_string(sequence) + " was shown more than a second after it was submitted: " + story(sequence));
        require(at >= previous, "the frames were not shown in their order");
        previous = at;
    }
    return 0;
}

/// The measured window runs in each layout: it presents frames, times them where the desktop can be read, and names its files after
/// the mode; the scene has the size asked for in all of them.
int measuredModes() {
    needBackend();
    static_cast<void>(makeEngine());  // skips without a Vulkan device
    const auto folder = std::filesystem::temp_directory_path() / ("webfront-measured-modes-" + std::to_string(GetCurrentProcessId()));
    struct Cleanup {
        const std::filesystem::path& path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{folder};
    bool undated = false;
    for (const auto mode : {nativerender::Mode::engineOnly, nativerender::Mode::panel, nativerender::Mode::staticHud, nativerender::Mode::animatedHud}) {
        const std::string name{nativerender::toString(mode)};
        const auto        status = nativerender::runWinWindow(1,
                                                              1,
                                                              60,
                                                              {},
                                                              nativerender::VulkanEngine::Shading::gpu,
                                                              {.report = true, .output = folder.string(), .mode = mode, .sceneWidth = 480, .sceneHeight = 320});
        require(status == 0 || status == 77, "the measured run of " + name + " ended with " + std::to_string(status));
        undated = undated || status == 77;  // no visible window, no readable desktop, or an overlay it cannot prove
        std::ifstream     file(folder / (name + ".json"));
        const std::string summary{std::istreambuf_iterator<char>(file), {}};
        if (summary.empty() && status == 77)
            continue;
        require(summary.find("\"Windows " + name + " (") != std::string::npos, "the summary does not name its mode, " + name);
        require(summary.find("scene 480x320 pixels") != std::string::npos || summary.find(", 96 dpi") == std::string::npos,
                "the scene of " + name + " has not the size asked for");
        require(std::filesystem::exists(folder / (name + ".csv")), "no samples for " + name);
    }
    // A size the monitor cannot show is refused: the run would measure another scene.
    const auto oversized = nativerender::runWinWindow(1,
                                                      1,
                                                      60,
                                                      {},
                                                      nativerender::VulkanEngine::Shading::gpu,
                                                      {.report = true, .mode = nativerender::Mode::engineOnly, .sceneWidth = 20000, .sceneHeight = 320});
    require(oversized == 1 || oversized == 77, "a scene wider than the monitor was measured: status " + std::to_string(oversized));
    if (undated)
        throw Skip{"a mode could not be measured on this display (above)"};
    return 0;
}

/// The window is resized while frames are presented: the swapchain is made again at the new size, frames keep completing, and no frame is
/// shown at a stale size.
int swapchain() {
    needBackend();
    auto          engine   = makeEngine();
    auto          run      = start();
    std::uint64_t sequence = 0;
    const auto    frame    = [&] {
        auto lease = run.session.surface().borrow();
        require(lease.has_value(), "no borrow after the resize");
        submitLeased(*engine, *run.window, std::make_shared<gfx::Lease>(std::move(*lease)), ++sequence);
    };
    frame();
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == 1; }), "the first frame did not complete: " + engine->lastFailure());
    const auto first = engine->swapchainsMade();
    for (const auto [width, height] : {
             std::pair{600, 420}, // each fits a 1024-pixel desktop with the panel beside it: a window is never larger than the screen
             std::pair{540, 380},
             std::pair{480, 340}
    }) {
        run.window->resize(width, height);
        require(pumpUntil(*run.window,
                          [&] {
                              const auto g = run.session.surface().snapshot().geometry;
                              return g && static_cast<int>(g->bounds.width) == width && static_cast<int>(g->bounds.height) == height;
                          }),
                "the geometry of the resize was never published");
        frame();
        run.window->pumpFor(100ms);
    }
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == sequence; }), "a frame after a resize did not complete: " + engine->lastFailure());
    require(engine->failedFrames() == 0, "a frame failed during the resizes: " + engine->lastFailure());
    require(engine->swapchainsMade() >= first + 3, "the swapchain was not made again at each size");
    engine->retire();
    return 0;
}

/// The window is minimized after a frame was asked for and before it reached the engine: the frame is dropped, not failed, and the
/// scene goes on once the window is back.
int minimizedFrame() {
    needBackend();
    auto       engine = makeEngine();
    auto       run    = start();
    const auto borrow = [&] {
        auto lease = run.session.surface().borrow();
        require(lease.has_value(), "no borrow");
        return std::make_shared<gfx::Lease>(std::move(*lease));
    };
    submitLeased(*engine, *run.window, borrow(), 1);
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == 1; }), "the first frame did not complete: " + engine->lastFailure());
    auto late = borrow();
    ShowWindow(run.window->nativeWindow(), SW_MINIMIZE);
    require(IsIconic(run.window->nativeWindow()) != 0, "the window was not minimized");
    submitLeased(*engine, *run.window, std::move(late), 2);
    run.window->pumpFor(200ms);
    require(engine->failedFrames() == 0, "a frame of a minimized window failed: " + engine->lastFailure());
    require(engine->completedFrames() == 1, "a frame of a minimized window was drawn instead of dropped");
    ShowWindow(run.window->nativeWindow(), SW_RESTORE);
    require(pumpUntil(*run.window, [&] { return run.session.surface().snapshot().state == gfx::SurfaceState::available; }),
            "the surface did not come back with the window");
    const auto before = engine->completedFrames();
    submitLeased(*engine, *run.window, borrow(), 3);
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() > before; }),
            "no frame completed after the window came back: " + engine->lastFailure());
    require(engine->failedFrames() == 0, "a frame failed around the minimized window: " + engine->lastFailure());
    engine->retire();
    return 0;
}

/// The window is closed while a command still waits on the GPU: the window is revoked at once, and released only after the command
/// completed and the lease went back, with nothing left behind.
int closeInFlight() {
    needBackend();
    auto engine = makeEngine();
    auto run    = start();
    engine->holdFrames();
    skipSoftwareQueue(*engine);
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto held = std::make_shared<gfx::Lease>(std::move(*lease));
    submitLeased(*engine, *run.window, held, 1);
    const auto& counts = *run.window->counters();
    const auto  scene  = run.window->sceneWindow();
    run.window->close();
    run.window->pump();
    require(run.window->closed(), "the window did not close");
    require(!held->current(), "the lease is still current after the window closed");
    require(run.session.surface().snapshot().state == gfx::SurfaceState::detached, "the session did not detach with the window");
    require(counts.released == 0 && counts.surfaces == 1, "the window was released while a command still used it");
    require(IsWindow(scene), "the scene window was destroyed while a command still used it");
    require(engine->completedFrames() == 0, "the command did not wait for the GPU event");
    const auto idle = run.session.awaitIdle(300ms);
    require(idle.has_value() && *idle == gfx::IdleStatus::timedOut, "the session reported idle with a command in flight");
    engine->releaseFrames();
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == 1; }), "the held command never completed: " + engine->lastFailure());
    require(pumpUntil(*run.window, [&] { return counts.released == 1; }, 5s), "the window was not released after the last command");
    require(!IsWindow(scene), "the scene window outlived its release");
    const auto done = run.session.awaitIdle(2s);
    require(done.has_value() && *done == gfx::IdleStatus::idle, "the session never became idle");
    require(counts.surfaces == 0 && counts.releasedTwice == 0 && counts.releasedAbroad == 0 && counts.views == 0, "something was left behind");
    return 0;
}

/// The window is lost: engines stop, a command in flight finishes on the old window, a new window of a new generation is made, and the
/// engine makes its swapchain on it.
int targetLost() {
    needBackend();
    auto       engine = makeEngine();
    auto       run    = start();
    const auto first  = run.session.surface().snapshot().generation;
    engine->holdFrames();
    skipSoftwareQueue(*engine);
    auto lease = run.session.surface().borrow();
    require(lease.has_value(), "no borrow");
    auto held = std::make_shared<gfx::Lease>(std::move(*lease));
    submitLeased(*engine, *run.window, held, 1);
    const auto lost = run.window->sceneWindow();
    run.window->dropTarget("the scene window was destroyed");
    run.window->pump();
    require(!held->current(), "the lease of a lost window is still current");
    require(run.window->counters()->released == 0 && IsWindow(lost), "the lost window was released under a command");
    // No window is made while the command is held: a driver may wait for it in CreateWindowExW, on this very thread (#1274).
    require(run.window->sceneWindow() == nullptr, "a new scene window was made under a command");
    engine->releaseFrames();
    require(pumpUntil(*run.window, [&] { return run.window->counters()->released == 1; }, 5s), "the lost window was never released");
    require(!IsWindow(lost), "the lost window was not destroyed at its release");
    require(pumpUntil(*run.window, [&] { return run.session.surface().snapshot().presentable(); }), "no new surface after the loss");
    require(run.session.surface().snapshot().generation > first, "the new surface has the generation of the lost one");
    auto again = run.session.surface().borrow();
    require(again.has_value(), "no borrow of the new surface");
    require(again->native() != lost, "the new surface is the window that was lost");
    submitLeased(*engine, *run.window, std::make_shared<gfx::Lease>(std::move(*again)), 2);
    require(pumpUntil(*run.window, [&] { return engine->completedFrames() == 2; }), "the new window did not present: " + engine->lastFailure());
    engine->retire();
    return 0;
}

/// The page of the example, served by a real WebFront application to the web view that the window mounted, proves it is that view and
/// gives a command to the scene that a real Vulkan engine presents; a refused value rejects the page's Promise.
int command() {
    needBackend();
    const auto outcome = nativerender::runWinWindow(0, 1, 60, [](win32::Window& window, nativerender::Controls& controls) -> std::string {
        const auto waitFor = [&](const std::string& expression, const std::string& expected) {
            return pumpUntil(
                window,
                [&] {
                    const auto value = window.evaluate(expression, 2s);
                    return value && *value == expected;
                },
                20s);
        };
        // The page loads from the server of the application, connects, and attaches to the telemetry of the engine.
        if (!waitFor("String(document.querySelector('#native-scene [name=telemetry]') !== null && !document.querySelector('#native-scene "
                     "[name=telemetry]').textContent.startsWith('waiting'))",
                     "true"))
            return "the page of the example never received the telemetry of the engine";
        static_cast<void>(window.evaluate("window.cameraDone = 'pending'; webFront.cppFunction('scene.camera')(0.9, 0.5, 7).then(() => { window.cameraDone = "
                                          "'ok'; }, (e) => { window.cameraDone = String(e); })",
                                          2s));
        const auto changed = pumpUntil(window, [&] {
            const auto camera = controls.snapshot().first.camera;
            return camera.azimuth == 0.9 && camera.elevation == 0.5 && camera.distance == 7;
        });
        if (!changed)
            return "the command of the page did not reach the controls of the engine";
        if (!waitFor("window.cameraDone", "ok"))
            return "the Promise of the camera command did not settle as fulfilled";
        // A value out of range is refused at once, in the page: its Promise rejects and the scene is left as it was.
        static_cast<void>(window.evaluate("globalThis.refusal = 'pending'; webFront.cppFunction('scene.camera')(0.9, 0.5, 1e9).then(() => { globalThis.refusal "
                                          "= 'accepted'; }, () => { globalThis.refusal = 'rejected'; })",
                                          2s));
        if (!waitFor("globalThis.refusal", "rejected"))
            return "a command with a value out of range was not rejected";
        if (controls.snapshot().first.camera.distance != 7)
            return "a refused command changed the scene";
        // A drag below the controls, where the panel is the gesture's, orbits the camera by the same command.
        const HWND sink   = renderWindow(window);
        const auto height = window.evaluate("String(innerHeight)", 2s);
        if (sink == nullptr || !height)
            return "the web view has no render window to receive a drag";
        const auto scale = window.environment().scale;
        drag(window,
             sink,
             static_cast<int>((std::stod(*height) - 40) * scale),
             {static_cast<int>(100 * scale), static_cast<int>(150 * scale), static_cast<int>(200 * scale)});
        if (!pumpUntil(window, [&] { return std::fabs(controls.snapshot().first.camera.azimuth - (0.6 - 1.0)) < 0.05; }))
            return "a drag over the scene did not orbit the camera: azimuth " + std::to_string(controls.snapshot().first.camera.azimuth);
        return {};
    });
    return outcome;
}

#endif


// --- The transparent overlay (#927) -------------------------------------------------------------------------------------------------------

gfx::AttachOptions overlayAttach() {
    return {
        .capabilities = {.preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}, .fallbacks = {}},
        .url          = webfront::testdriver::unservedPage,
        .proofs       = {},
        .listener     = {}
    };
}

/// A page whose one control, at (10, 10) and 40 wide, is the colour `body` is not.
std::string probeWith(const std::string& background) {
    return "<!doctype html><html style='background:" + background + "'><body style='margin:0;background:" + background
           + "'><button id='go' "
             "style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;background:#e01010'></button></body></html>";
}

/// A shown overlay window, or a skip where the desktop cannot be read from this process (a session with no display).
std::shared_ptr<win32::Window> overlayWindow(bool opaque = false, std::uint32_t background = 0x000000) {
    win32::Options options;
    options.background = background;
    options.layout     = win32::Layout::overlay;
    options.opaquePage = opaque;
    auto window        = win32::Window::create(std::move(options));
    settle(*window);
    return window;
}

/// The measure itself could not be made: a skip with the sentence it gave, never a pass.
std::string measureOrSkip(const std::expected<win32::Window::OverlayProof, std::string>& proof) {
    if (proof)
        return {};
    if (proof.error().find("cannot be measured") != std::string::npos)
        throw Skip{proof.error()};
    return proof.error();
}

/// Before any proof nothing is offered; qualified, the overlay is offered and the panel is not; refused, the offer carries the measure.
int overlayQualify() {
    needBackend();
    auto       window = overlayWindow(false, 0x604020);
    const auto before = window->offer();
    require(!before.supportsGraphics() && !before.unavailable.empty(), "the overlay was offered before any proof");
    // What a user sees of the measure away from the points it reads (#1171): another thread watches a pixel of the middle of
    // the window meanwhile.
    std::atomic<bool> measuring{true};
    bool              testColourSeen = false;
    std::thread       watcher{[&] {
        const win32::DpiScope dpi;
        RECT                  area{};
        GetClientRect(window->nativeWindow(), &area);
        POINT middle{area.right / 2, area.bottom / 3};
        ClientToScreen(window->nativeWindow(), &middle);
        const auto screen = GetDC(nullptr);
        while (screen && measuring) {
            const auto pixel = GetPixel(screen, middle.x, middle.y);
            testColourSeen   = testColourSeen || pixel == RGB(0x20, 0x40, 0xC0) || pixel == RGB(0x20, 0xC0, 0x40);
            std::this_thread::sleep_for(5ms);
        }
        if (screen)
            ReleaseDC(nullptr, screen);
    }};
    const auto        proof = window->qualifyOverlay();
    measuring               = false;
    watcher.join();
    const auto why = measureOrSkip(proof);
    require(why.empty(), "the overlay did not qualify with the transparent default of WebView2: " + why);
    require(!testColourSeen, "a colour of the measure showed in the middle of the window");
    window->pumpFor(300ms);
    RECT client{};
    GetClientRect(window->nativeWindow(), &client);
    const auto after = window->colourAt(client.right / 2, client.bottom / 3, true);
    require(after == std::optional<std::uint32_t>{0x604020}, "the window does not show its background after the measure");
    std::cout << "qualified: scene " << std::hex << proof->sceneAlone << " through " << proof->sceneThrough << ", control " << proof->controlAlone << " -> "
              << proof->controlOver << std::dec << ", read in " << proof->reading.count() << " ms\n";
    // The measure waits for the pixels, not for fixed times, which took 3.2 s on any machine (#1183). The quicker of two, so that
    // a runner that is slow for a moment does not count.
    const auto again = window->qualifyOverlay();
    require(again.has_value(), "the overlay did not qualify again: " + (again ? std::string{} : again.error()));
    const auto quicker = std::min(proof->reading, again->reading);
    std::cout << "read again in " << again->reading.count() << " ms\n";
    require(quicker > 0ms && quicker < 3000ms, "the measure took " + std::to_string(quicker.count()) + " ms, twice");
    require(proof->transparent && proof->controlDrawn && proof->pageOwnsInput, "an incomplete proof was accepted");
    const auto offer = window->offer();
    require(offer.provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}), "the qualified overlay is not offered");
    require(!offer.provides({gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}),
            "an overlay window offered the panel");
    require(!offer.provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}),
            "toolkit input offered over a page that covers the scene");
    // A panel window has nothing to qualify.
    auto panel = win32::Window::create({});
    require(!panel->qualifyOverlay().has_value(), "a panel window qualified an overlay");
    return 0;
}

/// An opaque page hides the scene, a page of the colour of the scene is caught by the change of scene, a page with no control is not
/// proven drawn: each refusal says why, withdraws the offer, and the strict negotiation fails with it; the explicit fallback is the panel.
int overlayRefused() {
    needBackend();
    auto window = overlayWindow(true);  // the opaque background WebView2 gives a page, which the proof must see
    {
        const auto opaque = window->qualifyOverlay();
        if (!opaque && opaque.error().find("cannot be measured") != std::string::npos)
            throw Skip{opaque.error()};
        require(!opaque.has_value(), "the opaque default background was qualified as an overlay");
        require(opaque.error().find("does not show through") != std::string::npos, "refused for another reason than the opacity: " + opaque.error());
        require(!window->offer().supportsGraphics() && window->offer().unavailable == opaque.error(), "the offer does not carry the refusal");
        require(window->overlayProof() && !window->overlayProof()->transparent, "the proof does not say that the page is not transparent");
        const auto refusal = gfx::negotiate(window->offer(),
                                            {
                                                .preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page},
                                                .fallbacks = {}
        });
        require(!refusal.has_value() && refusal.error().message().find(opaque.error()) != std::string::npos, "the refusal does not carry the proof");
        std::cout << "refused: " << opaque.error() << '\n';
    }
    // The explicit fallback is real: the panel window of the same machine is negotiated when it is declared.
    auto       panel  = win32::Window::create({});
    const auto chosen = gfx::negotiate(panel->offer(),
                                       {
                                           .preferred = {gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page},
                                           .fallbacks = {{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit}}
    });
    require(chosen.has_value(), "the explicit fallback to the panel was not negotiated");
    // A page painted with the colour of the scene matches a colour check: only a scene that changes shows it.
    const auto camouflaged = window->qualifyOverlay(probeWith("#2040c0"));
    require(!camouflaged.has_value() && camouflaged.error().find("does not show through") != std::string::npos,
            "an opaque page of the colour of the scene was qualified as an overlay");
    // A refused window attaches nothing.
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, overlayAttach());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never answered");
    require(!attached.get().has_value(), "a refused overlay attached a session");
    return 0;
}

/// The overlay of a transparent page: an opaque page of another colour and a page with no control fail the proof, and a window attached
/// under a session is not measured again.
int overlayControl() {
    needBackend();
    auto       window = overlayWindow();
    const auto why    = measureOrSkip(window->qualifyOverlay());
    require(why.empty(), "the overlay did not qualify: " + why);
    const auto hidden = window->qualifyOverlay(probeWith("#00ff00"));
    require(!hidden.has_value() && hidden.error().find("does not show through") != std::string::npos, "an opaque page was qualified as an overlay");
    require(!window->offer().supportsGraphics(), "the overlay stayed offered after a failed proof");
    const auto bare = window->qualifyOverlay("<!doctype html><html style='background:#00ff00'><body style='margin:0;background:#00ff00'></body></html>");
    require(!bare.has_value(), "an opaque page without a control was qualified as an overlay");
    require(window->qualifyOverlay().has_value(), "the overlay did not qualify again");
    // Attached, the window is not measured again, and it keeps its offer.
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, overlayAttach());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never answered");
    auto session = attached.get();
    require(session.has_value(), "the qualified overlay did not attach: " + (session ? std::string{} : session.error().message));
    require(!window->qualifyOverlay().has_value(), "the overlay was qualified under an attached session");
    require(window->offer().supportsGraphics(), "a declined qualification withdrew the overlay");
    return 0;
}

/// An accepted proof kept in the application's profile folder serves the next window without a measure, only for the configuration it was
/// made on: another page, another setting, a damaged file and a forgotten proof are measured (#1183).
int overlayRemembered() {
    needBackend();
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-overlay-remembered-" + std::to_string(GetCurrentProcessId()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);  // best effort: the browser process may still hold it
        }
    } const folder;
    std::error_code ignored;
    std::filesystem::remove_all(folder.path, ignored);  // what an earlier process of the same number left (#1295)
    const auto file = folder.path / "webfront-overlay-proof.txt";
    const auto open = [&](bool opaque = false) {
        win32::Options options;
        options.layout        = win32::Layout::overlay;
        options.opaquePage    = opaque;
        options.profileFolder = folder.path;
        auto window           = win32::Window::create(std::move(options));
        settle(*window);
        return window;
    };
    {
        const auto window = open();
        if (!window->overlayKey(""))
            throw Skip{"this machine does not describe its display adapters or its monitor: nothing can be remembered"};
        const auto first = window->qualifyOverlay();
        const auto why   = measureOrSkip(first);
        require(why.empty(), "the overlay did not qualify: " + why);
        require(!first->remembered, "a proof was remembered before any measure");
        require(std::filesystem::exists(file), "the accepted proof was not kept in the profile folder");
        std::cout << std::ifstream{file}.rdbuf();
    }
    {
        const auto window = open();
        const auto begun  = std::chrono::steady_clock::now();
        const auto kept   = window->qualifyOverlay();
        const auto took   = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begun);
        std::cout << "remembered in " << took.count() << " ms\n";
        require(kept && kept->remembered && kept->reading == 0ms, "the next window measured the same configuration again");
        require(kept->transparent && kept->controlDrawn && kept->pageOwnsInput && kept->sceneAlone != 0 && kept->controlOver != 0,
                "the remembered proof is not whole");
        require(window->overlayProof() && window->overlayProof()->remembered, "the window does not keep the remembered proof");
        require(window->offer().provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::page}),
                "a remembered overlay is not offered");
        auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, overlayAttach());
        require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never answered");
        require(attached.get().has_value(), "a remembered overlay did not attach");
    }
    {
        const auto window = open();
        // Another page has a key of its own: it is measured, refused, and the refusal leaves the proof of the default page alone.
        require(!window->qualifyOverlay(probeWith("#00ff00")).has_value(), "the proof of one page served another");
        require(!window->offer().supportsGraphics(), "a refused page left the overlay offered");
        const auto back = window->qualifyOverlay();
        require(back && back->remembered, "a refusal of another page dropped the remembered proof");
        std::ofstream{file, std::ios::binary | std::ios::app} << "x";
        const auto damaged = window->qualifyOverlay();
        require(damaged && !damaged->remembered, "a damaged file was taken as a proof");
        require(window->qualifyOverlay()->remembered, "the new measure was not kept");
        window->forgetOverlayProof();
        require(!std::filesystem::exists(file), "a forgotten proof is still there");
        require(window->offer().supportsGraphics(), "forgetting the kept proof withdrew what this window proved");
        const auto measured = window->qualifyOverlay();
        require(measured && !measured->remembered, "a forgotten proof was used");
    }
    const auto opaque = open(true);
    require(!opaque->qualifyOverlay().has_value(), "the proof of a transparent page served an opaque one");
    return 0;
}

/// The page above the scene is usable: a click on its control, a key typed in its field and the pointer over a transparent area all go to
/// it, the scene shows through and the page covers the whole window.
int overlayInput() {
    needBackend();
    auto       window = overlayWindow();
    const auto why    = measureOrSkip(window->qualifyOverlay());
    require(why.empty(), "the overlay did not qualify: " + why);
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, overlayAttach());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never answered");
    auto outcome = attached.get();
    require(outcome.has_value(), "the attachment failed: " + (outcome ? std::string{} : outcome.error().message));
    auto  html = window->mountHtml("<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
                                   "<button id='go' style='position:absolute;left:10px;top:10px;width:80px;height:40px'>go</button>"
                                   "<input id='box' style='position:absolute;left:10px;top:70px;width:120px'>"
                                   "<script>window.clicks=0;window.moves=0;window.wheels=0;document.getElementById('go').onclick=()=>{window.clicks++};"
                                   "addEventListener('mousemove',()=>{window.moves++});addEventListener('wheel',()=>{window.wheels++});</script></body>");
    auto& view = static_cast<win32::detail::View&>(*html);
    awaitPage(*window, view);
    const auto bounds = window->panelRect();
    const auto scene  = window->scenePixels();
    require(bounds.right - bounds.left == scene.first && bounds.bottom - bounds.top == scene.second, "the page does not cover the scene");
    const auto scale = window->environment().scale;
    HWND       top   = window->nativeWindow();
    const auto post  = [&](UINT message, WPARAM wParam, int x, int y) {
        PostMessageW(top, message, wParam, MAKELPARAM(x, y));
        window->pumpFor(120ms);
    };
    // Over a transparent area first: the page sees the pointer, not the scene.
    post(WM_MOUSEMOVE, 0, static_cast<int>(400 * scale), static_cast<int>(300 * scale));
    const auto moves = counted(*window, view, "moves");
    require(moves != "0" && moves != "no answer", "the page did not see the pointer over a transparent area: " + moves);
    // A click on the control.
    const auto x = static_cast<int>(50 * scale), y = static_cast<int>(30 * scale);
    post(WM_MOUSEMOVE, 0, x, y);
    post(WM_LBUTTONDOWN, MK_LBUTTON, x, y);
    post(WM_LBUTTONUP, 0, x, y);
    const auto clicks = counted(*window, view, "clicks");
    require(clicks == "1", "the click did not reach the control: " + clicks);
    // Another one while the processes of the page get no processor time: it comes late, after the scripts sent behind it (#1295).
    static_cast<void>(view.evaluate("window.clicks=0", 5s));
    {
        HeldPage held;
        require(held.complete(), "the processes of the page could not be held");
        post(WM_LBUTTONDOWN, MK_LBUTTON, x, y);
        post(WM_LBUTTONUP, 0, x, y);
        held.resumeAfter(400ms);
        const auto late = counted(*window, view, "clicks");
        // Asked afterwards: a script sent to check it before the reading would take the place of the reading in front of the click.
        require(held.resumed(), "the page answered while its processes were to be held");
        require(late == "1", "the click sent to a held page did not reach the control: " + late);
    }
    // A wheel turn over the page.
    POINT screen{static_cast<int>(400 * scale), static_cast<int>(300 * scale)};
    ClientToScreen(top, &screen);
    PostMessageW(top, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(screen.x, screen.y));
    const auto wheels = counted(*window, view, "wheels");
    require(wheels != "0" && wheels != "no answer", "the wheel did not reach the page: " + wheels);
    // A key typed in the field once it has the focus.
    post(WM_LBUTTONDOWN, MK_LBUTTON, static_cast<int>(50 * scale), static_cast<int>(80 * scale));
    post(WM_LBUTTONUP, 0, static_cast<int>(50 * scale), static_cast<int>(80 * scale));
    static_cast<void>(view.evaluate("document.getElementById('box').focus()", 2s));
    window->pumpFor(200ms);
    for (const char key : std::string("ab")) {
        INPUT keys[2]{};
        keys[0].type        = INPUT_KEYBOARD;
        keys[0].ki          = {0, static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(std::toupper(key)), MAPVK_VK_TO_VSC)), KEYEVENTF_SCANCODE, 0, 0};
        keys[1]             = keys[0];
        keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        SetForegroundWindow(top);
        SendInput(2, keys, sizeof(INPUT));
        window->pumpFor(150ms);
    }
    const auto typed = view.evaluate("document.getElementById('box').value", 2s);
    // Keys depend on this process owning the foreground: reported, not asserted, where Windows refused it.
    std::cout << "typed: " << typed.value_or("no answer") << '\n';
    return 0;
}

#if defined(WEBFRONT_VULKAN_ENGINE)
/// A real Vulkan engine under a transparent HUD: the scene is on the screen behind the page, a control of the page is usable, frames keep
/// completing while the page's script blocks, and the same engine in the panel layout is the reference.
struct HudRun {
    double                    rate{0};       ///< Images finished per second, over the four or more that the run waits for.
    std::chrono::milliseconds longest{0};    ///< The longest wait for one of them.
    std::uint32_t             duringBlock{0};
    std::string               stopped;       ///< When no image was finished during the block: how long it was, and when the next one came.
    std::string               clicks;
    std::chrono::milliseconds clickTime{0};  ///< Until the page counted the click.
    std::string               clickFate;     ///< When the click was not counted: what the page received.
    std::uint32_t             scene{0};      ///< What the desktop shows at a point of the sky of the scene, whose colour never changes.
    std::uint32_t             expected{0};   ///< What the scene has there.
    std::string               coveredBy;     ///< Whose pixel `scene` is when it is not of this window.
};

/// What the desktop shows at a point of the client area is `top` when this is empty, else the class and title of the window over it.
std::string coveredBy(HWND top, int x, int y) {
    POINT at{x, y};
    ClientToScreen(top, &at);
    const auto hit  = WindowFromPoint(at);
    const auto root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    if (root == top)
        return {};
    char name[128]{}, title[128]{};
    if (root) {
        GetClassNameA(root, name, sizeof name);
        GetWindowTextA(root, title, sizeof title);
    }
    return root ? "a window of class " + std::string{name} + ", titled '" + title + "'" : std::string{"nothing: the point is off the screen"};
}

HudRun hudRun(bool overlay, bool animated) {
    needBackend();
    win32::Options options;
    if (overlay) {
        options.layout = win32::Layout::overlay;
    } else {
        options.width += options.panelWidth;  // the same scene size in both layouts
    }
    auto window = win32::Window::create(std::move(options));
    settle(*window);
    if (overlay) {
        const auto why = measureOrSkip(window->qualifyOverlay());
        require(why.empty(), "the overlay did not qualify: " + why);
    }
    auto engine   = makeEngine();
    auto attached = gfx::attachDesktop(window->interfaceLoop().executor(), window, overlay ? overlayAttach() : attachOptions());
    require(pumpUntil(*window, [&] { return attached.wait_for(0s) == std::future_status::ready; }), "the attachment never completed");
    auto outcome = attached.get();
    require(outcome.has_value(), "the attachment failed: " + (outcome ? std::string{} : outcome.error().message));
    auto session = std::move(*outcome);
    require(pumpUntil(*window, [&] { return session.surface().snapshot().presentable(); }), "the surface never became presentable");
    std::string hud = "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
                      "<button id='go' style='position:absolute;left:10px;top:10px;width:80px;height:40px'>go</button>"
                      "<div id='tick' style='position:absolute;right:60px;top:10px;color:#fff;font:20px monospace'>0</div>"
                      "<script>window.clicks=0;window.ticks=0;document.getElementById('go').onclick=()=>{window.clicks++};window.received=[];"
                      "for(const name of ['mousemove','mousedown','mouseup','click','mouseleave'])document.documentElement.addEventListener(name,"
                      "event=>window.received.push(name+' at '+Math.round(event.clientX)+','+Math.round(event.clientY)),true);";
    if (animated)
        hud += "(function t(){window.ticks++;document.getElementById('tick').textContent=window.ticks;"
               "document.getElementById('tick').style.transform='translateX('+(window.ticks%50)+'px)';requestAnimationFrame(t)})();";
    hud       += "</script></body>";
    auto  html = window->mountHtml(hud);
    auto& view = static_cast<win32::detail::View&>(*html);
    awaitPage(*window, view);
    nativerender::Controls           controls{nativerender::Settings{.load = 2}};
    nativerender::Presenter::Options presenting;
    presenting.frameInterval = std::chrono::microseconds{16667};
    nativerender::Presenter presenter{session.surface(), *engine, controls, presenting};
    presenter.start();
    HudRun result;
    // Tests that do not hold the lock of the window tests open windows meanwhile, and one of them came over the point read below (#1295).
    SetWindowPos(window->nativeWindow(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    window->pumpFor(1500ms);
    const auto scale = window->environment().scale;
    HWND       top   = window->nativeWindow();
    // A click on the control, as the window receives it.
    const auto bx = static_cast<int>((overlay ? 50 : window->panelRect().left / scale + 50) * scale), by = static_cast<int>(30 * scale);
    if (overlay) {
        PostMessageW(top, WM_MOUSEMOVE, 0, MAKELPARAM(bx, by));
        PostMessageW(top, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(bx, by));
        PostMessageW(top, WM_LBUTTONUP, 0, MAKELPARAM(bx, by));
    } else {
        click(*window, bx - window->panelRect().left, by);
    }
    const auto asked = std::chrono::steady_clock::now();
    result.clicks    = counted(*window, view, "clicks");
    result.clickTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - asked);
    if (overlay && result.clicks != "1") {
        const auto above = coveredBy(top, bx, by);
        result.clickFate = ", the page received [" + view.evaluate("window.received.join('; ')", 5s).value_or("no answer") + "]"
                           + (above.empty() ? "" : ", the desktop shows over the control " + above);
    }
    // The engine presents with the page mounted: four images accepted by the swapchain from here on, and four finished. A CPU that draws the
    // scene in place of a GPU takes up to 4.2 s for one beside other tests (#1295), so their rate is told and not judged. It still presented two
    // images at least in each of 96 blocks of 4 s (#1115): the script blocks for that long, or for as long as four images if they are slower still.
    const auto accepted = engine->presentedFrames(), finished = engine->completedFrames();
    const auto since = std::chrono::steady_clock::now();
    auto       last  = since;
    auto       seen  = finished;
    require(pumpUntil(
                *window,
                [&] {
                    if (const auto done = engine->completedFrames(); done != seen) {
                        const auto now = std::chrono::steady_clock::now();
                        result.longest = std::max(result.longest, std::chrono::duration_cast<std::chrono::milliseconds>(now - last));
                        last           = now;
                        seen           = done;
                    }
                    return seen >= finished + 4 && engine->presentedFrames() >= accepted + 4;
                },
                11s),
            "the engine hardly presents: " + std::to_string(engine->presentedFrames() - accepted) + " images accepted, "
                + std::to_string(engine->completedFrames() - finished) + " finished");
    result.rate      = static_cast<double>(seen - finished) / std::chrono::duration<double>(last - since).count();
    const auto block = std::max(4000ms, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since));
    // The page's script blocks for a while: the engine keeps presenting, which a composited page does not hold up.
    const auto blocked = engine->completedFrames(), queued = engine->presentedFrames();
    const auto begun    = std::chrono::steady_clock::now();
    const auto answer   = view.evaluate("(function(){const end=performance.now()+" + std::to_string(block.count())
                                            + ";while(performance.now()<end){}return 1})()",
                                        block + 5s);
    const auto returned = std::chrono::steady_clock::now();
    result.duringBlock  = static_cast<std::uint32_t>(engine->completedFrames() - blocked);
    if (overlay && result.duringBlock == 0) {
        // The run fails already. An image that comes now was a slow one; none at all tells an engine that stopped (#1295).
        const auto milliseconds = [](auto time) { return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(time).count()) + " ms"; };
        const auto meanwhile    = engine->presentedFrames() - queued;
        const bool came         = pumpUntil(*window, [&] { return engine->completedFrames() != blocked; }, 10s);
        const auto waited       = std::chrono::steady_clock::now() - returned;
        result.stopped = "the script blocked for " + milliseconds(returned - begun) + " of the " + milliseconds(block) + " asked and answered "
                         + answer.value_or("nothing") + ", " + std::to_string(seen - finished) + " images were finished in the " + milliseconds(last - since)
                         + " before, the last one " + milliseconds(begun - last) + " before the block, " + std::to_string(meanwhile)
                         + " were accepted during it, and " + (came ? "the next one was finished " : "none was finished ") + milliseconds(waited) + " after it";
    }
    if (overlay) {
        // The scene is on the screen, behind the page: at a point of the sky, where the ball never passes and the page has nothing.
        RECT client{};
        GetClientRect(top, &client);
        const int  x = static_cast<int>(60 * scale), y = static_cast<int>(200 * scale);
        const auto sky   = boing::pixel(boing::sceneAt(0.F, false, client.right, client.bottom, 1), x, y);
        result.expected  = ((sky & 0xFFU) << 16) | (sky & 0xFF00U) | ((sky >> 16) & 0xFFU);
        result.scene     = window->colourAt(x, y, true).value_or(0);
        result.coveredBy = coveredBy(top, x, y);
    }
    presenter.stop();
    engine->retire();
    return result;
}

/// The common regression page (#999): posted mouse messages and `SendInput` keys, to the panel's page or through the overlay's relay.
int inputRegression(bool over, bool regions = false, bool byHand = false) {
    needBackend();
    std::shared_ptr<win32::Window> window;
    if (over) {
        window         = overlayWindow();
        const auto why = measureOrSkip(window->qualifyOverlay());
        require(why.empty(), "the overlay did not qualify: " + why);
    } else {
        window = win32::Window::create();
        settle(*window);
    }
    auto  html = window->mountHtml(inputregression::page(over));
    auto& view = static_cast<win32::detail::View&>(*html);
    awaitPage(*window, view);
    window->pumpFor(500ms);
    if (byHand) {
        inputregression::Desktop hand;
        hand.evaluate          = [&](const std::string& expression) { return view.evaluate(expression, 5s); };
        hand.pump              = [&](std::chrono::milliseconds time) { window->pumpFor(time); };
        auto             queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter router{queue};
        if (regions) {
            inputregression::publishHole(router, hand);
            window->routeInputs({.router = &router, .synchronize = {}});
        }
        const int code = inputregression::byHand(hand, [&] { return queue->drain(); }, [&] { return window->closed(); });
        window->routeInputs({});
        return code;
    }

    const auto scale = window->environment().scale;
    const HWND top   = window->nativeWindow();
    const HWND sink  = over ? top : renderWindow(*window);
    require(sink != nullptr, "the web view has no render window to receive events");
    // Over the scene, the window follows the pointer itself: with the real one elsewhere, Windows answers each posted move with WM_MOUSELEAVE,
    // which ends the page's drags. It stays above the scene meanwhile, then goes back.
    struct Pointer {
        POINT before{};
        bool  moved{false};
        explicit Pointer(HWND window, double scale) {
            POINT                 inside{static_cast<LONG>(392 * scale), static_cast<LONG>(269 * scale)};
            const win32::DpiScope dpiScope;
            moved = GetCursorPos(&before) && ClientToScreen(window, &inside) && SetCursorPos(inside.x, inside.y);
        }
        Pointer(const Pointer&)            = delete;
        Pointer& operator=(const Pointer&) = delete;
        ~Pointer() {
            const win32::DpiScope dpiScope;
            if (moved)
                SetCursorPos(before.x, before.y);
        }
    };
    std::optional<Pointer> held;
    if (over)
        held.emplace(top, scale);
    const auto at   = [&](double x, double y) { return MAKELPARAM(static_cast<int>(x * scale), static_cast<int>(y * scale)); };
    const auto post = [&](UINT message, WPARAM wParam, double x, double y) {
        PostMessageW(sink, message, wParam, at(x, y));
        window->pumpFor(60ms);
    };
    const auto stroke = [&](WORD key, DWORD flags) {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki   = {key, static_cast<WORD>(MapVirtualKeyW(key, MAPVK_VK_TO_VSC)), flags, 0, 0};
        SetForegroundWindow(top);
        SendInput(1, &input, sizeof(INPUT));
        window->pumpFor(40ms);
    };
    const auto tap = [&](WORD key, DWORD flags = 0) {
        stroke(key, flags);
        stroke(key, flags | KEYEVENTF_KEYUP);
        window->pumpFor(80ms);
    };

    inputregression::Desktop desktop;
    desktop.keysNeedTheForeground = true;
    desktop.evaluate              = [&](const std::string& expression) { return view.evaluate(expression, 5s); };
    desktop.pump                  = [&](std::chrono::milliseconds time) { window->pumpFor(time); };
    desktop.click                 = [&](double x, double y) {
        post(WM_MOUSEMOVE, 0, x, y);
        post(WM_LBUTTONDOWN, MK_LBUTTON, x, y);
        post(WM_LBUTTONUP, 0, x, y);
    };
    desktop.drag = [&](double x, double y, double toX, double toY) {
        post(WM_MOUSEMOVE, 0, x, y);
        post(WM_LBUTTONDOWN, MK_LBUTTON, x, y);
        for (int step = 1; step <= 4; ++step)
            post(WM_MOUSEMOVE, MK_LBUTTON, x + (toX - x) * step / 4, y + (toY - y) * step / 4);
        post(WM_LBUTTONUP, 0, toX, toY);
    };
    desktop.wheelDown = [&](double x, double y) {
        // The wheel carries screen coordinates.
        POINT screen{static_cast<LONG>(x * scale), static_cast<LONG>(y * scale)};
        ClientToScreen(sink, &screen);
        for (int notch = 0; notch < 3; ++notch) {
            PostMessageW(sink, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), MAKELPARAM(screen.x, screen.y));
            window->pumpFor(80ms);
        }
    };
    desktop.type       = [&](char letter) { tap(static_cast<WORD>(std::toupper(letter))); };
    desktop.tab        = [&] { tap(VK_TAB); };
    desktop.arrowRight = [&] { tap(VK_RIGHT, KEYEVENTF_EXTENDEDKEY); };
    desktop.shortcut   = [&] {
        stroke(VK_CONTROL, 0);
        tap('K');
        stroke(VK_CONTROL, KEYEVENTF_KEYUP);
    };
    int failures = 0;
    if (!regions) {
        failures = inputregression::run(desktop, over ? "page routing over the scene" : "panel beside the scene");
    } else {
        require(window->offer().provides({gfx::Composition::overlay, gfx::Presentation::nativeTarget, gfx::InputRouting::regions}),
                "the qualified overlay does not offer regions");
        auto               queue = std::make_shared<gfx::SceneInputQueue>();
        gfx::InputRouter   router{queue};
        std::istringstream values{view.evaluate("String(" + inputregression::sceneHole + ")", 5s).value_or("")};
        double             width = 0, height = 0, x = 0, y = 0, w = 0, h = 0;
        values >> width >> height >> x >> y >> w >> h;
        require(width > 0 && w > 0, "the page did not say where its scene is");
        router.surface(1,
                       {
                           .bounds = {.x = 0, .y = 0, .width = width, .height = height}
        });
        router.view(1);
        gfx::RegionSet published{.view = 1, .generation = 1, .document = 1, .sequence = 1, .viewportWidth = width, .viewportHeight = height};
        published.epoch   = router.epoch();
        published.regions = {
            {.x = 0, .y = 0, .width = width, .height = height,  .kind = gfx::RegionKind::page},
            {.x = x, .y = y,     .width = w,      .height = h, .kind = gfx::RegionKind::scene}
        };
        require(router.publish(published) == gfx::RegionsVerdict::accepted, "the regions of the page were refused");
        window->routeInputs({.router = &router, .synchronize = {}});
        desktop.press = [&](double px, double py) {
            post(WM_MOUSEMOVE, 0, px, py);
            post(WM_LBUTTONDOWN, MK_LBUTTON, px, py);
        };
        // The window stops being the active one, as Windows tells it.
        desktop.interrupt = [&] { SendMessageW(top, WM_ACTIVATE, WA_INACTIVE, 0); };
        failures          = inputregression::runRegions(desktop, [&] { return queue->drain(); }, "regions over the scene");
        // Closing during a gesture ends it for the scene.
        static_cast<void>(queue->drain());
        desktop.press(100, 270);
        window->close();
        window->pumpFor(500ms);
        const auto ended = queue->drain();
        require(std::ranges::any_of(ended,
                                    [](const gfx::SceneInput& routed) {
                                        const auto* pointer = std::get_if<gfx::ScenePointer>(&routed);
                                        return pointer && pointer->event.phase == gfx::PointerPhase::cancelled;
                                    }),
                "closing the window during a gesture left it unfinished");
        window->routeInputs({});
    }
    require(failures == 0, std::to_string(failures) + " input regression scenarios failed");
    return 0;
}

int overlayHud(bool animated) {
    const auto over = hudRun(true, animated);
    std::cout << (animated ? "animated" : "static") << " HUD: overlay images/s " << over.rate << ", longest wait " << over.longest.count()
              << " ms, during a blocked script " << over.duringBlock << ", clicks " << over.clicks << " in " << over.clickTime.count() << " ms, scene pixel "
              << std::hex << over.scene << std::dec;
    // The same engine beside the page: that it presents there depends on no animation of the page, so one of the two cases runs it (#966).
    if (!animated) {
        const auto side = hudRun(false, animated);
        std::cout << " | panel images/s " << side.rate << ", longest wait " << side.longest.count() << " ms, during " << side.duringBlock << ", clicks "
                  << side.clicks;
    }
    std::cout << '\n';
    require(over.clicks == "1", "the control of the HUD was not usable over the scene: " + over.clicks + over.clickFate);
    require(over.duringBlock > 0, "the engine stopped presenting while the page's script blocked: " + over.stopped);
    require(over.coveredBy.empty(), "the pixel of the scene cannot be read, the desktop shows there " + over.coveredBy);
    require(win32::detail::sameColour(over.scene, over.expected, 24),  // the tolerance of qualifyOverlay()
            "the scene is not on the screen behind the page: " + win32::detail::hex(over.scene) + " instead of " + win32::detail::hex(over.expected));
    return 0;
}
#endif
}  // namespace

int main(int argc, char** argv) {
    if (const auto dumped = webfront::testdriver::dumpRequested(argc, argv))
        return *dumped;
    const std::string_view mode = argc == 2 || (argc == 3 && std::string_view{argv[1]} == "input-latency") ? argv[1] : "";
    try {
        std::optional<webfront::testdriver::StallWatch> watch;
        if (mode != "input-latency" && !mode.starts_with("input-by-hand"))
            watch.emplace(70s);  // CTest ends a mode at 90 s
        if (mode == "conformance")
            return conformance();
        if (mode == "frozen-browser")
            return frozenBrowser();
        if (mode == "scene")
            return scene();
        if (mode == "window-controls")
            return windowControls();
        if (mode == "resize")
            return resize();
        if (mode == "zero-size")
            return zeroSize();
        if (mode == "hide")
            return hide();
        if (mode == "scale")
            return scale();
        if (mode == "page")
            return page();
        if (mode == "controller-failure")
            return controllerFailure();
        if (mode == "replaced-session")
            return replacedSession();
        if (mode == "overlay-qualify")
            return overlayQualify();
        if (mode == "overlay-refused")
            return overlayRefused();
        if (mode == "overlay-control")
            return overlayControl();
        if (mode == "overlay-remembered")
            return overlayRemembered();
        if (mode == "overlay-input")
            return overlayInput();
#if defined(WEBFRONT_VULKAN_ENGINE)
        if (mode == "input-latency")  // a measure run by hand, never by CTest
        {
            int samples = 100;
            if (argc > 2) {
                const std::string_view count{argv[2]};
                const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), samples);
                if (error != std::errc{} || end != count.data() + count.size() || samples < 1) {
                    std::cerr << "input-latency takes a positive number of presses\n";
                    return 2;
                }
            }
            return inputlatency::run(samples);
        }
#endif
        if (mode == "input-regression")
            return inputRegression(false);
        if (mode == "input-by-hand" || mode == "input-by-hand-regions")  // docs/INPUT_DEVICE_QUALIFICATION.md
            return inputRegression(true, mode == "input-by-hand-regions", true);
        if (mode == "input-regression-regions")
            return inputRegression(true, true);
        if (mode == "input-regression-overlay")
            return inputRegression(true);
        if (mode == "absent")
            return absent();
#if defined(WEBFRONT_VULKAN_ENGINE)
        if (mode == "static-hud")
            return overlayHud(false);
        if (mode == "animated-hud")
            return overlayHud(true);
        if (mode == "present")
            return present();
        if (mode == "present-cpu")
            return present(nativerender::VulkanEngine::Shading::cpu);
        if (mode == "gpu-frame")
            return gpuFrame();
        if (mode == "display-times")
            return displayTimes();
        if (mode == "measured-modes")
            return measuredModes();
        if (mode == "swapchain")
            return swapchain();
        if (mode == "minimized-frame")
            return minimizedFrame();
        if (mode == "close-in-flight")
            return closeInFlight();
        if (mode == "target-lost")
            return targetLost();
        if (mode == "command")
            return command();
#else
        if (mode == "static-hud" || mode == "animated-hud" || mode == "present" || mode == "present-cpu" || mode == "gpu-frame" || mode == "display-times"
            || mode == "measured-modes" || mode == "swapchain" || mode == "minimized-frame" || mode == "close-in-flight" || mode == "target-lost"
            || mode == "command")
            throw Skip{"built without the Vulkan headers"};
#endif
        std::cerr << "usage: webview2_surface "
                     "conformance|frozen-browser|scene|window-controls|resize|zero-size|hide|scale|page|controller-failure|replaced-session|absent|overlay-"
                     "qualify|overlay-"
                     "refused|overlay-"
                     "control|overlay-remembered|overlay-input|input-regression|input-regression-overlay|input-regression-regions|static-hud|animated-hud|"
                     "present|present-cpu|gpu-"
                     "frame|display-times|measured-modes|swapchain|minimized-frame|"
                     "close-in-flight|target-lost|command\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "Skipped: " << skip.why << '\n';
        return 77;
    } catch (const Failure& failure) {
        std::cerr << failure.why << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
