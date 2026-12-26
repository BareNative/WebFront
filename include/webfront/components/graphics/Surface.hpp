// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: The engine's face of a surface: generations, borrows, asynchronous revocation and the bounded wait for idleness.
// Thread: thread-safe | Alloc: heap-init
// LLM: ADR-031; a native release runs exactly once, on the interface thread, after the last borrow; never wait under a lock

// The engine borrows the surface of the current generation, submits, and returns it once every work that uses the surface is
// over, GPU included (ADR-031, section 6):
// @code
// auto surface = session.surface();             // any thread, copyable
// if (auto lease = surface.borrow()) {
//     if (lease->current())
//         engine.present(lease->native());
//     engine.releaseWhenDone(std::move(*lease));  // e.g. when the fence signals
// }
// @endcode
// Revoking a generation refuses new borrows at once and releases the surface when the last borrow is returned; nothing
// waits for it, unless a host asks for a bounded wait because its system requires the surface to be unused on return.

#pragma once

#include "../../frontend/UIExecutor.hpp"
#include "Host.hpp"
#include "InterfaceWork.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::graphics {

/// @brief Why the engine cannot borrow the surface.
enum class BorrowError : std::uint8_t {
    detached,        ///< The session has been detached.
    noSurface,       ///< No surface: not announced yet, lost, or being recreated.
    suspended,       ///< The host suspended the session.
    notPresentable,  ///< Hidden or without any pixel: a frame would not be seen.
};

[[nodiscard]] constexpr std::string_view toString(BorrowError error) noexcept {
    switch (error) {
        case BorrowError::detached:
            return "the session is detached";
        case BorrowError::noSurface:
            return "there is no surface";
        case BorrowError::suspended:
            return "the session is suspended";
        case BorrowError::notPresentable:
            return "the surface is not presentable";
    }
    return "unknown borrow error";
}

enum class SurfaceState : std::uint8_t {
    none,       ///< Attached, without a surface.
    available,  ///< A surface can be borrowed.
    suspended,  ///< Suspended by the host.
    detached,   ///< Final.
};

/// @brief What the session is at one revision. Each change increments the revision.
struct SurfaceSnapshot {
    std::uint64_t revision{0};
    Generation    generation{0};  ///< 0 when there is no surface.
    SurfaceState  state{SurfaceState::none};
    /// Why there is no surface, or why the last recreation failed; empty otherwise.
    std::string diagnostic{};
    /// The geometry of the current surface; empty when there is none.
    std::optional<Geometry> geometry{};

    /// Whether a frame can be borrowed and would be seen.
    [[nodiscard]] bool presentable() const noexcept {
        return state == SurfaceState::available && geometry && geometry->presentable();
    }
};
namespace detail {

class SurfaceCore final : public std::enable_shared_from_this<SurfaceCore> {
public:
    struct Slot {
        Generation    generation{0};
        NativeSurface surface;
        std::size_t   borrows{0};
        bool          revoked{false};
        std::uint64_t sequence{0};  // of the last numbered geometry accepted
    };
    using Listener = std::function<void(const SurfaceSnapshot&)>;

    SurfaceCore(frontend::UIExecutor loop, Listener observer)
        : executor(std::move(loop)), loopSession(executor.session()), listener(std::move(observer)), interfaceThread(std::this_thread::get_id()) { }

    // ---- interface thread ----

    Generation publish(NativeSurface surface) {
        Generation generation{};
        {
            std::lock_guard lock(mutex);
            auto            slot = std::make_shared<Slot>();
            slot->generation     = ++generations;
            geometry             = surface.geometry;
            slot->surface        = std::move(surface);
            generation           = slot->generation;
            if (current)
                revokeLocked(current);
            current = std::move(slot);
            diagnostic.clear();
            changedLocked();
        }
        reap();
        notify();
        return generation;
    }

    /// Revokes the current surface if it is of this generation; false for a generation that is over.
    bool lose(Generation generation, std::string why) {
        {
            std::lock_guard lock(mutex);
            if (detached || !current || current->generation != generation)
                return false;
            revokeLocked(current);
            current.reset();
            diagnostic = std::move(why);
            changedLocked();
        }
        reap();
        notify();
        return true;
    }

