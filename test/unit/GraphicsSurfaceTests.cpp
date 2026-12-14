// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: Surface generations, borrows and asynchronous revocation, with a simulated engine and deterministic barriers.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 sections 6 and 7; every surface is released once, on the interface thread, after its last borrow

// Revoking and recreating a surface without blocking the interface thread (#908, ADR-031). The engine is the test's own
// threads; each interleaving is forced by semaphores, never by a delay.

#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {
AttachOptions surfaceOptions(std::vector<SurfaceSnapshot>* seen = nullptr) {
    AttachOptions options{
        .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = "app://scene",
        .listener     = {}
    };
    if (seen)
        options.listener = [seen](const SurfaceSnapshot& state) {
            seen->push_back(state);
        };
    return options;
}

/// An engine thread that borrows the surface, waits for the test, then returns the borrow.
class Submission {
    std::binary_semaphore borrowed{0};
    std::binary_semaphore finish{0};
    std::thread           thread;

public:
    std::atomic<bool> started{false};
    std::atomic<bool> currentAfterSignal{true};
    std::atomic<bool> nativeAfterSignal{false};

    explicit Submission(Surface surface) {
        thread = std::thread([this, surface] {
            auto lease = surface.borrow();
            started    = lease.has_value();
            borrowed.release();
            finish.acquire();
            if (lease) {
                currentAfterSignal = lease->current();
                nativeAfterSignal  = lease->native() != nullptr;
                lease->release();
                lease->release();  // without effect
            }
        });
        borrowed.acquire();
    }
    Submission(const Submission&)            = delete;
    Submission& operator=(const Submission&) = delete;
    Submission(Submission&&)                 = delete;
    Submission& operator=(Submission&&)      = delete;
    /// Lets the GPU work end: the borrow is returned on the engine thread.
    void complete() {
        finish.release();
        thread.join();
    }
    ~Submission() {
        if (thread.joinable())
            complete();
    }
};

struct Scene {
    TestLoop                       loop;
    std::shared_ptr<TestContainer> container = TestContainer::make();
    std::vector<SurfaceSnapshot>   seen;
    std::optional<Session>         session;

    Scene() {
        auto attached = Session::attach(loop.executor(), container, surfaceOptions(&seen));
        require(attached.has_value());
        session.emplace(std::move(*attached));
    }
    [[nodiscard]] Surface surface() const {
        return session->surface();
    }
};
}  // namespace

const Scenario surfaceAppears{"A surface is borrowed once it is announced", {"graphics"}, [] {
                                  Scene scene;
                                  given("a session without a surface", [&] {
                                      require(scene.surface().borrow().error() == BorrowError::noSurface);
                                      require(scene.surface().snapshot().state == SurfaceState::none);
                                      when("the host announces one", [&] {
                                          const auto generation = scene.container->present();
                                          require(generation.has_value());
                                          then("it can be borrowed at once, without waiting for any page or connection", [&] {
                                              auto lease = scene.surface().borrow();
                                              require(lease.has_value());
                                              require(lease->generation() == *generation);
                                              require(lease->native() != nullptr);
                                              require(lease->current());
                                              require(scene.surface().snapshot().state == SurfaceState::available);
                                          });
                                          then("the application is notified on the next turn, with the latest state", [&] {
                                              require(scene.seen.empty());
                                              scene.loop.runUntilIdle();
                                              require(scene.seen.size() == 1);
                                              require(scene.seen.back().state == SurfaceState::available);
                                              require(scene.seen.back().generation == *generation);
                                          });
                                          then("a suspended session refuses new borrows and a resumed one accepts them", [&] {
                                              auto lease = scene.surface().borrow();
                                              require(scene.container->suspend());
                                              require(scene.surface().borrow().error() == BorrowError::suspended);
                                              require(!lease->current());
                                              require(lease->native() != nullptr);  // a borrow in use stays valid
                                              require(scene.container->resume());
                                              require(lease->current());
                                              require(scene.surface().borrow().has_value());
                                          });
                                      });
                                  });
                              }};

