// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: A graphics session attached to a container of a host's loop: mount, remount and detach a view (ADR-031).
// Thread: ui-loop | Alloc: heap-init
// LLM: never runs or closes a loop; attach returns before the next loop turn; resources are released on the interface thread

// A graphics session (ADR-031) is attached from the interface thread of a loop that is already running: the loop of a
// WebFront frontend (inside show()) or the loop of the host, which holds a frontend::UIExecutorHost and drives it.
// attach() mounts the view and returns at once: it starts no loop, and nothing it does waits for one.
//
// The application owns the session through its handle. detach() and the destructor release, on the interface thread, what
// the session mounted and subscribed; the container and the loop belong to the host and are left as they are.

#pragma once

#include "../../frontend/UIExecutor.hpp"
#include "Capabilities.hpp"
#include "Host.hpp"
#include "InterfaceWork.hpp"
#include "Surface.hpp"

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>

namespace webfront::graphics {

/// @brief Why a view was not mounted.
enum class AttachError : std::uint8_t {
    noInterfaceLoop,      ///< No loop runs for the executor.
    wrongThread,          ///< Not called on the interface thread.
    invalidContainer,     ///< No container was given.
    capabilities,         ///< The container does not offer what is asked: see `refusal`.
    capabilitiesChanged,  ///< A new container no longer offers the configuration the session was given.
    hostFailure,          ///< The container refused to mount or to watch, or closed while doing it.
    reentrant,            ///< Asked from a host callback of a mount or remount that is still running.
    detached,             ///< The session has been detached.
};

/// @brief Why a view is refused what it asks of a session.
enum class ViewAccessError : std::uint8_t {
    notAView,      ///< The connection proved no hosted view: the system browser, a remote client, a closed connection.
    foreignView,   ///< The view of another session.
    replacedView,  ///< A view this session mounted before a remount or a container loss.
    detached,      ///< The session has been detached.
};

[[nodiscard]] constexpr std::string_view toString(ViewAccessError error) noexcept {
    switch (error) {
        case ViewAccessError::notAView:
            return "the caller is not a view";
        case ViewAccessError::foreignView:
            return "the view belongs to another session";
        case ViewAccessError::replacedView:
            return "the view was replaced";
        case ViewAccessError::detached:
            return "the session is detached";
    }
    return "unknown view access error";
}

struct AttachFailure {
    AttachError            error{AttachError::hostFailure};
    std::string            message{};
    std::optional<Refusal> refusal{};
};

/// @brief What the application asks of a session.
struct AttachOptions {
    Request     capabilities{};
    std::string url{};
    /// Where each mounted view's proof is issued and revoked, e.g. BasicWF::viewProofs(). Without it, no view can prove
    /// to be the session's.
    std::shared_ptr<ViewProofs> proofs{};
    /// Called on the interface thread, after the state changed, with its latest value. Changes made before it runs are
    /// delivered together. It may detach or remount the session.
    std::function<void(const SurfaceSnapshot&)> listener{};
};

namespace detail {

class SessionState;

/// The events of one mount: a container that keeps them after the session moved on reaches nothing.
class MountEvents final : public ContainerEvents {
    std::weak_ptr<SessionState>        state;
    const std::shared_ptr<SurfaceCore> surface;  // takes a refused surface even once the session is gone
    std::uint64_t                      mount;

public:
    MountEvents(std::weak_ptr<SessionState> session, std::shared_ptr<SurfaceCore> core, std::uint64_t mountNumber)
        : state(std::move(session)), surface(std::move(core)), mount(mountNumber) { }
    SessionResult                               containerLost() override;
    SessionResult                               containerClosed() override;
    std::expected<CreationTicket, SessionError> surfaceRequested() override;
    std::expected<Generation, SessionError>     surfaceAvailable(NativeSurface offered) override;
    SessionResult                               surfaceLost(Generation generation, std::string why) override;
    SessionResult                               geometryChanged(Generation generation, const Geometry& geometry, std::uint64_t sequence) override;
    SessionResult                               surfaceFailed(std::string why, CreationTicket ticket) override;
    SessionResult                               suspend() override;
    SessionResult                               resume() override;
    std::expected<IdleStatus, SessionError>     awaitRelease(Generation generation, std::chrono::milliseconds timeout) override;

private:
    /// The session this mount still speaks for, or why not. A mount the session left is nobody's: `stale` is then set.
    [[nodiscard]] std::expected<std::shared_ptr<SessionState>, SessionError> current(bool& stale) const;
};

class SessionState final : public std::enable_shared_from_this<SessionState> {
public:
    SessionState(frontend::UIExecutor loop, AttachOptions asked)
        : executor(std::move(loop)),
          options(std::move(asked)),
          loopSession(executor.session()),
          surface(std::make_shared<SurfaceCore>(executor, options.listener)) { }
    SessionState(const SessionState&)            = delete;
    SessionState& operator=(const SessionState&) = delete;
    SessionState(SessionState&&)                 = delete;
    SessionState& operator=(SessionState&&)      = delete;
    ~SessionState() {
        // A toolkit object is destroyed on the interface thread only. Reaching here elsewhere with a view means the loop is
        // gone and the application dropped its session on another thread: leaving it is safer than destroying it here.
        if (!onInterfaceThread()) {
            static_cast<void>(subscription.release());
            static_cast<void>(view.release());
        }
    }

