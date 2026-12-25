// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/unit
// Role: The scene of a UIKit view controller over a simulated host: the contract of every adapter, the background, the touches, the next controller.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the host is a double of ScenePort, a layer a counted object; UIKit and Metal run on the simulator (test/mobile/RunUIKitScene.sh)

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/frontend/UIKitScene.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::frontend::uikitsurface;
using namespace std::chrono_literals;

namespace {

/// UIKit as a test sees it: the references on each layer, the pages, and what was written in the log.
class PortDouble final : public ScenePort {
public:
    void retain(void* layer) override {
        const std::scoped_lock lock{mutex};
        ++references[layer];
    }
    void release(void* layer) override {
        const std::scoped_lock lock{mutex};
        if (--references[layer] < 0)
            ++overReleased;
        if (std::this_thread::get_id() != main)
            ++abroad;
    }
    std::unique_ptr<MountedView> mountPage(const std::string& url, const webfront::frontend::ViewOptions& options) override {
        if (refusePage)
            throw std::runtime_error("no web view");
        urls.push_back(url);
        launches.push_back(options.launch);
        return std::make_unique<Page>(*this);
    }
    void route(bool on) override {
        routed.push_back(on);
    }
    void removed() override {
        ++removals;
    }
    void note(const std::string& line) override {
        notes.push_back(line);
    }
    [[nodiscard]] int held(void* layer) {
        const std::scoped_lock lock{mutex};
        return references[layer];
    }

    std::vector<std::string>          urls;
    std::vector<webfront::ViewLaunch> launches;
    std::vector<std::string>          notes;
    std::vector<bool>                 routed;
    std::atomic<int>                  views{0};
    int                               removals{0};
    int                               overReleased{0};
    int                               abroad{0};
    bool                              refusePage{false};

private:
    class Page final : public MountedView {
        PortDouble& port;

    public:
        explicit Page(PortDouble& owner) : port(owner) {
            ++port.views;
        }
        ~Page() override {
            --port.views;
        }
    };
    std::mutex            mutex;
    std::map<void*, int>  references;
    const std::thread::id main{std::this_thread::get_id()};
};

std::shared_ptr<const webfront::DirectAccess> directAccess() {
    return std::make_shared<webfront::DirectAccess>();
}

Placement phone(double width = 402, double height = 874) {
    return {
        .width     = width,
        .height    = height,
        .scale     = 3,
        .refreshHz = 120,
        .covered   = {.top = 62, .left = 0, .bottom = 34, .right = 0},
        .visible   = true
    };
}

AttachOptions attachOptions(Layout layout, InputRouting over = InputRouting::page, std::shared_ptr<webfront::ViewProofs> proofs = {}) {
    const auto composition = layout == Layout::over ? Composition::overlay : Composition::adjacentViewport;
    const auto input       = layout == Layout::over ? over : InputRouting::toolkit;
    return {
        .capabilities = {.preferred = {composition, Presentation::nativeTarget, input}, .fallbacks = {}},
        .url          = pageUrl("scene.html"),
        .proofs       = std::move(proofs),
        .listener     = {}
    };
}

/// One view controller: its port, its scene, and the layer its view has.
struct Controller {
    std::shared_ptr<PortDouble> port = std::make_shared<PortDouble>();
    std::shared_ptr<Scene>      scene;
    int                         layer{0};

    explicit Controller(Layout layout = Layout::over, std::function<void()> quiesce = {}, std::chrono::milliseconds patience = 2s)
        : scene(std::make_shared<Scene>(port,
                                        Options{.layout        = layout,
                                                .direct        = directAccess(),
                                                .contentPolicy = {},
                                                .refuseSurface = {},
                                                .quiesce       = std::move(quiesce),
                                                .patience      = patience})) { }
    void laidOut(const Placement& at = phone()) {
        scene->shown(&layer, at);
    }
    [[nodiscard]] int held() {
        return port->held(&layer);
    }
};

/// The scene as the fixture drives an adapter. UIKit gives no ticket: a view was laid out or not.
class SceneDriver final : public AdapterDriver {
    std::shared_ptr<PortDouble>       port = std::make_shared<PortDouble>();
    std::shared_ptr<Scene>            scene;
    testing::TestLoop                 turns;
    std::vector<std::unique_ptr<int>> layers;
    bool                              deferred{false};
    std::size_t                       made{0};

