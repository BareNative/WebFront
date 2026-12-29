// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — frontend
// Role: Windows adapter of the native rendering contract (ADR-031): a Win32 window lends a child HWND to a swapchain, beside a WebView2 controller.
// Thread: ui-loop | Alloc: unrestricted
// LLM: windowed WebView2 controller on the top-level window and a distinct child HWND for the scene; the HWND is the surface (SurfaceKind::win32Window), no
// Vulkan header

// The Windows window of the contract (#926). One top-level window, on the thread that created it (an STA thread, the interface
// thread of its loop), holds two siblings:
//  - the **scene window**, a child HWND that nothing but the engine draws into: a Vulkan (or Direct3D) swapchain is made on it;
//  - the **web view**, the windowed `ICoreWebView2Controller` of the session's view, in the column beside it.
// The scene HWND is the surface the window lends (`SurfaceKind::win32Window`). A lost target destroys it and makes another, of a new
// generation, once the engine returned its last borrow of the old one. Closing the window hides it and keeps the HWND until
// that borrow is back too (`release` destroys the HWND, on the interface thread); the window itself is destroyed with this object.
//
// Geometry follows the monitor: the windows are per-monitor DPI aware (v2; the thread has that context only while the adapter works, the host's own windows
// keep theirs), the size is the scene's client area in logical units (1/96 inch) and the scale is the DPI of the window over 96. The web view is a windowed
// WebView2: it is never over the scene (the overlay of #927 is a separate layout). A thread of the host that presents into the scene window needs
// the same awareness, which the adapter cannot give it: `DpiScope` (`Win32Dpi.hpp`).

#pragma once

#include "WebView2.hpp"

#if defined(WEBFRONT_EMBED_WEBVIEW2) && defined(_WIN32)

    #include "../components/graphics/Desktop.hpp"
    #include "../components/graphics/NativeInput.hpp"
    #include "../components/graphics/OverlayMemory.hpp"
    #include "../components/graphics/PageWindows.hpp"
    #include "../components/graphics/WindowCapture.hpp"
    #include "../ContentPolicy.hpp"
    #include "HostedWindow.hpp"
    #include "UIExecutor.hpp"
    #include "WebView2Window.hpp"
    #include "Win32Dpi.hpp"

    #include <algorithm>
    #include <array>
    #include <atomic>
    #include <chrono>
    #include <cmath>
    #include <cstdint>
    #include <cstdio>
    #include <cstdlib>
    #include <exception>
    #include <expected>
    #include <filesystem>
    #include <format>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <stdexcept>
    #include <string>
    #include <string_view>
    #include <thread>
    #include <utility>
    #include <vector>

    #include <dcomp.h>
    #include <dwmapi.h>
    #include <dxgi1_6.h>
    #include <windowsx.h>

    #pragma comment(lib, "advapi32.lib")
    #pragma comment(lib, "dwmapi.lib")

namespace webfront::frontend::win32surface {

namespace wv2 = ::webfront::frontend::detail::webview2;
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

/// @brief What this machine and this window offered, for a diagnostic.
struct Environment {
    bool        backend{false};  ///< The WebView2 runtime is installed.
    std::string runtime{};       ///< Its version, when there is one.
    std::string diagnostic{};    ///< Why there is no backend, empty when there is one.
    unsigned    dpi{96};         ///< The DPI of the window now.
    double      scale{1};        ///< `dpi / 96`.
    int         refreshHz{0};    ///< The refresh rate of the monitor the window is on, 0 when unknown.
    bool        visible{false};  ///< Shown, not minimized, not cloaked (another virtual desktop).
};

/// @brief What the window keeps for a test to see that nothing is left behind.
struct Counters {
    std::atomic<std::size_t> views{0};           ///< Mounted web views not destroyed.
    std::atomic<std::size_t> surfaces{0};        ///< Announced and not released.
    std::atomic<std::size_t> released{0};        ///< Releases made.
    std::atomic<std::size_t> releasedTwice{0};   ///< Always 0.
    std::atomic<std::size_t> releasedAbroad{0};  ///< Releases off the interface thread: always 0.
};

/// @brief How the web view sits with the scene.
enum class Layout : std::uint8_t {
    panel,    ///< The web view is a column beside the scene (adjacent viewport), a windowed WebView2.
    overlay,  ///< The web view covers the scene, with a transparent page: a WebView2 composition tree above the scene window (offered only once
              ///< `qualifyOverlay()` measured it).
    page,     ///< The web view alone, with no scene: what a second window of the application's pages is made with. It offers no surface.
};

struct Options {
    std::wstring title{L"WebFront native rendering"};
    int          width{1100};      ///< Of the scene, in logical units: the window adds the panel beside it.
    int          height{640};
    int          panelWidth{360};  ///< The web view's width beside the scene, in logical units.
    /// Not empty: the window offers no surface and says this, as a host that cannot present (a conformance fixture, or a policy).
    std::string refuseSurface{};
    /// Behave as a machine without the WebView2 runtime: the offer is empty and says so. For tests of the diagnostic.
    bool   withoutBackend{false};
    Layout layout{Layout::panel};
    /// 0xRRGGBB of the window where neither the scene nor the page has drawn: before the first frame, and around the two small
    /// squares `qualifyOverlay()` measures. An application gives the background of its page.
    std::uint32_t background{0x000000};
    /// Set: the title bar is dark (true) or light (false), and the views report it as `prefers-color-scheme`. Empty: the title bar
    /// is light and the views follow the session, as Windows and WebView2 do by themselves.
    std::optional<bool> darkTheme{};
    /// Overlay only: leave the page with the opaque background WebView2 gives it, so that the measure of `qualifyOverlay()` can be seen to
    /// refuse a page that hides the scene. Never for an application.
    bool opaquePage{false};
    /// The folder of the web views' profile; empty: a folder of its own, made and removed with the window. A folder the runtime cannot
    /// use makes the view fail (its `failure()` says why) and leaves the scene working: what a test of that failure gives.
    /// Overlay: a folder given here also remembers the proof of `qualifyOverlay()` from one start to the next.
    std::filesystem::path profileFolder{};
    /// The rules every navigation of the view obeys; the application's own origin is the one of the view's URL.
    ContentPolicy contentPolicy{};
};

namespace detail {

inline constexpr UINT     messageDrain = WM_APP + 0x5A1;  ///< The interface loop has work.
inline constexpr UINT     messageTick  = WM_APP + 0x5A2;  ///< Look again at the window's size and visibility.
inline constexpr UINT_PTR settleTimer  = 0x5A3;           ///< Second windows that closed under a menu are still to be destroyed.

inline constexpr wchar_t windowClass[] = L"WebFrontSurfaceWindow";
inline constexpr wchar_t sceneClass[]  = L"WebFrontSurfaceScene";

inline std::string runtimeVersion(std::string& why) {
    LPWSTR      raw    = nullptr;
    const auto  result = GetAvailableCoreWebView2BrowserVersionString(nullptr, &raw);
    std::string found;
    if (SUCCEEDED(result) && raw) {
        found = wv2::utf8(raw);
        CoTaskMemFree(raw);
    } else {
        why = "the WebView2 runtime is not installed on this machine (Evergreen runtime)";
    }
    return found;
}

/// Decodes a JSON string literal as ExecuteScript returns it; any other value stays as JSON text.
inline std::string decodeJson(std::wstring_view json) {
    const auto text = wv2::utf8(json);
    if (text.size() < 2 || text.front() != '"' || text.back() != '"')
        return text;
    std::string out;
    for (std::size_t at = 1; at + 1 < text.size(); ++at) {
        if (text[at] != '\\' || at + 2 >= text.size()) {
            out.push_back(text[at]);
            continue;
        }
        switch (text[++at]) {
            case 'n':
                out.push_back('\n');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 'u': {
                if (at + 4 < text.size()) {
                    const auto code = static_cast<unsigned>(std::stoul(text.substr(at + 1, 4), nullptr, 16));
                    if (code < 0x80)
                        out.push_back(static_cast<char>(code));
                    else
                        out.push_back('?');
                    at += 4;
                }
                break;
            }
            default:
                out.push_back(text[at]);
        }
    }
    return out;
}

class View;

}  // namespace detail

/// @brief The Win32 window of the contract: a scene HWND for the swapchain, and the web view of the session, side by side.
class Window final : public graphics::DesktopContainer, public std::enable_shared_from_this<Window> {
public:
    /// Builds the window, hidden. Throws std::runtime_error with the reason when this thread cannot host it (it already uses MTA COM,
    /// or Windows refuses the window); a machine without the WebView2 runtime still gets a window, whose offer says so.
    [[nodiscard]] static std::shared_ptr<Window> create(Options options = {}) {
        return std::shared_ptr<Window>(new Window(std::move(options)));
    }
    /// The container to give a session when the window cannot be made: it offers nothing, with the reason.
    [[nodiscard]] static std::shared_ptr<graphics::SurfaceContainer> orUnavailable(Options options = {});

    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    ~Window() override {
        destroy();
    }