    [[nodiscard]] bool onInterfaceThread() const noexcept {
        return std::this_thread::get_id() == interfaceThread;
    }

    /// Mounts a view in `target`; the session stays unmounted on failure. Interface thread.
    std::optional<AttachFailure> mount(std::shared_ptr<SurfaceContainer> target) {
        const std::uint64_t mountNumber = ++mounts;
        Offer               offer;
        ViewRequest         request;
        try {
            offer = target->offer();
        } catch (const std::exception& error) {
            return AttachFailure{AttachError::hostFailure, error.what(), {}};
        } catch (...) {
            return AttachFailure{AttachError::hostFailure, "the container threw while asked its offer", {}};
        }
        // offer() is host code: nothing is mounted if it detached the session or left the container.
        if (mounts != mountNumber || detached)
            return AttachFailure{AttachError::hostFailure, "the container closed while asked its offer", {}};
        // The first mount negotiates; a later one only checks that the configuration obtained is still offered, which keeps
        // the choice: a container that offers more does not change it.
        std::optional<Selection> chosen = selection;
        if (chosen) {
            if (!offer.provides(chosen->configuration))
                return AttachFailure{AttachError::capabilitiesChanged, "the container no longer offers " + toString(chosen->configuration), {}};
        } else {
            auto negotiated = negotiate(offer, options.capabilities);
            if (!negotiated) {
                auto message = negotiated.error().message();
                return AttachFailure{AttachError::capabilities, std::move(message), std::move(negotiated.error())};
            }
            chosen = std::move(*negotiated);
        }
        request = {.view = nextViewId(), .url = options.url, .configuration = chosen->configuration, .launch = {}};
        if (options.proofs) {
            try {
                request.launch = options.proofs->issue(request.view);
                options.proofs->hostedBy(request.view, target->hostedWindow());
            } catch (const std::exception& error) {
                return AttachFailure{AttachError::hostFailure, error.what(), {}};
            }
        }
        // The view may connect as soon as it is mounted: it is the session's from now on.
        proven = request.view;

        // The container is remembered first: a notification it sends while mounting is judged against this mount. It is
        // the host's: the session does not keep it alive.
        container = target;
        std::unique_ptr<MountedView>  mounted;
        std::unique_ptr<Subscription> watching;
        auto                          notifications = std::make_shared<MountEvents>(weak_from_this(), surface, mountNumber);
        // Known before the host can announce a surface, which watch() may do at once; undone if the mount fails.
        const std::optional<Selection> previous  = std::exchange(selection, chosen);
        const auto                     abandoned = [&] {
            return mounts != mountNumber || detached;
        };
        const auto failure = [&](std::string why) {
            watching.reset();
            mounted.reset();
            selection = previous;
            if (mounts == mountNumber) {
                // The mount is over before any host code runs: a surface announced from its cleanup is refused.
                ++mounts;
                ++leaving;
                container.reset();
                forgetView();
                view.reset();
                surface->leave("the mount failed");
                --leaving;
            }
            return AttachFailure{AttachError::hostFailure, std::move(why), {}};
        };
        try {
            mounted = target->mountView(request);
            if (!mounted)
                return failure("the container mounted no view");
            if (abandoned())
                return failure("the container closed while mounting the view");
            view     = std::move(mounted);
            watching = target->watch(notifications);
            if (!watching)
                return failure("the container could not be watched");
            if (abandoned())
                return failure("the container closed while being watched");
        } catch (const std::exception& error) {
            return failure(error.what());
        } catch (...) {
            return failure("the container threw while mounting the view");
        }
        subscription = std::move(watching);
        events       = std::move(notifications);
        viewId       = request.view;
        return std::nullopt;
    }

