// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: The surface contract driven as an Android Activity and two UIKit scenes would drive it, without either system.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031; deterministic: the engine runs on another thread only when a step of the test asks it to

// The lifecycles of #911: what an adapter of a mobile host calls, in its order, and what the engine may then do.

#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {
void onEngineThread(const std::function<void()>& work) {
    std::thread(work).join();
}

/// A renderer that owns its thread: a frame is borrowed there, and presented or abandoned there when it ends.
struct Engine {
    Surface              surface;
    std::optional<Lease> frame;
    int                  presented{0};
    int                  abandoned{0};

    bool begin() {
        onEngineThread([this] {
            if (auto lease = surface.borrow())
                frame.emplace(std::move(*lease));
        });
        return frame.has_value();
    }
    void end() {
        onEngineThread([this] {
            if (!frame)
                return;
            ++(frame->current() ? presented : abandoned);
            frame.reset();
        });
    }
};

/// What a session published, one line per notification.
std::string describe(const SurfaceSnapshot& state) {
    switch (state.state) {
        case SurfaceState::none:
            return "none";
        case SurfaceState::detached:
            return "detached";
        case SurfaceState::suspended:
            return "suspended";
        case SurfaceState::available:
            break;
    }
    const auto area = state.geometry ? state.geometry->pixels() : PixelRect{};
    return "available " + std::to_string(area.width) + "x" + std::to_string(area.height);
}

Geometry screen(double width, double height, double scale, Insets safeArea = {}, Rotation rotation = Rotation::none) {
    return {
        .bounds    = {.x = 0, .y = 0, .width = width, .height = height},
        .scale     = scale,
        .rotation  = rotation,
        .safeArea  = safeArea,
        .visible   = true,
        .refreshHz = 60
    };
}

/// One container of a system (an Activity's or a scene's) and the adapter that reports it.
struct Host {
    std::shared_ptr<TestContainer>   container = TestContainer::make();
    std::shared_ptr<ContainerEvents> events;
    Generation                       generation{0};

    void listen() {
        events = container->events();
        require(events != nullptr);
    }
    /// The system created the drawing surface (`surfaceCreated`, a scene's Metal layer).
    void surfaceCreated(const Geometry& geometry) {
        auto surface     = container->makeSurface();
        surface.geometry = geometry;
        const auto made  = events->surfaceAvailable(std::move(surface));
        require(made.has_value());
        generation = *made;
    }
};

/// What a connection holds once the view of `host` presented its proof.
webfront::ViewGrant connectionOf(const webfront::ViewProofs& proofs, const Host& host) {
    const auto match = proofs.match(host.container->requests.back().launch.secret);
    return {match.view, match.proof, std::make_shared<std::atomic<bool>>(true)};
}

struct Application {
    TestLoop                 loop;
    std::vector<std::string> trace;

    Session attach(Host& host, std::shared_ptr<webfront::ViewProofs> proofs) {
        AttachOptions options{
            .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
            .url          = "app://scene",
            .proofs       = std::move(proofs),
            .listener     = [this](const SurfaceSnapshot& state) {
                trace.push_back(describe(state));
                             }
        };
        auto attached = Session::attach(loop.executor(), host.container, std::move(options));
        require(attached.has_value());
        host.listen();
        return std::move(*attached);
    }
    /// What the listener was told since the last call.
    std::vector<std::string> published() {
        loop.runUntilIdle();
        return std::exchange(trace, {});
    }
};

/// `surfaceDestroyed`: the surface must be unused when this returns, so the wait is repeated until it is. `meanwhile` is
/// the engine finishing its frame; returns how often the wait had to be repeated.
int surfaceDestroyed(Session& session, Host& host, const std::function<void()>& meanwhile) {
    require(host.events->surfaceLost(host.generation, "surfaceDestroyed").has_value());
    int repeated = 0;
    while (session.awaitIdle(1ms) != IdleStatus::idle) {
        require(++repeated < 5);
        meanwhile();
    }
    return repeated;
}

using Trace = std::vector<std::string>;
}  // namespace

