// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/unit
// Role: The scene of an Android activity over a simulated host: the contract of every adapter, the wait before the surface goes, the recreation.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the host is a double of ScenePort, a native window a counted object; SurfaceView, TextureView and Vulkan run on the emulator
// (test/mobile/RunAndroidScene.sh)

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#if !defined(_WIN32)

    #include <webfront/frontend/AndroidScene.hpp>

    #include <atomic>
    #include <chrono>
    #include <map>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <stdexcept>
    #include <string>
    #include <thread>
    #include <utility>
    #include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::frontend::androidsurface;
using namespace std::chrono_literals;

namespace {

/// The Java side as a test sees it: the references on each native window, the pages, and what was written in the log.
class PortDouble final : public ScenePort {
public:
    void acquire(void* window) override {
        const std::scoped_lock lock{mutex};
        ++references[window];
    }
    void release(void* window) override {
        const std::scoped_lock lock{mutex};
        if (--references[window] < 0)
            ++overReleased;
        if (std::this_thread::get_id() != main)
            ++abroad;
    }
    std::unique_ptr<MountedView> mountPage(const std::string& url, const webfront::frontend::ViewOptions& options) override {
        if (refusePage)
            throw std::runtime_error("no WebView");
        urls.push_back(url);
        launches.push_back(options.launch);
        return std::make_unique<Page>(*this);
    }
    void route(bool on) override {
        routed.push_back(on);
    }
    void note(const std::string& line) override {
        const std::scoped_lock lock{mutex};
        notes.push_back(line);
    }
    [[nodiscard]] int held(void* window) {
        const std::scoped_lock lock{mutex};
        return references[window];
    }
    [[nodiscard]] std::size_t noted() {
        const std::scoped_lock lock{mutex};
        return notes.size();
    }

    std::vector<std::string>          urls;
    std::vector<webfront::ViewLaunch> launches;
    std::vector<std::string>          notes;
    std::vector<bool>                 routed;
    std::atomic<int>                  views{0};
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

/// The access a direct view is given; nothing is asked of it here.
std::shared_ptr<const webfront::DirectAccess> directAccess() {
    return std::make_shared<webfront::DirectAccess>();
}

Placement phone(int width = 1080, int height = 2400) {
    return {
        .width     = width,
        .height    = height,
        .density   = 3,
        .refreshHz = 60,
        .covered   = {.top = 90, .left = 0, .bottom = 60, .right = 0},
        .page      = {.top = 90, .left = 0, .bottom = 60, .right = 0},
        .visible   = true
    };
}

AttachOptions attachOptions(Layout layout, std::shared_ptr<webfront::ViewProofs> proofs = {}) {
    const auto composition = layout == Layout::over ? Composition::overlay : Composition::adjacentViewport;
    const auto input       = layout == Layout::over ? InputRouting::page : InputRouting::toolkit;
    return {
        .capabilities = {.preferred = {composition, Presentation::nativeTarget, input}, .fallbacks = {}},
        .url          = pageUrl("scene.html"),
        .proofs       = std::move(proofs),
        .listener     = {}
    };
}

/// One activity: its port, its scene, and the native window its view has.
struct Activity {
    std::shared_ptr<PortDouble> port = std::make_shared<PortDouble>();
    std::shared_ptr<Scene>      scene;
    int                         window{0};

