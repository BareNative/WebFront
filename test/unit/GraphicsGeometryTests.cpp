// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: Geometry conversion, publication per generation, coalesced bursts and the engine's wait without an active loop.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 8; the engine is a test thread synchronized by semaphores

// Geometry, visibility and refresh rate of a surface (#909, ADR-031).

#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <limits>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {
struct Stage {
    TestLoop                       loop;
    std::shared_ptr<TestContainer> container = TestContainer::make();
    std::vector<SurfaceSnapshot>   seen;
    std::optional<Session>         session;

    Stage() {
        AttachOptions options{
            .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
            .url          = "app://scene",
            .listener     = [this](const SurfaceSnapshot& state) {
                seen.push_back(state);
                             }
        };
        auto attached = Session::attach(loop.executor(), container, std::move(options));
        require(attached.has_value());
        session.emplace(std::move(*attached));
    }
    /// Announces a surface with its initial geometry and lets the listener see it.
    Generation show(const Geometry& geometry) {
        auto surface        = container->makeSurface();
        surface.geometry    = geometry;
        const auto receiver = container->events();
        require(receiver != nullptr);
        const auto made = receiver->surfaceAvailable(std::move(surface));
        require(made.has_value());
        loop.runUntilIdle();
        return *made;
    }
    [[nodiscard]] Surface surface() const {
        return session->surface();
    }
};

Geometry at(double x, double width, double scale) {
    auto geometry   = TestContainer::makeGeometry();
    geometry.bounds = {.x = x, .y = 0, .width = width, .height = 100};
    geometry.scale  = scale;
    return geometry;
}
}  // namespace

const Scenario conversion{"Logical units become pixels by rounding each edge", {"graphics"}, [] {
                              given("adjacent rectangles at a fractional scale", [] {
                                  const auto left  = at(0, 33.3, 1.5).pixels();
                                  const auto right = at(33.3, 33.3, 1.5).pixels();
                                  then("they neither overlap nor leave a gap", [&] {
                                      require(left.x == 0);
                                      require(left.width == 50);
                                      require(right.x == left.x + left.width);
                                      require(right.x + right.width == 100);
                                  });
                              });
                              given("sizes that vanish once converted", [] {
                                  then("they are not presentable", [] {
                                      require(!at(0, 0, 2).presentable());
                                      require(!at(10, 0.2, 1).presentable());
                                      auto hidden    = at(0, 10, 1);
                                      hidden.visible = false;
                                      require(!hidden.presentable());
                                      require(at(0, 10, 1).presentable());
                                  });
                              });
                              given("values that make no sense", [] {
                                  then("they are invalid", [] {
                                      require(!at(0, -1, 1).valid());
                                      require(!at(0, 1, 0).valid());
                                      require(!at(std::numeric_limits<double>::quiet_NaN(), 1, 1).valid());
                                      require(!at(1e12, 1, 1).valid());
                                      require(at(0, 1, std::numeric_limits<double>::infinity()).pixels() == PixelRect{});
                                      require(!at(std::numeric_limits<double>::quiet_NaN(), 1, 1).presentable());
                                      auto rate      = at(0, 1, 1);
                                      rate.refreshHz = 0;
                                      require(!rate.valid());
                                      rate.refreshHz.reset();
                                      require(rate.valid());
                                  });
                              });
                          }};

