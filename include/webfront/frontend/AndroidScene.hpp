// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — frontend
// Role: The container of a native scene in an Android activity, written against the host's port: the window's life, the wait before it goes, the view.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031 on Android, with no JNI (AndroidSurface.hpp has it) and no graphics SDK; surfaceDestroyed() returns only once the engine gave the window back

// What an activity does to a surface, turned into the events of a graphics session:
//
//  - `surfaceShown()` announces the window, or its new size;
//  - `surfaceDestroyed()` revokes it and **waits until the engine gave it back**: Android takes the window when the callback returns. An
//    engine that never returns its borrow blocks the main thread, as it would without WebFront; the wait is written in the log each second;
//  - `stopped()` and `started()` suspend and resume the session: nothing is lent while the activity cannot be seen;
//  - `destroyed()` ends the container. For good, the session is detached; otherwise (a rotation, the system's recreation) the view and its
//    proof go and the application gives the scene of the next activity to `Session::remount()`.
//
// One scene is one activity's, and mounts one view.

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../components/graphics/Desktop.hpp"
#include "../ContentPolicy.hpp"
#include "AndroidInput.hpp"
#include "AndroidSession.hpp"
#include "EmbeddedFrontend.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#if !defined(_WIN32)

namespace webfront::frontend::androidsurface {

/// @brief Where the page is.
enum class Layout : std::uint8_t {
    beside,  ///< The scene and the page share the window: one above the other when it is upright, side by side when it is wide.
    over,    ///< The page covers the scene, on a transparent background.
};

/// @brief What the system says of the surface: its size in pixels, and where the bars and the cut-outs cover it.
struct Placement {
    int              width{0};
    int              height{0};
    double           density{1};    ///< Pixels per density-independent pixel, the CSS pixel of the page.
    double           refreshHz{0};  ///< 0: not known.
    graphics::Insets covered{};     ///< In pixels.
    graphics::Insets page{};        ///< In pixels: what the page over the surface leaves free on each side.
    bool             visible{true};

    friend bool operator==(const Placement&, const Placement&) = default;

    [[nodiscard]] graphics::Geometry geometry() const {
        graphics::Geometry value;
        value.bounds   = {.x = 0, .y = 0, .width = width / density, .height = height / density};
        value.scale    = density;
        value.safeArea = {.top = covered.top / density, .left = covered.left / density, .bottom = covered.bottom / density, .right = covered.right / density};
        value.visible  = visible;
        if (page != graphics::Insets{})
            value.page = graphics::LogicalRect{.x      = page.left / density,
                                               .y      = page.top / density,
                                               .width  = std::max(0.0, width - page.left - page.right) / density,
                                               .height = std::max(0.0, height - page.top - page.bottom) / density};
        // The window is upright for the activity whatever the device's orientation: nothing is left to turn.
        value.rotation = graphics::Rotation::none;
        if (refreshHz > 0)
            value.refreshHz = refreshHz;
        return value;
    }
};

/// @brief What a scene asks of the Java side. The JNI adapter implements it over `org.webfront.android.WebFrontScene`, the tests over a double.
class ScenePort {
public:
    ScenePort()                            = default;
    ScenePort(const ScenePort&)            = delete;
    ScenePort& operator=(const ScenePort&) = delete;
    virtual ~ScenePort()                   = default;

