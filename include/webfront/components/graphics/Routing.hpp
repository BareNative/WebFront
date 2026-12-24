// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: The router of a superposed page and scene: who owns a contact, a hover, a scroll or a gesture (ADR-031).
// Thread: ui-loop | Alloc: heap-init
// LLM: ADR-031 section 10; adapters translate their events and obey the Route; no SDK, no toolkit, no page round trip

// An adapter offering InputRouting::regions keeps one router beside its window:
// @code
// auto scene  = std::make_shared<SceneInputQueue>(256, [&engine] { engine.wake(); });
// InputRouter router{scene};
// router.view(viewId);                          // the mounted view
// router.surface(generation, geometry);         // each surface and each geometry
// const auto route = router.pointer(event);     // from the toolkit's callback
// if (route.to == Recipient::page)
//     forwardToWebView(nativeEvent);            // nothing to do for the scene: it is queued
// for (auto contact : router.release(ReleaseCause::focusLost))
//     cancelInWebView(contact);
// @endcode

#pragma once

#include "Input.hpp"
#include "Regions.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace webfront::graphics {

enum class Recipient : std::uint8_t {
    none,   ///< Nobody: the event is to be swallowed.
    page,   ///< The adapter gives it to the web view.
    scene,  ///< The router has queued it for the engine.
};

/// @brief What the adapter does with one event.
struct Route {
    Recipient to{Recipient::none};
    bool      leavePage{false};        ///< The hover left the page: tell the web view its pointer is gone.
    bool      cancelledInPage{false};  ///< A contact of the same identifier was still the page's: cancel it there first.
};

/// @brief Why contacts, hover, scrolls and gestures are taken back (ADR-031, section 10.3).
enum class ReleaseCause : std::uint8_t {
    focusLost,
    suspended,
    surfaceLost,
    viewReplaced,
    disconnected,
    detached,
};

enum class RegionsState : std::uint8_t {
    absent,   ///< None published since the view, the document or the connection changed.
    valid,
    stale,    ///< Published for another surface or geometry.
    refused,  ///< The last publication was out of bounds or of another version.
};

/// @brief A rectangle of the page on the surface, in pixels of its natural orientation, not rounded.
struct SceneRect {
    double x{0};
    double y{0};
    double width{0};
    double height{0};

    bool operator==(const SceneRect&) const = default;
};

/// Pixels of the surface for one CSS pixel of the page that published `set`, measured for `geometry`: for a radius.
[[nodiscard]] inline double scenePixelsPerCssPixel(const RegionSet& set, const Geometry& geometry) noexcept {
    return set.viewportWidth > 0 ? geometry.scale * geometry.bounds.width / set.viewportWidth : 0;
}

/// Where a rectangle of the page that published `set` is on the surface described by `geometry`: a region, or the box of its
/// appearance.
[[nodiscard]] inline SceneRect sceneRect(const RegionSet& set, const Geometry& geometry, double x, double y, double width, double height) noexcept {
    if (set.viewportWidth <= 0 || set.viewportHeight <= 0)
        return {};
    const auto corner = [&](double cssX, double cssY) {
        return scenePoint(
            geometry,
            {geometry.bounds.x + cssX * geometry.bounds.width / set.viewportWidth, geometry.bounds.y + cssY * geometry.bounds.height / set.viewportHeight});
    };
    const auto first = corner(x, y), last = corner(x + width, y + height);
    return {.x      = std::min(first.pixelX, last.pixelX),
            .y      = std::min(first.pixelY, last.pixelY),
            .width  = std::fabs(last.pixelX - first.pixelX),
            .height = std::fabs(last.pixelY - first.pixelY)};
}

class InputRouter {
public:
    /// Documents of one view that are remembered; beyond, a new document is refused and the page keeps everything.
    static constexpr std::size_t rememberedDocuments = 4096;

    explicit InputRouter(std::shared_ptr<SceneInputQueue> sceneQueue) : scene(std::move(sceneQueue)) { }