    graphics::Offer offer() override {
        if (!settings.refuseSurface.empty())
            return graphics::Offer::none(settings.refuseSurface);
        if (closedFlag)
            return graphics::Offer::none("the window is closed");
        if (!backendWhy.empty())
            return graphics::Offer::none(backendWhy);
        if (qualifying)
            return graphics::Offer::none("the overlay is being qualified: attach again when it has finished");
        if (settings.layout == Layout::page)
            return graphics::Offer::none("a window of a page alone has no scene");
        graphics::Offer result;
        if (settings.layout == Layout::overlay) {
            if (!overlayProven)
                return graphics::Offer::none(overlayWhy);
            // The page covers the scene, so it receives the inputs and relays the scene's actions.
            result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::page});
            // With regions the window chooses who receives each gesture; without a router, the page keeps them all.
            result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::regions});
            return result;
        }
        result.configurations.push_back({graphics::Composition::adjacentViewport, graphics::Presentation::nativeTarget, graphics::InputRouting::toolkit});
        return result;
    }

    /// The mouse is routed by the overlay; touch and pen are relayed by the same path but no device was verified.
    graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        using graphics::InputSupport;
        if (settings.layout != Layout::overlay || !overlayProven)
            return {};
        if (routing == graphics::InputRouting::regions)
            return {.mouse = InputSupport::routed, .touch = InputSupport::unverified, .pen = InputSupport::unverified};
        if (routing == graphics::InputRouting::page)
            return {.mouse = InputSupport::pageOnly, .touch = InputSupport::unverified, .pen = InputSupport::unverified};
        return {};
    }
    /// Interface thread, overlay only. From now on, a gesture that starts outside the regions of `routed`'s router goes to the
    /// router's scene instead of the page; an empty `routed` gives the page everything again. The keyboard stays the page's.
    void routeInputs(graphics::RoutedInput routed) {
        releaseInputs(graphics::ReleaseCause::detached);
        input = overlayProven && !closedFlag ? std::move(routed) : graphics::RoutedInput{};
    }

    /// What a measured overlay showed: the pixels of the desktop as Windows composed them, with the web view hidden and shown.
    struct OverlayProof {
        std::uint32_t sceneAlone{0};                  ///< Where the page is transparent, the web view hidden: the scene (0xRRGGBB).
        std::uint32_t sceneThrough{0};                ///< The same place with the web view shown: the scene again, if the page is transparent.
        std::uint32_t controlAlone{0};                ///< Under the control of the page, the web view hidden.
        std::uint32_t controlOver{0};                 ///< The same place with the web view shown: the control.
        bool          transparent{false};             ///< The scene shows through the page, and follows when it changes.
        bool          controlDrawn{false};            ///< The control is drawn over the scene, in a colour that does not change with it.
        bool          pageOwnsInput{false};           ///< The window gives the page, not the scene, a point over a transparent area and one over the control.
        std::chrono::milliseconds reading{0};         ///< How long the pixels of an accepted proof took to read, once its page was loaded.
        bool                      remembered{false};  ///< Taken back from the profile folder, where an earlier start measured it: nothing was read this time.
    };
    /// Qualifies the overlay layout on this machine: shows a scene of a known colour in the scene window, mounts a transparent page with
    /// one opaque control over it, reads the pixels Windows composed (the desktop, in this process, no permission) with the web view hidden
    /// and shown, then again after the scene changed colour. `overlay` is offered only if the scene shows through and follows, the control
    /// stays what it was over it, and the window gives the pointer to the page. On the interface thread, with the window shown and no
    /// session attached; the window is made topmost for the measure. A machine whose desktop cannot be read (a locked screen, a session
    /// with no display) refuses with the sentence that says the measure could not be made. The outcome stays in `overlayProof()`.
    /// The user sees little of it: the window keeps `Options::background`, apart from a small square of the scene's test colours
    /// at each of the two points read and the control of the page.
    /// With `Options::profileFolder`, an accepted proof is kept there and a later call takes it back without measuring, nor showing anything,
    /// as long as nothing it depends on changed: the WebView2 runtime and its command line, the build of Windows, the display adapters and their
    /// drivers, the scale, the colours and the HDR of the monitor, a remote session, the high contrast, the page of the proof. A refusal is
    /// never kept.
    /// `probePage` replaces the page of the proof: its control covers the point (30, 30) in logical units, as one at (10, 10),
    /// 40 wide, does.
    std::expected<OverlayProof, std::string>         qualifyOverlay(std::string probePage = {});
    [[nodiscard]] const std::optional<OverlayProof>& overlayProof() const noexcept {
        return overlayResult;
    }
    /// Removes the proof kept in `Options::profileFolder`: the next `qualifyOverlay()` measures, whatever has not changed. For a user who
    /// reports that the page hides the scene. What this window offers stays as it is.
    void forgetOverlayProof() const {
        if (const auto memory = overlayMemory())
            static_cast<void>(memory->forget());
    }
    /// All that an accepted proof made with this page depends on, one line each, for a diagnostic: the proof is kept under it. Empty when part of
    /// it cannot be known (a driver without a version, a monitor DXGI does not describe): nothing is then remembered.
    [[nodiscard]] std::optional<std::string> overlayKey(std::string_view probePage) const;
    /// The colour (0xRRGGBB) the desktop shows at a point of the client area, in pixels, as Windows composed it; empty when the desktop
    /// cannot be read. With the web view shown or hidden (a test or a diagnostic of the measure).
    [[nodiscard]] std::optional<std::uint32_t> colourAt(int x, int y, bool withWebView);

    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override;
    /// Mounts a view that shows `html` (a test, a diagnostic page); it is subject to the same rules as `mountView()` for what it navigates to.
    [[nodiscard]] std::unique_ptr<graphics::MountedView> mountHtml(std::string html);

    /// Shows the window.
    void show() {
        ShowWindow(top, SW_SHOWNORMAL);
        layoutPanes();
        schedule();
    }
    /// Runs the loop until the window is closed: a program with no loop of its own ends with it, after it has given back the borrows of
    /// its engines (`Session::awaitIdle`).
    void runUntilClosed() {
        while (!closedFlag)
            pumpFor(std::chrono::milliseconds(50));
    }
    /// Handles the messages that are ready, without waiting; false when there were none.
    bool pump() {
        return pumpFor(std::chrono::milliseconds(0));
    }
    /// Handles messages for at most `within`, returning as soon as nothing is pending when `within` is zero.
    bool pumpFor(std::chrono::milliseconds within) {
        bool       any   = false;
        const auto until = std::chrono::steady_clock::now() + within;
        do {
            for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
                if (message.message == WM_QUIT) {
                    PostQuitMessage(static_cast<int>(message.wParam));  // the host's own loop is the one that ends
                    return any;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
                any = true;
            }
            tickOnce();
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
            if (left.count() <= 0)
                break;
            MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::min<long long>(left.count(), 10)), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } while (std::chrono::steady_clock::now() < until);
        return any;
    }
    /// The interface loop of this window: work scheduled on its executor runs on the thread that created the window.
    [[nodiscard]] frontend::UIExecutorHost& interfaceLoop() noexcept {
        return *uiHost;
    }
    [[nodiscard]] Environment environment() {
        Environment result;
        result.backend    = backendWhy.empty();
        result.runtime    = runtime;
        result.diagnostic = backendWhy;
        result.dpi        = dpiOfWindow();
        result.scale      = static_cast<double>(result.dpi) / 96.0;
        result.refreshHz  = refreshRate().value_or(0);
        result.visible    = shown();
        return result;
    }

    // ---- what a test, or an application that makes the window wait, drives ----

    /// The window announces no surface by itself while held: the application decides when (see `deferSurface()`).
    void holdSurface(bool hold) noexcept {
        holding = hold;
    }
    /// The window starts making its surface and completes it only at `completeSurface()`: a host whose creation is asynchronous.
    void deferSurface() {
        holding = true;
        if (!announced && !pendingTicket)
            pendingTicket = windowSurfaceRequested();
    }
    void completeSurface() noexcept {
        holding = false;
    }
    /// The geometry last published to the session, empty before the surface.
    [[nodiscard]] const std::optional<graphics::Geometry>& publishedGeometry() const noexcept {
        return published;
    }
    [[nodiscard]] bool surfaceRequested() const noexcept {
        return pendingTicket.has_value();
    }
    [[nodiscard]] bool surfaceAnnounced() const noexcept {
        return announced;
    }
    /// A surface that was being made is refused, as a host that could not create it.
    void failPendingSurface(std::string why) {
        if (pendingTicket)
            windowSurfaceFailed(std::move(why), std::exchange(pendingTicket, std::nullopt).value());
    }
    /// The target of the surface is gone (the HWND, the device, the display): engines stop, and a new HWND is made once the
    /// last borrow of the old one is returned.
    void dropTarget(std::string why) {
        announced = false;
        pendingTicket.reset();
        published.reset();
        targetWasLost = true;
        scene         = nullptr;  // the session releases the old HWND after the last borrow
        windowSurfaceLost(std::move(why));
        schedule();
    }
    /// A new session replaces the one the window served: it starts from no surface.
    [[nodiscard]] std::unique_ptr<graphics::Subscription> watch(std::weak_ptr<graphics::ContainerEvents> events) override {
        if (watched())
            windowLost();  // the session that was served loses its surface, view and proof: the window serves the new one alone
        resetAnnouncement();
        auto subscription = DesktopContainer::watch(std::move(events));
        schedule();
        return subscription;
    }
    void watchEnded() override {
        resetAnnouncement();
    }
    /// The user closes the window.
    void close() {
        if (!closedFlag && top)
            SendMessageW(top, WM_CLOSE, 0, 0);
    }
    /// Gives the scene this size, in logical units, and the window the room for it beside the panel.
    void resize(int width, int height) {
        resizeScene(width, height);
    }
    /// Makes the window cover its monitor, with no frame, or gives it back its place and size. Interface thread; nothing once the
    /// window is closed.
    void setFullscreen(bool on) {
        if (top && !closedFlag)
            static_cast<void>(control->setFullscreen(on));
    }
    /// Whether the window covers its monitor now. Interface thread.
    [[nodiscard]] bool isFullscreen() const noexcept {
        return !closedFlag && control->fullscreen();
    }
    /// The control of this window (position, size, state, title, menus), as `UI::windowControl()` gives it to its page: usable on
    /// the interface thread until the window closes.
    [[nodiscard]] WindowControlRef windowControl() const {
        return hosted->control();
    }
    [[nodiscard]] std::shared_ptr<HostedWindow> hostedWindow() override {
        return hosted;
    }
    /// The title of the window, in UTF-8 as in the other adapters. Interface thread; nothing once the window is closed.
    void setTitle(const std::string& title) {
        if (top && !closedFlag)
            SetWindowTextW(top, wv2::utf16(title).c_str());
    }
    /// The content of the window as Windows composites it, the scene and the page, without the frame. The window may be covered by
    /// another one, but it must be shown and not minimized; `within` bounds the wait for that. Interface thread; it handles messages
    /// meanwhile.
    [[nodiscard]] std::expected<graphics::WindowCapture, std::string> renderContent(std::chrono::milliseconds within = std::chrono::seconds(10));
    /// The size of the scene window, in physical pixels, as the layout gave it.
    [[nodiscard]] std::pair<int, int> scenePixels() const {
        const DpiScope dpiScope;
        RECT           area{};
        if (scene)
            GetClientRect(scene, &area);
        return {static_cast<int>(area.right - area.left), static_cast<int>(area.bottom - area.top)};
    }
    /// The scene HWND and the top-level HWND; null when there is none.
    [[nodiscard]] HWND sceneWindow() const noexcept {
        return scene;
    }
    [[nodiscard]] HWND nativeWindow() const noexcept {
        return top;
    }
    /// The panel column of the layout, in pixels of the client area: empty before the first layout.
    [[nodiscard]] RECT panelRect() const noexcept {
        return panel;
    }
    [[nodiscard]] bool closed() const noexcept {
        return closedFlag;
    }
    /// Runs `script` in the web view of the session and returns its value (a JSON string decoded, any other value as JSON text);
    /// empty on failure or on timeout. Pumps the loop meanwhile, on the interface thread.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within = std::chrono::seconds(10));
    /// True while this object lives: a view that outlives the window asks before it touches it.
    [[nodiscard]] std::shared_ptr<bool> alive() const noexcept {
        return aliveFlag;
    }
    [[nodiscard]] const std::shared_ptr<Counters>& counters() const noexcept {
        return held;
    }
    /// Recomputes the layout and the geometry after something outside the window's own messages changed (a monitor, a DPI).
    void refresh() {
        layoutPanes();
        tickOnce();
    }

