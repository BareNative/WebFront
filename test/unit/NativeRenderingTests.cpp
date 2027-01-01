// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The native rendering example without a GPU: reproducible frames, commands, an engine that outlives its surface, a view replaced.
// Thread: worker-safe | Alloc: unrestricted
// LLM: deterministic: the engine thread only moves when a step of the test lets a frame finish (SimulatedEngine in manual mode)

#include "../../examples/native-rendering/Engine.hpp"
#include "../../examples/native-rendering/FineTimer.hpp"
#include "../../examples/native-rendering/FrameMarker.hpp"
#include "../../examples/native-rendering/Presenter.hpp"
#include "../../examples/native-rendering/RunTrace.hpp"
#include "../../examples/native-rendering/SceneControls.hpp"
#include "../../examples/native-rendering/SceneUI.hpp"
#include "../../examples/native-rendering/SimulatedPage.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/networking/TCPNetworkingStdnet.hpp>
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace nativerender;
using namespace std::chrono_literals;
namespace measure = webfront::graphics::measure;

namespace {

AttachOptions options(std::shared_ptr<webfront::ViewProofs> proofs = {}) {
    return {
        .capabilities = {.preferred = {Composition::overlay, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = "app://scene",
        .proofs       = std::move(proofs),
        .listener     = {}
    };
}

/// What the connection of the view of `container` holds once it presented its proof.
webfront::ViewGrant connectionOf(const webfront::ViewProofs& proofs, const TestContainer& container) {
    const auto match = proofs.match(container.requests.back().launch.secret);
    return {match.view, match.proof, std::make_shared<std::atomic<bool>>(true)};
}

Presenter::Options quickly(std::function<void(const Telemetry&)> publish = {}) {
    Presenter::Options result;
    result.width          = 64;
    result.height         = 48;
    result.idleWait       = 5ms;
    result.telemetryEvery = 1ms;
    result.publish        = std::move(publish);
    return result;
}

/// An engine whose submission blocks as a swapchain does, until interrupted.
class BlockingEngine final : public TargetEngine {
public:
    void submit(const Frame&, void*, std::function<void()> done) override {
        {
            std::unique_lock lock{mutex};
            ++entered;
            wake.wait_for(lock, 30s, [&] { return released; });
        }
        done();
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{mutex};
            released = true;
        }
        wake.notify_all();
    }
    [[nodiscard]] int inside() const {
        const std::scoped_lock lock{mutex};
        return entered;
    }

private:
    mutable std::mutex      mutex;
    std::condition_variable wake;
    int                     entered{0};
    bool                    released{false};
};
}  // namespace

const Scenario sceneIsReproducible{"A frame is a pure function of its tick and its settings", {"native-rendering"}, [] {
                                       given("the default settings", [] {
                                           const Settings settings;
                                           then("the same tick gives the same scene whatever the call", [&] {
                                               const auto first  = frameAt(1, 90, settings, 320, 200);
                                               const auto second = frameAt(7, 90, settings, 320, 200);
                                               check(first.ball.ball.x == second.ball.ball.x && first.ball.ball.y == second.ball.ball.y);
                                               check(first.ball.light.x == second.ball.light.x);
                                               checkEqual(first.passes, 1U);
                                           });
                                           then("another tick moves the ball", [&] {
                                               const auto first  = frameAt(1, 10, settings, 320, 200);
                                               const auto second = frameAt(1, 100, settings, 320, 200);
                                               check(first.ball.ball.x != second.ball.ball.x || first.ball.ball.y != second.ball.ball.y);
                                           });
                                           then("the load is the number of passes, and a heavy load switches the glass ball on", [&] {
                                               Settings heavy   = settings;
                                               heavy.load       = 16;
                                               const auto frame = frameAt(1, 1, heavy, 320, 200);
                                               checkEqual(frame.passes, 16U);
                                               checkEqual(frame.ball.glass, 1);
                                               checkEqual(frameAt(1, 1, settings, 320, 200).ball.glass, 0);
                                           });
                                       });
                                   }};

const Scenario frameMarkerNamesItsFrame{"The marker of a measured frame names it, and other pixels are not taken for one", {"native-rendering"}, [] {
                                            then("a marker reads back as the sequence it was drawn for, over 24 bits", [] {
                                                for (const std::uint64_t sequence : {0ULL, 1ULL, 255ULL, 256ULL, 65'537ULL, 0xFFFFFFULL}) {
                                                    const auto read = readFrameMarker(frameMarker(sequence));
                                                    require(read.has_value());
                                                    checkEqual(*read, static_cast<std::uint32_t>(sequence));
                                                }
                                                check(readFrameMarker(frameMarker(0x1000002ULL)) == 2U);
                                            });
                                            then("black, white and a marker with one wrong cell are refused", [] {
                                                check(!readFrameMarker(0U));
                                                check(!readFrameMarker(0xFFFFFFFFU));
                                                for (std::uint32_t bit = 0; bit < frameMarkerBits; ++bit)
                                                    check(!readFrameMarker(frameMarker(1234) ^ (1U << bit)));
                                            });
                                        }};

const Scenario markerOfATurnedMonitor{"The marker is read where the duplicated image of a turned monitor holds it", {"native-rendering"}, [] {
                                          // A desktop of 6 x 4 pixels, numbered row by row, and the image before each turn.
                                          constexpr std::uint32_t width = 6, height = 4;
                                          for (const auto turn : {Turn::none, Turn::quarter, Turn::half, Turn::threeQuarters}) {
                                              const bool    side       = turn == Turn::quarter || turn == Turn::threeQuarters;
                                              const auto    imageWidth = side ? height : width, imageHeight = side ? width : height;
                                              std::uint32_t seen = 0;
                                              for (std::uint32_t y = 0; y < imageHeight; ++y)
                                                  for (std::uint32_t x = 0; x < imageWidth; ++x) {
                                                      // The turn itself, clockwise: the pixel of the image goes to the desktop.
                                                      ImagePoint desktop{x, y};
                                                      if (turn == Turn::quarter)
                                                          desktop = {imageHeight - 1 - y, x};
                                                      else if (turn == Turn::half)
                                                          desktop = {imageWidth - 1 - x, imageHeight - 1 - y};
                                                      else if (turn == Turn::threeQuarters)
                                                          desktop = {y, imageWidth - 1 - x};
                                                      require(inDuplicatedImage(desktop, width, height, turn) == ImagePoint{x, y});
                                                      ++seen;
                                                  }
                                              checkEqual(seen, width * height);
                                          }
                                      }};

const Scenario commandsAreChecked{"The commands of the page are checked, and refused ones change nothing", {"native-rendering"}, [] {
                                      given("shared controls", [] {
                                          Controls controls;
                                          then("a valid camera, load, mode and pause are applied and advance the revision", [&] {
                                              const auto before = controls.snapshot().second;
                                              require(controls
                                                          .post(SetCamera{
                                                              {1.0, 0.5, 8.0}
                                              })
                                                          .has_value());
                                              require(controls.post(SetLoad{12}).has_value());
                                              require(controls.post(SetMode{Mode::animatedHud}).has_value());
                                              require(controls.post(SetPaused{true}).has_value());
                                              const auto [settings, revision] = controls.snapshot();
                                              checkEqual(settings.load, 12U);
                                              check(settings.mode == Mode::animatedHud && settings.paused);
                                              checkEqual(revision, before + 4);
                                          });
                                          then("a value out of range is refused with a reason and leaves the settings alone", [&] {
                                              const auto before = controls.snapshot();
                                              check(!controls.post(SetLoad{0}).has_value());
                                              check(!controls.post(SetLoad{maxLoad + 1}).has_value());
                                              check(!controls
                                                         .post(SetCamera{
                                                             {0.0, 0.0, 8.0}
                                              })
                                                         .has_value());
                                              check(!controls
                                                         .post(SetCamera{
                                                             {std::nan(""), 0.5, 8.0}
                                              })
                                                         .has_value());
                                              check(!controls
                                                         .check(SetCamera{
                                                             {0.0, 0.5, 100.0}
                                              })
                                                         .has_value());
                                              check(!controls.post(SetMode{static_cast<Mode>(9)}).has_value());
                                              check(controls.snapshot() == before);
                                          });
                                          then("a command that changes nothing keeps the revision", [&] {
                                              const auto before = controls.snapshot().second;
                                              require(controls.post(SetPaused{true}).has_value());
                                              const auto changed = controls.snapshot().second;
                                              checkEqual(changed, before + 1);
                                              require(controls.post(SetPaused{true}).has_value());
                                              checkEqual(controls.snapshot().second, changed);
                                          });
                                          then("a mode is named and parsed back", [&] {
                                              for (auto mode : {Mode::engineOnly, Mode::panel, Mode::staticHud, Mode::animatedHud})
                                                  check(parseMode(toString(mode)) == mode);
                                              check(!parseMode("full-screen").has_value());
                                          });
                                      });
                                  }};

const Scenario telemetryIsCoalesced{"What the engine tells the page keeps only the latest value", {"native-rendering"}, [] {
                                        given("a coalescer of one second", [] {
                                            Coalescer  coalescer{1000ms};
                                            const auto start = std::chrono::steady_clock::now();
                                            then("many values give one, the latest, and the next waits for the interval", [&] {
                                                for (std::uint32_t frame = 1; frame <= 100; ++frame)
                                                    coalescer.push({.submitted = frame});
                                                const auto first = coalescer.take(start);
                                                require(first.has_value());
                                                checkEqual(first->submitted, 100U);
                                                checkEqual(coalescer.replaced(), 99U);
                                                coalescer.push({.submitted = 101});
                                                check(!coalescer.take(start + 10ms).has_value());
                                                const auto later = coalescer.take(start + 1001ms);
                                                require(later.has_value());
                                                checkEqual(later->submitted, 101U);
                                                check(!coalescer.take(start + 3000ms).has_value());
                                            });
                                        });
                                    }};

const Scenario engineOutlivesItsSurface{"The engine keeps its lease until the GPU is done and stops submitting on loss", {"native-rendering"}, [] {
                                            TestLoop loop;
                                            auto     container = TestContainer::make();
                                            auto     session   = Session::attach(loop.executor(), container, options());
                                            require(session.has_value());
                                            SimulatedEngine engine{true};
                                            Controls        controls;
                                            Presenter       presenter{session->surface(), engine, controls, quickly()};
                                            presenter.start();
                                            // Finishes the frames of the GPU until the presenter has none in flight: a frame that the worker was about to
                                            // submit when the surface was revoked is waited for, not missed.
                                            const auto drain = [&] {
                                                requireEventually([&] {
                                                    while (engine.complete()) { }
                                                    return presenter.telemetry().inFlight == 0;
                                                });
                                            };
                                            given("a presenter on a presentable surface whose frames the GPU does not finish", [&] {
                                                const auto generation = container->present();
                                                require(generation.has_value());
                                                requireEventually([&] { return engine.onGpu() == 2; });
                                                then("it holds at most two frames and so two borrows of the surface, which is not released", [&] {
                                                    std::this_thread::sleep_for(30ms);
                                                    checkEqual(engine.onGpu(), std::size_t{2});
                                                    checkEqual(engine.submissions().size(), std::size_t{2});
                                                    checkEqual(presenter.telemetry().inFlight, 2U);
                                                    checkEqual(container->resources().surfaces, std::size_t{1});
                                                    // Revoked first: no frame is submitted while the GPU's are finished one by one.
                                                    require(container->close());
                                                    loop.runUntilIdle();
                                                    drain();
                                                });
                                                then("a lost surface stops the submissions, and is released once, after the last frame", [&] {
                                                    require(container->loseSurface(*generation));
                                                    loop.runUntilIdle();
                                                    std::this_thread::sleep_for(30ms);
                                                    checkEqual(engine.submissions().size(), std::size_t{2});
                                                    checkEqual(container->resources().surfaces, std::size_t{1});
                                                    require(engine.complete());
                                                    checkEqual(container->resources().released, std::size_t{0});
                                                    require(engine.complete());
                                                    check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                    checkEqual(container->resources().released, std::size_t{1});
                                                    checkEqual(container->resources().releasedTwice, std::size_t{0});
                                                    checkEqual(container->resources().releasedAbroad, std::size_t{0});
                                                    require(container->close());
                                                    loop.runUntilIdle();
                                                });
                                                then("a new surface resumes the submissions on its own generation", [&] {
                                                    require(container->loseSurface(*generation));
                                                    loop.runUntilIdle();
                                                    while (engine.complete()) { }
                                                    check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                    const auto again = container->present();
                                                    require(again.has_value());
                                                    requireEventually([&] { return engine.onGpu() == 2; });
                                                    check(presenter.telemetry().generation == static_cast<std::uint32_t>(*again));
                                                    check(engine.submissions().size() == 4 && engine.submissions().back().targeted);
                                                    require(container->close());
                                                    loop.runUntilIdle();
                                                    drain();
                                                });
                                                // The surface is closed by now, so no frame is submitted any more: what the GPU still holds finishes,
                                                // and only then does the presenter have nothing in flight to wait for.
                                                drain();
                                                check(presenter.stop(5s));
                                                check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                checkEqual(container->resources().surfaces, std::size_t{0});
                                            });
                                        }};

const Scenario engineSleepsWithoutSurface{"With no presentable surface the engine submits nothing, and suspension is honoured", {"native-rendering"}, [] {
                                              TestLoop loop;
                                              auto     container = TestContainer::make();
                                              auto     session   = Session::attach(loop.executor(), container, options());
                                              require(session.has_value());
                                              SimulatedEngine engine;  // finishes each frame at once
                                              Controls        controls;
                                              Presenter       presenter{session->surface(), engine, controls, quickly()};
                                              presenter.start();
                                              given("a session with no surface yet", [&] {
                                                  then("nothing is submitted", [&] {
                                                      std::this_thread::sleep_for(30ms);
                                                      checkEqual(engine.submissions().size(), std::size_t{0});
                                                  });
                                                  then("a surface starts the frames, a suspension stops them, and the resume starts them again", [&] {
                                                      require(container->present().has_value());
                                                      requireEventually([&] { return presenter.telemetry().completed > 3; });
                                                      require(container->suspend());
                                                      loop.runUntilIdle();
                                                      std::this_thread::sleep_for(30ms);
                                                      const auto frozen = engine.submissions().size();
                                                      std::this_thread::sleep_for(30ms);
                                                      checkEqual(engine.submissions().size(), frozen);
                                                      require(container->resume());
                                                      loop.runUntilIdle();
                                                      requireEventually([&] { return engine.submissions().size() > frozen + 2; });
                                                  });
                                                  then("pausing freezes the animation but not the presentation", [&] {
                                                      require(container->present().has_value());
                                                      requireEventually([&] { return presenter.telemetry().completed > 3; });
                                                      require(controls.post(SetPaused{true}).has_value());
                                                      std::this_thread::sleep_for(20ms);
                                                      const auto count = engine.submissions().size();
                                                      requireEventually([&] { return engine.submissions().size() > count + 3; });
                                                      const auto frames = engine.submissions();
                                                      check(frames.back().tick == frames[frames.size() - 2].tick);
                                                  });
                                                  then("the window closing ends the thread and frees the surface", [&] {
                                                      require(container->present().has_value());
                                                      requireEventually([&] { return presenter.telemetry().completed > 3; });
                                                      require(container->close());
                                                      loop.runUntilIdle();
                                                      check(presenter.stop(5s));
                                                      check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                      checkEqual(container->resources().surfaces, std::size_t{0});
                                                  });
                                                  container->close();
                                                  loop.runUntilIdle();
                                                  check(presenter.stop(5s));
                                              });
                                          }};

const Scenario engineAdvancesWithoutThePage{"The engine advances whether or not the page ever answers", {"native-rendering"}, [] {
                                                TestLoop loop;
                                                auto     container = TestContainer::make();
                                                auto     session   = Session::attach(loop.executor(), container, options());
                                                require(session.has_value());
                                                SimulatedEngine            engine;
                                                Controls                   controls;
                                                std::atomic<std::uint32_t> published{0};
                                                Presenter                  presenter{session->surface(), engine, controls, quickly([&](const Telemetry&) {
                                                                        ++published;  // the page never answers: nothing is waited for
                                                                                     })};
                                                presenter.start();
                                                given("a presenter whose telemetry goes to a page that never replies", [&] {
                                                    require(container->present().has_value());
                                                    requireEventually([&] { return presenter.telemetry().completed >= 200; });
                                                    then("the frames far outnumber what was published", [&] {
                                                        check(published.load() > 0);
                                                        check(published.load() < presenter.telemetry().completed);
                                                    });
                                                    require(container->close());
                                                    loop.runUntilIdle();
                                                    check(presenter.stop(5s));
                                                });
                                            }};

const Scenario replacedViewIsRefused{"A command of a view that was replaced is refused, and the new view's is carried out", {"native-rendering"}, [] {
                                         TestLoop loop;
                                         auto     container = TestContainer::make();
                                         auto     proofs    = std::make_shared<webfront::ViewProofs>();
                                         auto     session   = Session::attach(loop.executor(), container, options(proofs));
                                         require(session.has_value());
                                         Controls          controls;
                                         std::vector<Mode> layouts;
                                         SceneCommands     commands{*session, controls, [&](Mode mode) { layouts.push_back(mode); }};
                                         const auto        firstView = connectionOf(*proofs, *container);
                                         given("the first view of the session", [&] {
                                             then("its command is checked at once and carried out on the interface thread", [&] {
                                                 require(commands.submit(firstView, SetMode{Mode::staticHud}).has_value());
                                                 check(controls.snapshot().first.mode == Mode::panel);  // not before the loop turns
                                                 loop.runUntilIdle();
                                                 check(controls.snapshot().first.mode == Mode::staticHud);
                                                 checkEqual(layouts.size(), std::size_t{1});
                                                 check(layouts.back() == Mode::staticHud);
                                             });
                                             then("a value out of range rejects the call and nothing is queued", [&] {
                                                 const auto turns = loop.turns();
                                                 const auto done  = commands.submit(firstView, SetLoad{0});
                                                 require(!done.has_value());
                                                 check(!done.error().empty());
                                                 loop.runUntilIdle();
                                                 checkEqual(loop.turns(), turns);
                                             });
                                             then("the same view replaced by a remount loses the right, and the new one has it", [&] {
                                                 require(commands.submit(firstView, SetPaused{true}).has_value());  // queued, not yet run
                                                 require(session->remount(container).has_value());
                                                 const auto secondView = connectionOf(*proofs, *container);
                                                 loop.runUntilIdle();
                                                 check(!controls.snapshot().first.paused);  // the queued command of the first view was dropped
                                                 check(!commands.submit(firstView, SetPaused{true}).has_value());
                                                 check(!commands.check(firstView).has_value());
                                                 require(commands.submit(secondView, SetPaused{true}).has_value());
                                                 loop.runUntilIdle();
                                                 check(controls.snapshot().first.paused);
                                             });
                                             then("a caller that proved nothing has no right", [&] {
                                                 const webfront::ViewGrant stranger{};
                                                 check(!commands.submit(stranger, SetLoad{4}).has_value());
                                             });
                                         });
                                     }};

const Scenario commandsAreRegistered{"The commands register on an application and every call of the page handles its rejection", {"native-rendering"}, [] {
                                         using App = webfront::BasicWF<webfront::networking::TCPStdnet, webfront::fs::DefaultFS>;
                                         TestLoop loop;
                                         auto     container = TestContainer::make();
                                         auto     session   = Session::attach(loop.executor(), container, options());
                                         require(session.has_value());
                                         Controls          controls;
                                         SceneCommands     commands{*session, controls, {}};
                                         TelemetryHub<App> hub;
                                         given("an application that has not started", [&] {
                                             App app{webfront::WebFrontConfig{.port = "0"}};
                                             then("installing the commands and taking the publisher is accepted", [&] {
                                                 install(app, commands, hub);
                                                 check(static_cast<bool>(hub.publisher()));
                                                 hub.publisher()(Telemetry{});  // no page attached: ignored
                                             });
                                             then("the page rejects through handlers, never leaves a Promise alone", [&] {
                                                 check(scenePage.find("scene.attach") != std::string::npos);
                                                 // Each call goes through call(), which settles the Promise with a success and a failure handler.
                                                 check(scenePage.find(".then(() =>") != std::string::npos && scenePage.find(", fail)") != std::string::npos);
                                                 check(scenePage.find("webFront.cppFunction(name)(...args).then") != std::string::npos);
                                                 check(scenePage.find("webFront.cppFunction(\"") == std::string::npos);
                                             });
                                         });
                                     }};

const Scenario engineThatBlocksDoesNotHoldTheClose{"Stopping interrupts a submission that blocks, and the lease goes back after the GPU",
                                                   {"native-rendering"},
                                                   [] {
                                                       TestLoop loop;
                                                       auto     container = TestContainer::make();
                                                       auto     session   = Session::attach(loop.executor(), container, options());
                                                       require(session.has_value());
                                                       BlockingEngine engine;
                                                       Controls       controls;
                                                       Presenter      presenter{session->surface(), engine, controls, quickly()};
                                                       presenter.start();
                                                       given("a frame blocked in the engine, as in a swapchain that never returns", [&] {
                                                           require(container->present().has_value());
                                                           requireEventually([&] { return engine.inside() == 1; });
                                                           then("stop() returns well before the engine's own delay and the surface is released", [&] {
                                                               checkEqual(presenter.telemetry().completed, 0U);
                                                               const auto started = std::chrono::steady_clock::now();
                                                               check(presenter.stop(5s));
                                                               check(std::chrono::steady_clock::now() - started < 10s);
                                                               // A window counts its frames now, not before: the one that was in flight has finished.
                                                               checkEqual(presenter.telemetry().submitted, 1U);
                                                               checkEqual(presenter.telemetry().completed, 1U);
                                                               require(container->close());
                                                               loop.runUntilIdle();
                                                               check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                               checkEqual(container->resources().surfaces, std::size_t{0});
                                                           });
                                                       });
                                                   }};

const Scenario surfaceRevokedWhileFrameIsPrepared{"A surface revoked while the frame is prepared gets no submission", {"native-rendering"}, [] {
                                                      TestLoop loop;
                                                      auto     container = TestContainer::make();
                                                      auto     session   = Session::attach(loop.executor(), container, options());
                                                      require(session.has_value());
                                                      SimulatedEngine         engine{true};
                                                      Controls                controls;
                                                      std::mutex              gate;
                                                      std::condition_variable opened;
                                                      bool                    reached = false, proceed = false;
                                                      auto                    settings = quickly();
                                                      settings.prepared                = [&] {
                                                          std::unique_lock lock{gate};
                                                          reached = true;
                                                          opened.notify_all();
                                                          opened.wait_for(lock, 10s, [&] { return proceed; });
                                                      };
                                                      Presenter presenter{session->surface(), engine, controls, settings};
                                                      presenter.start();
                                                      given("a frame prepared on a surface that the host revokes at that moment", [&] {
                                                          const auto generation = container->present();
                                                          require(generation.has_value());
                                                          {
                                                              std::unique_lock lock{gate};
                                                              require(opened.wait_for(lock, 10s, [&] { return reached; }));
                                                          }
                                                          require(container->loseSurface(*generation));
                                                          loop.runUntilIdle();
                                                          {
                                                              const std::scoped_lock lock{gate};
                                                              proceed = true;
                                                          }
                                                          opened.notify_all();
                                                          then("nothing is submitted, the drop is counted and the surface is released", [&] {
                                                              requireEventually([&] { return presenter.telemetry().droppedOnLoss >= 1; });
                                                              checkEqual(engine.submissions().size(), std::size_t{0});
                                                              check(presenter.stop(5s));
                                                              check(session->awaitIdle(2s).value() == IdleStatus::idle);
                                                              checkEqual(container->resources().released, std::size_t{1});
                                                          });
                                                      });
                                                  }};

#if defined(_WIN32)
namespace {

/// Frames counted in `took`, brought to 300 ms.
std::uint32_t framesIn300ms(std::uint64_t frames, std::chrono::steady_clock::duration took) {
    return static_cast<std::uint32_t>(frames * 300ms / took);
}

/// Frames the engine thread of the example submits in 300 ms at 120 Hz.
std::uint32_t paceOfThePresenter() {
    TestLoop loop;
    auto     container = TestContainer::make();
    auto     session   = Session::attach(loop.executor(), container, options());
    require(session.has_value());
    SimulatedEngine engine{false, 1ms};
    Controls        controls;
    auto            settings = quickly();
    settings.frameInterval   = std::chrono::microseconds{8333};
    Presenter presenter{session->surface(), engine, controls, settings};
    presenter.start();
    require(container->present().has_value());
    loop.runUntilIdle();
    const auto from  = presenter.telemetry().submitted;
    const auto began = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(300ms);
    const auto pace = framesIn300ms(presenter.telemetry().submitted - from, std::chrono::steady_clock::now() - began);
    check(presenter.stop(5s));
    require(container->close());
    loop.runUntilIdle();
    return pace;
}

/// The same pace held by a bare loop: what this machine allows at this moment. It asks Windows for the fine timer itself, so that a
/// FineTimer that no longer does is a defect of the engine, not a slow machine.
std::uint32_t paceOfTheMachine() {
    require(timeBeginPeriod(1) == TIMERR_NOERROR);
    std::mutex              mutex;
    std::condition_variable never;
    std::uint64_t           frames = 0;
    const auto              began  = std::chrono::steady_clock::now();
    for (auto next = began; std::chrono::steady_clock::now() - began < 300ms; ++frames) {
        next = std::max(next + std::chrono::microseconds{8333}, std::chrono::steady_clock::now());
        std::unique_lock lock{mutex};
        never.wait_until(lock, next, [] { return false; });
    }
    const auto pace = framesIn300ms(frames, std::chrono::steady_clock::now() - began);
    timeEndPeriod(1);
    return pace;
}

}  // namespace

// Windows only: its default timer has steps of up to 15.6 ms, and a pace in real time is more than a loaded CI machine must hold.
// 300 ms hold 36 frames, or 19 by steps of 15.6 ms. One round that holds is enough. A round counts against the engine only if
// the bare loop held the pace just before and just after it, and three such rounds are a defect: otherwise the machine was too
// busy to tell.
const Scenario presenterHoldsItsPace{"The engine thread holds a pace of 120 frames a second, whatever the steps of the system's timer",
                                     {"native-rendering"},
                                     [] {
                                         constexpr std::uint32_t held = 30;
                                         std::uint32_t           best = 0, refuted = 0;
                                         std::string             rounds;
                                         auto                    before = paceOfTheMachine();
                                         for (int round = 0; round < 10 && best < held; ++round) {
                                             const auto pace  = paceOfThePresenter();
                                             const auto after = paceOfTheMachine();
                                             best             = std::max(best, pace);
                                             if (pace < held && before >= held && after >= held)
                                                 ++refuted;
                                             rounds += std::format(" {}/{}/{}", before, pace, after);
                                             before  = after;
                                         }
                                         require(best <= 40);
                                         if (best < held && refuted < 3)
                                             skip("this machine did not hold the pace either (machine/engine/machine):", rounds);
                                         if (best < held)
                                             fail("the engine thread missed the pace that the machine held (machine/engine/machine):", rounds);
                                     }};
#endif

namespace {
struct RecordingUI {
    struct Calls {
        std::atomic<int> sent{0};
    };
    std::shared_ptr<Calls> calls = std::make_shared<Calls>();
    auto                   jsFunction(const char*) const {
        return [calls = calls](auto&&...) { ++calls->sent; };
    }
};
struct RecordingApp {
    using UI = RecordingUI;
};
}  // namespace

const Scenario telemetryStopsForAViewThatIsNotCurrent{"The telemetry goes to the attached view only while it is the view of the session",
                                                      {"native-rendering"},
                                                      [] {
                                                          given("a page attached to the hub", [] {
                                                              then("it receives until its grant is no longer valid, then never again", [] {
                                                                  TelemetryHub<RecordingApp> hub;
                                                                  RecordingUI                page;
                                                                  bool                       current = true;
                                                                  hub.attach(page, [&] { return current; });
                                                                  hub.publisher()(Telemetry{});
                                                                  checkEqual(page.calls->sent.load(), 1);
                                                                  current = false;
                                                                  hub.publisher()(Telemetry{});
                                                                  current = true;  // a view that comes back with the same link is not trusted again
                                                                  hub.publisher()(Telemetry{});
                                                                  checkEqual(page.calls->sent.load(), 1);
                                                              });
                                                          });
                                                      }};

const Scenario pageNumbersAreWhole{"A number of the page is checked before it becomes an integer", {"native-rendering"}, [] {
                                       given("the values a page may send", [] {
                                           then("only whole numbers in range are accepted", [] {
                                               checkEqual(wholeNumber(64.0, 64.0, "load"), 64U);
                                               const auto refused = [](double value, double most) {
                                                   try {
                                                       static_cast<void>(wholeNumber(value, most, "load"));
                                                       return false;
                                                   } catch (const std::invalid_argument&) {
                                                       return true;
                                                   }
                                               };
                                               check(refused(64.9, 100.0));
                                               check(refused(-1.0, 100.0));
                                               check(refused(101.0, 100.0));
                                               check(refused(std::numeric_limits<double>::quiet_NaN(), 100.0));
                                               check(refused(std::numeric_limits<double>::infinity(), 100.0));
                                           });
                                       });
                                   }};

const Scenario interruptionIsLatched{"An interruption before a submission makes that submission return at once", {"native-rendering"}, [] {
                                         given("an engine whose frames take ten seconds, interrupted before the frame arrives", [] {
                                             then("the frame returns without waiting for its delay", [] {
                                                 SimulatedEngine engine{false, 10s};
                                                 engine.interrupt();
                                                 const auto started = std::chrono::steady_clock::now();
                                                 bool       done    = false;
                                                 engine.submit(Frame{}, nullptr, [&] { done = true; });
                                                 check(done);
                                                 check(std::chrono::steady_clock::now() - started < 2s);
                                             });
                                         });
                                     }};

const Scenario runOfARealStage{"A measured run keeps what happened in its window and pairs each input with the first frame that answers it",
                               {"native-rendering"},
                               [] {
                                   RunSamples samples;
                                   samples.events = {
                                       {.sequence = 3, .settingsRevision = 2, .produced = 300, .submitted = 310, .completed = 320},
                                       {.sequence = 1, .settingsRevision = 1,  .produced = 50,  .submitted = 60,  .completed = 70},
                                       {.sequence = 2, .settingsRevision = 2, .produced = 200, .submitted = 210, .completed = 220},
                                       {.sequence = 4, .settingsRevision = 3, .produced = 390, .submitted = 395, .completed = 450},
                                   };
                                   samples.displayed = {
                                       {2, 230},
                                       {4, 460}
                                   };
                                   samples.inputs = {
                                       {2, 150},
                                       {3, 380}
                                   };
                                   given("a window from 100 to 400", [&] {
                                       const auto frames = runFrames(samples, 100, 400);
                                       const auto at     = [](const auto& frame, measure::Stage stage) { return frame.at[static_cast<std::size_t>(stage)]; };
                                       then("only the frames made in it are kept, in order, with the stamps that fall in it", [&] {
                                           require(frames.size() == 3U);
                                           check(frames[0].sequence == 2U);
                                           check(at(frames[0], measure::Stage::display) == std::optional<std::int64_t>{230});
                                           check(!at(frames[1], measure::Stage::display));
                                           check(!at(frames[2], measure::Stage::presentation));
                                           check(!at(frames[2], measure::Stage::display));
                                       });
                                       then("an input is answered once, by the first frame of its revision that the display showed", [&] {
                                           require(frames.size() == 3U);
                                           check(frames[0].input == std::optional<std::int64_t>{150});
                                           check(!frames[1].input);
                                           check(!frames[2].input);  // made with the revision of the input, never shown: nothing answered it
                                       });
                                       then("a frame the display dropped leaves the input to the next one shown", [&] {
                                           samples.displayed = {
                                               {3, 330}
                                           };
                                           const auto later = runFrames(samples, 100, 400);
                                           require(later.size() == 3U);
                                           check(!later[0].input);
                                           check(later[1].input == std::optional<std::int64_t>{150});
                                           samples.displayed = {
                                               {2, 230},
                                               {4, 460}
                                           };
                                       });
                                       then("a display that reported nothing answers no input, unless the path has no display feedback", [&] {
                                           samples.displayed.clear();
                                           for (const auto& frame : runFrames(samples, 100, 400))
                                               check(!frame.input);
                                           const auto without = runFrames(samples, 100, 400, false);
                                           require(without.size() == 3U);
                                           check(without[0].input == std::optional<std::int64_t>{150});
                                           samples.displayed = {
                                               {2, 230},
                                               {4, 460}
                                           };
                                       });
                                       then("a quantile is the value of its nearest rank", [&] {
                                           check(quantileOf({}, 0.5) == 0.0);
                                           check(quantileOf({4.0, 1.0, 3.0, 2.0}, 0.5) == 2.0);
                                           check(quantileOf({4.0, 1.0, 3.0, 2.0}, 0.99) == 4.0);
                                           check(quantileOf({4.0, 1.0}, 0.0) == 1.0);
                                       });
                                       then("the frames shown in an interval are counted", [&] {
                                           check(displayedBetween(samples, 230, 460) == 1U);
                                           check(displayedBetween(samples, 231, 461) == 1U);
                                           check(displayedBetween(samples, 0, 1000) == 2U);
                                       });
                                       then("the longest time without a frame on the display includes the edges of the window", [&] {
                                           check(longestWithoutDisplay(samples, 100, 500) == 230);
                                           check(longestWithoutDisplay(samples, 220, 1000) == 540);
                                           check(longestWithoutDisplay(samples, 600, 700) == 100);
                                       });
                                   });
                               }};

const Scenario stallOfTheSimulatedPage{"The stall of the simulated page is waited for once it began (#1295)", {"native-rendering"}, [] {
                                           using namespace std::chrono_literals;
                                           given("a page that stalls and receives no telemetry", [&] {
                                               SimulatedPage page{true, 300ms};
                                               then("there is no stall before it is armed", [&] { check(!page.awaitStall()); });
                                               then("a stall read while it runs is given once it is over", [&] {
                                                   page.arm(std::chrono::steady_clock::now());
                                                   require(waitUntil([&] { return page.stallBegan(); }));
                                                   const auto stall = page.awaitStall();
                                                   require(stall.has_value());
                                                   check(stall->ended - stall->began >= 300ms);
                                               });
                                           });
                                           given("a page that does not stall", [&] {
                                               SimulatedPage page{false, 0ms};
                                               page.arm(std::chrono::steady_clock::now());
                                               then("arming it changes nothing", [&] { check(!page.awaitStall()); });
                                           });
                                       }};
