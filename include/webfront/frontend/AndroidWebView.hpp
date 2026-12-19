// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — frontend
// Role: The Android frontend: the application's page in the system WebView of an Activity, loaded and bridged without a socket.
// Thread: ui-loop | Alloc: unrestricted
// LLM: optional (WEBFRONT_EMBED_ANDROID_WEBVIEW); the system owns the main loop, open() returns once the page is loading, never runs or closes a loop

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../Platform.hpp"
#include "Action.hpp"
#include "AndroidJni.hpp"
#include "AndroidSession.hpp"
#include "EmbeddedFrontend.hpp"
#include "NativeWindow.hpp"
#include "UIExecutor.hpp"
#include "Url.hpp"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#if defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID
namespace webfront::frontend::detail::android {
inline ViewOptions              defaults;
inline std::shared_ptr<Session> live;
inline std::int64_t             liveId = 0;
}  // namespace webfront::frontend::detail::android
#endif

namespace webfront::frontend {

/**
 * @brief The Android frontend (ADR-017, ADR-033): the page of the application in the system WebView of an `Activity`, without any
 * listening socket and without `android.permission.INTERNET`.
 *
 * The system owns the main loop: `show()` starts the page and returns (the server stays up until the application stops it), and
 * `requestClose()` removes the view. The Java host is `org.webfront.android.WebFrontView`, which the application creates in its
 * activity and gives to its native library; hand it to attachTo() with the `JNIEnv` of the calling thread, then `show()`, all on the main
 * thread. The application needs `WebFrontConfig::directView`: its pages come from `shouldInterceptRequest` on
 * `https://appassets.androidplatform.net`, its bridge goes through one message port that only the main frame of that origin is given.
 * No JNI type is part of the API the application calls beyond `attachTo`.
 */
struct AndroidWebViewFrontend : EmbeddedFrontend<AndroidWebViewFrontend> {
    static constexpr Action           action             = Action::keepServerRunning;
    static constexpr bool             requiresMainThread = true;
    static constexpr bool             secondaryWindows   = false;
    static constexpr bool             directViews        = true;
    static constexpr std::string_view name               = "AndroidWebViewFrontend";
    static constexpr std::string_view enable             = "Configure for Android with webfront_link_android_webview() (-DWEBFRONT_EMBED_ANDROID_WEBVIEW)";
    using Host                                           = AndroidWebViewFrontend;
    using Options                                        = ViewOptions;
#if defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID
    static constexpr bool compiled = true;

    /// Gives the `org.webfront.android.WebFrontView` of the application (a `jobject` of the calling thread, from the main thread): it is
    /// held until the process ends, and gets the natives of its class. Call it before `show()`.
    static void attachTo(void* environment, void* view) {
        using namespace detail::android;
        auto* env = static_cast<JNIEnv*>(environment);
        jni::registerNatives(env, static_cast<jobject>(view));
        if (jni::container)
            env->DeleteGlobalRef(jni::container);
        jni::container = env->NewGlobalRef(static_cast<jobject>(view));
    }

    /// The options of the views opened without any (for instance `webProcessLost`); set before `show()`.
    static void setDefaultOptions(const Options& options) {
        detail::android::defaults = options;
    }
    static Options defaultOptions() {
        return detail::android::defaults;
    }

    static void initializeNative() { }
    static void openNative(std::string_view address, std::string_view port, std::string_view file, const Options& options) {
        using namespace detail::android;
        if (!jni::container)
            throw std::logic_error("AndroidWebViewFrontend: call attachTo(env, view) before show()");
        if (live)
            throw std::logic_error("AndroidWebViewFrontend: a page is already open");
        JNIEnv* env  = jni::env();
        auto    host = std::make_shared<jni::JniHost>(env, jni::container);
        if (!host->onInterfaceThread())
            throw std::logic_error("AndroidWebViewFrontend: call show() on the main thread");
        auto  session = std::make_shared<Session>(host, frontend::detail::applicationUrl(address, port, file, engineOrigin), options);
        auto& loop    = uiExecutorHostOf<AndroidWebViewFrontend>();
        loop.attach([&loop, weak = std::weak_ptr<jni::JniHost>(host)] {
            if (const auto port = weak.lock())
                port->runOnInterface([&loop] {
                    loop.drain();
                });
        });
        const auto id = jni::add(session);
        try {
            nativeWindowHostOf<AndroidWebViewFrontend>().publish({.kind = NativeWindowKind::android, .pointer = jni::container, .portalParent = {}});
            jni::endFrontend = [] {
                closeNative({});
            };
            host->begin(id, session->portName(), session->documentStartScript(), options.contentPolicy.devToolsEnabled);
            session->load();
        } catch (...) {
            nativeWindowHostOf<AndroidWebViewFrontend>().retract();
            loop.close();
            session->close();
            jni::remove(id);
            throw;
        }
        live   = std::move(session);
        liveId = id;
    }
    static void closeNative(const NativeWindowHandle&) {
        using namespace detail::android;
        if (!live)
            return;
        nativeWindowHostOf<AndroidWebViewFrontend>().retract();
        uiExecutorHostOf<AndroidWebViewFrontend>().close();
        auto session = std::move(live);
        live.reset();
        jni::remove(liveId);
        session->close();
    }
#else
    static constexpr bool compiled = false;
#endif
};

}  // namespace webfront::frontend