    /// The surface and its geometry, at each publication and change. A change of generation takes the scene's inputs
    /// back; a change of generation, size, scale, rotation or safe area starts a new epoch, which makes the regions
    /// stale until the page publishes again.
    void surface(Generation published, const Geometry& shape) {
        const bool replaced = published != current;
        if (replaced && current != 0)
            cancelScene();
        const bool reshaped = replaced || shape.bounds.width != geometry.bounds.width || shape.bounds.height != geometry.bounds.height
                              || shape.scale != geometry.scale || shape.rotation != geometry.rotation || shape.safeArea != geometry.safeArea;
        current             = published;
        geometry            = shape;
        if (reshaped)
            newEpoch();
    }
    /// The mounted view, 0 for none. A change takes the page's contacts back and drops the regions.
    std::vector<ContactId> view(ViewId next) {
        if (next == mounted)
            return {};
        auto cancelled = mounted != 0 ? release(ReleaseCause::viewReplaced) : std::vector<ContactId>{};
        mounted        = next;
        judged         = {};
        superseded.clear();
        return cancelled;
    }
    /// Takes back what `cause` affects. Returns the page's contacts, for the adapter to cancel them in the web view.
    std::vector<ContactId> release(ReleaseCause cause) {
        const bool             fromScene = cause != ReleaseCause::viewReplaced && cause != ReleaseCause::disconnected;
        const bool             fromPage  = cause != ReleaseCause::surfaceLost;
        std::vector<ContactId> cancelled;
        if (fromScene)
            cancelScene();
        if (fromPage)
            cancelled = cancelPage();
        if (cause == ReleaseCause::surfaceLost) {
            current = 0;
            newEpoch();
        }
        if (cause == ReleaseCause::viewReplaced || cause == ReleaseCause::disconnected || cause == ReleaseCause::detached)
            dropRegions(cause == ReleaseCause::disconnected ? "the page disconnected" : "the view was replaced or detached");
        return cancelled;
    }

    /// Judges a publication (section 10.4). Only an accepted one, or a refusal for its values, changes the regions.
    RegionsVerdict publish(const RegionSet& set) {
        if (mounted == 0 || set.view != mounted)
            return RegionsVerdict::foreignView;
        if (current == 0 || set.generation != current || set.epoch != epochNumber)
            return RegionsVerdict::staleEpoch;
        if (!newer(set))
            return RegionsVerdict::staleSequence;
        remember(set);
        if (!supportedRegionsVersion(set.version)) {
            refuse(RegionsVerdict::unsupportedVersion);
            return RegionsVerdict::unsupportedVersion;
        }
        if (!withinBounds(set)) {
            refuse(RegionsVerdict::outOfBounds);
            return RegionsVerdict::outOfBounds;
        }
        regions = set;
        state   = RegionsState::valid;
        why.clear();
        return RegionsVerdict::accepted;
    }
    /// A publication of the view that could not even be read: the regions are dropped and the page receives everything.
    void reject(std::string reason) {
        regions.reset();
        state = RegionsState::refused;
        why   = std::move(reason);
    }
    /// The regions in force, null while there are none that inputs can follow (see regionsState()). Valid until the next call.
    [[nodiscard]] const RegionSet* validRegions() const noexcept {
        return state == RegionsState::valid && regions ? &*regions : nullptr;
    }
    /// The geometry of the current surface: the one the valid regions were measured for.
    [[nodiscard]] const Geometry& surfaceGeometry() const noexcept {
        return geometry;
    }
    /// The number of the current geometry, which a publication must carry.
    [[nodiscard]] std::uint64_t epoch() const noexcept {
        return epochNumber;
    }
    [[nodiscard]] Generation generation() const noexcept {
        return current;
    }
    [[nodiscard]] ViewId viewId() const noexcept {
        return mounted;
    }
    [[nodiscard]] RegionsState regionsState() const noexcept {
        return state;
    }
    /// Why the page receives everything; empty while the regions are valid.
    [[nodiscard]] const std::string& diagnostic() const noexcept {
        return why;
    }

