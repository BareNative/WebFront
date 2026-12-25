// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — components/graphics
// Role: The common path of a desktop window adapter: its view load plan, its container events and a non-blocking attach (ADR-031).
// Thread: ui-loop | Alloc: heap-init
// LLM: optional component, no graphics SDK; DesktopContainer is for adapters, never owns a loop, a window or a GPU object

// What the three desktop adapters (GTK 4, Win32, Cocoa) share, so that each writes only its toolkit (#923, ADR-031):
//
//  - `planViewLoad()` turns the request of `SurfaceContainer::mountView()` into what the adapter loads: the URL, judged by
//    the application's content policy like any navigation of an embedded frontend, and the script that gives the view its
//    proof (`viewLaunchScript`), to run at the start of the view's documents.
//  - `DesktopContainer` is the `SurfaceContainer` an adapter derives from. It keeps the session's events, numbers
//    the asynchronous creations of the surface (tickets), the geometry notifications (sequences) and the generation, and turns the window's
//    life (a surface made, refused, lost, resized, the window closed) into the calls of `ContainerEvents`. The adapter
//    implements `offer()` and `mountView()` and calls the `window*` functions from its toolkit's callbacks.
//  - `attachDesktop()` attaches a session from any thread: the attachment runs on the interface thread of the loop, and the
//    caller gets a future, so nothing waits for the loop and no second loop starts.
//
// `adapterConformance()` (AdapterConformance.hpp) is the fixture that every adapter passes.

#pragma once

#include "../../ContentPolicy.hpp"
#include "../../ViewAssociation.hpp"
#include "Host.hpp"
#include "InterfaceWork.hpp"
#include "Session.hpp"

#include <cstdint>
#include <exception>
#include <expected>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace webfront::graphics {

/// @brief What a desktop adapter loads in the view it mounts.
struct ViewLoad {
    std::string url{};
    /// Run at the start of every document of the view; empty when the session has no proof to give. Never for a system browser.
    std::string startScript{};
};

/// @brief The plan of a view: its URL if the content policy admits it, with the script of its proof.
/// The adapter then applies the same policy to every later navigation (`BoundContentPolicy::allowsNavigation`), as the
/// embedded frontends do. An empty or refused URL is the adapter's failure to report: `mountView()` throws it.
[[nodiscard]] inline std::expected<ViewLoad, std::string> planViewLoad(const ViewRequest& request, const webfront::detail::BoundContentPolicy& policy) {
    if (request.url.empty())
        return std::unexpected("the view has no URL to load");
    if (!policy.allowsNavigation(request.url))
        return std::unexpected("the content policy does not admit the URL of the view");
    return ViewLoad{request.url, viewLaunchScript(request.launch)};
}

/// @brief A container whose window is a toolkit's: the adapter derives from it and reports its window's life.
/// Every function is called on the interface thread, from a callback of the toolkit. A report with no session watching
/// (before `watch()`, after the session left) is ignored; the surface that goes with it is released at once, on the calling thread,
/// which is the interface thread.
class DesktopContainer : public SurfaceContainer {
    /// What a subscription ends: shared, so that it stays destructible once the container is gone.
    struct Link {
        std::weak_ptr<ContainerEvents> events;
        /// Runs when the session lets go of its subscription: the window may then drop what it kept for that session.
        std::function<void()> ended;
    };

    class Watch final : public Subscription {
        std::shared_ptr<Link> link;

    public:
        explicit Watch(std::shared_ptr<Link> value) : link(std::move(value)) { }
        Watch(const Watch&)            = delete;
        Watch& operator=(const Watch&) = delete;
        Watch(Watch&&)                 = delete;
        Watch& operator=(Watch&&)      = delete;
        ~Watch() override {
            link->events.reset();
            if (auto call = std::exchange(link->ended, nullptr))
                call();
        }
    };

