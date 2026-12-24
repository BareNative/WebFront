// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: What a native engine of the example implements, and the engine without a GPU that tests and the benchmark use.
// Thread: worker-safe | Alloc: unrestricted
// LLM: the real engines (Vulkan, Metal, Direct3D) come with their adapters; this one draws nothing and says so

#pragma once

#include "SceneControls.hpp"
#include <webfront/components/graphics/Surface.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace nativerender {

/// @brief An engine draws a frame, shows it in the surface it was lent and says when the frame is finished.
class Engine {
public:
    Engine()                         = default;
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&)                 = delete;
    Engine& operator=(Engine&&)      = delete;
    virtual ~Engine()                = default;

    /// Starts drawing `frame` and shows it in the surface of `lease`, which the engine, or the presenter of the library it uses, keeps as
    /// long as something uses that surface. `done` is called exactly once, on any thread, when the frame is finished, shown or not: not
    /// when this function returns. May block, as a swapchain does.
    virtual void submitTo(const Frame& frame, webfront::graphics::Lease lease, std::function<void()> done) = 0;
    /// Makes a `submitTo()` that blocks, and the next ones, return soon: called when the presenter stops, from another thread, so
    /// that closing a window never waits for a swapchain. A frame already submitted still calls `done` when the GPU is done with it.
    /// Required: an engine whose `submitTo` can block must unblock the one in progress and those that race with the stop, or the
    /// presenter waits for its swapchain. An engine that never blocks implements it as a no-op.
    virtual void interrupt() noexcept = 0;
};

/// @brief An engine that presents by itself, into the native target of the surface: the lease goes back when the frame is finished.
class TargetEngine : public Engine {
public:
    /// Starts drawing `frame` into `target`, which stays valid until `done` runs: when the GPU (and the presentation) no longer use it.
    virtual void submit(const Frame& frame, void* target, std::function<void()> done) = 0;

    void submitTo(const Frame& frame, webfront::graphics::Lease lease, std::function<void()> done) final {
        const auto held = std::make_shared<webfront::graphics::Lease>(std::move(lease));
        submit(frame, held->native(), [held, done = std::move(done)] {
            held->release();
            done();
        });
    }
};

/// @brief An engine with no GPU: it records what it was asked and finishes each frame when told, or at once.
class SimulatedEngine final : public TargetEngine {
public:
    struct Submission {
        std::uint64_t sequence{};
        bool          targeted{false};  ///< Whether a target was lent; the pointer itself is not kept past the borrow.
        std::uint32_t passes{};
        std::uint64_t tick{};
    };

    /// With `manual`, a frame ends at complete(); otherwise `gpuTime` after its submission, on the calling thread, which is
    /// also the pace of a swapchain.
    explicit SimulatedEngine(bool manual = false, std::chrono::microseconds gpuTime = {}) : manualCompletion(manual), gpu(gpuTime) { }

    void submit(const Frame& frame, void* target, std::function<void()> done) override {
        {
            const std::scoped_lock lock{mutex};
            log.push_back({frame.sequence, target != nullptr, frame.passes, frame.tick});
            if (manualCompletion) {
                waiting.push_back(std::move(done));
                return;
            }
        }
        if (gpu.count() > 0) {
            std::unique_lock lock{mutex};
            wake.wait_for(lock, gpu, [&] {
                return interrupted;
            });
        }
        done();
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{mutex};
            interrupted = true;  // latched: a submission that starts after the interruption returns at once too
        }
        wake.notify_all();
    }

    /// Finishes the oldest frame still on the GPU; false when none.
    bool complete() {
        std::function<void()> done;
        {
            const std::scoped_lock lock{mutex};
            if (waiting.empty())
                return false;
            done = std::move(waiting.front());
            waiting.pop_front();
        }
        done();
        return true;
    }
    [[nodiscard]] std::size_t onGpu() const {
        const std::scoped_lock lock{mutex};
        return waiting.size();
    }
    [[nodiscard]] std::vector<Submission> submissions() const {
        const std::scoped_lock lock{mutex};
        return log;
    }

private:
    bool                              manualCompletion;
    std::chrono::microseconds         gpu;
    mutable std::mutex                mutex;
    std::condition_variable           wake;
    bool                              interrupted{false};
    std::deque<std::function<void()>> waiting;
    std::vector<Submission>           log;
};

}  // namespace nativerender