    /// Releases what mount() acquired: the subscription first, so that no notification reaches a session being emptied.
    /// Everything leaves the session before any host code runs, and that code cannot remount until this returns.
    void unmount() noexcept {
        ++mounts;
        ++leaving;
        viewId = 0;
        forgetView();
        events.reset();
        container.reset();
        auto watching = std::move(subscription);
        auto mounted  = std::move(view);
        surface->leave("the container was left");
        watching.reset();
        mounted.reset();
        --leaving;
    }

    /// Revokes the current view's proof and remembers the view as one this session replaced.
    void forgetView() noexcept {
        ViewId gone = 0;
        try {
            std::lock_guard lock(viewsMutex);
            gone = proven.exchange(0);
            if (gone != 0)
                former.insert(gone);
        } catch (const std::exception&) {
            // Remembering failed: the view is then reported foreign rather than replaced, and refused either way.
        }
        if (gone != 0 && options.proofs)
            options.proofs->revoke(gone);
    }

    [[nodiscard]] std::expected<void, ViewAccessError> access(const ViewGrant& grant) const {
        if (grant.view == 0)
            return std::unexpected(ViewAccessError::notAView);
        std::lock_guard lock(viewsMutex);
        if (!former.contains(grant.view) && grant.view != proven)
            return std::unexpected(ViewAccessError::foreignView);
        if (detached)
            return std::unexpected(ViewAccessError::detached);
        if (grant.view != proven)
            return std::unexpected(ViewAccessError::replacedView);
        if (!grant.connected())
            return std::unexpected(ViewAccessError::notAView);
        if (!options.proofs || !options.proofs->active(grant.view, grant.proof))
            return std::unexpected(ViewAccessError::replacedView);
        return {};
    }

    /// Carries out a detach asked from another thread whose posting failed or has not run yet. Interface thread.
    void honourPendingDetach() noexcept {
        if (detachAsked && !detached)
            detach();
    }

    /// Keeps the state until a detach asked from another thread is carried out: if its posting fails after the last handle
    /// is gone, the next notification of the container still finds the session.
    void keepUntilDetached(std::shared_ptr<SessionState> self) noexcept {
        std::lock_guard lock(keeping);
        if (!detached)
            keeper = std::move(self);
    }

    void detach() noexcept {
        std::shared_ptr<SessionState> last;  // destroyed when this returns, after everything else
        {
            std::lock_guard lock(keeping);
            last = std::move(keeper);
            if (detached.exchange(true))
                return;
        }
        surface->detach();
        unmount();
    }

    [[nodiscard]] static ViewId nextViewId() noexcept {
        static std::atomic<ViewId> last{0};
        return ++last;
    }