    static Placement sized(double width, double height) {
        return {.width = width, .height = height, .scale = 1, .refreshHz = 60, .covered = {}, .visible = true};
    }

public:
    explicit SceneDriver(AdapterKind kind) {
        Options options;
        options.layout = Layout::beside;
        options.direct = directAccess();
        if (kind == AdapterKind::noGraphics)
            options.refuseSurface = "this device has no Metal device";
        scene = std::make_shared<Scene>(port, std::move(options));
    }
    std::shared_ptr<SurfaceContainer> container() override {
        return scene;
    }
    webfront::frontend::UIExecutor loop() override {
        return turns.executor();
    }
    void pump() override {
        turns.runUntilIdle();
    }
    void deferSurface() override {
        deferred = true;
    }
    void completeSurface() override {
        if (!std::exchange(deferred, false))
            return;
        layers.push_back(std::make_unique<int>(0));
        ++made;
        scene->shown(layers.back().get(), sized(800, 600));
    }
    void refuseSurface(std::string why) override {
        deferred = false;
        scene->windowSurfaceFailed(std::move(why));
    }
    void loseTarget() override {
        scene->lost("the test took the layer");
    }
    void resize(int width, int height) override {
        scene->shown(layers.back().get(), sized(width, height));
    }
    void closeWindow() override {
        scene->destroyed(true);
    }
    void endLoop() override {
        turns.close();
    }
    AdapterResources resources() override {
        AdapterResources now;
        now.views = static_cast<std::size_t>(port->views.load());
        for (const auto& layer : layers)
            now.surfaces += port->held(layer.get()) > 0 ? 1U : 0U;
        now.released       = made - now.surfaces;
        now.releasedTwice  = static_cast<std::size_t>(port->overReleased);
        now.releasedAbroad = static_cast<std::size_t>(port->abroad);
        return now;
    }
};

Session attached(testing::TestLoop& loop, const Controller& controller, const AttachOptions& options = attachOptions(Layout::over)) {
    auto session = Session::attach(loop.executor(), controller.scene, options);
    if (!session)
        throw std::runtime_error(session.error().message);
    return std::move(*session);
}

}  // namespace

const Scenario uikitSceneConforms{"The scene of a UIKit view controller passes the scenarios every adapter owes the contract", {"graphics"}, [] {
                                      const auto findings = adapterConformance([](AdapterKind kind) {
                                          return std::make_unique<SceneDriver>(kind);
                                      });
                                      requireEqual(findings, std::vector<std::string>{});
                                  }};