private:
    friend class detail::View;
    friend class graphics::PageWindows<Window>;

    /// `owner` and `frameless` are for the window of a page alone (`besideFirst()`).
    explicit Window(Options options, HWND owner = nullptr, bool frameless = false)
        : settings(std::move(options)), uiHost(std::make_shared<frontend::UIExecutorHost>()) {
        const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (apartment == RPC_E_CHANGED_MODE)
            throw std::runtime_error("WebView2Surface: the window needs an STA thread; this thread already uses MTA COM");
        wv2::check(apartment, "STA COM initialization");
        comInitialized = true;
        // Per-monitor DPI v2 for this thread, before any window: the layout, the geometry and WebView2 then agree on pixels.
        const DpiScope dpiScope;
        if (settings.withoutBackend)
            backendWhy = "the WebView2 runtime is absent (simulated for the test)";
        else
            runtime = detail::runtimeVersion(backendWhy);
        registerClasses();
        const auto module = GetModuleHandleW(nullptr);
        top               = CreateWindowExW(0,
                                            detail::windowClass,
                                            settings.title.c_str(),
                                            (frameless ? WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX : WS_OVERLAPPEDWINDOW) | WS_CLIPCHILDREN,
                                            frameless ? 100 : CW_USEDEFAULT,
                                            frameless ? 100 : CW_USEDEFAULT,
                                            frameless ? 100 : CW_USEDEFAULT,
                                            frameless ? 100 : CW_USEDEFAULT,
                                            owner,  // the system keeps a satellite above it
                                            nullptr,
                                            module,
                                            this);
        if (!top)
            throw std::runtime_error("WebView2Surface: cannot create the window");
        // The loop: a message of the window runs the executor's jobs, posted from any thread.
        waker = std::make_shared<std::atomic<HWND>>(top);
        uiHost->attach([target = waker] {
            if (const auto handle = target->load())
                PostMessageW(handle, detail::messageDrain, 0, 0);
        });
        std::erase_if(loops, [](const auto& loop) {
            return loop.expired();
        });
        loops.push_back(uiHost);
        control             = std::make_unique<frontend::detail::win32::WindowControlWin32>(top, [this] {
            onWindowChange();
        });
        control->pageOrigin = [this] {
            return POINT{panel.left, panel.top};
        };
        control->modalPump = [] {
            const auto running = loops;  // a copy: the work may open a window
            for (const auto& loop : running)
                if (const auto host = loop.lock())
                    host->drain();
        };
        hosted = std::make_shared<HostedWindow>(uiHost->executor());
        hosted->publish(*control);
        if (settings.darkTheme) {
            const BOOL dark = *settings.darkTheme ? TRUE : FALSE;
            // DWMWA_USE_IMMERSIVE_DARK_MODE; a Windows that does not know it keeps its light title bar.
            static_cast<void>(DwmSetWindowAttribute(top, 20, &dark, sizeof dark));
        }
        resizeScene(settings.width, settings.height);
        if (settings.layout == Layout::page)
            return;  // the system places it, and no page opens a window beside it but beside the first
        center();
        pages = std::make_unique<graphics::PageWindows<Window>>(*this, hosted);
        hosted->opensPages(
            [this](HostedPage wanted) {
                pages->open(std::move(wanted));
            },
            [this](const std::string& page) {
                return pages->close(page);
            });
    }

    // What graphics::PageWindows asks of the window of a page.
    static std::shared_ptr<Window> besideFirst(Window& first, const WindowOptions& wanted) {
        Options made       = first.settings;
        made.layout        = Layout::page;
        made.title         = wv2::utf16(wanted.title);
        made.width         = wanted.width;
        made.height        = wanted.height;
        made.background    = graphics::backgroundOf(wanted).value_or(first.settings.background);
        made.profileFolder = first.profileFolder();  // one browser process for the pages of the application
        const auto result  = std::shared_ptr<Window>(new Window(std::move(made), wanted.satellite ? first.top : nullptr, wanted.frameless));
        if (wanted.satellite)
            result->ownerWindow = first.weak_from_this();
        return result;
    }
    void present() {
        if (closedFlag || !top)
            return;
        ShowWindow(top, IsIconic(top) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(top);
    }
    [[nodiscard]] WindowControl* controlOf() noexcept {
        return control.get();
    }
    static bool inModalLoop() noexcept {
        return frontend::detail::win32::modalDepth > 0;
    }
    void settleLater() noexcept {
        if (top)
            SetTimer(top, detail::settleTimer, 100, nullptr);
    }
    /// The window goes, whoever closes it: its second windows first, then what reaches its page.
    void leaveApplication() noexcept {
        if (pages)
            pages->closeAll();
        if (const auto told = std::exchange(closing, nullptr))
            told();
        hosted->retract();
    }
    /// A key pressed in the page: the item of the menu it chooses runs from the loop, not inside the event of the web view, which its
    /// handler may close. A satellite without such an item leaves the key to the menu of the first window.
    bool shortcut(UINT key) {
        auto target = shared_from_this();
        auto item   = closedFlag ? std::nullopt : control->itemOfKey(key);
        if (!item) {
            target = ownerWindow.lock();
            if (!target || target->closedFlag)
                return false;
            item = target->control->itemOfKey(key);
        }
        if (!item)
            return false;
        graphics::detail::postToInterface(target->uiHost->executor(), target->uiHost->executor().session(), [weak = std::weak_ptr<Window>{target}, id = *item] {
            if (const auto window = weak.lock(); window && !window->closedFlag)
                static_cast<void>(window->control->activate(MenuSource::application, id));
        });
        return true;
    }

    /// Places the full-screen window over the monitor it is on.
    void coverMonitor() {
        const DpiScope dpiScope;
        MONITORINFO    monitor{};
        monitor.cbSize = sizeof monitor;
        if (GetMonitorInfoW(MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST), &monitor))
            SetWindowPos(top,
                         HWND_TOP,
                         monitor.rcMonitor.left,
                         monitor.rcMonitor.top,
                         monitor.rcMonitor.right - monitor.rcMonitor.left,
                         monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }

    static void registerClasses() {
        static const bool once = [] {
            const auto  module = GetModuleHandleW(nullptr);
            WNDCLASSEXW top{};
            top.cbSize        = sizeof top;
            top.style         = CS_DBLCLKS;  // the overlay relays double clicks to the page
            top.lpfnWndProc   = &Window::topProcedure;
            top.hInstance     = module;
            top.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            top.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            top.lpszClassName = detail::windowClass;
            RegisterClassExW(&top);
            WNDCLASSEXW child{};
            child.cbSize        = sizeof child;
            child.lpfnWndProc   = &Window::sceneProcedure;
            child.hInstance     = module;
            child.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            child.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            child.lpszClassName = detail::sceneClass;
            RegisterClassExW(&child);
            return true;
        }();
        static_cast<void>(once);
    }

    static LRESULT CALLBACK topProcedure(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
        if (LRESULT result = 0; self && self->control && self->control->handleMessage(message, wParam, lParam, result))
            return result;  // nothing of the window is read after a handler of its menus
        if (self) {
            switch (message) {
                case WM_TIMER:
                    if (wParam != detail::settleTimer)
                        break;
                    KillTimer(handle, detail::settleTimer);
                    if (self->pages)
                        self->pages->settle();
                    return 0;
                case detail::messageDrain:
                    self->uiHost->drain();
                    return 0;
                case detail::messageTick:
                    self->onWindowChange();
                    return 0;
                case WM_SIZE:
                case WM_SHOWWINDOW:
                case WM_WINDOWPOSCHANGED:
                    self->onWindowChange();
                    break;
                case WM_DISPLAYCHANGE:
                    if (self->isFullscreen())
                        self->coverMonitor();
                    self->onWindowChange();
                    break;
                case WM_DPICHANGED: {
                    if (self->isFullscreen()) {  // it covers a monitor, whatever its scale is
                        self->coverMonitor();
                        self->onWindowChange();
                        return 0;
                    }
                    const auto* suggested = reinterpret_cast<const RECT*>(lParam);
                    SetWindowPos(handle,
                                 nullptr,
                                 suggested->left,
                                 suggested->top,
                                 suggested->right - suggested->left,
                                 suggested->bottom - suggested->top,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                    self->onWindowChange();
                    return 0;
                }
                case WM_MOUSEMOVE:
                case WM_LBUTTONDOWN:
                case WM_LBUTTONUP:
                case WM_LBUTTONDBLCLK:
                case WM_RBUTTONDOWN:
                case WM_RBUTTONUP:
                case WM_RBUTTONDBLCLK:
                case WM_MBUTTONDOWN:
                case WM_MBUTTONUP:
                case WM_MBUTTONDBLCLK:
                case WM_XBUTTONDOWN:
                case WM_XBUTTONUP:
                case WM_XBUTTONDBLCLK:
                case WM_MOUSEWHEEL:
                case WM_MOUSEHWHEEL:
                case WM_MOUSELEAVE:
                    if (self->mouseMessage(message, wParam, lParam))
                        return 0;
                    break;
                case WM_POINTERDOWN:
                case WM_POINTERUPDATE:
                case WM_POINTERUP:
                case WM_POINTERENTER:
                case WM_POINTERLEAVE:
                case WM_POINTERCAPTURECHANGED:
                    if (self->pointerMessage(message, wParam))
                        return 0;
                    break;
                case WM_SETCURSOR:
                    if (LOWORD(lParam) == HTCLIENT && (self->applySceneCursor() || self->applyCursor()))
                        return TRUE;
                    break;
                case WM_ERASEBKGND:
                    self->paintBackground(handle, reinterpret_cast<HDC>(wParam));
                    return 1;
                case WM_ACTIVATE:
                    if (LOWORD(wParam) == WA_INACTIVE)
                        self->releaseInputs(graphics::ReleaseCause::focusLost);
                    break;
                case WM_CAPTURECHANGED:
                    if (reinterpret_cast<HWND>(lParam) != handle)
                        self->captureTaken();
                    break;
                case WM_CLOSE:
                    self->onWindowClosing();
                    return 0;  // the window is hidden, not destroyed: the engine may still hold the scene HWND
                case WM_NCDESTROY:
                    SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
                    self->top = nullptr;
                    break;
                default:
                    break;
            }
        }
        return DefWindowProcW(handle, message, wParam, lParam);
    }
    static LRESULT CALLBACK sceneProcedure(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) {
        const auto* owner = reinterpret_cast<const Window*>(GetWindowLongPtrW(GetParent(handle), GWLP_USERDATA));
        if (message == WM_ERASEBKGND && owner) {
            owner->paintBackground(handle, reinterpret_cast<HDC>(wParam));
            return 1;
        }
        if (message == WM_PAINT) {
            // The engine draws; a paint request only has to be satisfied, or Windows asks again forever. The measure of the overlay
            // gives the window a colour to show instead of an engine, only around the points it reads.
            PAINTSTRUCT paint;
            const auto  context = BeginPaint(handle, &paint);
            if (owner && owner->probeColour) {
                const auto brush = CreateSolidBrush(*owner->probeColour);
                for (const auto& patch : owner->probePatches)
                    FillRect(context, &patch, brush);  // empty until the points are known
                DeleteObject(brush);
            }
            EndPaint(handle, &paint);
            return 0;
        }
        // Over the page, the scene window is transparent to the pointer: the page owns the input, and the top window relays it.
        if (message == WM_NCHITTEST && owner && owner->settings.layout == Layout::overlay)
            return HTTRANSPARENT;
        return DefWindowProcW(handle, message, wParam, lParam);
    }

    void paintBackground(HWND handle, HDC context) const {
        RECT area{};
        GetClientRect(handle, &area);
        const auto brush = CreateSolidBrush(RGB((settings.background >> 16) & 0xFF, (settings.background >> 8) & 0xFF, settings.background & 0xFF));
        FillRect(context, &area, brush);
        DeleteObject(brush);
    }

    [[nodiscard]] unsigned dpiOfWindow() const {
        const auto dpi = top ? GetDpiForWindow(top) : 0U;
        return dpi ? dpi : 96U;
    }
    [[nodiscard]] double scaleOfWindow() const {
        return static_cast<double>(dpiOfWindow()) / 96.0;
    }
    [[nodiscard]] bool shown() const {
        if (!top || closedFlag || !IsWindowVisible(top) || IsIconic(top))
            return false;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(top, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            return false;
        return true;
    }
    [[nodiscard]] std::optional<int> refreshRate() const {
        if (!top)
            return std::nullopt;
        MONITORINFOEXW info{};
        info.cbSize = sizeof info;
        if (const auto monitor = MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST); monitor && GetMonitorInfoW(monitor, &info)) {
            DEVMODEW mode{};
            mode.dmSize = sizeof mode;
            if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
                return static_cast<int>(mode.dmDisplayFrequency);
        }
        return std::nullopt;
    }

    void center() {
        const DpiScope dpiScope;
        RECT           outer{};
        GetWindowRect(top, &outer);
        const auto  monitor = MonitorFromWindow(top, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        if (monitor && GetMonitorInfoW(monitor, &info))
            SetWindowPos(top,
                         nullptr,
                         info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - (outer.right - outer.left)) / 2,
                         info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - (outer.bottom - outer.top)) / 2,
                         0,
                         0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    [[nodiscard]] int panelPixels() const {
        if (settings.layout != Layout::panel)
            return 0;  // the page covers the scene, or is alone: no column
        return static_cast<int>(std::lround(static_cast<double>(settings.panelWidth) * scaleOfWindow()));
    }
    void resizeScene(int width, int height) {
        setFullscreen(false);  // a size of its own is not that of the monitor
        const DpiScope dpiScope;
        const auto     scale = scaleOfWindow();
        RECT           wanted{0, 0, static_cast<LONG>(std::lround(width * scale)) + panelPixels(), static_cast<LONG>(std::lround(height * scale))};
        AdjustWindowRectExForDpi(&wanted,
                                 static_cast<DWORD>(GetWindowLongPtrW(top, GWL_STYLE)),
                                 GetMenu(top) ? TRUE : FALSE,
                                 static_cast<DWORD>(GetWindowLongPtrW(top, GWL_EXSTYLE)),
                                 dpiOfWindow());
        SetWindowPos(top, nullptr, 0, 0, wanted.right - wanted.left, wanted.bottom - wanted.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        layoutPanes();
        tickOnce();
    }

    /// What the window says of the scene now, in logical units.
    [[nodiscard]] graphics::Geometry geometry() const {
        RECT area{};
        if (scene)
            GetClientRect(scene, &area);
        const auto            scale  = scaleOfWindow();
        const auto            width  = static_cast<double>(area.right - area.left) / scale;
        const auto            height = static_cast<double>(area.bottom - area.top) / scale;
        std::optional<double> refresh;
        if (const auto rate = refreshRate())
            refresh = static_cast<double>(*rate);
        return {
            .bounds    = {.x = 0, .y = 0, .width = width, .height = height},
            .scale     = scale,
            .rotation  = graphics::Rotation::none,
            .safeArea  = {},
            .visible   = shown() && area.right - area.left >= 1 && area.bottom - area.top >= 1,
            .refreshHz = refresh
        };
    }

    /// Places the scene and the web view in the client area.
    void layoutPanes();

    /// The relay of the overlay: the page owns the pointer over the whole scene, so the window gives it every mouse and pointer message.
    bool forwardMouse(UINT message, WPARAM wParam, LPARAM lParam);
    bool forwardPointer(UINT message, WPARAM wParam, bool cancelled = false);
    bool applyCursor();

    // Routing by regions: what the router gives to the page goes on to `forwardMouse` and `forwardPointer`.
    bool mouseMessage(UINT message, WPARAM wParam, LPARAM lParam);
    bool pointerMessage(UINT message, WPARAM wParam);
    bool applySceneCursor();
    void captureTaken() {
        if (!input)
            return;
        const auto buttons = mouse.buttons();
        if (const auto cancelled = mouse.cancel(lastPointer, now()))
            if (input.router->pointer(*cancelled).to == graphics::Recipient::page)
                endInPage(buttons);
    }
    /// A gesture the page had ends for it: its buttons are released outside of it, where nothing is clicked, and the mouse leaves.
    void endInPage(std::uint32_t buttons) {
        const auto outside = MAKELPARAM(-1, -1);
        if (buttons & 1U)
            static_cast<void>(forwardMouse(WM_LBUTTONUP, 0, outside));
        if (buttons & 2U)
            static_cast<void>(forwardMouse(WM_RBUTTONUP, 0, outside));
        if (buttons & 4U)
            static_cast<void>(forwardMouse(WM_MBUTTONUP, 0, outside));
        if (buttons & 8U)
            static_cast<void>(forwardMouse(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), outside));
        if (buttons & 16U)
            static_cast<void>(forwardMouse(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), outside));
        static_cast<void>(forwardMouse(WM_MOUSELEAVE, 0, 0));
    }
    void releaseInputs(graphics::ReleaseCause cause) {
        if (!input)
            return;
        const auto buttons = mouse.buttons();
        const bool pressed = buttons != 0;
        static_cast<void>(mouse.cancel(lastPointer, now()));
        cancelInPage(input.router->release(cause), buttons);
        if (pressed && top && GetCapture() == top)
            ReleaseCapture();
    }
    /// The router took back gestures the page had: the page is told that the mouse left it and that a touch or a pen was cancelled.
    void cancelInPage(const std::vector<graphics::ContactId>& contacts, std::uint32_t buttons) {
        for (const auto contact : contacts) {
            if (contact == graphics::MouseStream::contact) {
                endInPage(buttons);
                if (top && GetCapture() == top)
                    ReleaseCapture();
            } else {
                static_cast<void>(forwardPointer(WM_POINTERUP, static_cast<WPARAM>(contact & 0xFFFFU), true));
            }
        }
    }
    [[nodiscard]] graphics::Point logicalPoint(POINT client) const {
        const auto scale = scaleOfWindow();
        return {static_cast<double>(client.x) / scale, static_cast<double>(client.y) / scale};
    }
    [[nodiscard]] static std::chrono::nanoseconds now() {
        return std::chrono::steady_clock::now().time_since_epoch();
    }
    /// The composition device, its target on the top window and its root visual, made on the first view of an overlay window.
    bool ensureCompositor(std::string& why);
    /// The file of the remembered proof; empty without a folder of the application.
    [[nodiscard]] std::optional<graphics::OverlayMemory> overlayMemory() const {
        if (settings.profileFolder.empty())
            return std::nullopt;
        return graphics::OverlayMemory{settings.profileFolder / "webfront-overlay-proof.txt"};
    }
    /// The colour the desktop shows at a point of the client area (pixels), by reading it from the screen.
    [[nodiscard]] std::optional<std::uint32_t> readDesktop(int x, int y) const;

    void resetAnnouncement() {
        announced = false;
        pendingTicket.reset();
        published.reset();
        scene = nullptr;
    }

    void schedule() {
        if (top)
            PostMessageW(top, detail::messageTick, 0, 0);
    }

    void onWindowChange() noexcept {
        try {
            if (closedFlag || layingOut)
                return;
            layoutPanes();
            tickOnce();
        } catch (...) {
            // The session refused a notification that changes nothing here.
        }
    }
    void onWindowClosing() noexcept {
        try {
            releaseInputs(graphics::ReleaseCause::detached);
            leaveApplication();
            closedFlag = true;
            ShowWindow(top, SW_HIDE);
            resetAnnouncement();
            windowClosed();  // the session detaches and destroys the view while the window still exists
            control->release();
        } catch (...) {
            // Closing goes on: the window is leaving.
        }
    }

    [[nodiscard]] HWND makeScene() {
        const DpiScope dpiScope;
        RECT           area{};
        GetClientRect(top, &area);
        const auto handle = CreateWindowExW(0,
                                            detail::sceneClass,
                                            L"",
                                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                            0,
                                            0,
                                            std::max<LONG>(1, area.right - panelPixels()),
                                            area.bottom,
                                            top,
                                            nullptr,
                                            GetModuleHandleW(nullptr),
                                            nullptr);
        if (!handle)
            throw std::runtime_error("WebView2Surface: cannot create the scene window");
        SetWindowLongPtrW(handle, GWLP_USERDATA, static_cast<LONG_PTR>(++surfaceIds));
        scene         = handle;
        targetWasLost = false;
        layoutPanes();
        return handle;
    }

    void tickOnce() {
        const DpiScope dpiScope;
        if (closedFlag || holding || !top || !backendWhy.empty() || settings.layout == Layout::page)
            return;
        // The scene window may be made before its geometry is known: a window shown with no size yet is not ready.
        const bool visible = IsWindowVisible(top) != 0;
        RECT       client{};
        GetClientRect(top, &client);
        const bool ready = visible && client.right - panelPixels() >= 1 && client.bottom >= 1;
        // A lost scene window that an engine still borrows: the next one waits for its release, which wakes this loop. A driver
        // may hold CreateWindowExW until the work on the old window ends (Intel, #1274), and that work may need this thread.
        // The release runs on this thread too, so it cannot fall between this test and the flag.
        if (targetWasLost && held->surfaces > 0) {
            *awaitingRelease = true;
            return;
        }
        if (!announced && !pendingTicket && ready)
            pendingTicket = windowSurfaceRequested();  // empty while nothing watches: asked again at the next turn
        if (pendingTicket && ready) {
            const auto              ticket = *std::exchange(pendingTicket, std::nullopt);
            const auto              made   = makeScene();
            const auto              id     = static_cast<LONG_PTR>(surfaceIds);
            const auto              where  = geometry();
            graphics::NativeSurface surface{.kind   = graphics::SurfaceKind::win32Window,
                                            .handle = made,
                                            .release =
                                                [made,
                                                 id,
                                                 counts   = held,
                                                 awaiting = awaitingRelease,
                                                 wake     = waker,
                                                 thread   = std::this_thread::get_id(),
                                                 once     = std::make_shared<std::atomic<bool>>(false)] {
                                                    if (once->exchange(true)) {
                                                        ++counts->releasedTwice;
                                                        return;
                                                    }
                                                    ++counts->released;
                                                    --counts->surfaces;
                                                    if (std::this_thread::get_id() != thread)
                                                        ++counts->releasedAbroad;
                                                    // The window may be gone, and its number reused: only a scene window of ours, of this surface.
                                                    wchar_t name[64]{};
                                                    if (IsWindow(made) && GetClassNameW(made, name, 64) > 0 && std::wstring_view{name} == detail::sceneClass
                                                        && GetWindowLongPtrW(made, GWLP_USERDATA) == id)
                                                        DestroyWindow(made);
                                                    if (awaiting->exchange(false))
                                                        if (const auto target = wake->load())
                                                            PostMessageW(target, detail::messageTick, 0, 0);
                                                },
                                            .ticket   = ticket,
                                            .geometry = where};
            ++held->surfaces;
            if (windowSurface(std::move(surface), ticket)) {
                announced = true;
                published = where;
            } else if (scene == made) {
                scene = nullptr;  // refused: the session released it already
            }
        } else if (announced) {
            const auto where = geometry();
            if (!published || !(where == *published)) {
                published = where;
                windowResized(where);
            }
        }
    }

    void destroy() noexcept {
        leaveApplication();
        pages.reset();
        input      = {};  // the application's router may already be gone
        *aliveFlag = false;
        if (top) {
            if (!closedFlag) {
                closedFlag = true;
                try {
                    resetAnnouncement();
                    windowClosed();
                } catch (...) {
                    // The session's own teardown is not this window's to report.
                }
            }
            // The scene window goes with its parent: an engine that still holds a lease keeps it until it returns it (the release runs here, on
            // the interface thread). A bounded wait, then the window goes anyway: an engine that never returns a lease cannot hold the process.
            for (const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5); held->surfaces > 0 && std::chrono::steady_clock::now() < limit;)
                pumpFor(std::chrono::milliseconds(10));
            uiHost->close();  // no wake-up may reach the window once it is gone
            waker->store(nullptr);
            control->release();
            SetWindowLongPtrW(top, GWLP_USERDATA, 0);
            DestroyWindow(top);
            top = nullptr;
        } else {
            uiHost->close();
        }
        if (comInitialized)
            CoUninitialize();
        std::error_code ignored;
        if (!profile.empty())
            std::filesystem::remove_all(profile, ignored);  // best effort: the browser process may still hold it
    }

    /// A folder of its own for the web views of this window, removed with it.
    [[nodiscard]] const std::filesystem::path& profileFolder() {
        if (!settings.profileFolder.empty())
            return settings.profileFolder;
        if (profile.empty()) {
            static std::atomic<unsigned> numbers{0};
            profile = std::filesystem::temp_directory_path() / ("webfront-surface-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++numbers));
            std::error_code ignored;
            std::filesystem::create_directories(profile, ignored);
        }
        return profile;
    }

    Options                                   settings;
    std::shared_ptr<bool>                     aliveFlag       = std::make_shared<bool>(true);
    std::shared_ptr<Counters>                 held            = std::make_shared<Counters>();
    std::shared_ptr<std::atomic<bool>>        awaitingRelease = std::make_shared<std::atomic<bool>>(false);  ///< The next scene window waits.
    std::shared_ptr<frontend::UIExecutorHost> uiHost;
    std::shared_ptr<std::atomic<HWND>>        waker;
    bool                                      comInitialized{false};
    HWND                                      top{nullptr};
    HWND                                      scene{nullptr};  ///< The scene window of the current surface; the session owns its release.
    RECT                                      panel{};
    std::uint64_t                             surfaceIds{0};
    std::vector<detail::View*>                views;  ///< The web views mounted, the one on top last.
    std::string                               backendWhy;
    std::string                               runtime;
    std::filesystem::path                     profile;
    bool                                      closedFlag{false};
    bool                                      targetWasLost{false};  ///< Since `dropTarget()`, until the next scene window.
    bool                                      holding{false};
    bool                                      announced{false};
    bool                                      layingOut{false};
    bool                                      qualifying{false};
    bool                                      overlayProven{false};
    graphics::RoutedInput                     input{};
    graphics::MouseStream                     mouse{};
    graphics::Point                           lastPointer{};
    bool                                      trackingMouse{false};
    std::string                               overlayWhy{"the overlay layout is not qualified on this machine: call qualifyOverlay()"};
    std::optional<OverlayProof>               overlayResult;
    std::optional<COLORREF>                   probeColour;
    std::array<RECT, 2>                       probePatches{};  ///< Where the measure paints `probeColour`, in the scene window.
    ComPtr<IDCompositionDevice>               dcompDevice;
    ComPtr<IDCompositionTarget>               dcompTarget;
    ComPtr<IDCompositionVisual>               dcompRoot;
    std::optional<graphics::CreationTicket>   pendingTicket;
    std::optional<graphics::Geometry>         published;

    static inline thread_local std::vector<std::weak_ptr<frontend::UIExecutorHost>> loops;  ///< Of this thread: all run while a menu is open.
    std::unique_ptr<frontend::detail::win32::WindowControlWin32>                    control;
    std::shared_ptr<HostedWindow>                                                   hosted;
    std::unique_ptr<graphics::PageWindows<Window>>                                  pages;        ///< The second windows; none for one of them.
    std::weak_ptr<Window>                                                           ownerWindow;  ///< Of a satellite: the first window.
    std::function<void()>                                                           closing;      ///< Of a second window: tells the first that it closes.
};

/// @brief A container that is never offered a surface: the window cannot be made, and it says why.
class UnavailableContainer final : public graphics::DesktopContainer {
public:
    explicit UnavailableContainer(std::string reason) : why(std::move(reason)) { }
    graphics::Offer offer() override {
        return graphics::Offer::none(why);
    }
    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest&) override {
        return nullptr;
    }

private:
    std::string why;
};