    /// One more reference on a native window, and one less (`ANativeWindow_acquire`, `ANativeWindow_release`).
    virtual void acquire(void* window) = 0;
    virtual void release(void* window) = 0;
    /// Loads `url` in the web view of the scene. Throws when it cannot.
    [[nodiscard]] virtual std::unique_ptr<graphics::MountedView> mountPage(const std::string& url, const ViewOptions& options) = 0;
    /// Whether the contacts of the activity go through `Scene::motion()`, from the next gesture on, instead of all going to the page.
    virtual void route(bool on) = 0;
    /// A line for the system's log.
    virtual void note(const std::string& line) = 0;
};

struct Options {
    Layout layout{Layout::over};
    /// The way to the application's pages and bridge without a socket (`BasicWF::directViewAccess()`, with `WebFrontConfig::directView`).
    std::shared_ptr<const DirectAccess> direct{};
    /// The rules every navigation of the page obeys.
    ContentPolicy contentPolicy{};
    /// Not empty: the scene offers no surface and says this, as a device where the application found no usable GPU.
    std::string refuseSurface{};
};

/// @brief The address of a page of the application, for `graphics::AttachOptions::url`.
[[nodiscard]] inline std::string pageUrl(std::string_view page) {
    return std::string(detail::android::engineOrigin) + "/" + std::string(page);
}

/// @brief The container of one activity: a native surface and the page beside it or over it. Everything runs on the main thread.
class Scene : public graphics::DesktopContainer {
public:
    Scene(std::shared_ptr<ScenePort> given, Options asked) : port(std::move(given)), options(std::move(asked)) {
        if (!port)
            throw std::invalid_argument("An Android scene needs its host");
    }
    Scene(const Scene&)            = delete;
    Scene& operator=(const Scene&) = delete;
    ~Scene() override {
        destroyed(true);
    }

    graphics::Offer offer() override {
        if (gone)
            return graphics::Offer::none("the activity of the scene was destroyed");
        if (!options.refuseSurface.empty())
            return graphics::Offer::none(options.refuseSurface);
        graphics::Offer result;
        if (options.layout == Layout::over) {
            // The page covers the scene: it receives the touches and relays the scene's actions, unless the application routes them.
            result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::page});
            if (input)
                result.configurations.push_back({graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::regions});
        } else
            result.configurations.push_back({graphics::Composition::adjacentViewport, graphics::Presentation::nativeTarget, graphics::InputRouting::toolkit});
        return result;
    }

    /// Verified with the events the system of an emulator injects: no real finger, pen nor mouse (docs/ANDROID.md).
    graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        using graphics::InputSupport;
        if (options.layout != Layout::over)
            return {};
        if (routing == graphics::InputRouting::regions)
            return {.mouse = InputSupport::routed, .touch = InputSupport::routed, .pen = InputSupport::routed};
        if (routing == graphics::InputRouting::page)
            return {.mouse = InputSupport::unverified, .touch = InputSupport::pageOnly, .pen = InputSupport::unverified};
        return {};
    }

    /// The page over the scene only, before the session is attached or its scene remounted: `InputRouting::regions` is then offered, and
    /// nothing is routed for a session that took another one. From the next gesture on, a contact that starts outside the regions of
    /// `routed`'s router is the scene's, while the others stay the page's: one finger may hold a button of the page and two others turn the
    /// scene. An empty `routed` gives the page everything again. The keyboard and the screen reader stay the page's.
    void routeInputs(graphics::RoutedInput routed) {
        if (input)
            static_cast<void>(input.router->release(graphics::ReleaseCause::detached));
        split.withdraw();
        input = options.layout == Layout::over && !gone ? std::move(routed) : graphics::RoutedInput{};
        follow();
    }
    /// A MotionEvent of the activity, and what of it is the page's.
    [[nodiscard]] PagePart motion(const Motion& event) {
        return split.motion(following ? input : graphics::RoutedInput{}, event);
    }

    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override {
        if (gone || mounted)
            throw std::logic_error("AndroidSurface: a scene mounts one view; the next activity makes its own scene");
        if (!options.direct)
            throw std::logic_error("AndroidSurface: the pages of an Android scene come from the application's own origin: set WebFrontConfig::directView "
                                   "and give Options::direct");
        const webfront::detail::BoundContentPolicy policy(request.url, options.contentPolicy);
        const auto                                 load = graphics::planViewLoad(request, policy);
        if (!load)
            throw std::invalid_argument("AndroidSurface: " + load.error());
        ViewOptions view;
        view.contentPolicy = options.contentPolicy;
        view.launch        = request.launch;
        view.launch.direct = options.direct;
        auto page          = port->mountPage(load->url, view);
        mounted            = page != nullptr;
        byRegions          = request.configuration.input == graphics::InputRouting::regions;
        follow();
        return page;
    }

    /// A session watches the scene: it is told at once of the surface the activity already has, and of its suspension.
    [[nodiscard]] std::unique_ptr<graphics::Subscription> watch(std::weak_ptr<graphics::ContainerEvents> events) override {
        auto subscription = DesktopContainer::watch(std::move(events));
        if (hidden)
            windowSuspended();
        if (window)
            announce();
        return subscription;
    }

    // ---- what the activity does, on the main thread ----

    /// The system made the surface, or changed its size, its margins or its rate. `surface` is an `ANativeWindow*` the scene keeps a reference on.
    void surfaceShown(void* surface, const Placement& at) {
        if (gone || !surface)
            return;
        if (window == surface) {
            if (placement == at)
                return;
            placement = at;
            if (lender)
                windowResized(at.geometry());
            else
                announce();
            return;
        }
        surfaceDestroyed();  // a window the system replaced without a word
        port->acquire(surface);
        window    = surface;
        placement = at;
        announce();
    }

    /// The system takes the surface back when this returns: it is revoked, and the engine has given it back.
    void surfaceDestroyed() {
        if (!window)
            return;
        windowSurfaceLost("the activity lost its surface");
        if (const auto held = std::exchange(lender, nullptr)) {
            unsigned waited = 0;
            for (;;) {
                const auto found = held->awaitRelease(generation, std::chrono::seconds(1));
                if (!found || *found == graphics::IdleStatus::idle)
                    break;
                if (*found == graphics::IdleStatus::presenting) {
                    // The loss was not recorded, which only a session that ended meanwhile explains: it no longer lends the surface.
                    static_cast<void>(held->surfaceLost(generation, "the activity lost its surface"));
                    if (++waited > 1)
                        break;
                    continue;
                }
                port->note("the engine still holds the surface that the system takes back, after " + std::to_string(++waited) + " s");
            }
        }
        port->release(std::exchange(window, nullptr));
    }

    /// The activity is no longer visible (`onStop`): nothing is lent any more, whether or not the surface goes.
    void stopped() {
        if (std::exchange(hidden, true) || gone)
            return;
        windowSuspended();
    }
    void started() {
        if (!std::exchange(hidden, false) || gone)
            return;
        windowResumed();
    }

    /// The activity is destroyed. `forGood` (it finishes): the session is detached. Otherwise it keeps its surface-less state for `remount()`.
    void destroyed(bool forGood) {
        if (gone)
            return;
        if (input)
            routeInputs({});
        gone = true;
        surfaceDestroyed();
        if (forGood)
            windowClosed();
        else
            windowLost();
    }

    /// Whether the activity was destroyed: the scene offers nothing any more.
    [[nodiscard]] bool ended() const noexcept {
        return gone;
    }

