// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/web
// Role: The loss of a view's web process while an agent's script runs: it is told, the script fails, the view comes back and runs the next one (#994).
// Thread: ui-loop | Alloc: unrestricted
// LLM: one provokeLoss per engine (WKWebView, WebKitGTK, WebView2, CEF), the rest is common

#include "CodeEngineApp.hpp"
#include <webfront/mcp/Application.hpp>
#include <webfront/mcp/CodeTools.hpp>

#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__)
    #include <csignal>

    #include <objc/message.h>
#elif defined(_WIN32)
    #include <cstdlib>
    #include <filesystem>
    #include <fstream>
#endif

namespace web_process_loss {

namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;
using namespace std::chrono_literals;

/// What the application was told, and what it answers.
struct Losses {
    static Losses& instance() {
        static Losses losses;
        return losses;
    }
    std::mutex               mutex;
    std::vector<std::string> reasons;
    bool                     reload = true;
};

struct Recovering {
    static webfront::frontend::ViewOptions get() {
        webfront::frontend::ViewOptions options;
        options.discreet = webfront::testdriver::discreetWindows();
#if defined(_WIN32)
        options.startupTimeout = webfront::testdriver::webView2StartDelay;
#endif
        options.webProcessLost = [](std::string_view reason) {
            auto&                  losses = Losses::instance();
            const std::scoped_lock lock{losses.mutex};
            losses.reasons.emplace_back(reason);
            return losses.reload ? webfront::frontend::WebProcessRecovery::reload : webfront::frontend::WebProcessRecovery::fail;
        };
        return options;
    }
};

#if defined(WEBFRONT_EMBED_CEF)
using Frontend = webfront::frontend::CEFFrontendWithOptions<Recovering>;

/// Crashes the render process, on the interface thread.
void provokeLoss(const webfront::frontend::NativeWindowHandle& window) {
    static_cast<CefBrowser*>(window.pointer)->GetHost()->ExecuteDevToolsMethod(0, "Page.crash", nullptr);
}
#elif defined(__APPLE__)
using Frontend = webfront::frontend::WKWebViewFrontendWithOptions<Recovering>;

/// Kills the view's web content process, on the interface thread.
void provokeLoss(const webfront::frontend::NativeWindowHandle& window) {
    const auto send = []<typename Result>(void* receiver, const char* selector, Result*) {
        return reinterpret_cast<Result (*)(void*, SEL)>(objc_msgSend)(receiver, sel_registerName(selector));
    };
    void*       view    = send(window.pointer, "contentView", static_cast<void**>(nullptr));
    const pid_t process = send(view, "_webProcessIdentifier", static_cast<pid_t*>(nullptr));
    if (process > 0)
        kill(process, SIGKILL);
}
#elif defined(_WIN32)
using Frontend = webfront::frontend::WebView2FrontendWithOptions<Recovering>;

/// Kills the renderers of this process's WebView2 (the processes `--type=renderer` of its browser process): the network and GPU
/// processes stay, since WebView2 restarts those only after a while and a page loaded meanwhile would fail. The command lines
/// come from the system's CIM, which can read the sandboxed processes that this process cannot open.
///
/// One after the other, the latest first, each until it is really gone (#1115). Windows ends a process on its own threads: one of
/// the lowest priority, as the renderer of a covered window is, took more than twenty seconds to die on a busy machine. And a page loaded
/// again while the process of the scripts was still dying made its first frame in that process: 13 times out of 36, that script never ran.
void provokeLoss(const webfront::frontend::NativeWindowHandle&) {
    const auto script = std::filesystem::temp_directory_path() / ("webfront-kill-renderers-" + std::to_string(GetCurrentProcessId()) + ".ps1");
    {
        std::ofstream out(script);
        out << "$all = Get-CimInstance Win32_Process -Filter \"Name = 'msedgewebview2.exe'\"\n"
            << "$browsers = $all | Where-Object { $_.ParentProcessId -eq " << GetCurrentProcessId() << " } | ForEach-Object { $_.ProcessId }\n"
            << "$renderers = $all | Where-Object { $browsers -contains $_.ParentProcessId -and $_.CommandLine -match '--type=renderer' }\n"
            << "if (-not $renderers) { exit 1 }\n"
            << "foreach ($renderer in $renderers | Sort-Object CreationDate -Descending) {\n"
            << "  $process = Get-Process -Id $renderer.ProcessId -ErrorAction SilentlyContinue\n"
            << "  if (-not $process) { continue }\n"  // it ended with the page that held it
            << "  Stop-Process -InputObject $process -Force -ErrorAction SilentlyContinue\n"
            << "  $process.WaitForExit()\n"
            << "}\n"
            << "exit 0\n";
    }
    const std::string command = "powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" + script.string() + "\"";
    const int         status  = std::system(command.c_str());
    std::error_code   ignored;
    std::filesystem::remove(script, ignored);
    if (status != 0)
        throw std::runtime_error("the renderers could not be killed");
}
#else
using Frontend = webfront::frontend::WebKitGTKFrontendWithOptions<Recovering>;

void provokeLoss(const webfront::frontend::NativeWindowHandle& window) {
    void*      web   = dlopen("libwebkitgtk-6.0.so.4", RTLD_NOW | RTLD_NOLOAD);
    const auto type  = reinterpret_cast<std::uintptr_t (*)()>(dlsym(web, "webkit_web_view_get_type"))();
    const auto first = reinterpret_cast<void* (*)(void*)>(dlsym(web, "gtk_widget_get_first_child"));
    const auto next  = reinterpret_cast<void* (*)(void*)>(dlsym(web, "gtk_widget_get_next_sibling"));
    const auto isA   = reinterpret_cast<int (*)(void*, std::uintptr_t)>(dlsym(web, "g_type_check_instance_is_a"));
    // The view is somewhere below the window: the window may wrap it in its menu bar.
    const std::function<void*(void*)> find = [&](void* widget) -> void* {
        if (isA(widget, type))
            return widget;
        for (void* child = first(widget); child; child = next(child))
            if (void* found = find(child))
                return found;
        return nullptr;
    };
    if (void* view = find(window.pointer))
        reinterpret_cast<void (*)(void*)>(dlsym(web, "webkit_web_view_terminate_web_process"))(view);
}
#endif

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS>, Frontend>;
using UI  = App::UI;

/// From any thread while the window's loop runs.
void loseWebProcess() {
    webfront::frontend::invokeOnUIThread(Frontend::uiExecutor(), [] {
        provokeLoss(Frontend::nativeWindow().get().value());
    });
}

webfront::Task invoke(std::function<void()> work) {
    work();
    co_return;
}

/// The pages of the application, in the order they connected.
struct Pages {
    std::mutex              mutex;
    std::condition_variable arrived;
    std::vector<UI>         pages;
    void                    add(UI ui) {
        {
            const std::scoped_lock lock{mutex};
            pages.push_back(std::move(ui));
        }
        arrived.notify_all();
    }
    std::optional<UI> at(std::size_t index) {
        std::unique_lock lock{mutex};
        if (!arrived.wait_for(lock, 30s, [&] {
                return pages.size() > index;
            }))
            return std::nullopt;
        return pages[index];
    }
};

int run() {
    std::cout << std::unitbuf;
    std::vector<std::string> failures;
    const auto               expect = [&](bool condition, const std::string& what) {
        std::cout << (condition ? "ok: " : "FAILED: ") << what << '\n';
        if (!condition)
            failures.push_back(what);
    };
    Pages        pages;
    App          app{webfront::WebFrontConfig{.port = "0"}};
    auto         tools   = code::CodeTools<App>::enable(app);
    auto         service = mcp::serve(app, {.name = "loss", .offerTool = tools->offer()});
    std::jthread worker;
    tools->attach(*service);
    auto& relay = tools->scripts().views();

    const auto start = [&](const UI& view, std::string script) {
        auto ended = std::make_shared<std::promise<code::Outcome>>();
        auto wait  = ended->get_future();
        app.spawn(invoke([&, view, script = std::move(script), ended] {
            static_cast<void>(code::Execution::start(service->shared(),
                                                     relay.engine(view),
                                                     {
                                                         .script  = script,
                                                         .reach   = code::Reach::run,
                                                         .limits  = {},
                                                         .context = mcp::Call{.tool = "code_run", .session = 1, .client = "test", .visibility = {}}
            },
                                                     [ended](code::Outcome outcome) {
                                                         ended->set_value(std::move(outcome));
                                                     }));
        }));
        return wait;
    };

    app.onUIStarted([&](UI ui) {
        pages.add(std::move(ui));
        if (worker.joinable())
            return;
        worker = std::jthread([&] {
            try {
                const auto first  = pages.at(0);
                auto       before = start(*first, "return 1 + 1;");
                expect(before.wait_for(30s) == std::future_status::ready && before.get().value == "2", "a script runs before the loss");

                auto running = start(*first, "await new Promise(() => { });");
                std::this_thread::sleep_for(500ms);
                loseWebProcess();
                const bool ended = running.wait_for(20s) == std::future_status::ready;
                expect(ended, "the running script ends when the web process is lost (scripts still awaited: " + std::to_string(relay.running()) + ")");
                if (ended) {
                    const auto outcome = running.get();
                    expect(outcome.code == code::codes::viewLost, "it fails as a lost view: " + outcome.code + " " + outcome.message);
                }

                const auto second = pages.at(1);
                expect(second.has_value(), "the page is loaded again and connects");
                if (second) {
                    expect(second->isEmbeddedView(), "the new page proves it is the application's view");
                    auto next = start(*second, "return 2 + 3;");
                    expect(next.wait_for(30s) == std::future_status::ready && next.get().value == "5", "the next script runs in the new page");
                }
                {
                    auto&                  losses = Losses::instance();
                    const std::scoped_lock lock{losses.mutex};
                    expect(losses.reasons.size() == 1 && !losses.reasons.front().empty(), "the application was told why, once");
                    losses.reload = false;
                }
                // Without a reload, the window ends and show() says why.
                loseWebProcess();
            } catch (const std::exception& error) {
                failures.push_back(error.what());
                std::cout << "FAILED: " << error.what() << '\n';
                app.requestClose();
            }
        });
    });
    std::string ending;
    try {
        app.show();
    } catch (const std::exception& error) {
        ending = error.what();
    }
    worker = {};
    expect(ending.find("process") != std::string::npos, "a loss the application does not recover ends show(): " + ending);
    return failures.empty() ? 0 : 1;
}

}  // namespace web_process_loss

int runWebProcessLoss() {
    try {
        return web_process_loss::run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
