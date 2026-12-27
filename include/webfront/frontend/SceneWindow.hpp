// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — frontend
// Role: One window for a native scene and its page on Windows, Linux and macOS, opened in one call over the adapter of the target (ADR-034).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the order and the fallbacks are in components/graphics/SceneOpening.hpp; a description below holds what its system needs, never a decision

#pragma once

#include "../components/graphics/ImageSink.hpp"
#include "../components/graphics/NativeInput.hpp"
#include "../components/graphics/RegionChannel.hpp"
#include "../components/graphics/SceneOpening.hpp"
#include "../components/graphics/WindowCapture.hpp"
#include "../ContentPolicy.hpp"
#include "../Platform.hpp"
#include "../ViewAssociation.hpp"

#if WEBFRONT_TARGET_LINUX && defined(WEBFRONT_EMBED_WEBKITGTK)
    #include "WebKitGTKSurface.hpp"
#elif WEBFRONT_TARGET_MACOS && defined(WEBFRONT_EMBED_WKWEBVIEW)
    #include "WKWebViewSurface.hpp"
#elif WEBFRONT_TARGET_WINDOWS && defined(WEBFRONT_EMBED_WEBVIEW2)
    #include "WebView2Surface.hpp"
#else
    #error                                                                                                                                                     \
        "webfront/frontend/SceneWindow.hpp needs the web engine of the system: WebKitGTK on Linux, WKWebView on macOS, WebView2 on Windows (webfront_use_native_window(<target>) in CMake)"
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::scene {

#if WEBFRONT_TARGET_LINUX
namespace adapter = ::webfront::frontend::gtksurface;
#elif WEBFRONT_TARGET_MACOS
namespace adapter = ::webfront::frontend::cocoasurface;
#else
namespace adapter = ::webfront::frontend::win32surface;
#endif

/// @brief What the engine's own thread holds while it presents or measures the window by itself: per-monitor DPI awareness on
/// Windows, nothing elsewhere.
#if WEBFRONT_TARGET_WINDOWS
using EngineThread = adapter::DpiScope;
#else
class EngineThread {
public:
    EngineThread() noexcept { }
    EngineThread(const EngineThread&)            = delete;
    EngineThread& operator=(const EngineThread&) = delete;
    ~EngineThread() { }
};
#endif

/// @brief The regions of the page of one window (`InputRouting::regions`, `@webfront/regions`): the router, the queue of the
/// scene's inputs and the channel that brings the publications of the page. Made on the application before `app.start()`,
/// then given to `Options::regions`: the window binds it to its session, routes its inputs and keeps it in step. Its copies
/// are one object. The last one goes on the interface thread, after the window.
class Regions {
public:
    /// `capacity` and `wake` are those of the graphics::SceneInputQueue.
    template <typename App>
        requires requires { typename App::UI; }  // an application, never another Regions
    explicit Regions(App& app, std::size_t capacity = 256, std::function<void()> wake = {})
        : state(std::make_shared<State>(std::make_shared<graphics::SceneInputQueue>(capacity, std::move(wake)))) {
        auto channel = std::make_shared<graphics::RegionChannel<App>>(state->router, [held = std::weak_ptr<State>{state}] {
            const auto alive = held.lock();
            return alive ? alive->current() : std::shared_ptr<graphics::Session>{};
        });
        channel->install(app);
        state->synchronize = [used = channel.get()] {
            return used->synchronize();
        };
        state->listen = [used = channel.get()](Listener listener) {
            used->onRegions(std::move(listener));
        };
        state->channel = std::move(channel);
    }

    /// The inputs of the scene, which the engine takes from its own thread.
    [[nodiscard]] std::shared_ptr<graphics::SceneInputQueue> inputs() const {
        return state->queue;
    }
    /// RegionChannel::onRegions(): what the page says of its regions, for an engine that draws under them. Interface thread.
    void onRegions(std::function<void(const graphics::RegionSet*, const graphics::Geometry&)> listener) {
        state->listen(std::move(listener));
    }

private:
    friend class Window;
    using Listener = std::function<void(const graphics::RegionSet*, const graphics::Geometry&)>;

    struct State {
        explicit State(std::shared_ptr<graphics::SceneInputQueue> used) : queue(std::move(used)), router(queue) { }

        [[nodiscard]] std::shared_ptr<graphics::Session> current() const {
            const std::lock_guard lock(mutex);
            return session;
        }
        void bind(std::shared_ptr<graphics::Session> bound) {
            const std::lock_guard lock(mutex);
            session = std::move(bound);
        }
        /// Interface thread: synchronizes, and keeps the cancelled contacts until the adapter takes them.
        void refresh() {
            const auto more = synchronize();
            cancelled.insert(cancelled.end(), more.begin(), more.end());
        }

        std::shared_ptr<graphics::SceneInputQueue>        queue;
        graphics::InputRouter                             router;
        std::shared_ptr<void>                             channel{};  ///< RegionChannel<App>; before the router goes.
        std::function<std::vector<graphics::ContactId>()> synchronize{};
        std::function<void(Listener)>                     listen{};
        std::vector<graphics::ContactId>                  cancelled{};
        mutable std::mutex                                mutex{};
        std::shared_ptr<graphics::Session>                session{};  ///< Of the window, while there is one.
    };
    std::shared_ptr<State> state;
};

/// @brief The window and its session. What is here has the same effect on the three systems.
struct Options {
    std::string title{"WebFront"};  ///< UTF-8.
    int         width{1100};        ///< Of the content, the panel included, in logical units.
    int         height{640};
    int         panelWidth{360};    ///< Of the page beside the scene.
    Layout      layout{Layout::panel};
    /// Dark or light window and `prefers-color-scheme` of the page; empty: the session of the user decides.
    std::optional<bool> darkTheme{};
    /// 0xRRGGBB where neither the scene nor the page has drawn, such as before the first frame.
    std::optional<std::uint32_t> background{};
    /// The rules every navigation of the page obeys; the application's own origin is the one of `url`.
    ContentPolicy contentPolicy{};

    /// The page, served by the application (`frontend::ServerOnlyFrontend` opens nothing else).
    std::string url{};
    /// `app.viewProofs()`: lets `ui.viewGrant()` and `ui.isEmbeddedView()` tell this view from any other connection.
    std::shared_ptr<ViewProofs> proofs{};
    /// Called on the interface thread with the latest state of the surface (`graphics::AttachOptions::listener`).
    std::function<void(const graphics::SurfaceSnapshot&)> listener{};

    /// Linux, where the window shows images of the engine: how to prove that it imports them without a copy by the CPU. A presenter
    /// gives it. Not called where the window is a native target.
    graphics::ImportProbe importProbe{};
    /// The regions of the page: the window then holds them (`Regions`). Without them, an application that asks for
    /// `InputRouting::regions` mounts its own router and channel.
    std::optional<Regions> regions{};
    /// Who takes the inputs of an overlay: the page, or the regions it declares (held by `regions`, or else call
    /// `routeInputs()`).
    graphics::InputRouting overlayInput{graphics::InputRouting::page};
    /// What the application accepts instead of a failure. Neither is ever done unasked, and `refused()` says why it was.
    bool panelFallback{false};    ///< The panel where the overlay is refused.
    bool cpuCopyFallback{false};  ///< `Presentation::cpuImageCopy` where no import is proved.
    /// Bounds each wait of `Window::open()`, not their sum.
    std::chrono::milliseconds within{std::chrono::seconds(10)};
    /// Last word on the options of the adapter of this system, before each window is made: what has no equivalent elsewhere, such
    /// as the profile folder of WebView2 or the sandbox of WebKitGTK. The layout is `layout`, whatever is written there.
    std::function<void(adapter::Options&)> adapt{};
};

namespace detail {

/// @brief The part of a platform's description that the three adapters answer in the same words.
class AdapterWindow {
public:
    explicit AdapterWindow(const Options& wanted) : options(wanted) { }

    [[nodiscard]] std::expected<void, std::string> make(Layout layout) {
        try {
            adapter::Options made;
            made.width         = options.width;
            made.height        = options.height;
            made.panelWidth    = options.panelWidth;
            made.darkTheme     = options.darkTheme;
            made.contentPolicy = options.contentPolicy;
            if (options.background)
                made.background = *options.background;
#if WEBFRONT_TARGET_WINDOWS
            made.title = frontend::detail::webview2::utf16(options.title);
#else
            made.title = options.title;
#endif
            if (options.adapt)
                options.adapt(made);
            // After `adapt`: the layout is the one `openScene()` proves and reports.
            made.layout = layout == Layout::panel ? adapter::Layout::panel : adapter::Layout::overlay;
            window      = adapter::Window::create(std::move(made));
            window->holdSurface(true);  // announced once the presentation is chosen
            window->show();
            return {};
        } catch (const std::exception& error) {
            discard();
            return std::unexpected(std::string(error.what()));
        }
    }
    [[nodiscard]] std::expected<void, std::string> qualifyOverlay() {
        if (auto proof = window->qualifyOverlay(); !proof)
            return std::unexpected(std::move(proof.error()));
        return {};
    }
    void releaseSurface() {
        window->holdSurface(false);
    }
    [[nodiscard]] std::shared_ptr<graphics::SurfaceContainer> container() const {
        return window;
    }
    [[nodiscard]] frontend::UIExecutor executor() const {
        return window->interfaceLoop().executor();
    }
    [[nodiscard]] bool closed() const {
        return !window || window->closed();
    }
    void discard() {
        if (const auto gone = std::exchange(window, nullptr)) {
            gone->close();
            gone->pump();
        }
    }

#if WEBFRONT_TARGET_LINUX
    /// GTK has its renderer once the window has drawn.
    [[nodiscard]] bool drawn() const {
        return window->pictureSize().first > 0 && !window->environment().renderer.empty();
    }
    [[nodiscard]] std::expected<graphics::Presentation, std::string> presentation() {
        if (!options.importProbe)
            return std::unexpected("the window of Linux shows images of the engine, and no importProbe was given to prove that it imports them");
        std::string why;
        std::size_t formats = 1;
        for (std::size_t attempt = 0; attempt < formats && !closed(); ++attempt) {
            bool       tried  = false;
            const auto result = window->validateImport(
                [&](const std::vector<graphics::DmabufFormat>& accepted) -> std::expected<graphics::ProbeImage, std::string> {
                    formats   = accepted.size();
                    auto made = options.importProbe(accepted, attempt);
                    tried     = !made || made->has_value();
                    if (!made)
                        return std::unexpected(std::move(made.error()));
                    if (!*made)
                        return std::unexpected("the engine exports none of the formats that the display imports");
                    return std::move(**made);
                });
            if (result)
                return graphics::Presentation::imageImport;
            if (!tried)  // refused before the engine was asked, or no format is left: an earlier reason says more
                return std::unexpected(why.empty() ? result.error() : why);
            why = result.error();
        }
        return std::unexpected(why);
    }
    void pumpFor(std::chrono::milliseconds duration) {
        for (const auto until = std::chrono::steady_clock::now() + duration;;) {
            const bool any = window->pump();
            if (std::chrono::steady_clock::now() >= until)
                return;
            if (!any)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
#else
    [[nodiscard]] bool drawn() const {
        return window != nullptr;  // the proofs of this adapter wait for what they need
    }
    [[nodiscard]] std::expected<graphics::Presentation, std::string> presentation() {
        return graphics::Presentation::nativeTarget;
    }
    void pumpFor(std::chrono::milliseconds duration) {
        window->pumpFor(duration);
    }
#endif

    Options                          options;
    std::shared_ptr<adapter::Window> window;
};
static_assert(ScenePlatform<AdapterWindow>);

}  // namespace detail

/// @brief A window of the system with a native scene and a page, and the session that lends the scene to the engine. Every function
/// belongs to the interface thread (the main one on macOS and Linux); the engine uses `surface()` from its own.
class Window {
public:
    /// Opens the window and attaches its session, turning its loop meanwhile. A failure gives the step and the reason, and leaves no
    /// window. An application that lives in a loop of its own uses the adapter and `graphics::attachDesktop()`.
    [[nodiscard]] static std::expected<Window, Refused> open(Options options) {
        const OpeningPlan       plan{.layout          = options.layout,
                                     .overlayInput    = options.overlayInput,
                                     .panelFallback   = options.panelFallback,
                                     .cpuCopyFallback = options.cpuCopyFallback,
                                     .within          = options.within};
        graphics::AttachOptions attach;
        attach.url      = options.url;
        attach.proofs   = options.proofs;
        attach.listener = options.listener;
        if (options.regions)  // the page is told of another surface or size, and measures again
            attach.listener = [state = options.regions->state, then = options.listener](const graphics::SurfaceSnapshot& snapshot) {
                state->refresh();
                if (then)
                    then(snapshot);
            };
        detail::AdapterWindow platform{options};
        auto                  opened = openScene(platform, plan, std::move(attach));
        if (!opened)
            return std::unexpected(std::move(opened.error()));
        Window window{std::move(platform.window), std::move(*opened), options.regions};
        window.routeRegions();
        return window;
    }
    Window(Window&&) noexcept            = default;
    Window& operator=(Window&&) noexcept = delete;
    Window(const Window&)                = delete;
    Window& operator=(const Window&)     = delete;
    /// Closes the window. `shutdown()` first, once the engine has stopped: a borrow that is still held keeps the surface alive.
    ~Window() {
        if (window)
            close();
        if (window && regions)
            regions->state->bind({});
    }

    /// The session, and the surface the engine borrows from its own thread.
    [[nodiscard]] graphics::Session& session() noexcept {
        return opened->session;
    }
    [[nodiscard]] graphics::Surface surface() const {
        return opened->session.surface();
    }
    /// What was obtained, and what was refused before a fallback the application allowed.
    [[nodiscard]] graphics::Configuration configuration() const {
        return opened->session.selection().configuration;
    }
    [[nodiscard]] Layout layout() const noexcept {
        return opened->layout;
    }
    [[nodiscard]] const std::vector<Refused>& refused() const noexcept {
        return opened->refused;
    }

    /// Handles what is pending and returns.
    void pump() {
        window->pump();
    }
    /// Turns the loop for this long.
    void pumpFor(std::chrono::milliseconds duration) {
        for (const auto until = std::chrono::steady_clock::now() + duration;;) {
            window->pump();
            const auto now = std::chrono::steady_clock::now();
            if (now >= until)
                return;
            std::this_thread::sleep_for(std::min(std::chrono::duration_cast<std::chrono::milliseconds>(until - now), std::chrono::milliseconds(2)));
        }
    }
    void runUntilClosed() {
        window->runUntilClosed();
    }
    /// runUntilClosed(), which a stop request also ends, from any thread: the window closes, as its user would close it.
    void runUntilClosed(const std::stop_token& stop) {
        const std::stop_callback ask{stop, [loop = executor(), made = std::weak_ptr{window}] {
                                         frontend::postToUIThread(loop, [made] {
                                             if (const auto open = made.lock())
                                                 open->close();
                                         });
                                     }};
        window->runUntilClosed();
    }
    /// The loop, for work that another thread posts to the window.
    [[nodiscard]] frontend::UIExecutor executor() const {
        return window->interfaceLoop().executor();
    }
    [[nodiscard]] bool closed() const {
        return window->closed();
    }
    /// Closes the window, as its user would: the session detaches.
    void close() {
        window->close();
        window->pump();
    }
    /// Closes the window and waits, at most `within`, until the engine has given back everything it borrowed. The engine stops
    /// submitting before; what it presents with lives until this returns. False when something is still borrowed.
    [[nodiscard]] bool shutdown(std::chrono::milliseconds within = std::chrono::seconds(5)) {
        close();
        for (const auto limit = std::chrono::steady_clock::now() + within;;) {
            // A little at a time: an image on screen is given back by the loop.
            const auto idle = opened->session.awaitIdle(std::chrono::milliseconds(5));
            if (idle && *idle == graphics::IdleStatus::idle)
                return true;
            if (!idle || std::chrono::steady_clock::now() >= limit)
                return false;
            window->pump();
        }
    }

    void setTitle(const std::string& title) {
        window->setTitle(title);
    }
    /// What the page of this window controls with the window service, for the host: the position, the size, the state, the menus.
    /// `features()` says what this system can do. Interface thread, until the window closes.
    [[nodiscard]] frontend::WindowControlRef windowControl() const {
        return window->windowControl();
    }
    void setFullscreen(bool on) {
        window->setFullscreen(on);
    }
    [[nodiscard]] bool isFullscreen() const {
        return window->isFullscreen();
    }
    /// The scene and the page as the window shows them.
    [[nodiscard]] std::expected<graphics::WindowCapture, std::string> renderContent(std::chrono::milliseconds within = std::chrono::seconds(10)) {
        return window->renderContent(within);
    }
    /// The inputs of the scene, for `InputRouting::regions`.
    void routeInputs(graphics::RoutedInput routed) {
        window->routeInputs(std::move(routed));
    }
    /// Runs a script in the page and gives its value as text; empty without an answer.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within = std::chrono::seconds(10)) {
        return window->evaluate(script, within);
    }
    /// The adapter of this system, for what is not common to the three.
    [[nodiscard]] adapter::Window& native() noexcept {
        return *window;
    }

private:
    Window(std::shared_ptr<adapter::Window> made, Opened result, std::optional<Regions> held)
        : window(std::move(made)), opened(std::make_shared<Opened>(std::move(result))), regions(std::move(held)) { }

    void routeRegions() {
        if (!regions)
            return;
        const auto& state = regions->state;
        state->bind(std::shared_ptr<graphics::Session>{opened, &opened->session});
        state->refresh();
        if (configuration().input == graphics::InputRouting::regions)
            routeInputs({&state->router, [state] {
                             state->refresh();
                             return std::exchange(state->cancelled, {});
                         }});
    }

    std::shared_ptr<adapter::Window> window;
    std::shared_ptr<Opened>          opened;  // before the window goes
    std::optional<Regions>           regions;
};

}  // namespace webfront::scene
