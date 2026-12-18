// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — frontend
// Role: A scene-based UIKit application written in C++: what an iOS program needs to give UIKitWKWebViewFrontend a view controller.
// Thread: ui-loop | Alloc: unrestricted
// LLM: optional (WEBFRONT_EMBED_UIKIT); the system owns the loop, this only runs UIApplicationMain; the Info.plist scene manifest names WebFrontSceneDelegate

#pragma once

#include "../Platform.hpp"

#include <functional>
#include <utility>

#if defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS
    #include "ObjCRuntime.hpp"

    #include <CoreGraphics/CGGeometry.h>
    #include <objc/runtime.h>

extern "C" int UIApplicationMain(int, char**, id, id);

namespace webfront::frontend {

namespace detail::uikit {
inline std::function<void(void*)> ready;
inline id                         window = nullptr;
}  // namespace detail::uikit

/**
 * @brief Runs a UIKit application whose first scene shows an empty view controller, and calls `ready` with it (an `UIViewController*`)
 * on the main thread, from `scene:willConnectToSession:options:`. Call it from `main()`; it returns when the process ends.
 *
 * The Info.plist must declare the scene: `UIApplicationSceneManifest` with a `UIWindowSceneSessionRoleApplication` configuration whose
 * `UISceneDelegateClassName` is `WebFrontSceneDelegate`. `webfront_uikit_bundle()` (cmake/WebFrontUIKit.cmake) writes it. Since the SDK
 * of iOS 26, an application without a scene is stopped by UIKit when it launches.
 */
inline int runUIKitApplication(int argumentCount, char** arguments, std::function<void(void* viewController)> ready) {
    using namespace detail::objc;
    detail::uikit::ready = std::move(ready);
    auto declare         = [](const char* name, const char* protocol, auto configure) {
        Class cls = objc_allocateClassPair(reinterpret_cast<Class>(type("NSObject")), name, 0);
        class_addProtocol(cls, objc_getProtocol(protocol));
        configure(cls);
        objc_registerClassPair(cls);
    };
    declare("WebFrontApplicationDelegate", "UIApplicationDelegate", [](Class cls) {
        addMethod(
            cls,
            "application:didFinishLaunchingWithOptions:",
            +[](id, SEL, id, id) -> BOOL {
                return true;
            },
            "B@:@@");
    });
    declare("WebFrontSceneDelegate", "UIWindowSceneDelegate", [](Class cls) {
        addMethod(
            cls,
            "scene:willConnectToSession:options:",
            +[](id, SEL, id scene, id, id) {
                id controller         = send(send(type("UIViewController"), "alloc"), "init");
                detail::uikit::window = send(send(type("UIWindow"), "alloc"), "initWithWindowScene:", scene);
                send<void>(detail::uikit::window, "setRootViewController:", controller);
                send<void>(detail::uikit::window, "makeKeyAndVisible");
                if (auto callback = std::exchange(detail::uikit::ready, nullptr))
                    callback(controller);
            },
            "v@:@@@");
    });
    Object name(text("WebFrontApplicationDelegate"));
    return UIApplicationMain(argumentCount, arguments, nullptr, name.get());
}

}  // namespace webfront::frontend
#endif