    frontend::UIExecutor                     executor;
    AttachOptions                            options;
    const std::optional<frontend::UISession> loopSession;  // the loop the view was mounted in
    const std::shared_ptr<SurfaceCore>       surface;
    const std::thread::id                    interfaceThread{std::this_thread::get_id()};
    // Interface thread only.
    std::weak_ptr<SurfaceContainer> container;  // the host's: never kept alive
    std::unique_ptr<MountedView>    view;
    std::unique_ptr<Subscription>   subscription;
    std::shared_ptr<MountEvents>    events;
    std::optional<Selection>        selection;  // the configuration the session was given; fixed by the first mount
    std::uint64_t                   mounts{0};
    bool                            remounting{false};
    CreationTicket                  creations{0};  // the latest creation requested or announced
    unsigned                        leaving{0};    // unmounts running, during which host code may call back
    // Read from any thread.
    std::atomic<bool>             detached{false};
    std::atomic<bool>             detachAsked{false};
    std::mutex                    keeping;
    std::shared_ptr<SessionState> keeper;
    std::atomic<ViewId>           viewId{0};
    std::atomic<ViewId>           proven{0};  // the view being or already mounted, whose proof is active
    mutable std::mutex            viewsMutex;
    std::set<ViewId>              former;     // views this session mounted and left
};

inline std::expected<std::shared_ptr<SessionState>, SessionError> MountEvents::current(bool& stale) const {
    auto session = state.lock();
    if (!session)
        return std::unexpected(SessionError::detached);
    if (!session->onInterfaceThread())
        return std::unexpected(SessionError::wrongThread);
    session->surface->reap();  // releases whose posting failed
    session->honourPendingDetach();
    stale = session->detached || session->mounts != mount;
    return session;
}

inline SessionResult MountEvents::containerLost() {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (!stale)
        (*session)->unmount();
    return {};
}

inline SessionResult MountEvents::containerClosed() {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (!stale)
        (*session)->detach();
    return {};
}

inline std::expected<CreationTicket, SessionError> MountEvents::surfaceRequested() {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (stale)
        return std::unexpected(SessionError::detached);
    return ++(*session)->creations;
}

inline std::expected<Generation, SessionError> MountEvents::surfaceAvailable(NativeSurface offered) {
    bool       stale   = false;
    const auto session = current(stale);
    const auto refuse  = [&](SessionError why) -> std::expected<Generation, SessionError> {
        // The session takes the surface in every case: refused, it is released on the interface thread.
        surface->discard(std::move(offered.release));
        return std::unexpected(why);
    };
    if (!session)
        return refuse(session.error());
    if (stale)
        return refuse(SessionError::detached);
    auto& owner = **session;
    if (offered.handle == nullptr)
        return refuse(SessionError::invalidSurface);
    if (!offered.geometry.valid())
        return refuse(SessionError::invalidGeometry);
    if (offered.ticket != 0 && offered.ticket != owner.creations)
        return refuse(SessionError::superseded);
    const CreationTicket claimed  = ++owner.creations;
    bool                 provided = false;
    try {
        if (const auto container = owner.container.lock())
            provided = owner.selection && container->offer().provides(owner.selection->configuration);
    } catch (...) {
        provided = false;
    }
    // offer() is host code: it may have closed or left the container, or announced a later surface.
    if (owner.detached || owner.mounts != mount)
        return refuse(SessionError::detached);
    if (owner.creations != claimed)
        return refuse(SessionError::superseded);
    if (!provided) {
        // One transition: the old surface's release must find the failure already published, not overwrite a later state.
        owner.surface->reject("the container no longer offers " + (owner.selection ? toString(owner.selection->configuration) : std::string{}));
        return refuse(SessionError::capabilitiesChanged);
    }
    return owner.surface->publish(std::move(offered));
}

inline SessionResult MountEvents::surfaceLost(Generation generation, std::string why) {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (!stale)
        (*session)->surface->lose(generation, std::move(why));
    return {};
}

inline SessionResult MountEvents::geometryChanged(Generation generation, const Geometry& geometry, std::uint64_t sequence) {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (stale)
        return {};
    if (!geometry.valid())
        return std::unexpected(SessionError::invalidGeometry);
    (*session)->surface->reshape(generation, geometry, sequence);
    return {};
}

inline SessionResult MountEvents::surfaceFailed(std::string why, CreationTicket ticket) {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (stale)
        return {};
    if (ticket != (*session)->creations)
        return std::unexpected(SessionError::superseded);
    (*session)->surface->fail(std::move(why));
    return {};
}

inline SessionResult MountEvents::suspend() {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (!stale)
        (*session)->surface->setSuspended(true);
    return {};
}

inline std::expected<IdleStatus, SessionError> MountEvents::awaitRelease(Generation generation, std::chrono::milliseconds timeout) {
    // Of the surface, not of the session: one that left this mount, or that is gone, may still have lent it.
    if (!surface->onInterfaceThread())
        return std::unexpected(SessionError::wrongThread);
    return surface->awaitRelease(generation, timeout);
}

inline SessionResult MountEvents::resume() {
    bool       stale   = false;
    const auto session = current(stale);
    if (!session)
        return std::unexpected(session.error());
    if (!stale)
        (*session)->surface->setSuspended(false);
    return {};
}

}  // namespace detail

/// @brief The handle of an attached session. Movable; a moved-from or default-constructed one is detached.
class Session {
    std::shared_ptr<detail::SessionState> state;

