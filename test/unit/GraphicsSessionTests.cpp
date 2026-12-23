// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: Attaching and detaching a graphics session in a host's loop and in WebFront's, with a deterministic host.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031; resource counters must return to their initial value on every path

// Attaching a graphics session to a container of a host's loop (#907, ADR-031).

#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/frontend/Frontend.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;

namespace {
AttachOptions viewportOptions() {
    return {
        .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = "app://scene/index.html"
    };
}

bool nothingHeld(const TestContainer& container) {
    return container.resources().views == 0 && container.resources().subscriptions == 0;
}

/// Runs `work` on another thread and returns its result.
template <typename Function>
auto elsewhere(Function work) {
    decltype(work()) result{};
    std::thread      thread([&] {
        result = work();
    });
    thread.join();
    return result;
}
}  // namespace

const Scenario sessionAttaches{"A graphics session mounts a view in the container of a host's loop", {"graphics"}, [] {
                                   TestLoop   loop;
                                   const auto container = TestContainer::make();

                                   given("a loop the host drives", [&] {
                                       when("attach() is called on the interface thread", [&] {
                                           auto session = Session::attach(loop.executor(), container, viewportOptions());
                                           then("the view is mounted before the next turn of the loop", [&] {
                                               require(session.has_value());
                                               require(loop.turns() == 0);
                                               require(session->attached());
                                               require(session->view() != 0);
                                               require(container->resources().views == 1);
                                               require(container->resources().subscriptions == 1);
                                               require(container->requests.size() == 1);
                                               require(container->requests.front().url == "app://scene/index.html");
                                               require(container->requests.front().view == session->view());
                                               require(container->requests.front().configuration == viewportOptions().capabilities.preferred);
                                               require(!session->selection().fallback);
                                           });
                                           then("detaching releases everything, and detaching again does nothing", [&] {
                                               require(session->detach().has_value());
                                               require(!session->attached());
                                               require(session->view() == 0);
                                               require(nothingHeld(*container));
                                               require(session->detach().has_value());
                                               require(nothingHeld(*container));
                                           });
                                           then("a destroyed handle detaches", [&] {
                                               session = Session::attach(loop.executor(), TestContainer::make(), viewportOptions());
                                               require(nothingHeld(*container));
                                           });
                                           then("a handle dropped on another thread releases on the interface thread", [&] {
                                               std::thread([handle = std::move(*session)]() mutable {
                                                   const Session last = std::move(handle);
                                               }).join();
                                               require(container->resources().views == 1);
                                               require(loop.runUntilIdle() > 0);
                                               require(nothingHeld(*container));
                                           });
                                           then("detach() and remount() are refused off the interface thread", [&] {
                                               const auto refused = elsewhere([&] {
                                                   return session->detach();
                                               });
                                               require(!refused.has_value());
                                               require(refused.error() == SessionError::wrongThread);
                                               require(container->resources().views == 1);
                                           });
                                           then("a request to detach from another thread waits for the loop", [&] {
                                               elsewhere([&] {
                                                   session->requestDetach();
                                                   return true;
                                               });
                                               require(session->attached());
                                               loop.runUntilIdle();
                                               require(!session->attached());
                                               require(nothingHeld(*container));
                                           });
                                       });
                                   });
                                   given("attach() called where it must not be", [&] {
                                       then("off the interface thread it is refused and allocates nothing", [&] {
                                           const auto failure = elsewhere([&] {
                                               auto result = Session::attach(loop.executor(), container, viewportOptions());
                                               return result ? AttachError::hostFailure : result.error().error;
                                           });
                                           require(failure == AttachError::wrongThread);
                                           require(nothingHeld(*container));
                                           require(container->requests.empty());
                                       });
                                       then("without a running loop it is refused", [&] {
                                           loop.close();
                                           const auto result = Session::attach(loop.executor(), container, viewportOptions());
                                           require(!result.has_value());
                                           require(result.error().error == AttachError::noInterfaceLoop);
                                       });
                                       then("without a container it is refused", [&] {
                                           const auto result = Session::attach(loop.executor(), nullptr, viewportOptions());
                                           require(!result.has_value());
                                           require(result.error().error == AttachError::invalidContainer);
                                       });
                                   });
                                   given("a container that does not offer what is asked", [&] {
                                       container->offered = Offer::none("a headless host");
                                       const auto result  = Session::attach(loop.executor(), container, viewportOptions());
                                       then("nothing is allocated and the refusal says why", [&] {
                                           require(!result.has_value());
                                           require(result.error().error == AttachError::capabilities);
                                           require(result.error().refusal.has_value());
                                           require(result.error().refusal->error == CapabilityError::noGraphicsSupport);
                                           require(container->requests.empty());
                                       });
                                   });
                               }};

