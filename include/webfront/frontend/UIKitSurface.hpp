// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — frontend
// Role: Lends the CAMetalLayer of a UIKit view to an engine, with a page of the application over it or beside it (ADR-031, iOS and iPadOS).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the Objective-C half of UIKitScene.hpp (WEBFRONT_EMBED_UIKIT); the loop is the main queue of the process, never closed; no Metal here

// The application gives the view controller of a scene, on the main thread, from `scene:willConnectToSession:options:` or later:
//
//     auto scene   = uikitsurface::attachScene(viewController, {.layout = Layout::over, .direct = app.directViewAccess()});
//     auto session = graphics::Session::attach(uikitsurface::mainLoop(), scene,
//                                              {.capabilities = ..., .url = uikitsurface::pageUrl("scene.html"), .proofs = app.viewProofs()});
//
// The engine then borrows `session->surface()`, whose native object is a `CAMetalLayer*` (`graphics::MetalPresenter` presents into it).
// The scene follows its `UIWindowScene` by itself: the background, the foreground and the disconnection. `app.start()` runs the server of
// the application with `ServerOnlyFrontend`, without a socket.

#pragma once

#include "../Platform.hpp"

#if defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS && !defined(_WIN32)

    #include "../tooling/Logger.hpp"
    #include "UIExecutor.hpp"
    #include "UIKitScene.hpp"
    #include "UIKitWKWebView.hpp"

    #include <algorithm>
    #include <cstdint>
    #include <memory>
    #include <optional>
    #include <stdexcept>
    #include <string>
    #include <utility>
    #include <vector>

    #include <CoreGraphics/CGGeometry.h>
    #include <objc/message.h>
    #include <objc/runtime.h>
    #include <pthread.h>

namespace webfront::frontend::uikitsurface {

namespace detail {
namespace uikit = ::webfront::frontend::detail::uikit;
using ::webfront::frontend::detail::objc::Object;
using ::webfront::frontend::detail::objc::send;
using ::webfront::frontend::detail::objc::text;
using ::webfront::frontend::detail::objc::type;

/// The interface loop of the scenes, attached to the main queue by the first one and never closed: the system owns that loop.
inline UIExecutorHost loop;
inline bool           loopAttached = false;

struct EdgeInsets {  // UIEdgeInsets
    CGFloat top, left, bottom, right;
};

/// The page a session mounted: its end closes the session of the view, which removes it.
class Page final : public graphics::MountedView {
    std::unique_ptr<uikit::Session> session;

public:
    explicit Page(std::unique_ptr<uikit::Session> value) : session(std::move(value)) { }
    ~Page() override {
        session->close();
    }
};

/// The views of a scene in its view controller: the one of the layer, the one that holds the page, and the one that takes the touches of
/// the scene over the page. They keep a pointer here, taken back before they go.
class Stage final : public ScenePort, public std::enable_shared_from_this<Stage> {
    id                   controller;
    id                   stage{nullptr}, metal{nullptr}, pane{nullptr}, touches{nullptr};
    id                   windowScene{nullptr};
    std::vector<id>      observers;
    const Layout         layout;
    std::weak_ptr<Scene> scene;

public:
    Stage(id host, Layout asked) : controller(send(host, "retain")), layout(asked) { }
    ~Stage() override {
        removed();
    }