const Scenario lossDuringSubmission{"A surface lost during a submission is released once, after the submission", {"graphics"}, [] {
                                        Scene      scene;
                                        const auto first = scene.container->present();
                                        require(first.has_value());
                                        Submission work{scene.surface()};
                                        require(work.started.load());

                                        given("a submission in flight", [&] {
                                            require(scene.container->loseSurface(*first, "the device was removed"));
                                            then("new borrows are refused at once and nothing is released yet", [&] {
                                                require(scene.surface().borrow().error() == BorrowError::noSurface);
                                                require(scene.surface().snapshot().diagnostic == "the device was removed");
                                                require(scene.container->resources().released == 0);
                                                scene.loop.runUntilIdle();
                                                require(scene.container->resources().released == 0);
                                                work.complete();
                                                require(!work.currentAfterSignal.load());
                                                require(work.nativeAfterSignal.load());
                                                then("the release runs on the interface thread, once", [&] {
                                                    require(scene.container->resources().released == 0);  // posted by the engine thread
                                                    scene.loop.runUntilIdle();
                                                    require(scene.container->resources().released == 1);
                                                    require(scene.container->resources().releasedTwice == 0);
                                                    require(scene.container->resources().releasedAbroad == 0);
                                                    require(scene.container->resources().surfaces == 0);
                                                });
                                            });
                                        });
                                        given("a new surface before the old submission ends", [&] {
                                            require(scene.container->loseSurface(*first));
                                            const auto second = scene.container->present();
                                            require(second.has_value());
                                            then("the new generation is borrowed while the old one drains, and each is released once", [&] {
                                                require(*second > *first);
                                                auto lease = scene.surface().borrow();
                                                require(lease.has_value());
                                                require(lease->generation() == *second);
                                                work.complete();
                                                scene.loop.runUntilIdle();
                                                require(scene.container->resources().released == 1);
                                                require(scene.container->resources().surfaces == 1);
                                                lease->release();
                                                require(scene.container->loseSurface(*second));
                                                require(scene.container->resources().released == 2);
                                                require(scene.container->resources().releasedTwice == 0);
                                            });
                                        });
                                        given("a notification about the earlier generation", [&] {
                                            require(scene.container->loseSurface(*first));
                                            const auto second = scene.container->present();
                                            require(second.has_value());
                                            work.complete();
                                            scene.loop.runUntilIdle();
                                            then("it is ignored", [&] {
                                                require(scene.container->loseSurface(*first));
                                                require(scene.surface().snapshot().generation == *second);
                                                require(scene.surface().borrow().has_value());
                                            });
                                        });
                                    }};

const Scenario closingDuringSubmission{"A close racing a submission releases everything without a circular wait", {"graphics"}, [] {
                                           Scene      scene;
                                           const auto generation = scene.container->present();
                                           require(generation.has_value());
                                           Submission work{scene.surface()};
                                           require(work.started.load());

                                           given("a container closed while the engine submits", [&] {
                                               require(scene.container->close());
                                               then("the session is detached and the interface thread was not blocked", [&] {
                                                   require(!scene.session->attached());
                                                   require(scene.surface().borrow().error() == BorrowError::detached);
                                                   require(scene.container->resources().views == 0);
                                                   require(scene.container->resources().released == 0);
                                                   require(scene.session->detach().has_value());
                                                   require(scene.session->detach().has_value());
                                                   work.complete();
                                                   scene.loop.runUntilIdle();
                                                   require(scene.container->resources().released == 1);
                                                   require(scene.container->resources().releasedTwice == 0);
                                               });
                                           });
                                           given("a session dropped while the engine still holds the surface", [&] {
                                               const Surface surface = scene.surface();
                                               scene.session.reset();
                                               then("the late end of the work releases the surface on the interface thread", [&] {
                                                   require(surface.borrow().error() == BorrowError::detached);
                                                   work.complete();
                                                   scene.loop.runUntilIdle();
                                                   require(scene.container->resources().released == 1);
                                                   require(scene.container->resources().releasedAbroad == 0);
                                               });
                                           });
                                       }};