    /// Who would receive a contact that started at `position`.
    [[nodiscard]] Recipient recipientAt(Point position) const noexcept {
        if (state != RegionsState::valid || !regions)
            return Recipient::page;  // the safe fallback: the page stays usable and relays the scene
        const double x = position.x - geometry.bounds.x;
        const double y = position.y - geometry.bounds.y;
        if (x < 0 || y < 0 || x >= geometry.bounds.width || y >= geometry.bounds.height)
            return Recipient::none;
        if (regions->modal)
            return Recipient::page;
        const double cssX = x * regions->viewportWidth / geometry.bounds.width;
        const double cssY = y * regions->viewportHeight / geometry.bounds.height;
        for (auto region = regions->regions.rbegin(); region != regions->regions.rend(); ++region)
            if (region->kind != RegionKind::visual && cssX >= region->x && cssY >= region->y && cssX < region->x + region->width
                && cssY < region->y + region->height)
                return region->kind == RegionKind::page ? Recipient::page : Recipient::scene;
        return Recipient::scene;
    }

    Route pointer(const PointerEvent& event) {
        if (outdated(event.generation))
            return {};
        switch (event.phase) {
            case PointerPhase::began:
                return begin(event);
            case PointerPhase::moved:
            case PointerPhase::ended:
            case PointerPhase::cancelled:
                return follow(event);
            case PointerPhase::hover:
                return hover(event);
            case PointerPhase::left:
                return leave(event);
        }
        return {};
    }
    Route wheel(const WheelEvent& event) {
        if (outdated(event.generation))
            return {};
        return phased(scroll, event.phase, event.position, [&](PhaseStep step, Latch& latch) {
            return give(step, latch, SceneWheel{event, scenePoint(geometry, event.position)});
        });
    }
    Route gesture(const GestureEvent& event) {
        if (outdated(event.generation) || event.phase == GesturePhase::none)
            return {};
        return phased(gestures[event.kind], event.phase, event.position, [&](PhaseStep step, Latch& latch) {
            return give(step, latch, SceneGesture{event, scenePoint(geometry, event.position)});
        });
    }

private:
    struct Contact {
        Recipient    owner{Recipient::none};
        PointerEvent last{};
    };
    /// A scroll or a gesture with phases, latched to whoever got its beginning.
    struct Latch {
        bool                      open{false};  ///< Its beginning was seen and its end was not.
        Recipient                 owner{Recipient::none};
        std::optional<SceneInput> last{};       ///< The scene's, to close it.
    };
    enum class PhaseStep : std::uint8_t { open, update, close, post };

    std::shared_ptr<SceneInputQueue> scene;
    Geometry                         geometry{};
    Generation                       current{0};
    ViewId                           mounted{0};
    std::uint64_t                    epochNumber{0};
    std::optional<RegionSet>         regions{};
    /// The last publication of the view that was judged for its content, kept when its regions are dropped: whatever
    /// arrives late, from this document or an earlier one, never brings regions back.
    struct Judged {
        std::uint64_t document{0};
        std::uint64_t sequence{0};
        bool          any{false};
    };
    Judged                       judged{};
    std::set<std::uint64_t>      superseded{};  ///< Documents of the view that another one followed.
    RegionsState                 state{RegionsState::absent};
    std::string                  why{"the page has published no region"};
    std::map<ContactId, Contact> contacts{};
    Recipient                    hoverOn{Recipient::none};
    PointerEvent                 hovered{};
    Latch                        scroll{};
    std::map<GestureKind, Latch> gestures{};

