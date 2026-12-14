// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: A deterministic host for tests: a loop driven turn by turn, containers with injectable failures and resource counters.
// Thread: ui-loop | Alloc: unrestricted
// LLM: test double of ADR-031, not for an application's window; no toolkit, no GPU, no server

// A host without a toolkit (ADR-031), to test an engine or an application against the graphics contract:
// @code
// webfront::graphics::testing::TestLoop loop;                  // the calling thread is the interface thread
// auto container = webfront::graphics::testing::TestContainer::make();
// auto session   = webfront::graphics::Session::attach(loop.executor(), container, options);
// container->close();                                          // as the user closing the window
// loop.runUntilIdle();
// require(container->resources().views == 0);
// @endcode

#pragma once

#include "../../frontend/UIExecutor.hpp"
#include "Capabilities.hpp"
#include "Host.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::graphics::testing {

/// @brief An interface loop that runs only when the test turns it. The thread that builds it is its interface thread.
class TestLoop {
    frontend::UIExecutorHost host;
    std::atomic<std::size_t> wakes{0};
    std::size_t              turned{0};
    std::atomic<unsigned>    wakeFailures{0};

    std::function<void()> beforeWake{};

    void wake() {
        if (beforeWake)
            std::exchange(beforeWake, {})();
        if (wakeFailures != 0) {
            --wakeFailures;
            throw std::runtime_error("the test loop refuses to wake");
        }
        ++wakes;
    }

public:
    TestLoop() {
        host.attach([this] {
            wake();
        });
    }
    TestLoop(const TestLoop&)            = delete;
    TestLoop& operator=(const TestLoop&) = delete;
    TestLoop(TestLoop&&)                 = delete;
    TestLoop& operator=(TestLoop&&)      = delete;
    ~TestLoop() {
        host.close();
    }

    [[nodiscard]] frontend::UIExecutor executor() const {
        return host.executor();
    }
    /// Runs one pass of the loop when it was woken; false when there was nothing to do.
    bool turn() {
        if (wakes.exchange(0) == 0)
            return false;
        ++turned;
        host.drain();
        return true;
    }
    /// Turns until no wake is pending; returns the number of turns made by this call.
    std::size_t runUntilIdle() {
        std::size_t made = 0;
        while (turn())
            ++made;
        return made;
    }
    [[nodiscard]] std::size_t turns() const noexcept {
        return turned;
    }
    /// Runs `during` inside the next wake, on the posting thread and before it fails if failWakes() asks so.
    void duringNextWake(std::function<void()> during) {
        beforeWake = std::move(during);
    }
    /// The next `count` wakes throw, as a host whose notification fails: the work each was for is given up with that error.
    void failWakes(unsigned count) noexcept {
        wakeFailures = count;
    }
    /// Ends this loop and attaches a new one to the same executor on the calling thread, as a host that restarts its loop.
    void restart() {
        host.close();
        wakes = 0;
        host.attach([this] {
            wake();
        });
    }
    /// Ends the loop, as a window closing would: pending work is abandoned.
    void close() noexcept {
        host.close();
    }
};

/// @brief What a container has been asked to hold, and what it still holds.
struct Resources {
    std::size_t views{0};           ///< Mounted and not destroyed.
    std::size_t subscriptions{0};   ///< Watching and not dropped.
    std::size_t surfaces{0};        ///< Announced and not released.
    std::size_t mounted{0};         ///< Views ever mounted.
    std::size_t watched{0};         ///< Subscriptions ever made.
    std::size_t released{0};        ///< Surfaces released.
    std::size_t releasedTwice{0};   ///< Releases beyond the first: always 0 for a correct session.
    std::size_t releasedAbroad{0};  ///< Releases off the interface thread: always 0 while the loop runs.
};

/// @brief A container that does what the test tells it to.
class TestContainer final : public SurfaceContainer {
    std::shared_ptr<Resources> counts = std::make_shared<Resources>();

    class View final : public MountedView {
        std::shared_ptr<Resources> counts;
        std::function<void()>      gone;

    public:
        explicit View(std::shared_ptr<Resources> value, std::function<void()> destroyed) : counts(std::move(value)), gone(std::move(destroyed)) {
            ++counts->views;
            ++counts->mounted;
        }
        View(const View&)            = delete;
        View& operator=(const View&) = delete;
        View(View&&)                 = delete;
        View& operator=(View&&)      = delete;
        ~View() override {
            --counts->views;
            if (gone)
                gone();
        }
    };

    class Watch final : public Subscription {
        std::shared_ptr<Resources> counts;
        std::function<void()>      gone;

