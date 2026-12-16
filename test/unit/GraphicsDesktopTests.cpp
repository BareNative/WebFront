// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The desktop path of ADR-031 on the test host: the view load plan, the container events and the adapter conformance fixture.
// Thread: worker-safe | Alloc: unrestricted
// LLM: no toolkit, no GPU; the driver below is the model of an adapter that the real ones (#930 and following) replace

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/components/graphics/Desktop.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;

namespace {

/// What a toolkit's window does, as the adapters will: it derives from DesktopContainer and reports its life.
class FakeWindow final : public DesktopContainer {
public:
    explicit FakeWindow(AdapterKind wanted, std::shared_ptr<AdapterResources> shared) : kind(wanted), counts(std::move(shared)) { }

    Offer offer() override {
        if (kind == AdapterKind::noGraphics)
            return Offer::none("this toolkit has no native presentation");
        return Offer::combining({Composition::adjacentViewport}, {Presentation::nativeTarget}, {InputRouting::toolkit});
    }
    std::unique_ptr<MountedView> mountView(const ViewRequest& request) override {
        if (request.url.empty())
            throw std::runtime_error("no URL");
        return std::make_unique<View>(counts);
    }

    NativeSurface makeSurface() {
        ++counts->surfaces;
        auto       done = std::make_shared<bool>(false);
        auto       held = counts;
        const auto at   = std::this_thread::get_id();
        auto       box  = std::make_shared<int>(0);
        return {
            .kind   = SurfaceKind::test,
            .handle = box.get(),
            .release =
                [held, done, at, box] {
                    if (std::exchange(*done, true)) {
                        ++held->releasedTwice;
                        return;
                    }
                    if (std::this_thread::get_id() != at)
                        ++held->releasedAbroad;
                    --held->surfaces;
                    ++held->released;
                                       },
            .ticket   = 0,
            .geometry = {.bounds    = {.x = 0, .y = 0, .width = 800, .height = 600},
                                       .scale     = 1,
                                       .rotation  = Rotation::none,
                                       .safeArea  = {},
                                       .visible   = true,
                                       .refreshHz = 60}
        };
    }

    std::optional<CreationTicket> pending;

private:
    class View final : public MountedView {
        std::shared_ptr<AdapterResources> counts;

    public:
        explicit View(std::shared_ptr<AdapterResources> value) : counts(std::move(value)) {
            ++counts->views;
        }
        ~View() override {
            --counts->views;
        }
    };
    AdapterKind                       kind;
    std::shared_ptr<AdapterResources> counts;
};

class FakeDriver final : public AdapterDriver {
public:
    explicit FakeDriver(AdapterKind kind) : window(std::make_shared<FakeWindow>(kind, counts)) { }

    std::shared_ptr<SurfaceContainer> container() override {
        return window;
    }
    webfront::frontend::UIExecutor loop() override {
        return testLoop.executor();
    }
    void pump() override {
        testLoop.runUntilIdle();
    }
    void deferSurface() override {
        window->pending = window->windowSurfaceRequested();
    }
    void completeSurface() override {
        if (window->pending)
            window->windowSurface(window->makeSurface(), std::exchange(window->pending, std::nullopt).value());
    }
    void refuseSurface(std::string why) override {
        if (window->pending)
            window->windowSurfaceFailed(std::move(why), std::exchange(window->pending, std::nullopt).value());
    }
    void loseTarget() override {
        window->windowSurfaceLost("the target was destroyed");
    }
    void resize(int width, int height) override {
        window->windowResized({
            .bounds    = {.x = 0, .y = 0, .width = static_cast<double>(width), .height = static_cast<double>(height)},
            .scale     = 1,
            .rotation  = Rotation::none,
            .safeArea  = {},
            .visible   = true,
            .refreshHz = 60
        });
    }
    void closeWindow() override {
        window->windowClosed();
    }
    void endLoop() override {
        testLoop.close();
    }
    AdapterResources resources() override {
        return *counts;
    }

private:
    TestLoop                          testLoop;
    std::shared_ptr<AdapterResources> counts = std::make_shared<AdapterResources>();
    std::shared_ptr<FakeWindow>       window;
};

webfront::detail::BoundContentPolicy policyFor(const std::string& origin = "http://127.0.0.1:9002/") {
    return webfront::detail::BoundContentPolicy(origin);
}
}  // namespace