const Scenario hostDeadline{"A host that must release synchronously waits a bounded time", {"graphics"}, [] {
                                Scene      scene;
                                const auto generation = scene.container->present();
                                require(generation.has_value());

                                given("an available surface", [&] {
                                    then("waiting is refused: it must be suspended or lost first", [&] {
                                        const auto status = scene.session->awaitIdle(1ms);
                                        require(status.has_value());
                                        require(*status == IdleStatus::presenting);
                                    });
                                });
                                given("a submission that ends after the surface is lost", [&] {
                                    Submission work{scene.surface()};
                                    require(scene.container->loseSurface(*generation));
                                    then("a short wait times out and releases nothing", [&] {
                                        const auto status = scene.session->awaitIdle(1ms);
                                        require(*status == IdleStatus::timedOut);
                                        require(scene.container->resources().released == 0);
                                        work.complete();
                                        require(*scene.session->awaitIdle(1s) == IdleStatus::idle);
                                        require(scene.container->resources().released == 1);  // released before the callback returns
                                    });
                                    then("a wait that the submission ends releases before returning", [&] {
                                        std::thread finisher([&] {
                                            work.complete();
                                        });
                                        const auto  status = scene.session->awaitIdle(10s);
                                        finisher.join();
                                        require(*status == IdleStatus::idle);
                                        require(scene.container->resources().released == 1);
                                    });
                                });
                                given("a surface borrowed by the interface thread itself", [&] {
                                    auto lease = scene.surface().borrow();
                                    require(lease.has_value());
                                    require(scene.container->suspend());
                                    then("the wait is bounded and releases nothing under the borrow", [&] {
                                        require(*scene.session->awaitIdle(1ms) == IdleStatus::timedOut);
                                        lease->release();
                                        require(*scene.session->awaitIdle(1ms) == IdleStatus::idle);
                                    });
                                });
                                given("a suspended surface still borrowed by the engine", [&] {
                                    Submission work{scene.surface()};
                                    require(scene.container->suspend());
                                    then("waiting returns once the borrow is returned, without releasing the surface", [&] {
                                        require(*scene.session->awaitIdle(1ms) == IdleStatus::timedOut);
                                        work.complete();
                                        require(*scene.session->awaitIdle(1s) == IdleStatus::idle);
                                        require(scene.container->resources().released == 0);
                                    });
                                });
                                given("a caller off the interface thread", [&] {
                                    then("it is refused", [&] {
                                        std::optional<SessionError> error;
                                        std::thread([&] {
                                            if (auto status = scene.session->awaitIdle(1ms); !status)
                                                error = status.error();
                                        }).join();
                                        require(error == SessionError::wrongThread);
                                    });
                                });
                            }};

const Scenario recreationRevalidates{"A recreated surface is accepted only if the configuration is still offered", {"graphics"}, [] {
                                         Scene      scene;
                                         const auto first = scene.container->present();
                                         require(first.has_value());

                                         given("a container that no longer offers the configuration", [&] {
                                             scene.container->offered = Offer::combining({Composition::overlay},
                                                                                         {Presentation::nativeTarget},
                                                                                         {InputRouting::page});
                                             const auto again         = scene.container->present();
                                             then("the new surface is refused and released, the old one is revoked and the reason is published", [&] {
                                                 require(!again.has_value());
                                                 require(again.error() == SessionError::capabilitiesChanged);
                                                 require(scene.surface().borrow().error() == BorrowError::noSurface);
                                                 require(!scene.surface().snapshot().diagnostic.empty());
                                                 require(scene.container->resources().released == 2);
                                                 require(scene.session->attached());
                                                 scene.container->offered = TestContainer().offered;
                                                 require(scene.container->present().has_value());
                                                 require(scene.surface().borrow().has_value());
                                             });
                                         });
                                         given("a surface without a handle", [&] {
                                             const auto receiver = scene.container->events();
                                             require(receiver != nullptr);
                                             const auto refused = receiver->surfaceAvailable({});
                                             then("it is refused", [&] {
                                                 require(refused.error() == SessionError::invalidSurface);
                                                 require(scene.surface().snapshot().generation == *first);
                                             });
                                         });
                                         given("a surface announced after the session was detached", [&] {
                                             const auto receiver = scene.container->events();
                                             require(scene.session->detach().has_value());
                                             const auto late = receiver->surfaceAvailable(scene.container->makeSurface());
                                             then("it is released at once", [&] {
                                                 require(!late.has_value());
                                                 require(scene.container->resources().surfaces == 0);
                                             });
                                         });
                                         given("a surface creation that failed", [&] {
                                             const auto receiver = scene.container->events();
                                             require(receiver != nullptr);
                                             const auto ticket = receiver->surfaceRequested();
                                             require(ticket.has_value());
                                             require(receiver->surfaceFailed("no memory for the swapchain", *ticket).has_value());
                                             then("the reason is published", [&] {
                                                 require(scene.surface().snapshot().diagnostic == "no memory for the swapchain");
                                             });
                                         });
                                     }};

