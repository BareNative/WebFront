// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — frontend
// Role: The container of a native scene in a UIKit view controller, written against its host's port: the layer's life, the background, the touches.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031 on iOS, with no Objective-C (UIKitSurface.hpp has it) and no graphics SDK; background() returns once the engine left the layer

// What a scene of UIKit does to its layer, turned into the events of a graphics session:
//
//  - `shown()` announces the layer, or its new size, margins or rate;
//  - `background()` suspends the session, **waits until the engine gave its frame back**, at most `Options::patience`, then runs the
//    application's `Options::quiesce`: the system forbids the GPU once the callback returned. The layer stays announced;
//  - `foreground()` resumes it, with the same surface;
//  - `destroyed()` ends the container. For good (the scene was disconnected), the session is detached; otherwise the view and its proof go
//    and the application gives the container of the next view controller to `Session::remount()`.
//
// UIKit splits the touches by itself: a view over the page answers for the points of the scene only, so that a touch belongs to one view
// from its start to its end. `takes()` is that answer, and `touched()` the touches it received.

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../components/graphics/Desktop.hpp"
#include "../components/graphics/NativeInput.hpp"
#include "../ContentPolicy.hpp"
#include "EmbeddedFrontend.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront::frontend::uikitsurface {

/// @brief Where the page is.
enum class Layout : std::uint8_t {
    beside,  ///< The scene and the page share the view: one above the other when it is upright, side by side when it is wide.
    over,    ///< The page covers the scene, on a transparent background.
};

/// @brief What UIKit says of the scene's view, in points.
struct Placement {
    double           width{0};
    double           height{0};
    double           scale{1};      ///< Pixels per point.
    double           refreshHz{0};  ///< The highest rate of the screen; 0: not known.
    graphics::Insets covered{};     ///< The safe area: what the bars, the corners and the sensors cover.
    bool             visible{true};

    friend bool operator==(const Placement&, const Placement&) = default;

    [[nodiscard]] graphics::Geometry geometry() const {
        graphics::Geometry value;
        value.bounds   = {.x = 0, .y = 0, .width = width, .height = height};
        value.scale    = scale;
        value.safeArea = covered;
        value.visible  = visible;
        // The view turns with the interface: nothing is left to turn.
        value.rotation = graphics::Rotation::none;
        if (refreshHz > 0)
            value.refreshHz = refreshHz;
        return value;
    }
};

/// @brief A touch of the view over the page, as UIKit tells it.
struct Touch {
    const void*            touch{nullptr};  ///< The `UITouch`, the same object from its start to its end.
    graphics::PointerType  type{graphics::PointerType::touch};
    graphics::PointerPhase phase{graphics::PointerPhase::moved};
    graphics::Point        at{};          ///< Points of the scene.
    std::optional<double>  pressure{};    ///< 0 to 1, when the device measures it.
    std::uint32_t          buttons{0};    ///< Of a pointer: bit 0 the primary one, bit 1 the secondary one.
    std::uint8_t           modifiers{0};  ///< Bits of `graphics::modifier`.
};

/// @brief What a scene asks of UIKit. `UIKitSurface.hpp` implements it, the tests over a double.
class ScenePort {
public:
    ScenePort()                            = default;
    ScenePort(const ScenePort&)            = delete;
    ScenePort& operator=(const ScenePort&) = delete;
    virtual ~ScenePort()                   = default;

    /// One more reference on the layer, and one less.
    virtual void retain(void* layer)  = 0;
    virtual void release(void* layer) = 0;
    /// Loads `url` in a web view of the scene. Throws when it cannot.
    [[nodiscard]] virtual std::unique_ptr<graphics::MountedView> mountPage(const std::string& url, const ViewOptions& options) = 0;
    /// Whether the view over the page asks `Scene::takes()`, instead of leaving every touch to the page.
    virtual void route(bool on) = 0;
    /// The scene ended: its views leave the view controller.
    virtual void removed() = 0;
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
    /// Runs when the scene goes to the background and its layer is idle, before the system's callback returns: stop the other work of the
    /// engine on the GPU, which WebFront does not know of, and return once its queues are empty.
    std::function<void()> quiesce{};
    /// How long the background may wait for the engine to give its frame back: the system ends an application whose callback lasts a few seconds.
    std::chrono::milliseconds patience{2000};
};

/// @brief The address of a page of the application, for `graphics::AttachOptions::url`.
[[nodiscard]] inline std::string pageUrl(std::string_view page) {
    return std::string(webfront::detail::directOrigin) + "/" + std::string(page);
}

