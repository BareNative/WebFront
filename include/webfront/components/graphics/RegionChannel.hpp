// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: Receives the regions the page of the session's view publishes and gives them to the router on the interface thread.
// Thread: thread-safe | Alloc: heap-init
// LLM: ADR-031 section 10.4; the view comes from ui.viewGrant(), never from the page; synchronize() is the host's

// The C++ side of @webfront/regions. An application with an InputRouter adds one channel:
// @code
// RegionChannel<App> channel{router, [&session] { return std::shared_ptr<Session>{std::shared_ptr<void>{}, &session}; }};
// channel.install(app);                       // graphics.regions.attach and graphics.regions.publish
// ...
// channel.synchronize();                      // interface thread: before routing an event, and when the session changed
// @endcode
// An engine that draws under the panels of the page (blurred glass, a shadow) hears the same regions:
// @code
// channel.onRegions([&panels](const RegionSet* regions, const Geometry& geometry) { panels.follow(regions, geometry); });
// @endcode
// synchronize() keeps the router in step with the session (view, surface, suspension, closed page) and tells the page the
// generation and epoch it must measure for. Publications of any other view are refused by Session::defer.

#pragma once

#include "Routing.hpp"
#include "Session.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace webfront::graphics {

namespace detail {

/// A number of the page that stands for a whole one: the bridge would truncate a typed integer parameter.
inline std::uint64_t wholeOfPage(double value, const char* what) {
    constexpr double most = 9007199254740991.0;  // the largest whole number JavaScript counts exactly
    if (!std::isfinite(value) || value != std::floor(value) || value < 0 || value > most)
        throw std::invalid_argument(std::string(what) + " must be a whole number in range");
    return static_cast<std::uint64_t>(value);
}

}  // namespace detail

/// The values of one region: x, y, width, height and kind (0 page, 1 scene, 2 visual), then from version 2 whether it has an
/// appearance (0 or 1) and that appearance: x, y, width, height, radius and opacity.
inline constexpr std::size_t regionValues       = 5;
inline constexpr std::size_t styledRegionValues = 12;

/// The publication of the page: the values of its regions one after the other and, from version 2, the tag of each one.
/// Throws std::invalid_argument for what is not a publication at all; its values are judged by withinBounds() and the router.
[[nodiscard]] inline RegionSet regionSetOfPage(double                     formatVersion,
                                               double                     document,
                                               double                     sequence,
                                               double                     generation,
                                               double                     epoch,
                                               double                     viewportWidth,
                                               double                     viewportHeight,
                                               bool                       modal,
                                               const std::vector<double>& values,
                                               std::vector<std::string>   tags = {}) {
    const bool styled = formatVersion == styledRegionsVersion;
    const auto stride = styled ? styledRegionValues : regionValues;
    if (values.size() % stride != 0)
        throw std::invalid_argument("each region takes " + std::to_string(stride) + " values");
    if (tags.size() != (styled ? values.size() / stride : 0))
        throw std::invalid_argument("each region of a version 2 publication has a tag, possibly empty");
    RegionSet  set;
    const auto format  = detail::wholeOfPage(formatVersion, "version");
    set.version        = format > 0xffffffffU ? 0U : static_cast<std::uint32_t>(format);
    set.document       = detail::wholeOfPage(document, "document");
    set.sequence       = detail::wholeOfPage(sequence, "sequence");
    set.generation     = static_cast<Generation>(detail::wholeOfPage(generation, "generation"));
    set.epoch          = detail::wholeOfPage(epoch, "epoch");
    set.viewportWidth  = viewportWidth;
    set.viewportHeight = viewportHeight;
    set.modal          = modal;
    if (values.size() / stride > maxRegions) {
        set.regions.resize(maxRegions + 1);  // out of bounds, without copying what will be refused
        return set;
    }
    for (std::size_t first = 0; first < values.size(); first += stride) {
        const double kind = values[first + 4];
        const double look = styled ? values[first + 5] : 0;
        if (look != 0 && look != 1)
            throw std::invalid_argument("a region has an appearance or none");
        set.regions.push_back({values[first],
                               values[first + 1],
                               values[first + 2],
                               values[first + 3],
                               kind == 0   ? RegionKind::page
                               : kind == 1 ? RegionKind::scene
                               : kind == 2 ? RegionKind::visual
                                           : static_cast<RegionKind>(0xff),
                               {}});
        if (look == 1)
            set.regions.back().appearance = RegionAppearance{.x       = values[first + 6],
                                                             .y       = values[first + 7],
                                                             .width   = values[first + 8],
                                                             .height  = values[first + 9],
                                                             .radius  = values[first + 10],
                                                             .opacity = values[first + 11],
                                                             .tag     = std::move(tags[first / stride])};
    }
    return set;
}

