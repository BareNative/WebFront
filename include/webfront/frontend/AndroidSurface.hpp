// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — frontend
// Role: A native surface of an Android activity with the application's page over it or beside it, as a container of a graphics session.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the JNI half of AndroidScene.hpp (WEBFRONT_EMBED_ANDROID_WEBVIEW); links libandroid and liblog; the loop is the main looper of the process, never the
// activity's

// The activity makes a `WebFrontView`, then an `org.webfront.android.WebFrontScene` with it, and gives the scene to its native library:
//
//     auto scene   = androidsurface::attachScene(env, view, {.layout = Layout::over, .direct = app.directViewAccess()});
//     auto session = graphics::Session::attach(androidsurface::mainLoop(), scene,
//                                              {.capabilities = ..., .url = androidsurface::pageUrl("scene.html"), .proofs = app.viewProofs()});
//
// The engine then borrows `session->surface()`, whose native object is an `ANativeWindow*` (`graphics::VulkanPresenter` presents into it).
// The application keeps the session, and the scene as long as its activity lives; `app.start()` runs its server with `ServerOnlyFrontend`.

#pragma once

#include "../Platform.hpp"

#if defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID

    #include "AndroidJni.hpp"
    #include "AndroidScene.hpp"
    #include "UIExecutor.hpp"

    #include <cstdint>
    #include <map>
    #include <memory>
    #include <mutex>
    #include <stdexcept>
    #include <string>
    #include <utility>

    #include <android/log.h>
    #include <android/native_window.h>
    #include <android/native_window_jni.h>
    #include <jni.h>