    explicit Session(std::shared_ptr<detail::SessionState> value) : state(std::move(value)) { }

    /// Releases a session taken out of its handle: host destructors run here and may destroy the handle, so nothing of it
    /// is read afterwards.
    static void release(std::shared_ptr<detail::SessionState> held) noexcept {
        if (!held)
            return;
        try {
            Session{}.requestDetachOf(held);
        } catch (...) {
            // Allocation failed posting the request: the session is released with its state.
        }
    }

    static void requestDetachOf(const std::shared_ptr<detail::SessionState>& held) {
        if (held->onInterfaceThread()) {
            held->detach();
            return;
        }
        // Remembered first: if the request cannot be posted, the next operation on the interface thread carries it out.
        held->keepUntilDetached(held);
        held->detachAsked = true;
        // A wake that fails once usually succeeds the next time. When it keeps failing, nothing can reach the interface
        // thread: the state stays reachable for the next notification of the container.
        detail::postToInterface(
            held->executor,
            held->loopSession,
            [held] {
                held->detach();
            },
            3);
    }

public:
    Session()                   = default;
    Session(Session&&) noexcept = default;
    Session& operator=(Session&& other) noexcept {
        if (this != &other)
            release(std::exchange(state, std::move(other.state)));
        return *this;
    }
    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;
    /// Detaches: at once on the interface thread, else posted to it.
    ~Session() {
        release(std::move(state));
    }

    /// Mounts a view in `container`, on the interface thread of `loop`, and returns before the loop turns again.
    [[nodiscard]] static std::expected<Session, AttachFailure>
    attach(const frontend::UIExecutor& loop, std::shared_ptr<SurfaceContainer> container, AttachOptions options) {
        if (!loop.available())
            return std::unexpected(AttachFailure{AttachError::noInterfaceLoop, "no interface loop runs", {}});
        if (!loop.onUIThread())
            return std::unexpected(AttachFailure{AttachError::wrongThread, "attach() belongs to the interface thread", {}});
        if (!container)
            return std::unexpected(AttachFailure{AttachError::invalidContainer, "no container was given", {}});
        auto session = std::make_shared<detail::SessionState>(loop, std::move(options));
        if (auto failure = session->mount(std::move(container))) {
            session->detach();  // releases any surface the container announced before the mount failed
            return std::unexpected(std::move(*failure));
        }
        return Session{std::move(session)};
    }

    /// Moves the session to another container, or mounts a new view in the same one: the old view and subscription go
    /// first. The session stays attached, unmounted, if this fails. Interface thread.
    [[nodiscard]] std::expected<void, AttachFailure> remount(std::shared_ptr<SurfaceContainer> container) {
        if (!state || state->detached)
            return std::unexpected(AttachFailure{AttachError::detached, "the session is detached", {}});
        if (!state->onInterfaceThread())
            return std::unexpected(AttachFailure{AttachError::wrongThread, "remount() belongs to the interface thread", {}});
        // Host code runs from here on and may destroy this handle: only the local owner is used.
        const auto kept = state;
        kept->honourPendingDetach();
        if (kept->detached)
            return std::unexpected(AttachFailure{AttachError::detached, "the session is detached", {}});
        if (!container)
            return std::unexpected(AttachFailure{AttachError::invalidContainer, "no container was given", {}});
        // A later loop, even on this thread, is not the one that posted work is bound to: the session stays with its own.
        if (kept->executor.session() != kept->loopSession)
            return std::unexpected(AttachFailure{AttachError::noInterfaceLoop, "the loop the session was attached in has ended", {}});
        if (kept->remounting || kept->leaving != 0)
            return std::unexpected(AttachFailure{AttachError::reentrant, "the session is already leaving or changing its container", {}});
        kept->remounting = true;
        const std::unique_ptr<bool, void (*)(bool*)> done{&kept->remounting, [](bool* running) {
                                                              *running = false;
                                                          }};
        kept->unmount();
        // Releasing the old view ran host code, which may have detached the session.
        if (kept->detached)
            return std::unexpected(AttachFailure{AttachError::detached, "the session was detached while leaving its container", {}});
        if (auto failure = kept->mount(std::move(container)))
            return std::unexpected(std::move(*failure));
        return {};
    }