const Scenario viewLoadPlan{"The view of a desktop window loads its URL with its proof", {"graphics"}, [] {
                                ViewRequest request;
                                request.view          = 7;
                                request.url           = "http://127.0.0.1:9002/scene.html";
                                request.launch.secret = std::string(64, 'a');
                                request.launch.origin = "http://127.0.0.1:9002";
                                given("a view request of the application's origin with a launch secret", [&] {
                                    then("the plan keeps the URL and has the script of the proof", [&] {
                                        const auto plan = planViewLoad(request, policyFor());
                                        require(plan.has_value());
                                        checkEqual(plan->url, request.url);
                                        check(plan->startScript.find(std::string(64, 'a')) != std::string::npos);
                                    });
                                    then("a request with no secret has no script", [&] {
                                        auto bare          = request;
                                        bare.launch.secret = "";
                                        const auto plan    = planViewLoad(bare, policyFor());
                                        require(plan.has_value());
                                        check(plan->startScript.empty());
                                    });
                                    then("a URL of another origin is refused with a reason", [&] {
                                        auto other      = request;
                                        other.url       = "http://example.org/";
                                        const auto plan = planViewLoad(other, policyFor());
                                        require(!plan.has_value());
                                        check(!plan.error().empty());
                                    });
                                    then("an empty URL is refused", [&] {
                                        auto empty = request;
                                        empty.url  = "";
                                        check(!planViewLoad(empty, policyFor()).has_value());
                                    });
                                });
                            }};

const Scenario desktopAdapterFixture{"The conformance fixture of the desktop adapters passes on the test host", {"graphics"}, [] {
                                         given("a window of the test host that derives from DesktopContainer", [] {
                                             then("the fixture finds nothing wrong", [] {
                                                 const auto  failures = adapterConformance([](AdapterKind kind) {
                                                     return std::make_unique<FakeDriver>(kind);
                                                 });
                                                 std::string joined;
                                                 for (const auto& failure : failures)
                                                     joined += failure + "\n";
                                                 checkEqual(joined, std::string{});
                                             });
                                         });
                                     }};