/// @brief The channel between the page of a session and an InputRouter. `App` is the WebFront application.
///
/// The router is used on the interface thread only, by synchronize() and by the work the channel defers there. The router
/// must outlive the channel; `source` is called from any thread and gives the session, or null while there is none.
template <typename App>
class RegionChannel {
public:
    using UI = typename App::UI;

    RegionChannel(InputRouter& router, std::function<std::shared_ptr<Session>()> source) : state(std::make_shared<State>(router, std::move(source))) { }
    RegionChannel(const RegionChannel&)            = delete;
    RegionChannel& operator=(const RegionChannel&) = delete;
    RegionChannel(RegionChannel&&)                 = delete;
    RegionChannel& operator=(RegionChannel&&)      = delete;
    /// Interface thread: what the page sends afterwards reaches no router.
    ~RegionChannel() {
        state->router   = nullptr;
        state->listener = nullptr;
    }

    void install(App& app) {
        app.cppFunction("graphics.regions.attach", [held = state](UI ui) {
            const auto grant   = ui.viewGrant();
            const auto session = held->source();
            if (!session)
                throw std::runtime_error("the scene has no session yet");
            const auto allowed = session->defer(grant, [held, ui, grant] {
                held->attach(ui, grant);
            });
            if (!allowed)
                throw std::runtime_error(std::string(toString(allowed.error())));
        });
        app.cppFunction("graphics.regions.publish",
                        [held = state](UI                  ui,
                                       double              formatVersion,
                                       double              document,
                                       double              sequence,
                                       double              generation,
                                       double              epoch,
                                       double              viewportWidth,
                                       double              viewportHeight,
                                       bool                modal,
                                       std::vector<double> values) {
                            receive(held, ui, [&] {
                                return regionSetOfPage(formatVersion, document, sequence, generation, epoch, viewportWidth, viewportHeight, modal, values);
                            });
                        });
        app.cppFunction(
            "graphics.regions.publishStyled",
            [held = state](UI                       ui,
                           double                   formatVersion,
                           double                   document,
                           double                   sequence,
                           double                   generation,
                           double                   epoch,
                           double                   viewportWidth,
                           double                   viewportHeight,
                           bool                     modal,
                           std::vector<double>      values,
                           std::vector<std::string> tags) {
                receive(held, ui, [&] {
                    return regionSetOfPage(formatVersion, document, sequence, generation, epoch, viewportWidth, viewportHeight, modal, values, std::move(tags));
                });
            });
    }

    /// Interface thread. `listener` is called there for each publication the router accepted, with the geometry it was
    /// measured for, then with null once when the regions are dropped: the page closed, was replaced or published something
    /// refused, or the surface was lost. A change of geometry alone drops nothing: the page publishes again. A listener set
    /// while regions are in force hears them at once; it replaces the previous one, and an empty one removes it.
    /// It must not throw, and what it is given lives as long as the call.
    void onRegions(std::function<void(const RegionSet*, const Geometry&)> listener) {
        const auto held = state;  // the listener may end the channel
        held->listener  = nullptr;
        held->tellIfDropped();
        held->listener = listener ? std::make_shared<Listener>(std::move(listener)) : nullptr;
        held->tell();
    }

    /// Interface thread. Brings the router up to date with the session and the publishing page, and returns the contacts of
    /// the page cancelled since the last call, including while a publication was handled: the adapter cancels them in the
    /// web view.
    std::vector<ContactId> synchronize() {
        const auto held = state;  // the listener may end the channel
        held->synchronize();
        return std::exchange(held->cancelled, {});
    }

private:
    using Listener = std::function<void(const RegionSet*, const Geometry&)>;
    /// Regions, and the geometry they were measured for.
    using Measured = std::pair<RegionSet, Geometry>;
    struct State;

