// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — frontend
// Role: macOS adapter of the native rendering contract: an AppKit window with a CAMetalLayer scene view beside a WKWebView (ADR-031, #928).
// Thread: ui-loop | Alloc: unrestricted
// LLM: opt-in adapter (WEBFRONT_EMBED_WKWEBVIEW, WEBFRONT_ENABLE_NATIVE_RENDERING); main thread only; Cocoa and Metal through the Objective-C runtime, no GPU
// call here

// The Cocoa adapter of the native rendering contract (docs/NATIVE_RENDERING_MACOS.md). `Window` is a `DesktopContainer`: an NSWindow
// whose content view holds two sibling AppKit views on the main thread, the scene view (layer-hosting, its layer a CAMetalLayer that the
// window owns) and a WKWebView mounted by the session. The window lends the layer as a surface of kind `SurfaceKind::cocoaLayer`; the
// engine creates its own MTLCommandQueue from `[layer device]`, presents its drawables into the layer and gives every lease back after
// the last command that uses a drawable has completed. No Metal header is included and no Metal call is made here but the creation of
// the layer's device: both frameworks are loaded with `dlopen`, like the Objective-C runtime the frontend already uses.
//
// @code
// using namespace webfront::frontend::cocoasurface;
// auto window = Window::create();             // throws if this is not the main thread or has no WindowServer; orUnavailable() offers nothing
// window->show();
// auto attachment = webfront::graphics::attachDesktop(window->interfaceLoop().executor(), window, options);
// // ... the engine borrows the layer, presents Metal drawables into it, and gives every lease back ...
// window->runUntilClosed();
// session->awaitIdle(5s);
// @endcode
//
// Geometry is published by revision from what AppKit reports: the size of the scene view in points, the backing scale factor of the
// window (Retina), whether the window is visible (shown, not miniaturized, not occluded), and the maximum refresh rate of its screen.
// A move to another screen, a change of scale, a resize and an occlusion each republish it; the drawable size of the layer follows.

#pragma once

#include "../components/graphics/Desktop.hpp"
#include "../components/graphics/NativeInput.hpp"
#include "../components/graphics/PageWindows.hpp"
#include "../components/graphics/WindowCapture.hpp"
#include "../ContentPolicy.hpp"
#include "../Platform.hpp"
#include "HostedWindow.hpp"
#include "UIExecutor.hpp"
#include "WKWebViewWindow.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(WEBFRONT_EMBED_WKWEBVIEW) && WEBFRONT_TARGET_MACOS

    #include <Block.h>
    #include <CoreFoundation/CoreFoundation.h>
    #include <CoreGraphics/CGGeometry.h>
    #include <dispatch/dispatch.h>
    #include <dlfcn.h>
    #include <objc/message.h>
    #include <objc/runtime.h>
    #include <pthread.h>

namespace webfront::frontend::cocoasurface {

namespace cocoa = ::webfront::frontend::detail::cocoawindow;
using cocoa::classNamed;
using cocoa::msg;
using cocoa::rectOf;

/// @brief What this machine and this window offered, for a diagnostic.
struct Environment {
    bool        metal{false};
    std::string device{};      ///< The name of the Metal device the layer uses, when there is one.
    std::string diagnostic{};  ///< Why there is no Metal device, empty when there is one.
    double      scale{1};      ///< The backing scale factor of the window now.
    int         maxFramesPerSecond{0};
    /// AppKit's own reading: the window is not visible (not shown, miniaturized, or occluded: a locked screen, a sleeping display,
    /// another window over it). Independent of `Options::ignoreOcclusion`.
    bool occluded{true};
};

/// @brief How the web view sits with the scene.
enum class Layout : std::uint8_t {
    panel,    ///< The web view is a column beside the scene (adjacent viewport).
    overlay,  ///< The web view covers the scene, with a transparent page (offered only once `qualifyOverlay()` proved it).
    page,     ///< The web view alone, with no scene: what a second window of the application's pages is made with. It offers no surface.
};

/// @brief What the window keeps for a test to see that nothing is left behind.
struct Counters {
    std::atomic<std::size_t> views{0};           ///< Mounted web views not destroyed.
    std::atomic<std::size_t> surfaces{0};        ///< Announced and not released.
    std::atomic<std::size_t> released{0};        ///< Releases made.
    std::atomic<std::size_t> releasedTwice{0};   ///< Always 0.
    std::atomic<std::size_t> releasedAbroad{0};  ///< Releases off the interface thread: always 0.
};

struct Options {
    std::string title{"WebFront native rendering"};
    int         width{1100};      ///< Of the content, in points: the scene and the panel.
    int         height{640};
    int         panelWidth{360};  ///< The web view's width beside the scene.
    Layout      layout{Layout::panel};
    /// Set: the window is dark (true) or light (false), title bar included, and the views report it as `prefers-color-scheme`. Empty:
    /// the session decides.
    std::optional<bool> darkTheme{};
    /// 0xRRGGBB of the window where neither the scene nor the page has drawn, such as before the first frame. Empty: AppKit's.
    std::optional<std::uint32_t> background{};
    /// Not empty: the window offers no surface and says this, as a host that cannot present (a conformance fixture, or a policy).
    std::string refuseSurface{};
    /// Behave as a machine with no Metal device: the offer is empty and says so. For tests of the diagnostic.
    bool withoutMetal{false};
    /// Report the window visible whatever AppKit says of its occlusion. For a session where no window can be seen (a locked screen,
    /// a sleeping display, a headless runner): frames are then submitted and complete, but nothing is displayed, and the geometry
    /// says so no longer. Never for an application: a window that is not seen should not be presented into.
    bool ignoreOcclusion{false};
    /// For automated tests on a machine someone is using: the window is drawn but transparent, and takes neither the keyboard,
    /// the mouse nor the front (`ViewOptions::discreet`).
    bool discreet{false};
    /// The rules every navigation of the view obeys; the application's own origin is the one of the view's URL.
    ContentPolicy contentPolicy{};
    /// Runs on each web view the window makes, before it loads anything, with the `WKWebView`. WebFront itself uses public API only,
    /// and with them a WKWebView stays opaque on the systems measured (docs/NATIVE_RENDERING_MACOS_OVERLAY.md): an embedder that
    /// accepts a non-public setting, or a test that needs a transparent view as a positive control, applies it here. The overlay
    /// is offered only if `qualifyOverlay()` then measures it.
    std::function<void(void* webView)> configureView{};
};

namespace detail {

/// A Metal device, found without linking Metal: null when the machine has none (or Metal cannot be loaded). Retained: the caller releases it.
inline id systemMetalDevice() {
    static const auto create = [] {
        void* metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY | RTLD_LOCAL);
        return metal ? reinterpret_cast<id (*)()>(dlsym(metal, "MTLCreateSystemDefaultDevice")) : nullptr;
    }();
    return create ? create() : nullptr;
}

/// Whether this machine has a Metal device (a virtualized runner may have none): tests and examples that need one skip without it.
inline bool metalAvailable() {
    const auto device = systemMetalDevice();
    if (device)
        msg<void>(device, "release");
    return device != nullptr;
}

/// The window's content as composited by AppKit, in pixels: rows from the top, four bytes each in the order of the representation.
struct Composite {
    std::vector<std::uint8_t> bytes;
    int                       width{0}, height{0}, stride{0}, samples{0};
    double                    scale{1};
    /// The colour at a point in points of the content view (from its top left), as 0xRRGGBB.
    [[nodiscard]] std::uint32_t at(double x, double y) const {
        const int   px = std::clamp(static_cast<int>(x * scale), 0, width - 1), py = std::clamp(static_cast<int>(y * scale), 0, height - 1);
        const auto* p = bytes.data() + static_cast<std::size_t>(py) * static_cast<std::size_t>(stride)
                        + static_cast<std::size_t>(px) * static_cast<std::size_t>(samples);
        return (static_cast<std::uint32_t>(p[0]) << 16) | (static_cast<std::uint32_t>(p[1]) << 8) | p[2];
    }
};

[[nodiscard]] inline bool sameColour(std::uint32_t a, std::uint32_t b, int tolerance = 14) {
    for (const int shift : {16, 8, 0})
        if (std::abs(static_cast<int>((a >> shift) & 0xFFU) - static_cast<int>((b >> shift) & 0xFFU)) > tolerance)
            return false;
    return true;
}

/// Makes the classes of QuartzCore known to the runtime: AppKit loads it, but this does not depend on that.
inline bool quartzCoreLoaded() {
    static const bool loaded = dlopen("/System/Library/Frameworks/QuartzCore.framework/QuartzCore", RTLD_LAZY | RTLD_LOCAL) != nullptr;
    return loaded;
}

inline id nsString(std::string_view value) {
    return cocoa::string(value);
}
inline std::string utf8(id value) {
    if (!value)
        return {};
    const auto bytes = msg<const char*>(value, "UTF8String");
    return bytes ? bytes : "";
}

/// Sets the pointer a delegate method finds its owner by.
inline void setOwner(id object, void* owner) noexcept {
    object_setInstanceVariable(object, "webfrontOwner", owner);
}
inline void* ownerOf(id object) noexcept {
    void* pointer = nullptr;
    object_getInstanceVariable(object, "webfrontOwner", &pointer);
    return pointer;
}

template <typename Function>
void addMethod(Class cls, const char* selector, Function function, const char* signature) {
    if (!class_addMethod(cls, sel_registerName(selector), reinterpret_cast<IMP>(function), signature))
        throw std::runtime_error(std::string("WKWebViewSurface: cannot register ") + selector);
}

/// A class with an owner pointer, created once per process under a name that is its own.
template <typename Configure>
Class ownedClass(const char* name, Configure configure, const char* superclass = "NSObject") {
    if (auto existing = objc_lookUpClass(name))
        return existing;
    auto created = objc_allocateClassPair(objc_getClass(superclass), name, 0);
    if (!created) {
        if (auto existing = objc_lookUpClass(name))
            return existing;
        throw std::runtime_error(std::string("WKWebViewSurface: cannot register ") + name);
    }
    if (!class_addIvar(created, "webfrontOwner", sizeof(void*), static_cast<std::uint8_t>(std::countr_zero(alignof(void*))), "^v")) {
        objc_disposeClassPair(created);
        throw std::runtime_error("WKWebViewSurface: cannot register the owner storage");
    }
    configure(created);
    objc_registerClassPair(created);
    return created;
}

inline CGRect frameOf(id view) {
    return cocoa::rectOf(view, "frame");
}
inline CGRect boundsOf(id view) {
    return cocoa::rectOf(view, "bounds");
}

}  // namespace detail

