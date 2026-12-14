// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: Posting a piece of work to the interface thread of a UIExecutor, with no caller to complete.
// Thread: thread-safe | Alloc: heap-init
// LLM: internal of the graphics component; dropped work is not an error

#pragma once

#include "../../frontend/UIExecutor.hpp"

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace webfront::graphics::detail {

/// One posted piece of work, which frees itself when its operation completes, whatever the outcome.
struct InterfaceJob {
    struct Receiver {
        using receiver_concept = frontend::ex::receiver_tag;
        InterfaceJob* job;

        void set_value() noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            try {
                owned->work();
            } catch (...) {
                // Posted work has no caller to tell.
            }
        }
        void set_error(std::exception_ptr) noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            *owned->failed = true;
        }
        void set_stopped() noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
        }
    };
    std::shared_ptr<std::atomic<bool>> failed{std::make_shared<std::atomic<bool>>(false)};
    std::function<void()>              work;
    frontend::ex::connect_result_t<decltype(std::declval<const frontend::UIExecutor&>().schedule()), Receiver> operation;

    InterfaceJob(const frontend::UIExecutor& loop, std::function<void()> function)
        : work(std::move(function)), operation(frontend::ex::connect(loop.schedule(), Receiver{this})) { }
};

/// Runs `work` on the interface thread of the loop `session`; it is dropped, on whatever thread notices, when no loop can
/// run it. A later loop of the same executor, possibly on another thread, never runs work meant for this one.
/// False when the posting failed before this returns (the loop could not be woken): it may be tried again.
inline bool postToInterface(const frontend::UIExecutor& executor, const std::optional<frontend::UISession>& session, std::function<void()> work) {
    auto*      job    = new InterfaceJob(executor, [executor, session, work = std::move(work)] {
        if (executor.session() == session)
            work();
    });
    const auto failed = job->failed;  // the job frees itself, possibly before start() returns
    frontend::ex::start(job->operation);
    return !*failed;
}

}  // namespace webfront::graphics::detail