    std::shared_ptr<Link> link = std::make_shared<Link>();
    /// The creation still to answer. A session numbers its tickets from 1, so two sessions of one window can both hold ticket 1:
    /// the window gets a number of its own, and an answer to any other number, or to the ticket of an earlier watch, is stale.
    struct Issued {
        CreationTicket      token{0};
        std::weak_ptr<Link> link;
        CreationTicket      session{0};
    };
    std::optional<Issued> issued;
    CreationTicket        tokens{0};
    Generation            current{0};
    std::uint64_t         sequence{0};
    /// Counts the committed publications and the replacements of the watch, to see that one happened during a call into the session.
    /// A publication the session refused is not one.
    std::uint64_t changes{0};
    /// Publications in progress (one per nested call), and the loss reported meanwhile: it is replayed on the generation the
    /// publication ends with, because the session does not know the new generation before the old surface is released.
    unsigned                   publishing{0};
    std::optional<std::string> lostWhilePublishing;
    std::optional<Geometry>    resizedWhilePublishing;

    /// The session's ticket for an answer to `ticket`: 0 for a surface that was not asked for, empty when it answers another creation.
    [[nodiscard]] std::optional<CreationTicket> answered(CreationTicket ticket) const {
        if (ticket == 0)
            return CreationTicket{0};
        if (issued && issued->token == ticket && issued->link.lock() == link)
            return issued->session;
        return std::nullopt;
    }

    [[nodiscard]] std::shared_ptr<ContainerEvents> events() const {
        return link->events.lock();
    }

public:
    ~DesktopContainer() override {
        link->ended = nullptr;
    }
    /// The session that watches this window let go of its subscription (it detached, or was destroyed): drop what was kept for
    /// it, such as an image still on screen that an engine waits to see released. On the interface thread, never after the window
    /// is destroyed. The default does nothing.
    virtual void watchEnded() { }

    /// Keeps the events for the window functions below. A later watch replaces the earlier one.
    [[nodiscard]] std::unique_ptr<Subscription> watch(std::weak_ptr<ContainerEvents> events) override {
        link->ended  = nullptr;  // an earlier session that lets go later is not the one the window serves now
        link         = std::make_shared<Link>();
        link->events = std::move(events);
        link->ended  = [this] {
            watchEnded();
        };
        issued.reset();
        current  = 0;
        sequence = 0;
        lostWhilePublishing.reset();
        resizedWhilePublishing.reset();
        ++changes;
        return std::make_unique<Watch>(link);
    }