class View;

/// @brief The AppKit window of the contract: a scene view with a CAMetalLayer, and the web view of the session, side by side.
class Window final : public graphics::DesktopContainer, public std::enable_shared_from_this<Window> {
public:
    /// Builds the window, hidden. Throws std::runtime_error with the reason when this is not the main thread or no WindowServer
    /// session exists; `orUnavailable()` turns that into a container that refuses. A machine with no Metal device still gets a window,
    /// whose offer says so.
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
        if (!device)
            return graphics::Offer::none(metalWhy);
        if (qualifying)
            return graphics::Offer::none("the overlay is being qualified: attach again when it has finished");
        graphics::Offer result;
        if (settings.layout == Layout::page)
            return graphics::Offer::none("a window of a page alone has no scene");
        if (settings.layout == Layout::overlay) {
            if (!overlayProven)
                return graphics::Offer::none(overlayWhy);
            // The page covers the scene, so it receives the inputs and relays the scene's actions.
            result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::page});
            // With regions the container chooses who receives each gesture; without a router, the page keeps them all.
            result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::regions});
            return result;
        }
        result.configurations.push_back({graphics::Composition::adjacentViewport, graphics::Presentation::nativeTarget, graphics::InputRouting::toolkit});
        return result;
    }

    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override;
    /// A mouse or a trackpad is routed by the overlay; macOS has no touch screen, and no pen was verified.
    graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        using graphics::InputSupport;
        if (routing == graphics::InputRouting::regions && overlayProven)
            return {.mouse = InputSupport::routed, .touch = InputSupport::unsupported, .pen = InputSupport::unverified};
        if (routing == graphics::InputRouting::page && overlayProven)
            return {.mouse = InputSupport::pageOnly, .touch = InputSupport::unsupported, .pen = InputSupport::unverified};
        return {};
    }
    /// Interface thread, overlay only. From now on, a gesture that starts outside the regions of `input`'s router goes to the
    /// router's scene instead of the page; an empty `input` gives the page everything again. The keyboard stays the page's.
    void routeInputs(graphics::RoutedInput input);
    /// Mounts a view that shows `html` (a test, a diagnostic page); it is subject to the same rules as `mountView()` for what it navigates to.
    [[nodiscard]] std::unique_ptr<graphics::MountedView> mountHtml(std::string html);

    /// Shows the window and brings it to the front.
    void show() {
        if (closedFlag)
            return;
        if (settings.discreet) {
            cocoa::makeDiscreet(window);
            cocoa::keepUncovered(window);
        }
        msg<void>(window, "makeKeyAndOrderFront:", static_cast<id>(nullptr));
        // A satellite is a child of the first window, above it (NSWindowAbove). Only once on screen: becoming a child orders a window in.
        if (const auto owner = ownerWindow.lock(); owner && !owner->closedFlag && msg<BOOL>(owner->window, "isVisible") && !msg(window, "parentWindow"))
            msg<void>(owner->window, "addChildWindow:ordered:", window, 1L);
        if (!settings.discreet)
            msg<void>(application, "activateIgnoringOtherApps:", static_cast<BOOL>(true));
        layoutPanes();
        schedule();
    }
    /// Runs the main loop until the window is closed: a program with no loop of its own ends with it, after it has given back the
    /// borrows of its engines (`Session::awaitIdle`).
    void runUntilClosed() {
        while (!closedFlag)
            pumpFor(std::chrono::milliseconds(50));
    }
    /// Handles the events that are ready, without waiting; false when there were none.
    bool pump() {
        return pumpFor(std::chrono::milliseconds(0));
    }
    /// Handles events for at most `within`, returning as soon as nothing is pending when `within` is zero.
    bool pumpFor(std::chrono::milliseconds within) {
        cocoa::Owned pool(msg(classNamed("NSAutoreleasePool"), "new"));
        bool         any   = false;
        const auto   until = std::chrono::steady_clock::now() + within;
        do {
            const auto date = within.count() > 0 ? msg(classNamed("NSDate"), "dateWithTimeIntervalSinceNow:", 0.01) : msg(classNamed("NSDate"), "distantPast");
            for (int round = 0; round < 64; ++round) {
                const auto event = msg(application,
                                       "nextEventMatchingMask:untilDate:inMode:dequeue:",
                                       ~0UL,
                                       date,
                                       reinterpret_cast<id>(const_cast<__CFString*>(kCFRunLoopDefaultMode)),
                                       static_cast<BOOL>(true));
                if (!event)
                    break;
                msg<void>(application, "sendEvent:", event);
                any = true;
            }
            if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true) == kCFRunLoopRunHandledSource)
                any = true;
            // Work posted to the interface loop is run here, not left to the wake-up on the main queue: one turn of the run
            // loop may return after another source, so a caller that pumps once could not count on its own posts having run.
            uiHost->drain();
            tickOnce();
        } while (std::chrono::steady_clock::now() < until);
        return any;
    }
    /// The interface loop of this window: work scheduled on its executor runs on the main thread.
    [[nodiscard]] frontend::UIExecutorHost& interfaceLoop() noexcept {
        return *uiHost;
    }
    [[nodiscard]] Environment environment() {
        Environment result;
        result.metal      = device != nullptr;
        result.diagnostic = metalWhy;
        if (device)
            result.device = detail::utf8(msg(device, "name"));
        result.scale    = backingScale();
        result.occluded = !(msg<BOOL>(window, "isVisible") && !msg<BOOL>(window, "isMiniaturized")
                            && (msg<unsigned long>(window, "occlusionState") & 2UL) != 0);
        if (const auto screen = msg(window, "screen"); screen && msg<BOOL>(screen, "respondsToSelector:", sel_registerName("maximumFramesPerSecond")))
            result.maxFramesPerSecond = static_cast<int>(msg<long>(screen, "maximumFramesPerSecond"));
        return result;
    }

    // ---- what a test, or an application that makes the window wait, drives ----

    /// Counts the window as visible whatever AppKit says of its occlusion (see `Options::ignoreOcclusion`), from now on.
    void ignoreOcclusion(bool ignore) {
        settings.ignoreOcclusion = ignore;
        tickOnce();
    }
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
    /// The target of the surface is gone (the layer, the device, the display): engines stop, and a new layer is made.
    void dropTarget(std::string why) {
        announced = false;
        pendingTicket.reset();
        published.reset();
        detachLayer();
        windowSurfaceLost(std::move(why));
        schedule();  // a host that owns its loop gets the next turn that makes the new surface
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
        if (!closedFlag)
            msg<void>(window, "close");
    }
    /// Gives the scene this size, in points, and the window the room for it beside the panel.
    void resize(int width, int height) {
        const CGSize wanted{static_cast<CGFloat>(settings.layout == Layout::panel ? width + settings.panelWidth : width), static_cast<CGFloat>(height)};
        msg<void, CGSize>(window, "setContentSize:", wanted);
        layoutPanes();
        tickOnce();
    }
    /// Asks AppKit to put the window in full screen, in a Space of its own, or to bring it back. It is a request: the system animates
    /// it and the geometry published to the session follows. AppKit ignores one made during that animation: the last one is kept, and
    /// made when the animation ends. Main thread; nothing once the window is closed.
    void setFullscreen(bool on) {
        if (closedFlag)
            return;
        fullscreenWanted   = on;
        fullscreenRefusals = 0;
        applyFullscreen();
    }
    /// Whether the window is in full screen now, as AppKit says. Main thread.
    [[nodiscard]] bool isFullscreen() const {
        return !closedFlag && (msg<unsigned long>(window, "styleMask") & (1UL << 14)) != 0;
    }
    /// The control of this window (position, size, state, title, menus), as `UI::windowControl()` gives it to its page: usable on
    /// the main thread until the window closes. Its menu needs the application to have a menu bar (`NSApplication.mainMenu`).
    [[nodiscard]] WindowControlRef windowControl() const {
        return hosted->control();
    }
    [[nodiscard]] std::shared_ptr<HostedWindow> hostedWindow() override {
        return hosted;
    }
    /// The title of the window, in UTF-8. Main thread; nothing once the window is closed.
    void setTitle(const std::string& title) {
        if (closedFlag)
            return;
        cocoa::Owned text(detail::nsString(title));
        msg<void>(window, "setTitle:", text.value);
    }
    /// The content of the window as the window server composites it, the scene and the page, without the title bar. The window must be
    /// shown and not miniaturized; `within` bounds the wait for that. A system that gives a process no image of its own window is
    /// refused with that reason: nothing is returned without its scene. Main thread; it handles events meanwhile.
    [[nodiscard]] std::expected<graphics::WindowCapture, std::string> renderContent(std::chrono::milliseconds within = std::chrono::seconds(10));
    /// The size of the scene view, in points, as the layout gave it.
    [[nodiscard]] std::pair<int, int> sceneSize() {
        const auto bounds = detail::boundsOf(sceneView);
        return {static_cast<int>(bounds.size.width), static_cast<int>(bounds.size.height)};
    }
    /// What a measured overlay showed: the pixels of the window as AppKit composited it, with the web view hidden and shown.
    struct OverlayProof {
        std::uint32_t sceneAlone{0};         ///< Where the page is transparent, the web view hidden: the scene.
        std::uint32_t sceneThrough{0};       ///< The same place with the web view shown: the scene again, if the page is transparent.
        std::uint32_t controlAlone{0};       ///< Under the control of the page, the web view hidden.
        std::uint32_t controlOver{0};        ///< The same place with the web view shown: the control.
        bool          transparent{false};    ///< The scene shows through the page, and follows when it changes.
        bool          controlDrawn{false};   ///< The control is drawn over the scene, in a colour that does not change with it.
        bool          pageOwnsInput{false};  ///< The window gives the page, not the scene, a point over a transparent area and one over the control.
        std::string   diagnostic{};
    };
    /// Qualifies the overlay layout on this machine, with public API only: shows a scene of a known colour, loads a page with a
    /// transparent background and one opaque control over it, composites the window (`cacheDisplayInRect:`, in this process, with no
    /// permission) with the web view hidden and shown, then again after the scene changed colour. `overlay` is offered only if the
    /// scene shows through and follows, the control stays what it was over it, and the page receives the inputs. On the main thread,
    /// with the window shown and no session attached. The outcome stays in `overlayProof()`; a refusal has its reason there and in
    /// `offer()`. `probePage` replaces the page of the proof (a test that must see a page which hides the scene refused): its control
    /// is the one at (10, 10) in points.
    std::expected<OverlayProof, std::string>         qualifyOverlay(std::string probePage = {});
    [[nodiscard]] const std::optional<OverlayProof>& overlayProof() const noexcept {
        return overlayResult;
    }

    /// The colour (0xRRGGBB) the window shows at a point of its content, in points from the top left, as AppKit composites it in this
    /// process (no screen capture, no permission), with the web view shown or hidden. What a CAMetalLayer shows is part of it only if
    /// AppKit can composite that layer: the answer is then what the scene reads, and a test that finds the scene blank says so.
    [[nodiscard]] std::optional<std::uint32_t> colourAt(double x, double y, bool withWebView);
    /// The frames of the two views in the content view: the scene, then the web view (empty before one is mounted).
    [[nodiscard]] std::pair<CGRect, CGRect> paneFrames();
    [[nodiscard]] bool                      closed() const noexcept {
        return closedFlag;
    }
    /// Moves the window to another backing scale or screen as AppKit would report it, to test what the geometry does with it:
    /// the handler is the one the window delegate runs.
    void backingChanged() {
        layoutPanes();
        tickOnce();
    }
    /// Which view AppKit gives a point of the content view (in points, origin at the lower left): "scene", "web" or "none".
    [[nodiscard]] std::string viewAt(double x, double y);
    /// Runs `script` in the web view of the session and returns its value as text; empty when there is no view, on failure or on timeout.
    /// Pumps the loop meanwhile, on the interface thread.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within = std::chrono::seconds(10)) {
        return webView ? evaluateIn(webView, script, within) : std::nullopt;
    }
    /// The layer of the scene view, null before the first surface.
    [[nodiscard]] id sceneLayer() const noexcept {
        return layer;
    }
    [[nodiscard]] id nativeWindow() const noexcept {
        return window;
    }
    /// True while this object lives: a view that outlives the window asks before it touches it.
    [[nodiscard]] std::shared_ptr<bool> alive() const noexcept {
        return aliveFlag;
    }
    [[nodiscard]] const std::shared_ptr<Counters>& counters() const noexcept {
        return held;
    }

