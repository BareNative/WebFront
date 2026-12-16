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
#include <mutex>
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

/// What the caller of a script holds to stop it, from any thread, whether it already runs or still waits for a view.
class Handle {
public:
    /// Ends the script, or keeps it from starting, as failed with `code`. It is idempotent.
    void cancel(std::string_view code = bridge_code::cancelled, std::string_view message = "The call that ran the script ended") {
        std::shared_ptr<Execution> running;
        {
            const std::scoped_lock lock{mutex};
            if (!stopped) {
                why.code    = std::string(code);
                why.message = std::string(message);
            }
            stopped = true;
            running = execution;
        }
        stopTimer();
        if (running)
            running->cancel(code, message);
    }
    /// The delay of the script is used up (`webfront.timeout`). False when no script runs yet (it still waits for a view).
    bool expire() {
        std::shared_ptr<Execution> running;
        {
            const std::scoped_lock lock{mutex};
            if (!stopped) {
                why.code    = std::string(bridge_code::timeout);
                why.message = "The script did not end within its delay; its calls may have had effects";
            }
            stopped = true;
            running = execution;
        }
        if (!running)
            return false;
        running->expire();
        return true;
    }
    [[nodiscard]] bool cancelled() const {
        const std::scoped_lock lock{mutex};
        return stopped;
    }
    /// What the owner said when it stopped the script: the outcome of a script that never started.
    [[nodiscard]] Outcome reason() const {
        const std::scoped_lock lock{mutex};
        Outcome                outcome;
        outcome.code    = why.code.empty() ? std::string(bridge_code::cancelled) : why.code;
        outcome.message = why.message.empty() ? "The call that ran the script ended; nothing was executed" : why.message;
        return outcome;
    }

    /// For the runner: the execution that now runs. Told to stop at once if the owner already did.
    void bind(std::shared_ptr<Execution> started) {
        bool    late = false;
        Outcome told;
        {
            const std::scoped_lock lock{mutex};
            execution = started;
            late      = stopped;
        }
        if (late) {
            told = reason();
            started->cancel(told.code, told.message);
        }
    }
    /// For the runner: the timer that enforces the duration, which ends with the script.
    void keepTimer(TaskHandle timer) {
        bool late = false;
        {
            const std::scoped_lock lock{mutex};
            late = timerStopped;
            if (!late)
                clock = std::move(timer);
        }
        if (late)
            timer.requestStop();
    }
    void stopTimer() {
        std::optional<TaskHandle> timer;
        {
            const std::scoped_lock lock{mutex};
            timerStopped = true;
            timer        = std::move(clock);
            clock.reset();
        }
        if (timer)
            timer->requestStop();
    }

private:
    mutable std::mutex         mutex;
    std::shared_ptr<Execution> execution;
    std::optional<TaskHandle>  clock;
    struct Why {
        std::string code, message;
    } why;
    bool stopped      = false;
    bool timerStopped = false;
};

/// Tells its owner once, whatever happens: the end of the script, a refusal, or the application that stops before the
/// request could start (the destructor tells then).
class Completion {
public:
    explicit Completion(Execution::Done done) : target(std::move(done)) { }
    Completion(const Completion&)            = delete;
    Completion& operator=(const Completion&) = delete;
    ~Completion() {
        tell(stopped());
    }
    void tell(Outcome outcome) {
        if (told.exchange(true))
            return;
        try {
            target(std::move(outcome));
        } catch (const std::exception& error) {
            log::warn("The owner of an MCP script failed to take its end: {}", error.what());
        } catch (...) {
            log::warn("The owner of an MCP script failed to take its end");
        }
    }

private:
    [[nodiscard]] static Outcome stopped() {
        Outcome outcome;
        outcome.code    = std::string(bridge_code::cancelled);
        outcome.message = "The application stopped before the script could start; nothing was executed";
        return outcome;
    }
    Execution::Done   target;
    std::atomic<bool> told{false};
};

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
        : shared(std::make_shared<Shared>(application, std::move(service), std::move(options))) { }

    ScriptRunner(const ScriptRunner&)            = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    /// The view that would run a script now: a visible window with the proof of the application's launch, else a hidden one.
    [[nodiscard]] std::optional<UI> pick() {
        return shared->pick();
    }

    /// Runs `request.script` in the view `pick()` gives. Never blocks. `done` is told once, always: of the end of the script,
    /// of a refusal (`codes::noView`, with a reason that says nothing ran), of the delay (`webfront.timeout`: the duration
    /// of `request.limits` counts from this call, a wait for a view included) or of the application that stops. `handle`
    /// stops it from outside.
    void run(Execution::Request request, Execution::Done done, std::shared_ptr<Handle> handle = {}) {
        if (!handle)
            handle = std::make_shared<Handle>();
        auto completion = std::make_shared<Completion>(std::move(done));
        if (const auto view = shared->pick()) {
            shared->begin(*view, std::move(request), completion, handle, std::chrono::steady_clock::now());
            return;
        }
        if (!shared->settings.openHidden) {
            completion->tell(noView());
            return;
        }
        shared->waiting.fetch_add(1);
        const auto spawned = shared->app.spawn(
            shared->await(shared, std::move(request), std::move(completion), std::move(handle), std::chrono::steady_clock::now()));
        static_cast<void>(spawned);  // a refusal at shutdown destroys the coroutine, and its completion tells the owner
    }

    /// The scripts that wait for a hidden view to open, for the tests.
    [[nodiscard]] std::size_t waitingForView() const noexcept {
        return shared->waiting.load();
    }
    [[nodiscard]] ViewRelay<App>& views() noexcept {
        return *shared->relay;
    }