const Scenario uikitSceneBackground{"A scene that goes to the background returns once the engine left its layer", {"graphics"}, [] {
                                        testing::TestLoop loop;
                                        given("an engine that draws while the scene leaves the screen", [&] {
                                            std::atomic<bool> returned{false};
                                            std::vector<bool> stopped;
                                            Controller        controller{Layout::over, [&] {
                                                                      stopped.push_back(returned);
                                                                         }};
                                            auto              session = attached(loop, controller);
                                            controller.laidOut();
                                            const auto generation = session.surface().snapshot().generation;
                                            auto       lease      = session.surface().borrow();
                                            require(lease.has_value());
                                            requireEqual(lease->native(), static_cast<void*>(&controller.layer));
                                            require(lease->kind() == SurfaceKind::uiKitLayer);
                                            std::thread engine([&] {
                                                while (lease->current())
                                                    std::this_thread::sleep_for(1ms);
                                                std::this_thread::sleep_for(20ms);
                                                returned = true;
                                                lease->release();
                                            });
                                            controller.scene->background();
                                            const bool after = returned;
                                            engine.join();
                                            then("its frame is back, the other work of the application is stopped after it, and nothing is lent", [&] {
                                                require(after);
                                                requireEqual(stopped, std::vector<bool>{true});
                                                require(controller.port->notes.empty());
                                                require(!session.surface().borrow().has_value());
                                                require(session.surface().snapshot().state == SurfaceState::suspended);
                                            });
                                            then("the foreground lends the same layer again, and a second notification changes nothing", [&] {
                                                controller.scene->background();
                                                requireEqual(stopped.size(), std::size_t{1});
                                                controller.scene->foreground();
                                                controller.scene->foreground();
                                                require(session.surface().snapshot().presentable());
                                                requireEqual(session.surface().snapshot().generation, generation);
                                            });
                                        });
                                        given("an engine that never gives its frame back", [&] {
                                            Controller controller{Layout::over, {}, 5ms};
                                            auto       session = attached(loop, controller);
                                            controller.laidOut();
                                            auto lease = session.surface().borrow();
                                            require(lease.has_value());
                                            controller.scene->background();
                                            then("the callback returns all the same, and the log says why the system may end the application", [&] {
                                                requireEqual(controller.port->notes.size(), std::size_t{1});
                                                require(controller.port->notes[0].find("background") != std::string::npos);
                                            });
                                            then("a scene that is disconnected keeps the layer alive until that engine returns it", [&] {
                                                controller.scene->destroyed(true);
                                                require(!session.attached());
                                                requireEqual(controller.held(), 1);
                                                lease->release();
                                                loop.runUntilIdle();
                                                requireEqual(controller.held(), 0);
                                                requireEqual(controller.port->abroad, 0);
                                            });
                                        });
                                        given("an engine that still draws in a layer the scene took back", [&] {
                                            std::atomic<bool> returned{false};
                                            Controller        controller;
                                            auto              session = attached(loop, controller);
                                            controller.laidOut();
                                            auto lease = session.surface().borrow();
                                            require(lease.has_value());
                                            std::thread engine;
                                            const auto  ends = [&](std::function<void()> with) {
                                                engine = std::thread([&] {
                                                    std::this_thread::sleep_for(20ms);
                                                    returned = true;
                                                    lease->release();
                                                });
                                                with();
                                                const bool after = returned;
                                                engine.join();
                                                return after;
                                            };
                                            when("its view left the window before the background", [&] {
                                                controller.scene->lost("the view left its window");
                                                require(ends([&] {
                                                    controller.scene->background();
                                                }));
                                                require(controller.port->notes.empty());
                                            });
                                            when("its view has another layer before the background", [&] {
                                                int another = 0;
                                                controller.scene->shown(&another, phone());
                                                require(session.surface().snapshot().presentable());
                                                require(ends([&] {
                                                    controller.scene->background();
                                                }));
                                                require(controller.port->notes.empty());
                                            });
                                            when("the application replaces its controller, whose background nobody tells the scene of", [&] {
                                                require(ends([&] {
                                                    controller.scene->destroyed(false);
                                                }));
                                                require(controller.port->notes.empty());
                                            });
                                        });
                                        given("a scene laid out and sent to the background before any session", [&] {
                                            Controller controller{Layout::beside};
                                            controller.laidOut();
                                            controller.scene->background();
                                            const auto session = attached(loop, controller, attachOptions(Layout::beside));
                                            require(session.surface().snapshot().state == SurfaceState::suspended);
                                            then("the foreground makes it presentable, with its size and its margins", [&] {
                                                controller.scene->foreground();
                                                const auto now = session.surface().snapshot();
                                                require(now.presentable());
                                                requireEqual(now.geometry->bounds.width, 402.);
                                                requireEqual(now.geometry->safeArea.top, 62.);
                                                requireEqual(now.geometry->pixels().height, 2622);
                                            });
                                        });
                                    }};