inline std::shared_ptr<graphics::SurfaceContainer> Window::orUnavailable(Options options) {
    try {
        return create(std::move(options));
    } catch (const std::exception& error) {
        return std::make_shared<UnavailableContainer>(error.what());
    }
}

namespace detail {

/// @brief The WebView2 of a window: its environment and controller are created asynchronously, then it loads what it was given.
class View final : public graphics::MountedView {
public:
    /// How long the runtime has to make the controller. A test of a view that never comes shortens it; an application never does.
    std::chrono::seconds makeTimeout{15};
    View(Window& owner, graphics::ViewLoad plan, webfront::detail::BoundContentPolicy rules, std::string html = {})
        : window(&owner), alive(owner.alive()), state(std::make_shared<State>()) {
        state->policy   = std::move(rules);
        state->url      = html.empty() ? wv2::utf16(plan.url) : std::wstring{L"about:blank"};
        state->script   = wv2::utf16(plan.startScript);
        state->html     = wv2::utf16(html);
        state->ownHtml  = !html.empty();
        state->parent   = owner.top;
        state->devTools = owner.settings.contentPolicy.devToolsEnabled;
        state->menus    = owner.settings.contentPolicy.contextMenusEnabled;
        state->dark     = owner.settings.darkTheme;
        if (owner.settings.layout == Layout::page)
            state->background = owner.settings.background;
        state->shortcut = [target = &owner, lives = owner.alive()](UINT key) {
            return *lives && target->shortcut(key);
        };
        if (owner.settings.layout == Layout::overlay) {
            std::string why;
            if (!owner.ensureCompositor(why))
                throw std::runtime_error(why);
            state->composition = true;
            state->opaque      = owner.settings.opaquePage;
            state->dcompDevice = owner.dcompDevice;
            state->dcompRoot   = owner.dcompRoot;
            state->focusTarget = owner.top;
        }
        counters = owner.held;
        ++counters->views;
        // A view mounted over another hides the one below without taking it from its owner.
        if (!owner.views.empty())
            owner.views.back()->setVisible(false);
        owner.views.push_back(this);
        try {
            start(owner.profileFolder());
        } catch (...) {
            std::erase(owner.views, this);
            if (!owner.views.empty())
                owner.views.back()->setVisible(true);  // the view below was hidden for this one, which never came
            --counters->views;
            throw;
        }
        owner.layoutPanes();
    }
    View(const View&)            = delete;
    View& operator=(const View&) = delete;
    ~View() override {
        state->closed = true;
        if (state->controller)
            state->controller->Close();
        if (state->dcompRoot && state->dcompVisual) {
            state->dcompRoot->RemoveVisual(state->dcompVisual.Get());
            state->dcompDevice->Commit();
        }
        state->compositionController.Reset();
        state->controller.Reset();
        state->view.Reset();
        if (*alive) {
            std::erase(window->views, this);
            if (!window->views.empty()) {
                window->views.back()->setVisible(true);
                window->layoutPanes();  // the window may have been resized while the one above covered it
            }
        }
        --counters->views;
    }