    [[nodiscard]] bool outdated(Generation seen) const noexcept {
        return seen != 0 && seen != current;
    }
    [[nodiscard]] bool hasSurface() const noexcept {
        return current != 0 && geometry.presentable();
    }
    /// Where something new at `position` goes: the scene only takes it while it has a surface under the point.
    [[nodiscard]] Recipient target(Point position) const noexcept {
        const auto found = recipientAt(position);
        if (found != Recipient::scene)
            return found;
        const bool inside = position.x >= geometry.bounds.x && position.y >= geometry.bounds.y && position.x < geometry.bounds.x + geometry.bounds.width
                            && position.y < geometry.bounds.y + geometry.bounds.height;
        return hasSurface() && inside ? Recipient::scene : Recipient::none;
    }
    void newEpoch() {
        ++epochNumber;
        if (state == RegionsState::valid) {
            state = RegionsState::stale;
            why   = "the surface or its geometry changed";
        }
    }
    [[nodiscard]] bool newer(const RegionSet& set) const {
        if (judged.any && judged.document == set.document)
            return set.sequence > judged.sequence;
        return !superseded.contains(set.document) && superseded.size() < rememberedDocuments;
    }
    void remember(const RegionSet& set) {
        if (judged.any && judged.document != set.document)
            superseded.insert(judged.document);
        judged = {set.document, set.sequence, true};
    }
    void dropRegions(std::string reason) {
        regions.reset();
        state = RegionsState::absent;
        why   = std::move(reason);
    }
    void refuse(RegionsVerdict verdict) {
        regions.reset();
        state = RegionsState::refused;
        why   = toString(verdict);
    }
    [[nodiscard]] ScenePointer onScene(const PointerEvent& event) const noexcept {
        return {event, scenePoint(geometry, event.position)};
    }

    Route begin(const PointerEvent& event) {
        Route route;
        if (auto found = contacts.find(event.contact); found != contacts.end()) {
            // The adapter reused an identifier without ending it: the old contact still gets its one cancellation.
            route.cancelledInPage = found->second.owner == Recipient::page;
            cancel(found->second);
            contacts.erase(found);
        }
        auto owner = target(event.position);
        if (hoverOn != Recipient::none && hoverOn != owner)
            route.leavePage = endHover(event);
        if (owner == Recipient::scene && !scene->open(onScene(event)))
            owner = Recipient::none;
        route.to = owner;
        if (owner != Recipient::none)
            contacts.emplace(event.contact, Contact{owner, event});
        return route;
    }
    Route follow(const PointerEvent& event) {
        const auto found = contacts.find(event.contact);
        if (found == contacts.end())
            return {};
        const auto owner = found->second.owner;
        if (owner == Recipient::scene) {
            if (event.phase == PointerPhase::moved)
                scene->update(onScene(event));
            else
                scene->close(onScene(event));
        }
        if (event.phase == PointerPhase::moved)
            found->second.last = event;
        else
            contacts.erase(found);
        return {.to = owner};
    }
    Route hover(const PointerEvent& event) {
        const auto owner = target(event.position);
        Route      route{.to = owner};
        if (hoverOn != Recipient::none && hoverOn != owner)
            route.leavePage = endHover(event);
        if (owner == Recipient::scene) {
            if (hoverOn == Recipient::scene)
                scene->update(onScene(event));
            else if (!scene->open(onScene(event)))
                return {.leavePage = route.leavePage};
        }
        hoverOn = owner;
        hovered = event;
        return route;
    }
    Route leave(const PointerEvent& event) {
        const auto was = hoverOn;
        endHover(event);
        return {.to = was};
    }
    /// Ends the hover where it is. True when it was in the page.
    bool endHover(const PointerEvent& event) {
        const auto was = std::exchange(hoverOn, Recipient::none);
        if (was == Recipient::scene) {
            auto leaving    = event;
            leaving.contact = 0;
            leaving.phase   = PointerPhase::left;
            scene->close(onScene(leaving));
        }
        return was == Recipient::page;
    }