private:
    friend class View;
    friend class graphics::PageWindows<Window>;

    /// The control of the frontend's windows, with what this window does of its own.
    class Control final : public cocoa::CocoaWindowControl {
        Window& owner;

    public:
        explicit Control(Window& target) : CocoaWindowControl(target.window, nullptr, target.delegate), owner(target) { }
        [[nodiscard]] WindowFeatures features() override {
            auto result = CocoaWindowControl::features();
            result.menu = msg(owner.application, "mainMenu") != nullptr;  // the application's: this window makes none
            return result;
        }
        WindowStatus setMenu(const Menu& menu, Selected selected) override {
            if (!menu.empty() && !features().menu)
                return std::unexpected(WindowFailure::unsupported);
            return CocoaWindowControl::setMenu(menu, std::move(selected));
        }
        /// Through the window, which keeps a request that AppKit ignores during its animation.
        WindowStatus setFullscreen(bool on) override {
            if (const auto now = placement(); !now)
                return std::unexpected(now.error());
            owner.setFullscreen(on);
            return {};
        }
    };

    // What graphics::PageWindows asks of the window of a page.
    static std::shared_ptr<Window> besideFirst(Window& first, const WindowOptions& wanted) {
        Options made      = first.settings;
        made.layout       = Layout::page;
        made.title        = wanted.title;
        made.width        = wanted.width;
        made.height       = wanted.height;
        made.background   = graphics::backgroundOf(wanted).or_else([&] {
            return first.settings.background;
        });
        const auto result = create(std::move(made));
        if (wanted.frameless)
            result->control->removeTitleBar();
        if (wanted.satellite)
            result->ownerWindow = first.weak_from_this();
        return result;
    }
    void present() {
        show();
    }
    [[nodiscard]] WindowControl* controlOf() noexcept {
        return control.get();
    }
    static bool inModalLoop() noexcept {
        return cocoa::modalDepth > 0;
    }
    void settleLater() {
        auto* context = new std::weak_ptr<Window>(weak_from_this());
        dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 100 * 1000 * 1000), dispatch_get_main_queue(), context, [](void* data) {
            std::unique_ptr<std::weak_ptr<Window>> owner{static_cast<std::weak_ptr<Window>*>(data)};
            cocoa::Owned                           pool(msg(classNamed("NSAutoreleasePool"), "new"));
            if (const auto self = owner->lock(); self && self->pages)
                self->pages->settle();
        });
    }
    /// The window goes, whoever closes it: its second windows first, then what reaches its page.
    void leaveApplication() noexcept {
        if (pages)
            pages->closeAll();
        if (const auto told = std::exchange(closing, nullptr))
            told();
        hosted->retract();
        if (const auto parent = window ? msg(window, "parentWindow") : nullptr)
            msg<void>(parent, "removeChildWindow:", window);
    }

    std::optional<std::string> evaluateIn(id target, const std::string& script, std::chrono::milliseconds within) {
        auto answer  = std::make_shared<std::optional<std::optional<std::string>>>();
        auto handler = ^(id result, id error) {
            if (error || !result)
                *answer = std::optional<std::string>{};
            else
                *answer = std::optional<std::string>{detail::utf8(msg(result, "description"))};
        };
        cocoa::Owned source(detail::nsString(script));
        const auto   heap = Block_copy(handler);
        msg<void>(target, "evaluateJavaScript:completionHandler:", source.value, heap);
        Block_release(heap);
        const auto limit = std::chrono::steady_clock::now() + within;
        const auto alive = aliveFlag;
        while (!*answer && std::chrono::steady_clock::now() < limit && *alive)
            pumpFor(std::chrono::milliseconds(20));
        return *answer ? **answer : std::optional<std::string>{};
    }

    explicit Window(Options options) : settings(std::move(options)), uiHost(std::make_shared<frontend::UIExecutorHost>()) {
        if (!pthread_main_np())
            throw std::runtime_error("WKWebViewSurface: create the window on the main thread");
        cocoa::Owned pool(msg(classNamed("NSAutoreleasePool"), "new"));
        application = msg(classNamed("NSApplication"), "sharedApplication");
        if (!application)
            throw std::runtime_error("WKWebViewSurface: no NSApplication (a WindowServer session is required)");
        // A program that has not set a policy is a background process for AppKit: give it a Dock tile and windows that can show.
        if (settings.discreet)
            msg<BOOL>(application, "setActivationPolicy:", 2L);
        else if (msg<long>(application, "activationPolicy") == 2L)
            msg<BOOL>(application, "setActivationPolicy:", 0L);
        msg<void>(application, "finishLaunching");
        if (settings.withoutMetal) {
            metalWhy = "this machine has no Metal device (simulated for the test)";
        } else if (!detail::quartzCoreLoaded() || !objc_getClass("CAMetalLayer")) {
            metalWhy = "QuartzCore does not provide CAMetalLayer on this system";
        } else if ((device = detail::systemMetalDevice()); !device) {
            metalWhy = "this machine has no Metal device (MTLCreateSystemDefaultDevice returned nothing)";
        }
        const CGRect bounds{
            {                                   0,                                     0},
            {static_cast<CGFloat>(settings.width), static_cast<CGFloat>(settings.height)}
        };
        const auto windowClass = settings.discreet ? reinterpret_cast<id>(cocoa::discreetWindowClass()) : classNamed("NSWindow");
        window                 = msg(msg(windowClass, "alloc"), "initWithContentRect:styleMask:backing:defer:", bounds, 15UL, 2UL, static_cast<BOOL>(false));
        if (!window)
            throw std::runtime_error("WKWebViewSurface: cannot create the window (a WindowServer session is required)");
        msg<void>(window, "setReleasedWhenClosed:", static_cast<BOOL>(false));
        {
            cocoa::Owned title(detail::nsString(settings.title));
            msg<void>(window, "setTitle:", title.value);
        }
        if (settings.darkTheme) {
            cocoa::Owned name(detail::nsString(*settings.darkTheme ? "NSAppearanceNameDarkAqua" : "NSAppearanceNameAqua"));
            msg<void>(window, "setAppearance:", msg(classNamed("NSAppearance"), "appearanceNamed:", name.value));
        }
        if (settings.background)
            msg<void>(window, "setBackgroundColor:", colourOf(*settings.background));
        content = msg(msg(classNamed("NSView"), "alloc"), "initWithFrame:", bounds);
        msg<void>(window, "setContentView:", content);
        sceneView = msg(msg(classNamed("NSView"), "alloc"), "initWithFrame:", bounds);
        msg<void>(content, "addSubview:", sceneView);
        delegate = msg(msg(reinterpret_cast<id>(delegateClass()), "alloc"), "init");
        detail::setOwner(delegate, this);
        msg<void>(window, "setDelegate:", delegate);
        msg<void>(window, "center");
        // The loop: the main queue runs the executor's jobs, woken from any thread.
        uiHost->attach([host = std::weak_ptr<frontend::UIExecutorHost>{uiHost}] {
            auto* waker = new std::weak_ptr<frontend::UIExecutorHost>(host);
            dispatch_async_f(dispatch_get_main_queue(), waker, [](void* data) {
                std::unique_ptr<std::weak_ptr<frontend::UIExecutorHost>> owner{static_cast<std::weak_ptr<frontend::UIExecutorHost>*>(data)};
                cocoa::Owned                                             pool(msg(classNamed("NSAutoreleasePool"), "new"));
                if (const auto target = owner->lock())
                    target->drain();
            });
        });
        std::erase_if(loops, [](const auto& loop) {
            return loop.expired();
        });
        loops.push_back(uiHost);
        control            = std::make_unique<Control>(*this);
        control->discreet  = settings.discreet;
        control->modalPump = [] {
            cocoa::Owned pool(msg(classNamed("NSAutoreleasePool"), "new"));
            const auto   running = loops;  // a copy: the work may open a window
            for (const auto& loop : running)
                if (const auto host = loop.lock())
                    host->drain();
        };
        hosted = std::make_shared<HostedWindow>(uiHost->executor());
        hosted->publish(*control);
        if (settings.layout == Layout::page)
            return;  // a page opens a window beside the first one, never beside this one
        pages = std::make_unique<graphics::PageWindows<Window>>(*this, hosted);
        hosted->opensPages(
            [this](HostedPage wanted) {
                pages->open(std::move(wanted));
            },
            [this](const std::string& page) {
                return pages->close(page);
            });
    }

    /// Makes the last request that AppKit has not carried out, unless it is still animating another one.
    void applyFullscreen() {
        if (closedFlag || fullscreenMoving || !fullscreenWanted)
            return;
        if (*fullscreenWanted == isFullscreen()) {
            fullscreenWanted.reset();
            return;
        }
        // Full screen primary, which excludes the auxiliary behaviour of a discreet window.
        msg<void>(window, "setCollectionBehavior:", (msg<unsigned long>(window, "collectionBehavior") & ~(1UL << 8)) | (1UL << 7));
        msg<void>(window, "toggleFullScreen:", static_cast<id>(nullptr));
    }
    /// AppKit starts or ends a change of full screen, asked by the application or by the user.
    void onFullscreenMoving() noexcept {
        fullscreenMoving = true;
    }
    void onFullscreenSettled(bool refused) noexcept {
        fullscreenMoving = false;
        // AppKit refuses a change in the middle of another animation of the system: asked again, but not for ever.
        if (refused && ++fullscreenRefusals > 3)
            fullscreenWanted.reset();
        onWindowChange();
        schedule();  // not from inside the notification: AppKit is still ending its change
    }

    static Class delegateClass() {
        return detail::ownedClass("WebFrontSurfaceWindowDelegate", [](Class cls) {
            const auto changed = +[](id self, SEL, id) {
                if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                    target->onWindowChange();
            };
            for (const char* name : {"windowDidResize:",
                                     "windowDidMove:",
                                     "windowDidChangeBackingProperties:",
                                     "windowDidChangeScreen:",
                                     "windowDidChangeOcclusionState:",
                                     "windowDidMiniaturize:",
                                     "windowDidDeminiaturize:",
                                     "windowDidExpose:"})
                detail::addMethod(cls, name, changed, "v@:@");
            const auto moving = +[](id self, SEL, id) {
                if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                    target->onFullscreenMoving();
            };
            for (const char* name : {"windowWillEnterFullScreen:", "windowWillExitFullScreen:"})
                detail::addMethod(cls, name, moving, "v@:@");
            const auto settled = +[](id self, SEL, id) {
                if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                    target->onFullscreenSettled(false);
            };
            for (const char* name : {"windowDidEnterFullScreen:", "windowDidExitFullScreen:"})
                detail::addMethod(cls, name, settled, "v@:@");
            const auto refused = +[](id self, SEL, id) {
                if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                    target->onFullscreenSettled(true);
            };
            for (const char* name : {"windowDidFailToEnterFullScreen:", "windowDidFailToExitFullScreen:"})
                detail::addMethod(cls, name, refused, "v@:@");
            detail::addMethod(
                cls,
                "webfrontMenu:",
                +[](id self, SEL, id sender) {
                    if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                        target->control->menuChosen(sender);
                },
                "v@:@");
            detail::addMethod(
                cls,
                "windowDidResignKey:",
                +[](id self, SEL, id) {
                    if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                        target->releaseInputs(graphics::ReleaseCause::focusLost);
                },
                "v@:@");
            detail::addMethod(
                cls,
                "windowWillClose:",
                +[](id self, SEL, id) {
                    if (auto* target = static_cast<Window*>(detail::ownerOf(self)))
                        target->onWindowClosing();
                },
                "v@:@");
        });
    }

    /// An autoreleased NSColor of 0xRRGGBB.
    static id colourOf(std::uint32_t colour) {
        const auto channel = [&](int shift) {
            return static_cast<CGFloat>((colour >> shift) & 0xFFU) / 255.0;
        };
        return msg(classNamed("NSColor"), "colorWithSRGBRed:green:blue:alpha:", channel(16), channel(8), channel(0), static_cast<CGFloat>(1));
    }
    [[nodiscard]] double backingScale() {
        const double scale = msg<double>(window, "backingScaleFactor");
        return scale > 0 ? scale : 1.0;
    }

    /// What AppKit says of the scene view now.
    [[nodiscard]] graphics::Geometry geometry() {
        const auto bounds  = detail::boundsOf(sceneView);
        const auto scale   = backingScale();
        bool       visible = msg<BOOL>(window, "isVisible") && !msg<BOOL>(window, "isMiniaturized");
        if (visible && !settings.ignoreOcclusion)
            visible = (msg<unsigned long>(window, "occlusionState") & 2UL) != 0;  // NSWindowOcclusionStateVisible
        std::optional<double> refresh;
        if (const auto screen = msg(window, "screen"); screen && msg<BOOL>(screen, "respondsToSelector:", sel_registerName("maximumFramesPerSecond")))
            if (const auto rate = msg<long>(screen, "maximumFramesPerSecond"); rate > 0)
                refresh = static_cast<double>(rate);
        return {
            .bounds    = {.x = 0, .y = 0, .width = bounds.size.width, .height = bounds.size.height},
            .scale     = scale,
            .rotation  = graphics::Rotation::none,
            .safeArea  = {},
            .visible   = visible && bounds.size.width >= 1 && bounds.size.height >= 1,
            .refreshHz = refresh
        };
    }

    /// Places the two panes in the content view and makes the layer follow the scene view.
    void                                           layoutPanes();
    [[nodiscard]] std::optional<detail::Composite> compositeContent() {
        // The bitmap is autoreleased and large: a loop that is not AppKit's must not keep every one of them.
        cocoa::Owned pool(msg(classNamed("NSAutoreleasePool"), "new"));
        const auto   bounds = detail::boundsOf(content);
        const auto   rep    = msg(content, "bitmapImageRepForCachingDisplayInRect:", bounds);
        if (!rep)
            return std::nullopt;
        msg<void>(content, "cacheDisplayInRect:toBitmapImageRep:", bounds, rep);
        detail::Composite out;
        out.width        = static_cast<int>(msg<long>(rep, "pixelsWide"));
        out.height       = static_cast<int>(msg<long>(rep, "pixelsHigh"));
        out.stride       = static_cast<int>(msg<long>(rep, "bytesPerRow"));
        out.samples      = static_cast<int>(msg<long>(rep, "samplesPerPixel"));
        const auto* data = msg<const std::uint8_t*>(rep, "bitmapData");
        if (!data || out.width < 1 || out.height < 1 || out.samples < 3 || msg<long>(rep, "bitsPerSample") != 8)
            return std::nullopt;
        out.scale = static_cast<double>(out.width) / bounds.size.width;
        out.bytes.assign(data, data + static_cast<std::size_t>(out.stride) * static_cast<std::size_t>(out.height));
        return out;
    }


    /// Tells the layer the pixels it covers; a size of zero is left as it was (Metal refuses to give a drawable for it).
    void sizeLayer(const graphics::Geometry& where) {
        if (!layer)
            return;
        msg<void, double>(layer, "setContentsScale:", where.scale);
        const auto bounds = detail::boundsOf(sceneView);
        msg<void, CGRect>(layer,
                          "setFrame:",
                          CGRect{
                              {0, 0},
                              bounds.size
        });
        const double width = bounds.size.width * where.scale, height = bounds.size.height * where.scale;
        if (width >= 1 && height >= 1)
            msg<void, CGSize>(layer, "setDrawableSize:", CGSize{std::floor(width + 0.5), std::floor(height + 0.5)});
    }

    /// A CAMetalLayer for the scene view, on the device of the window.
    id makeLayer(const graphics::Geometry& where) {
        const auto made = msg(msg(classNamed("CAMetalLayer"), "alloc"), "init");
        msg<void>(made, "setDevice:", device);
        msg<void, unsigned long>(made, "setPixelFormat:", 80UL);  // MTLPixelFormatBGRA8Unorm
        msg<void, BOOL>(made, "setFramebufferOnly:", false);      // an engine may copy into its drawables
        msg<void, BOOL>(made, "setOpaque:", true);
        if (settings.background)                                  // before the first drawable
            msg<void>(made, "setBackgroundColor:", msg<void*>(colourOf(*settings.background), "CGColor"));
        layer = made;
        // A layer-hosting view: the layer is set before the view asks for one, and AppKit never replaces it.
        msg<void>(sceneView, "setLayer:", made);
        msg<void, BOOL>(sceneView, "setWantsLayer:", true);
        sizeLayer(where);
        return made;
    }
    void detachLayer() {
        if (layer) {
            msg<void>(sceneView, "setLayer:", static_cast<id>(nullptr));
            layer = nullptr;
        }
    }

    void resetAnnouncement() {
        announced = false;
        pendingTicket.reset();
        published.reset();
        detachLayer();
    }

    /// Asks the main queue for a turn of `tickOnce()`: a window shown or watched while the application's own loop runs announces
    /// its surface without anyone pumping it.
    void schedule() {
        auto* context = new std::weak_ptr<Window>(weak_from_this());
        dispatch_async_f(dispatch_get_main_queue(), context, [](void* data) {
            std::unique_ptr<std::weak_ptr<Window>> owner{static_cast<std::weak_ptr<Window>*>(data)};
            if (const auto self = owner->lock()) {
                self->applyFullscreen();
                self->tickOnce();
            }
        });
    }

    void onWindowChange() noexcept {
        try {
            if (closedFlag)
                return;
            if (control)
                control->frameChanged();
            layoutPanes();
            tickOnce();
        } catch (...) {
            // The session refused a notification that changes nothing here.
        }
    }
    void onWindowClosing() noexcept {
        try {
            if (!closedFlag)
                leaveApplication();
            closedFlag = true;
            releaseInputs(graphics::ReleaseCause::detached);
            resetAnnouncement();
            windowClosed();  // the session detaches and destroys the view while the window still exists
            control->release();
        } catch (...) {
            // Closing goes on: the window is leaving.
        }
    }

    void tickOnce() {
        if (closedFlag || holding || !device || settings.layout == Layout::page)
            return;
        const auto where = geometry();
        const bool ready = where.bounds.width >= 1 && where.bounds.height >= 1 && msg<BOOL>(window, "isVisible");
        if (!announced && !pendingTicket && ready)
            pendingTicket = windowSurfaceRequested();  // empty while nothing watches: asked again at the next turn
        if (pendingTicket && ready) {
            const auto              ticket = *std::exchange(pendingTicket, std::nullopt);
            const auto              made   = makeLayer(where);
            graphics::NativeSurface surface{.kind   = graphics::SurfaceKind::cocoaLayer,
                                            .handle = made,
                                            .release =
                                                [made, counts = held, thread = uiThread, once = std::make_shared<std::atomic<bool>>(false)] {
                                                    if (once->exchange(true)) {
                                                        ++counts->releasedTwice;
                                                        return;
                                                    }
                                                    ++counts->released;
                                                    --counts->surfaces;
                                                    if (std::this_thread::get_id() != thread)
                                                        ++counts->releasedAbroad;
                                                    msg<void>(made, "release");
                                                },
                                            .ticket   = ticket,
                                            .geometry = where};
            ++held->surfaces;
            if (windowSurface(std::move(surface), ticket)) {
                announced = true;
                published = where;
            } else if (layer == made) {
                detachLayer();  // refused: the session released it already
            }
        } else if (announced) {
            sizeLayer(where);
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
        if (window) {
            if (!closedFlag) {
                closedFlag = true;
                try {
                    resetAnnouncement();
                    windowClosed();
                } catch (...) {
                    // The session's own teardown is not this window's to report.
                }
            }
            control->release();
            detail::setOwner(delegate, nullptr);
            msg<void>(window, "setDelegate:", static_cast<id>(nullptr));
            msg<void>(window, "orderOut:", static_cast<id>(nullptr));
            msg<void>(window, "close");
        }
        detachLayer();
        if (inputView) {
            detail::setOwner(inputView, nullptr);
            msg<void>(inputView, "removeFromSuperview");
            msg<void>(std::exchange(inputView, nullptr), "release");
        }
        for (auto* object : {&sceneView, &content, &delegate, &window, &device})
            if (*object)
                msg<void>(std::exchange(*object, nullptr), "release");
        uiHost->close();
    }

    // The view over the web view that takes the gestures of the scene: AppKit then keeps a gesture with whoever got its start.
    static Class inputClass();
    void         raiseInput() {
        if (inputView)
            msg<void>(content, "addSubview:", inputView);  // added again: above the web views
    }
    [[nodiscard]] graphics::Point logicalPoint(id event) const {
        const auto at     = msg<CGPoint>(inputView, "convertPoint:fromView:", msg<CGPoint>(event, "locationInWindow"), static_cast<id>(nullptr));
        const auto height = detail::boundsOf(inputView).size.height;
        return {at.x, height - at.y};
    }
    static std::chrono::nanoseconds now() {
        return std::chrono::steady_clock::now().time_since_epoch();
    }
    /// Whether the point, in the coordinates of the content view, is the scene's.
    [[nodiscard]] bool sceneTakes(CGPoint at) {
        if (!input || closedFlag)
            return false;
        static_cast<void>(input.update());
        const auto frame = detail::frameOf(inputView);
        if (at.x < frame.origin.x || at.y < frame.origin.y || at.x >= frame.origin.x + frame.size.width || at.y >= frame.origin.y + frame.size.height)
            return false;
        const auto height = detail::boundsOf(inputView).size.height;
        return input.router->recipientAt({at.x, height - at.y}) == graphics::Recipient::scene;
    }
    void mouseEvent(id event, int step);  ///< 0 down, 1 drag or move, 2 up.
    void scrolled(id event);
    void gestured(id event, graphics::GestureKind kind);
    void releaseInputs(graphics::ReleaseCause cause) {
        if (!input)
            return;
        static_cast<void>(mouse.cancel({}, now()));
        static_cast<void>(input.router->release(cause));  // AppKit delivers the page its own events: nothing to cancel there
    }

    graphics::RoutedInput                     input{};
    graphics::MouseStream                     mouse{};
    id                                        inputView{nullptr};
    Options                                   settings;
    std::shared_ptr<bool>                     aliveFlag = std::make_shared<bool>(true);
    std::shared_ptr<Counters>                 held      = std::make_shared<Counters>();
    std::thread::id                           uiThread  = std::this_thread::get_id();
    std::shared_ptr<frontend::UIExecutorHost> uiHost;
    id                                        application{nullptr};
    id                                        window{nullptr};
    id                                        content{nullptr};
    id                                        sceneView{nullptr};
    id                                        delegate{nullptr};
    id                                        layer{nullptr};    ///< The CAMetalLayer of the current surface, owned by the scene view.
    id                                        device{nullptr};   ///< The MTLDevice of the layers; null when there is none (and `metalWhy` says why).
    id                                        webView{nullptr};  ///< The web view on top, null before one is mounted.
    std::vector<id>                           views;             ///< The web views mounted, the one on top last.
    std::string                               metalWhy;
    bool                                      closedFlag{false};
    std::optional<bool>                       fullscreenWanted;         ///< The last request, until AppKit has carried it out.
    bool                                      fullscreenMoving{false};  ///< AppKit animates a change, and ignores a request.
    int                                       fullscreenRefusals{0};
    bool                                      holding{false};
    bool                                      announced{false};
    bool                                      qualifying{false};
    bool                                      overlayProven{false};
    id                                        probeLayer{nullptr};
    std::optional<OverlayProof>               overlayResult;
    std::string                               overlayWhy{"the overlay layout is not qualified on this machine: call qualifyOverlay()"};
    std::optional<graphics::CreationTicket>   pendingTicket;
    std::optional<graphics::Geometry>         published;

    static inline std::vector<std::weak_ptr<frontend::UIExecutorHost>> loops;  ///< Of the main thread: all run while a menu is open.
    std::unique_ptr<Control>                                           control;
    std::shared_ptr<HostedWindow>                                      hosted;
    std::unique_ptr<graphics::PageWindows<Window>>                     pages;        ///< The second windows; none for one of them.
    std::weak_ptr<Window>                                              ownerWindow;  ///< Of a satellite: the first window.
    std::function<void()>                                              closing;      ///< Of a second window: tells the first that it closes.
};

