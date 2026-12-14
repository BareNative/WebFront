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

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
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

struct AttachFailure {
    AttachError            error{AttachError::hostFailure};
    std::string            message{};
    std::optional<Refusal> refusal{};
};

/// @brief What the application asks of a session.
struct AttachOptions {
    Request     capabilities{};
    std::string url{};
};

namespace detail {

/// Runs `work` on the interface thread of the loop `session`; it is dropped, on whatever thread notices, when no loop can
/// run it. A later loop of the same executor, possibly on another thread, never runs work meant for this one. A posting
/// that fails because the loop could not be woken, at once or later with the wake of another thread, is tried again while
/// `attempts` remain.
inline void
postToInterface(const frontend::UIExecutor& executor, const std::optional<frontend::UISession>& session, std::function<void()> work, unsigned attempts = 1);

/// One posted piece of work, which frees itself when its operation completes, whatever the outcome.
struct InterfaceJob {
    struct Receiver {
        using receiver_concept = frontend::ex::receiver_tag;
        InterfaceJob* job;

        void set_value() noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            try {
                if (owned->executor.session() == owned->session)
                    owned->work();
            } catch (...) {
                // Posted work has no caller to tell.
            }
        }
        void set_error(std::exception_ptr) noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            try {
                if (owned->attempts > 1)
                    postToInterface(owned->executor, owned->session, std::move(owned->work), owned->attempts - 1);
            } catch (...) {
                // Allocation failed: the work is dropped, as when no loop can run it.
            }
        }
        void set_stopped() noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
        }
    };
    frontend::UIExecutor                                                                                       executor;
    std::optional<frontend::UISession>                                                                         session;
    std::function<void()>                                                                                      work;
    unsigned                                                                                                   attempts;
    frontend::ex::connect_result_t<decltype(std::declval<const frontend::UIExecutor&>().schedule()), Receiver> operation;

    InterfaceJob(const frontend::UIExecutor& loop, const std::optional<frontend::UISession>& expected, std::function<void()> function, unsigned tries)
        : executor(loop), session(expected), work(std::move(function)), attempts(tries), operation(frontend::ex::connect(loop.schedule(), Receiver{this})) { }
};

inline void
postToInterface(const frontend::UIExecutor& executor, const std::optional<frontend::UISession>& session, std::function<void()> work, unsigned attempts) {
    auto* job = new InterfaceJob(executor, session, std::move(work), attempts);
    frontend::ex::start(job->operation);
}

class SessionState;

/// The events of one mount: a container that keeps them after the session moved on reaches nothing.
class MountEvents final : public ContainerEvents {
    std::weak_ptr<SessionState> state;
    std::uint64_t               mount;

public:
    MountEvents(std::weak_ptr<SessionState> session, std::uint64_t mountNumber) : state(std::move(session)), mount(mountNumber) { }
    SessionResult containerLost() override;
    SessionResult containerClosed() override;
};

class SessionState final : public std::enable_shared_from_this<SessionState> {
public:
    SessionState(frontend::UIExecutor loop, AttachOptions asked) : executor(std::move(loop)), options(std::move(asked)), loopSession(executor.session()) { }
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
        request = {.view = nextViewId(), .url = options.url, .configuration = chosen->configuration};

        // The container is remembered first: a notification it sends while mounting is judged against this mount. It is
        // the host's: the session does not keep it alive.
        container = target;
        std::unique_ptr<MountedView>  mounted;
        std::unique_ptr<Subscription> watching;
        auto                          notifications = std::make_shared<MountEvents>(weak_from_this(), mountNumber);
        const auto                    abandoned     = [&] {
            return mounts != mountNumber || detached;
        };
        const auto failure = [&](std::string why) {
            watching.reset();
            mounted.reset();
            if (mounts == mountNumber)
                view.reset();
            if (mounts == mountNumber)
                container.reset();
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
        selection    = std::move(chosen);
        viewId       = request.view;
        return std::nullopt;
    }

    /// Releases what mount() acquired: the subscription first, so that no notification reaches a session being emptied.
    /// Everything leaves the session before any host code runs, and that code cannot remount until this returns.
    void unmount() noexcept {
        ++mounts;
        ++leaving;
        viewId = 0;
        events.reset();
        container.reset();
        auto watching = std::move(subscription);
        auto mounted  = std::move(view);
        watching.reset();
        mounted.reset();
        --leaving;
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
        unmount();
    }

    [[nodiscard]] static ViewId nextViewId() noexcept {
        static std::atomic<ViewId> last{0};
        return ++last;
    }

    frontend::UIExecutor                     executor;
    AttachOptions                            options;
    const std::optional<frontend::UISession> loopSession;  // the loop the view was mounted in
    const std::thread::id                    interfaceThread{std::this_thread::get_id()};
    // Interface thread only.
    std::weak_ptr<SurfaceContainer> container;  // the host's: never kept alive
    std::unique_ptr<MountedView>    view;
    std::unique_ptr<Subscription>   subscription;
    std::shared_ptr<MountEvents>    events;
    std::optional<Selection>        selection;  // the configuration the session was given; fixed by the first mount
    std::uint64_t                   mounts{0};
    bool                            remounting{false};
    unsigned                        leaving{0};  // unmounts running, during which host code may call back
    // Read from any thread.
    std::atomic<bool>             detached{false};
    std::atomic<bool>             detachAsked{false};
    std::mutex                    keeping;
    std::shared_ptr<SessionState> keeper;
    std::atomic<ViewId>           viewId{0};
};

inline SessionResult MountEvents::containerLost() {
    const auto session = state.lock();
    if (!session)
        return std::unexpected(SessionError::detached);
    if (!session->onInterfaceThread())
        return std::unexpected(SessionError::wrongThread);
    session->honourPendingDetach();
    if (session->detached || session->mounts != mount)
        return {};  // a late notification of a container the session left
    session->unmount();
    return {};
}

inline SessionResult MountEvents::containerClosed() {
    const auto session = state.lock();
    if (!session)
        return std::unexpected(SessionError::detached);
    if (!session->onInterfaceThread())
        return std::unexpected(SessionError::wrongThread);
    session->honourPendingDetach();
    if (session->detached || session->mounts != mount)
        return {};
    session->detach();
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
            session->detached = true;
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
        if (state->executor.session() != state->loopSession)
            return std::unexpected(AttachFailure{AttachError::noInterfaceLoop, "the loop the session was attached in has ended", {}});
        if (state->remounting || state->leaving != 0)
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
    /// The configuration obtained. Interface thread; empty on a moved-from handle.
    [[nodiscard]] Selection selection() const {
        return state && state->selection ? *state->selection : Selection{};
    }
};

}  // namespace webfront::graphics