private:
    /// What the tasks of the runner use: shared, so that a runner destroyed while a script waits leaves them what they need.
    struct Shared : std::enable_shared_from_this<Shared> {
        App&                                         app;
        std::shared_ptr<webfront::mcp::detail::Host> host;
        Options                                      settings;
        std::shared_ptr<ViewRelay<App>>              relay;
        std::atomic<std::size_t>                     waiting{0};
        std::atomic<bool>                            opening{false};

        Shared(App& application, std::shared_ptr<webfront::mcp::detail::Host> service, Options options)
            : app(application), host(std::move(service)), settings(std::move(options)), relay(ViewRelay<App>::install(application, settings.relay)) { }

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

        /// Starts the script in `view`, with the timer of its duration.
        void begin(const UI&                             view,
                   Execution::Request                    request,
                   const std::shared_ptr<Completion>&    completion,
                   const std::shared_ptr<Handle>&        handle,
                   std::chrono::steady_clock::time_point since) {
            const auto limit = request.limits.duration;
            const auto left  = limit - std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since);
            if (left <= std::chrono::milliseconds{0}) {
                // The delay was used up before a view was there to run it: nothing starts.
                Outcome outcome;
                outcome.code    = std::string(bridge_code::timeout);
                outcome.message = "The script did not start within its delay. Nothing was executed.";
                completion->tell(std::move(outcome));
                return;
            }
            auto execution = Execution::create(host, relay->engine(view), std::move(request), [completion, handle](Outcome outcome) {
                handle->stopTimer();
                completion->tell(std::move(outcome));
            });
            handle->bind(execution);  // an owner that already stopped ends it here, before the engine runs
            execution->launch();
            if (execution->ended())
                return;
            handle->keepTimer(app.spawn(timer(this->shared_from_this(), std::move(execution), left)));
        }

        /// The caller's clock: the page has none that a hidden view keeps.
        webfront::Task timer([[maybe_unused]] std::shared_ptr<Shared> keep, std::shared_ptr<Execution> execution, std::chrono::milliseconds left) {
            co_await app.resumeAfter(left);
            execution->expire();
        }

        webfront::Task await([[maybe_unused]] std::shared_ptr<Shared> keep,
                             Execution::Request                       request,
                             std::shared_ptr<Completion>              completion,
                             std::shared_ptr<Handle>                  handle,
                             std::chrono::steady_clock::time_point    since) {
            // The wait ends, and the next request may ask for a view again, before the owner is told: it may look at once.
            struct Waiting {
                std::atomic<std::size_t>& count;
                std::atomic<bool>&        flag;
                bool                      mine = false, gone = false;
                void                      leave() noexcept {
                    if (std::exchange(gone, true))
                        return;
                    if (mine)
                        flag = false;
                    count.fetch_sub(1);
                }
                ~Waiting() {
                    leave();
                }
            } wait{waiting, opening};
            if (!opening.exchange(true)) {
                wait.mine = true;
                try {
                    settings.openHidden();
                } catch (const std::exception& error) {
                    wait.leave();
                    completion->tell(noView(std::string("The application could not open a hidden view: ") + error.what()));
                    co_return;
                }
            }
            const auto openDeadline = std::chrono::steady_clock::now() + settings.openDelay;
            const auto total        = since + request.limits.duration;
            for (;;) {
                if (handle->cancelled()) {
                    wait.leave();
                    completion->tell(handle->reason());  // what the owner said, and that nothing ran
                    co_return;
                }
                const auto now = std::chrono::steady_clock::now();
                if (now >= total) {
                    Outcome outcome;
                    outcome.code    = std::string(bridge_code::timeout);
                    outcome.message = "The script did not start within its delay: no view appeared. Nothing was executed.";
                    wait.leave();
                    completion->tell(std::move(outcome));
                    co_return;
                }
                if (const auto view = pick()) {
                    wait.leave();
                    begin(*view, std::move(request), completion, handle, since);
                    co_return;
                }
                if (now >= openDeadline) {
                    wait.leave();
                    completion->tell(noView("The hidden view the application was asked to open did not appear within "
                                            + std::to_string(settings.openDelay.count()) + " ms. Nothing was executed; call the tools directly."));
                    co_return;
                }
                co_await app.resumeAfter(std::chrono::milliseconds{25});
            }
        }
    };

    std::shared_ptr<Shared> shared;
};

}  // namespace webfront::mcp::code