namespace detail {

/// What `renderContent()` needs of Core Graphics, found at run time: the window server's image of a window is deprecated in favour of
/// ScreenCaptureKit, which asks the user for the permission to record the screen even for a window of the process.
struct WindowImages {
    void* module = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY | RTLD_LOCAL);
    void* (*create)(CGRect, std::uint32_t, std::uint32_t, std::uint32_t) = find<decltype(create)>("CGWindowListCreateImage");
    std::size_t (*width)(void*)                                          = find<decltype(width)>("CGImageGetWidth");
    std::size_t (*height)(void*)                                         = find<decltype(height)>("CGImageGetHeight");
    void (*releaseImage)(void*)                                          = find<decltype(releaseImage)>("CGImageRelease");
    void* (*deviceRgb)()                                                 = find<decltype(deviceRgb)>("CGColorSpaceCreateDeviceRGB");
    void (*releaseSpace)(void*)                                          = find<decltype(releaseSpace)>("CGColorSpaceRelease");
    void* (*context)(void*, std::size_t, std::size_t, std::size_t, std::size_t, void*, std::uint32_t) = find<decltype(context)>("CGBitmapContextCreate");
    void (*draw)(void*, CGRect, void*)                                                                = find<decltype(draw)>("CGContextDrawImage");
    void (*releaseContext)(void*)                                                                     = find<decltype(releaseContext)>("CGContextRelease");

