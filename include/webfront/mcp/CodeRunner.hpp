// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — mcp
// Role: Chooses the view that runs an agent's script, from the proof of view, and starts the script there or refuses it at once (ADR-032, #949).
// Thread: thread-safe | Alloc: unrestricted
// LLM: security sensitive; the view is chosen by the application's proof, never by what a page declares

// The script needs a web view of the application: the visible window when there is one, else a view the application opened
// hidden. There is no other engine, so without one the script is refused at once, with a stable code and a reason a model can
// read. A view counts only if it carries the proof of the application's own launch (UI::isEmbeddedView): a page opened in
// the system browser, which claims whatever it likes, never runs a script.
//
// Opening a hidden view is a business of the frontend, with its own thread constraint (the main thread of WKWebView and
// WebView2, which the application's loop owns), so the application gives the way (`Options::openHidden`) and this header
// waits for the proof it expects, at a deadline that does not depend on the page's timers.

#pragma once

#include "CodeView.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace webfront::mcp::code {

/// What to tell a model that asked for a script and gets no view.
inline constexpr std::string_view noViewMessage =
    "No web view can run a script: the application has no window and no hidden view. Nothing was executed; call the tools directly.";

/// The refusal of a script that has no view: the execution that never started.
[[nodiscard]] inline Outcome noView(std::string_view reason = noViewMessage) {
    Outcome outcome;
    outcome.code    = std::string(codes::noView);
    outcome.message = std::string(reason);
    return outcome;
}

template <typename App>
class ScriptRunner {
public:
    using UI = typename App::UI;

    struct Options {
        /// Whether the application opened this view hidden. A visible window is chosen first.
        std::function<bool(const UI&)> hidden{};
        /// Opens a hidden view, when the application has none: it runs a frontend in the way that frontend needs (WKWebView
        /// and WebView2 can keep a window hidden; WebKitGTK and CEF have no hidden mode, see docs/PROJECT_STATUS.md). It is
        /// called from any thread, at most once at a time, and must not block. Empty: an application without a view refuses.
        std::function<void()> openHidden{};
        /// How long to wait for the proof of the view that `openHidden` asks for.
        std::chrono::milliseconds openDelay{10'000};
        /// Options of the relay of the views.
        typename ViewRelay<App>::Options relay{};
    };

    /// Installs the relay of the views on `app`.
    /// @throws std::logic_error when the application already relays the scripts of an agent
    ScriptRunner(App& application, std::shared_ptr<webfront::mcp::detail::Host> service, Options options = {})
        : app(application), host(std::move(service)), settings(std::move(options)), relay(ViewRelay<App>::install(application, settings.relay)) {}

    ScriptRunner(const ScriptRunner&)            = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    /// The view that would run a script now: a visible window with the proof of the application's launch, else a hidden one.
    [[nodiscard]] std::optional<UI> pick() {
        std::optional<UI> visible, hidden;
        app.forEachUI([&](UI candidate) {
            if (!candidate.isEmbeddedView())
                return;  // the proof is the only identity: a page of the system browser has none
            if (settings.hidden && settings.hidden(candidate))
                hidden = hidden.value_or(candidate);
            else
                visible = visible.value_or(candidate);
        });
        return visible ? visible : hidden;
    }

    /// Runs `request.script` in the view `pick()` gives. Never blocks. Without a view, the application's `openHidden` is
    /// asked for one and awaited for `openDelay`; without it, or when none comes, `done` is told at once, or then, with
    /// `codes::noView`. Whether `done` runs before `run` returns depends on whether a view was there.
    void run(Execution::Request request, Execution::Done done) {
        if (const auto view = pick()) {
            static_cast<void>(Execution::start(host, relay->engine(*view), std::move(request), std::move(done)));
            return;
        }
        if (!settings.openHidden) {
            done(noView());
            return;
        }
        waiting.fetch_add(1);
        app.spawn(await(std::move(request), std::move(done)));
    }

    /// The scripts that wait for a hidden view to open, for the tests.
    [[nodiscard]] std::size_t waitingForView() const noexcept {
        return waiting.load();
    }
    [[nodiscard]] ViewRelay<App>& views() noexcept {
        return *relay;
    }

private:
    Task await(Execution::Request request, Execution::Done done) {
        struct Waiting {
            std::atomic<std::size_t>& count;
            ~Waiting() {
                count.fetch_sub(1);
            }
        } leaving{waiting};
        if (!opening.exchange(true)) {
            try {
                settings.openHidden();
            } catch (const std::exception& error) {
                opening = false;
                done(noView(std::string("The application could not open a hidden view: ") + error.what()));
                co_return;
            }
        }
        const auto deadline = std::chrono::steady_clock::now() + settings.openDelay;
        for (;;) {
            if (const auto view = pick()) {
                opening = false;
                static_cast<void>(Execution::start(host, relay->engine(*view), std::move(request), std::move(done)));
                co_return;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                opening = false;
                done(noView("The hidden view the application was asked to open did not appear within " + std::to_string(settings.openDelay.count())
                            + " ms. Nothing was executed; call the tools directly."));
                co_return;
            }
            co_await app.resumeAfter(std::chrono::milliseconds{25});
        }
    }

    App&                                         app;
    std::shared_ptr<webfront::mcp::detail::Host> host;
    Options                                      settings;
    std::shared_ptr<ViewRelay<App>>              relay;
    std::atomic<std::size_t>                     waiting{0};
    std::atomic<bool>                            opening{false};
};

}  // namespace webfront::mcp::code