    public:
        explicit Watch(std::shared_ptr<Resources> value, std::function<void()> destroyed) : counts(std::move(value)), gone(std::move(destroyed)) {
            ++counts->subscriptions;
            ++counts->watched;
        }
        Watch(const Watch&)            = delete;
        Watch& operator=(const Watch&) = delete;
        Watch(Watch&&)                 = delete;
        Watch& operator=(Watch&&)      = delete;
        ~Watch() override {
            --counts->subscriptions;
            if (gone)
                gone();
        }
    };

public:
    Offer offered   = Offer::combining({Composition::adjacentViewport, Composition::overlay, Composition::uiTexture},
                                       {Presentation::nativeTarget, Presentation::imageImport},
                                       {InputRouting::toolkit, InputRouting::page, InputRouting::regions});
    bool  failMount = false;  ///< mountView() throws.
    bool  failWatch = false;  ///< watch() returns nullptr.
    /// Run inside mountView() and watch(), as a toolkit that notifies while being called.
    std::function<void()> duringMount{};
    std::function<void()> duringViewDestruction{};          ///< Run by the destructor of a view mounted since.
    std::function<void()> duringSubscriptionDestruction{};  ///< Run by the destructor of a later subscription.
    std::function<void()> duringOffer{};                    ///< Run once, when the offer is next asked.
    std::function<void()> duringWatch{};

    /// The requests mountView() received, in order.
    std::vector<ViewRequest> requests{};
    /// The events of every watch() made, oldest first: keeping the weak handle lets a test send a late notification.
    std::vector<std::weak_ptr<ContainerEvents>> watchers{};

    [[nodiscard]] static std::shared_ptr<TestContainer> make() {
        return std::make_shared<TestContainer>();
    }

    [[nodiscard]] const Resources& resources() const noexcept {
        return *counts;
    }

    [[nodiscard]] Offer offer() override {
        if (duringOffer)
            std::exchange(duringOffer, {})();
        return offered;
    }
    [[nodiscard]] std::unique_ptr<MountedView> mountView(const ViewRequest& request) override {
        requests.push_back(request);
        if (failMount)
            throw std::runtime_error("the test container refuses to mount a view");
        auto view = std::make_unique<View>(counts, duringViewDestruction);
        if (duringMount)
            duringMount();
        return view;
    }
    [[nodiscard]] std::unique_ptr<Subscription> watch(std::weak_ptr<ContainerEvents> events) override {
        if (failWatch)
            return nullptr;
        watchers.push_back(std::move(events));
        auto subscription = std::make_unique<Watch>(counts, duringSubscriptionDestruction);
        if (duringWatch)
            duringWatch();
        return subscription;
    }

    /// Announces a new surface, whose release is counted; the generation, or why the session refused it.
    std::expected<Generation, SessionError> present() {
        const auto receiver = events();
        if (!receiver)
            return std::unexpected(SessionError::detached);
        return receiver->surfaceAvailable(makeSurface());
    }
    /// A full HD view at scale 1, the geometry a test starts from.
    [[nodiscard]] static Geometry makeGeometry() {
        return {
            .bounds    = {.x = 0, .y = 0, .width = 1920, .height = 1080},
            .scale     = 1,
            .rotation  = Rotation::none,
            .safeArea  = {},
            .visible   = true,
            .refreshHz = 60
        };
    }
    /// Reports the geometry of the surface of `generation`; false when the session refused it or nothing is watching.
    bool reshape(Generation generation, const Geometry& geometry, std::uint64_t sequence = 0) {
        const auto receiver = events();
        return receiver && receiver->geometryChanged(generation, geometry, sequence).has_value();
    }
    /// The surface present() announces, to be sent by the test itself (late or to another receiver).
    [[nodiscard]] NativeSurface makeSurface() {
        ++counts->surfaces;
        auto       object  = std::make_shared<int>(0);
        auto       done    = std::make_shared<bool>(false);
        auto       counted = counts;
        const auto at      = std::this_thread::get_id();
        return {.kind   = SurfaceKind::test,
                .handle = object.get(),
                .release =
                    [counted, object, done, at] {
                        if (std::exchange(*done, true)) {
                            ++counted->releasedTwice;
                            return;
                        }
                        if (std::this_thread::get_id() != at)
                            ++counted->releasedAbroad;
                        --counted->surfaces;
                        ++counted->released;
                    },
                .ticket   = 0,
                .geometry = makeGeometry()};
    }
    /// Reports the surface of `generation` as destroyed; false when nothing is watching.
    bool loseSurface(Generation generation, std::string why = "the test destroyed the surface") {
        const auto receiver = events();
        return receiver && receiver->surfaceLost(generation, std::move(why)).has_value();
    }
    bool suspend() {
        const auto receiver = events();
        return receiver && receiver->suspend().has_value();
    }
    bool resume() {
        const auto receiver = events();
        return receiver && receiver->resume().has_value();
    }

    /// The receiver of the latest watch, empty when the session dropped it.
    [[nodiscard]] std::shared_ptr<ContainerEvents> events() const {
        return watchers.empty() ? nullptr : watchers.back().lock();
    }
    /// Reports the container as closed for good; false when nothing is watching.
    bool close() {
        const auto receiver = events();
        return receiver && receiver->containerClosed().has_value();
    }
    /// Reports the container as lost, to be recreated; false when nothing is watching.
    bool lose() {
        const auto receiver = events();
        return receiver && receiver->containerLost().has_value();
    }
};

}  // namespace webfront::graphics::testing