    template <typename Function>
    [[nodiscard]] Function find(const char* name) const {
        return module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
    }
    [[nodiscard]] bool usable() const noexcept {
        return create && width && height && releaseImage && deviceRgb && releaseSpace && context && draw && releaseContext;
    }
    static const WindowImages& get() {
        static const WindowImages images;
        return images;
    }
};

}  // namespace detail

inline std::expected<graphics::WindowCapture, std::string> Window::renderContent(std::chrono::milliseconds within) {
    if (settings.discreet)
        return std::unexpected("a discreet window is all but transparent: the system composites nothing to read");
    const auto alive = aliveFlag;
    const auto shown = [&] {
        return !closedFlag && msg<BOOL>(window, "isVisible") && !msg<BOOL>(window, "isMiniaturized");
    };
    for (const auto limit = std::chrono::steady_clock::now() + within; !shown() && std::chrono::steady_clock::now() < limit;) {
        pumpFor(std::chrono::milliseconds(10));
        if (!*alive)
            return std::unexpected("the window was destroyed");
        if (closedFlag)
            break;
    }
    if (!shown())
        return std::unexpected(closedFlag ? "the window is closed" : "the window is not shown, or it is miniaturized");
    const auto& images = detail::WindowImages::get();
    if (!images.usable())
        return std::unexpected("this system has no CGWindowListCreateImage: a process cannot read its own window");
    // CGRectNull: the bounds of the window. kCGWindowListOptionIncludingWindow; kCGWindowImageBoundsIgnoreFraming (no shadow)
    // | kCGWindowImageBestResolution.
    constexpr auto nowhere = std::numeric_limits<CGFloat>::infinity();
    const auto     image   = images.create(
        CGRect{
            {nowhere, nowhere},
            {      0,       0}
    },
        1U << 3,
        static_cast<std::uint32_t>(msg<long>(window, "windowNumber")),
        1U | (1U << 3));
    if (!image)
        return std::unexpected("the window server gave no image of the window");
    const auto frame = rectOf(window, "frame");
    const auto area  = detail::boundsOf(content);
    const auto wide = images.width(image), high = images.height(image);
    const auto scale = frame.size.width > 0 ? static_cast<double>(wide) / frame.size.width : 1.0;
    // The content is below the title bar.
    graphics::WindowCapture result;
    result.scale  = scale;
    result.width  = std::min(static_cast<int>(wide), static_cast<int>(std::lround(area.size.width * scale)));
    result.height = std::min(static_cast<int>(high), static_cast<int>(std::lround(area.size.height * scale)));
    if (result.width < 1 || result.height < 1) {
        images.releaseImage(image);
        return std::unexpected("the window server gave an empty image of the window");
    }
    const auto stride = static_cast<std::size_t>(result.width) * 4;
    result.pixels.assign(stride * static_cast<std::size_t>(result.height), 0);
    const auto space = images.deviceRgb();
    // kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little: B, G, R, A in memory.
    const auto target = images.context(result.pixels.data(),
                                       static_cast<std::size_t>(result.width),
                                       static_cast<std::size_t>(result.height),
                                       8,
                                       stride,
                                       space,
                                       2U | (2U << 12));
    if (target) {
        // The origin of a bitmap context is at the bottom left, as the content is in the image: the title bar falls off the top.
        images.draw(target,
                    CGRect{
                        {                         0,                          0},
                        {static_cast<CGFloat>(wide), static_cast<CGFloat>(high)}
        },
                    image);
        images.releaseContext(target);
    }
    images.releaseSpace(space);
    images.releaseImage(image);
    if (!target)
        return std::unexpected("the image of the window could not be read");
    return result;
}

