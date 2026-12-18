// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/mobile
// Role: A real iOS application that loses its web content process, goes to the background and comes back, and reports what C++ saw (ADR-004, ADR-006).
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the simulator (RunUIKitLifecycle.sh); the process is killed with the private _webProcessIdentifier, as test/web/WebProcessLossTest.cpp does on
// macOS

#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <csignal>
#include <cstdlib>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <dispatch/dispatch.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

using Frontend = webfront::frontend::UIKitWKWebViewFrontend;
using App      = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, Frontend>;
using namespace std::chrono_literals;

namespace objc = webfront::frontend::detail::objc;

std::unique_ptr<App>     application;
std::mutex               mutex;
std::stringstream        report;
std::string              resultFile;
int                      hellos = 0;
std::vector<std::string> lifecycle;
std::jthread             runner;

int hellosNow() {
    const std::scoped_lock lock{mutex};
    return hellos;
}

void note(const std::string& name, const std::string& value) {
    const std::scoped_lock lock{mutex};
    report << name << '=' << value << ';';
    std::ofstream(resultFile + ".partial") << report.str();  // what was seen so far, when the scenario stalls
}

void finish() {
    std::ofstream(resultFile) << report.str();
    _exit(0);
}

void postNotification(const char* name) {
    objc::Object notification(objc::text(name));
    objc::send<void>(objc::send(objc::type("NSNotificationCenter"), "defaultCenter"),
                     "postNotificationName:object:",
                     notification.get(),
                     static_cast<id>(nullptr));
}

/// Kills the web content process of the first view, from the main thread.
void killWebProcess() {
    const auto window = Frontend::nativeWindow().get();
    if (!window)
        return;
    const pid_t process = objc::send<int>(static_cast<id>(window->pointer), "_webProcessIdentifier");
    if (process > 0)
        kill(process, SIGKILL);
}

template <typename Work>
void onMain(Work work) {
    auto* boxed = new std::function<void()>(std::move(work));
    dispatch_async_f(
        dispatch_get_main_queue(),
        boxed,
        +[](void* context) {
            std::unique_ptr<std::function<void()>> task(static_cast<std::function<void()>*>(context));
            (*task)();
        });
}

void scenario() {
    const auto waitFor = [](auto condition) {
        for (int attempt = 0; attempt < 300; ++attempt) {
            {
                const std::scoped_lock lock{mutex};
                if (condition())
                    return true;
            }
            std::this_thread::sleep_for(100ms);
        }
        return false;
    };
    note("first",
         waitFor([] {
             return hellos >= 1;
         })
             ? "connected"
             : "timeout");
    // A call of C++ to the page that the page never answers.
    std::future<int> pending;
    application->forEachUI([&](App::UI ui) {
        pending = ui.jsFunction<int>("neverAnswers")();
    });
    std::this_thread::sleep_for(300ms);

    onMain(killWebProcess);
    note("pendingFailed", pending.wait_for(20s) == std::future_status::ready ? "true" : "timeout");
    try {
        static_cast<void>(pending.get());
        note("pendingOutcome", "answered");
    } catch (const std::exception&) {
        note("pendingOutcome", "failed-as-lost");
    }
    note("reloaded",
         waitFor([] {
             return hellos >= 2;
         })
             ? "second-ui"
             : "timeout");
    note("hellos", std::to_string(hellosNow()));
    // The page is a new UI and answers; the application sees one connection.
    int answered = 0;
    application->forEachUI([&](App::UI ui) {
        answered = ui.jsFunction<int>("echoLoad")(41).get() + 1;
    });
    note("newUiAnswers", std::to_string(answered));

    // The system sends the application to the background and brings it back (the notifications are the system's own, posted by the test).
    onMain([] {
        postNotification("UIApplicationDidEnterBackgroundNotification");
    });
    std::this_thread::sleep_for(300ms);
    onMain([] {
        postNotification("UIApplicationDidReceiveMemoryWarningNotification");
    });
    std::this_thread::sleep_for(300ms);
    onMain([] {
        postNotification("UIApplicationWillEnterForegroundNotification");
    });
    std::this_thread::sleep_for(300ms);
    std::string joined;
    {
        const std::scoped_lock lock{mutex};
        for (const auto& event : lifecycle)
            joined += event + ",";
    }
    note("events", joined);
    application->forEachUI([&](App::UI ui) {
        answered = ui.jsFunction<int>("echoLoad")(1).get();
    });
    note("afterResume", std::to_string(answered));
    note("hellosAfterResume", std::to_string(hellosNow()));
    onMain(finish);
}

void start(void* viewController) {
    const char* output = std::getenv("WEBFRONT_TEST_OUT");
    resultFile         = std::string(output ? output : "/tmp") + "/uikit-lifecycle.txt";
    webfront::frontend::ViewOptions options;
    options.webProcessLost = [](std::string_view reason) {
        note("lost", std::string(reason));
        return webfront::frontend::WebProcessRecovery::reload;
    };
    Frontend::setDefaultOptions(options);
    Frontend::observeLifecycle([](webfront::frontend::Lifecycle event) {
        static constexpr const char* names[] = {"background", "foreground", "memory", "terminating"};
        const std::scoped_lock       lock{mutex};
        lifecycle.emplace_back(names[static_cast<int>(event)]);
    });
    objc::Object pool(objc::send(objc::type("NSAutoreleasePool"), "new"));
    const auto   resources = objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath"));
    application            = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = resources, .directView = true, .listen = false});
    application->cppFunction("hello", [] {
        const std::scoped_lock lock{mutex};
        ++hellos;
    });
    Frontend::attachTo(viewController);
    application->show("uikit-lifecycle.html");
    runner = std::jthread(scenario);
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
