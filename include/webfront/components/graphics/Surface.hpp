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
    detached,   ///< The session has been detached.
    noSurface,  ///< No surface: not announced yet, lost, or being recreated.
    suspended,  ///< The host suspended the session.
};

[[nodiscard]] constexpr std::string_view toString(BorrowError error) noexcept {
    switch (error) {
        case BorrowError::detached:
            return "the session is detached";
        case BorrowError::noSurface:
            return "there is no surface";
        case BorrowError::suspended:
            return "the session is suspended";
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
};

/// @brief What awaitIdle() found.
enum class IdleStatus : std::uint8_t {
    idle,           ///< Nothing is borrowed and the revoked surfaces are released.
    timedOut,       ///< Something is still borrowed: nothing was released under it.
    wouldDeadlock,  ///< The calling thread holds a borrow.
    presenting,     ///< The surface is still available: suspend or lose it first.
};

namespace detail {

class SurfaceCore final : public std::enable_shared_from_this<SurfaceCore> {
public:
    struct Slot {
        Generation                   generation{0};
        NativeSurface                surface;
        std::size_t                  borrows{0};
        bool                         revoked{false};
        std::vector<std::thread::id> holders{};  // the thread of each borrow, to refuse a wait that would never end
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

    /// Revokes whatever surface there is, as at a remount or a lost container.
    void drop(std::string why) {
        {
            std::lock_guard lock(mutex);
            if (detached || !current)
                return;
            revokeLocked(current);
            current.reset();
            diagnostic = std::move(why);
            changedLocked();
        }
        reap();
        notify();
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

    /// The thread now holding a borrow, after its lease was moved there.
    void hand(std::shared_ptr<Slot> const& slot, std::thread::id& holder) noexcept {
        const auto here = std::this_thread::get_id();
        if (holder == here)
            return;
        std::lock_guard lock(mutex);
        if (const auto found = std::ranges::find(slot->holders, holder); found != slot->holders.end())
            *found = here;
        holder = here;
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
        const auto here     = std::this_thread::get_id();
        const auto held     = [&](const std::shared_ptr<Slot>& slot) {
            return slot && std::ranges::find(slot->holders, here) != slot->holders.end();
        };
        const auto quiet = [&] {
            return draining.empty() && (!current || current->borrows == 0);
        };
        // A release is host code, which may announce or resume a surface: what is found is judged again after each.
        for (;;) {
            {
                std::unique_lock lock(mutex);
                if (current && !suspended && !detached)
                    return IdleStatus::presenting;
                if (held(current) || std::ranges::any_of(draining, held))
                    return IdleStatus::wouldDeadlock;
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

    // ---- any thread ----

    struct Borrowed {
        std::shared_ptr<Slot> slot;
        std::thread::id       thread;
    };

    [[nodiscard]] std::expected<Borrowed, BorrowError> borrow() {
        std::lock_guard lock(mutex);
        if (detached)
            return std::unexpected(BorrowError::detached);
        if (!current)
            return std::unexpected(BorrowError::noSurface);
        if (suspended)
            return std::unexpected(BorrowError::suspended);
        const auto here = std::this_thread::get_id();
        current->holders.push_back(here);
        ++current->borrows;
        return Borrowed{current, here};
    }

    void giveBack(const Borrowed& borrowed) noexcept {
        bool release = false;
        {
            std::lock_guard lock(mutex);
            auto&           slot = *borrowed.slot;
            if (const auto found = std::ranges::find(slot.holders, borrowed.thread); found != slot.holders.end())
                slot.holders.erase(found);
            --slot.borrows;
            if (slot.revoked && slot.borrows == 0) {
                releasable.push_back(std::move(slot.surface.release));
                std::erase(draining, borrowed.slot);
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
        return !detached && !suspended && slot == current && !slot->revoked;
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
            postToInterface(executor, loopSession, [core = shared_from_this(), work = std::move(work)] {
                work(*core);
            });
        } catch (...) {
            // Allocation failed: a pending release stays in the queue for the next interface operation.
        }
    }

private:
    [[nodiscard]] SurfaceSnapshot snapshotLocked() const {
        SurfaceSnapshot value{.revision = revision, .generation = 0, .state = SurfaceState::none, .diagnostic = diagnostic};
        if (detached)
            value.state = SurfaceState::detached;
        else if (suspended)
            value.state = SurfaceState::suspended;
        else if (current)
            value.state = SurfaceState::available;
        if (current && !detached)
            value.generation = current->generation;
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
            postToInterface(executor, loopSession, [core = shared_from_this()] {
                core->deliver();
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
    std::condition_variable            changed;
    std::shared_ptr<Slot>              current;
    std::vector<std::shared_ptr<Slot>> draining;    // revoked, still borrowed
    std::vector<std::function<void()>> releasable;  // due, waiting for the interface thread
    Generation                         generations{0};
    std::uint64_t                      revision{0};
    std::string                        diagnostic;
    bool                               suspended{false};
    bool                               detached{false};
    bool                               notificationPending{false};
};

}  // namespace detail

/// @brief A borrow of one generation of the surface. Movable, returned by release() or the destructor, from any thread.
class Lease {
    std::shared_ptr<detail::SurfaceCore> core;
    detail::SurfaceCore::Borrowed        borrowed;

public:
    Lease() = default;
    Lease(std::shared_ptr<detail::SurfaceCore> surface, detail::SurfaceCore::Borrowed value) : core(std::move(surface)), borrowed(std::move(value)) { }
    Lease(Lease&& other) noexcept : core(std::move(other.core)), borrowed(std::move(other.borrowed)) {
        take();
    }
    Lease& operator=(Lease&& other) noexcept {
        if (this != &other) {
            release();
            core     = std::move(other.core);
            borrowed = std::move(other.borrowed);
            take();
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
        return core && core->isCurrent(borrowed.slot);
    }
    [[nodiscard]] Generation generation() const noexcept {
        return core ? borrowed.slot->generation : 0;
    }
    [[nodiscard]] SurfaceKind kind() const noexcept {
        return core ? borrowed.slot->surface.kind : SurfaceKind::test;
    }
    /// The native object, valid while this borrow is held; null once returned.
    [[nodiscard]] void* native() const noexcept {
        return core ? borrowed.slot->surface.handle : nullptr;
    }
    /// Returns the borrow; without effect the second time.
    void release() noexcept {
        if (!core)
            return;
        const auto held = std::exchange(core, nullptr);
        held->giveBack(borrowed);
        borrowed = {};
    }

private:
    /// The borrow now belongs to the thread that received the lease: awaitIdle() judges a deadlock on it.
    void take() noexcept {
        if (core)
            core->hand(borrowed.slot, borrowed.thread);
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
        return core ? core->snapshot() : SurfaceSnapshot{.revision = 0, .generation = 0, .state = SurfaceState::detached, .diagnostic = {}};
    }
};

}  // namespace webfront::graphics
