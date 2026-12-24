// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — tests/mobile
// Role: A real Android application that loses its render process, is recreated and loses its process, and reports what C++ saw
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the emulator (RunAndroidLifecycle.sh drives it); each phase waits for the action the script makes from outside

#include <webfront/frontend/AndroidWebView.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <jni.h>

namespace {

using Frontend = webfront::frontend::AndroidWebViewFrontend;
using App      = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, Frontend>;
using namespace std::chrono_literals;

std::unique_ptr<App>     application;  // kept across the recreations of the activity: the process, and so the application, is the same
std::mutex               mutex;
std::stringstream        report;
std::string              resultFile;
int                      hellos = 0;
std::atomic<int>         counter{0};  // the application's own state, which the activity saves and gives back after the process died
bool                     restoredRun = false;
std::vector<std::string> appIds;
std::vector<std::string> events;
std::jthread             runner;

std::string textOf(JNIEnv* env, jstring text) {
    const char*       chars = env->GetStringUTFChars(text, nullptr);
    const std::string copy  = chars;
    env->ReleaseStringUTFChars(text, chars);
    return copy;
}

void note(const std::string& name, const std::string& value) {
    const std::scoped_lock lock{mutex};
    report << name << '=' << value << ';';
    std::ofstream(resultFile + ".partial") << report.str();  // what the script waits for, and what was seen when the scenario stalls
}

bool waitFor(auto condition, int seconds = 90) {
    for (int attempt = 0; attempt < seconds * 10; ++attempt) {
        {
            const std::scoped_lock lock{mutex};
            if (condition())
                return true;
        }
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

std::string joinedEvents() {
    const std::scoped_lock lock{mutex};
    std::string            joined;
    for (const auto& event : events)
        joined += event + ",";
    return joined;
}

std::size_t uiCount() {
    std::size_t count = 0;
    application->forEachUI([&](App::UI) {
        ++count;
    });
    return count;
}

/// A call of C++ to the page that the page never answers, made on the page that is there now.
std::future<int> pendingCall() {
    std::future<int> pending;
    application->forEachUI([&](App::UI ui) {
        pending = ui.jsFunction<int>("neverAnswers")();
    });
    return pending;
}

std::string outcome(std::future<int>& pending) {
    if (pending.wait_for(60s) != std::future_status::ready)
        return "timeout";
    try {
        static_cast<void>(pending.get());
        return "answered";
    } catch (const std::exception&) {
        return "failed-as-lost";
    }
}

void finish() {
    std::ofstream(resultFile) << report.str();
}

/// The first process: the script makes each action when it reads `<phase>=waiting`.
void scenario() {
    note("first",
         waitFor([] {
             return hellos >= 1;
         })
             ? "connected"
             : "timeout");
    counter                   = 11;  // what the application holds when the system ends its process
    const std::string firstId = [] {
        const std::scoped_lock lock{mutex};
        return appIds.empty() ? std::string{} : appIds.front();
    }();

    // A. The render process ends: the call in flight fails as a lost connection, the page loads again as a new UI in a new view.
    auto pending = pendingCall();
    note("A", "waiting");
    note("renderLostCall", outcome(pending));
    note("renderReloaded",
         waitFor([] {
             return hellos >= 2;
         })
             ? "second-ui"
             : "timeout");
    int answered = 0;
    application->forEachUI([&](App::UI ui) {
        answered = ui.jsFunction<int>("echoLoad")(41).get() + 1;
    });
    note("renderNewUiAnswers", std::to_string(answered));
    note("renderUis", std::to_string(uiCount()));

    // B. Background, memory and foreground: nothing disconnects, nothing is created again.
    note("B", "waiting");
    note("events",
         waitFor([] {
             const auto at = [](const std::string& name, std::size_t from) {
                 for (std::size_t index = from; index < events.size(); ++index)
                     if (events[index] == name)
                         return index + 1;
                 return std::size_t{0};
             };
             const auto stopped = at("background", 0);
             const auto warned  = stopped ? at("memory", stopped) : 0;
             return warned && at("foreground", warned);
         })
             ? joinedEvents()
             : "timeout:" + joinedEvents());
    application->forEachUI([&](App::UI ui) {
        answered = ui.jsFunction<int>("echoLoad")(1).get();
    });
    note("afterResume", std::to_string(answered));
    note("hellosAfterResume", std::to_string([] {
             const std::scoped_lock lock{mutex};
             return hellos;
         }()));
    note("resumeUis", std::to_string(uiCount()));

    // C. The activity is recreated (a rotation): the call in flight fails as a lost connection and the new activity's view shows a new UI.
    auto pendingRotation = pendingCall();
    note("C", "waiting");
    note("rotationCall", outcome(pendingRotation));
    note("recreated",
         waitFor([] {
             return hellos >= 3;
         })
             ? "third-ui"
             : "timeout");
    note("rotationUis", std::to_string(uiCount()));
    note("destroyedTold", joinedEvents().find("destroyed") != std::string::npos ? "true" : "false");
    const bool sameId = [&] {
        const std::scoped_lock lock{mutex};
        return appIds.size() >= 3 && appIds.back() == firstId;
    }();
    note("sameAppId", sameId ? "true" : "false");
    application->forEachUI([&](App::UI ui) {
        answered = ui.jsFunction<int>("echoLoad")(5).get();
    });
    note("afterRotation", std::to_string(answered));
    note("counter", std::to_string(counter.load()));
    note("D", "waiting");
    finish();
}

void start(JNIEnv* env, jobject view, const std::string& root, const std::string& directory, int restored) {
    if (!application) {
        restoredRun = restored >= 0;
        resultFile  = directory + (restoredRun ? "/lifecycle-restored.txt" : "/lifecycle.txt");
        if (restoredRun)
            counter = restored;
        webfront::frontend::ViewOptions options;
        options.webProcessLost = [](std::string_view reason) {
            note("lost", std::string(reason));
            return webfront::frontend::WebProcessRecovery::reload;
        };
        Frontend::setDefaultOptions(options);
        Frontend::observeLifecycle([](webfront::frontend::AndroidLifecycle event) {
            static constexpr const char* names[] = {"background", "foreground", "memory", "destroyed"};
            const std::scoped_lock       lock{mutex};
            events.emplace_back(names[static_cast<int>(event)]);
        });
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = root, .directView = true, .listen = false});
        application->cppFunction("hello", [](std::string appId) {
            {
                const std::scoped_lock lock{mutex};
                ++hellos;
                appIds.push_back(std::move(appId));
            }
            if (restoredRun)
                note("pageGot", std::to_string(counter.load()));
            return counter.load();
        });
        Frontend::attachTo(env, view);
        application->show("lifecycle.html");
        if (restoredRun)
            runner = std::jthread([] {
                note("restoredCounter", std::to_string(counter.load()));
                note("restoredUi",
                     waitFor([] {
                         return hellos >= 1;
                     })
                         ? "connected"
                         : "timeout");
                finish();
            });
        else
            runner = std::jthread(scenario);
        return;
    }
    // The next activity of the same process: its own view, a new page.
    Frontend::attachTo(env, view);
    application->show("lifecycle.html");
}

}  // namespace

extern "C" {

JNIEXPORT void JNICALL
Java_org_webfront_directview_LifecycleActivity_start(JNIEnv* env, jobject, jobject view, jstring root, jstring directory, jint restored) {
    try {
        start(env, view, textOf(env, root), textOf(env, directory), restored);
    } catch (const std::exception& error) {
        std::ofstream(textOf(env, directory) + "/lifecycle-error.txt") << error.what();
    }
}

JNIEXPORT jint JNICALL Java_org_webfront_directview_LifecycleActivity_counter(JNIEnv*, jobject) {
    return application ? counter.load() : -1;
}

}  // extern "C"