const Scenario uikitSceneRemounted{"The session of a scene survives a new view controller", {"graphics"}, [] {
                                       testing::TestLoop loop;
                                       const auto        proofs = std::make_shared<webfront::ViewProofs>();
                                       Controller        first;
                                       auto              session = attached(loop, first, attachOptions(Layout::over, InputRouting::page, proofs));
                                       first.laidOut();
                                       const auto view       = session.view();
                                       const auto generation = session.surface().snapshot().generation;
                                       requireEqual(first.port->urls.at(0), std::string("webfront://app/scene.html"));
                                       require(first.port->launches.at(0).direct != nullptr);
                                       require(!first.port->launches.at(0).secret.empty());

                                       when("the first one goes, not for good", [&] {
                                           first.scene->destroyed(false);
                                           require(session.attached());
                                           requireEqual(first.port->views.load(), 0);
                                           requireEqual(first.held(), 0);
                                           requireEqual(first.port->removals, 1);
                                           require(first.scene->ended());
                                           require(!first.scene->offer().unavailable.empty());
                                           then("the scene of the next one takes the session on, with a new view and a later surface", [&] {
                                               Controller second;
                                               require(session.remount(second.scene).has_value());
                                               second.laidOut(phone(874, 402));
                                               const auto now = session.surface().snapshot();
                                               require(now.presentable());
                                               require(now.generation > generation);
                                               require(session.view() != view);
                                               first.laidOut();  // what the first one still says is nobody's
                                               first.scene->foreground();
                                               requireEqual(session.surface().snapshot().geometry->pixels().width, 2622);
                                               second.scene->destroyed(true);
                                               require(!session.attached());
                                           });
                                       });
                                       when("its view is laid out again", [&] {
                                           const auto before = session.surface().snapshot();
                                           first.laidOut();
                                           requireEqual(session.surface().snapshot().revision, before.revision);
                                           first.laidOut(phone(874, 402));
                                           const auto turned = session.surface().snapshot();
                                           requireEqual(turned.generation, before.generation);
                                           requireEqual(turned.geometry->pixels().width, 2622);
                                       });
                                       when("its view has another layer", [&] {
                                           int another = 0;
                                           first.scene->shown(&another, phone());
                                           requireEqual(first.held(), 0);
                                           require(session.surface().snapshot().generation > generation);
                                           first.scene->destroyed(true);
                                           requireEqual(first.port->held(&another), 0);
                                       });
                                   }};

const Scenario uikitSceneRefusals{"A scene of UIKit says what it cannot do", {"graphics"}, [] {
                                      testing::TestLoop loop;
                                      Controller        controller{Layout::beside};
                                      controller.port->refusePage = true;
                                      require(!Session::attach(loop.executor(), controller.scene, attachOptions(Layout::beside)).has_value());
                                      controller.port->refusePage = false;
                                      const auto session          = attached(loop, controller, attachOptions(Layout::beside));
                                      const auto again            = Session::attach(loop.executor(), controller.scene, attachOptions(Layout::beside));
                                      require(!again.has_value());
                                      require(again.error().message.find("one view") != std::string::npos);
                                      const auto bare    = std::make_shared<Scene>(controller.port, Options{});
                                      const auto refused = Session::attach(loop.executor(), bare, attachOptions(Layout::over));
                                      require(!refused.has_value());
                                      require(refused.error().message.find("directView") != std::string::npos);
                                  }};