/// @brief A container that is never offered a surface: the toolkit is missing or there is no WindowServer, and it says why.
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

/// @brief The web view of a session, in the window's content view.
class View final : public graphics::MountedView {
public:
    View(Window& owner, graphics::ViewLoad plan, webfront::detail::BoundContentPolicy rules, std::string html = {})
        : window(&owner), policy(std::move(rules)), alive(owner.alive()), ownHtml(!html.empty()) {
        // The address first: a view that cannot be made leaves nothing behind (a constructor that throws does not run the destructor).
        id url = nullptr;
        if (!ownHtml) {
            cocoa::Owned address(detail::nsString(plan.url));
            url = msg(classNamed("NSURL"), "URLWithString:", address.value);
            if (!url)
                throw std::runtime_error("WKWebViewSurface: the URL of the view is not valid");
        }
        cocoa::Owned configuration(msg(classNamed("WKWebViewConfiguration"), "new"));
        // Its own data store, in memory: what a page of this window keeps does not reach the application's frontend or a profile.
        msg<void>(configuration.value, "setWebsiteDataStore:", msg(classNamed("WKWebsiteDataStore"), "nonPersistentDataStore"));
        if (!plan.startScript.empty()) {
            cocoa::Owned source(detail::nsString(plan.startScript));
            cocoa::Owned script(
                msg(msg(classNamed("WKUserScript"), "alloc"), "initWithSource:injectionTime:forMainFrameOnly:", source.value, 0L, static_cast<BOOL>(true)));
            msg<void>(msg(configuration.value, "userContentController"), "addUserScript:", script.value);
        }
        // A window that is not the key window of an active application still runs the page: the scene keeps moving beside it.
        view = msg(msg(classNamed("WKWebView"), "alloc"), "initWithFrame:configuration:", detail::boundsOf(owner.content), configuration.value);
        if (!view)
            throw std::runtime_error("WKWebViewSurface: cannot create the web view");
        if (owner.settings.configureView) {
            try {
                owner.settings.configureView(view);
            } catch (...) {
                msg<void>(view, "release");  // nothing else is made yet: the failed view leaves nothing behind
                view = nullptr;
                throw;
            }
        }
        navigation = msg(msg(reinterpret_cast<id>(delegateClass()), "alloc"), "init");
        detail::setOwner(navigation, this);
        msg<void>(view, "setNavigationDelegate:", navigation);
        counters = owner.held;
        ++counters->views;
        // A view mounted over another (a test's page over the session's) hides the one below without taking it from its owner: the
        // session's view keeps its proof, and shows again when the one above goes.
        if (owner.webView)
            msg<void, BOOL>(owner.webView, "setHidden:", true);
        owner.views.push_back(view);
        msg<void>(owner.content, "addSubview:", view);
        owner.webView = view;
        owner.control->showsView(view);
        // The colour of a second window behind its page, as in the windows of the frontend (macOS 12).
        if (owner.settings.layout == Layout::page && owner.settings.background
            && msg<BOOL>(view, "respondsToSelector:", sel_registerName("setUnderPageBackgroundColor:")))
            msg<void>(view, "setUnderPageBackgroundColor:", Window::colourOf(*owner.settings.background));
        owner.raiseInput();
        owner.layoutPanes();
        if (ownHtml) {
            cocoa::Owned page(detail::nsString(html));
            msg(view, "loadHTMLString:baseURL:", page.value, static_cast<id>(nullptr));
        } else {
            msg(view, "loadRequest:", msg(classNamed("NSURLRequest"), "requestWithURL:", url));
        }
    }
    View(const View&)            = delete;
    View& operator=(const View&) = delete;
    ~View() override {
        detail::setOwner(navigation, nullptr);
        msg<void>(view, "setNavigationDelegate:", static_cast<id>(nullptr));
        msg<void>(view, "stopLoading");
        msg<void>(view, "removeFromSuperview");
        if (*alive) {
            std::erase(window->views, view);
            window->webView = window->views.empty() ? nullptr : window->views.back();
            window->control->showsView(window->webView);
            if (window->webView) {
                msg<void, BOOL>(window->webView, "setHidden:", false);
                window->layoutPanes();  // the window may have been resized while the one above covered it
            }
        }
        msg<void>(navigation, "release");
        msg<void>(view, "release");
        --counters->views;
    }
    [[nodiscard]] id native() const noexcept {
        return view;
    }
    /// Runs `script` in the page and returns its value as text, pumping the loop meanwhile; empty on failure or timeout.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within = std::chrono::seconds(10)) {
        return *alive ? window->evaluateIn(view, script, within) : std::nullopt;
    }
    /// Whether the page is still loading its main document.
    [[nodiscard]] bool loading() const {
        return msg<BOOL>(view, "isLoading");
    }
    /// Navigations the content policy refused.
    [[nodiscard]] std::size_t refused() const noexcept {
        return blocked;
    }

private:
    static Class delegateClass() {
        return detail::ownedClass("WebFrontSurfaceNavigation", [](Class cls) {
            detail::addMethod(
                cls,
                "webView:decidePolicyForNavigationAction:decisionHandler:",
                +[](id self, SEL, id, id action, void (^decision)(long)) {
                    auto* view = static_cast<View*>(detail::ownerOf(self));
                    if (!view) {
                        decision(0);
                        return;
                    }
                    decision(view->admits(action) ? 1 : 0);
                },
                "v@:@@@?");
            // A redirect does not necessarily produce another navigation-action callback: the response is checked too.
            detail::addMethod(
                cls,
                "webView:decidePolicyForNavigationResponse:decisionHandler:",
                +[](id self, SEL, id, id response, void (^decision)(long)) {
                    auto* view = static_cast<View*>(detail::ownerOf(self));
                    decision(view && view->admitsResponse(response) ? 1 : 0);
                },
                "v@:@@@?");
            // A page may not open another window: the views of a session are the ones the host mounts.
            detail::addMethod(
                cls,
                "webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:",
                +[](id, SEL, id, id, id, id) -> id {
                    return nullptr;
                },
                "@@:@@@@");
        });
    }
    bool admitsResponse(id response) {
        if (!msg<BOOL>(response, "isForMainFrame"))
            return true;
        const auto url  = msg(msg(response, "response"), "URL");
        const auto text = detail::utf8(url ? msg(url, "absoluteString") : nullptr);
        if ((ownHtml && (text == "about:blank" || text.empty())) || policy.allowsNavigation(text))
            return true;
        ++blocked;
        return false;
    }
    bool admits(id action) {
        const auto url   = msg(msg(action, "request"), "URL");
        const auto text  = detail::utf8(url ? msg(url, "absoluteString") : nullptr);
        const bool local = ownHtml && (text == "about:blank" || text.empty());
        if (local || policy.allowsNavigation(text))
            return true;
        ++blocked;
        return false;
    }

    Window*                              window;
    webfront::detail::BoundContentPolicy policy;
    std::shared_ptr<bool>                alive;
    std::shared_ptr<Counters>            counters;
    bool                                 ownHtml;
    id                                   view{nullptr};
    id                                   navigation{nullptr};
    std::size_t                          blocked{0};
};