const Scenario announcedWhileWatched{"A container may announce its existing surface as soon as it is watched", {"graphics"}, [] {
                                         Scene      scene;
                                         const auto container   = TestContainer::make();
                                         container->duringWatch = [&container] {
                                             require(container->present().has_value());
                                         };
                                         then("the first attachment lends it", [&] {
                                             auto attached = Session::attach(scene.loop.executor(), container, surfaceOptions());
                                             require(attached.has_value());
                                             require(attached->surface().borrow().has_value());
                                             require(container->resources().released == 0);
                                         });
                                     }};

const Scenario overlappingCreations{"A creation that completes after a later one is discarded", {"graphics"}, [] {
                                        Scene      scene;
                                        const auto receiver = scene.container->events();
                                        require(receiver != nullptr);
                                        const auto first  = receiver->surfaceRequested();
                                        const auto second = receiver->surfaceRequested();
                                        require(first.has_value() && second.has_value());

                                        given("the later creation completing first", [&] {
                                            auto surface       = scene.container->makeSurface();
                                            surface.ticket     = *second;
                                            const auto current = receiver->surfaceAvailable(std::move(surface));
                                            require(current.has_value());
                                            when("the earlier one completes", [&] {
                                                auto late   = scene.container->makeSurface();
                                                late.ticket = *first;
                                                then("its surface is released and the newer one stays", [&] {
                                                    require(receiver->surfaceAvailable(std::move(late)).error() == SessionError::superseded);
                                                    require(scene.container->resources().released == 1);
                                                    require(scene.surface().snapshot().generation == *current);
                                                });
                                                then("its failure says nothing", [&] {
                                                    require(receiver->surfaceFailed("too late", *first).error() == SessionError::superseded);
                                                    require(scene.surface().snapshot().diagnostic.empty());
                                                });
                                            });
                                        });
                                    }};

const Scenario refusedFromAnotherThread{"A surface announced from the wrong thread is still released, on the interface thread", {"graphics"}, [] {
                                            Scene      scene;
                                            const auto receiver = scene.container->events();
                                            require(receiver != nullptr);
                                            std::optional<SessionError> error;
                                            std::thread([&, surface = scene.container->makeSurface()]() mutable {
                                                if (auto result = receiver->surfaceAvailable(std::move(surface)); !result)
                                                    error = result.error();
                                            }).join();
                                            then("it is refused, then released once by the loop", [&] {
                                                require(error == SessionError::wrongThread);
                                                require(scene.container->resources().released == 0);
                                                scene.loop.runUntilIdle();
                                                require(scene.container->resources().released == 1);
                                                require(scene.container->resources().releasedAbroad == 0);
                                            });
                                        }};

const Scenario reentrantRelease{"A surface release that calls back cannot damage the session", {"graphics"}, [] {
                                    Scene      scene;
                                    const auto receiver = scene.container->events();
                                    require(receiver != nullptr);
                                    std::optional<AttachError> nested;
                                    auto                       surface = scene.container->makeSurface();
                                    surface.release                    = [&, release = std::move(surface.release)] {
                                        release();
                                        if (const auto again = scene.session->remount(scene.container); !again)
                                            nested = again.error().error;
                                    };
                                    require(receiver->surfaceAvailable(std::move(surface)).has_value());

                                    given("a lost container whose release asks for a remount", [&] {
                                        require(receiver->containerLost().has_value());
                                        then("the remount is refused and can be asked afterwards", [&] {
                                            require(nested == AttachError::reentrant);
                                            require(scene.container->resources().views == 0);
                                            require(scene.session->remount(scene.container).has_value());
                                            require(scene.container->resources().views == 1);
                                        });
                                    });
                                }};

const Scenario offerChangesTheSession{"A surface is discarded when asking the offer changed the session", {"graphics"}, [] {
                                          Scene      scene;
                                          const auto receiver = scene.container->events();
                                          require(receiver != nullptr);

                                          given("a container closed while asked its offer", [&] {
                                              scene.container->duringOffer = [&] {
                                                  require(scene.container->close());
                                              };
                                              const auto result = receiver->surfaceAvailable(scene.container->makeSurface());
                                              then("the surface is released and nothing is lent", [&] {
                                                  require(result.error() == SessionError::detached);
                                                  require(scene.container->resources().surfaces == 0);
                                                  require(scene.surface().borrow().error() == BorrowError::detached);
                                              });
                                          });
                                          given("a later surface announced while asked its offer", [&] {
                                              Generation later             = 0;
                                              scene.container->duringOffer = [&] {
                                                  const auto announced = scene.container->present();
                                                  require(announced.has_value());
                                                  later = *announced;
                                              };
                                              const auto result = receiver->surfaceAvailable(scene.container->makeSurface());
                                              then("the later one stays", [&] {
                                                  require(result.error() == SessionError::superseded);
                                                  require(scene.surface().snapshot().generation == later);
                                                  require(scene.container->resources().surfaces == 1);
                                              });
                                          });
                                      }};

const Scenario releaseDuringFailure{"A surface announced by the release of a refused one keeps its place", {"graphics"}, [] {
                                        Scene      scene;
                                        const auto receiver = scene.container->events();
                                        require(receiver != nullptr);
                                        const Offer usual = scene.container->offered;
                                        Generation  later = 0;
                                        auto        old   = scene.container->makeSurface();
                                        old.release       = [&, release = std::move(old.release)] {
                                            release();
                                            scene.container->offered = usual;
                                            if (const auto announced = scene.container->present())
                                                later = *announced;
                                        };
                                        require(receiver->surfaceAvailable(std::move(old)).has_value());

                                        given("a recreation the container can no longer serve", [&] {
                                            scene.container->offered = Offer::combining({Composition::overlay},
                                                                                        {Presentation::nativeTarget},
                                                                                        {InputRouting::page});
                                            require(!scene.container->present().has_value());
                                            then("the obsolete failure does not replace the newer state", [&] {
                                                require(later != 0);
                                                require(scene.surface().snapshot().generation == later);
                                                require(scene.surface().snapshot().diagnostic.empty());
                                            });
                                        });
                                    }};

const Scenario releaseDuringWait{"A wait is not idle when a release made a surface available again", {"graphics"}, [] {
                                     Scene      scene;
                                     const auto receiver = scene.container->events();
                                     require(receiver != nullptr);
                                     auto surface    = scene.container->makeSurface();
                                     surface.release = [&, release = std::move(surface.release)] {
                                         release();
                                         require(scene.container->present().has_value());
                                     };
                                     const auto generation = receiver->surfaceAvailable(std::move(surface));
                                     require(generation.has_value());
                                     Submission work{scene.surface()};
                                     require(scene.container->loseSurface(*generation));
                                     work.complete();  // the release is now posted; the wait runs it

                                     given("a wait that runs that release", [&] {
                                         then("it says the session presents again", [&] {
                                             require(*scene.session->awaitIdle(1s) == IdleStatus::presenting);
                                         });
                                     });
                                 }};