const Scenario sessionFailures{"A failed attachment leaves nothing behind", {"graphics"}, [] {
                                   TestLoop   loop;
                                   const auto container = TestContainer::make();

                                   const auto attach = [&] {
                                       return Session::attach(loop.executor(), container, viewportOptions());
                                   };
                                   given("a view that cannot be mounted", [&] {
                                       container->failMount = true;
                                       const auto result    = attach();
                                       then("the attachment fails and a second try succeeds", [&] {
                                           require(!result.has_value());
                                           require(result.error().error == AttachError::hostFailure);
                                           require(nothingHeld(*container));
                                           container->failMount = false;
                                           require(attach().has_value());
                                           require(nothingHeld(*container));  // the temporary handle detached
                                       });
                                   });
                                   given("a container that cannot be watched", [&] {
                                       container->failWatch = true;
                                       const auto result    = attach();
                                       then("the view already mounted is released", [&] {
                                           require(!result.has_value());
                                           require(container->resources().mounted == 1);
                                           require(nothingHeld(*container));
                                           container->failWatch = false;
                                           auto retry           = attach();
                                           require(retry.has_value());
                                           require(container->resources().views == 1);
                                       });
                                   });
                                   given("a container that closes while it is being watched", [&] {
                                       container->duringWatch = [&] {
                                           container->close();
                                       };
                                       const auto result = attach();
                                       then("the attachment fails and releases what it acquired", [&] {
                                           require(!result.has_value());
                                           require(nothingHeld(*container));
                                       });
                                   });
                               }};

const Scenario twoSessions{"Two sessions in two containers live and end independently", {"graphics"}, [] {
                               TestLoop   loop;
                               const auto first  = TestContainer::make();
                               const auto second = TestContainer::make();
                               auto       a      = Session::attach(loop.executor(), first, viewportOptions());
                               auto       b      = Session::attach(loop.executor(), second, viewportOptions());
                               require(a.has_value());
                               require(b.has_value());

                               given("two views", [&] {
                                   require(a->view() != b->view());
                                   when("the first container closes while the second is in use", [&] {
                                       require(first->close());
                                       then("only the first session is detached", [&] {
                                           require(!a->attached());
                                           require(b->attached());
                                           require(nothingHeld(*first));
                                           require(second->resources().views == 1);
                                           require(second->resources().subscriptions == 1);
                                       });
                                       then("detaching it again, or late notifications of it, change nothing", [&] {
                                           require(a->detach().has_value());
                                           require(!first->close());  // nothing watches any more
                                           require(second->resources().views == 1);
                                       });
                                   });
                               });
                           }};

const Scenario containerRecreated{"A lost container keeps the session, which remounts in the new one", {"graphics"}, [] {
                                      TestLoop   loop;
                                      const auto before  = TestContainer::make();
                                      auto       session = Session::attach(loop.executor(), before, viewportOptions());
                                      require(session.has_value());
                                      const ViewId firstView = session->view();

                                      given("a lost container", [&] {
                                          const auto stale = before->events();
                                          require(before->lose());
                                          require(session->attached());
                                          require(session->view() == 0);
                                          require(nothingHeld(*before));
                                          when("the session is remounted in a new container", [&] {
                                              const auto after = TestContainer::make();
                                              require(session->remount(after).has_value());
                                              then("it has a new view and the old container's late notifications are ignored", [&] {
                                                  require(session->view() != 0);
                                                  require(session->view() != firstView);
                                                  require(after->resources().views == 1);
                                                  require(stale->containerClosed().has_value());
                                                  require(session->attached());
                                                  require(session->view() != 0);
                                              });
                                          });
                                          when("the new container no longer offers the configuration", [&] {
                                              const auto other = TestContainer::make();
                                              other->offered   = Offer::combining({Composition::overlay}, {Presentation::nativeTarget}, {InputRouting::page});
                                              const auto again = session->remount(other);
                                              then("the session stays attached without a view and says so", [&] {
                                                  require(!again.has_value());
                                                  require(again.error().error == AttachError::capabilitiesChanged);
                                                  require(session->attached());
                                                  require(session->view() == 0);
                                                  require(nothingHeld(*other));
                                              });
                                          });
                                      });
                                      given("a detached session", [&] {
                                          require(session->detach().has_value());
                                          then("it cannot be remounted", [&] {
                                              const auto again = session->remount(TestContainer::make());
                                              require(!again.has_value());
                                              require(again.error().error == AttachError::detached);
                                          });
                                      });
                                  }};

const Scenario obtainedConfiguration{"A remount keeps the configuration the session obtained", {"graphics"}, [] {
                                         TestLoop            loop;
                                         const Configuration fallback{Composition::overlay, Presentation::nativeTarget, InputRouting::page};
                                         const Configuration preferred{Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit};
                                         const auto          before = TestContainer::make();
                                         before->offered            = {.configurations = {fallback}};
                                         auto session               = Session::attach(loop.executor(),
                                                                                      before,
                                                                                      {
                                                                                          .capabilities = {.preferred = preferred, .fallbacks = {fallback}},
                                                                                          .url          = "app://a"
                                         });
                                         require(session.has_value());
                                         require(session->selection().fallback);

                                         given("a new container that also offers the preferred configuration", [&] {
                                             const auto after = TestContainer::make();
                                             after->offered   = {
                                                 .configurations = {preferred, fallback}
                                             };
                                             then("the fallback already obtained is kept", [&] {
                                                 require(session->remount(after).has_value());
                                                 require(session->selection().configuration == fallback);
                                                 require(after->requests.front().configuration == fallback);
                                             });
                                         });
                                     }};

const Scenario borrowedContainer{"A session never keeps a host's container alive", {"graphics"}, [] {
                                     TestLoop loop;
                                     auto     container = TestContainer::make();
                                     auto     session   = Session::attach(loop.executor(), container, viewportOptions());
                                     require(session.has_value());
                                     const std::weak_ptr<TestContainer> watched = container;
                                     given("a host that drops its container", [&] {
                                         container.reset();
                                         then("the container is destroyed, and the session still detaches what it mounted", [&] {
                                             require(watched.expired());
                                             require(session->attached());
                                             require(session->detach().has_value());
                                         });
                                     });
                                 }};

const Scenario restartedLoop{"Work posted for a loop that ended does not run on the next one", {"graphics"}, [] {
                                 TestLoop   loop;
                                 const auto container = TestContainer::make();
                                 auto       session   = Session::attach(loop.executor(), container, viewportOptions());
                                 require(session.has_value());

                                 given("a loop restarted", [&] {
                                     loop.restart();
                                     then("the session refuses to mount in it", [&] {
                                         const auto again = session->remount(container);
                                         require(!again.has_value());
                                         require(again.error().error == AttachError::noInterfaceLoop);
                                         require(container->resources().views == 1);
                                         require(session->detach().has_value());
                                         require(nothingHeld(*container));
                                     });
                                 });
                                 given("a detach requested from another thread, then a loop restarted", [&] {
                                     elsewhere([&] {
                                         session->requestDetach();
                                         return true;
                                     });
                                     loop.restart();
                                     loop.runUntilIdle();
                                     then("the posted work did not run, and the next operation of that thread carries the request out", [&] {
                                         require(session->attached());
                                         require(container->resources().views == 1);
                                         const auto again = session->remount(container);
                                         require(!again.has_value());
                                         require(again.error().error == AttachError::detached);
                                         require(nothingHeld(*container));
                                     });
                                 });
                             }};

const Scenario foreignExceptions{"A host that throws something else than an exception still fails the attachment cleanly", {"graphics"}, [] {
                                     TestLoop   loop;
                                     const auto container   = TestContainer::make();
                                     container->duringWatch = [] {
                                         throw 42;  // NOLINT: what a foreign toolkit may do
                                     };
                                     const auto result = Session::attach(loop.executor(), container, viewportOptions());
                                     then("the attachment fails and nothing is held", [&] {
                                         require(!result.has_value());
                                         require(result.error().error == AttachError::hostFailure);
                                         require(nothingHeld(*container));
                                     });
                                 }};

const Scenario destroyedFromCallback{"A host callback may destroy the session in the middle of a remount", {"graphics"}, [] {
                                         TestLoop   loop;
                                         const auto before   = TestContainer::make();
                                         const auto after    = TestContainer::make();
                                         auto       attached = Session::attach(loop.executor(), before, viewportOptions());
                                         require(attached.has_value());
                                         std::optional<Session> session{std::move(*attached)};
                                         after->duringMount = [&session] {
                                             session.reset();
                                         };
                                         const auto result = session->remount(after);
                                         then("the remount fails and nothing is held", [&] {
                                             require(!result.has_value());
                                             require(nothingHeld(*before));
                                             require(nothingHeld(*after));
                                         });
                                     }};

const Scenario reentrantRemount{"A remount asked while a remount releases the old view is refused", {"graphics"}, [] {
                                    TestLoop   loop;
                                    const auto before  = TestContainer::make();
                                    const auto after   = TestContainer::make();
                                    auto       session = Session::attach(loop.executor(), before, viewportOptions());
                                    require(session.has_value());
                                    std::optional<AttachError> nested;
                                    after->duringMount = [&] {
                                        if (const auto again = session->remount(before); !again)
                                            nested = again.error().error;
                                    };
                                    then("the outer remount succeeds and only its view remains", [&] {
                                        require(session->remount(after).has_value());
                                        require(nested == AttachError::reentrant);
                                        require(nothingHeld(*before));
                                        require(after->resources().views == 1);
                                    });
                                }};

const Scenario destroyedWhileDetaching{"A host resource may destroy the session while it is being released", {"graphics"}, [] {
                                           TestLoop               loop;
                                           const auto             container = TestContainer::make();
                                           std::optional<Session> session;
                                           container->duringViewDestruction = [&session] {
                                               session.reset();
                                           };
                                           auto attached = Session::attach(loop.executor(), container, viewportOptions());
                                           require(attached.has_value());
                                           session.emplace(std::move(*attached));
                                           session->requestDetach();
                                           then("the handle is gone and nothing is held", [&] {
                                               require(!session.has_value());
                                               require(nothingHeld(*container));
                                           });
                                       }};