    void setBounds(const RECT& area) {
        state->bounds = area;
        if (state->controller)
            state->controller->put_Bounds(area);
    }
    void setVisible(bool visible) {
        state->visible = visible;
        if (state->controller)
            state->controller->put_IsVisible(visible ? TRUE : FALSE);
    }
    /// Gives the page a mouse message of the window, as the host of a composition controller must; false when this view is not drawn by composition.
    bool sendMouse(UINT message, WPARAM wParam, LPARAM lParam) {
        if (!state->compositionController || !state->visible)
            return false;
        POINT at{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        UINT  data = 0;
        switch (message) {
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                ScreenToClient(state->focusTarget, &at);  // the wheel carries screen coordinates
                data = static_cast<UINT>(GET_WHEEL_DELTA_WPARAM(wParam));
                break;
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
                data = GET_XBUTTON_WPARAM(wParam);
                break;
            case WM_MOUSELEAVE:
                at = {0, 0};
                break;
            default:
                break;
        }
        if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN) {
            SetCapture(state->focusTarget);
            SetFocus(state->focusTarget);
            state->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        } else if ((message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP || message == WM_XBUTTONUP)
                   && !(GET_KEYSTATE_WPARAM(wParam) & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2))) {
            ReleaseCapture();
        }
        const auto keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(
            GET_KEYSTATE_WPARAM(wParam) & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_SHIFT | MK_CONTROL | MK_XBUTTON1 | MK_XBUTTON2));
        return SUCCEEDED(state->compositionController->SendMouseInput(static_cast<COREWEBVIEW2_MOUSE_EVENT_KIND>(message), keys, data, at));
    }
    /// Gives the page a touch or pen message (a mouse pointer arrives as mouse messages); false for anything else.
    bool sendPointer(UINT message, WPARAM wParam, bool cancelled = false) {
        if (!state->compositionController || !state->environment3 || !state->visible)
            return false;
        const UINT32       id = GET_POINTERID_WPARAM(wParam);
        POINTER_INPUT_TYPE type{};
        if (!GetPointerType(id, &type) || (type != PT_TOUCH && type != PT_PEN))
            return false;
        ComPtr<ICoreWebView2PointerInfo> info;
        if (FAILED(state->environment3->CreateCoreWebView2PointerInfo(&info)))
            return false;
        POINTER_INFO       common{};
        POINTER_TOUCH_INFO touch{};
        POINTER_PEN_INFO   pen{};
        if (type == PT_TOUCH ? !GetPointerTouchInfo(id, &touch) : !GetPointerPenInfo(id, &pen))
            return false;
        common            = type == PT_TOUCH ? touch.pointerInfo : pen.pointerInfo;
        const auto client = [&](POINT screen) {
            ScreenToClient(state->focusTarget, &screen);
            return screen;
        };
        info->put_PointerKind(static_cast<DWORD>(type));
        info->put_PointerId(common.pointerId);
        info->put_FrameId(common.frameId);
        // A contact taken back from the page ends for it as a cancelled one, whatever the device still does.
        constexpr auto held = POINTER_FLAG_INCONTACT | POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_DOWN | POINTER_FLAG_UPDATE;
        info->put_PointerFlags(cancelled ? (common.pointerFlags & ~static_cast<UINT32>(held)) | POINTER_FLAG_UP | POINTER_FLAG_CANCELED : common.pointerFlags);
        RECT deviceRect{}, displayRect{};
        if (common.sourceDevice)
            GetPointerDeviceRects(common.sourceDevice, &deviceRect, &displayRect);
        info->put_PointerDeviceRect(deviceRect);
        info->put_DisplayRect(displayRect);
        info->put_PixelLocation(client(common.ptPixelLocation));
        info->put_HimetricLocation(common.ptHimetricLocation);
        info->put_PixelLocationRaw(client(common.ptPixelLocationRaw));
        info->put_HimetricLocationRaw(common.ptHimetricLocationRaw);
        info->put_Time(common.dwTime);
        info->put_HistoryCount(common.historyCount);
        info->put_InputData(common.InputData);
        info->put_KeyStates(common.dwKeyStates);
        info->put_PerformanceCount(common.PerformanceCount);
        info->put_ButtonChangeKind(static_cast<INT32>(common.ButtonChangeType));
        if (type == PT_TOUCH) {
            info->put_TouchFlags(touch.touchFlags);
            info->put_TouchMask(touch.touchMask);
            const auto toClient = [&](RECT screen) {
                const auto topLeft     = client({screen.left, screen.top});
                const auto bottomRight = client({screen.right, screen.bottom});
                return RECT{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
            };
            info->put_TouchContact(toClient(touch.rcContact));
            info->put_TouchContactRaw(toClient(touch.rcContactRaw));
            info->put_TouchOrientation(touch.orientation);
            info->put_TouchPressure(touch.pressure);
        } else {
            info->put_PenFlags(pen.penFlags);
            info->put_PenMask(pen.penMask);
            info->put_PenPressure(pen.pressure);
            info->put_PenRotation(pen.rotation);
            info->put_PenTiltX(pen.tiltX);
            info->put_PenTiltY(pen.tiltY);
        }
        if (message == WM_POINTERDOWN) {
            SetFocus(state->focusTarget);
            state->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
        return SUCCEEDED(state->compositionController->SendPointerInput(static_cast<COREWEBVIEW2_POINTER_EVENT_KIND>(message), info.Get()));
    }
    /// The cursor the page asks for, empty when the page does not draw by composition.
    [[nodiscard]] HCURSOR cursor() const {
        HCURSOR shape = nullptr;
        if (state->compositionController && SUCCEEDED(state->compositionController->get_Cursor(&shape)))
            return shape;
        return nullptr;
    }
    [[nodiscard]] bool loading() const {
        return !state->loaded;
    }
    [[nodiscard]] bool created() const {
        return state->controller != nullptr;
    }
    [[nodiscard]] std::size_t refused() const noexcept {
        return state->refused;
    }
    /// Why the view could not be made, empty while it may still come. A runtime that answers neither way within `makeTimeout` is a failure
    /// too: a page that waits for a controller that never comes must say so.
    [[nodiscard]] const std::string& failure() const {
        if (state->failure.empty() && !state->controller && !state->closed && std::chrono::steady_clock::now() - state->started > makeTimeout)
            state->failure = std::string("the WebView2 runtime made ") + (state->environment ? "an environment but no controller" : "no environment")
                             + " within " + std::to_string(makeTimeout.count()) + " s"
                             + (FAILED(state->refusals.last) ? " (last HRESULT " + std::to_string(static_cast<unsigned>(state->refusals.last)) + ")" : "");
        return state->failure;
    }
    /// Runs `script` and gives the value; nullopt on failure or on timeout, pumping the loop meanwhile.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within) {
        const auto limit = std::chrono::steady_clock::now() + within;
        while (!state->view && !state->closed && std::chrono::steady_clock::now() < limit)
            window->pumpFor(std::chrono::milliseconds(10));
        if (!state->view)
            return std::nullopt;
        auto       answer = std::make_shared<std::optional<std::optional<std::string>>>();
        const auto source = wv2::utf16(script);
        const auto begun  = state->view->ExecuteScript(source.c_str(),
                                                       Callback<ICoreWebView2ExecuteScriptCompletedHandler>([answer](HRESULT result, LPCWSTR json) -> HRESULT {
                                                          *answer = SUCCEEDED(result) && json ? std::optional<std::string>{decodeJson(json)}
                                                                                              : std::optional<std::string>{};
                                                          return S_OK;
                                                       }).Get());
        if (FAILED(begun))
            return std::nullopt;
        const auto stop = std::chrono::steady_clock::now() + within;
        while (!*answer && std::chrono::steady_clock::now() < stop && *alive)
            window->pumpFor(std::chrono::milliseconds(10));
        return *answer ? **answer : std::optional<std::string>{};
    }

private:
    struct State {
        webfront::detail::BoundContentPolicy policy{"http://127.0.0.1:9002/", ContentPolicy{}};
        std::wstring                         url, script, html;
        bool                                 ownHtml{false};
        bool                                 devTools{false}, menus{false};
        std::optional<bool>                  dark;        ///< `Options::darkTheme`.
        std::optional<std::uint32_t>         background;  ///< 0xRRGGBB until the page draws; the browser's own when empty.
        std::function<bool(UINT)>            shortcut;    ///< Whether a key chooses an item of the application's menu.
        HWND                                 parent{nullptr};
        ComPtr<ICoreWebView2Environment>     environment;
        ComPtr<ICoreWebView2Controller>      controller;
        bool                                 composition{false};  ///< An overlay view: a composition controller drawn by the window's DirectComposition tree.
        bool                                 opaque{false};
        ComPtr<ICoreWebView2CompositionController> compositionController;
        ComPtr<ICoreWebView2Environment3>          environment3;
        ComPtr<IDCompositionDevice>                dcompDevice;
        ComPtr<IDCompositionVisual>                dcompRoot, dcompVisual;
        HWND                                       focusTarget{nullptr};
        ComPtr<ICoreWebView2>                      view;
        RECT                                       bounds{0, 0, 1, 1};
        bool                                       visible{true};
        bool                                       closed{false};
        bool                                       loaded{false};
        std::size_t                                refused{0};
        std::string                                failure;
        std::filesystem::path                      folder;    ///< The profile, for a view asked again.
        wv2::ViewRefusals                          refusals;  ///< Views that the engine did not create.
        std::chrono::steady_clock::time_point      started{std::chrono::steady_clock::now()};
    };

    void start(const std::filesystem::path& folder) {
        state->folder = folder;
        requestView(state);
    }

    static void requestView(const std::shared_ptr<State>& self) {
        const DpiScope             dpiScope;
        const std::weak_ptr<State> weak    = self;
        const auto                 started = CreateCoreWebView2EnvironmentWithOptions(
            nullptr,
            self->folder.c_str(),
            nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([weak](HRESULT result, ICoreWebView2Environment* created) -> HRESULT {
                if (const auto target = weak.lock(); target && !target->closed)
                    environmentCreated(target, weak, result, created);
                return S_OK;
            }).Get());
        wv2::check(started, "starting environment creation");
    }

    static void fail(const std::shared_ptr<State>& self, std::string why) {
        if (self->failure.empty())
            self->failure = std::move(why);
    }

    /// Asks again for a view that the engine did not create, from a new environment and a moment later; false when the failure is to
    /// be reported. `makeTimeout` goes on.
    static bool retryView(const std::shared_ptr<State>& self, HRESULT result) {
        const auto delay = self->refusals.retryDelay(result);
        if (!delay)
            return false;
        try {
            wv2::runLater(*delay, [weak = std::weak_ptr<State>(self)] {
                const auto target = weak.lock();
                if (!target || target->closed || !target->failure.empty())
                    return;
                try {
                    target->compositionController.Reset();
                    target->environment3.Reset();
                    target->environment.Reset();
                    requestView(target);
                } catch (const std::exception& error) {
                    fail(target, error.what());
                }
            });
        } catch (const std::exception&) {
            return false;
        }
        return true;
    }

    static void environmentCreated(const std::shared_ptr<State>& self, const std::weak_ptr<State>& weak, HRESULT result, ICoreWebView2Environment* created) {
        const DpiScope dpiScope;
        if (FAILED(result) || !created) {
            fail(self, "the WebView2 environment could not be created (HRESULT " + std::to_string(static_cast<unsigned>(result)) + ")");
            return;
        }
        self->environment = created;
        const auto done   = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak](HRESULT outcome, ICoreWebView2Controller* controller) -> HRESULT {
                if (const auto target = weak.lock(); target && !target->closed)
                    controllerCreated(target, weak, outcome, controller);
                else if (controller)
                    controller->Close();
                return S_OK;
            });
        if (self->composition) {
            // An overlay: no window of its own for the page, which a composition tree of the top window draws over the scene.
            if (FAILED(created->QueryInterface(IID_PPV_ARGS(&self->environment3))) || !self->environment3) {
                fail(self, "this WebView2 runtime cannot host a view by composition (no ICoreWebView2Environment3)");
                return;
            }
            const auto handler = Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
                [weak](HRESULT outcome, ICoreWebView2CompositionController* composed) -> HRESULT {
                    const auto                      target = weak.lock();
                    ComPtr<ICoreWebView2Controller> base;
                    if (composed)
                        composed->QueryInterface(IID_PPV_ARGS(&base));
                    if (target && !target->closed) {
                        target->compositionController = composed;
                        controllerCreated(target, weak, outcome, base.Get());
                    } else if (base) {
                        base->Close();
                    }
                    return S_OK;
                });
            HRESULT made = E_NOINTERFACE;
            // A private session where the runtime has it, as for the panel: what a page keeps stays out of the profile folder.
            ComPtr<ICoreWebView2Environment10> modern;
            if (SUCCEEDED(created->QueryInterface(IID_PPV_ARGS(&modern)))) {
                ComPtr<ICoreWebView2ControllerOptions> options;
                if (SUCCEEDED(modern->CreateCoreWebView2ControllerOptions(&options))) {
                    options->put_IsInPrivateModeEnabled(TRUE);
                    made = modern->CreateCoreWebView2CompositionControllerWithOptions(self->parent, options.Get(), handler.Get());
                }
            }
            if (FAILED(made))
                made = self->environment3->CreateCoreWebView2CompositionController(self->parent, handler.Get());
            if (FAILED(made))
                fail(self, "the WebView2 composition controller could not be created (HRESULT " + std::to_string(static_cast<unsigned>(made)) + ")");
            return;
        }
        HRESULT started = E_NOINTERFACE;
        // A private session where the runtime has it: what a page keeps stays out of the profile folder.
        ComPtr<ICoreWebView2Environment10> modern;
        if (SUCCEEDED(created->QueryInterface(IID_PPV_ARGS(&modern)))) {
            ComPtr<ICoreWebView2ControllerOptions> options;
            if (SUCCEEDED(modern->CreateCoreWebView2ControllerOptions(&options))) {
                options->put_IsInPrivateModeEnabled(TRUE);
                started = modern->CreateCoreWebView2ControllerWithOptions(self->parent, options.Get(), done.Get());
            }
        }
        if (FAILED(started))
            started = created->CreateCoreWebView2Controller(self->parent, done.Get());
        if (FAILED(started))
            fail(self, "the WebView2 controller could not be created (HRESULT " + std::to_string(static_cast<unsigned>(started)) + ")");
    }

    static void controllerCreated(const std::shared_ptr<State>& self, const std::weak_ptr<State>& weak, HRESULT result, ICoreWebView2Controller* created) {
        const DpiScope dpiScope;
        if (retryView(self, result))
            return;
        if (FAILED(result) || !created) {
            fail(self, "the WebView2 controller could not be created (HRESULT " + std::to_string(static_cast<unsigned>(result)) + ")");
            return;
        }
        self->controller = created;
        created->put_Bounds(self->bounds);
        created->put_IsVisible(self->visible ? TRUE : FALSE);
        if (self->composition) {
            // The page is drawn by a visual of the window's tree, above the scene window, and transparent unless a test asks otherwise.
            if (FAILED(self->dcompDevice->CreateVisual(&self->dcompVisual)) || FAILED(self->dcompRoot->AddVisual(self->dcompVisual.Get(), TRUE, nullptr))
                || FAILED(self->compositionController->put_RootVisualTarget(self->dcompVisual.Get())) || FAILED(self->dcompDevice->Commit())) {
                fail(self, "the visual of the page could not be put in the composition tree");
                return;
            }
            ComPtr<ICoreWebView2Controller2> second;
            if (!self->opaque && SUCCEEDED(created->QueryInterface(IID_PPV_ARGS(&second))))
                second->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0});
            // The cursor the page asks for changes after the pointer entered a control, not only when Windows asks: apply it as it comes.
            EventRegistrationToken cursorToken{};
            self->compositionController->add_CursorChanged(
                Callback<ICoreWebView2CursorChangedEventHandler>([weak](ICoreWebView2CompositionController* source, IUnknown*) -> HRESULT {
                    const auto target = weak.lock();
                    POINT      at{};
                    if (target && !target->closed && GetCursorPos(&at) && WindowFromPoint(at) == target->focusTarget) {
                        HCURSOR shape = nullptr;
                        if (SUCCEEDED(source->get_Cursor(&shape)) && shape)
                            SetCursor(shape);
                    }
                    return S_OK;
                }).Get(),
                &cursorToken);
            EventRegistrationToken focus{};
            // The page gives the focus back (Tab out of its last control): to the window, not to nothing.
            created->add_MoveFocusRequested(
                Callback<ICoreWebView2MoveFocusRequestedEventHandler>([weak](ICoreWebView2Controller*,
                                                                             ICoreWebView2MoveFocusRequestedEventArgs* args) -> HRESULT {
                    if (const auto target = weak.lock()) {
                        args->put_Handled(TRUE);
                        SetFocus(target->focusTarget);
                    }
                    return S_OK;
                }).Get(),
                &focus);
        }
        if (ComPtr<ICoreWebView2Controller2> second; self->background && SUCCEEDED(created->QueryInterface(IID_PPV_ARGS(&second)))) {
            const auto channel = [colour = *self->background](int shift) {
                return static_cast<BYTE>((colour >> shift) & 0xFFU);
            };
            second->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, channel(16), channel(8), channel(0)});
        }
        EventRegistrationToken keys{};
        created->add_AcceleratorKeyPressed(
            Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>([weak](ICoreWebView2Controller*,
                                                                            ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_KEY_EVENT_KIND kind{};
                UINT                        key    = 0;
                const auto                  target = weak.lock();
                if (target && !target->closed && SUCCEEDED(args->get_KeyEventKind(&kind)) && SUCCEEDED(args->get_VirtualKey(&key))
                    && (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) && target->shortcut(key))
                    args->put_Handled(TRUE);
                return S_OK;
            }).Get(),
            &keys);
        created->put_IsVisible(self->visible ? TRUE : FALSE);
        if (FAILED(created->get_CoreWebView2(&self->view)) || !self->view) {
            fail(self, "the controller has no browser");
            return;
        }
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(self->view->get_Settings(&settings))) {
            settings->put_AreDevToolsEnabled(self->devTools ? TRUE : FALSE);
            settings->put_AreDefaultContextMenusEnabled(self->menus ? TRUE : FALSE);
        }
        ComPtr<ICoreWebView2_13>     thirteenth;
        ComPtr<ICoreWebView2Profile> profile;
        if (self->dark && SUCCEEDED(self->view.As(&thirteenth)) && SUCCEEDED(thirteenth->get_Profile(&profile)))
            profile->put_PreferredColorScheme(*self->dark ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT);
        // The profile's scheme is for the browser's own menus and dialogs too, but a runtime (158.0.4370) takes it and leaves the page with
        // the theme of the system: the page is told by an emulation of its media feature, which its later navigations keep.
        if (self->dark)
            self->view->CallDevToolsProtocolMethod(L"Emulation.setEmulatedMedia",
                                                   *self->dark ? LR"({"features":[{"name":"prefers-color-scheme","value":"dark"}]})"
                                                               : LR"({"features":[{"name":"prefers-color-scheme","value":"light"}]})",
                                                   nullptr);
        EventRegistrationToken token{};
        // Every navigation obeys the application's policy, as in the embedded frontends; a page cannot open another window.
        self->view->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>([weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                const auto target = weak.lock();
                if (!target)
                    return S_OK;
                LPWSTR raw = nullptr;
                if (FAILED(args->get_Uri(&raw)) || !raw) {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                const auto text = wv2::utf8(raw);
                CoTaskMemFree(raw);
                if (!((target->ownHtml && (text == "about:blank" || text.rfind("data:", 0) == 0)) || target->policy.allowsNavigation(text))) {
                    args->put_Cancel(TRUE);
                    ++target->refused;
                }
                return S_OK;
            }).Get(),
            &token);
        self->view->add_NewWindowRequested(
            Callback<ICoreWebView2NewWindowRequestedEventHandler>([weak](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);
                if (const auto target = weak.lock())
                    ++target->refused;
                return S_OK;
            }).Get(),
            &token);
        self->view->add_NavigationCompleted(
            Callback<ICoreWebView2NavigationCompletedEventHandler>([weak](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                if (const auto target = weak.lock())
                    target->loaded = true;
                return S_OK;
            }).Get(),
            &token);
        // The proof of the view runs at the start of each of its documents, then the page loads.
        const auto source = self->script.empty() ? std::wstring{L"void 0;"} : self->script;
        self->view->AddScriptToExecuteOnDocumentCreated(
            source.c_str(),
            Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>([weak](HRESULT outcome, LPCWSTR) -> HRESULT {
                const auto target = weak.lock();
                if (!target || target->closed || !target->view)
                    return S_OK;
                if (FAILED(outcome)) {
                    fail(target, "the proof of the view could not be installed");
                    return S_OK;
                }
                if (target->ownHtml)
                    target->view->NavigateToString(target->html.c_str());
                else
                    target->view->Navigate(target->url.c_str());
                return S_OK;
            }).Get());
    }

    Window*                   window;
    std::shared_ptr<bool>     alive;
    std::shared_ptr<State>    state;
    std::shared_ptr<Counters> counters;
};

}  // namespace detail