inline std::unique_ptr<graphics::MountedView> Window::mountView(const graphics::ViewRequest& request) {
    webfront::detail::BoundContentPolicy rules{request.url, settings.contentPolicy};
    auto                                 plan = graphics::planViewLoad(request, rules);
    if (!plan)
        throw std::runtime_error(plan.error());
    return std::make_unique<View>(*this, std::move(*plan), std::move(rules));
}

inline std::unique_ptr<graphics::MountedView> Window::mountHtml(std::string html) {
    webfront::detail::BoundContentPolicy rules{"http://127.0.0.1:9002/", settings.contentPolicy};
    return std::make_unique<View>(*this, graphics::ViewLoad{.url = "about:blank", .startScript = {}}, std::move(rules), std::move(html));
}

inline void Window::routeInputs(graphics::RoutedInput routed) {
    releaseInputs(graphics::ReleaseCause::detached);
    input = std::move(routed);
    if (!overlayProven || closedFlag)
        input = {};  // only a proven overlay offers regions
    if (!input)
        return;
    if (inputView) {  // a view may have been mounted above it while nothing was routed
        raiseInput();
        layoutPanes();
        return;
    }
    inputView = msg(msg(reinterpret_cast<id>(inputClass()), "alloc"), "initWithFrame:", detail::boundsOf(content));
    detail::setOwner(inputView, this);
    // Movements over it, and the arrow for a cursor: the page under it says nothing of the scene.
    cocoa::Owned area(msg(msg(classNamed("NSTrackingArea"), "alloc"),
                          "initWithRect:options:owner:userInfo:",
                          CGRect{},
                          static_cast<unsigned long>(0x01 /*entered*/ | 0x02 /*moved*/ | 0x04 /*cursor*/ | 0x80 /*always*/ | 0x200 /*visible rect*/),
                          inputView,
                          static_cast<id>(nullptr)));
    msg<void>(inputView, "addTrackingArea:", area.value);
    raiseInput();
    layoutPanes();
}

namespace detail {

/// NSEventModifierFlags: shift 17, control 18, option 19, command 20.
[[nodiscard]] inline std::uint8_t modifiersOf(id event) {
    const auto flags = msg<unsigned long>(event, "modifierFlags");
    return static_cast<std::uint8_t>(((flags & (1UL << 17)) ? graphics::modifier::shift : 0U) | ((flags & (1UL << 18)) ? graphics::modifier::control : 0U)
                                     | ((flags & (1UL << 19)) ? graphics::modifier::alt : 0U) | ((flags & (1UL << 20)) ? graphics::modifier::meta : 0U));
}

}  // namespace detail

inline void Window::mouseEvent(id event, int step) {
    if (!input)
        return;
    static_cast<void>(input.update());
    const auto at     = logicalPoint(event);
    const auto number = msg<long>(event, "buttonNumber");
    const auto button = number >= 0 && number < 32 ? 1U << static_cast<unsigned>(number) : 0U;
    const auto keys   = detail::modifiersOf(event);
    if (step == 0)
        static_cast<void>(input.router->pointer(mouse.down(button, at, now(), keys)));
    else if (step == 1)
        static_cast<void>(input.router->pointer(mouse.move(at, now(), keys)));
    else if (const auto up = mouse.up(button, at, now(), keys))
        static_cast<void>(input.router->pointer(*up));
}

inline void Window::scrolled(id event) {
    if (!input)
        return;
    static_cast<void>(input.update());
    const auto phaseOf = [](unsigned long phase) {
        using graphics::GesturePhase;
        if (phase & 1UL)
            return GesturePhase::began;
        if (phase & 8UL)
            return GesturePhase::ended;
        if (phase & 16UL)
            return GesturePhase::cancelled;
        return phase & 6UL ? GesturePhase::changed : GesturePhase::none;
    };
    const auto own      = msg<unsigned long>(event, "phase");
    const auto momentum = msg<unsigned long>(event, "momentumPhase");
    // A wheel counts lines, a trackpad points; AppKit's deltas say where the content goes, the router's where the view goes.
    const double unit  = msg<BOOL>(event, "hasPreciseScrollingDeltas") ? 1.0 : 16.0;
    const auto   route = input.router->wheel({.position  = logicalPoint(event),
                                              .deltaX    = -msg<double>(event, "scrollingDeltaX") * unit,
                                              .deltaY    = -msg<double>(event, "scrollingDeltaY") * unit,
                                              .phase     = phaseOf(own ? own : momentum),
                                              .time      = now(),
                                              .modifiers = detail::modifiersOf(event)});
    // A scroll that started in the page stays there, even once the pointer is over the scene.
    if (route.to == graphics::Recipient::page && webView)
        msg<void>(webView, "scrollWheel:", event);
}

inline void Window::gestured(id event, graphics::GestureKind kind) {
    if (!input)
        return;
    static_cast<void>(input.update());
    const auto phase = msg<unsigned long>(event, "phase");
    using graphics::GesturePhase;
    const auto   read  = phase & 1UL ? GesturePhase::began : phase & 8UL ? GesturePhase::ended : phase & 16UL ? GesturePhase::cancelled : GesturePhase::changed;
    const double delta = kind == graphics::GestureKind::magnify ? msg<double>(event, "magnification")
                                                                : -static_cast<double>(msg<float>(event, "rotation")) * 3.14159265358979323846 / 180.0;
    const auto   route = input.router->gesture(
        {.kind = kind, .phase = read, .position = logicalPoint(event), .delta = delta, .time = now(), .modifiers = detail::modifiersOf(event)});
    // As for a scroll: a gesture that started in the page stays there.
    if (route.to == graphics::Recipient::page && webView)
        msg<void>(webView, kind == graphics::GestureKind::magnify ? "magnifyWithEvent:" : "rotateWithEvent:", event);
}

inline Class Window::inputClass() {
    return detail::ownedClass(
        "WebFrontSurfaceInput",
        [](Class cls) {
            static constexpr auto of = [](id self) {
                return static_cast<Window*>(detail::ownerOf(self));
            };
            const auto pressed = +[](id self, SEL, id event) {
                if (auto* target = of(self))
                    target->mouseEvent(event, 0);
            };
            const auto moved = +[](id self, SEL, id event) {
                if (auto* target = of(self))
                    target->mouseEvent(event, 1);
            };
            const auto released = +[](id self, SEL, id event) {
                if (auto* target = of(self))
                    target->mouseEvent(event, 2);
            };
            for (const char* name : {"mouseDown:", "rightMouseDown:", "otherMouseDown:"})
                detail::addMethod(cls, name, pressed, "v@:@");
            for (const char* name : {"mouseMoved:", "mouseDragged:", "rightMouseDragged:", "otherMouseDragged:"})
                detail::addMethod(cls, name, moved, "v@:@");
            for (const char* name : {"mouseUp:", "rightMouseUp:", "otherMouseUp:"})
                detail::addMethod(cls, name, released, "v@:@");
            detail::addMethod(
                cls,
                "mouseExited:",
                +[](id self, SEL, id event) {
                    if (auto* target = of(self); target && target->input)
                        static_cast<void>(target->input.router->pointer(target->mouse.leave(target->logicalPoint(event), now(), detail::modifiersOf(event))));
                },
                "v@:@");
            detail::addMethod(cls, "mouseEntered:", +[](id, SEL, id) { }, "v@:@");
            detail::addMethod(
                cls,
                "cursorUpdate:",
                +[](id, SEL, id) {
                    msg<void>(msg(classNamed("NSCursor"), "arrowCursor"), "set");
                },
                "v@:@");
            detail::addMethod(
                cls,
                "scrollWheel:",
                +[](id self, SEL, id event) {
                    if (auto* target = of(self))
                        target->scrolled(event);
                },
                "v@:@");
            detail::addMethod(
                cls,
                "magnifyWithEvent:",
                +[](id self, SEL, id event) {
                    if (auto* target = of(self))
                        target->gestured(event, graphics::GestureKind::magnify);
                },
                "v@:@");
            detail::addMethod(
                cls,
                "rotateWithEvent:",
                +[](id self, SEL, id event) {
                    if (auto* target = of(self))
                        target->gestured(event, graphics::GestureKind::rotate);
                },
                "v@:@");
            // The first click in an inactive window acts, as it does in the page.
            detail::addMethod(
                cls,
                "acceptsFirstMouse:",
                +[](id, SEL, id) -> BOOL {
                    return true;
                },
                "B@:@");
            // Nil lets AppKit go on to the web view under this one: only the scene's points are this view's.
            detail::addMethod(
                cls,
                "hitTest:",
                +[](id self, SEL, CGPoint at) -> id {
                    auto* target = of(self);
                    return target && target->sceneTakes(at) ? self : nullptr;
                },
                "@@:{CGPoint=dd}");
        },
        "NSView");
}

