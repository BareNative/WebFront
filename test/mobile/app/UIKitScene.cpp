// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/mobile
// Role: A Metal engine that draws in the layer of a UIKit scene through the background, a new view controller and the end, with a page over it.
// Thread: worker-safe | Alloc: unrestricted
// LLM: test application of UIKitSurface.hpp; the engine is the one of examples/native-rendering; RunUIKitScene.sh drives it, compares its pixels
// with the screen, and reads one name=value; a check

#include <native-rendering/MetalSceneEngine.hpp>
#include <webfront/components/graphics/RegionChannel.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitSurface.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <variant>

#include <unistd.h>

namespace {

namespace graphics = webfront::graphics;
namespace surface  = webfront::frontend::uikitsurface;
namespace objc     = webfront::frontend::detail::objc;
using App          = webfront::
    BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, webfront::frontend::ServerOnlyFrontend>;
using namespace std::chrono_literals;

/// What outlives a view controller's scene: the application, its engine and the session.
struct Host {
    explicit Host(std::string root) : app(webfront::WebFrontConfig{.port = "0", .documentRoot = std::move(root), .directView = true, .listen = false}) { }

    App                                        app;
    nativerender::MetalSceneEngine             engine;
    std::string                                noEngine;
    id                                         controller{nullptr};
    bool                                       over{true};
    std::shared_ptr<surface::Scene>            scene;
    std::shared_ptr<graphics::Session>         session;
    std::shared_ptr<graphics::SceneInputQueue> inputs = std::make_shared<graphics::SceneInputQueue>(256);
    graphics::InputRouter                      router{inputs};
    graphics::RegionChannel<App>               regions{router, [this] {
                                             return session;
                                                       }};
    std::atomic<bool>                          still{false};
    std::atomic<int>                           hellos{0};
    std::atomic<int>                           proven{0};
    std::atomic<bool>                          valid{false};
    std::atomic<bool>                          drawing{false};  ///< The engine holds a frame that the presenter has not shown.
    std::atomic<int>                           quiesced{0};
    std::atomic<bool>                          busyAtQuiesce{false};
    std::atomic<bool>                          lentAtQuiesce{false};
    std::atomic<std::uint64_t>                 shownAtQuiesce{0};
    std::jthread                               renderer;
    std::jthread                               scenario;
};
Host*             host = nullptr;  // never destroyed: the process ends with it
std::mutex        writing;
std::stringstream report;
std::string       directory;

void note(const std::string& name, const std::string& value) {
    const std::scoped_lock lock{writing};
    report << name << '=' << value << ";\n";
    std::ofstream(directory + "/partial.txt") << report.str();  // what was seen so far, when the scenario stalls
}

[[noreturn]] void finish() {
    {
        const std::scoped_lock lock{writing};
        std::ofstream(directory + "/next.txt") << report.str();
    }
    std::filesystem::rename(directory + "/next.txt", directory + "/scene.txt");
    _exit(0);
}

/// Asks the script for something the application cannot do, and waits until it did it; false when it did not answer.
bool ask(const std::string& name) {
    std::ofstream(directory + "/ask-" + name) << "?\n";
    for (int turn = 0; turn < 600; ++turn) {
        if (std::filesystem::exists(directory + "/done-" + name))
            return true;
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

/// Runs `work` on the main thread and waits for it.
void onMain(std::function<void()> work) {
    std::promise<void> done;
    webfront::frontend::detail::uikit::onMainQueue([&] {
        work();
        done.set_value();
    });
    done.get_future().wait();
}

bool until(const std::function<bool()>& holds) {
    for (int turn = 0; turn < 300; ++turn) {
        if (holds())
            return true;
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

std::uint64_t shown() {
    return host->engine.statistics().presented;
}
bool draws(std::uint64_t frames) {
    const auto before = shown();
    return until([&] {
        return shown() >= before + frames;
    });
}

/// The engine's thread: it draws as long as a surface can be borrowed, and never learns of view controllers.
void render(const std::stop_token& stop) {
    const auto    lent     = host->session->surface();
    std::uint64_t sequence = 0, tick = 0;
    while (!stop.stop_requested()) {
        const auto now = lent.snapshot();
        if (auto lease = lent.borrow(); lease && now.geometry && now.generation == lease->generation()) {
            const auto size  = now.geometry->pixels();
            const auto frame = nativerender::frameAt(++sequence, host->still ? 90 : ++tick, {}, size.width, size.height);
            host->drawing    = true;
            host->engine.submitTo(frame, std::move(*lease), [] {
                host->drawing = false;
            });
            while (host->drawing && !stop.stop_requested())
                std::this_thread::sleep_for(200us);
        } else
            std::this_thread::sleep_for(5ms);
    }
}

/// The points to find on the screen, "x,y,red,green,blue" each in its pixels: those of the still scene, and the block of the page over it.
std::string expected() {
    const auto now   = host->session->surface().snapshot();
    const auto size  = now.geometry->pixels();
    const auto frame = nativerender::frameAt(1, 90, {}, size.width, size.height);
    const auto drawn = host->engine.renderToMemory(frame);
    if (!drawn)
        return drawn.error();
    std::ostringstream text;
    for (const auto [across, down] : {
             std::pair{1, 2},
             {8, 2},
             {5, 3},
             {1, 7},
             {8, 7},
             {5, 8}
    }) {
        const auto x = size.width * across / 10, y = size.height * down / 10;
        const auto pixel = (*drawn)[static_cast<std::size_t>(y) * static_cast<std::size_t>(size.width) + static_cast<std::size_t>(x)];
        text << x << ',' << y << ',' << ((pixel >> 16U) & 0xFFU) << ',' << ((pixel >> 8U) & 0xFFU) << ',' << (pixel & 0xFFU) << ' ';
    }
    if (host->over)
        text << size.width / 2 << ',' << size.height / 2 << ",0,200,100 ";
    return text.str();
}

std::string viewAt(double x, double y) {
    const id window = objc::send(objc::send(host->controller, "view"), "window");
    const id found  = objc::send(window, "hitTest:withEvent:", CGPoint{x, y}, static_cast<id>(nullptr));
    return found ? object_getClassName(found) : "none";
}

/// The class of the view under a point and of those that hold it, up to the web view: the views of the content of WebKit have no stable name.
std::string pageAt(double x, double y) {
    const id    window = objc::send(objc::send(host->controller, "view"), "window");
    std::string chain;
    for (id view = objc::send(window, "hitTest:withEvent:", CGPoint{x, y}, static_cast<id>(nullptr)); view; view = objc::send(view, "superview")) {
        chain += (chain.empty() ? "" : " in ") + std::string(object_getClassName(view));
        if (objc::send<BOOL>(view, "isKindOfClass:", objc::type("WKWebView")))
            return "page, " + chain;
    }
    return "none, " + chain;
}

// ---- touches: the system gives an application no way to make one, so these are doubles of UITouch, given to the view that UIKit found ----

CGPoint touchAt{};
long    touchType  = 0;
double  touchForce = 0;

id touchDouble() {
    static const id touch = [] {
        const Class cls = objc_allocateClassPair(reinterpret_cast<Class>(objc::type("NSObject")), "WebFrontTestTouch", 0);
        objc::addMethod(
            cls,
            "locationInView:",
            +[](id, SEL, id) -> CGPoint {
                return touchAt;
            },
            "{CGPoint=dd}@:@");
        objc::addMethod(
            cls,
            "type",
            +[](id, SEL) -> long {
                return touchType;
            },
            "q@:");
        objc::addMethod(
            cls,
            "force",
            +[](id, SEL) -> CGFloat {
                return touchForce;
            },
            "d@:");
        objc::addMethod(
            cls,
            "maximumPossibleForce",
            +[](id, SEL) -> CGFloat {
                return touchForce > 0 ? 1 : 0;
            },
            "d@:");
        objc_registerClassPair(cls);
        return objc::send(reinterpret_cast<id>(cls), "new");
    }();
    return touch;
}

void touch(const char* selector, double x, double y) {
    const id window = objc::send(objc::send(host->controller, "view"), "window");
    // UIKit keeps for the whole touch the view it found at its start.
    static id owner = nullptr;
    if (std::string_view(selector) == "touchesBegan:withEvent:")
        owner = objc::send(window, "hitTest:withEvent:", CGPoint{x, y}, static_cast<id>(nullptr));
    touchAt = {x, y};
    objc::send<void>(owner, selector, objc::send(objc::type("NSSet"), "setWithObject:", touchDouble()), static_cast<id>(nullptr));
}

std::string received() {
    std::string seen;
    for (const auto& input : host->inputs->drain())
        if (const auto* pointer = std::get_if<graphics::ScenePointer>(&input)) {
            static constexpr const char* types[]  = {"mouse", "touch", "pen"};
            static constexpr const char* phases[] = {"down", "move", "up", "cancel", "hover", "left"};
            seen += std::string(types[static_cast<int>(pointer->event.type)]) + "-" + phases[static_cast<int>(pointer->event.phase)]
                    + (pointer->event.pressure ? "-pressed" : "") + ",";
        }
    return seen;
}

/// Makes the scene of the controller and gives it the session: the first one, or the one that is already attached.
std::string attach() {
    host->scene = surface::attachScene(host->controller,
                                       {.layout        = host->over ? surface::Layout::over : surface::Layout::beside,
                                        .direct        = host->app.directViewAccess(),
                                        .contentPolicy = {},
                                        .refuseSurface = host->noEngine,
                                        .quiesce       = [] {
                                            // The GPU is done with a frame before the engine hears of it: only the count tells a frame that ended
                                            // after the scene gave its layer back.
                                            host->shownAtQuiesce = shown();
                                            for (int turn = 0; host->drawing && turn < 1000; ++turn)
                                                std::this_thread::sleep_for(1ms);
                                            host->busyAtQuiesce = host->drawing || shown() != host->shownAtQuiesce;
                                            // Read here: the system may suspend the process as soon as this returns, and the scenario then runs
                                            // again once the application is back, with its surface.
                                            host->lentAtQuiesce = host->session
                                                                  && host->session->surface().snapshot().state == graphics::SurfaceState::available;
                                            ++host->quiesced;
                                        }});
    if (host->over)
        host->scene->routeInputs({&host->router, [] {
                                      return host->regions.synchronize();
                                  }});
    if (host->session) {
        const auto moved = host->session->remount(host->scene);
        if (!moved)
            return moved.error().message;
    } else {
        const auto composition = host->over ? graphics::Composition::overlay : graphics::Composition::adjacentViewport;
        const auto input       = host->over ? graphics::InputRouting::regions : graphics::InputRouting::toolkit;
        auto session = graphics::Session::attach(surface::mainLoop(),
                                                 host->scene,
                                                 {
                                                     .capabilities = {.preferred = {composition, graphics::Presentation::nativeTarget, input}, .fallbacks = {}},
                                                     .url          = surface::pageUrl("uikit-scene.html"),
                                                     .proofs       = host->app.viewProofs(),
                                                     .listener     = [](const graphics::SurfaceSnapshot&) {
                                                         static_cast<void>(host->regions.synchronize());
                                                                      }
        });
        if (!session)
            return session.error().message;
        host->session = std::make_shared<graphics::Session>(std::move(*session));
    }
    static_cast<void>(host->regions.synchronize());
    return {};
}

std::string yes(bool value) {
    return value ? "yes" : "no";
}

void run() {
    const auto lent = host->session->surface();
    note("drawn", yes(draws(10)));
    note("page", yes(until([] {
             return host->hellos == 1 && host->proven == 1;
         })));
    const auto first = lent.snapshot();
    note("geometry",
         std::to_string(first.geometry->pixels().width) + "x" + std::to_string(first.geometry->pixels().height) + " at " + std::to_string(first.geometry->scale)
             + ", top " + std::to_string(first.geometry->safeArea.top) + ", bottom " + std::to_string(first.geometry->safeArea.bottom) + ", "
             + std::to_string(first.geometry->refreshHz.value_or(0)) + " Hz");

    host->still = true;
    note("still", yes(draws(5)));
    std::ofstream(directory + "/expected.txt") << expected();
    note("pixels", yes(ask("pixels")));
    host->still = false;

    if (host->over) {
        note("regions", yes(until([] {
                 return host->valid.load();
             })));
        onMain([] {
            const auto   bounds = host->session->surface().snapshot().geometry->bounds;
            const double x = bounds.width / 2, scene = bounds.height / 4, block = bounds.height / 2;
            note("sceneView", viewAt(x, scene));
            note("blockView", pageAt(x, block));
            static_cast<void>(received());
            touch("touchesBegan:withEvent:", x, scene);
            touch("touchesMoved:withEvent:", x, block);  // over the block: still the scene's
            touch("touchesEnded:withEvent:", x, block);
            touchType  = 2;
            touchForce = 0.5;
            touch("touchesBegan:withEvent:", x, scene);
            touch("touchesCancelled:withEvent:", x, scene);
            note("touches", received());
        });
    }

    // The script opens another application over this one, then this one again.
    const auto before = lent.snapshot().generation;
    std::ofstream(directory + "/ask-leave") << "?\n";
    note("left", yes(until([] {
             return host->quiesced == 1;
         })));
    note("idle", yes(!host->busyAtQuiesce && !host->lentAtQuiesce));
    std::this_thread::sleep_for(500ms);
    const bool same = shown() == host->shownAtQuiesce;  // before the state: a frame drawn since then means that the surface came back first
    note("quiet", yes(same || lent.snapshot().state == graphics::SurfaceState::available));
    std::ofstream(directory + "/ask-return") << "?\n";
    note("returned",
         yes(until([&] {
                 return lent.snapshot().presentable();
             })
             && draws(10)));
    note("same", yes(lent.snapshot().generation == before));

    const auto height = first.geometry->bounds.height;
    const auto resize = [](double part) {
        onMain([part] {
            const id     stage = objc::send(objc::send(objc::send(host->controller, "view"), "subviews"), "firstObject");
            const CGRect all   = objc::send<CGRect>(objc::send(host->controller, "view"), "bounds");
            objc::send<void>(stage,
                             "setFrame:",
                             CGRect{
                                 {             0,                      0},
                                 {all.size.width, all.size.height * part}
            });
        });
    };
    resize(0.5);
    note("resized",
         yes(until([&] {
                 return lent.snapshot().geometry->bounds.height < height;
             })
             && draws(5) && lent.snapshot().generation == before));
    resize(1);

    std::string refused;
    onMain([&] {
        host->scene->destroyed(false);
        refused = attach();
    });
    const auto frames    = shown();
    const bool greeted   = refused.empty() && until([] {
                             return host->hellos == 2 && host->proven == 2;
                           });
    const bool remounted = greeted && draws(10) && lent.snapshot().generation > before;
    note("remounted", refused.empty() ? yes(remounted) : refused);
    if (!remounted)  // which of the page, its proof, the engine or the surface is missing
        note("remount",
             "hellos " + std::to_string(host->hellos) + ", proven " + std::to_string(host->proven) + ", frames " + std::to_string(shown() - frames)
                 + ", generation " + std::to_string(before) + " to " + std::to_string(lent.snapshot().generation));

    onMain([] {
        const id           view = objc::send(host->controller, "view");
        const objc::Object name(objc::text("UISceneDidDisconnectNotification"));
        objc::send<void>(objc::send(objc::type("NSNotificationCenter"), "defaultCenter"),
                         "postNotificationName:object:",
                         name.get(),
                         objc::send(objc::send(view, "window"), "windowScene"));
        note("detached", yes(!host->session->attached() && host->scene->ended()));
        note("views", std::to_string(objc::send<unsigned long>(objc::send(view, "subviews"), "count")));
    });
    note("failed", std::to_string(host->engine.failedFrames()) + " " + host->engine.lastFailure());
    finish();
}

void start(void* viewController) {
    const char* output = std::getenv("WEBFRONT_TEST_OUT");
    const char* layout = std::getenv("WEBFRONT_TEST_LAYOUT");
    directory          = output ? output : "/tmp";
    const objc::Object pool(objc::send(objc::type("NSAutoreleasePool"), "new"));
    host             = new Host(objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath")));
    host->controller = static_cast<id>(viewController);
    host->over       = !layout || std::string_view(layout) == "over";
    host->app.cppFunction("hello", [](App::UI ui) {
        ++host->hellos;
        if (ui.viewId() != 0 && ui.isEmbeddedView())
            ++host->proven;
    });
    host->regions.install(host->app);
    host->regions.onRegions([](const graphics::RegionSet* set, const graphics::Geometry&) {
        host->valid = set != nullptr;
    });
    host->app.start();
    host->noEngine = host->engine.prepare();
    note("device", host->noEngine.empty() ? host->engine.deviceName() : host->noEngine);
    if (const auto refused = attach(); !refused.empty())
        throw std::runtime_error(refused);
    host->renderer = std::jthread(render);
    host->scenario = std::jthread([] {
        try {
            run();
        } catch (const std::exception& error) {
            note("error", error.what());
            finish();
        }
    });
}

}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        try {
            start(viewController);
        } catch (const std::exception& error) {
            note("error", error.what());
            finish();
        }
    });
}