namespace webfront::frontend::androidsurface {

namespace detail {

namespace jni = ::webfront::frontend::detail::android::jni;

inline UIExecutorHost                               loop;
inline jclass                                       sceneClass = nullptr;  // for the wake-up, which has no scene
inline std::map<std::int64_t, std::weak_ptr<Scene>> scenes;                // main thread only
inline std::int64_t                                 lastScene = 0;

inline std::shared_ptr<Scene> find(jlong id) {
    const auto found = scenes.find(id);
    return found == scenes.end() ? nullptr : found->second.lock();
}

/// The page a session mounted: its end closes the session of the view, which destroys the WebView.
class Page final : public graphics::MountedView {
    std::shared_ptr<::webfront::frontend::detail::android::Session> session;
    std::int64_t                                                    id;

public:
    explicit Page(std::shared_ptr<::webfront::frontend::detail::android::Session> value) : session(std::move(value)), id(jni::add(session)) { }
    ~Page() override {
        jni::remove(id);
        session->close();
    }
    [[nodiscard]] std::int64_t number() const noexcept {
        return id;
    }
};

class JniScene final : public ScenePort {
    jobject view;  // the WebFrontView of the scene

public:
    JniScene(JNIEnv* current, jobject page) : view(current->NewGlobalRef(page)) { }
    ~JniScene() override {
        try {
            jni::env()->DeleteGlobalRef(view);
        } catch (...) {
            // The thread cannot be attached to the JVM any more: the process is ending.
        }
    }
    void acquire(void* window) override {
        ANativeWindow_acquire(static_cast<ANativeWindow*>(window));
    }
    void release(void* window) override {
        ANativeWindow_release(static_cast<ANativeWindow*>(window));
    }
    std::unique_ptr<graphics::MountedView> mountPage(const std::string& url, const ViewOptions& options) override {
        const auto host    = std::make_shared<jni::JniHost>(jni::env(), view);
        const auto session = std::make_shared<::webfront::frontend::detail::android::Session>(host, url, options);
        auto       page    = std::make_unique<Page>(session);
        host->begin(page->number(),
                    session->portName(),
                    session->documentStartScript(),
                    session->binaryDocumentStartScript(),
                    options.contentPolicy.devToolsEnabled);
        session->load();
        return page;
    }
    void note(const std::string& line) override {
        __android_log_write(ANDROID_LOG_WARN, "WebFront", line.c_str());
    }
};

namespace natives {

inline void surface(JNIEnv* current,
                    jclass,
                    jlong    id,
                    jobject  given,
                    jint     width,
                    jint     height,
                    jfloat   density,
                    jfloat   refreshHz,
                    jint     left,
                    jint     top,
                    jint     right,
                    jint     bottom,
                    jboolean shown) {
    jni::natives::guarded<int>(0, [&] {
        const auto scene = find(id);
        if (!scene)
            return 0;
        const std::unique_ptr<ANativeWindow, void (*)(ANativeWindow*)> window{ANativeWindow_fromSurface(current, given), [](ANativeWindow* held) {
                                                                                  if (held)
                                                                                      ANativeWindow_release(held);
                                                                              }};
        scene->surfaceShown(window.get(),
                            {
                                .width     = width,
                                .height    = height,
                                .density   = density,
                                .refreshHz = refreshHz,
                                .covered   = {.top = double(top), .left = double(left), .bottom = double(bottom), .right = double(right)},
                                .visible   = shown == JNI_TRUE
        });
        return 0;
    });
}
inline void surfaceDestroyed(JNIEnv*, jclass, jlong id) {
    jni::natives::guarded<int>(0, [&] {
        if (const auto scene = find(id))
            scene->surfaceDestroyed();
        return 0;
    });
}
inline void visible(JNIEnv*, jclass, jlong id, jboolean now) {
    jni::natives::guarded<int>(0, [&] {
        if (const auto scene = find(id))
            now ? scene->started() : scene->stopped();
        return 0;
    });
}
inline void destroyed(JNIEnv*, jclass, jlong id, jboolean finishing) {
    jni::natives::guarded<int>(0, [&] {
        if (const auto scene = find(id))
            scene->destroyed(finishing == JNI_TRUE);
        scenes.erase(id);
        return 0;
    });
}
inline void turn(JNIEnv*, jclass) {
    jni::natives::guarded<int>(0, [] {
        loop.drain();
        return 0;
    });
}

}  // namespace natives

/// Records the class of the scenes, gives it its natives and attaches the loop to the main looper, once in the process.
inline void prepare(JNIEnv* current, jobject scene) {
    if (sceneClass)
        return;
    jni::Local<jclass>    cls(current, current->GetObjectClass(scene));
    const JNINativeMethod methods[] = {
        {         "nativeSurface", "(JLandroid/view/Surface;IIFFIIIIZ)V",          reinterpret_cast<void*>(natives::surface)},
        {"nativeSurfaceDestroyed",                                "(J)V", reinterpret_cast<void*>(natives::surfaceDestroyed)},
        {         "nativeVisible",                               "(JZ)V",          reinterpret_cast<void*>(natives::visible)},
        {       "nativeDestroyed",                               "(JZ)V",        reinterpret_cast<void*>(natives::destroyed)},
        {            "nativeTurn",                                 "()V",             reinterpret_cast<void*>(natives::turn)},
    };
    const auto wake = current->GetStaticMethodID(cls.get(), "wake", "()V");
    if (!wake || current->RegisterNatives(cls.get(), methods, sizeof methods / sizeof methods[0]) != JNI_OK) {
        jni::clearPending(current);
        throw std::runtime_error("AndroidSurface: the view is not an org.webfront.android.WebFrontScene of this version");
    }
    sceneClass = static_cast<jclass>(current->NewGlobalRef(cls.get()));
    loop.attach([wake] {
        JNIEnv* thread = jni::env();
        thread->CallStaticVoidMethod(sceneClass, wake);
        jni::clearPending(thread);
    });
}

}  // namespace detail

/// @brief The interface loop of the scenes: the main looper, for the life of the process. It outlives every activity, so a session attached to it
/// survives the recreation of its own. Attached by the first `attachScene()`.
[[nodiscard]] inline UIExecutor mainLoop() {
    return detail::loop.executor();
}

/**
 * @brief Gives a scene of the activity to the application, on the main thread.
 *
 * `environment` is the `JNIEnv*` of the calling thread and `view` the `org.webfront.android.WebFrontScene`. The scene follows the activity:
 * keep it until `ended()`, then attach the one of the next activity. Throws std::exception when the view is not one of this version.
 */
[[nodiscard]] inline std::shared_ptr<Scene> attachScene(void* environment, void* view, Options options) {
    namespace jni              = detail::jni;
    auto*              current = static_cast<JNIEnv*>(environment);
    const auto         scene   = static_cast<jobject>(view);
    jni::Local<jclass> cls(current, current->GetObjectClass(scene));
    const auto         pageOf = current->GetMethodID(cls.get(), "page", "()Lorg/webfront/android/WebFrontView;");
    const auto         begin  = current->GetMethodID(cls.get(), "begin", "(JZ)V");
    if (!pageOf || !begin) {
        jni::clearPending(current);
        throw std::runtime_error("AndroidSurface: the view is not an org.webfront.android.WebFrontScene of this version");
    }
    jni::Local<jobject> page(current, current->CallObjectMethod(scene, pageOf));
    if (jni::clearPending(current) || !page.get())
        throw std::runtime_error("AndroidSurface: the scene has no WebFrontView");
    jni::registerNatives(current, page.get());
    if (!jni::JniHost(current, page.get()).onInterfaceThread())
        throw std::logic_error("AndroidSurface: call attachScene() on the main thread");
    detail::prepare(current, scene);
    const bool over    = options.layout == Layout::over;
    auto       made    = std::make_shared<Scene>(std::make_shared<detail::JniScene>(current, page.get()), std::move(options));
    const auto id      = ++detail::lastScene;
    detail::scenes[id] = made;
    current->CallVoidMethod(scene, begin, static_cast<jlong>(id), static_cast<jboolean>(over));
    if (jni::clearPending(current)) {
        detail::scenes.erase(id);
        throw std::runtime_error("AndroidSurface: the scene refused to begin (see the log)");
    }
    return made;
}

}  // namespace webfront::frontend::androidsurface

#endif  // defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID
