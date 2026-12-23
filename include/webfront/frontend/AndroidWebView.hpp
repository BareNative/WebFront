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
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#if defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID
namespace webfront::frontend::detail::android {
inline ViewOptions              defaults;
inline std::shared_ptr<Session> live;
inline std::int64_t             liveId = 0;
}  // namespace webfront::frontend::detail::android
#endif

namespace webfront::frontend {

/// What the system did to the activity of the view, told to `AndroidWebViewFrontend::observeLifecycle()` on the main thread.
enum class AndroidLifecycle : int {
    background,     ///< The activity is no longer visible (`onStop`): the system may end the process without a word from now on.
    foreground,     ///< The activity is visible again (`onStart`, also told once at launch): its page and connections are those it left.
    memoryWarning,  ///< The system is short of memory (`onTrimMemory` from `TRIM_MEMORY_RUNNING_LOW`, `onLowMemory`): release what can be computed again.
    destroyed,      ///< The activity is destroyed (rotation, recreation, back): the page was closed, its connections failed as lost ones.
};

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

    /// A phone's view has no window to place, no menu bar and no tray: the window service answers `unsupported` (never `notOpen`, which would
    /// say that a window is yet to come).
    [[nodiscard]] static WindowControlRef windowControl() {
        return {};
    }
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

    /**
     * @brief Tells `observer` about the system's lifecycle events, on the main thread, until the process ends; replaces the former observer.
     *
     * A pause or a stop closes no connection (the bridge crosses no socket): the page is the one the application left, and nothing is
     * created or replayed at the return. `destroyed` comes after the page was closed: its calls in flight failed as a disconnection
     * (ADR-004) and the next activity gives its own view to attachTo() and calls `show()` again, as a new `UI`. The system gives no time
     * at `background`: an application that must stop and join its tasks before a suspension does it there. Set the observer before the
     * activity starts to be told of the launch.
     */
    static void observeLifecycle(std::function<void(AndroidLifecycle)> observer) {
        detail::android::jni::lifecycleObserver = [observer = std::move(observer)](int event) {
            if (observer)
                observer(static_cast<AndroidLifecycle>(event));
        };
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
            nativeWindowHostOf<AndroidWebViewFrontend>().publish({.kind = NativeWindowKind::android, .pointer = jni::container, .portalParent = { }});
            jni::endFrontend = [](std::int64_t ended) {
                if (ended == liveId && live)
                    closeNative({});
            };
            host->begin(id, session->portName(), session->documentStartScript(), session->binaryDocumentStartScript(), options.contentPolicy.devToolsEnabled);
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