private:
    /// Tells the activity whether its contacts come here: with a router, for a session that chose the regions.
    void follow() {
        if (const bool now = byRegions && input; now != std::exchange(following, now))
            port->route(now);
    }
    void announce() {
        const auto at = window;
        port->acquire(at);
        graphics::NativeSurface surface;
        surface.kind     = graphics::SurfaceKind::androidNativeWindow;
        surface.handle   = at;
        surface.geometry = placement.geometry();
        surface.release  = [port = port, at] {
            port->release(at);
        };
        lender = nullptr;
        if (const auto made = windowSurface(std::move(surface))) {
            generation = *made;
            lender     = windowEvents();
        }
    }

    const std::shared_ptr<ScenePort>           port;
    const Options                              options;
    void*                                      window{nullptr};
    Placement                                  placement{};
    graphics::RoutedInput                      input{};
    MotionSplit                                split{};
    bool                                       byRegions{false};  // what the session chose
    bool                                       following{false};  // told to the activity
    graphics::Generation                       generation{0};
    std::shared_ptr<graphics::ContainerEvents> lender;            // of the surface announced now: it answers even once the session left
    bool                                       hidden{false};
    bool                                       mounted{false};
    bool                                       gone{false};
};

}  // namespace webfront::frontend::androidsurface

#endif  // !defined(_WIN32)
