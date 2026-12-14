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

#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace webfront::graphics::detail {

/// Runs `work` on the interface thread of the loop `session`; it is dropped, on whatever thread notices, when no loop can
/// run it. A later loop of the same executor, possibly on another thread, never runs work meant for this one. A posting
/// that fails because the loop could not be woken, at once or later with the wake of another thread, is tried again while
/// `attempts` remain; `givenUp` is then told that the work will never run.
inline void postToInterface(const frontend::UIExecutor&               executor,
                            const std::optional<frontend::UISession>& session,
                            std::function<void()>                     work,
                            unsigned                                  attempts = 1,
                            std::function<void()>                     givenUp  = {});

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
                else if (owned->givenUp)
                    owned->givenUp();
            } catch (...) {
                // Posted work has no caller to tell.
            }
        }
        void set_error(std::exception_ptr) noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            try {
                if (owned->attempts > 1)
                    postToInterface(owned->executor, owned->session, std::move(owned->work), owned->attempts - 1, std::move(owned->givenUp));
                else if (owned->givenUp)
                    owned->givenUp();
            } catch (...) {
                // Allocation failed: the work is dropped, as when no loop can run it.
            }
        }
        void set_stopped() noexcept {
            const std::unique_ptr<InterfaceJob> owned{job};
            try {
                if (owned->givenUp)
                    owned->givenUp();
            } catch (...) {
                // As above.
            }
        }
    };
    frontend::UIExecutor                                                                                       executor;
    std::optional<frontend::UISession>                                                                         session;
    std::function<void()>                                                                                      work;
    unsigned                                                                                                   attempts;
    std::function<void()>                                                                                      givenUp;
    frontend::ex::connect_result_t<decltype(std::declval<const frontend::UIExecutor&>().schedule()), Receiver> operation;

    InterfaceJob(const frontend::UIExecutor&               loop,
                 const std::optional<frontend::UISession>& expected,
                 std::function<void()>                     function,
                 unsigned                                  tries,
                 std::function<void()>                     abandoned)
        : executor(loop),
          session(expected),
          work(std::move(function)),
          attempts(tries),
          givenUp(std::move(abandoned)),
          operation(frontend::ex::connect(loop.schedule(), Receiver{this})) { }
};

inline void postToInterface(const frontend::UIExecutor&               executor,
                            const std::optional<frontend::UISession>& session,
                            std::function<void()>                     work,
                            unsigned                                  attempts,
                            std::function<void()>                     givenUp) {
    auto* job = new InterfaceJob(executor, session, std::move(work), attempts, std::move(givenUp));
    frontend::ex::start(job->operation);
}

}  // namespace webfront::graphics::detail
