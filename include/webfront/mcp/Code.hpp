// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — mcp
// Role: The C++ side of the execution of an agent's script: its calls to the tools, its limits and its end (ADR-032, #947).
// Thread: thread-safe | Alloc: unrestricted
// LLM: no browser here; the engine is an interface that a Worker in a web view, or a test double, implements

// A script runs in an engine that WebFront does not own the code of: a Worker in a sandboxed frame of a web view (#948).
// This header is what the application keeps whatever the engine: it owns the script, the calls the script makes, the limits
// and the end of the run, and it makes every call follow the path of a direct call (`detail::performCall`): the audience
// of the tool, the write switch, `mcp::Call` and the report to `Options::onCall`. The engine only asks and is told.
//
// One execution ends exactly once, and its owner is told then, on whichever thread ended it, with the reason: the script
// returned, it threw, a limit was exceeded, the owner cancelled it, its delay expired, the session or the service ended, or
// the view was lost. Whatever ends it stops the engine and abandons the calls still running, so a late answer is dropped.

#pragma once

#include "Application.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::mcp::code {

/// The codes of the errors of an execution that the bridge's own codes (`webfront.cancelled`, `webfront.timeout`,
/// `webfront.denied`, `webfront.notFound`) do not say.
namespace codes {
/// A bound was exceeded; the message says which.
inline constexpr std::string_view limit = "webfront.code.limit";
/// The script threw, or could not be run.
inline constexpr std::string_view script = "webfront.code.script";
/// No view can run the script (#949).
inline constexpr std::string_view noView = "webfront.code.noview";
/// The view that ran the script went away before it ended (#949).
inline constexpr std::string_view viewLost = "webfront.code.viewlost";
}  // namespace codes