/// @brief The container of one view controller: a Metal layer and the page beside it or over it. Everything runs on the main thread.
class Scene : public graphics::DesktopContainer {
public:
    Scene(std::shared_ptr<ScenePort> given, Options asked) : port(std::move(given)), options(std::move(asked)) {
        if (!port)
            throw std::invalid_argument("A UIKit scene needs its host");
    }
    Scene(const Scene&)            = delete;
    Scene& operator=(const Scene&) = delete;
    ~Scene() override {
        destroyed(true);
    }

    graphics::Offer offer() override {
        if (gone)
            return graphics::Offer::none("the view controller of the scene is gone");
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

    /// Nothing is claimed of the regions: no real nor injected touch crossed UIKit in a test (docs/IOS.md). The hover and the wheel of a
    /// pointer stay the page's where it has a region, and nobody's elsewhere.
    graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        if (options.layout == Layout::over && routing == graphics::InputRouting::page)
            return {.mouse = graphics::InputSupport::unverified, .touch = graphics::InputSupport::pageOnly, .pen = graphics::InputSupport::unverified};
        return {};
    }

    /// The page over the scene only, before the session is attached or its scene remounted: `InputRouting::regions` is then offered, and
    /// nothing is routed for a session that took another one. A touch that starts outside the regions of `routed`'s router is the scene's
    /// until its end, while the others are the page's at the same time. An empty `routed` gives the page everything again. The keyboard
    /// and VoiceOver stay the page's.
    void routeInputs(graphics::RoutedInput routed) {
        if (input)
            static_cast<void>(input.router->release(graphics::ReleaseCause::detached));
        contacts.clear();
        input = options.layout == Layout::over && !gone ? std::move(routed) : graphics::RoutedInput{};
        follow();
    }
    /// Whether a touch that starts at `at`, in points of the scene, is the scene's: what the view over the page answers to UIKit.
    [[nodiscard]] bool takes(graphics::Point at) {
        if (!following || at.x < 0 || at.y < 0 || at.x >= placement.width || at.y >= placement.height)
            return false;
        static_cast<void>(input.update());
        return input.router->recipientAt(at) == graphics::Recipient::scene;
    }
    /// A touch the view over the page received: its start, its moves and its end.
    void touched(const Touch& event) {
        using graphics::PointerPhase;
        if (!following)
            return;
        auto contact = contacts.find(event.touch);
        if (event.phase == PointerPhase::began) {
            if (contact == contacts.end())
                contact = contacts.emplace(event.touch, 0).first;
            contact->second = ++lastContact;
        }
        if (contact == contacts.end())
            return;  // it began before the application routed the touches
        const bool    down    = event.phase == PointerPhase::began || event.phase == PointerPhase::moved;
        std::uint32_t buttons = event.buttons;
        if (event.type != graphics::PointerType::mouse || buttons == 0)
            buttons |= 1U;  // a finger or a tip that touches is the primary button
        static_cast<void>(input.router->pointer({.contact   = contact->second,
                                                 .type      = event.type,
                                                 .phase     = event.phase,
                                                 .position  = event.at,
                                                 .buttons   = down ? buttons : 0U,
                                                 .pressure  = event.pressure,
                                                 .time      = std::chrono::steady_clock::now().time_since_epoch(),
                                                 .modifiers = event.modifiers}));
        if (!down)
            contacts.erase(contact);
    }

    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override {
        if (gone || mounted)
            throw std::logic_error("UIKitSurface: a scene mounts one view; the next view controller makes its own scene");
        if (!options.direct)
            throw std::logic_error("UIKitSurface: the pages of a scene come from the application's own scheme: set WebFrontConfig::directView "
                                   "and give Options::direct");
        const webfront::detail::BoundContentPolicy policy(request.url, options.contentPolicy);
        const auto                                 load = graphics::planViewLoad(request, policy);
        if (!load)
            throw std::invalid_argument("UIKitSurface: " + load.error());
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

    /// A session watches the scene: it is told at once of the layer it already has, and of its suspension.
    [[nodiscard]] std::unique_ptr<graphics::Subscription> watch(std::weak_ptr<graphics::ContainerEvents> events) override {
        auto subscription = DesktopContainer::watch(std::move(events));
        if (hidden)
            windowSuspended();
        if (layer)
            announce();
        return subscription;
    }

    // ---- what UIKit does, on the main thread ----

    /// The view of the scene was laid out: its layer (a `CAMetalLayer*`, which the scene keeps a reference on) and its place.
    void shown(void* metalLayer, const Placement& at) {
        if (gone || !metalLayer)
            return;
        if (layer == metalLayer) {
            if (placement == at)
                return;
            placement = at;
            if (lender)
                windowResized(at.geometry());
            else
                announce();
            return;
        }
        withdraw("the scene has another layer");
        port->retain(metalLayer);
        layer     = metalLayer;
        placement = at;
        announce();
    }

    /// The view of the scene has no layer any more: `why` goes into the diagnostic of the session, which stays attached.
    void lost(const std::string& why) {
        withdraw(why);
    }

    /// The scene went to the background (`sceneDidEnterBackground`): when this returns the engine uses the GPU no more, or the log says it does.
    void background() {
        if (std::exchange(hidden, true) || gone)
            return;
        windowSuspended();
        awaitEngine();
        if (options.quiesce)
            options.quiesce();
    }
    /// The scene comes back (`sceneWillEnterForeground`).
    void foreground() {
        if (!std::exchange(hidden, false) || gone)
            return;
        windowResumed();
    }

    /// The scene ends. `forGood` (it was disconnected, or its window closed): the session is detached. Otherwise it stays for `remount()`.
    /// Returns as `background()` does, once the engine gave its frame back or `Options::patience` is over.
    void destroyed(bool forGood) {
        if (gone)
            return;
        if (input)
            routeInputs({});
        gone = true;
        withdraw("the scene lost its layer");
        if (forGood)
            windowClosed();
        else
            windowLost();
        if (!hidden)
            awaitEngine();  // nothing tells this scene of the background any more
        port->removed();
    }

    /// Whether the scene ended: it offers nothing any more.
    [[nodiscard]] bool ended() const noexcept {
        return gone;
    }

private:
    /// A surface announced to a session, which its engine may still hold once the scene took it back.
    struct Lent {
        std::shared_ptr<graphics::ContainerEvents> lender;
        graphics::Generation                       generation{0};

        [[nodiscard]] bool released(std::chrono::milliseconds patience) const {
            const auto found = lender->awaitRelease(generation, patience);
            return !found || *found != graphics::IdleStatus::timedOut;
        }
    };

    /// Tells the view over the page whether it has points: with a router, for a session that chose the regions.
    void follow() {
        if (const bool now = byRegions && input; now != std::exchange(following, now))
            port->route(now);
    }
    void announce() {
        const auto at = layer;
        port->retain(at);
        graphics::NativeSurface surface;
        surface.kind     = graphics::SurfaceKind::uiKitLayer;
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
    /// The layer is no longer the scene's. An engine that still draws in it keeps it alive: the reference of the surface goes with its last borrow.
    void withdraw(const std::string& why) {
        if (!layer)
            return;
        windowSurfaceLost(why);
        if (lender) {
            std::erase_if(withdrawn, [](const Lent& each) {
                return each.released({});
            });
            withdrawn.push_back({std::exchange(lender, nullptr), generation});
        }
        port->release(std::exchange(layer, nullptr));
    }
    /// Waits for the frames the engine holds, in the layer of now and in those that were withdrawn, even once the session left this scene.
    void awaitEngine() {
        const auto deadline = std::chrono::steady_clock::now() + options.patience;
        const auto released = [&](const Lent& each) {
            return each.released(
                std::max(std::chrono::milliseconds{0}, std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())));
        };
        std::erase_if(withdrawn, released);
        if ((lender && !released({lender, generation})) || !withdrawn.empty())
            port->note("the engine still draws in a layer of the scene, after " + std::to_string(options.patience.count())
                       + " ms: the system may end an application that does so in the background");
    }

    const std::shared_ptr<ScenePort>           port;
    const Options                              options;
    void*                                      layer{nullptr};
    Placement                                  placement{};
    graphics::RoutedInput                      input{};
    std::map<const void*, graphics::ContactId> contacts;          // the touches down in the scene
    graphics::ContactId                        lastContact{0};
    bool                                       byRegions{false};  // what the session chose
    bool                                       following{false};  // told to the view over the page
    graphics::Generation                       generation{0};
    std::shared_ptr<graphics::ContainerEvents> lender;            // of the surface announced now: it answers even once the session left
    std::vector<Lent>                          withdrawn;         // the surfaces before it that the engine may still hold
    bool                                       hidden{false};
    bool                                       mounted{false};
    bool                                       gone{false};
};

}  // namespace webfront::frontend::uikitsurface