    /// Leaves the container: its surface is revoked and its suspension forgotten, so that the next one starts active.
    void leave(std::string why) {
        {
            std::lock_guard lock(mutex);
            if (detached || (!current && !suspended))
                return;
            if (current) {
                revokeLocked(current);
                current.reset();
                diagnostic = std::move(why);
            }
            suspended = false;
            changedLocked();
        }
        reap();
        notify();
    }

    /// Takes the geometry of the surface of `generation`; an earlier one, or no change, publishes nothing.
    void reshape(Generation generation, const Geometry& value, std::uint64_t sequence) {
        {
            std::lock_guard lock(mutex);
            if (detached || !current || current->generation != generation || (sequence != 0 && sequence <= current->sequence))
                return;
            if (sequence != 0)
                current->sequence = sequence;
            if (geometry == value)
                return;
            geometry = value;
            changedLocked();
        }
        notify();
    }

    /// The latest state once its revision exceeds `seen`, or once `timeout` elapsed. A detached session no longer changes,
    /// and the interface thread, which makes the changes, never waits for them: both return at once.
    [[nodiscard]] SurfaceSnapshot wait(std::uint64_t seen, std::chrono::milliseconds timeout) const {
        std::unique_lock lock(mutex);
        if (!onInterfaceThread())
            changed.wait_for(lock, timeout, [&] {
                return detached || revision > seen;
            });
        return snapshotLocked();
    }

    /// Revokes the current surface, if any, and publishes why its replacement was refused.
    void reject(std::string why) {
        {
            std::lock_guard lock(mutex);
            if (detached)
                return;
            if (current) {
                revokeLocked(current);
                current.reset();
            }
            diagnostic = std::move(why);
            changedLocked();
        }
        reap();
        notify();
    }

    /// Takes a release the session will never lend: it runs on the interface thread, at once if called there.
    void discard(std::function<void()> release) {
        {
            std::lock_guard lock(mutex);
            releasable.push_back(std::move(release));
        }
        onInterface([](SurfaceCore& core) {
            core.reap();
        });
    }

    void fail(std::string why) {
        {
            std::lock_guard lock(mutex);
            if (detached)
                return;
            diagnostic = std::move(why);
            changedLocked();
        }
        notify();
    }

    void setSuspended(bool value) {
        {
            std::lock_guard lock(mutex);
            if (detached || suspended == value)
                return;
            suspended = value;
            changedLocked();
        }
        notify();
    }

    void detach() {
        {
            std::lock_guard lock(mutex);
            if (detached)
                return;
            detached = true;
            if (current) {
                revokeLocked(current);
                current.reset();
            }
            diagnostic.clear();
            changedLocked();
        }
        reap();
        notify();
    }

    /// Runs the releases that the last borrows made due. Interface thread only; a release is taken out before it runs.
    void reap() noexcept {
        for (;;) {
            std::function<void()> release;
            {
                std::lock_guard lock(mutex);
                if (releasable.empty())
                    return;
                release = std::move(releasable.front());
                releasable.erase(releasable.begin());
            }
            try {
                if (release)
                    release();
            } catch (...) {
                // A native release has no caller to tell, and the next one must still run.
            }
        }
    }

    [[nodiscard]] IdleStatus awaitIdle(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        const auto quiet    = [&] {
            return draining.empty() && (!current || current->borrows == 0);
        };
        // A release is host code, which may announce or resume a surface: what is found is judged again after each.
        for (;;) {
            {
                std::unique_lock lock(mutex);
                if (current && !suspended && !detached)
                    return IdleStatus::presenting;
                if (quiet() && releasable.empty())
                    return IdleStatus::idle;
                if (!quiet() && !changed.wait_until(lock, deadline, [&] {
                        return quiet() || (current && !suspended && !detached);
                    }))
                    break;
            }
            reap();
            if (std::chrono::steady_clock::now() >= deadline) {
                std::lock_guard lock(mutex);
                if (current && !suspended && !detached)
                    return IdleStatus::presenting;
                return quiet() && releasable.empty() ? IdleStatus::idle : IdleStatus::timedOut;
            }
        }
        reap();
        return IdleStatus::timedOut;
    }

