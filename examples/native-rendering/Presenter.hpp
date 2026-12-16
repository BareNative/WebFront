// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The engine thread of the example: waits for a presentable surface, keeps each lease until the GPU is done, stops on loss.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 6 in code; read it before changing the order of release() and the counters

#pragma once

#include "Engine.hpp"
#include "SceneControls.hpp"
#include <webfront/components/graphics/Surface.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

namespace nativerender {

/// @brief What the presenter knows of one frame, when the engine says it is finished. Times are nanoseconds of the steady clock.
struct FrameEvent {
    std::uint64_t sequence{};
    std::uint64_t settingsRevision{};  ///< The revision of the settings the frame was made with: the first frame of a revision answers its command.
    std::int64_t  produced{};          ///< The frame's content is known.
    std::int64_t  submitted{};         ///< Just before the engine's submit.
    std::int64_t  completed{};         ///< The engine says the GPU is done.
    std::uint32_t generation{};
};

/// @brief Draws into the surface of a session from its own thread, as the contract asks of an engine:
///  - with no presentable surface (none yet, lost, suspended, hidden) it sleeps on `Surface::wait`: no loop spins;
///  - each lease is kept until the engine says the GPU is done with the frame, not until `submit` returns;
///  - nothing is submitted once the lease is no longer current;
///  - the commands of the page apply at the start of a frame, and nothing here waits for the page to answer.
class Presenter {
public:
    struct Options {
        /// The size of the frames, in pixels. 0: that of the surface, as the host publishes it.
        int                       width{1280};
        int                       height{720};
        unsigned                  maxInFlight{2};
        std::chrono::microseconds frameInterval{};  ///< Period of the frames, counted from deadline to deadline; 0 leaves the pace to the engine.
        std::chrono::milliseconds idleWait{50};     ///< How often a sleeping thread looks at the stop request.
        std::chrono::milliseconds telemetryEvery{100};
        /// Called on the engine thread once a frame is prepared and before the last check of the surface: a seam for tests that
        /// revoke the surface at that moment.
        std::function<void()>                 prepared{};
        std::function<void(const Telemetry&)> publish{};  ///< Called by the engine thread, at most each `telemetryEvery`.
        /// Called for every finished frame, on the thread that finished it, before the frame stops counting as in flight, so
        /// `stop()` returns after the last call. It must not block: it is on the engine's path.
        std::function<void(const FrameEvent&)> observe{};
    };

    Presenter(webfront::graphics::Surface surface, Engine& engine, Controls& controls, Options options)
        : state(std::make_shared<State>(std::move(surface), engine, controls, std::move(options))) { }
    Presenter(const Presenter&)            = delete;
    Presenter& operator=(const Presenter&) = delete;
    Presenter(Presenter&&)                 = delete;
    Presenter& operator=(Presenter&&)      = delete;
    ~Presenter() {
        static_cast<void>(stop());
    }

    void start() {
        worker = std::jthread([state = state] {
            run(*state);
        });
    }
    /// Stops the thread and waits, at most `timeout`, for the frames still on the GPU. False when the engine never finished them.
    bool stop(std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
        {
            const std::scoped_lock lock{state->mutex};
            state->stopping = true;
        }
        state->changed.notify_all();
        state->engine.interrupt();  // a submit that blocks on a swapchain must not hold the window's close
        if (worker.joinable())
            worker.join();
        std::unique_lock lock{state->mutex};
        return state->changed.wait_for(lock, timeout, [&] {
            return state->telemetry.inFlight == 0;
        });
    }
    [[nodiscard]] Telemetry telemetry() const {
        const std::scoped_lock lock{state->mutex};
        return state->telemetry;
    }
    [[nodiscard]] std::uint32_t replacedTelemetry() const {
        return state->coalescer.replaced();
    }

private:
    struct State : std::enable_shared_from_this<State> {
        State(webfront::graphics::Surface s, Engine& e, Controls& c, Options o)
            : surface(std::move(s)), engine(e), controls(c), options(std::move(o)), coalescer(options.telemetryEvery) { }
        webfront::graphics::Surface surface;
        Engine&                     engine;
        Controls&                   controls;
        Options                     options;
        Coalescer                   coalescer;
        mutable std::mutex          mutex;
        std::condition_variable     changed;
        bool                        stopping{false};
        Telemetry                   telemetry{};
    };