/// The bounds of one execution. Exceeding one ends the execution with `codes::limit`, except the log, which is cut.
struct Limits {
    std::size_t               scriptBytes = 64 * 1024;   ///< The script, as UTF-8.
    std::chrono::milliseconds duration{20'000};          ///< The whole run; the owner enforces it (Execution::expire).
    std::size_t               calls       = 256;         ///< Tool calls made in all.
    std::size_t               concurrent  = 8;           ///< Tool calls in progress at once.
    std::size_t               resultBytes = 256 * 1024;  ///< The result of the script, as JSON.
    std::size_t               logBytes    = 16 * 1024;   ///< What the script writes to its log; the rest is dropped and said so.
};

/// Which tools a script may call.
enum class Reach {
    read,  ///< Only the tools declared `readOnly`: `writesConditionally` is not enough.
    run    ///< Every tool of the model; the write switch applies to each call.
};

/// What a script receives from one of its calls.
struct ToolResult {
    bool        succeeded = false;
    std::string value;    ///< The structured content as JSON, or the text as a JSON string; `null` for a tool with no result.
    std::string code;     ///< The code of the error.
    std::string message;  ///< The message of the error.
};

/// What the engine asks of an execution, and tells it. Every member may be called from any thread, and any time: after the
/// end of the execution they do nothing.
class Channel {
public:
    virtual ~Channel() = default;
    /// The script calls `tool` with the JSON object `arguments`. `done` is called once with the result, unless the
    /// execution ends first, in which case it is not called.
    virtual void call(std::string tool, std::string arguments, std::function<void(ToolResult)> done) = 0;
    /// The script writes a line to its log.
    virtual void log(std::string_view text) = 0;
    /// The script returned `value`, a JSON value (`null` for no value).
    virtual void succeed(std::string value) = 0;
    /// The script threw, or the engine could not run it: `code` (`codes::script` for a script that threw, `codes::viewLost`
    /// for a view that went away) and a message for the model.
    virtual void fail(std::string_view code, std::string_view message) = 0;
};

/// The place a script runs in. It is held by the execution, which stops it at the end whatever the cause.
///
/// An engine reports to its channel from threads of its own: it keeps itself alive while it does (the channel's owner may
/// release it from within the call), and it holds the channel weakly, so that nothing else keeps an ended execution alive.
class Engine {
public:
    virtual ~Engine() = default;
    /// Starts `script`. It may report at once, from this call.
    virtual void start(std::string script, std::weak_ptr<Channel> channel) = 0;
    /// Stops the script now and gives its resources back. Idempotent; from any thread; it does not block on the script.
    virtual void stop() noexcept = 0;
};

/// How an execution ended.
struct Outcome {
    bool        succeeded = false;
    std::string value;              ///< The result of the script as JSON, when it succeeded.
    std::string code;               ///< The code of the failure.
    std::string message;            ///< Its message, for the model.
    std::string log;                ///< What the script logged, within its limit.
    bool        logCut    = false;  ///< Part of the log was dropped.
    std::size_t calls     = 0;      ///< The tool calls the script made.
    std::size_t execution = 0;      ///< The number of the execution, the one `CallReport::execution` gives.
};

namespace detail {

inline bool isJsonValue(std::string_view text) {
    try {
        json::Reader reader{text};
        reader.skipValue();
        reader.end();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

/// Whether `text`, read as JSON, is UTF-8 and nests no deeper than an MCP message may.
inline bool isBoundedUtf8(std::string_view text) {
    try {
        transport::validateInput(text, text.size());
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

/// Whether `text` is UTF-8, which a script must be to cross a JSON message.
inline bool isUtf8(std::string_view text) {
    try {
        transport::validateInput(json::quote(text), text.size() * 6 + 2);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

/// What a script receives of the `CallToolResult` that `tool` answered.
inline ToolResult toolResult(const webfront::mcp::detail::Tool& tool, const std::string& answer) {
    try {
        const transport::Object result{answer, answer.size()};
        if (result.raw("isError", "false") == "true") {
            const transport::Object meta{result.raw("_meta")};
            const transport::Object info{meta.raw("webfront/error")};
            return {.succeeded = false, .value = {}, .code = info.string("code", std::string(bridge_code::generic)), .message = info.string("message")};
        }
        if (result.has("structuredContent"))
            return {.succeeded = true, .value = result.raw("structuredContent"), .code = {}, .message = {}};
        if (!tool.ownSchema)
            return {.succeeded = true, .value = "null", .code = {}, .message = {}};  // a tool with no result acknowledges in words only
        std::string  first;
        const auto   content = result.raw("content", "[]");
        json::Reader reader{content};
        reader.array([&] {
            const auto element = std::string(reader.rawValue());
            if (first.empty())
                first = element;
        });
        reader.end();
        return {.succeeded = true, .value = first.empty() ? "null" : transport::Object{first}.raw("text", "null"), .code = {}, .message = {}};
    } catch (const std::exception&) {
        return {.succeeded = false, .value = {}, .code = std::string(bridge_code::malformed), .message = "The result of the tool cannot be read"};
    }
}

}  // namespace detail

/// One run of one script. Create it with `start`, which keeps it alive until it ends; it is told by its engine and
/// cancelled by its owner, from any thread.
class Execution final : public Channel, public std::enable_shared_from_this<Execution> {
public:
    struct Request {
        std::string script;
        Reach       reach = Reach::run;
        Limits      limits{};
        Call        context{};  ///< The call that runs the script: its session and client name. `tool` and `execution` are set here.
        /// Tools the script cannot call, whatever their audience: the tools that run scripts, so that a script never starts one.
        std::vector<std::string> withheld{};
    };
    /// Told once, when the execution ends, on the thread that ended it. It may be called before `start` returns.
    using Done = std::function<void(Outcome)>;

    /// As `start`, without starting: an owner that wants to be able to cancel before the engine runs binds the execution to
    /// its handle first, then calls `launch`. A cancellation before the launch ends it and the engine never starts.
    [[nodiscard]] static std::shared_ptr<Execution>
    create(std::shared_ptr<webfront::mcp::detail::Host> host, std::shared_ptr<Engine> engine, Request request, Done done) {
        return std::shared_ptr<Execution>(new Execution(std::move(host), std::move(engine), std::move(request), std::move(done)));
    }
    void launch() {
        begin();
    }

    /// Starts `request.script` in `engine`. A script that is empty, too large or not UTF-8, a service that closed, and an
    /// engine that cannot start all end the execution at once, through `done`.
    [[nodiscard]] static std::shared_ptr<Execution>
    start(std::shared_ptr<webfront::mcp::detail::Host> host, std::shared_ptr<Engine> engine, Request request, Done done) {
        auto self = std::shared_ptr<Execution>(new Execution(std::move(host), std::move(engine), std::move(request), std::move(done)));
        self->begin();
        return self;
    }

    Execution(const Execution&)            = delete;
    Execution& operator=(const Execution&) = delete;

    /// The number that `CallReport::execution` and `Call::execution` give.
    [[nodiscard]] std::size_t number() const noexcept {
        return id.load();
    }
    /// Ends the execution as failed with `code`, unless it ended: its engine stops and its calls in progress are abandoned.
    void cancel(std::string_view code, std::string_view message) {
        Outcome outcome;
        outcome.code    = std::string(code);
        outcome.message = webfront::mcp::detail::readable(message);
        end(std::move(outcome));
    }
    /// The whole duration was used up (`webfront.timeout`). The owner calls it at the deadline of the call that runs the
    /// script, since it has the clock and the page has none a hidden view keeps.
    void expire() {
        cancel(bridge_code::timeout, "The script did not end within its delay; its calls may have had effects");
    }
    /// Whether it ended.
    [[nodiscard]] bool ended() const {
        const std::scoped_lock lock{mutex};
        return finished;
    }

    // Channel
    void call(std::string tool, std::string arguments, std::function<void(ToolResult)> reportTo) override {
        // Every call counts toward the budget, the ones that are refused too: a script cannot loop on a tool that is not there.
        std::string tooMany;
        {
            const std::scoped_lock lock{mutex};
            if (finished)
                return;  // late: dropped
            if (started >= request.limits.calls)
                tooMany = "The script made more calls than its limit of " + std::to_string(request.limits.calls) + " allows";
            else
                ++started;
        }
        if (!tooMany.empty()) {
            cancel(codes::limit, tooMany);
            return;
        }
        const webfront::mcp::detail::Tool* found = nullptr;
        for (const auto& candidate : *host->tools)
            if (candidate.name == tool && callable(candidate))
                found = &candidate;
        if (!found) {
            reply(reportTo, notFound(tool));
            return;
        }
        try {
            const transport::Object checked{arguments};  // a JSON object within the size of a message, like a direct call
        } catch (const std::exception& error) {
            reply(reportTo,
                  {.succeeded = false, .value = {}, .code = std::string(bridge_code::malformed), .message = webfront::mcp::detail::readable(error.what())});
            return;
        }
        auto        pending = std::make_shared<webfront::mcp::detail::PendingCall>();
        std::size_t key     = 0;
        {
            const std::scoped_lock lock{mutex};
            if (finished)
                return;  // late: dropped
            if (inflight.size() >= request.limits.concurrent)
                tooMany = "The script has more calls in progress than its limit of " + std::to_string(request.limits.concurrent) + " allows";
            else {
                key           = ++lastKey;
                inflight[key] = pending;
            }
        }
        if (!tooMany.empty()) {
            cancel(codes::limit, tooMany);
            return;
        }
        pending->observe([self = shared_from_this(), key, found, reportTo = std::move(reportTo)](const std::string& answer) {
            {
                const std::scoped_lock lock{self->mutex};
                self->inflight.erase(key);
                if (self->finished)
                    return;  // the answer of a call abandoned when the execution ended
            }
            self->reply(reportTo, webfront::mcp::code::detail::toolResult(*found, answer));
        });
        Call context{
            .tool        = found->name,
            .session     = request.context.session,
            .client      = request.context.client,
            .visibility  = {found->exposed.model, found->exposed.app},
            .execution   = id.load(),
            .writeSwitch = host->writes
        };
        post(pending, found, std::move(arguments), std::move(context));
    }
    void log(std::string_view text) override {
        const std::scoped_lock lock{mutex};
        if (finished)
            return;
        const auto room = request.limits.logBytes > logged.size() ? request.limits.logBytes - logged.size() : 0;
        if (text.size() + 1 > room) {
            logCut    = true;
            auto size = std::min(text.size(), room);
            while (size > 0 && size < text.size() && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80)
                --size;
            logged += text.substr(0, size);
            return;
        }
        logged += text;
        logged += '\n';
    }
    void succeed(std::string value) override {
        if (value.size() > request.limits.resultBytes) {
            cancel(codes::limit, "The result of the script exceeds its limit of " + std::to_string(request.limits.resultBytes) + " bytes");
            return;
        }
        // The nesting is bounded first: the reader recurses once a level. The answer wraps the value in an object, one level
        // of the 32 a message may nest, so the value is checked inside one more.
        if (!detail::isBoundedUtf8("[" + value + "]") || !detail::isJsonValue(value)) {
            cancel(bridge_code::malformed, "The result of the script is not a JSON value, or nests more than 31 levels");
            return;
        }
        Outcome outcome;
        outcome.succeeded = true;
        outcome.value     = std::move(value);
        end(std::move(outcome));
    }
    void fail(std::string_view code, std::string_view message) override {
        cancel(code, message);
    }

    ~Execution() override {
        stopEngine();  // an execution that nobody ended: the engine must not outlive its reports
    }

private:
    Execution(std::shared_ptr<webfront::mcp::detail::Host> service, std::shared_ptr<Engine> run, Request asked, Done told)
        : host(std::move(service)), engine(std::move(run)), request(std::move(asked)), onEnd(std::move(told)) { }

    [[nodiscard]] bool callable(const webfront::mcp::detail::Tool& tool) const {
        if (!tool.exposed.model)
            return false;  // a tool of a view alone is an unknown tool for a script
        if (std::ranges::find(request.withheld, tool.name) != request.withheld.end())
            return false;
        // The catalogue this client was offered is the one its script sees: a tool withheld from it is unknown to its script.
        if (host->options.offerTool && !host->options.offerTool(tool.name, request.context.client))
            return false;
        return request.reach == Reach::run || tool.exposed.readOnly;
    }
    [[nodiscard]] static ToolResult notFound(const std::string& tool) {
        return {.succeeded = false, .value = {}, .code = std::string(bridge_code::notFound), .message = "Unknown tool '" + values::detail::shown(tool) + "'"};
    }
    void reply(const std::function<void(ToolResult)>& done, ToolResult result) {
        {
            const std::scoped_lock lock{mutex};
            if (finished)
                return;
        }
        try {
            done(std::move(result));
        } catch (const std::exception& error) {
            log::warn("The engine of an MCP script failed to take a result: {}", error.what());
        } catch (...) {
            log::warn("The engine of an MCP script failed to take a result");
        }
    }

    /// Registers with the service, then starts the engine.
    void begin() {
        {
            const std::scoped_lock lock{mutex};
            if (finished)
                return;                 // cancelled before it was launched: it told its owner, and nothing registers or starts
            keep = shared_from_this();  // until it ends, whatever ends it
        }
        if (request.script.empty()) {
            cancel(codes::script, "The script is empty");
            return;
        }
        if (request.script.size() > request.limits.scriptBytes) {
            cancel(codes::limit,
                   "The script takes " + std::to_string(request.script.size()) + " bytes, over its limit of " + std::to_string(request.limits.scriptBytes));
            return;
        }
        if (!detail::isUtf8(request.script)) {
            cancel(bridge_code::malformed, "The script is not UTF-8");
            return;
        }
        std::size_t registered = 0;
        {
            const std::scoped_lock lock{host->mutex};
            if (!host->closed) {
                registered                   = ++host->lastExecution;
                host->executions[registered] = [weak = weak_from_this()](std::string_view code, std::string_view message) {
                    if (const auto alive = weak.lock())
                        alive->cancel(code, message);
                };
            }
        }
        if (registered == 0) {
            cancel(bridge_code::cancelled, "The MCP service is closing");
            return;
        }
        {
            // One critical section decides: either the execution ended first (the owner or the service cancelled it since it
            // registered, and its end could not see the number), and it leaves the register here without starting, or the
            // engine starts, and any end from now on waits for its start to return.
            std::unique_lock lock{mutex};
            id = registered;
            if (finished) {
                lock.unlock();
                {
                    const std::scoped_lock registry{host->mutex};
                    host->executions.erase(registered);
                }
                host->executionsEnded.notify_all();
                return;
            }
            starting = true;
            starter  = std::this_thread::get_id();
        }
        try {
            engine->start(request.script, weak_from_this());
        } catch (const std::exception& error) {
            cancel(codes::script, std::string("The script could not start: ") + error.what());
        } catch (...) {
            cancel(codes::script, "The script could not start");
        }
        {
            const std::scoped_lock lock{mutex};
            starting = false;
        }
        startReturned.notify_all();
        // It ended while the engine started: its stop may have come first. Stopping is idempotent and now has something to stop.
        bool late = false;
        {
            const std::scoped_lock lock{mutex};
            late = finished;
        }
        if (late)
            stopEngine();
    }

    /// Posts the call to the application's context, like a direct call (Conversation::call).
    void
    post(const std::shared_ptr<webfront::mcp::detail::PendingCall>& pending, const webfront::mcp::detail::Tool* tool, std::string arguments, Call context) {
        bool                      closing = false, busy = false, refused = false;
        std::optional<TaskHandle> late;
        {
            const std::scoped_lock lock{host->mutex};
            // Not in host->pending: the calls of a script are ended by their execution (end() abandons them), which the service
            // stops first, and an observer that took this mutex would deadlock when the task of a refused call is destroyed here.
            closing = host->closed;
            busy    = !closing && host->queued >= webfront::mcp::detail::maxQueuedCalls;
            if (!closing && !busy) {
                try {
                    late = pending->attach(host->post(webfront::mcp::detail::performCall(webfront::mcp::detail::Ticket{pending, host},
                                                                                         host,
                                                                                         tool,
                                                                                         std::move(arguments),
                                                                                         std::move(context))));
                } catch (...) {
                    refused = true;  // reported below, outside the lock: its observer takes it
                }
            }
        }
        if (refused)
            pending->abandon(bridge_code::generic, "The application could not start the call");
        if (late)
            late->requestStop();
        if (closing)
            pending->abandon(bridge_code::cancelled, "The MCP service is closing");
        if (busy)
            pending->abandon(bridge_code::generic, "The application has too many calls waiting; this one did not start");
    }

    void stopEngine() noexcept {
        std::shared_ptr<Engine> stopping;
        {
            const std::scoped_lock lock{mutex};
            stopping = engine;
        }
        if (stopping)
            stopping->stop();
    }

    void end(Outcome outcome) {
        std::map<std::size_t, std::shared_ptr<webfront::mcp::detail::PendingCall>> flying;
        Done                                                                       told;
        std::shared_ptr<Execution>                                                 alive;
        {
            const std::scoped_lock lock{mutex};
            if (finished)
                return;
            finished          = true;
            flying            = std::move(inflight);
            outcome.log       = std::move(logged);
            outcome.logCut    = logCut;
            outcome.calls     = started;
            outcome.execution = id;
            told              = std::move(onEnd);
            alive             = std::move(keep);  // released once it has told its owner
        }
        for (const auto& [key, call] : flying)
            call->abandon(bridge_code::cancelled, "The script ended; the effect of the call is unknown");
        stopEngine();
        // The service waits for the executions it stopped: this one leaves its register after it told its owner, so that the
        // owner's callback never runs against what the application destroys once the service has closed.
        struct Leaving {
            Execution& self;
            ~Leaving() {
                if (self.id == 0)
                    return;
                {
                    // A start that is running (on another thread) is joined, within the service's own bound: the engine may
                    // still be calling into what its owner is about to destroy.
                    std::unique_lock lock{self.mutex};
                    if (self.starting && self.starter != std::this_thread::get_id())
                        self.startReturned.wait_for(lock, webfront::mcp::detail::Host::executionJoin, [this] {
                            return !self.starting;
                        });
                }
                {
                    const std::scoped_lock lock{self.host->mutex};
                    self.host->executions.erase(self.id);
                }
                self.host->executionsEnded.notify_all();
            }
        } leaving{*this};
        if (told) {
            try {
                told(std::move(outcome));
            } catch (const std::exception& error) {
                log::warn("The owner of an MCP script failed to take its end: {}", error.what());
            } catch (...) {
                log::warn("The owner of an MCP script failed to take its end");
            }
        }
    }

    std::shared_ptr<webfront::mcp::detail::Host> host;
    std::shared_ptr<Engine>                      engine;
    Request                                      request;
    Done                                         onEnd;
    std::atomic<std::size_t>                     id{0};
    std::shared_ptr<Execution>                   keep;

    mutable std::mutex                                                         mutex;
    bool                                                                       finished = false;
    bool                                                                       starting = false;
    std::thread::id                                                            starter;
    std::condition_variable                                                    startReturned;
    std::size_t                                                                started = 0;
    std::size_t                                                                lastKey = 0;
    std::map<std::size_t, std::shared_ptr<webfront::mcp::detail::PendingCall>> inflight;
    std::string                                                                logged;
    bool                                                                       logCut = false;
};

}  // namespace webfront::mcp::code