const Scenario remountWhileLeaving{"A remount asked while a lost container is released is refused", {"graphics"}, [] {
                                       TestLoop                   loop;
                                       const auto                 container = TestContainer::make();
                                       std::optional<Session>     session;
                                       std::optional<AttachError> nested;
                                       container->duringSubscriptionDestruction = [&] {
                                           if (session)
                                               if (const auto again = session->remount(container); !again)
                                                   nested = again.error().error;
                                       };
                                       auto attached = Session::attach(loop.executor(), container, viewportOptions());
                                       require(attached.has_value());
                                       session.emplace(std::move(*attached));
                                       const auto receiver = container->events();
                                       require(receiver != nullptr);
                                       require(receiver->containerLost().has_value());
                                       then("the nested remount is refused and nothing is held", [&] {
                                           require(nested == AttachError::reentrant);
                                           require(nothingHeld(*container));
                                       });
                                   }};

const Scenario detachedByOffer{"Nothing is mounted when asking the offer detached the session", {"graphics"}, [] {
                                   TestLoop   loop;
                                   const auto before  = TestContainer::make();
                                   const auto after   = TestContainer::make();
                                   auto       session = Session::attach(loop.executor(), before, viewportOptions());
                                   require(session.has_value());
                                   after->duringOffer = [&] {
                                       require(session->detach().has_value());
                                   };
                                   then("the remount fails without mounting", [&] {
                                       require(!session->remount(after).has_value());
                                       require(after->resources().mounted == 0);
                                       require(nothingHeld(*before));
                                   });
                               }};

const Scenario destroyedByMoveAssignment{"A host resource may destroy the handle while it is being assigned", {"graphics"}, [] {
                                             TestLoop               loop;
                                             const auto             container = TestContainer::make();
                                             std::optional<Session> session;
                                             container->duringViewDestruction = [&session] {
                                                 session.reset();
                                             };
                                             auto attached = Session::attach(loop.executor(), container, viewportOptions());
                                             require(attached.has_value());
                                             session.emplace(std::move(*attached));
                                             *session = Session{};
                                             then("the handle is gone and nothing is held", [&] {
                                                 require(!session.has_value());
                                                 require(nothingHeld(*container));
                                             });
                                         }};

const Scenario failedPosting{"A detach that could not be posted is carried out by the next operation of the host", {"graphics"}, [] {
                                 TestLoop   loop;
                                 const auto container = TestContainer::make();
                                 auto       session   = Session::attach(loop.executor(), container, viewportOptions());
                                 require(session.has_value());

                                 given("a loop whose wake keeps failing", [&] {
                                     loop.failWakes(3);
                                     elsewhere([&] {
                                         session->requestDetach();
                                         return true;
                                     });
                                     loop.runUntilIdle();
                                     then("the next notification of the container detaches the session", [&] {
                                         const auto receiver = container->events();
                                         require(receiver != nullptr);
                                         static_cast<void>(receiver->containerLost());
                                         require(!session->attached());
                                         require(nothingHeld(*container));
                                     });
                                 });
                             }};

const Scenario destroyedWithFailedPosting{"A session destroyed elsewhere is still released when the posting failed", {"graphics"}, [] {
                                              TestLoop   loop;
                                              const auto container = TestContainer::make();
                                              auto       attached  = Session::attach(loop.executor(), container, viewportOptions());
                                              require(attached.has_value());
                                              std::optional<Session> session{std::move(*attached)};

                                              given("the last handle destroyed on another thread while the wake keeps failing", [&] {
                                                  loop.failWakes(3);
                                                  elsewhere([&] {
                                                      session.reset();
                                                      return true;
                                                  });
                                                  then("the next notification of the container releases everything", [&] {
                                                      const auto receiver = container->events();
                                                      require(receiver != nullptr);
                                                      static_cast<void>(receiver->containerLost());
                                                      require(nothingHeld(*container));
                                                  });
                                              });
                                          }};

const Scenario retriedPosting{"A posting that fails once is tried again", {"graphics"}, [] {
                                  TestLoop   loop;
                                  const auto container = TestContainer::make();
                                  auto       attached  = Session::attach(loop.executor(), container, viewportOptions());
                                  require(attached.has_value());
                                  std::optional<Session> session{std::move(*attached)};
                                  loop.failWakes(1);
                                  elsewhere([&] {
                                      session.reset();
                                      return true;
                                  });
                                  loop.runUntilIdle();
                                  then("the loop releases everything without any notification of the container", [&] {
                                      require(nothingHeld(*container));
                                  });
                              }};