const Scenario androidSameView{"An Activity loses its surface while rendering, rotates and resumes with the same view", {"graphics"}, [] {
                                   Application application;
                                   Host        activity;
                                   const auto  proofs  = std::make_shared<webfront::ViewProofs>();
                                   auto        session = application.attach(activity, proofs);
                                   Engine      engine{session.surface(), {}};
                                   const auto  view = session.view();
                                   const auto  page = connectionOf(*proofs, activity);

                                   activity.surfaceCreated(screen(360, 800, 3));
                                   require(application.published() == Trace{"available 1080x2400"});
                                   require(engine.begin());

                                   given("the surface destroyed during a frame", [&] {
                                       const int repeated = surfaceDestroyed(session, activity, [&] {
                                           engine.end();
                                       });
                                       then("the callback returns only once the frame ended, which presents nothing", [&] {
                                           require(repeated == 1);
                                           require(engine.presented == 0);
                                           require(engine.abandoned == 1);
                                           require(activity.container->resources().surfaces == 0);
                                           require(!engine.begin());
                                           require(application.published() == Trace{"none"});
                                       });
                                       then("a rotated surface is presented at once, with the view and its proof unchanged", [&] {
                                           activity.surfaceCreated(screen(800, 360, 3, {}, Rotation::quarter));
                                           require(application.published() == Trace{"available 2400x1080"});
                                           require(engine.begin());
                                           engine.end();
                                           require(engine.presented == 1);
                                           require(session.view() == view);
                                           require(session.access(page).has_value());
                                           require(activity.container->resources().watched == 1);
                                       });
                                   });
                                   given("the Activity paused and resumed around a destroyed surface", [&] {
                                       engine.end();
                                       require(activity.events->suspend().has_value());
                                       surfaceDestroyed(session, activity, [] { });
                                       require(!engine.begin());
                                       require(application.published() == Trace{"suspended"});
                                       then("a new surface waits for the resume, whichever comes first", [&] {
                                           activity.surfaceCreated(screen(360, 800, 3));
                                           require(!engine.begin());
                                           require(activity.events->resume().has_value());
                                           require(application.published() == Trace{"available 1080x2400"});
                                           require(engine.begin());
                                           engine.end();
                                       });
                                   });
                               }};

const Scenario androidRecreated{"An Activity recreated replaces the view and keeps the session", {"graphics"}, [] {
                                    Application application;
                                    Host        before;
                                    Host        after;
                                    const auto  proofs  = std::make_shared<webfront::ViewProofs>();
                                    auto        session = application.attach(before, proofs);
                                    Engine      engine{session.surface(), {}};
                                    const auto  oldView = session.view();
                                    const auto  oldPage = connectionOf(*proofs, before);
                                    before.surfaceCreated(screen(360, 800, 3));
                                    require(engine.begin());
                                    application.published();

                                    given("onPause, surfaceDestroyed, onDestroy, then onCreate and onResume", [&] {
                                        require(before.events->suspend().has_value());
                                        surfaceDestroyed(session, before, [&] {
                                            engine.end();
                                        });
                                        require(before.events->containerLost().has_value());
                                        require(session.remount(after.container).has_value());
                                        after.listen();
                                        after.surfaceCreated(screen(400, 900, 2.625));
                                        then("the new view follows a rotation, and the old container's geometry is ignored", [&] {
                                            application.published();
                                            require(
                                                after.events->geometryChanged(after.generation, screen(900, 400, 2.625, {}, Rotation::quarter), 0).has_value());
                                            require(application.published() == Trace{"available 2363x1050"});
                                            require(before.events->geometryChanged(before.generation, screen(10, 10, 1), 0).has_value());
                                            require(application.published().empty());
                                            const auto state = session.surface().snapshot();
                                            require(state.geometry->rotation == Rotation::quarter);
                                            require(engine.begin());
                                            engine.end();
                                            require(engine.presented == 1);
                                        });
                                        then("the new container starts active, and only the new view is served", [&] {
                                            require(application.published() == Trace{"available 1050x2363"});
                                            require(engine.begin());
                                            engine.end();
                                            require(engine.presented == 1);
                                            require(session.view() != oldView);
                                            require(session.access(oldPage).error() == ViewAccessError::replacedView);
                                            require(!proofs->active(oldView));
                                            require(proofs->active(session.view()));
                                            require(before.container->resources().views == 0);
                                            require(before.container->resources().subscriptions == 0);
                                            require(before.container->resources().surfaces == 0);
                                            require(after.container->resources().watched == 1);
                                        });
                                        then("late notifications of the old Activity change nothing", [&] {
                                            application.published();
                                            require(before.events->suspend().has_value());
                                            require(before.events->containerClosed().has_value());
                                            require(before.events->surfaceLost(before.generation, "late").has_value());
                                            require(!before.events->surfaceAvailable(before.container->makeSurface()).has_value());
                                            require(before.container->resources().surfaces == 0);
                                            require(application.published().empty());
                                            require(engine.begin());
                                            engine.end();
                                        });
                                    });
                                }};

