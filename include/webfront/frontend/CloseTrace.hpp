// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — frontend
// Role: Where the closing of a native window got to, for the diagnostic of a window that does not close (#888).
// Thread: worker-safe | Alloc: heap-init
// LLM: diagnostic only; written on the interface thread, read from any thread, never drives behaviour

// A window that does not close leaves no trace of where it stopped: the request may never have reached the interface
// thread, the thread may not process the message, or the loop may not end. A frontend notes each stage of the closing of
// its application window here, and a host that gave up waiting reads them with describe(). Each stage keeps how many
// times it was reached and when first, so that a request repeated every 10 ms takes no more room than one. A frontend
// that notes nothing is described as such.

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>

namespace webfront::frontend::detail {

/// The stages of closing the application's window, in the order a close reaches them.
enum class CloseStage : std::size_t {
    posted,             ///< The close request reached the interface thread and its message was posted.
    refused,            ///< The message could not be posted (a full message queue, a window that is gone).
    received,           ///< The window procedure received the close.
    controllerClosing,  ///< The engine's controller is being closed.
    controllerClosed,
    windowDestroyed,
    loopEnded,  ///< The message loop of the session returned.
    released,   ///< The session and what it initialised are released: open() is about to return.
    count
};

inline constexpr std::array<std::string_view, static_cast<std::size_t>(CloseStage::count)> closeStageNames{"close message posted",
                                                                                                           "close message refused",
                                                                                                           "close message received",
                                                                                                           "closing the controller",
                                                                                                           "controller closed",
                                                                                                           "window destroyed",
                                                                                                           "message loop ended",
                                                                                                           "session released"};

/// @brief The stages reached since the last reset(), readable from any thread.
class CloseTrace {
    using Clock                  = std::chrono::steady_clock;
    static constexpr auto stages = static_cast<std::size_t>(CloseStage::count);

    std::array<std::atomic<unsigned>, stages>  reached{};
    std::array<std::atomic<long long>, stages> first{};  // Clock ticks

public:
    /// A new window: what an earlier one reached is forgotten.
    void reset() noexcept {
        for (std::size_t i = 0; i < stages; ++i) {
            reached[i] = 0;
            first[i]   = 0;
        }
    }
    void note(CloseStage stage) noexcept {
        const auto i        = static_cast<std::size_t>(stage);
        long long  expected = 0;
        first[i].compare_exchange_strong(expected, Clock::now().time_since_epoch().count());
        ++reached[i];
    }
    [[nodiscard]] unsigned times(CloseStage stage) const noexcept {
        return reached[static_cast<std::size_t>(stage)];
    }
    /// One line for each stage reached, with when it was first reached relative to `origin`, or that none was.
    [[nodiscard]] std::string describe(Clock::time_point origin) const {
        std::string text;
        for (std::size_t i = 0; i < stages; ++i) {
            const unsigned n = reached[i];
            if (n == 0)
                continue;
            const auto after = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::duration{first[i].load()} - origin.time_since_epoch());
            text            += "  " + std::string(closeStageNames[i]) + " at " + std::to_string(after.count()) + " ms";
            if (n > 1)
                text += " (" + std::to_string(n) + " times)";
            text += '\n';
        }
        return text.empty() ? "  no close stage was reached\n" : text;
    }
};

/// The trace of the application's window (one per process: a secondary window notes nothing).
[[nodiscard]] inline CloseTrace& closeTrace() noexcept {
    static CloseTrace trace;
    return trace;
}

}  // namespace webfront::frontend::detail