inline std::unique_ptr<graphics::MountedView> Window::mountView(const graphics::ViewRequest& request) {
    webfront::detail::BoundContentPolicy rules{request.url, settings.contentPolicy};
    auto                                 plan = graphics::planViewLoad(request, rules);
    if (!plan)
        throw std::runtime_error(plan.error());
    if (!backendWhy.empty())
        throw std::runtime_error(backendWhy);
    return std::make_unique<detail::View>(*this, std::move(*plan), std::move(rules));
}

inline std::unique_ptr<graphics::MountedView> Window::mountHtml(std::string html) {
    if (!backendWhy.empty())
        throw std::runtime_error(backendWhy);
    webfront::detail::BoundContentPolicy rules{"http://127.0.0.1:9002/", settings.contentPolicy};
    return std::make_unique<detail::View>(*this, graphics::ViewLoad{.url = "about:blank", .startScript = {}}, std::move(rules), std::move(html));
}

inline std::optional<std::string> Window::evaluate(const std::string& script, std::chrono::milliseconds within) {
    return views.empty() ? std::nullopt : views.back()->evaluate(script, within);
}

inline void Window::layoutPanes() {
    const DpiScope dpiScope;
    if (closedFlag || !top || layingOut)
        return;
    layingOut = true;
    RECT area{};
    GetClientRect(top, &area);
    const auto column = std::clamp<int>(panelPixels(), 0, static_cast<int>(area.right));
    const auto sceneW = static_cast<int>(area.right) - column;
    // An overlay covers the whole scene; a panel is the column beside it.
    panel = settings.layout != Layout::panel ? area : RECT{sceneW, 0, area.right, area.bottom};
    if (scene)
        SetWindowPos(scene, nullptr, 0, 0, std::max(sceneW, 0), static_cast<int>(area.bottom), SWP_NOZORDER | SWP_NOACTIVATE);
    for (auto* view : views)
        view->setBounds(panel);
    layingOut = false;
}


inline bool Window::ensureCompositor(std::string& why) {
    if (dcompRoot)
        return true;
    static const HMODULE module = LoadLibraryW(L"dcomp.dll");  // one reference for the process, however many overlay windows come and go
    using Create                = HRESULT(WINAPI*)(IUnknown*, REFIID, void**);
    const auto create           = module ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(module, "DCompositionCreateDevice"))) : nullptr;
    if (!create) {
        why = "DirectComposition is not available on this system (dcomp.dll)";
        return false;
    }
    const DpiScope dpiScope;
    if (FAILED(create(nullptr, IID_PPV_ARGS(&dcompDevice))) || FAILED(dcompDevice->CreateTargetForHwnd(top, TRUE, &dcompTarget))
        || FAILED(dcompDevice->CreateVisual(&dcompRoot)) || FAILED(dcompTarget->SetRoot(dcompRoot.Get())) || FAILED(dcompDevice->Commit())) {
        dcompRoot.Reset();
        dcompTarget.Reset();
        dcompDevice.Reset();
        why = "the DirectComposition tree of the window could not be made";
        return false;
    }
    return true;
}

inline bool Window::forwardMouse(UINT message, WPARAM wParam, LPARAM lParam) {
    if (settings.layout != Layout::overlay || views.empty() || closedFlag)
        return false;
    if (message == WM_MOUSEMOVE && !trackingMouse) {
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, top, 0};
        trackingMouse = TrackMouseEvent(&track) != 0;
    } else if (message == WM_MOUSELEAVE) {
        trackingMouse = false;
    }
    return views.back()->sendMouse(message, wParam, lParam);
}

inline bool Window::forwardPointer(UINT message, WPARAM wParam, bool cancelled) {
    if (settings.layout != Layout::overlay || views.empty() || closedFlag)
        return false;
    return views.back()->sendPointer(message, wParam, cancelled);
}

inline bool Window::applyCursor() {
    if (settings.layout != Layout::overlay || views.empty())
        return false;
    if (const auto shape = views.back()->cursor()) {
        SetCursor(shape);
        return true;
    }
    return false;
}

namespace detail {

/// The keys held when the message being processed was made. Alt and the Windows keys come from the thread's key state, which
/// follows the messages; a mouse message says shift and control itself.
[[nodiscard]] inline std::uint8_t heldModifiers(bool shift, bool control) noexcept {
    const auto down = [](int key) {
        return GetKeyState(key) < 0;
    };
    return static_cast<std::uint8_t>((shift ? graphics::modifier::shift : 0U) | (control ? graphics::modifier::control : 0U)
                                     | (down(VK_MENU) ? graphics::modifier::alt : 0U) | (down(VK_LWIN) || down(VK_RWIN) ? graphics::modifier::meta : 0U));
}

}  // namespace detail