    /// Waits, at most `timeout`, until the surface of `generation` is released, whatever the current one is by now, or until nobody
    /// borrows it when it is only suspended. Interface thread.
    [[nodiscard]] IdleStatus awaitRelease(Generation generation, std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        const auto held     = [&] {
            return std::ranges::any_of(draining,
                                       [&](const std::shared_ptr<Slot>& slot) {
                                           return slot->generation == generation;
                                       })
                   || (current && current->generation == generation && current->borrows != 0);
        };
        {
            std::unique_lock lock(mutex);
            if (current && current->generation == generation && !suspended)
                return IdleStatus::presenting;
            if (!changed.wait_until(lock, deadline, [&] {
                    return !held();
                }))
                return IdleStatus::timedOut;
        }
        reap();
        return IdleStatus::idle;
    }

    // ---- any thread ----

    [[nodiscard]] std::expected<std::shared_ptr<Slot>, BorrowError> borrow() {
        std::lock_guard lock(mutex);
        if (detached)
            return std::unexpected(BorrowError::detached);
        if (!current)
            return std::unexpected(BorrowError::noSurface);
        if (suspended)
            return std::unexpected(BorrowError::suspended);
        if (!geometry || !geometry->presentable())
            return std::unexpected(BorrowError::notPresentable);
        ++current->borrows;
        return current;
    }

    void giveBack(const std::shared_ptr<Slot>& borrowed) noexcept {
        bool release = false;
        {
            std::lock_guard lock(mutex);
            auto&           slot = *borrowed;
            --slot.borrows;
            if (slot.revoked && slot.borrows == 0) {
                releasable.push_back(std::move(slot.surface.release));
                std::erase(draining, borrowed);
                release = true;
            }
            changed.notify_all();
        }
        if (release)
            onInterface([](SurfaceCore& core) {
                core.reap();
            });
    }

    [[nodiscard]] bool isCurrent(const std::shared_ptr<Slot>& slot) const {
        std::lock_guard lock(mutex);
        return !detached && !suspended && slot == current && !slot->revoked && geometry && geometry->presentable();
    }

    [[nodiscard]] SurfaceSnapshot snapshot() const {
        std::lock_guard lock(mutex);
        return snapshotLocked();
    }

    [[nodiscard]] bool onInterfaceThread() const noexcept {
        return std::this_thread::get_id() == interfaceThread;
    }

    /// Runs `work` on the interface thread: at once if called there, else posted; dropped if no loop can run it.
    void onInterface(std::function<void(SurfaceCore&)> work) noexcept {
        try {
            if (onInterfaceThread()) {
                work(*this);
                return;
            }
            // A wake that fails is tried again; past that, the next event of the host or the next wait runs the releases.
            postToInterface(
                executor,
                loopSession,
                [core = shared_from_this(), work = std::move(work)] {
                    work(*core);
                },
                3);
        } catch (...) {
            // Allocation failed: a pending release stays in the queue for the next interface operation.
        }
    }

private:
    [[nodiscard]] SurfaceSnapshot snapshotLocked() const {
        SurfaceSnapshot value{.revision = revision, .generation = 0, .state = SurfaceState::none, .diagnostic = diagnostic, .geometry = {}};
        if (detached)
            value.state = SurfaceState::detached;
        else if (suspended)
            value.state = SurfaceState::suspended;
        else if (current)
            value.state = SurfaceState::available;
        if (current && !detached) {
            value.generation = current->generation;
            value.geometry   = geometry;
        }
        return value;
    }

    void revokeLocked(const std::shared_ptr<Slot>& slot) {
        slot->revoked = true;
        if (slot->borrows == 0)
            releasable.push_back(std::move(slot->surface.release));
        else
            draining.push_back(slot);
    }

    void changedLocked() {
        ++revision;
        changed.notify_all();
    }

    /// Posts one notification of the latest state: changes that happen before it runs are delivered together.
    void notify() noexcept {
        if (!listener)
            return;
        {
            std::lock_guard lock(mutex);
            if (notificationPending)
                return;
            notificationPending = true;
        }
        try {
            // A posting that can never run leaves no notification pending, so that the next change asks again.
            const auto self = shared_from_this();
            postToInterface(
                executor,
                loopSession,
                [self] {
                    self->deliver();
                },
                3,
                [self] {
                    std::lock_guard lock(self->mutex);
                    self->notificationPending = false;
                });
        } catch (...) {
            std::lock_guard lock(mutex);
            notificationPending = false;
        }
    }

    void deliver() {
        SurfaceSnapshot value;
        {
            std::lock_guard lock(mutex);
            notificationPending = false;
            value               = snapshotLocked();
        }
        listener(value);
    }