    /// Puts the views in the controller: the first layout tells the scene its layer.
    void begin(const std::shared_ptr<Scene>& owner) {
        scene             = owner;
        const id     view = send(controller, "view");
        const CGRect all  = send<CGRect>(view, "bounds");
        const auto   make = [&](Class cls) {
            return send(send(reinterpret_cast<id>(cls), "alloc"), "initWithFrame:", all);
        };
        stage = make(stageClass());
        metal = make(metalClass());
        pane  = make(reinterpret_cast<Class>(type("UIView")));
        object_setInstanceVariable(stage, "webfrontSession", this);
        send<void>(stage, "setAutoresizingMask:", static_cast<unsigned long>(2 | 16));  // flexible width and height
        const id layer = send(metal, "layer");
        send<void>(layer, "setPixelFormat:", 80UL);                                     // MTLPixelFormatBGRA8Unorm
        send<void>(layer, "setFramebufferOnly:", static_cast<BOOL>(false));             // an engine may copy into its drawables
        send<void>(metal, "setUserInteractionEnabled:", static_cast<BOOL>(layout == Layout::beside));
        send<void>(stage, "addSubview:", metal);
        send<void>(stage, "addSubview:", pane);
        if (layout == Layout::over) {
            touches = make(touchesClass());
            object_setInstanceVariable(touches, "webfrontSession", this);
            send<void>(touches, "setMultipleTouchEnabled:", static_cast<BOOL>(true));
            send<void>(touches, "setHidden:", static_cast<BOOL>(true));
            send<void>(stage, "addSubview:", touches);
        }
        observe("UISceneDidEnterBackgroundNotification", [](Scene& target) {
            target.background();
        });
        observe("UISceneWillEnterForegroundNotification", [](Scene& target) {
            target.foreground();
        });
        observe("UISceneDidDisconnectNotification", [](Scene& target) {
            target.destroyed(true);
        });
        send<void>(view, "addSubview:", stage);
        send<void>(stage, "layoutIfNeeded");
    }

    void retain(void* layer) override {
        send(static_cast<id>(layer), "retain");
    }
    void release(void* layer) override {
        send<void>(static_cast<id>(layer), "release");
    }
    std::unique_ptr<graphics::MountedView> mountPage(const std::string& url, const ViewOptions& options) override {
        const Object pool(send(type("NSAutoreleasePool"), "new"));
        auto         session = std::make_unique<uikit::Session>(url, options);
        session->parent      = pane;
        session->transparent = layout == Layout::over;
        try {
            session->create(controller);
            session->load();
        } catch (...) {
            session->close();
            throw;
        }
        return std::make_unique<Page>(std::move(session));
    }
    void route(bool on) override {
        if (touches)
            send<void>(touches, "setHidden:", static_cast<BOOL>(!on));
    }
    void removed() override {
        for (const auto observer : std::exchange(observers, {})) {
            send<void>(send(type("NSNotificationCenter"), "defaultCenter"), "removeObserver:", observer);
            send<void>(observer, "release");
        }
        for (const auto view : {stage, touches})
            if (view)
                object_setInstanceVariable(view, "webfrontSession", nullptr);
        if (stage)
            send<void>(stage, "removeFromSuperview");
        for (id* each : {&touches, &pane, &metal, &stage, &windowScene, &controller})
            send<void>(std::exchange(*each, nullptr), "release");
    }
    void note(const std::string& line) override {
        log::warn("UIKitSurface: " + line);
    }

private:
    template <typename Act>
    void observe(const char* name, Act act) {
        const Object notification(text(name));
        const auto   kept = weak_from_this();
        // Without a queue the block runs inside the post: the system waits for the end of what the background does.
        const id token = send(send(type("NSNotificationCenter"), "defaultCenter"),
                              "addObserverForName:object:queue:usingBlock:",
                              notification.get(),
                              static_cast<id>(nullptr),
                              static_cast<id>(nullptr),
                              ^(id told) {
                                  const auto self = kept.lock();
                                  if (!self || !self->windowScene || send(told, "object") != self->windowScene)
                                      return;
                                  if (const auto target = self->scene.lock())
                                      act(*target);
                              });
        observers.push_back(send(token, "retain"));
    }

    [[nodiscard]] static Stage* of(id view) noexcept {
        void* pointer = nullptr;
        object_getInstanceVariable(view, "webfrontSession", &pointer);
        return static_cast<Stage*>(pointer);
    }

    /// The stage entered a window or left it.
    void moved() {
        const auto target = scene.lock();
        const id   window = send(stage, "window");
        if (!target)
            return;
        if (!window) {
            target->lost("the view of the scene left its window");
            return;
        }
        const id now = send(window, "windowScene");
        if (now != windowScene) {
            send<void>(std::exchange(windowScene, send(now, "retain")), "release");
            // No notification tells a view that moved to another scene what that one already is. An unattached scene (-1) will post its own.
            if (const auto state = now ? send<long>(now, "activationState") : -1L; state == 2)  // UISceneActivationStateBackground
                target->background();
            else if (state >= 0)
                target->foreground();
        }
        send<void>(stage, "setNeedsLayout");
    }