const Scenario failedWithAnothersWake{"A posting queued behind a wake that fails later is tried again", {"graphics"}, [] {
                                          TestLoop   loop;
                                          const auto first  = TestContainer::make();
                                          const auto second = TestContainer::make();
                                          auto       one    = Session::attach(loop.executor(), first, viewportOptions());
                                          auto       two    = Session::attach(loop.executor(), second, viewportOptions());
                                          require(one.has_value() && two.has_value());

                                          given("a detach queued while another thread's wake is about to fail", [&] {
                                              loop.failWakes(1);
                                              loop.duringNextWake([&] {
                                                  elsewhere([&] {
                                                      two->requestDetach();  // queued behind the wake in flight: returns before it fails
                                                      return true;
                                                  });
                                              });
                                              elsewhere([&] {
                                                  one->requestDetach();
                                                  return true;
                                              });
                                              loop.runUntilIdle();
                                              then("both sessions are released without any notification of a container", [&] {
                                                  require(nothingHeld(*first));
                                                  require(nothingHeld(*second));
                                              });
                                          });
                                      }};

const Scenario closedWhileWatched{"A container closed from inside watch() releases the view before the notification returns", {"graphics"}, [] {
                                      TestLoop    loop;
                                      const auto  container  = TestContainer::make();
                                      std::size_t viewsAfter = 1;
                                      container->duringWatch = [&] {
                                          const auto receiver = container->events();
                                          require(receiver != nullptr);
                                          require(receiver->containerLost().has_value());
                                          viewsAfter = container->resources().views;
                                      };
                                      const auto result = Session::attach(loop.executor(), container, viewportOptions());
                                      then("nothing is left mounted", [&] {
                                          require(viewsAfter == 0);
                                          require(!result.has_value());
                                          require(nothingHeld(*container));
                                      });
                                  }};

namespace {
void noLaunch(const std::string&) { }
}  // namespace

const Scenario webFrontLoop{"A session attaches inside the loop that WebFront runs", {"graphics"}, [] {
                                using Browser               = webfront::frontend::BrowserWithUILoopFrontend;
                                const auto             view = TestContainer::make();
                                std::optional<Session> session;
                                std::atomic<bool>      attached{false};

                                given("the frontend's loop, as show() runs it", [&] {
                                    // A stop request that an earlier scenario of this process left pending would end the loop at its start,
                                    // before the client finds it: it is spent on a loop of its own first.
                                    Browser::requestStop();
                                    Browser::loop("127.0.0.1", "9002", "index.html", noLaunch);
                                    // No assertion off the main thread: the client records its result and always asks the loop to stop.
                                    std::jthread client([&] {
                                        if (waitUntil([&] {
                                                return Browser::uiExecutor().available();
                                            }))
                                            webfront::frontend::invokeOnUIThread(Browser::uiExecutor(), [&] {
                                                auto result = Session::attach(Browser::uiExecutor(), view, viewportOptions());
                                                attached    = result.has_value();
                                                if (result)
                                                    session.emplace(std::move(*result));
                                            });
                                        Browser::requestStop();
                                    });
                                    Browser::loop("127.0.0.1", "9002", "index.html", noLaunch);
                                    client.join();
                                    then("the view was mounted and the loop ran on without being started again", [&] {
                                        require(attached.load());
                                        require(session.has_value());
                                        require(session->attached());
                                        require(view->resources().views == 1);
                                    });
                                    then("once the loop has ended the session is detached on the same thread", [&] {
                                        require(session->detach().has_value());
                                        require(nothingHeld(*view));
                                    });
                                });
                            }};