    static std::int64_t nowNanoseconds() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static void publishDue(State& state) {
        if (!state.options.publish)
            return;
        if (const auto due = state.coalescer.take(std::chrono::steady_clock::now()))
            state.options.publish(*due);
    }

    /// The thread: a frame at a time, until stopped or until the session is detached.
    static void run(State& state) {
        using webfront::graphics::SurfaceState;
        std::uint64_t seen = 0, sequence = 0, tick = 0;
        auto          nextFrame = std::chrono::steady_clock::now();
        for (;;) {
            {
                const std::scoped_lock lock{state.mutex};
                if (state.stopping)
                    return;
            }
            {
                // Capacity first: a lease is borrowed only for a frame that is about to be prepared, so a revocation has nothing to
                // wait for that did not touch the surface.
                std::unique_lock lock{state.mutex};
                state.changed.wait(lock, [&] {
                    return state.stopping || state.telemetry.inFlight < state.options.maxInFlight;
                });
                if (state.stopping)
                    return;
            }
            auto lease = state.surface.borrow();
            if (!lease) {
                // Nothing to draw into: sleep until the state changes instead of looping.
                const auto snapshot = state.surface.wait(seen, state.options.idleWait);
                seen                = snapshot.revision;
                if (snapshot.state == SurfaceState::detached)
                    return;
                publishDue(state);
                continue;
            }
            const auto dropped = [&] {
                const std::scoped_lock lock{state.mutex};
                ++state.telemetry.droppedOnLoss;
                state.coalescer.push(state.telemetry);
            };
            if (!lease->current()) {
                dropped();
                continue;  // the lease goes back here; the next borrow is refused until a new surface comes
            }
            const auto [settings, settingsRevision] = state.controls.snapshot();
            const auto revision                     = settingsRevision;  // a structured binding cannot be captured
            if (!settings.paused)
                ++tick;
            int width = state.options.width, height = state.options.height;
            if (width <= 0 || height <= 0) {
                const auto geometry = state.surface.snapshot().geometry;
                const auto pixels   = geometry ? geometry->pixels() : webfront::graphics::PixelRect{};
                width               = pixels.width;
                height              = pixels.height;
            }
            const auto frame    = frameAt(++sequence, tick, settings, width, height);
            const auto produced = nowNanoseconds();
            const auto held     = std::make_shared<webfront::graphics::Lease>(std::move(*lease));
            // The surface may have been revoked or suspended while the frame was prepared: the last check is at the submission.
            if (state.options.prepared)
                state.options.prepared();
            if (!held->current()) {
                dropped();
                held->release();
                continue;
            }
            void* target = held->native();
            {
                const std::scoped_lock lock{state.mutex};
                ++state.telemetry.submitted;
                ++state.telemetry.inFlight;
                state.telemetry.generation = static_cast<std::uint32_t>(held->generation());
                state.coalescer.push(state.telemetry);
            }
            const auto started   = std::chrono::steady_clock::now();
            const auto submitted = nowNanoseconds();
            // The completion owns the lease and the state: it may run on another thread, after this one ended.
            state.engine.submit(frame,
                                target,
                                [owner = state.shared_from_this(),
                                 held,
                                 started,
                                 submitted,
                                 produced,
                                 revision,
                                 sequence,
                                 generation = static_cast<std::uint32_t>(held->generation())] {
                                    const auto finished = nowNanoseconds();
                                    held->release();
                                    const auto took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
                                    // The observer first: a caller that saw stop() return has seen every event.
                                    if (owner->options.observe)
                                        owner->options.observe({sequence, revision, produced, submitted, finished, generation});
                                    {
                                        const std::scoped_lock lock{owner->mutex};
                                        --owner->telemetry.inFlight;
                                        ++owner->telemetry.completed;
                                        owner->telemetry.lastFrameMs = took;
                                        owner->coalescer.push(owner->telemetry);
                                        owner->changed.notify_all();
                                    }
                                });
            publishDue(state);
            if (state.options.frameInterval.count() > 0) {
                // From deadline to deadline: the time the engine took is part of the period, not added to it, and a late frame
                // does not make the next ones burst to catch up.
                nextFrame += state.options.frameInterval;
                if (const auto now = std::chrono::steady_clock::now(); nextFrame < now)
                    nextFrame = now;
                std::unique_lock lock{state.mutex};
                state.changed.wait_until(lock, nextFrame, [&] {
                    return state.stopping;
                });
            }
        }
    }

    std::shared_ptr<State> state;
    std::jthread           worker;
};

}  // namespace nativerender