    /// Places the views, then tells the scene where its layer is.
    void layOut() {
        const auto target = scene.lock();
        const id   window = send(stage, "window");
        if (!target || !window)
            return;
        const CGRect all   = send<CGRect>(stage, "bounds");
        CGRect       drawn = all, page = all;
        if (layout == Layout::beside) {
            const auto safe = send<EdgeInsets>(stage, "safeAreaInsets");
            if (all.size.height >= all.size.width) {
                drawn.size.height = safe.top + std::max<CGFloat>(0, all.size.height - safe.top - safe.bottom) / 2;
                page.origin.y     = drawn.size.height;
                page.size.height  = all.size.height - drawn.size.height;
            } else {
                drawn.size.width = safe.left + std::max<CGFloat>(0, all.size.width - safe.left - safe.right) / 2;
                page.origin.x    = drawn.size.width;
                page.size.width  = all.size.width - drawn.size.width;
            }
        }
        send<void>(metal, "setFrame:", drawn);
        send<void>(pane, "setFrame:", page);
        if (touches)
            send<void>(touches, "setFrame:", drawn);
        const id     screen = send(window, "screen"), layer = send(metal, "layer");
        const auto   covered = send<EdgeInsets>(metal, "safeAreaInsets");
        const double scale   = std::max(1.0, static_cast<double>(send<CGFloat>(screen, "scale")));
        send<void>(layer, "setContentsScale:", static_cast<CGFloat>(scale));
        target->shown(layer,
                      {
                          .width     = drawn.size.width,
                          .height    = drawn.size.height,
                          .scale     = scale,
                          .refreshHz = static_cast<double>(send<long>(screen, "maximumFramesPerSecond")),
                          .covered   = {.top = covered.top, .left = covered.left, .bottom = covered.bottom, .right = covered.right},
                          .visible   = true
        });
    }

    /// The touches UIKit gave to the view over the page: those that started on a point of the scene.
    void touched(id view, id set, id event, graphics::PointerPhase phase) {
        const auto target = scene.lock();
        if (!target)
            return;
        const id       all     = send(set, "allObjects");
        const auto     flags   = send<long>(event, "modifierFlags");
        const unsigned held    = ((flags & (1L << 17)) != 0 ? graphics::modifier::shift : 0U) | ((flags & (1L << 18)) != 0 ? graphics::modifier::control : 0U)
                                 | ((flags & (1L << 19)) != 0 ? graphics::modifier::alt : 0U) | ((flags & (1L << 20)) != 0 ? graphics::modifier::meta : 0U);
        const auto     buttons = static_cast<std::uint32_t>(send<long>(event, "buttonMask")) & 31U;
        for (unsigned long index = 0, count = send<unsigned long>(all, "count"); index < count; ++index) {
            const id     touch = send(all, "objectAtIndex:", index);
            const auto   at    = send<CGPoint>(touch, "locationInView:", view);
            const auto   kind  = send<long>(touch, "type");  // a finger, a remote, a pencil, a pointer
            const double most  = send<CGFloat>(touch, "maximumPossibleForce");
            target->touched({
                .touch     = touch,
                .type      = kind == 3   ? graphics::PointerType::mouse
                             : kind == 2 ? graphics::PointerType::pen
                                         : graphics::PointerType::touch,
                .phase     = phase,
                .at        = {at.x, at.y},
                .pressure  = most > 0 ? std::optional<double>{std::clamp(send<CGFloat>(touch, "force") / most, 0.0, 1.0)}
                         : std::nullopt,
                .buttons   = kind == 3 ? buttons : 0U,
                .modifiers = static_cast<std::uint8_t>(held)
            });
        }
    }

    // ---- the classes ----

    static void toSuper(id self, const char* selector) {
        objc_super above{self, reinterpret_cast<Class>(type("UIView"))};
        reinterpret_cast<void (*)(objc_super*, SEL)>(objc_msgSendSuper)(&above, sel_registerName(selector));
    }