    /// Releases the view, the subscription and everything the session holds. Without effect on a detached session.
    SessionResult detach() {
        if (!state)
            return {};
        if (!state->onInterfaceThread())
            return std::unexpected(SessionError::wrongThread);
        const auto kept = state;  // releasing the view runs host code, which may destroy this handle
        kept->detach();
        return {};
    }

    /// Detaches from any thread: at once on the interface thread, else when the loop runs the request.
    void requestDetach() {
        if (const auto kept = state)  // releasing the view runs host code, which may destroy this handle
            requestDetachOf(kept);
    }

    /// True until detached. Any thread.
    [[nodiscard]] bool attached() const noexcept {
        return state && !state->detached;
    }
    /// The identifier of the mounted view, 0 when none. Any thread.
    [[nodiscard]] ViewId view() const noexcept {
        return state ? state->viewId.load() : 0;
    }
    /// The surface the engine borrows. Copyable; it outlives the session and then answers `detached`.
    [[nodiscard]] Surface surface() const {
        return state ? Surface{state->surface} : Surface{};
    }

    /// For a host whose system requires the surface to be unused when a callback returns: waits, at most `timeout`, until
    /// no borrow remains on a revoked or suspended surface, and releases what is then due (ADR-031, section 6).
    [[nodiscard]] std::expected<IdleStatus, SessionError> awaitIdle(std::chrono::milliseconds timeout) {
        if (!state)
            return std::unexpected(SessionError::detached);
        if (!state->onInterfaceThread())
            return std::unexpected(SessionError::wrongThread);
        // Releases run from here on are host code, which may destroy this handle: only local owners are used.
        const auto kept = state;
        kept->honourPendingDetach();
        return kept->surface->awaitIdle(timeout);
    }

    /// Whether the holder of `grant` is this session's current view. Any thread. Host operations (remount, detach,
    /// awaitIdle and the container's events) stay reserved to the interface thread; a view only reaches what the
    /// application lets it reach after this check.
    [[nodiscard]] std::expected<void, ViewAccessError> access(const ViewGrant& grant) const {
        if (!state)
            return std::unexpected(ViewAccessError::detached);
        return state->access(grant);
    }
    /// access() for a caller, with `ui.viewGrant()`: a page identifier or a loopback address grants nothing.
    template <typename UI>
    [[nodiscard]] std::expected<void, ViewAccessError> accessFor(const UI& ui) const {
        return access(ui.viewGrant());
    }
    /// Runs `work` on the interface thread on behalf of the holder of `grant`, from any thread. Refused at once when
    /// access() is; dropped without running when the view is replaced, its proof revoked, the connection closed or the
    /// session detached before the loop reaches it.
    std::expected<void, ViewAccessError> defer(const ViewGrant& grant, std::function<void()> work) const {
        if (auto allowed = access(grant); !allowed)
            return allowed;
        detail::postToInterface(
            state->executor,
            state->loopSession,
            [session = std::weak_ptr{state}, grant, work = std::move(work)] {
                if (const auto held = session.lock(); held && held->access(grant))
                    work();
            },
            3);
        return {};
    }

    /// The configuration obtained. Interface thread; empty on a moved-from handle.
    [[nodiscard]] Selection selection() const {
        return state && state->selection ? *state->selection : Selection{};
    }
};

}  // namespace webfront::graphics