    const frontend::UIExecutor               executor;
    const std::optional<frontend::UISession> loopSession;
    const Listener                           listener;
    const std::thread::id                    interfaceThread;

    mutable std::mutex                 mutex;
    mutable std::condition_variable    changed;
    std::shared_ptr<Slot>              current;
    std::vector<std::shared_ptr<Slot>> draining;    // revoked, still borrowed
    std::vector<std::function<void()>> releasable;  // due, waiting for the interface thread
    Generation                         generations{0};
    std::uint64_t                      revision{0};
    std::string                        diagnostic;
    std::optional<Geometry>            geometry;  // of the current surface
    bool                               suspended{false};
    bool                               detached{false};
    bool                               notificationPending{false};
};

}  // namespace detail

/// @brief A borrow of one generation of the surface. Movable, returned by release() or the destructor, from any thread.
class Lease {
    std::shared_ptr<detail::SurfaceCore>       core;
    std::shared_ptr<detail::SurfaceCore::Slot> slot;

public:
    Lease() = default;
    Lease(std::shared_ptr<detail::SurfaceCore> surface, std::shared_ptr<detail::SurfaceCore::Slot> value) : core(std::move(surface)), slot(std::move(value)) { }
    Lease(Lease&& other) noexcept : core(std::move(other.core)), slot(std::move(other.slot)) { }
    Lease& operator=(Lease&& other) noexcept {
        if (this != &other) {
            // The old borrow is returned last: its release may destroy this lease, which is then already settled.
            const auto previousCore = std::exchange(core, std::move(other.core));
            const auto previousSlot = std::exchange(slot, std::move(other.slot));
            if (previousCore)
                previousCore->giveBack(previousSlot);
        }
        return *this;
    }
    Lease(const Lease&)            = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() {
        release();
    }

    /// False once the surface was revoked or the session suspended: start no further submission. A borrow already in use
    /// stays valid until it is returned.
    [[nodiscard]] bool current() const {
        return core && core->isCurrent(slot);
    }
    [[nodiscard]] Generation generation() const noexcept {
        return core ? slot->generation : 0;
    }
    [[nodiscard]] SurfaceKind kind() const noexcept {
        return core ? slot->surface.kind : SurfaceKind::test;
    }
    /// The native object, valid while this borrow is held; null once returned. On Windows it is a window: the thread that
    /// presents into it must be per-monitor DPI aware (v2), or it sees a virtualised size above 100 %
    /// (`webfront::frontend::win32surface::DpiScope`, `frontend/Win32Dpi.hpp`).
    [[nodiscard]] void* native() const noexcept {
        return core ? slot->surface.handle : nullptr;
    }
    /// Returns the borrow; without effect the second time.
    void release() noexcept {
        if (!core)
            return;
        // Returning the last borrow may run the native release here, which may destroy this lease: nothing is read after.
        const auto held     = std::exchange(core, nullptr);
        const auto returned = std::exchange(slot, nullptr);
        held->giveBack(returned);
    }
};

/// @brief The engine's handle to the surface of a session. Copyable, callable from any thread, valid after the detach.
class Surface {
    std::shared_ptr<detail::SurfaceCore> core;

public:
    Surface() = default;
    explicit Surface(std::shared_ptr<detail::SurfaceCore> value) : core(std::move(value)) { }

    [[nodiscard]] std::expected<Lease, BorrowError> borrow() const {
        if (!core)
            return std::unexpected(BorrowError::detached);
        auto borrowed = core->borrow();
        if (!borrowed)
            return std::unexpected(borrowed.error());
        return Lease{core, std::move(*borrowed)};
    }
    [[nodiscard]] SurfaceSnapshot snapshot() const {
        return core ? core->snapshot() : nothing();
    }
    /// Blocks the engine until the state changed since `seen` (a revision of an earlier snapshot), at most `timeout`: a
    /// surface that is not presentable then costs no active loop. Returns at once on the interface thread, and once detached.
    [[nodiscard]] SurfaceSnapshot wait(std::uint64_t seen, std::chrono::milliseconds timeout) const {
        return core ? core->wait(seen, timeout) : nothing();
    }

private:
    [[nodiscard]] static SurfaceSnapshot nothing() {
        return {.revision = 0, .generation = 0, .state = SurfaceState::detached, .diagnostic = {}, .geometry = {}};
    }
};

}  // namespace webfront::graphics