inline void Window::layoutPanes() {
    if (closedFlag)
        return;
    const auto   area  = detail::boundsOf(content);
    const double width = area.size.width, height = area.size.height;
    const bool   over  = settings.layout != Layout::panel;  // the page over the scene, or alone
    const double panel = over ? width : std::min<double>(settings.panelWidth, width);
    const double scene = over ? width : std::max(0.0, width - panel);
    msg<void, CGRect>(sceneView,
                      "setFrame:",
                      CGRect{
                          {    0,      0},
                          {scene, height}
    });
    if (webView)
        msg<void, CGRect>(webView,
                          "setFrame:",
                          CGRect{
                              {over ? 0 : scene,      0},
                              {           panel, height}
        });
    if (inputView)
        msg<void, CGRect>(inputView,
                          "setFrame:",
                          CGRect{
                              {    0,      0},
                              {scene, height}
        });
    if (layer)
        sizeLayer(geometry());
}


inline std::expected<Window::OverlayProof, std::string> Window::qualifyOverlay(std::string probePage) {
    const auto refused = [&](std::string reason) -> std::expected<OverlayProof, std::string> {
        overlayProven = false;
        overlayWhy    = reason;
        return std::unexpected(std::move(reason));
    };
    // A probe that does not run says nothing about the machine: what was measured before stays.
    const auto declined = [](std::string reason) -> std::expected<OverlayProof, std::string> {
        return std::unexpected(std::move(reason));
    };
    if (settings.layout != Layout::overlay)
        return declined("this window uses the panel layout; create it with Layout::overlay");
    if (qualifying)
        return declined("the overlay is already being qualified");
    if (closedFlag)
        return declined("the window is closed");
    if (watched() || announced || pendingTicket)
        return declined("a session is attached to this window: qualify the overlay before attaching it");
    if (webView)
        return declined("a view is mounted on this window: qualify the overlay before mounting it");
    const auto keepAlive = shared_from_this();
    const auto area      = detail::boundsOf(content);
    if (area.size.width < 128 || area.size.height < 128)
        return declined("the window is too small (under 128 points) to qualify the overlay");
    struct Qualifying {
        bool& flag;
        explicit Qualifying(bool& value) : flag(value) {
            flag = true;
        }
        ~Qualifying() {
            flag = false;
        }
    } qualifyingNow{qualifying};

    struct ProbeScene {
        Window& owner;
        ~ProbeScene() {
            if (owner.probeLayer) {
                msg<void>(owner.sceneView, "setLayer:", static_cast<id>(nullptr));  // the probe's scene goes: the engine's own layer comes later
                msg<void>(owner.probeLayer, "release");
                owner.probeLayer = nullptr;
            }
        }
    } probeScene{*this};
    // The scene: a plain layer of a known colour in the scene view, which no engine uses while the probe runs.
    const auto setScene = [&](double red, double green, double blue) {
        if (!probeLayer) {
            probeLayer = msg(msg(classNamed("CALayer"), "alloc"), "init");
            msg<void>(sceneView, "setLayer:", probeLayer);
            msg<void, BOOL>(sceneView, "setWantsLayer:", true);
        }
        const auto colour = msg(classNamed("NSColor"), "colorWithSRGBRed:green:blue:alpha:", red, green, blue, 1.0);
        msg<void>(probeLayer, "setBackgroundColor:", msg(colour, "CGColor"));
    };
    const auto composite = [&] {
        return compositeContent();
    };
    const auto wait = [&](std::chrono::milliseconds duration) {
        for (const auto until = std::chrono::steady_clock::now() + duration; std::chrono::steady_clock::now() < until;)
            this->pumpFor(std::chrono::milliseconds(20));
    };

    const std::string html = !probePage.empty() ? std::move(probePage)
                                                : "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
                                                  "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;"
                                                  "background:#e01010'></button></body></html>";
    OverlayProof      proof;
    std::string       why;
    bool              probeReplaced = false;
    {
        setScene(0.125, 0.25, 0.75);
        webfront::detail::BoundContentPolicy rules{"http://127.0.0.1:9002/", settings.contentPolicy};
        View                                 probe{
            *this,
            graphics::ViewLoad{.url = "about:blank", .startScript = {}},
            std::move(rules),
            html
        };
        // A point on neither the control nor its margin: the scene shows there, at every accepted size.
        const double sceneX = area.size.width - 20.0, sceneY = area.size.height - 20.0, controlX = 30.0, controlY = 30.0;
        const auto   limit = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (probe.loading() && std::chrono::steady_clock::now() < limit)
            wait(std::chrono::milliseconds(50));
        const auto measure = [&](double red, double green, double blue) -> std::optional<std::array<std::uint32_t, 5>> {
            setScene(red, green, blue);
            wait(std::chrono::milliseconds(300));
            msg<void, BOOL>(webView, "setHidden:", true);
            const auto alone = composite();
            msg<void, BOOL>(webView, "setHidden:", false);
            wait(std::chrono::milliseconds(300));
            const auto shown = composite();
            if (!alone || !shown)
                return std::nullopt;
            // The fifth value is the page beside the control: a control is drawn only if it differs from the page around it.
            return std::array<std::uint32_t, 5>{alone->at(sceneX, sceneY),
                                                shown->at(sceneX, sceneY),
                                                alone->at(controlX, controlY),
                                                shown->at(controlX, controlY),
                                                shown->at(controlX + 40, controlY)};
        };
        // WebKit paints a frame or two after the load: measure again until the page has painted, or the time is out.
        std::optional<std::array<std::uint32_t, 5>> first, second;
        for (;;) {
            wait(std::chrono::milliseconds(700));
            first = measure(0.125, 0.25, 0.75);
            if (!first) {
                why = "the window cannot be composited for the proof";
            } else {
                why.clear();                                            // an earlier readback that failed does not count once a later one worked
                if (!detail::sameColour((*first)[3], (*first)[4], 40))  // the control painted: it differs from the page around it
                    break;
            }
            if (std::chrono::steady_clock::now() >= limit)
                break;
        }
        if (first) {
            proof.sceneAlone   = (*first)[0];
            proof.sceneThrough = (*first)[1];
            proof.controlAlone = (*first)[2];
            proof.controlOver  = (*first)[3];
            second             = measure(0.75, 0.25, 0.125);  // the scene changes, the page stays
        }
        if (first && !second)
            why = "the window cannot be composited for the proof (the second capture failed)";
        if (first && second && detail::sameColour((*first)[0], (*second)[0], 40))
            why = "the proof is inconclusive: the scene did not change between the two captures";
        if (first && second && why.empty()) {
            const bool distinct = !detail::sameColour((*first)[0], (*second)[0], 40);
            proof.transparent   = distinct && detail::sameColour((*first)[1], (*first)[0]) && detail::sameColour((*second)[1], (*second)[0]);
            proof.controlDrawn  = !detail::sameColour((*first)[3], (*first)[2], 40) && !detail::sameColour((*first)[3], (*first)[4], 40)
                                  && detail::sameColour((*first)[3], (*second)[3]);
        }
        // viewAt() takes the coordinates of AppKit, from the lower left: the probe's are from the top.
        probeReplaced       = webView != probe.native();
        proof.pageOwnsInput = viewAt(sceneX, area.size.height - sceneY) == "web" && viewAt(controlX, area.size.height - controlY) == "web";
    }
    // The nested event loop may have closed the window, or put another view over the probe: the measures are then not the probe's.
    if (closedFlag)
        return declined("the window was closed while the overlay was being qualified");
    if (probeReplaced)
        return declined("another view was mounted while the overlay was being qualified: qualify it again");
    // The coordinates of the samples are those of the size the proof started with: a window resized meanwhile says nothing.
    {
        const auto now = detail::boundsOf(content);
        if (now.size.width != area.size.width || now.size.height != area.size.height)
            return declined("the window changed size while the overlay was being qualified: qualify it again");
    }
    if (why.empty()) {
        if (!proof.transparent)
            why += "the scene does not show through the page: with the page shown the window reads " + std::to_string(proof.sceneThrough)
                   + " where the scene alone reads " + std::to_string(proof.sceneAlone) + " (the web view is opaque with the public API); ";
        if (!proof.controlDrawn)
            why += "the control is not drawn over the scene; ";
        if (!proof.pageOwnsInput)
            why += "the page does not receive the inputs over it; ";
    }
    proof.diagnostic = why;
    overlayResult    = proof;
    if (!why.empty())
        return refused(why);
    overlayProven = true;
    overlayWhy.clear();
    return proof;
}

inline std::optional<std::uint32_t> Window::colourAt(double x, double y, bool withWebView) {
    if (!webView)
        return std::nullopt;
    msg<void, BOOL>(webView, "setHidden:", !withWebView);
    const auto drawn = compositeContent();
    msg<void, BOOL>(webView, "setHidden:", false);
    return drawn ? std::optional<std::uint32_t>{drawn->at(x, y)} : std::nullopt;
}

inline std::pair<CGRect, CGRect> Window::paneFrames() {
    return {detail::frameOf(sceneView), webView ? detail::frameOf(webView) : CGRect{}};
}

inline std::string Window::viewAt(double x, double y) {
    // hitTest: takes the point in the coordinates of the superview, whose origin is the content view's own.
    const auto hit = msg(content, "hitTest:", CGPoint{static_cast<CGFloat>(x), static_cast<CGFloat>(y)});
    if (!hit)
        return "none";
    if (hit == sceneView || msg<BOOL>(hit, "isDescendantOf:", sceneView))
        return "scene";
    if (webView && (hit == webView || msg<BOOL>(hit, "isDescendantOf:", webView)))
        return "web";
    return "none";
}

}  // namespace webfront::frontend::cocoasurface

#endif