    /// The window starts creating its surface and will answer later: the ticket to give to `windowSurface()` or
    /// `windowSurfaceFailed()`. Empty when nothing watches or the session refused it.
    [[nodiscard]] std::optional<CreationTicket> windowSurfaceRequested() {
        if (const auto target = events())
            if (auto ticket = target->surfaceRequested()) {
                issued = Issued{++tokens, link, *ticket};
                return issued->token;
            }
        return std::nullopt;
    }
    /// The surface is made. `ticket` is the one `windowSurfaceRequested()` gave, 0 for a surface that was not created asynchronously.
    /// Returns its generation; a stale or refused surface is released by the session, and nothing is returned.
    std::optional<Generation> windowSurface(NativeSurface surface, CreationTicket ticket = 0) {
        const auto target = events();
        const auto answer = answered(ticket);
        if (!target || !answer) {  // no session, or the answer to a creation that is not the one asked for: stale
            if (surface.release)
                surface.release();
            return std::nullopt;
        }
        surface.ticket    = *answer;
        const auto before = changes;
        ++publishing;
        auto generation = target->surfaceAvailable(std::move(surface));
        --publishing;
        // Releasing the previous surface may have run a callback of the window that announced a newer one (which counted), or
        // replaced the watch: the newest generation stays the current one. A nested announcement the session refused changed nothing.
        if (generation && changes == before) {
            current  = *generation;
            sequence = 0;
            ++changes;
            // A surface announced from inside another publication is newer than what that one's release reported.
            if (publishing > 0) {
                lostWhilePublishing.reset();
                resizedWhilePublishing.reset();
            }
        }
        if (publishing == 0) {
            // What the toolkit reported while the previous surface was released, when the session knew no generation for it, is
            // replayed on the generation the publication ends with.
            auto why     = std::exchange(lostWhilePublishing, std::nullopt);
            auto resized = std::exchange(resizedWhilePublishing, std::nullopt);
            if (current != 0 && why)
                static_cast<void>(target->surfaceLost(std::exchange(current, 0), std::move(*why)));
            else if (current != 0 && resized)
                static_cast<void>(target->geometryChanged(current, *resized, ++sequence));
        }
        return generation ? std::optional<Generation>{*generation} : std::nullopt;
    }
    /// The toolkit could not make the surface: the reason is published, unless a later creation superseded this one.
    void windowSurfaceFailed(std::string why, CreationTicket ticket = 0) {
        if (const auto target = events())
            if (const auto answer = answered(ticket))
                static_cast<void>(target->surfaceFailed(std::move(why), *answer));
    }
    /// The current surface is gone (the target was destroyed, the compositor reset it): engines stop submitting and the
    /// release runs after the last borrow.
    void windowSurfaceLost(std::string why) {
        if (publishing > 0) {
            lostWhilePublishing = std::move(why);
            return;
        }
        if (const auto target = events(); target && current != 0)
            static_cast<void>(target->surfaceLost(std::exchange(current, 0), std::move(why)));
    }
    /// The size, scale, visibility or rate of the current surface changed. Each notification is numbered here, in the order of
    /// the toolkit's callbacks.
    void windowResized(const Geometry& geometry) {
        if (publishing > 0) {
            resizedWhilePublishing = geometry;
            return;
        }
        if (const auto target = events(); target && current != 0)
            static_cast<void>(target->geometryChanged(current, geometry, ++sequence));
    }
    void windowSuspended() {
        if (const auto target = events())
            static_cast<void>(target->suspend());
    }
    void windowResumed() {
        if (const auto target = events())
            static_cast<void>(target->resume());
    }
    /// The user (or the application) closed the window: the session detaches. The toolkit keeps the window until it has
    /// destroyed it; the loop closes only after the engine returned its borrows (`Session::awaitIdle`).
    void windowClosed() {
        current = 0;
        ++changes;  // a publication in progress does not bring the surface back
        lostWhilePublishing.reset();
        resizedWhilePublishing.reset();
        if (const auto target = events())
            static_cast<void>(target->containerClosed());
    }
    /// The window is gone but may be recreated: the view and proof go, the session stays for `Session::remount`.
    void windowLost() {
        current = 0;
        ++changes;
        lostWhilePublishing.reset();
        resizedWhilePublishing.reset();
        if (const auto target = events())
            static_cast<void>(target->containerLost());
    }
    /// The events of the session that watches this container, for an adapter that must still wait for a surface once the session left
    /// (`ContainerEvents::awaitRelease`); null when nothing watches.
    [[nodiscard]] std::shared_ptr<ContainerEvents> windowEvents() const {
        return events();
    }
    /// Whether a session is attached to this container now.
    [[nodiscard]] bool watched() const {
        return link && !link->events.expired();
    }
    /// The generation of the current surface, 0 without one.
    [[nodiscard]] Generation windowGeneration() const noexcept {
        return current;
    }
};

/// @brief The outcome of `attachDesktop()`.
using DesktopAttachment = std::expected<Session, AttachFailure>;

/// @brief Attaches a session to `container` on the interface thread of `loop`. Callable from any thread; returns at once.
/// The future is ready after the loop ran the attachment, which never starts a loop of its own. A loop that cannot run it
/// (none attached, closed, replaced) gives `AttachError::noInterfaceLoop`. The session may be kept on any thread: letting go of it
/// elsewhere posts the detachment to the interface thread.
[[nodiscard]] inline std::future<DesktopAttachment>
attachDesktop(const frontend::UIExecutor& loop, std::shared_ptr<SurfaceContainer> container, AttachOptions options) {
    auto promise = std::make_shared<std::promise<DesktopAttachment>>();
    auto result  = promise->get_future();
    if (!loop.available()) {
        promise->set_value(std::unexpected(AttachFailure{AttachError::noInterfaceLoop, "no interface loop runs", {}}));
        return result;
    }
    const auto session = loop.session();
    // The work owns the container and the options until it runs; an abandoned one answers with the same failure.
    auto owned = std::make_shared<std::pair<std::shared_ptr<SurfaceContainer>, AttachOptions>>(std::move(container), std::move(options));
    detail::postToInterface(
        loop,
        session,
        [loop, promise, owned] {
            promise->set_value(Session::attach(loop, std::move(owned->first), std::move(owned->second)));
        },
        3,
        [promise] {
            try {
                promise->set_value(std::unexpected(AttachFailure{AttachError::noInterfaceLoop, "the interface loop ended before the attachment ran", {}}));
            } catch (const std::future_error&) {
                // Answered already.
            }
        });
    return result;
}

}  // namespace webfront::graphics
