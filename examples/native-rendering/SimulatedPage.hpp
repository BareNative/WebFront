// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — examples
// Role: The page of the presentation bench: a thread that receives the telemetry, and whose script can stall once (#1295).
// Thread: thread-safe | Alloc: unrestricted
// LLM: no browser; a stall that began is waited for, never judged by the time at which it is read

#pragma once

#include "SceneControls.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace nativerender {

/// A page that receives the telemetry on its own thread; with `block` it stops once, for `length`, when it is armed.
class SimulatedPage {
public:
    using Clock = std::chrono::steady_clock;
    struct Stall {
        Clock::time_point began;
        Clock::time_point ended;
    };

    explicit SimulatedPage(bool block, std::chrono::milliseconds length = std::chrono::seconds{1})
        : blocking(block), stallLength(length), worker([this] {
              run();
          }) { }
    SimulatedPage(const SimulatedPage&)            = delete;
    SimulatedPage& operator=(const SimulatedPage&) = delete;
    ~SimulatedPage() {
        {
            const std::scoped_lock lock{mutex};
            done = true;
        }
        changed.notify_all();
        worker.join();
    }
    /// Sets when the stall happens (from the real start of the measured window) and wakes the page for it, whether or not a message
    /// arrives.
    void arm(Clock::time_point when) {
        {
            const std::scoped_lock lock{mutex};
            at    = when;
            armed = true;
        }
        changed.notify_all();
    }
    /// Never waits: a value replaces the one still queued, as the bridge's own queue is drained later by the page.
    void receive(const Telemetry& value) {
        {
            const std::scoped_lock lock{mutex};
            if (pending)
                ++replaced;
            pending = value;
        }
        changed.notify_all();
    }
    [[nodiscard]] bool stallBegan() const {
        const std::scoped_lock lock{mutex};
        return began.has_value();
    }
    /// The stall, once it is over when it began; nothing, at once, when it has not begun.
    [[nodiscard]] std::optional<Stall> awaitStall() const {
        std::unique_lock lock{mutex};
        if (!began)
            return std::nullopt;
        changed.wait(lock, [&] {
            return ended.has_value();
        });
        return Stall{*began, *ended};
    }
    [[nodiscard]] unsigned replacedValues() const {
        const std::scoped_lock lock{mutex};
        return replaced;
    }

private:
    void run() {
        std::unique_lock lock{mutex};
        for (;;) {
            // The stall comes at its time whether or not a telemetry message arrives: the page is woken for it.
            // Arming is itself a reason to wake: the wait is then restarted with the deadline.
            const auto armedBefore = armed;
            if (blocking && armed && !began)
                changed.wait_until(lock, at, [&] {
                    return done || pending;
                });
            else
                changed.wait(lock, [&] {
                    return done || pending || armed != armedBefore;
                });
            if (done)
                return;
            pending.reset();
            if (blocking && armed && !began && Clock::now() >= at) {
                began = Clock::now();
                lock.unlock();
                std::this_thread::sleep_for(stallLength);  // a script of the page that runs
                lock.lock();
                ended = Clock::now();
                changed.notify_all();
            }
        }
    }

    const bool                       blocking;
    const std::chrono::milliseconds  stallLength;
    Clock::time_point                at;
    mutable std::mutex               mutex;
    mutable std::condition_variable  changed;
    std::optional<Telemetry>         pending;
    unsigned                         replaced{0};
    bool                             done{false};
    bool                             armed{false};
    std::optional<Clock::time_point> began;
    std::optional<Clock::time_point> ended;
    std::jthread                     worker;  // last: it reads all the others
};

}  // namespace nativerender