const Scenario desktopAttachWithoutLoop{"Attaching to a loop that does not run is refused without blocking", {"graphics"}, [] {
                                            given("a loop that ended", [] {
                                                auto testLoop = std::make_unique<TestLoop>();
                                                auto executor = testLoop->executor();
                                                testLoop->close();
                                                then("the future already holds noInterfaceLoop", [&] {
                                                    auto future = attachDesktop(
                                                        executor,
                                                        std::make_shared<FakeWindow>(AdapterKind::full, std::make_shared<AdapterResources>()),
                                                        {});
                                                    require(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
                                                    const auto outcome = future.get();
                                                    require(!outcome.has_value());
                                                    check(outcome.error().error == AttachError::noInterfaceLoop);
                                                });
                                            });
                                        }};

const Scenario desktopReportsWithoutSession{"A window reports its life to a session that is not there", {"graphics"}, [] {
                                                given("a window nobody watches", [] {
                                                    auto counts = std::make_shared<AdapterResources>();
                                                    auto window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                    then("a surface it announces is released at once and gets no generation", [&] {
                                                        const auto generation = window->windowSurface(window->makeSurface());
                                                        check(!generation.has_value());
                                                        checkEqual(counts->surfaces, std::size_t{0});
                                                        checkEqual(counts->released, std::size_t{1});
                                                    });
                                                    then("every other report is ignored", [&] {
                                                        window->windowResized({});
                                                        window->windowSurfaceLost("nothing");
                                                        window->windowClosed();
                                                        check(!window->windowSurfaceRequested().has_value());
                                                    });
                                                });
                                            }};

namespace {

AttachOptions windowOptions() {
    return {
        .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = "http://127.0.0.1:9002/",
        .proofs       = {},
        .listener     = {}
    };
}

Geometry sizeOf(double width, double height) {
    return {
        .bounds    = {.x = 0, .y = 0, .width = width, .height = height},
        .scale     = 1,
        .rotation  = Rotation::none,
        .safeArea  = {},
        .visible   = true,
        .refreshHz = 60
    };
}

}  // namespace

const Scenario desktopStaleTicket{"A creation that an earlier session asked for is not delivered to the session that replaced it", {"graphics"}, [] {
                                      given("a window whose first session asked for a surface and was replaced by another", [] {
                                          then("the old completion is released at once, and the new session's own creation completes", [] {
                                              auto     counts = std::make_shared<AdapterResources>();
                                              auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                              TestLoop loop;
                                              auto     first = attachDesktop(loop.executor(), window, windowOptions());
                                              loop.runUntilIdle();
                                              auto older = first.get();
                                              require(older.has_value());
                                              const auto ticket = window->windowSurfaceRequested();
                                              require(ticket.has_value());
                                              auto second = attachDesktop(loop.executor(), window, windowOptions());
                                              loop.runUntilIdle();
                                              auto newer = second.get();
                                              require(newer.has_value());
                                              // Both sessions number their tickets from 1: the new one asks too, and must not take the old answer.
                                              const auto current = window->windowSurfaceRequested();
                                              require(current.has_value());
                                              check(*current != *ticket);
                                              check(!window->windowSurface(window->makeSurface(), *ticket).has_value());
                                              checkEqual(counts->surfaces, std::size_t{0});
                                              checkEqual(counts->released, std::size_t{1});
                                              check(newer->surface().snapshot().state == SurfaceState::none);
                                              // A failure of that creation is ignored as well, and the creation of the new session is still open.
                                              window->windowSurfaceFailed("too late", *ticket);
                                              check(newer->surface().snapshot().diagnostic.find("too late") == std::string::npos);
                                              check(window->windowSurface(window->makeSurface(), *current).has_value());
                                              loop.close();
                                          });
                                      });
                                  }};

const Scenario desktopReentrantPublication{"The newest generation stays current when a release announces another surface", {"graphics"}, [] {
                                               given("a surface whose release, run when the next one replaces it, announces a third", [] {
                                                   then("a resize reaches the newest surface", [] {
                                                       auto     counts = std::make_shared<AdapterResources>();
                                                       auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                       TestLoop loop;
                                                       auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                       loop.runUntilIdle();
                                                       auto outcome = attached.get();
                                                       require(outcome.has_value());
                                                       auto& session = *outcome;
                                                       auto  first   = window->makeSurface();
                                                       bool  nested  = false;
                                                       first.release = [&nested, window, base = first.release] {
                                                           base();
                                                           if (!std::exchange(nested, true))
                                                               static_cast<void>(window->windowSurface(window->makeSurface()));
                                                       };
                                                       require(window->windowSurface(std::move(first)).has_value());
                                                       require(window->windowSurface(window->makeSurface()).has_value());
                                                       check(nested);
                                                       window->windowResized(sizeOf(640, 360));
                                                       const auto state = session.surface().snapshot();
                                                       require(state.geometry.has_value());
                                                       checkEqual(state.geometry->pixels().width, 640.0);
                                                       loop.close();
                                                   });
                                               });
                                           }};

namespace {
class CountingWindow final : public DesktopContainer {
public:
    Offer offer() override {
        return Offer::combining({Composition::adjacentViewport}, {Presentation::nativeTarget}, {InputRouting::toolkit});
    }
    std::unique_ptr<MountedView> mountView(const ViewRequest&) override {
        struct View final : MountedView { };
        return std::make_unique<View>();
    }
    void watchEnded() override {
        ++ended;
    }
    int ended{0};
};
}  // namespace

const Scenario desktopWatchEnds{"A window learns that its session let go", {"graphics"}, [] {
                                    given("a window with a session attached", [] {
                                        then("the session's departure is reported once, and a replaced session's is not", [] {
                                            auto     window = std::make_shared<CountingWindow>();
                                            TestLoop loop;
                                            auto     first = attachDesktop(loop.executor(), window, windowOptions());
                                            loop.runUntilIdle();
                                            auto olderOutcome = first.get();
                                            require(olderOutcome.has_value());
                                            auto older  = std::make_unique<Session>(std::move(*olderOutcome));
                                            auto second = attachDesktop(loop.executor(), window, windowOptions());
                                            loop.runUntilIdle();
                                            auto newerOutcome = second.get();
                                            require(newerOutcome.has_value());
                                            auto newer = std::make_unique<Session>(std::move(*newerOutcome));
                                            older.reset();  // the replaced session: the window no longer serves it
                                            checkEqual(window->ended, 0);
                                            newer.reset();
                                            checkEqual(window->ended, 1);
                                            loop.close();
                                        });
                                    });
                                }};

const Scenario desktopReentrantRefusal{"A refused nested announcement does not hide the surface that was accepted", {"graphics"}, [] {
                                           given("a release that announces an invalid surface while the next one replaces it", [] {
                                               then("a resize still reaches the surface that replaced it", [] {
                                                   auto     counts = std::make_shared<AdapterResources>();
                                                   auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                   TestLoop loop;
                                                   auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                   loop.runUntilIdle();
                                                   auto outcome = attached.get();
                                                   require(outcome.has_value());
                                                   auto& session = *outcome;
                                                   auto  first   = window->makeSurface();
                                                   bool  nested  = false;
                                                   first.release = [&nested, window, base = first.release] {
                                                       base();
                                                       if (!std::exchange(nested, true)) {
                                                           auto invalid   = window->makeSurface();
                                                           invalid.handle = nullptr;
                                                           check(!window->windowSurface(std::move(invalid)).has_value());
                                                       }
                                                   };
                                                   require(window->windowSurface(std::move(first)).has_value());
                                                   require(window->windowSurface(window->makeSurface()).has_value());
                                                   check(nested);
                                                   window->windowResized(sizeOf(700, 400));
                                                   const auto state = session.surface().snapshot();
                                                   require(state.geometry.has_value());
                                                   checkEqual(state.geometry->pixels().width, 700.0);
                                                   loop.close();
                                               });
                                           });
                                       }};

const Scenario desktopLossDuringReplacement{"A loss reported while the old surface is released describes the new one", {"graphics"}, [] {
                                                given("a release that reports the loss of the surface being published", [] {
                                                    then("the new generation is lost and is not lent", [] {
                                                        auto     counts = std::make_shared<AdapterResources>();
                                                        auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                        TestLoop loop;
                                                        auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                        loop.runUntilIdle();
                                                        auto outcome = attached.get();
                                                        require(outcome.has_value());
                                                        auto& session = *outcome;
                                                        auto  first   = window->makeSurface();
                                                        first.release = [window, base = first.release] {
                                                            base();
                                                            window->windowSurfaceLost("the compositor reset the target");
                                                        };
                                                        require(window->windowSurface(std::move(first)).has_value());
                                                        require(window->windowSurface(window->makeSurface()).has_value());
                                                        check(!session.surface().snapshot().presentable());
                                                        check(!session.surface().borrow().has_value());
                                                        checkEqual(window->windowGeneration(), Generation{0});
                                                        loop.close();
                                                    });
                                                });
                                            }};

const Scenario desktopEventsDuringReplacement{"A resize, a close or a newer surface reported while the old one is released land on the right generation",
                                              {"graphics"},
                                              [] {
                                                  given("a release that reports events of the window", [] {
                                                      then("a resize is delivered to the new generation", [] {
                                                          auto     counts = std::make_shared<AdapterResources>();
                                                          auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                          TestLoop loop;
                                                          auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                          loop.runUntilIdle();
                                                          auto outcome = attached.get();
                                                          require(outcome.has_value());
                                                          auto& session = *outcome;
                                                          auto  first   = window->makeSurface();
                                                          first.release = [window, base = first.release] {
                                                              base();
                                                              window->windowResized(sizeOf(700, 400));
                                                          };
                                                          require(window->windowSurface(std::move(first)).has_value());
                                                          require(window->windowSurface(window->makeSurface()).has_value());
                                                          const auto state = session.surface().snapshot();
                                                          require(state.geometry.has_value());
                                                          checkEqual(state.geometry->pixels().width, 700.0);
                                                          loop.close();
                                                      });
                                                      then("a loss of the replaced surface does not revoke a surface announced after it", [] {
                                                          auto     counts = std::make_shared<AdapterResources>();
                                                          auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                          TestLoop loop;
                                                          auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                          loop.runUntilIdle();
                                                          auto outcome = attached.get();
                                                          require(outcome.has_value());
                                                          auto& session = *outcome;
                                                          auto  first   = window->makeSurface();
                                                          bool  nested  = false;
                                                          first.release = [&nested, window, base = first.release] {
                                                              base();
                                                              window->windowSurfaceLost("the target was reset");
                                                              if (!std::exchange(nested, true))
                                                                  static_cast<void>(window->windowSurface(window->makeSurface()));
                                                          };
                                                          require(window->windowSurface(std::move(first)).has_value());
                                                          require(window->windowSurface(window->makeSurface()).has_value());
                                                          check(nested);
                                                          check(session.surface().borrow().has_value());
                                                          loop.close();
                                                      });
                                                      then("a window closed meanwhile keeps no generation", [] {
                                                          auto     counts = std::make_shared<AdapterResources>();
                                                          auto     window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                          TestLoop loop;
                                                          auto     attached = attachDesktop(loop.executor(), window, windowOptions());
                                                          loop.runUntilIdle();
                                                          auto outcome = attached.get();
                                                          require(outcome.has_value());
                                                          auto first    = window->makeSurface();
                                                          first.release = [window, base = first.release] {
                                                              base();
                                                              window->windowClosed();
                                                          };
                                                          require(window->windowSurface(std::move(first)).has_value());
                                                          static_cast<void>(window->windowSurface(window->makeSurface()));
                                                          checkEqual(window->windowGeneration(), Generation{0});
                                                          loop.close();
                                                      });
                                                  });
                                              }};