const Scenario uikitSceneTouches{"The touches outside the regions of the page are the scene's, for the session that chose them", {"graphics"}, [] {
                                     testing::TestLoop loop;
                                     const auto        queue = std::make_shared<SceneInputQueue>(32);
                                     InputRouter       router{queue};
                                     const int         finger = 0, other = 0;
                                     given("a page over the scene, with one panel", [&] {
                                         Controller controller;
                                         controller.scene->routeInputs({.router = &router});
                                         const auto session = attached(loop, controller, attachOptions(Layout::over, InputRouting::regions));
                                         controller.laidOut();
                                         const auto now = session.surface().snapshot();
                                         router.view(session.view());
                                         router.surface(now.generation, *now.geometry);
                                         require(router.publish({.view           = router.viewId(),
                                                                 .generation     = now.generation,
                                                                 .epoch          = router.epoch(),
                                                                 .document       = 1,
                                                                 .sequence       = 1,
                                                                 .viewportWidth  = 402,
                                                                 .viewportHeight = 874,
                                                                 .regions        = {{0, 700, 402, 174, RegionKind::page}}})
                                                 == RegionsVerdict::accepted);
                                         requireEqual(controller.port->routed, std::vector<bool>{true});
                                         then("UIKit is told which points are the scene's", [&] {
                                             require(controller.scene->takes({200, 300}));
                                             require(!controller.scene->takes({200, 800}));
                                             require(!controller.scene->takes({-1, 300}));
                                             require(!controller.scene->takes({402, 300}));
                                         });
                                         then("two fingers and a click reach the engine, each from its start to its end", [&] {
                                             controller.scene->touched({
                                                 .touch    = &finger,
                                                 .phase    = PointerPhase::began,
                                                 .at       = {200, 300},
                                                 .pressure = 0.5
                                             });
                                             controller.scene->touched({
                                                 .touch = &other,
                                                 .phase = PointerPhase::began,
                                                 .at    = {100, 300}
                                             });
                                             controller.scene->touched({
                                                 .touch = &finger,
                                                 .phase = PointerPhase::moved,
                                                 .at    = {200, 800}
                                             });
                                             controller.scene->touched({
                                                 .touch = &finger,
                                                 .phase = PointerPhase::ended,
                                                 .at    = {200, 800}
                                             });
                                             controller.scene->touched({
                                                 .touch = &other,
                                                 .phase = PointerPhase::cancelled,
                                                 .at    = {100, 300}
                                             });
                                             controller.scene->touched({
                                                 .touch = &finger,
                                                 .phase = PointerPhase::moved,
                                                 .at    = {1, 1}
                                             });  // of no contact
                                             controller.scene->touched({
                                                 .touch     = &finger,
                                                 .type      = PointerType::mouse,
                                                 .phase     = PointerPhase::began,
                                                 .at        = {200, 300},
                                                 .buttons   = 2,
                                                 .modifiers = modifier::shift
                                             });
                                             std::vector<PointerEvent> seen;
                                             for (const auto& input : queue->drain())
                                                 seen.push_back(std::get<ScenePointer>(input).event);
                                             requireEqual(seen.size(), std::size_t{6});
                                             require(seen[0].phase == PointerPhase::began && seen[0].buttons == 1 && seen[0].pressure == 0.5);
                                             require(seen[1].phase == PointerPhase::began && seen[1].contact != seen[0].contact);
                                             require(seen[2].phase == PointerPhase::moved && seen[2].contact == seen[0].contact && seen[2].position.y == 800);
                                             require(seen[3].phase == PointerPhase::ended && seen[3].contact == seen[0].contact && seen[3].buttons == 0);
                                             require(seen[4].phase == PointerPhase::cancelled && seen[4].contact == seen[1].contact);
                                             require(seen[5].type == PointerType::mouse && seen[5].buttons == 2 && seen[5].modifiers == modifier::shift);
                                             require(seen[5].contact != seen[0].contact);
                                         });
                                         then("the end of the scene cancels the touch it had, and takes no point any more", [&] {
                                             controller.scene->touched({
                                                 .touch = &finger,
                                                 .phase = PointerPhase::began,
                                                 .at    = {200, 300}
                                             });
                                             controller.scene->destroyed(true);
                                             requireEqual(controller.port->routed, std::vector<bool>{true, false});
                                             require(!controller.scene->takes({200, 300}));
                                             const auto seen = queue->drain();
                                             requireEqual(seen.size(), std::size_t{2});
                                             require(std::get<ScenePointer>(seen[1]).event.phase == PointerPhase::cancelled);
                                         });
                                     });
                                     given("a session that keeps the routing by the page, and a scene beside the page", [&] {
                                         Controller over;
                                         over.scene->routeInputs({.router = &router});
                                         const auto session = attached(loop, over);
                                         Controller beside{Layout::beside};
                                         beside.scene->routeInputs({.router = &router});
                                         then("no touch is taken from the page", [&] {
                                             over.laidOut();
                                             require(over.port->routed.empty() && beside.port->routed.empty());
                                             require(!over.scene->takes({200, 300}));
                                             requireEqual(beside.scene->offer().configurations.size(), std::size_t{1});
                                         });
                                     });
                                 }};
