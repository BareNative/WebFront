// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/mobile
// Role: A Vulkan engine that draws in the surface of an activity through its losses, the background and the recreation, with a page over it
// Thread: worker-safe | Alloc: unrestricted
// LLM: test application of AndroidSurface.hpp; the engine is the one of examples/native-rendering (SCENE_SOURCES); RunAndroidScene.sh drives it and reads
// scene.txt, one line of name=value; at each change

#include <native-rendering/VulkanSceneEngine.hpp>
#include <webfront/frontend/AndroidSurface.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <jni.h>

namespace {

namespace graphics = webfront::graphics;
namespace surface  = webfront::frontend::androidsurface;
using App          = webfront::
    BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, webfront::frontend::ServerOnlyFrontend>;
using namespace std::chrono_literals;

/// What outlives an activity: the application, its engine and the session. The process is the same after a rotation.
struct Host {
    explicit Host(std::string root) : app(webfront::WebFrontConfig{.port = "0", .documentRoot = std::move(root), .directView = true, .listen = false}) { }

    App                              app;
    nativerender::VulkanSceneEngine  engine;
    std::string                      noEngine;
    std::shared_ptr<surface::Scene>  scene;
    std::optional<graphics::Session> session;
    std::string                      file;
    std::atomic<bool>                still{false};
    std::atomic<int>                 hellos{0};
    std::atomic<int>                 touches{0};
    std::atomic<int>                 mounts{0};
    std::atomic<int>                 states{0};  ///< Notifications of the session: a resumption tells each change once.
    std::atomic<int>                 proven{0};
    std::atomic<std::uint64_t>       late{0};    ///< Frames given to a surface that was not presentable when it was borrowed.
    std::mutex                       writing;
    std::string                      expected;   ///< Pixels of the still scene, to compare with the screen.
    std::string                      places;     ///< Where the scene and the block of the page are on the screen.
    std::jthread                     renderer;
};
Host* host = nullptr;  // never destroyed: the process ends with it

std::string textOf(JNIEnv* env, jstring text) {
    const char*       chars = env->GetStringUTFChars(text, nullptr);
    const std::string copy  = chars;
    env->ReleaseStringUTFChars(text, chars);
    return copy;
}

const char* nameOf(graphics::SurfaceState state) {
    static constexpr const char* names[] = {"none", "available", "suspended", "detached"};
    return names[static_cast<int>(state)];
}

/// Everything the script waits for, replaced at once so that it never reads half a line.
void report(const graphics::SurfaceSnapshot& now) {
    const std::scoped_lock lock{host->writing};
    const auto             frames = host->engine.statistics();
    const auto             pixels = now.geometry ? now.geometry->pixels() : decltype(now.geometry->pixels()){};
    const std::string      next   = host->file + ".next";
    std::ofstream(next) << "state=" << nameOf(now.state) << ";shown=" << (now.presentable() ? "yes" : "no") << ";generation=" << now.generation
                        << ";size=" << pixels.width << 'x' << pixels.height << ";presented=" << frames.presented << ";failed=" << host->engine.failedFrames()
                        << ";why=" << host->engine.lastFailure() << ";swapchains=" << frames.surfaces << ";late=" << host->late << ";hellos=" << host->hellos
                        << ";touches=" << host->touches << ";proven=" << host->proven << ";mounts=" << host->mounts << ";states=" << host->states
                        << ";still=" << (host->still ? "yes" : "no") << ";expected=" << host->expected << ";" << host->places
                        << "device=" << host->engine.deviceName() << ";\n";
    std::error_code ignored;
    std::filesystem::rename(next, host->file, ignored);
}

/// Some pixels of `frame` as the engine draws it in memory: "x,y,red,green,blue" each, spread over the image.
std::string pixelsOf(const nativerender::Frame& frame) {
    const auto drawn = host->engine.renderToMemory(frame);
    if (!drawn)
        return drawn.error();
    std::string text;
    for (const auto [across, down] : {
             std::pair{2, 2},
             {8, 2},
             {5, 3},
             {2, 7},
             {8, 7},
             {5, 8}
    }) {
        const auto x = frame.ball.width * across / 10, y = frame.ball.height * down / 10;
        const auto pixel = (*drawn)[static_cast<std::size_t>(y) * static_cast<std::size_t>(frame.ball.width) + static_cast<std::size_t>(x)];
        char       one[40];
        std::snprintf(one, sizeof one, "%d,%d,%u,%u,%u ", x, y, pixel & 0xFFU, (pixel >> 8U) & 0xFFU, (pixel >> 16U) & 0xFFU);
        text += one;
    }
    return text;
}

/// The engine's thread: it draws as long as a surface can be borrowed, and never learns of activities.
void render(const std::stop_token& stop) {
    const auto           lent     = host->session->surface();
    std::uint64_t        sequence = 0, tick = 0;
    graphics::Generation photographed = 0;
    int                  width = 0, height = 0;
    auto                 told = std::chrono::steady_clock::time_point{};
    while (!stop.stop_requested()) {
        const auto now   = lent.snapshot();
        const bool still = host->still;
        if (auto lease = lent.borrow(); lease && now.geometry && now.generation == lease->generation()) {
            const auto size  = now.geometry->pixels();
            const auto frame = nativerender::frameAt(++sequence, still ? 90 : ++tick, {}, size.width, size.height);
            if (!lent.snapshot().presentable() && lease->current())
                ++host->late;
            if (still && (photographed != lease->generation() || width != size.width || height != size.height)) {
                auto                   pixels = pixelsOf(frame);
                const std::scoped_lock lock{host->writing};
                host->expected = std::move(pixels);
                photographed   = lease->generation();
                width          = size.width;
                height         = size.height;
            } else if (!still && photographed != 0) {
                const std::scoped_lock lock{host->writing};
                host->expected.clear();
                photographed = 0;
            }
            host->engine.submitTo(frame, std::move(*lease), [] { });
        } else {
            std::this_thread::sleep_for(5ms);
        }
        if (const auto at = std::chrono::steady_clock::now(); at - told > 100ms) {
            told = at;
            report(now);
        }
    }
}

void start(JNIEnv* env, jobject view, const std::string& root, const std::string& directory, bool beside) {
    const bool first = !host;
    if (first) {
        host       = new Host(root);
        host->file = directory + "/scene.txt";
        host->app.cppFunction("hello", [](App::UI ui) {
            ++host->hellos;
            if (ui.viewId() != 0 && ui.isEmbeddedView())
                ++host->proven;
        });
        host->app.cppFunction("touched", [] {
            ++host->touches;
        });
        host->app.start();
        host->noEngine = host->engine.prepare();
        host->engine.presentAs(graphics::Presentation::nativeTarget);
    }
    const auto layout = beside ? surface::Layout::beside : surface::Layout::over;
    host->scene       = surface::attachScene(env,
                                             view,
                                             {.layout = layout, .direct = host->app.directViewAccess(), .contentPolicy = {}, .refuseSurface = host->noEngine});
    if (!first && host->session && host->session->attached()) {
        if (const auto moved = host->session->remount(host->scene); !moved)
            throw std::runtime_error(moved.error().message);
    } else {
        const auto composition = beside ? graphics::Composition::adjacentViewport : graphics::Composition::overlay;
        const auto input       = beside ? graphics::InputRouting::toolkit : graphics::InputRouting::page;
        auto session = graphics::Session::attach(surface::mainLoop(),
                                                 host->scene,
                                                 {
                                                     .capabilities = {.preferred = {composition, graphics::Presentation::nativeTarget, input}, .fallbacks = {}},
                                                     .url          = surface::pageUrl("scene.html"),
                                                     .proofs       = host->app.viewProofs(),
                                                     .listener     = [](const graphics::SurfaceSnapshot& now) {
                                                         ++host->states;
                                                         report(now);
                                                                      }
        });
        if (!session)
            throw std::runtime_error(session.error().message);
        host->renderer = {};  // that of a session that ended with its activity
        host->session  = std::move(*session);
        host->renderer = std::jthread(render);
    }
    ++host->mounts;
}

}  // namespace

extern "C" {

JNIEXPORT void JNICALL Java_org_webfront_directview_SceneActivity_start(JNIEnv* env, jclass, jobject scene, jstring root, jstring directory, jboolean beside) {
    try {
        start(env, scene, textOf(env, root), textOf(env, directory), beside == JNI_TRUE);
    } catch (const std::exception& error) {
        std::ofstream(textOf(env, directory) + "/scene.txt") << "error=" << error.what() << ";\n";
    }
}

JNIEXPORT void JNICALL Java_org_webfront_directview_SceneActivity_pause(JNIEnv*, jclass, jboolean paused, jint sceneX, jint sceneY, jint pageX, jint pageY) {
    if (!host)
        return;
    {
        const std::scoped_lock lock{host->writing};
        host->places = "at=" + std::to_string(sceneX) + "," + std::to_string(sceneY) + ";block=" + std::to_string(pageX) + "," + std::to_string(pageY) + ";";
    }
    host->still = paused == JNI_TRUE;
}

}  // extern "C"