inline bool Window::mouseMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (!input || closedFlag)
        return forwardMouse(message, wParam, lParam);
    cancelInPage(input.update(), mouse.buttons());
    if (message == WM_MOUSELEAVE) {
        trackingMouse = false;
        static_cast<void>(
            input.router->pointer(mouse.leave(lastPointer, now(), detail::heldModifiers(GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_CONTROL) < 0))));
        return forwardMouse(message, wParam, lParam);
    }
    // Windows also says a touch or a pen as a mouse: the pointer messages already routed it.
    if ((static_cast<std::uint64_t>(GetMessageExtraInfo()) & 0xFFFFFF00U) == 0xFF515700U)
        return true;
    POINT      at{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    const bool wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL;
    if (wheel)
        ScreenToClient(top, &at);  // the wheel carries screen coordinates
    lastPointer     = logicalPoint(at);
    const auto keys = detail::heldModifiers((GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) != 0, (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) != 0);
    if (wheel) {
        const double turned = static_cast<double>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA * 48.0;
        const bool   across = message == WM_MOUSEHWHEEL;
        const auto   route  = input.router->wheel(
            {.position = lastPointer, .deltaX = across ? turned : 0.0, .deltaY = across ? 0.0 : -turned, .time = now(), .modifiers = keys});
        return route.to != graphics::Recipient::page || forwardMouse(message, wParam, lParam);
    }
    if (!trackingMouse) {
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, top, 0};
        trackingMouse = TrackMouseEvent(&track) != 0;
    }
    std::uint32_t button = 0;
    switch (message) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            button = 1U;
            break;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK:
            button = 2U;
            break;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MBUTTONDBLCLK:
            button = 4U;
            break;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
        case WM_XBUTTONDBLCLK:
            button = GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? 8U : 16U;
            break;
        default:
            break;
    }
    const bool      released = message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP || message == WM_XBUTTONUP;
    graphics::Route route;
    if (message == WM_MOUSEMOVE)
        route = input.router->pointer(mouse.move(lastPointer, now(), keys));
    else if (released) {
        const auto up = mouse.up(button, lastPointer, now(), keys);
        if (!up)
            return true;
        route = input.router->pointer(*up);
    } else {
        route = input.router->pointer(mouse.down(button, lastPointer, now(), keys));
    }
    if (route.leavePage) {
        static_cast<void>(forwardMouse(WM_MOUSELEAVE, 0, 0));
    }
    if (route.to == graphics::Recipient::page) {
        const bool relayed = forwardMouse(message, wParam, lParam);
        // The relay captures on a press, not on a double click: the release must come back from outside the window too.
        if (message != WM_MOUSEMOVE && !released)
            SetCapture(top);
        return relayed;
    }
    // The scene keeps the gesture it started, outside the window too.
    if (route.to == graphics::Recipient::scene && message != WM_MOUSEMOVE && !released)
        SetCapture(top);
    if (released && mouse.buttons() == 0 && GetCapture() == top)
        ReleaseCapture();
    return true;
}

inline bool Window::pointerMessage(UINT message, WPARAM wParam) {
    if (!input || closedFlag)
        return forwardPointer(message, wParam);
    const UINT32       id = GET_POINTERID_WPARAM(wParam);
    POINTER_INPUT_TYPE type{};
    if (!GetPointerType(id, &type) || (type != PT_TOUCH && type != PT_PEN))
        return false;
    cancelInPage(input.update(), mouse.buttons());
    const auto             contact = (graphics::ContactId{1} << 32) | id;  // apart from the mouse
    graphics::PointerEvent event{.contact = contact, .type = type == PT_TOUCH ? graphics::PointerType::touch : graphics::PointerType::pen};
    event.time = now();
    POINTER_INFO info{};
    if (GetPointerInfo(id, &info)) {
        POINT at = info.ptPixelLocation;
        ScreenToClient(top, &at);
        event.position  = logicalPoint(at);
        event.modifiers = detail::heldModifiers((info.dwKeyStates & POINTER_MOD_SHIFT) != 0, (info.dwKeyStates & POINTER_MOD_CTRL) != 0);
    }
    if (POINTER_PEN_INFO pen{}; type == PT_PEN && GetPointerPenInfo(id, &pen) && (pen.penMask & PEN_MASK_PRESSURE))
        event.pressure = static_cast<double>(pen.pressure) / 1024.0;
    const bool touching = IS_POINTER_INCONTACT_WPARAM(wParam);
    switch (message) {
        case WM_POINTERDOWN:
            event.phase   = graphics::PointerPhase::began;
            event.buttons = 1;
            break;
        case WM_POINTERUPDATE:
            event.phase   = touching ? graphics::PointerPhase::moved : graphics::PointerPhase::hover;
            event.buttons = touching ? 1U : 0U;
            break;
        case WM_POINTERUP:
            event.phase = IS_POINTER_CANCELED_WPARAM(wParam) ? graphics::PointerPhase::cancelled : graphics::PointerPhase::ended;
            break;
        case WM_POINTERCAPTURECHANGED:
            event.phase = graphics::PointerPhase::cancelled;
            break;
        case WM_POINTERLEAVE:
            event.phase = graphics::PointerPhase::left;
            break;
        default:  // entering says nothing the router needs: the page hears it for its own points
            return input.router->recipientAt(event.position) != graphics::Recipient::page || forwardPointer(message, wParam);
    }
    const auto route = input.router->pointer(event);
    if (route.leavePage)  // a pen that hovers from the page into the scene
        static_cast<void>(forwardPointer(WM_POINTERLEAVE, wParam));
    if (route.to == graphics::Recipient::page)
        return forwardPointer(message, wParam);
    return true;  // the scene's, or nobody's: Windows must not make a mouse of it
}

inline bool Window::applySceneCursor() {
    if (!input || closedFlag)
        return false;
    POINT at{};
    if (!GetCursorPos(&at) || !ScreenToClient(top, &at) || input.router->recipientAt(logicalPoint(at)) != graphics::Recipient::scene)
        return false;
    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));  // IDC_ARROW
    return true;
}

inline std::optional<std::uint32_t> Window::readDesktop(int x, int y) const {
    POINT at{x, y};
    ClientToScreen(top, &at);
    const auto screen = GetDC(nullptr);
    if (!screen)
        return std::nullopt;
    const auto                   memory = CreateCompatibleDC(screen);
    const auto                   bitmap = CreateCompatibleBitmap(screen, 1, 1);
    std::optional<std::uint32_t> result;
    if (memory && bitmap) {
        const auto previous = SelectObject(memory, bitmap);
        if (BitBlt(memory, 0, 0, 1, 1, screen, at.x, at.y, SRCCOPY | CAPTUREBLT)) {
            if (const auto pixel = GetPixel(memory, 0, 0); pixel != CLR_INVALID)
                result = (static_cast<std::uint32_t>(GetRValue(pixel)) << 16) | (static_cast<std::uint32_t>(GetGValue(pixel)) << 8) | GetBValue(pixel);
        }
        SelectObject(memory, previous);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (memory)
        DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return result;
}

inline std::expected<graphics::WindowCapture, std::string> Window::renderContent(std::chrono::milliseconds within) {
    const DpiScope dpiScope;
    const auto     alive = aliveFlag;
    for (const auto limit = std::chrono::steady_clock::now() + within; !shown() && std::chrono::steady_clock::now() < limit;) {
        pumpFor(std::chrono::milliseconds(10));
        if (!*alive)
            return std::unexpected("the window was destroyed");
        if (closedFlag)
            break;
    }
    if (!shown())
        return std::unexpected(closedFlag ? "the window is closed" : "the window is not shown, or it is minimized: Windows composites nothing of it");
    RECT area{};
    GetClientRect(top, &area);
    graphics::WindowCapture result;
    result.width  = static_cast<int>(area.right - area.left);
    result.height = static_cast<int>(area.bottom - area.top);
    result.scale  = scaleOfWindow();
    if (result.width < 1 || result.height < 1)
        return std::unexpected("the window has no pixel");
    BITMAPINFO format{};
    format.bmiHeader.biSize        = sizeof format.bmiHeader;
    format.bmiHeader.biWidth       = result.width;
    format.bmiHeader.biHeight      = -result.height;  // rows from the top
    format.bmiHeader.biPlanes      = 1;
    format.bmiHeader.biBitCount    = 32;
    format.bmiHeader.biCompression = BI_RGB;
    void*      bits                = nullptr;
    const auto memory              = CreateCompatibleDC(nullptr);
    const auto bitmap              = memory ? CreateDIBSection(memory, &format, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    bool       drawn               = false;
    if (bitmap && bits) {
        const auto previous = SelectObject(memory, bitmap);
        // PW_CLIENTONLY | PW_RENDERFULLCONTENT: what the compositor holds, swapchains and composition visuals included.
        drawn = PrintWindow(top, memory, 0x1 | 0x2) != 0;
        GdiFlush();
        if (drawn) {
            const auto* from = static_cast<const std::uint8_t*>(bits);
            result.pixels.assign(from, from + static_cast<std::size_t>(result.width) * static_cast<std::size_t>(result.height) * 4);
            for (std::size_t alpha = 3; alpha < result.pixels.size(); alpha += 4)
                result.pixels[alpha] = 0xFF;  // GDI leaves the fourth byte undefined, and a window is opaque
        }
        SelectObject(memory, previous);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (memory)
        DeleteDC(memory);
    if (!drawn)
        return std::unexpected("Windows did not give the content of the window (PrintWindow)");
    return result;
}

inline std::optional<std::uint32_t> Window::colourAt(int x, int y, bool withWebView) {
    const DpiScope dpiScope;
    if (views.empty())
        return readDesktop(x, y);
    auto* const covered = views.back();
    const auto  alive   = [&] {
        return std::ranges::find(views, covered) != views.end();  // a pump may close the window or detach the session that owns the view
    };
    covered->setVisible(withWebView);
    pumpFor(std::chrono::milliseconds(300));  // Windows composes the change on its own schedule
    if (!alive())
        return std::nullopt;
    const auto colour = readDesktop(x, y);
    covered->setVisible(true);
    pumpFor(std::chrono::milliseconds(100));
    return colour;
}

namespace detail {
inline bool sameColour(std::uint32_t first, std::uint32_t second, int tolerance) {
    for (const int shift : {16, 8, 0})
        if (std::abs(static_cast<int>((first >> shift) & 0xFF) - static_cast<int>((second >> shift) & 0xFF)) > tolerance)
            return false;
    return true;
}
inline std::string hex(std::uint32_t colour) {
    char text[16];
    std::snprintf(text, sizeof text, "#%06X", colour & 0xFFFFFF);
    return text;
}
}  // namespace detail

namespace detail {

/// The build of Windows with its cumulative update, which carries the compositor; empty when the registry does not say.
inline std::optional<std::string> windowsBuild() {
    constexpr wchar_t path[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t           build[32]{};
    DWORD             size = sizeof build, revision = 0, revisionSize = sizeof revision;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &size) != ERROR_SUCCESS
        || RegGetValueW(HKEY_LOCAL_MACHINE, path, L"UBR", RRF_RT_REG_DWORD, nullptr, &revision, &revisionSize) != ERROR_SUCCESS)
        return std::nullopt;
    return std::format("{}.{}", wv2::utf8(build), revision);
}

/// The display adapters with their drivers, one per line, then how `monitor` composes its colours; empty when an adapter or the monitor
/// cannot be identified.
inline std::optional<std::string> displayAdapters(HMONITOR monitor) {
    static const HMODULE module  = LoadLibraryW(L"dxgi.dll");
    using Create                 = HRESULT(WINAPI*)(REFIID, void**);
    const auto            create = module ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(module, "CreateDXGIFactory1"))) : nullptr;
    ComPtr<IDXGIFactory1> factory;
    if (!create || FAILED(create(IID_PPV_ARGS(&factory))))
        return std::nullopt;
    std::string           text, colours;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++index) {
        DXGI_ADAPTER_DESC1 about{};
        if (!adapter || FAILED(adapter->GetDesc1(&about)))
            return std::nullopt;
        std::string driver = "windows";  // a software adapter comes with the build of Windows
        if (!(about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            LARGE_INTEGER umd{};
            if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
                return std::nullopt;
            driver = std::format("{}.{}.{}.{}", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart), LOWORD(umd.LowPart));
        }
        text += std::format("adapter {:04x}:{:04x}:{:08x}:{:02x} driver {}\n", about.VendorId, about.DeviceId, about.SubSysId, about.Revision, driver);
        ComPtr<IDXGIOutput> output;
        for (UINT screen = 0; adapter->EnumOutputs(screen, output.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++screen) {
            DXGI_OUTPUT_DESC     where{};
            DXGI_OUTPUT_DESC1    how{};
            ComPtr<IDXGIOutput6> modern;
            if (!output || FAILED(output->GetDesc(&where)))
                return std::nullopt;
            if (where.Monitor == monitor && SUCCEEDED(output.As(&modern)) && SUCCEEDED(modern->GetDesc1(&how))) {
                DISPLAY_DEVICEW device{};
                device.cb = sizeof device;
                if (!EnumDisplayDevicesW(where.DeviceName, 0, &device, EDD_GET_DEVICE_INTERFACE_NAME))
                    return std::nullopt;
                colours = std::format("monitor {} {} on adapter {} colour space {} bits {}\n",
                                      wv2::utf8(where.DeviceName),
                                      wv2::utf8(device.DeviceID),
                                      index,
                                      static_cast<int>(how.ColorSpace),
                                      how.BitsPerColor);
            }
        }
    }
    if (text.empty() || colours.empty())
        return std::nullopt;
    return text + colours;
}

/// The value of an environment variable, empty without one.
inline std::string environmentText(const wchar_t* name) {
    std::wstring text;
    for (DWORD size = GetEnvironmentVariableW(name, nullptr, 0); size > text.size();) {
        text.resize(size);
        size = GetEnvironmentVariableW(name, text.data(), size);
        if (size < text.size()) {
            text.resize(size);
            break;
        }
    }
    return wv2::utf8(text);
}

/// The values of a registry key, names included, whatever their type; empty without the key.
inline std::string registryValues(HKEY root, const std::wstring& path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return {};
    std::string text;
    DWORD       longestName = 0, longestValue = 0;
    if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &longestName, &longestValue, nullptr, nullptr) == ERROR_SUCCESS) {
        std::wstring name(static_cast<std::size_t>(longestName) + 1, L'\0');
        std::string  value(static_cast<std::size_t>(longestValue) + 1, '\0');
        for (DWORD index = 0;; ++index) {
            auto  nameSize = static_cast<DWORD>(name.size()), valueSize = static_cast<DWORD>(value.size());
            DWORD type = 0;
            if (RegEnumValueW(key, index, name.data(), &nameSize, nullptr, &type, reinterpret_cast<BYTE*>(value.data()), &valueSize) != ERROR_SUCCESS)
                break;
            text += wv2::utf8(std::wstring_view{name.data(), nameSize}) + '=' + std::to_string(type) + ':' + value.substr(0, valueSize) + '\n';
        }
    }
    RegCloseKey(key);
    return text;
}