    Recipient give(PhaseStep step, Latch& latch, const SceneInput& input) {
        if (step != PhaseStep::post)
            latch.last = input;
        switch (step) {
            case PhaseStep::open:
                return scene->open(input) ? Recipient::scene : Recipient::none;
            case PhaseStep::update:
                scene->update(input);
                break;
            case PhaseStep::close:
                scene->close(input);
                break;
            case PhaseStep::post:
                scene->post(input);
                break;
        }
        return Recipient::scene;
    }
    template <typename Give>
    Route phased(Latch& latch, GesturePhase phase, Point position, Give&& toScene) {
        const bool ends = phase == GesturePhase::ended || phase == GesturePhase::cancelled;
        if (phase == GesturePhase::none) {  // a step of a wheel: it follows the pointer, whatever is latched
            const auto owner = target(position);
            if (owner == Recipient::scene)
                toScene(PhaseStep::post, latch);
            return {.to = owner};
        }
        if (phase == GesturePhase::began) {
            cancelLatch(latch);
            auto owner = target(position);
            if (owner == Recipient::scene)
                owner = toScene(PhaseStep::open, latch);
            latch.open  = true;
            latch.owner = owner;
            return {.to = owner};
        }
        if (latch.open) {  // a stream that was refused or taken back has no owner: what is left of it is swallowed
            const auto owner = latch.owner;
            if (owner == Recipient::scene)
                toScene(ends ? PhaseStep::close : PhaseStep::update, latch);
            if (ends)
                latch = {};
            return {.to = owner};
        }
        // No beginning was seen: the scene takes no stream it did not open.
        const auto owner = target(position);
        return {.to = owner == Recipient::page && !ends ? Recipient::page : Recipient::none};
    }

    void cancel(Contact& contact) {
        if (contact.owner != Recipient::scene)
            return;
        auto last  = contact.last;
        last.phase = PointerPhase::cancelled;
        scene->close(onScene(last));
    }
    /// Ends the scene's scroll or gesture with a cancellation at its last position, without movement.
    void cancelLatch(Latch& latch) {
        if (latch.owner == Recipient::scene && latch.last) {
            auto input = *latch.last;
            if (auto* wheel = std::get_if<SceneWheel>(&input)) {
                wheel->event.phase  = GesturePhase::cancelled;
                wheel->event.deltaX = 0;
                wheel->event.deltaY = 0;
            } else if (auto* gesture = std::get_if<SceneGesture>(&input)) {
                gesture->event.phase = GesturePhase::cancelled;
                gesture->event.delta = 0;
            }
            scene->close(std::move(input));
        }
        // The stream stays open without an owner until its end comes: that end is for nobody.
        latch.owner = Recipient::none;
        latch.last.reset();
    }
    void cancelScene() {
        for (auto contact = contacts.begin(); contact != contacts.end();) {
            if (contact->second.owner == Recipient::scene) {
                cancel(contact->second);
                contact = contacts.erase(contact);
            } else
                ++contact;
        }
        if (hoverOn == Recipient::scene)
            endHover(hovered);
        if (scroll.owner == Recipient::scene)
            cancelLatch(scroll);
        for (auto& [kind, latch] : gestures)
            if (latch.owner == Recipient::scene)
                cancelLatch(latch);
    }
    std::vector<ContactId> cancelPage() {
        std::vector<ContactId> cancelled;
        for (auto contact = contacts.begin(); contact != contacts.end();) {
            if (contact->second.owner == Recipient::page) {
                cancelled.push_back(contact->first);
                contact = contacts.erase(contact);
            } else
                ++contact;
        }
        if (hoverOn == Recipient::page)
            hoverOn = Recipient::none;
        if (scroll.owner == Recipient::page)
            scroll.owner = Recipient::none;
        for (auto& [kind, latch] : gestures)
            if (latch.owner == Recipient::page)
                latch.owner = Recipient::none;
        return cancelled;
    }
};

}  // namespace webfront::graphics