const Scenario notificationAfterFailedWake{"A failed wake does not silence the listener", {"graphics"}, [] {
                                               Scene scene;
                                               scene.loop.failWakes(3);
                                               std::thread([&] {
                                                   static_cast<void>(scene.session->surface().borrow());
                                               }).join();
                                               require(scene.container->present().has_value());

                                               given("a notification whose every posting failed", [&] {
                                                   scene.loop.runUntilIdle();
                                                   require(scene.seen.empty());
                                                   then("the next change is delivered", [&] {
                                                       require(scene.container->suspend());
                                                       scene.loop.runUntilIdle();
                                                       require(scene.seen.size() == 1);
                                                       require(scene.seen.back().state == SurfaceState::suspended);
                                                   });
                                               });
                                           }};

const Scenario destroyedByReleaseWhileWaiting{"A release run by a wait may destroy the session", {"graphics"}, [] {
                                                  Scene      scene;
                                                  const auto receiver = scene.container->events();
                                                  require(receiver != nullptr);
                                                  auto surface    = scene.container->makeSurface();
                                                  surface.release = [&, release = std::move(surface.release)] {
                                                      release();
                                                      scene.session.reset();
                                                  };
                                                  const auto generation = receiver->surfaceAvailable(std::move(surface));
                                                  require(generation.has_value());
                                                  Submission work{scene.surface()};
                                                  require(scene.container->loseSurface(*generation));
                                                  work.complete();

                                                  given("a wait that runs that release", [&] {
                                                      then("it returns without touching the destroyed handle", [&] {
                                                          require(scene.session->awaitIdle(1s).has_value());
                                                          require(!scene.session.has_value());
                                                      });
                                                  });
                                              }};

const Scenario releaseAfterFailedWake{"A release whose posting failed is tried again, then run by the next event of the host", {"graphics"}, [] {
                                          Scene      scene;
                                          const auto generation = scene.container->present();
                                          require(generation.has_value());
                                          Submission work{scene.surface()};
                                          require(scene.container->loseSurface(*generation));
                                          scene.loop.runUntilIdle();  // the loss notification: the release then needs a wake of its own

                                          given("one failed wake", [&] {
                                              scene.loop.failWakes(1);
                                              work.complete();
                                              then("the release still runs", [&] {
                                                  scene.loop.runUntilIdle();
                                                  require(scene.container->resources().released == 1);
                                              });
                                          });
                                          given("a wake that keeps failing", [&] {
                                              scene.loop.failWakes(3);
                                              work.complete();
                                              scene.loop.runUntilIdle();
                                              then("the next event of the host runs it", [&] {
                                                  require(scene.container->resources().released == 0);
                                                  require(scene.container->suspend());
                                                  require(scene.container->resources().released == 1);
                                              });
                                          });
                                      }};

const Scenario announcedDuringFailedMount{"A surface announced while a failed mount is cleaned up is not retained", {"graphics"}, [] {
                                              Scene      scene;
                                              const auto container   = TestContainer::make();
                                              bool       again       = false;
                                              container->duringWatch = [&] {
                                                  const auto receiver = container->events();
                                                  require(receiver != nullptr);
                                                  auto surface    = container->makeSurface();
                                                  surface.release = [&, receiver, release = std::move(surface.release)] {
                                                      release();
                                                      again = receiver->surfaceAvailable(container->makeSurface()).has_value();
                                                  };
                                                  require(receiver->surfaceAvailable(std::move(surface)).has_value());
                                                  throw std::runtime_error("the watch fails after announcing");
                                              };
                                              const auto result = Session::attach(scene.loop.executor(), container, surfaceOptions());

                                              then("the attachment fails and every surface is released", [&] {
                                                  require(!result.has_value());
                                                  require(!again);
                                                  scene.loop.runUntilIdle();
                                                  require(container->resources().surfaces == 0);
                                                  require(container->resources().released == 2);
                                              });
                                          }};