/// What the environment and the policies change of the browser: another runtime or channel, and its command line (`--disable-gpu`, for one).
inline std::string browserOverrides() {
    std::string text;
    for (const auto* name : {L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER",
                             L"WEBVIEW2_RELEASE_CHANNEL_PREFERENCE",
                             L"WEBVIEW2_CHANNEL_SEARCH_KIND",
                             L"WEBVIEW2_RELEASE_CHANNELS",
                             L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS"})
        text += environmentText(name) + '\n';
    // The same settings by policy, for the machine and for the user, each value named after an application or `*`: any of them counts.
    for (const auto* setting :
         {L"BrowserExecutableFolder", L"ReleaseChannelPreference", L"ChannelSearchKind", L"ReleaseChannels", L"AdditionalBrowserArguments"})
        for (const auto root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
            text += registryValues(root, std::wstring{L"SOFTWARE\\Policies\\Microsoft\\Edge\\WebView2\\"} + setting) + '\n';
    return text;
}

}  // namespace detail

inline std::optional<std::string> Window::overlayKey(std::string_view probePage) const {
    constexpr int measure  = 1;  // raise it when the measure, or how the window draws the page over the scene, changes
    const auto    monitor  = MonitorFromWindow(top, MONITOR_DEFAULTTONEAREST);
    const auto    build    = detail::windowsBuild();
    const auto    adapters = detail::displayAdapters(monitor);
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof contrast;
    if (runtime.empty() || !build || !adapters || !SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0))
        return std::nullopt;
    return std::format("measure {}\nwebview2 {}\noverrides {}\nwindows {}\n{}remote {}\ndpi {}\nhigh contrast {}\nopaque page {}\npage {}",
                       measure,
                       runtime,
                       graphics::overlayTextName(detail::browserOverrides()),
                       *build,
                       *adapters,
                       GetSystemMetrics(SM_REMOTESESSION) != 0,
                       dpiOfWindow(),
                       (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0,
                       settings.opaquePage,
                       graphics::overlayTextName(probePage));
}

inline std::expected<Window::OverlayProof, std::string> Window::qualifyOverlay(std::string probePage) {
    const DpiScope dpiScope;
    // A measure that cannot start leaves what was proven (or refused) as it was.
    const auto declined = [](std::string reason) -> std::expected<OverlayProof, std::string> {
        return std::unexpected(std::move(reason));
    };
    if (settings.layout != Layout::overlay)
        return declined("this window lays the page out beside the scene: there is no overlay to qualify");
    if (closedFlag || !top)
        return declined("the window is closed");
    if (!backendWhy.empty())
        return declined(backendWhy);
    if (qualifying)
        return declined("the overlay is being qualified");
    if (watched() || !views.empty())
        return declined("the overlay cannot be measured while a session or a view is attached: qualify it before attaching");
    if (!shown())
        return declined("the overlay cannot be measured: the window is not visible");
    const auto refuse = [&](std::string reason, OverlayProof proof) -> std::expected<OverlayProof, std::string> {
        overlayProven = false;
        overlayWhy    = reason;
        overlayResult = proof;
        return std::unexpected(std::move(reason));
    };
    if (probePage.empty())
        probePage =
            "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
            "<button id='go' style='position:absolute;left:26px;top:26px;width:8px;height:8px;border:0;padding:0;background:#e01010'></button></body></html>";
    const auto memory = overlayMemory();
    const auto key    = memory ? overlayKey(probePage) : std::nullopt;
    const auto accept = [&](const OverlayProof& proven) {
        overlayProven = true;
        overlayWhy.clear();
        overlayResult = proven;
        return proven;
    };
    if (key)
        if (const auto kept = memory->recall(*key))
            return accept({.sceneAlone    = (*kept)[0],
                           .sceneThrough  = (*kept)[1],
                           .controlAlone  = (*kept)[2],
                           .controlOver   = (*kept)[3],
                           .transparent   = true,
                           .controlDrawn  = true,
                           .pageOwnsInput = true,
                           .reading       = std::chrono::milliseconds{0},
                           .remembered    = true});
    constexpr std::uint32_t sceneOne = 0x2040C0, sceneTwo = 0x20C040, controlColour = 0xE01010;
    qualifying = true;
    OverlayProof proof;
    const bool   wasTopmost = (GetWindowLongPtrW(top, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(top, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    HWND                                   probeScene = nullptr;
    std::unique_ptr<graphics::MountedView> page;
    struct Restore {
        std::function<void()> run;
        ~Restore() {
            run();
        }
    } restore{[&] {
        page.reset();
        probeColour.reset();
        probePatches = {};
        if (probeScene && scene == probeScene) {
            DestroyWindow(probeScene);
            scene = nullptr;
        }
        if (top)
            SetWindowPos(top, wasTopmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        qualifying = false;
    }};
    probeScene  = makeScene();
    probeColour = RGB((sceneOne >> 16) & 0xFF, (sceneOne >> 8) & 0xFF, sceneOne & 0xFF);
    InvalidateRect(probeScene, nullptr, TRUE);
    page       = mountHtml(probePage);
    auto& view = static_cast<detail::View&>(*page);
    for (const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
         (view.loading() || !view.created()) && view.failure().empty() && std::chrono::steady_clock::now() < limit;)
        pumpFor(std::chrono::milliseconds(20));
    if (!view.failure().empty() || view.loading())
        return declined("the probe page could not be loaded: " + (view.failure().empty() ? std::string{"timed out"} : view.failure()));
    const auto loadedAt = std::chrono::steady_clock::now();
    RECT       area{};
    GetClientRect(top, &area);
    const auto scale  = scaleOfWindow();
    const int  sceneX = std::max(20, static_cast<int>(area.right) - static_cast<int>(60 * scale)), sceneY = static_cast<int>(area.bottom) / 2;
    const int  controlX = static_cast<int>(30 * scale), controlY = static_cast<int>(30 * scale);
    // The user sees the window while it is measured: only a few pixels around each point read take the colours of the measure.
    const int  reach = std::max(2, static_cast<int>(std::lround(3 * scale)));
    const auto patch = [reach](int x, int y) {
        return RECT{x - reach, y - reach, x + reach + 1, y + reach + 1};
    };
    probePatches = {patch(sceneX, sceneY), patch(controlX, controlY)};
    InvalidateRect(probeScene, nullptr, TRUE);
    // Reads the two points until they show what is expected of a good overlay, for as long as Windows may take to compose it: a machine
    // that qualifies waits a few frames for each reading, and only a refusal waits for the ceiling. The colours must stay for a while, so
    // that no frame on the way to another picture counts: nothing else is accepted, the last colours read only say why. The control is
    // read first: once it shows, so does the page over the scene.
    enum class Reading : std::uint8_t { unread, other, steady };
    struct Wanted {
        std::uint32_t      colour;
        int                tolerance;
        [[nodiscard]] bool operator()(std::uint32_t seen) const {
            return detail::sameColour(seen, colour, tolerance);
        }
    };
    const auto read = [&](Wanted wantedScene, Wanted wantedControl, std::uint32_t& scenePoint, std::uint32_t& controlPoint) {
        constexpr auto                                       hold  = std::chrono::milliseconds(60);
        const auto                                           limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        std::optional<std::chrono::steady_clock::time_point> since;
        for (;;) {
            pumpFor(std::chrono::milliseconds(10));
            if (closedFlag || !top)
                return Reading::unread;
            const auto overControlPoint = readDesktop(controlX, controlY);
            const auto overScenePoint   = readDesktop(sceneX, sceneY);
            const auto now              = std::chrono::steady_clock::now();
            const bool complete         = overControlPoint && overScenePoint;
            if (complete) {
                controlPoint = *overControlPoint;
                scenePoint   = *overScenePoint;
            }
            if (!complete || !wantedScene(scenePoint) || !wantedControl(controlPoint))
                since.reset();
            else if (!since)
                since = now;
            else if (now - *since >= hold)
                return Reading::steady;
            if (now >= limit && !since)
                return complete ? Reading::other : Reading::unread;
        }
    };
    const auto unread = [&] {
        return declined(closedFlag || !top ? "the overlay cannot be measured: the window was closed"
                                           : "the overlay cannot be measured: the desktop cannot be read from this process (no display?)");
    };
    constexpr auto unsteady = "the window did not keep the colours of the measure long enough to be read";
    // Two changes of visibility for the whole measure: hidden here, shown below and kept so while the scene changes.
    view.setVisible(false);
    auto reading = read({sceneOne, 24}, {sceneOne, 24}, proof.sceneAlone, proof.controlAlone);
    if (reading == Reading::unread)
        return unread();
    if (reading == Reading::other)
        return declined("the overlay cannot be measured here: the desktop shows " + detail::hex(proof.sceneAlone) + " and " + detail::hex(proof.controlAlone)
                        + " where the scene of colour " + detail::hex(sceneOne)
                        + " is (a locked screen, a session with no display, or a window covered by another)");
    view.setVisible(true);
    reading = read({proof.sceneAlone, 24}, {controlColour, 48}, proof.sceneThrough, proof.controlOver);
    if (reading == Reading::unread)
        return unread();
    if (!detail::sameColour(proof.sceneThrough, proof.sceneAlone, 24))
        return refuse("the scene does not show through the page: the scene reads " + detail::hex(proof.sceneAlone) + " and the window "
                          + detail::hex(proof.sceneThrough) + " where the page is transparent (the web view is opaque)",
                      proof);
    if (!detail::sameColour(proof.controlOver, controlColour, 48))
        return refuse("the control of the page is not drawn over the scene: it reads " + detail::hex(proof.controlOver) + " where " + detail::hex(controlColour)
                          + " is expected",
                      proof);
    if (reading != Reading::steady)
        return refuse(unsteady, proof);
    // The scene changes: what shows through must follow, and the control must not move. An opaque page painted with the colour of the scene
    // passes a colour check and fails here.
    probeColour = RGB((sceneTwo >> 16) & 0xFF, (sceneTwo >> 8) & 0xFF, sceneTwo & 0xFF);
    InvalidateRect(probeScene, nullptr, TRUE);
    std::uint32_t changedScene = 0, changedControl = 0;
    reading = read({sceneTwo, 24}, {proof.controlOver, 24}, changedScene, changedControl);
    if (reading == Reading::unread)
        return unread();
    if (!detail::sameColour(changedScene, sceneTwo, 24))
        return refuse("the scene does not show through the page: the scene changed to " + detail::hex(sceneTwo) + " and the window reads "
                          + detail::hex(changedScene),
                      proof);
    if (!detail::sameColour(changedControl, proof.controlOver, 24))
        return refuse("the control of the page changed with the scene: " + detail::hex(proof.controlOver) + " then " + detail::hex(changedControl), proof);
    if (reading != Reading::steady)
        return refuse(unsteady, proof);
    proof.reading      = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - loadedAt);
    proof.transparent  = true;
    proof.controlDrawn = true;
    // The pointer: the scene window gives a point to the page, never keeps it.
    POINT overScene{sceneX, sceneY}, overControl{controlX, controlY};
    ClientToScreen(top, &overScene);
    ClientToScreen(top, &overControl);
    proof.pageOwnsInput = SendMessageW(probeScene, WM_NCHITTEST, 0, MAKELPARAM(overScene.x, overScene.y)) == HTTRANSPARENT
                          && SendMessageW(probeScene, WM_NCHITTEST, 0, MAKELPARAM(overControl.x, overControl.y)) == HTTRANSPARENT;
    if (!proof.pageOwnsInput)
        return refuse("the window does not give the pointer to the page over the scene", proof);
    // Kept only if nothing changed while it was measured; a folder that refuses the file means a new measure at the next start.
    if (key && overlayKey(probePage) == key)
        static_cast<void>(memory->remember(*key, {proof.sceneAlone, proof.sceneThrough, proof.controlAlone, proof.controlOver}));
    return accept(proof);
}
}  // namespace webfront::frontend::win32surface

#endif