const Scenario androidRecreatedKeepingView{"An Activity recreated around a view its adapter keeps changes only the surface", {"graphics"}, [] {
                                               Application application;
                                               Host        holder;  // the adapter's container, held by the application: it outlives the Activities
                                               const auto  proofs  = std::make_shared<webfront::ViewProofs>();
                                               auto        session = application.attach(holder, proofs);
                                               Engine      engine{session.surface(), {}};
                                               const auto  view = session.view();
                                               const auto  page = connectionOf(*proofs, holder);
                                               holder.surfaceCreated(screen(360, 800, 3));
                                               require(engine.begin());
                                               application.published();

                                               given("onPause, surfaceDestroyed and onDestroy, without losing the container", [&] {
                                                   require(holder.events->suspend().has_value());
                                                   surfaceDestroyed(session, holder, [&] {
                                                       engine.end();
                                                   });
                                                   then("the next Activity receives the same view, and only a new surface", [&] {
                                                       holder.surfaceCreated(screen(400, 900, 2.625));
                                                       require(holder.events->resume().has_value());
                                                       require(application.published().back() == "available 1050x2363");
                                                       require(engine.begin());
                                                       engine.end();
                                                       require(engine.presented == 1);
                                                       require(session.view() == view);
                                                       require(session.access(page).has_value());
                                                       require(holder.container->resources().mounted == 1);
                                                       require(holder.container->resources().watched == 1);
                                                       require(holder.container->resources().surfaces == 1);
                                                   });
                                                   then("the next Activity may be rotated: the same view follows the new surface's geometry", [&] {
                                                       holder.surfaceCreated(screen(900, 400, 2.625, {}, Rotation::quarter));
                                                       require(holder.events->resume().has_value());
                                                       require(application.published().back() == "available 2363x1050");
                                                       require(session.surface().snapshot().geometry->rotation == Rotation::quarter);
                                                       require(engine.begin());
                                                       engine.end();
                                                       require(engine.presented == 1);
                                                       require(session.view() == view);
                                                       require(session.access(page).has_value());
                                                       require(holder.container->resources().surfaces == 1);
                                                   });
                                               });
                                           }};

const Scenario twoScenes{
    "Two UIKit scenes are two sessions: one is suspended then removed without touching the other",
    {"graphics"},
    [] {
        for (const bool replaceView : {false, true}) {
            Application application;
            Host        left;
            Host        right;
            const auto  proofs = std::make_shared<webfront::ViewProofs>();
            auto        one    = application.attach(left, proofs);
            auto        two    = application.attach(right, proofs);
            Engine      first{one.surface(), {}};
            Engine      second{two.surface(), {}};
            left.surfaceCreated(screen(390, 844, 3, {.top = 47, .left = 0, .bottom = 34, .right = 0}));
            right.surfaceCreated(screen(1024, 768, 2));
            require(application.published() == Trace{"available 1170x2532", "available 2048x1536"});

            Host  reconnected;
            Host* scene = &left;
            if (replaceView) {
                require(left.events->containerLost().has_value());
                require(one.remount(reconnected.container).has_value());
                reconnected.listen();
                reconnected.surfaceCreated(screen(390, 844, 3));
                scene = &reconnected;
                application.published();
            }

            require(scene->events->geometryChanged(scene->generation, screen(390, 844, 3, {.top = 0, .left = 47, .bottom = 21, .right = 47}), 0).has_value());
            require(one.surface().snapshot().geometry->safeArea.left == 47);
            require(two.surface().snapshot().geometry->safeArea.left == 0);

            // sceneDidEnterBackground: suspend, then the engine finishes, then the wait succeeds.
            require(first.begin());
            require(scene->events->suspend().has_value());
            require(one.awaitIdle(1ms) == IdleStatus::timedOut);
            first.end();
            require(one.awaitIdle(1s) == IdleStatus::idle);
            require(first.presented == 0 && first.abandoned == 1);
            require(!first.begin());
            require(second.begin());
            second.end();
            require(second.presented == 1);

            // sceneDidDisconnect, then what was still on its way from that scene.
            const auto survivor = two.surface().snapshot();
            const auto view     = connectionOf(*proofs, *scene);
            require(scene->events->containerClosed().has_value());
            require(!one.attached());
            require(scene->events->resume().has_value());
            require(scene->events->geometryChanged(scene->generation, screen(10, 10, 1), 0).has_value());
            require(!scene->events->surfaceAvailable(scene->container->makeSurface()).has_value());
            const auto after = two.surface().snapshot();
            require(after.generation == survivor.generation && after.revision == survivor.revision);
            require(after.state == SurfaceState::available);
            require(after.geometry->pixels().width == 2048 && after.geometry->pixels().height == 1536);
            require(after.geometry->safeArea.left == 0);
            require(one.access(view).error() == ViewAccessError::detached);
            require(two.access(view).error() == ViewAccessError::foreignView);
            require(!first.begin());
            require(second.begin());
            second.end();
            require(second.presented == 2);
            require(left.container->resources().views == 0 && left.container->resources().surfaces == 0);
            require(reconnected.container->resources().views == 0 && reconnected.container->resources().surfaces == 0);
            require(reconnected.container->resources().subscriptions == 0);
            require(right.container->resources().views == 1 && right.container->resources().subscriptions == 1);
            require(two.detach().has_value());
            require(right.container->resources().surfaces == 0);
        }
    }};