    explicit Activity(Layout layout = Layout::over) : scene(std::make_shared<Scene>(port, Options{.layout = layout, .direct = directAccess()})) { }
    void surfaceCreated(const Placement& at = phone()) {
        port->acquire(&window);  // that of ANativeWindow_fromSurface
        scene->surfaceShown(&window, at);
        port->release(&window);
    }
    [[nodiscard]] int held() {
        return port->held(&window);
    }
};

/// The scene as the fixture drives an adapter. Android gives no ticket: a surface is there or not.
class SceneDriver final : public AdapterDriver {
    AdapterKind                       kind;
    std::shared_ptr<PortDouble>       port = std::make_shared<PortDouble>();
    std::shared_ptr<Scene>            scene;
    testing::TestLoop                 turns;
    std::vector<std::unique_ptr<int>> windows;
    bool                              deferred{false};
    std::size_t                       made{0};

public:
    explicit SceneDriver(AdapterKind wanted) : kind(wanted) {
        Options options{.layout = Layout::beside, .direct = directAccess()};
        if (kind == AdapterKind::noGraphics)
            options.refuseSurface = "this device has no Vulkan";
        scene = std::make_shared<Scene>(port, std::move(options));
    }
    std::shared_ptr<SurfaceContainer> container() override {
        return scene;
    }
    bool waitsForBorrows() const override {
        return true;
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
        windows.push_back(std::make_unique<int>(0));
        ++made;
        scene->surfaceShown(windows.back().get(), {.width = 800, .height = 600, .density = 1, .refreshHz = 60, .covered = {}, .visible = true});
    }
    void refuseSurface(std::string why) override {
        deferred = false;
        scene->windowSurfaceFailed(std::move(why));
    }
    void loseTarget() override {
        scene->surfaceDestroyed();
    }
    void resize(int width, int height) override {
        scene->surfaceShown(windows.back().get(), {.width = width, .height = height, .density = 1, .refreshHz = 60, .covered = {}, .visible = true});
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
        for (const auto& window : windows)
            now.surfaces += port->held(window.get()) > 0 ? 1U : 0U;
        now.released       = made - now.surfaces;
        now.releasedTwice  = static_cast<std::size_t>(port->overReleased);
        now.releasedAbroad = static_cast<std::size_t>(port->abroad);
        return now;
    }
};

Session attached(testing::TestLoop& loop, const Activity& activity, Layout layout = Layout::over, std::shared_ptr<webfront::ViewProofs> proofs = {}) {
    auto session = Session::attach(loop.executor(), activity.scene, attachOptions(layout, std::move(proofs)));
    if (!session)
        throw std::runtime_error(session.error().message);
    return std::move(*session);
}

}  // namespace

const Scenario androidSceneConforms{"The scene of an Android activity passes the scenarios every adapter owes the contract", {"graphics"}, [] {
                                        const auto findings = adapterConformance([](AdapterKind kind) {
                                            return std::make_unique<SceneDriver>(kind);
                                        });
                                        requireEqual(findings, std::vector<std::string>{});
                                    }};

const Scenario androidSceneWaits{"The surface of an activity goes back to the system only once the engine returned it", {"graphics"}, [] {
                                     testing::TestLoop loop;
                                     Activity          activity;
                                     auto              session = attached(loop, activity);
                                     activity.surfaceCreated();
                                     auto lease = session.surface().borrow();
                                     require(lease.has_value());
                                     requireEqual(lease->native(), static_cast<void*>(&activity.window));
                                     require(lease->kind() == SurfaceKind::androidNativeWindow);

                                     given("an engine that keeps its frame for longer than the scene waits in one go", [&] {
                                         std::atomic<bool> returned{false};
                                         std::thread       engine([&] {
                                             while (activity.port->noted() == 0)
                                                 std::this_thread::sleep_for(5ms);
                                             returned = true;
                                             lease->release();
                                         });
                                         activity.scene->surfaceDestroyed();
                                         const bool after = returned;
                                         engine.join();
                                         then("the callback returns after it, says so in the log, and no reference is left", [&] {
                                             require(after);
                                             requireEqual(activity.held(), 0);
                                             requireEqual(activity.port->abroad, 0);
                                         });
                                     });
                                     given("a session that left while a frame was drawn", [&] {
                                         require(session.detach().has_value());
                                         requireEqual(activity.held(), 2);
                                         std::thread engine([&] {
                                             std::this_thread::sleep_for(50ms);
                                             lease->release();
                                         });
                                         activity.scene->surfaceDestroyed();
                                         then("the scene still waits for that frame", [&] {
                                             requireEqual(activity.held(), 0);
                                         });
                                         engine.join();
                                     });
                                 }};

const Scenario androidSceneRecreated{"The session of a scene survives the recreation of its activity", {"graphics"}, [] {
                                         testing::TestLoop loop;
                                         const auto        proofs = std::make_shared<webfront::ViewProofs>();
                                         Activity          first;
                                         auto              session = attached(loop, first, Layout::over, proofs);
                                         first.surfaceCreated();
                                         const auto view       = session.view();
                                         const auto generation = session.surface().snapshot().generation;
                                         requireEqual(first.port->urls.at(0), std::string("https://appassets.androidplatform.net/scene.html"));
                                         require(first.port->launches.at(0).direct != nullptr);
                                         require(!first.port->launches.at(0).secret.empty());

                                         when("the activity is stopped, then destroyed by a rotation", [&] {
                                             first.scene->stopped();
                                             require(session.surface().snapshot().state == SurfaceState::suspended);
                                             first.scene->surfaceDestroyed();
                                             first.scene->destroyed(false);
                                             then("the session has no view nor surface left, and stays attached", [&] {
                                                 require(session.attached());
                                                 requireEqual(first.port->views.load(), 0);
                                                 requireEqual(first.held(), 0);
                                                 require(first.scene->ended());
                                                 require(!first.scene->offer().unavailable.empty());
                                             });
                                             then("the scene of the next activity takes it on, with a new view and a later surface", [&] {
                                                 Activity second;
                                                 require(session.remount(second.scene).has_value());
                                                 second.surfaceCreated(phone(2400, 1080));
                                                 const auto now = session.surface().snapshot();
                                                 require(now.presentable());
                                                 require(now.generation > generation);
                                                 require(session.view() != view);
                                                 requireEqual(now.geometry->pixels().width, 2400);
                                                 // What the first activity still says is nobody's.
                                                 first.scene->surfaceDestroyed();
                                                 first.scene->started();
                                                 require(session.surface().snapshot().presentable());
                                                 second.scene->destroyed(true);
                                                 require(!session.attached());
                                             });
                                         });
                                     }};

const Scenario androidSceneSurfaces{"A scene tells its session what the activity shows, whichever comes first", {"graphics"}, [] {
                                        testing::TestLoop loop;
                                        Activity          activity{Layout::beside};
                                        given("a surface made, and an activity stopped, before any session", [&] {
                                            activity.surfaceCreated();
                                            activity.scene->stopped();
                                            auto session = attached(loop, activity, Layout::beside);
                                            require(session.surface().snapshot().state == SurfaceState::suspended);
                                            then("the start of the activity makes it presentable", [&] {
                                                activity.scene->started();
                                                const auto now = session.surface().snapshot();
                                                require(now.presentable());
                                                requireEqual(now.geometry->bounds.width, 360.);
                                                requireEqual(now.geometry->safeArea.top, 30.);
                                                requireEqual(now.geometry->pixels().height, 2400);
                                            });
                                        });
                                        given("a size, then the same again, then another window without a word", [&] {
                                            auto session = attached(loop, activity, Layout::beside);
                                            activity.surfaceCreated();
                                            const auto first = session.surface().snapshot();
                                            activity.surfaceCreated();
                                            requireEqual(session.surface().snapshot().revision, first.revision);
                                            activity.surfaceCreated(phone(1080, 1200));
                                            const auto resized = session.surface().snapshot();
                                            requireEqual(resized.generation, first.generation);
                                            requireEqual(resized.geometry->pixels().height, 1200);
                                            int another = 0;
                                            activity.scene->surfaceShown(&another, phone());
                                            then("the old one goes and the new one is another generation", [&] {
                                                requireEqual(activity.held(), 0);
                                                require(session.surface().snapshot().generation > first.generation);
                                                requireEqual(activity.port->held(&another), 2);
                                            });
                                            activity.scene->surfaceDestroyed();
                                            requireEqual(activity.port->held(&another), 0);
                                        });
                                        given("a page that cannot be mounted, a second one, and an application without a direct view", [&] {
                                            activity.port->refusePage = true;
                                            require(!Session::attach(loop.executor(), activity.scene, attachOptions(Layout::beside)).has_value());
                                            activity.port->refusePage = false;
                                            auto       session        = attached(loop, activity, Layout::beside);
                                            const auto again          = Session::attach(loop.executor(), activity.scene, attachOptions(Layout::beside));
                                            require(!again.has_value());
                                            require(again.error().message.find("one view") != std::string::npos);
                                            const auto bare    = std::make_shared<Scene>(activity.port, Options{});
                                            const auto refused = Session::attach(loop.executor(), bare, attachOptions(Layout::over));
                                            require(!refused.has_value());
                                            require(refused.error().message.find("directView") != std::string::npos);
                                        });
                                    }};

const Scenario androidSceneRouting{"A scene under the page routes the contacts only when its application asks for it", {"graphics"}, [] {
                                       testing::TestLoop loop;
                                       const auto        queue = std::make_shared<SceneInputQueue>(16);
                                       InputRouter       router{queue};
                                       const auto        byRegions = [](Scene& scene) {
                                           for (const auto& each : scene.offer().configurations)
                                               if (each.input == InputRouting::regions)
                                                   return true;
                                           return false;
                                       };
                                       given("a page over the scene", [&] {
                                           Activity activity;
                                           require(!byRegions(*activity.scene));
                                           activity.scene->routeInputs({.router = &router});
                                           require(byRegions(*activity.scene));
                                           auto options                         = attachOptions(Layout::over);
                                           options.capabilities.preferred.input = InputRouting::regions;
                                           auto session                         = Session::attach(loop.executor(), activity.scene, options);
                                           require(session.has_value());
                                           activity.surfaceCreated();
                                           then("the geometry says where the page is", [&] {
                                               const auto now = session->surface().snapshot();
                                               requireEqual(now.geometry->pageArea().y, 30.);
                                               requireEqual(now.geometry->pageArea().height, 750.);
                                           });
                                           then("the end of the activity takes the contacts back", [&] {
                                               const auto now = session->surface().snapshot();
                                               router.view(session->view());
                                               router.surface(now.generation, *now.geometry);
                                               static_cast<void>(
                                                   activity.scene->motion({.action = MotionAction::down, .pointers = {{.id = 0, .at = {10, 400}}}}));
                                               activity.scene->destroyed(true);
                                               requireEqual(activity.port->routed, std::vector<bool>{true, false});
                                               require(!activity.scene->motion({.action = MotionAction::move}).action);
                                           });
                                       });
                                       given("a session that keeps the routing by the page, whatever router the application gave", [&] {
                                           Activity activity;
                                           activity.scene->routeInputs({.router = &router});
                                           const auto session = attached(loop, activity);
                                           then("the page keeps every contact", [&] {
                                               require(activity.port->routed.empty());
                                           });
                                       });
                                       given("a scene beside the page", [&] {
                                           Activity activity{Layout::beside};
                                           activity.scene->routeInputs({.router = &router});
                                           then("nothing is routed: the toolkit already separates them", [&] {
                                               require(!byRegions(*activity.scene));
                                               require(activity.port->routed.empty());
                                           });
                                       });
                                   }};

#endif  // !defined(_WIN32)