const Scenario publication{"The state starts coherent and follows the display", {"graphics"}, [] {
                               Stage      stage;
                               const auto initial    = TestContainer::makeGeometry();
                               const auto generation = stage.show(initial);

                               given("a surface announced with its geometry", [&] {
                                   then("the first notification carries both", [&] {
                                       require(stage.seen.size() == 1);
                                       require(stage.seen.front().generation == generation);
                                       require(stage.seen.front().geometry == std::optional{initial});
                                       require(stage.seen.front().presentable());
                                   });
                                   then("a rotation to another screen is published with a later revision", [&] {
                                       auto turned      = initial;
                                       turned.bounds    = {.x = 0, .y = 0, .width = 1080, .height = 1920};
                                       turned.scale     = 2.625;
                                       turned.rotation  = Rotation::quarter;
                                       turned.safeArea  = {.top = 32, .left = 0, .bottom = 16, .right = 0};
                                       turned.refreshHz = 120;
                                       require(stage.container->reshape(generation, turned));
                                       stage.loop.runUntilIdle();
                                       require(stage.seen.back().geometry == std::optional{turned});
                                       require(stage.seen.back().revision > stage.seen.front().revision);
                                       require(stage.seen.back().geometry->pixels().width == 2835);
                                   });
                                   then("the same geometry again publishes nothing", [&] {
                                       require(stage.container->reshape(generation, initial));
                                       stage.loop.runUntilIdle();
                                       require(stage.seen.size() == 1);
                                   });
                                   then("a burst is delivered once, with the last valid geometry", [&] {
                                       for (int width = 100; width <= 500; width += 100)
                                           require(stage.container->reshape(generation, at(0, width, 1)));
                                       auto broken = at(0, -5, 1);
                                       require(!stage.container->reshape(generation, broken));
                                       stage.loop.runUntilIdle();
                                       require(stage.seen.size() == 2);
                                       require(stage.seen.back().geometry->bounds.width == 500);
                                   });
                               });
                               given("numbered changes delivered out of order", [&] {
                                   require(stage.container->reshape(generation, at(0, 200, 1), 2));
                                   require(stage.container->reshape(generation, at(0, 100, 1), 1));
                                   require(stage.container->reshape(generation, at(0, 100, 1), 2));
                                   then("the older ones are ignored", [&] {
                                       require(stage.surface().snapshot().geometry->bounds.width == 200);
                                       require(stage.container->reshape(generation, at(0, 300, 1), 3));
                                       require(stage.surface().snapshot().geometry->bounds.width == 300);
                                   });
                               });
                               given("a surface replaced", [&] {
                                   const auto second = stage.show(at(0, 640, 1));
                                   then("a late change of the old one cannot overwrite the new", [&] {
                                       require(stage.container->reshape(generation, at(0, 7, 1)));
                                       require(stage.surface().snapshot().generation == second);
                                       require(stage.surface().snapshot().geometry->bounds.width == 640);
                                   });
                               });
                           }};

const Scenario withoutGeometry{"A surface announced without geometry is not presentable until the host gives one", {"graphics"}, [] {
                                   Stage      stage;
                                   const auto generation = stage.show({});
                                   then("nothing is lent", [&] {
                                       require(stage.surface().borrow().error() == BorrowError::notPresentable);
                                       require(!stage.surface().snapshot().presentable());
                                       require(stage.container->reshape(generation, TestContainer::makeGeometry()));
                                       require(stage.surface().borrow().has_value());
                                   });
                               }};

const Scenario occlusion{"A surface that would not be seen is not lent and costs no active loop", {"graphics"}, [] {
                             Stage      stage;
                             const auto generation = stage.show(TestContainer::makeGeometry());
                             auto       hidden     = TestContainer::makeGeometry();
                             hidden.visible        = false;

                             given("an occluded window", [&] {
                                 auto lease = stage.surface().borrow();
                                 require(lease.has_value());
                                 require(stage.container->reshape(generation, hidden));
                                 then("new frames are refused and the running one is told to stop", [&] {
                                     require(stage.surface().borrow().error() == BorrowError::notPresentable);
                                     require(!lease->current());
                                     require(!stage.surface().snapshot().presentable());
                                 });
                                 then("the window shown again is borrowed again", [&] {
                                     require(stage.container->reshape(generation, TestContainer::makeGeometry()));
                                     require(lease->current());
                                     require(stage.surface().borrow().has_value());
                                 });
                             });
                             given("an engine waiting for the next state", [&] {
                                 require(stage.container->reshape(generation, hidden));
                                 const auto      seen = stage.surface().snapshot().revision;
                                 SurfaceSnapshot woken;
                                 std::thread     engine([&, surface = stage.surface()] {
                                     woken = surface.wait(seen, 30s);
                                 });
                                 require(stage.container->reshape(generation, TestContainer::makeGeometry()));
                                 engine.join();
                                 then("it wakes with the latest state, without asking the page", [&] {
                                     require(woken.revision > seen);
                                     require(woken.presentable());
                                 });
                             });
                             given("waits that nothing can end", [&] {
                                 const auto surface = stage.surface();
                                 const auto seen    = surface.snapshot().revision;
                                 then("the interface thread does not wait", [&] {
                                     require(surface.wait(seen, 30s).revision == seen);
                                 });
                                 then("a detached session returns at once", [&] {
                                     require(stage.session->detach().has_value());
                                     SurfaceState state{};
                                     std::thread([&] {
                                         state = surface.wait(std::numeric_limits<std::uint64_t>::max(), 30s).state;
                                     }).join();
                                     require(state == SurfaceState::detached);
                                 });
                             });
                         }};