const Scenario waitsForItsOwnSurface{"The wait of a host is for the surface it lent, wherever the session is by then", {"graphics"}, [] {
                                         Application application;
                                         Host        first;
                                         auto        session = application.attach(first, nullptr);
                                         first.surfaceCreated(screen(400, 800, 2));
                                         Engine engine{.surface = session.surface(), .frame = {}};
                                         require(engine.begin());

                                         given("a surface still lent out", [&] {
                                             require(first.events->awaitRelease(first.generation, 1s) == IdleStatus::presenting);
                                             std::optional<std::expected<IdleStatus, SessionError>> abroad;
                                             onEngineThread([&] {
                                                 abroad = first.events->awaitRelease(first.generation, 1s);
                                             });
                                             require(abroad.has_value() && !abroad->has_value());
                                             require(abroad->error() == SessionError::wrongThread);
                                         });
                                         when("the session leaves for a container whose surface the engine may borrow", [&] {
                                             Host second;
                                             require(session.remount(second.container).has_value());
                                             second.listen();
                                             second.surfaceCreated(screen(800, 400, 2));
                                             require(session.surface().snapshot().presentable());

                                             then("the first host waits for its own only, which is released on the interface thread", [&] {
                                                 require(session.awaitIdle(1ms) == IdleStatus::presenting);
                                                 require(first.events->awaitRelease(first.generation, 1ms) == IdleStatus::timedOut);
                                                 requireEqual(first.container->resources().surfaces, 1U);
                                                 engine.end();
                                                 require(first.events->awaitRelease(first.generation, 1s) == IdleStatus::idle);
                                                 requireEqual(first.container->resources().surfaces, 0U);
                                                 requireEqual(engine.abandoned, 1);
                                                 require(session.surface().snapshot().presentable());
                                             });
                                         });
                                         when("the host only suspends it, as a scene that goes to the background", [&] {
                                             require(first.events->suspend().has_value());
                                             require(first.events->awaitRelease(first.generation, 1ms) == IdleStatus::timedOut);
                                             engine.end();
                                             then("it is idle once nobody borrows it, and is lent again after the resumption", [&] {
                                                 require(first.events->awaitRelease(first.generation, 10s) == IdleStatus::idle);
                                                 requireEqual(first.container->resources().surfaces, 1U);
                                                 require(first.events->resume().has_value());
                                                 require(session.surface().snapshot().presentable());
                                                 requireEqual(session.surface().snapshot().generation, first.generation);
                                             });
                                         });
                                         then("a generation that is not lent any more is not waited for", [&] {
                                             require(first.events->surfaceLost(first.generation, "surfaceDestroyed").has_value());
                                             engine.end();
                                             require(first.events->awaitRelease(first.generation, 10s) == IdleStatus::idle);
                                         });
                                     }};