    /// Any thread: judges what a page sent, and gives it to the router on the interface thread.
    template <typename Read>
    static void receive(const std::shared_ptr<State>& held, const UI& ui, Read&& read) {
        const auto grant   = ui.viewGrant();
        const auto session = held->source();
        if (!session)
            throw std::runtime_error("the scene has no session yet");
        RegionSet set;
        try {
            set = read();
        } catch (const std::invalid_argument&) {
            // Not a publication at all: what the view published before can no longer be trusted either.
            static_cast<void>(session->defer(grant, [held, sender = grant.open] {
                if (held->router && held->attached(sender)) {
                    held->router->reject("the last publication of the page could not be read");
                    held->tellIfDropped();
                }
            }));
            throw;
        }
        const bool valid   = supportedRegionsVersion(set.version) && withinBounds(set);
        set.view           = grant.view;
        const auto allowed = session->defer(grant, [held, set = std::move(set), sender = grant.open] {
            if (held->attached(sender))
                held->publish(set);
        });
        if (!allowed)
            throw std::runtime_error(std::string(toString(allowed.error())));
        // Told to the page at once; the router drops what it had when its turn comes.
        if (!valid)
            throw std::invalid_argument("the regions are out of bounds or of another version");
    }

    struct State {
        State(InputRouter& used, std::function<std::shared_ptr<Session>()> sessions) : router(&used), source(std::move(sessions)) { }

        InputRouter*                              router;
        std::function<std::shared_ptr<Session>()> source;
        std::optional<UI>                         page{};
        webfront::ViewGrant                       grant{};
        std::uint64_t                             announced{0};
        bool                                      suspended{false};
        std::vector<ContactId>                    cancelled{};  ///< Not yet taken by the host.
        std::shared_ptr<Listener>                 listener{};   ///< Shared: a call survives its replacement.
        std::shared_ptr<const Measured>           latest{};     ///< The regions accepted last, until they are dropped.

        void take(const std::vector<ContactId>& more) {
            cancelled.insert(cancelled.end(), more.begin(), more.end());
        }

        /// Interface thread: the regions accepted last, if they still stand.
        void tell() {
            const auto regions = latest;  // the listener may lose them, and replace itself
            if (const auto call = listener; regions && call)
                (*call)(&regions->first, regions->second);
        }
        void tellIfDropped() {
            if (!router || !latest)
                return;
            const auto now = router->regionsState();
            if (router->generation() != 0 && now != RegionsState::absent && now != RegionsState::refused)
                return;
            latest = nullptr;
            if (const auto call = listener)
                (*call)(nullptr, Geometry{router->surfaceGeometry()});
        }

        void synchronize() {
            follow();
            tellIfDropped();
        }
        void follow() {
            if (!router)
                return;
            const auto session = source();
            if (!session || !session->attached()) {
                if (router->viewId() != 0 || router->generation() != 0) {
                    take(router->release(ReleaseCause::detached));
                    take(router->view(0));
                }
                page.reset();
                return;
            }
            take(router->view(session->view()));
            const auto snapshot = session->surface().snapshot();
            if (snapshot.generation == 0) {
                if (router->generation() != 0)
                    take(router->release(ReleaseCause::surfaceLost));
            } else if (snapshot.geometry)
                router->surface(snapshot.generation, *snapshot.geometry);
            const bool stopped = snapshot.state == SurfaceState::suspended;
            if (stopped && !suspended)
                take(router->release(ReleaseCause::suspended));
            suspended = stopped;
            if (page && !grant.connected()) {
                take(router->release(ReleaseCause::disconnected));
                page.reset();
            }
            if (page && router->epoch() != announced)
                announce();
        }

        /// Interface thread. A new page (a reload, a reconnection) starts without the regions of the one it replaces.
        void attach(const UI& ui, const webfront::ViewGrant& proof) {
            if (!router)
                return;
            synchronize();
            if (page && router)  // null: the listener ended the channel
                take(router->release(ReleaseCause::disconnected));
            tellIfDropped();
            if (!router)
                return;
            page  = ui;
            grant = proof;
            announce();
        }

        /// Whether a publication comes from the connection attached last: a replaced one has nothing more to say.
        [[nodiscard]] bool attached(const std::shared_ptr<const std::atomic<bool>>& connection) const noexcept {
            return page && grant.open == connection;
        }

        /// Interface thread.
        void publish(const RegionSet& set) {
            if (!router)
                return;
            synchronize();
            if (!router)  // the listener ended the channel
                return;
            const auto verdict = router->publish(set);
            if (verdict == RegionsVerdict::accepted) {
                latest = std::make_shared<const Measured>(set, router->surfaceGeometry());
                tell();
            } else if (verdict == RegionsVerdict::staleEpoch && page)
                announce();
            tellIfDropped();
        }

        void announce() {
            announced = router->epoch();
            try {
                page->jsFunction("webfrontRegions.epoch")(static_cast<double>(router->generation()), static_cast<double>(announced));
            } catch (...) {
                // A page that closed meanwhile has nothing to publish; its closure is seen at the next synchronization.
            }
        }
    };

    std::shared_ptr<State> state;
};

}  // namespace webfront::graphics