    static Class stageClass() {
        return uikit::registerClass(
            "WebFrontSceneStage",
            [](Class cls) {
                uikit::addMethod(
                    cls,
                    "layoutSubviews",
                    +[](id self, SEL) {
                        toSuper(self, "layoutSubviews");
                        if (auto* target = of(self))
                            target->layOut();
                    },
                    "v@:");
                uikit::addMethod(
                    cls,
                    "safeAreaInsetsDidChange",
                    +[](id self, SEL) {
                        toSuper(self, "safeAreaInsetsDidChange");
                        send<void>(self, "setNeedsLayout");
                    },
                    "v@:");
                uikit::addMethod(
                    cls,
                    "didMoveToWindow",
                    +[](id self, SEL) {
                        toSuper(self, "didMoveToWindow");
                        if (auto* target = of(self))
                            target->moved();
                    },
                    "v@:");
            },
            "UIView");
    }

    static Class metalClass() {
        return uikit::registerClass(
            "WebFrontSceneLayerView",
            [](Class cls) {
                uikit::addMethod(
                    object_getClass(reinterpret_cast<id>(cls)),
                    "layerClass",
                    +[](id, SEL) -> Class {
                        return reinterpret_cast<Class>(type("CAMetalLayer"));
                    },
                    "#@:");
            },
            "UIView");
    }

    template <graphics::PointerPhase phase>
    static void forward(id self, SEL, id set, id event) {
        if (auto* target = of(self))
            target->touched(self, set, event, phase);
    }

    static Class touchesClass() {
        return uikit::registerClass(
            "WebFrontSceneTouches",
            [](Class cls) {
                // Nil lets UIKit go on to the page under this view: a touch belongs to the view that answered at its start, until its end.
                uikit::addMethod(
                    cls,
                    "hitTest:withEvent:",
                    +[](id self, SEL, CGPoint at, id) -> id {
                        auto*      target = of(self);
                        const auto owner  = target && !send<BOOL>(self, "isHidden") ? target->scene.lock() : nullptr;
                        return owner && owner->takes({at.x, at.y}) ? self : nullptr;
                    },
                    "@@:{CGPoint=dd}@");
                using graphics::PointerPhase;
                uikit::addMethod(cls, "touchesBegan:withEvent:", &forward<PointerPhase::began>, "v@:@@");
                uikit::addMethod(cls, "touchesMoved:withEvent:", &forward<PointerPhase::moved>, "v@:@@");
                uikit::addMethod(cls, "touchesEnded:withEvent:", &forward<PointerPhase::ended>, "v@:@@");
                uikit::addMethod(cls, "touchesCancelled:withEvent:", &forward<PointerPhase::cancelled>, "v@:@@");
            },
            "UIView");
    }
};

}  // namespace detail

/// @brief The interface loop of the scenes: the main queue, for the life of the process. Attached by the first `attachScene()`.
[[nodiscard]] inline UIExecutor mainLoop() {
    return detail::loop.executor();
}

/**
 * @brief Puts a native scene and its page in the view of a view controller (an `UIViewController*`), on the main thread.
 *
 * The scene keeps the controller, fills its view and follows its `UIWindowScene`. Keep it until `ended()`: the system disconnected the scene
 * and the session is detached; the next scene of the application makes its own. An application that replaces the controller calls
 * `destroyed(false)`, then gives the scene of the new one to `Session::remount()`. Throws std::exception when this cannot be done.
 */
[[nodiscard]] inline std::shared_ptr<Scene> attachScene(void* viewController, Options options) {
    if (!pthread_main_np())
        throw std::logic_error("UIKitSurface: call attachScene() on the main thread");
    if (!viewController)
        throw std::invalid_argument("UIKitSurface: attachScene() needs a view controller");
    detail::uikit::initialize();
    if (!std::exchange(detail::loopAttached, true))
        detail::loop.attach([] {
            detail::uikit::onMainQueue([] {
                detail::loop.drain();
            });
        });
    const detail::Object pool(detail::send(detail::type("NSAutoreleasePool"), "new"));
    const auto           stage = std::make_shared<detail::Stage>(static_cast<id>(viewController), options.layout);
    auto                 made  = std::make_shared<Scene>(stage, std::move(options));
    stage->begin(made);
    return made;
}

}  // namespace webfront::frontend::uikitsurface

#endif  // defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS && !defined(_WIN32)