const Scenario destroyedByReleaseAtRemount{"A release run by a pending detach may destroy the handle being remounted", {"graphics"}, [] {
                                               Scene      scene;
                                               const auto receiver = scene.container->events();
                                               require(receiver != nullptr);
                                               auto surface    = scene.container->makeSurface();
                                               surface.release = [&, release = std::move(surface.release)] {
                                                   release();
                                                   scene.session.reset();
                                               };
                                               require(receiver->surfaceAvailable(std::move(surface)).has_value());
                                               scene.loop.failWakes(3);
                                               std::thread([&] {
                                                   scene.session->requestDetach();
                                               }).join();

                                               given("a remount that carries the request out", [&] {
                                                   const auto result = scene.session->remount(scene.container);
                                                   then("it answers detached without touching the destroyed handle", [&] {
                                                       require(!result.has_value());
                                                       require(!scene.session.has_value());
                                                       require(scene.container->resources().views == 0);
                                                   });
                                               });
                                           }};

const Scenario destroyedByItsOwnReturn{"A native release may destroy the owner of the lease being returned", {"graphics"}, [] {
                                           Scene      scene;
                                           const auto receiver = scene.container->events();
                                           require(receiver != nullptr);
                                           std::optional<Lease> owner;
                                           auto                 surface = scene.container->makeSurface();
                                           surface.release              = [&, release = std::move(surface.release)] {
                                               release();
                                               owner.reset();
                                           };
                                           const auto generation = receiver->surfaceAvailable(std::move(surface));
                                           require(generation.has_value());
                                           auto lease = scene.surface().borrow();
                                           require(lease.has_value());
                                           owner.emplace(std::move(*lease));
                                           require(scene.container->loseSurface(*generation));

                                           given("a lease returned on the interface thread", [&] {
                                               owner->release();
                                               then("its owner is gone and the surface released once", [&] {
                                                   require(!owner.has_value());
                                                   require(scene.container->resources().released == 1);
                                               });
                                           });
                                           given("a lease overwritten on the interface thread", [&] {
                                               *owner = Lease{};
                                               then("the same holds", [&] {
                                                   require(!owner.has_value());
                                                   require(scene.container->resources().released == 1);
                                               });
                                           });
                                       }};

const Scenario viewReplacement{"Leaving a container revokes its surface and the new one presents without the page", {"graphics"}, [] {
                                   Scene      scene;
                                   const auto first = scene.container->present();
                                   require(first.has_value());
                                   Submission work{scene.surface()};

                                   given("a remount while the engine submits", [&] {
                                       const auto next = TestContainer::make();
                                       require(scene.session->remount(next).has_value());
                                       then("the old surface drains and the new generation presents as soon as it is announced", [&] {
                                           require(scene.surface().borrow().error() == BorrowError::noSurface);
                                           require(scene.container->resources().released == 0);
                                           const auto second = next->present();
                                           require(second.has_value());
                                           require(*second > *first);
                                           require(scene.surface().borrow().has_value());
                                           work.complete();
                                           scene.loop.runUntilIdle();
                                           require(scene.container->resources().released == 1);
                                       });
                                   });
                               }};

const Scenario closedLoopKeepsReleases{"A release is never run off the interface thread when the loop has closed", {"graphics"}, [] {
                                           Scene      scene;
                                           const auto generation = scene.container->present();
                                           require(generation.has_value());
                                           Submission work{scene.surface()};
                                           require(scene.container->loseSurface(*generation));
                                           scene.loop.close();
                                           work.complete();

                                           given("a borrow returned after the loop closed", [&] {
                                               then("nothing is released until the interface thread asks", [&] {
                                                   require(scene.container->resources().released == 0);
                                                   require(*scene.session->awaitIdle(1ms) == IdleStatus::idle);
                                                   require(scene.container->resources().released == 1);
                                                   require(scene.container->resources().releasedAbroad == 0);
                                               });
                                           });
                                       }};
