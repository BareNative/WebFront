// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — mcp
// Role: The application's MCP (ADR-030): `webfront::mcp::serve`, its token, its catalogue per session and its calls on the application's context.
// Thread: thread-safe | Alloc: unrestricted
// LLM: security sensitive; compiles in distribution and must include nothing of automation/

// The application's MCP serves the functions the application exposed (WebFront::cppFunction with an mcp::expose, and
// WebFront::mcpTool) to the MCP clients that hold its token, over the loopback listener of transport/Http.hpp. It is a
// part of the product, apart from the developer automation: another listener, token, session registry and catalogue.
//
//     auto mcp = webfront::mcp::serve(app, {.name = "bench", .instructions = text});
//
// Every call runs on the application's server context, as the page's calls do: an application that has not started its
// server answers none of them before it does.

#pragma once

#include "../WebFront.hpp"
#include "Declarations.hpp"
#include "DeferredTools.hpp"
#include "Tools.hpp"
#include "transport/Credentials.hpp"
#include "transport/Http.hpp"
#include "Views.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::mcp {

/// What the observer of a service learns of one call, after it. Refused HTTP requests never reach it.
struct CallReport {
    std::string                         tool;
    std::size_t                         session = 0;  ///< The MCP session, numbered by the service.
    std::string                         client;       ///< The name the client declares.
    Visibility                          visibility;
    std::chrono::steady_clock::duration duration{};
    bool                                succeeded = false;
    std::string                         code;       ///< The error code, empty on success.
    std::string                         arguments;  ///< The argument object, empty unless Options::reportArguments.
    /// The execution of a script this call belongs to, 0 for none (ADR-032): the number of a call the script made (`nested`)
    /// or of the call that ran the script.
    std::size_t execution = 0;
    bool        nested    = false;  ///< Made by a script, not by a client.
};

/// What the observer of a service learns of a session that opened. Every value but the number is what the client declares:
/// it proves nothing. Each is at most 64 bytes, then "...", without a control character.
struct SessionReport {
    std::size_t                        session = 0;  ///< The number CallReport and Call give for it.
    std::string                        client;       ///< The name the client declares.
    std::string                        version;      ///< The version the client declares.
    std::map<std::string, std::string> headers;      ///< Those of Options::sessionHeaders that the client sent once.
};

struct Options {
    std::string name;                    ///< The application's name, as the client sees it.
    std::string version      = "1.0.0";  ///< Its version.
    std::string instructions = {};       ///< What the model should know to use its tools.
    /// 0 lets the system choose; a chosen port is never replaced (transport::BindError).
    unsigned short port = 0;
    /// The private directory of this service, which must not exist yet; a new one in the temporary directory by default.
    std::filesystem::path directory = {};
    /// Told of every call, on the application's server context. It must not throw. A call runs until the application
    /// stops, not only until the service closes: what this and the tools capture lives as long as the application.
    std::function<void(const CallReport&)> onCall = {};
    /// The arguments are left out of the reports unless this is set: they may hold anything a client sends.
    bool reportArguments = false;
    /// How long a call is awaited before it is answered `webfront.timeout`.
    std::chrono::milliseconds callTimeout = transport::answerDeadline;
    /// Whether the tools that write may run when the service opens (Service::setWritesAllowed).
    bool writesAllowed = true;
    /// Views beside those of webfront_mcp_view().
    std::vector<View> views = {};
    /// The largest answer of `resources/read`, once serialized; a larger view is refused by serve.
    std::size_t resourceLimit = 2 * 1024 * 1024;
    /// The largest structured content, and the largest text, of a tool with its own schema (mcp::JsonSchema).
    std::size_t resultLimit = values::resultLimit;
    /// Told of every session whose `initialize` succeeded, on the application's server context. It must not throw, and
    /// what it captures lives as long as the application. Not told of the sessions that open while too many calls wait.
    std::function<void(const SessionReport&)> onSession = {};
    /// Headers of the `initialize` request given to onSession, such as one the application wrote in the configuration of
    /// a client it starts. Credentials and the session identifier are refused by serve.
    std::vector<std::string> sessionHeaders = {};
    /// The token the clients present, when the application chooses it: 32 to 1024 visible ASCII characters without spaces,
    /// as hard to guess as the 256 random bits drawn without it. It stays valid across restarts.
    std::optional<std::string> token = {};
    /// Whether the catalogue of a client shows a tool and lets it call it, by the client's name as `initialize` gave it. Empty:
    /// every client sees every tool. It runs for each listing and call, on the application's server context, and must not throw
    /// (the tools that run an agent's script use it, mcp/CodeTools.hpp).
    std::function<bool(std::string_view tool, std::string_view client)> offerTool = {};
};

namespace detail {

/// A message that can be sent whatever the exception that carried it holds: bounded, and UTF-8.
inline std::string readable(std::string_view message) {
    constexpr std::size_t limit = 4096;
    std::size_t           size  = std::min(message.size(), limit);
    while (size < message.size() && size > 0 && (static_cast<unsigned char>(message[size]) & 0xC0) == 0x80)
        --size;
    std::string text(message.substr(0, size));
    try {
        transport::validateInput(json::quote(text), 8 * limit);
    } catch (const std::exception&) {
        for (char& c : text)
            if (static_cast<unsigned char>(c) >= 128)
                c = '?';
    }
    return text;
}

/// An error of one call, as its result carries it: the message for the model and the code for a program.
inline std::string errorResult(std::string_view code, std::string_view message) {
    const auto text = json::quote(readable(message));
    return "{\"content\":[{\"type\":\"text\",\"text\":" + text + "}],\"isError\":true,\"_meta\":{\"webfront/error\":{\"code\":" + json::quote(code)
           + ",\"message\":" + text + "}}}";
}

inline std::string response(std::string_view id, std::string_view result) {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::string(id) + ",\"result\":" + std::string(result) + "}";
}

/// A call that a worker of the listener awaits and the application's context performs: one of them ends it, once.
class PendingCall {
public:
    /// Publishes the result of the call; only the first end counts.
    void complete(std::string result) {
        std::function<void(const std::string&)> told;
        std::string                             copy;
        {
            const std::scoped_lock lock{mutex};
            if (answer)
                return;
            answer = std::move(result);
            if (observer) {
                told     = std::exchange(observer, {});
                copy     = *answer;
                notified = true;
            }
        }
        changed.notify_all();
        if (told)
            told(copy);
    }
    /// Tells `listener` the answer, once, on the thread that publishes it (or this one when it already was): the way to
    /// follow a call without a thread that waits for it (the calls of a script, ADR-032). It must be short and must not
    /// throw. A call has one observer, which does not read the answer through `wait`.
    void observe(std::function<void(const std::string&)> listener) {
        std::string copy;
        {
            const std::scoped_lock lock{mutex};
            if (!answer || notified) {
                observer = std::move(listener);
                return;
            }
            copy     = *answer;
            notified = true;
        }
        listener(copy);
    }
    /// Ends the call without its result: it does not start if it has not, its task is asked to stop, a late result is
    /// dropped. From any thread, the one of the call included.
    void abandon(std::string_view code, std::string_view message) {
        std::unique_lock lock{mutex};
        end(lock, code, message);
    }
    /// The task that performs the call, to stop when it is abandoned. A call that was ended before returns the task: the
    /// caller asks it to stop once it holds no lock, since the stop callbacks of a task run on the thread that asks.
    [[nodiscard]] std::optional<TaskHandle> attach(const TaskHandle& handle) {
        const std::scoped_lock lock{mutex};
        if (ended.empty()) {
            task = handle;
            return std::nullopt;
        }
        return handle;
    }
    /// The code of what abandoned the call, empty when nothing did.
    [[nodiscard]] std::string abandonedAs() {
        const std::scoped_lock lock{mutex};
        return ended;
    }
    /// Whether its answer was read: the call is no longer in progress, whoever still holds it.
    [[nodiscard]] bool isAnswered() const noexcept {
        return answered;
    }
    std::string wait(std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock{mutex};
        if (!changed.wait_until(lock, deadline, [this] {
                return answer.has_value();
            }))
            end(lock, bridge_code::timeout, "The call was not answered within its delay; its effect is unknown");  // before anything can answer
        if (!lock.owns_lock())
            lock.lock();
        answered = true;                    // before the response leaves: its id may be used again as soon as it does
        return std::exchange(*answer, {});  // read once; the call may stay listed a while
    }

private:
    /// Ends the call if nothing has answered it, as the same step that found it unanswered, then asks its task to stop,
    /// which runs the stop callbacks of the task on this thread: they are short, like those of any `std::stop_token`.
    /// Leaves `lock` released.
    void end(std::unique_lock<std::mutex>& lock, std::string_view code, std::string_view message) {
        std::optional<TaskHandle>               stop;
        std::function<void(const std::string&)> told;
        std::string                             copy;
        if (!answer) {
            ended  = code;
            answer = errorResult(code, message);
            stop   = task;
            if (observer) {
                told     = std::exchange(observer, {});
                copy     = *answer;
                notified = true;
            }
        }
        lock.unlock();
        changed.notify_all();
        if (stop)
            stop->requestStop();  // outside the lock: the stop may complete the task at once
        if (told)
            told(copy);
    }

    std::mutex                              mutex;
    std::condition_variable                 changed;
    std::optional<std::string>              answer;
    std::string                             ended;
    std::optional<TaskHandle>               task;
    std::atomic<bool>                       answered{false};
    std::function<void(const std::string&)> observer;
    bool                                    notified = false;
};

/// The calls waiting for the application's context at once. A call that timed out stays queued until the application
/// runs it; this bounds what an unresponsive application accumulates.
inline constexpr std::size_t maxQueuedCalls = 64;

/// A view as a resource: what `resources/list` says of it, and the answer to `resources/read`.
struct Resource {
    std::string name;
    std::string uri;
    std::string listed;
    std::string read;
};

/// The shapes of the tools a view may call, safe inside a <script> element.
inline std::string viewTable(const std::vector<Tool>& tools) {
    std::string table;
    for (const auto& tool : tools)
        if (tool.exposed.app)
            table += (table.empty() ? "" : ",") + json::quote(tool.name) + ":" + tool.shapes;
    std::string safe = "{";
    for (const char c : table)
        if (c == '<')
            safe += "\\u003c";
        else
            safe += c;
    return safe + "}";
}

inline std::string stringList(const std::vector<std::string>& values) {
    std::string list;
    for (const auto& value : values)
        list += (list.empty() ? "" : ",") + json::quote(value);
    return "[" + list + "]";
}

/// @throws std::invalid_argument for a view that cannot be served, or larger than `limit` once serialized
inline Resource makeResource(const View& view, std::string_view application, std::size_t limit, std::string_view table = "{}") {
    checkView(view);
    // The adapter reads its table from the element before it; a document without the adapter is served as it is.
    std::string                document = view.html;
    constexpr std::string_view mark     = "<script data-webfront-view";
    const auto                 first    = document.find(mark);
    if (first != std::string::npos && document.find(mark, first + 1) != std::string::npos)
        throw std::invalid_argument("The view '" + view.name + "' holds the mark of the bridge of a view, <script data-webfront-view, more than once");
    if (const auto adapter = first; adapter != std::string::npos)
        document.insert(adapter, "<script type=\"application/json\" id=\"webfront-tools\">" + std::string(table) + "</script>");
    std::string csp;
    if (!view.connectDomains.empty())
        csp += "\"connectDomains\":" + stringList(view.connectDomains);
    if (!view.resourceDomains.empty())
        csp += (csp.empty() ? "" : ",") + std::string("\"resourceDomains\":") + stringList(view.resourceDomains);
    const auto meta = "\"_meta\":{\"ui\":{\"csp\":{" + csp + "},\"permissions\":{}}}";
    Resource   resource{.name = view.name, .uri = viewUri(application, view.name), .listed = {}, .read = {}};
    const auto head = "\"uri\":" + json::quote(resource.uri) + ",\"mimeType\":" + json::quote(viewMimeType);
    resource.listed = "{" + head + ",\"name\":" + json::quote(view.name) + "," + meta + "}";
    resource.read   = "{\"contents\":[{" + head + ",\"text\":" + json::quote(document) + "," + meta + "}]}";
    if (resource.read.size() > limit)
        throw std::invalid_argument("The view '" + view.name + "' takes " + std::to_string(resource.read.size()) + " bytes, over the limit of "
                                    + std::to_string(limit));
    return resource;
}

/// What the sessions of a service share: its tools, its observer, its write switch and the way onto the application.
struct Host {
    std::shared_ptr<const std::vector<Tool>> tools;
    std::vector<Resource>                    resources;
    Options                                  options;
    std::function<TaskHandle(Task)>          post;  // app.spawn, only under `mutex` while `closed` is false
    std::shared_ptr<std::atomic<bool>>       writes = std::make_shared<std::atomic<bool>>(true);
    std::mutex                               mutex;
    std::set<std::shared_ptr<PendingCall>>   pending;
    bool                                     closed = false;
    std::atomic<std::size_t>                 sessions{0};
    std::atomic<std::size_t>                 queued{0};  ///< The tasks of calls that were posted and not yet destroyed.
    /// The scripts that run (ADR-032), by number, each with what stops it. Under `mutex`; an execution leaves it before it
    /// reports its end.
    std::map<std::size_t, std::function<void(std::string_view code, std::string_view message)>> executions;
    std::size_t                                                                                 lastExecution = 0;
    std::condition_variable                                                                     executionsEnded;

    /// How long closing waits for the scripts it stopped to report their end.
    static constexpr std::chrono::seconds executionJoin{5};

    /// Refuses further calls, stops the scripts and ends the calls that wait.
    void close() {
        using Stop = std::function<void(std::string_view, std::string_view)>;
        std::set<std::shared_ptr<PendingCall>> ending;
        std::vector<std::unique_ptr<Stop>>     scripts;
        {
            const std::scoped_lock lock{mutex};
            closed = true;
            ending = pending;
            for (const auto& [number, stop] : executions)
                scripts.push_back(std::make_unique<Stop>(stop));
        }
        // The scripts are stopped from a thread of their own: the owner of one may block in its end, and the wait below, which
        // has a bound, must still be reached. The thread holds only what stops them (each holds its execution weakly).
        // One thread for each, so that the owner of one that blocks cannot keep the others from being told to stop. A thread is
        // the only holder of its function (it is moved there, not copied), and the thread is not joined: nothing here may
        // touch what it releases.
        for (auto& stop : scripts)
            std::thread([stop = std::move(stop)] {
                (*stop)(bridge_code::cancelled, "The MCP service closed; the effect of the script is unknown");
            }).detach();
        scripts.clear();
        for (const auto& call : ending)
            call->abandon(bridge_code::cancelled, "The MCP service closed; the effect of the call is unknown");
        std::unique_lock lock{mutex};
        if (!executionsEnded.wait_for(lock, executionJoin, [this] {
                return executions.empty();
            }))
            log::warn("The MCP service closed while {} script(s) had not ended: their engine did not stop", executions.size());
    }

    /// Whether the write switch lets this tool start now. A tool that writes on a condition checks it itself.
    [[nodiscard]] bool admits(const Tool& tool) const {
        return tool.exposed.readOnly || tool.exposed.writesConditionally || writes->load();
    }
};

/// The report of one call, given to the observer when the call leaves the application's context, however it leaves.
class Reporting {
public:
    Reporting(std::shared_ptr<Host> service, std::shared_ptr<PendingCall> pending, const Call& context, const std::string& arguments)
        : host(std::move(service)), call(std::move(pending)) {
        report.tool       = context.tool;
        report.session    = context.session;
        report.client     = context.client;
        report.visibility = context.visibility;
        report.execution  = context.execution;
        report.nested     = context.execution != 0;
        if (host->options.reportArguments)
            report.arguments = arguments;
    }
    Reporting(const Reporting&)            = delete;
    Reporting& operator=(const Reporting&) = delete;
    ~Reporting() {
        report.duration = std::chrono::steady_clock::now() - start;
        // A call ended from elsewhere (cancelled, timed out) is reported as it was answered.
        if (const auto ended = call->abandonedAs(); !ended.empty()) {
            report.succeeded = false;
            report.code      = ended;
        }
        if (!report.succeeded && report.code.empty())
            report.code = bridge_code::cancelled;  // the task stopped itself: the client is answered so, by its ticket
        if (!host->options.onCall)
            return;
        try {
            host->options.onCall(report);
        } catch (const std::exception& error) {
            log::warn("The MCP observer of '{}' failed: {}", report.tool, error.what());
        } catch (...) {
            log::warn("The MCP observer of '{}' failed", report.tool);
        }
    }

    /// The result of `tool` is bounded by Options::resultLimit if it has its own schema; typed results bound themselves.
    void bound(const Tool& tool) {
        if (!tool.ownSchema)
            return;
        limit     = host->options.resultLimit;
        described = !tool.outputSchema.empty();
    }

    /// The `CallToolResult` of what `produce` gives or throws.
    template <typename Produce>
    std::string result(Produce&& produce) {
        const auto failed = [this](std::string_view code, std::string_view message) {
            report.code = code;
            return errorResult(code, message);
        };
        try {
            values::Result value  = produce();
            const auto     within = [this, &value] {
                return !limit || (value.structured.size() <= *limit && value.text.size() <= *limit);
            };
            const auto tooLong = [&] {
                return failed(bridge_code::generic, "The tool ran, but its result cannot be sent: it exceeds " + std::to_string(*limit) + " bytes");
            };
            if (!within())
                return tooLong();
            if (limit) {
                detail::checkJsonResult(value, described);  // parsed only once its size is bounded
                if (!within())                              // the text it was given counts too
                    return tooLong();
            }
            report.succeeded = true;
            return "{\"content\":[{\"type\":\"text\",\"text\":" + json::quote(value.text) + "}]"
                   + (value.structured.empty() ? "" : ",\"structuredContent\":" + value.structured) + ",\"isError\":false}";
        } catch (const values::ValueError& error) {
            return failed(bridge_code::malformed, error.what());
        } catch (const BridgeError& error) {
            return failed(error.code(), error.what());
        } catch (const std::exception& error) {
            return failed(bridge_code::generic, error.what());
        } catch (...) {
            return failed(bridge_code::generic, "Unknown C++ exception");
        }
    }

private:
    std::shared_ptr<Host>                 host;
    std::shared_ptr<PendingCall>          call;
    CallReport                            report;
    std::chrono::steady_clock::time_point start     = std::chrono::steady_clock::now();
    bool                                  described = false;
    std::optional<std::size_t>            limit;  ///< None for a typed tool, whose result bounds itself.
};

/// Held by the queued work: a task that is destroyed without having answered still ends its call.
struct Ticket {
    std::shared_ptr<PendingCall> call;
    std::shared_ptr<Host>        owner;
    Ticket(std::shared_ptr<PendingCall> pending, std::shared_ptr<Host> host) : call(std::move(pending)), owner(std::move(host)) {
        ++owner->queued;
    }
    Ticket(Ticket&&) noexcept = default;
    Ticket(const Ticket&)     = delete;
    ~Ticket() {
        if (owner)
            --owner->queued;
        if (call)
            call->abandon(bridge_code::cancelled, "The application stopped the call; its effect is unknown");
    }
};

/// A place among the calls waiting for the application's context, for a task that is not a call.
struct Queued {
    std::shared_ptr<Host> owner;
    explicit Queued(std::shared_ptr<Host> host) : owner(std::move(host)) {
        ++owner->queued;
    }
    Queued(Queued&&) noexcept = default;
    Queued(const Queued&)     = delete;
    ~Queued() {
        if (owner)
            --owner->queued;
    }
};

inline Task announce(Queued place, SessionReport report) {
    try {
        place.owner->options.onSession(report);
    } catch (const std::exception& error) {
        log::warn("The MCP session observer failed: {}", error.what());
    } catch (...) {
        log::warn("The MCP session observer failed");
    }
    co_return;
}

/// Whether a header may be reported: never one that carries a credential or the identifier of the session.
inline bool reportableHeader(std::string_view name) {
    std::string lower(name);
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return !lower.empty() && lower != "authorization" && lower != "proxy-authorization" && lower != "cookie" && lower != "mcp-session-id";
}

// The tool lives in `host->tools`, which the task keeps alive.
inline Task performCall(Ticket ticket, std::shared_ptr<Host> host, const Tool* tool, std::string arguments, Call context) {
    std::string result;
    {
        // The observer is told before the client is answered: what a client saw succeed has been reported.
        Reporting reporting{host, ticket.call, context, arguments};
        reporting.bound(*tool);
        if (!ticket.call->abandonedAs().empty())
            co_return;  // ended while it waited its turn: it never starts
        if (!host->admits(*tool))
            result = reporting.result([]() -> values::Result {
                throw webfront::detail::makeBridgeError(bridge_code::denied, "The application does not allow writes now");
            });
        else if (!tool->deferred)
            result = reporting.result([&] {
                return tool->invoke(arguments, context);
            });
        else {
            std::optional<values::Result> value;
            std::exception_ptr            failure;
            co_await tool->deferred->start(std::move(arguments), context, [&](values::Result* produced, std::exception_ptr error) {
                if (produced)
                    value = std::move(*produced);
                else
                    failure = std::move(error);
            });
            result = reporting.result([&] {
                if (failure)
                    std::rethrow_exception(failure);
                return std::move(*value);
            });
        }
    }
    ticket.call->complete(std::move(result));
}

/// The MCP protocol of one session. `receive` calls are serialized by the endpoint; `terminate` may come from any thread.
class Conversation {
public:
    explicit Conversation(std::shared_ptr<Host> service) : host(std::move(service)) { }

    /// The request that opens the session, before its message is received.
    void opening(const http::Request& request) {
        for (const auto& name : host->options.sessionHeaders) {
            const auto sent = request.getHeadersValues(name);
            if (sent.size() == 1)
                headers.emplace(name, values::detail::shown(readable(*sent.begin())));
        }
    }

    transport::Reply receive(std::string_view line) {
        std::string id           = "null";
        bool        notification = false;
        int         invalid      = -32700;  // JSON-RPC code of a failure at the current stage: parse, request shape, then parameters
        envelopeAccepted         = false;
        try {
            const transport::Object request{line};
            invalid      = -32600;
            notification = !request.has("id");
            if (request.has("id"))
                id = request.raw("id");
            if (!notification && !validId(id))
                return error("null", -32600, "Invalid request id");
            if (request.string("jsonrpc") != "2.0" || !request.has("method"))
                throw std::invalid_argument("Expected JSON-RPC 2.0 request");
            request.only({"jsonrpc", "id", "method", "params"});
            envelopeAccepted               = true;
            invalid                        = -32602;
            const auto              method = request.string("method");
            const transport::Object params{request.raw("params", "{}")};
            if (notification) {
                if (method == "notifications/initialized" && initialized)
                    ready = true;
                if (method == "notifications/cancelled" && params.has("requestId"))
                    cancel(params.raw("requestId"));
                return {};
            }
            if (method == "ping")
                return reply(id, "{}");
            if (method == "initialize")
                return initialize(id, params);
            if (!ready)
                return error(id, -32600, "Initialize the MCP connection first");
            if (method == "tools/list") {
                params.only({"cursor", "_meta"});
                if (params.has("cursor"))
                    return error(id, -32602, "This server has no pagination cursor");
                return reply(id, catalogue());
            }
            if (method == "tools/call")
                return call(id, params);
            if (method == "resources/list") {
                params.only({"cursor", "_meta"});
                if (params.has("cursor"))
                    return error(id, -32602, "This server has no pagination cursor");
                return reply(id, resourceList());
            }
            if (method == "resources/read") {
                params.only({"uri", "_meta"});
                if (!params.has("uri"))
                    return error(id, -32602, "resources/read needs a uri");
                const auto uri = params.string("uri");
                // A client without MCP Apps has no resource here, whatever it asks for.
                if (views)
                    for (const auto& resource : host->resources)
                        if (resource.uri == uri)
                            return reply(id, resource.read);
                return error(id, -32002, "Resource not found");
            }
            return error(id, -32601, "Method not found");
        } catch (const std::exception& failure) {
            if (notification)
                return {};
            return error(id, invalid, failure.what());
        }
    }

    /// The transport ended this session: its calls end.
    void terminate() {
        std::map<std::string, std::shared_ptr<PendingCall>> ending;
        {
            const std::scoped_lock lock{mutex};
            terminated = true;
            ending     = calls;
        }
        for (const auto& [id, pending] : ending)
            pending->abandon(bridge_code::cancelled, "The MCP session ended; the effect of the call is unknown");
    }
    [[nodiscard]] bool isInitialized() const noexcept {
        return initialized;
    }
    [[nodiscard]] bool lastEnvelopeAccepted() const noexcept {
        return envelopeAccepted;
    }

private:
    std::shared_ptr<Host>              host;
    std::size_t                        number = 0;
    std::string                        client = {};
    std::map<std::string, std::string> headers{};      // of the request that opened the session
    bool                               initialized = false, ready = false, envelopeAccepted = false;
    bool                               views = false;  // the client declared MCP Apps (ADR-030 section 5)

    std::mutex mutex;                                  // `calls` and `terminated`
    // By the request id, as the client spells it. Owned, not weak: the last weak reference is released inside the standard
    // library, which ThreadSanitizer does not see.
    std::map<std::string, std::shared_ptr<PendingCall>> calls;  // by idKey
    bool                                                terminated = false;

    /// What identifies a request, whatever its spelling: the string `"run"` is `"\u0072un"`, the number 4 is `4.0`.
    static std::string idKey(std::string_view id) {
        try {
            if (id.starts_with('"'))
                return "s" + transport::stringValue(id);
            if (const auto exact = values::detail::exactInteger(id))
                return "n" + std::to_string(*exact);
        } catch (const std::exception&) { }
        return "t" + std::string(id);
    }

    void cancel(std::string_view requestId) {
        std::shared_ptr<PendingCall> pending;
        {
            const std::scoped_lock lock{mutex};
            if (const auto found = calls.find(idKey(requestId)); found != calls.end())
                pending = found->second;
        }
        if (pending)
            pending->abandon(bridge_code::cancelled, "The client cancelled the call; its effect is unknown");
    }

    static bool validId(std::string_view value) {
        if (value.starts_with('"')) {
            try {
                transport::stringValue(value);
                return true;
            } catch (const std::exception&) {
                return false;
            }
        }
        return json::detail::isNumber(value);
    }
    static transport::Reply reply(std::string_view id, std::string_view result) {
        return std::optional<std::string>{response(id, result)};
    }
    static transport::Reply error(std::string_view id, int code, std::string_view message) {
        return std::optional<std::string>{"{\"jsonrpc\":\"2.0\",\"id\":" + std::string(id) + ",\"error\":{\"code\":" + std::to_string(code)
                                          + ",\"message\":" + json::quote(readable(message)) + "}}"};
    }

    static bool declaresViews(const transport::Object& capabilities) {
        if (!capabilities.has("extensions"))
            return false;
        const transport::Object extensions{capabilities.raw("extensions")};
        if (!extensions.has("io.modelcontextprotocol/ui"))
            return false;
        const transport::Object ui{extensions.raw("io.modelcontextprotocol/ui")};
        if (!ui.has("mimeTypes"))
            return false;
        const std::string types = ui.raw("mimeTypes");
        json::Reader      reader{types};
        bool              declared = false;
        reader.array([&] {
            declared |= reader.string() == "text/html;profile=mcp-app";
        });
        return declared;
    }

    transport::Reply initialize(std::string_view id, const transport::Object& params) {
        if (initialized)
            return error(id, -32600, "Already initialized");
        if (params.string("protocolVersion").empty() || !params.has("clientInfo") || !params.has("capabilities"))
            return error(id, -32602, "initialize requires protocolVersion, capabilities and clientInfo");
        const transport::Object info{params.raw("clientInfo")};
        if (info.string("name").empty() || info.string("version").empty())
            return error(id, -32602, "Invalid clientInfo");
        views               = declaresViews(transport::Object{params.raw("capabilities")});
        client              = values::detail::shown(info.string("name"));  // it is read in logs: cut and clean
        number              = ++host->sessions;
        initialized         = true;
        const auto& options = host->options;
        if (options.onSession)
            report(values::detail::shown(info.string("version")));
        return reply(id,
                     "{\"protocolVersion\":" + json::quote(transport::protocolVersion)
                         + ",\"capabilities\":{\"tools\":{},\"resources\":{}},\"serverInfo\":{\"name\":" + json::quote(options.name)
                         + ",\"version\":" + json::quote(options.version) + "}"
                         + (options.instructions.empty() ? "" : ",\"instructions\":" + json::quote(options.instructions)) + "}");
    }

    /// Tells the observer of the session, on the application's context. The session opens whether it can or not.
    void report(std::string declared) {
        SessionReport opened{.session = number, .client = client, .version = std::move(declared), .headers = headers};
        try {
            const std::scoped_lock lock{host->mutex};
            if (!host->closed && host->queued < maxQueuedCalls)
                host->post(announce(Queued{host}, std::move(opened)));
        } catch (const std::exception& error) {
            log::warn("The MCP session observer was not told: {}", error.what());
        }
    }

    [[nodiscard]] std::string resourceList() const {
        std::string list;
        if (views)
            for (const auto& resource : host->resources)
                list += (list.empty() ? "" : ",") + resource.listed;
        return "{\"resources\":[" + list + "]}";
    }

    /// A session without MCP Apps has a textual catalogue: the tools of the model, without `_meta.ui`.
    [[nodiscard]] bool offered(const Tool& tool) const {
        if (host->options.offerTool && !host->options.offerTool(tool.name, client))
            return false;
        return views || tool.exposed.model;
    }

    [[nodiscard]] std::string catalogue() const {
        std::string list;
        for (const auto& tool : *host->tools) {
            if (!offered(tool))
                continue;
            if (!list.empty())
                list += ',';
            list += "{\"name\":" + json::quote(tool.name) + ",\"description\":" + json::quote(tool.exposed.description)
                    + ",\"inputSchema\":" + tool.inputSchema;
            if (!tool.outputSchema.empty())
                list += ",\"outputSchema\":" + tool.outputSchema;
            list += std::string(",\"annotations\":{\"readOnlyHint\":") + (tool.exposed.readOnly ? "true" : "false") + "}";
            if (views) {
                std::string audiences = tool.exposed.model ? "\"model\"" : "";
                if (tool.exposed.app)
                    audiences += audiences.empty() ? "\"app\"" : ",\"app\"";
                std::string shown;
                for (const auto& resource : host->resources)
                    if (resource.name == tool.exposed.view)
                        shown = "\"resourceUri\":" + json::quote(resource.uri) + ",";
                list += ",\"_meta\":{\"ui\":{" + shown + "\"visibility\":[" + audiences + "]}}";
            }
            list += '}';
        }
        return "{\"tools\":[" + list + "]}";
    }

    transport::Reply call(const std::string& id, const transport::Object& params) {
        params.only({"name", "arguments", "_meta"});
        const auto  name  = params.string("name");
        const Tool* found = nullptr;
        for (const auto& tool : *host->tools)
            if (tool.name == name && offered(tool))
                found = &tool;
        if (!found)
            return error(id, -32602, "Unknown tool");
        auto arguments = std::string(params.raw("arguments", "{}"));
        Call context{
            .tool        = name,
            .session     = number,
            .client      = client,
            .visibility  = {found->exposed.model, found->exposed.app},
            .writeSwitch = host->writes
        };
        auto pending = std::make_shared<PendingCall>();
        bool over    = false;
        {
            const std::scoped_lock lock{mutex};
            std::erase_if(calls, [](const auto& call) {
                // Answered, or dropped by everyone before an answer was read.
                return call.second->isAnswered() || call.second.use_count() == 1;
            });
            if (!calls.try_emplace(idKey(id), pending).second)
                return error(id, -32600, "A request with this id is still in progress");
            over = terminated;
        }
        if (over)
            pending->abandon(bridge_code::cancelled, "The MCP session ended");
        bool                      closing = false, busy = false;
        std::optional<TaskHandle> late;
        {
            const std::scoped_lock lock{host->mutex};
            host->pending.insert(pending);
            closing = host->closed;
            busy    = !closing && host->queued >= maxQueuedCalls;
            if (!closing && !busy) {
                try {
                    late = pending->attach(host->post(performCall(Ticket{pending, host}, host, found, std::move(arguments), std::move(context))));
                } catch (...) {
                    host->pending.erase(pending);  // nothing will wait for it
                    throw;
                }
            }
        }
        if (late)
            late->requestStop();  // the call ended while it was being posted
        if (closing)
            pending->abandon(bridge_code::cancelled, "The MCP service is closing");
        if (busy)
            pending->abandon(bridge_code::generic, "The application has too many calls waiting; this one did not start");
        return transport::Reply::later([id, pending, service = host](std::chrono::steady_clock::time_point deadline) {
            auto                   result = pending->wait(deadline);
            const std::scoped_lock lock{service->mutex};
            service->pending.erase(pending);
            return response(id, result);
        });
    }
};

/// What the listener serves.
class Facade {
public:
    using Conversation = detail::Conversation;
    explicit Facade(std::shared_ptr<Host> service) : host(std::move(service)) { }

    std::unique_ptr<Conversation> converse(const std::string&) {
        return std::make_unique<Conversation>(host);
    }
    [[nodiscard]] bool closed() const {
        return false;  // the service stops its listener itself
    }
    void failed() {
        log::warn("The listener of the application's MCP failed: it serves no more");
    }
    void closing() noexcept {
        try {
            host->close();
        } catch (...) {  // told from a destructor: each wait still ends at its deadline
        }
    }

private:
    std::shared_ptr<Host> host;
};

}  // namespace detail

/// A running MCP service. Its destruction, or the application's shutdown, closes the listener, revokes the token and
/// removes the client configuration; the object may outlive the application.
class Service {
public:
    /// For serve().
    Service(std::shared_ptr<detail::Host> service, const std::filesystem::path& directory) : state(std::make_shared<State>(std::move(service), directory)) { }
    Service(const Service&)            = delete;
    Service& operator=(const Service&) = delete;
    ~Service() {
        close();
    }

    /// `http://127.0.0.1:PORT/mcp`. It holds no secret.
    [[nodiscard]] const std::string& url() const {
        return state->server.url();
    }
    /// The TypeScript declarations of the tools a script may call (`tools.<name>(input)`), from the catalogue this service
    /// serves: the declarations of an agent's own code mode, or of the executor (ADR-032). It changes nothing in the catalogue.
    [[nodiscard]] std::string declarations(const DeclarationOptions& options = {}) const {
        return detail::declarationsOf(*state->host->tools, state->host->options.name, options);
    }
    /// What the service shares with the components that run beside its tools, such as the execution of scripts
    /// (webfront/mcp/Code.hpp). It is not part of the contract an application uses.
    [[nodiscard]] std::shared_ptr<detail::Host> shared() const {
        return state->host;
    }
    /// The private client configuration (`mcp.json`), which holds the token.
    [[nodiscard]] const std::filesystem::path& configuration() const {
        return state->server.configuration();
    }
    /// The environment of a client the application launches itself (such as the program of a PtyPage), to add to the one
    /// it gets: WEBFRONT_MCP_URL, WEBFRONT_MCP_TOKEN and WEBFRONT_MCP_CONFIG. Every process that client starts inherits
    /// the token.
    [[nodiscard]] std::map<std::string, std::string> clientEnvironment() const {
        return {
            {   "WEBFRONT_MCP_URL",                    url()},
            { "WEBFRONT_MCP_TOKEN",             state->token},
            {"WEBFRONT_MCP_CONFIG", configuration().string()}
        };
    }
    /**
     * @brief Opens or closes the admission of the tools that write (every tool but those declared `readOnly` or
     * `writesConditionally`), checked on the application's context just before each one starts, queued calls included. A
     * write already started goes on. From any thread; call it on the application's context for a tool that writes on a
     * condition to decide and write without the switch moving between.
     */
    void setWritesAllowed(bool allowed) {
        state->host->writes->store(allowed);
    }
    /// Stops the service: no further call starts, the calls awaited end. Idempotent; callable from a tool.
    void close() {
        state->close();
    }
    /// For serve(): what the closer of the service depends on.
    [[nodiscard]] std::weak_ptr<void> owner() const {
        return state;
    }
    /// For serve(): what closes the service while it still exists.
    [[nodiscard]] std::function<void()> closer() const {
        return [weak = std::weak_ptr<State>(state)] {
            if (const auto alive = weak.lock())
                alive->close();
        };
    }

private:
    struct State {
        State(std::shared_ptr<detail::Host> service, const std::filesystem::path& requested)
            : host(std::move(service)),
              directory(requested.empty() ? std::filesystem::temp_directory_path() / ("webfront-app-mcp-" + transport::nonce().substr(0, 32)) : requested),
              token(host->options.token ? *host->options.token : transport::nonce()),
              server(std::make_shared<detail::Facade>(host), directory.path, host->options.name, token, host->options.port, host->options.callTimeout) { }
        void close() {
            host->close();
            const std::scoped_lock lock{mutex};
            server.stop();
            directory.cleanup();
        }

        std::shared_ptr<detail::Host>     host;
        transport::PrivateDirectory       directory;
        const std::string                 token;
        std::mutex                        mutex;
        transport::Server<detail::Facade> server;
    };
    std::shared_ptr<State> state;
};

/**
 * @brief Serves the tools of `app` to the MCP clients that hold the token of the returned service (ADR-030). Declare the
 * tools first: the catalogue is closed here. Without this call nothing listens. Call it, like the registration of the
 * tools, before the application starts serving and from the thread that destroys the application: the list of services
 * the application closes is not guarded.
 * @throws std::invalid_argument without a name
 * @throws transport::BindError when the chosen port cannot be listened on
 */
template <typename App>
[[nodiscard]] std::unique_ptr<Service> serve(App& app, Options options) {
    if (options.name.empty())
        throw std::invalid_argument("The application's MCP needs the application's name");
    if (options.callTimeout <= std::chrono::milliseconds::zero())
        throw std::invalid_argument("The delay of a call of the application's MCP must be positive");
    for (const auto& header : options.sessionHeaders)
        if (!detail::reportableHeader(header))
            throw std::invalid_argument("The application's MCP does not report the header '" + header + "'");
    if (options.token)
        transport::validateToken(*options.token);  // before anything is created
    auto host     = std::make_shared<detail::Host>();
    host->tools   = app.mcpCatalog().snapshot();
    host->options = std::move(options);
    host->post    = [&app](Task task) {
        return app.spawn(std::move(task));
    };
    host->writes->store(host->options.writesAllowed);
#if !(defined(WEBFRONT_DISTRIBUTION) && WEBFRONT_DISTRIBUTION)
    // Development only: a tool of the model whose result has no announced shape leaves a program to guess it (ADR-032).
    for (const auto& name : detail::toolsWithoutOutputSchema(*host->tools))
        log::warn("The MCP tool '{}' announces no outputSchema: a script that calls it has to guess the shape of its result "
                  "(give mcp::JsonSchema::output)",
                  name);
#endif
    auto views = detail::registeredViews();
    views.insert(views.end(), host->options.views.begin(), host->options.views.end());
    for (const auto& view : views) {
        for (const auto& resource : host->resources)
            if (resource.name == view.name)
                throw std::invalid_argument("The application has two views named '" + view.name + "'");
        host->resources.push_back(detail::makeResource(view, host->options.name, host->options.resourceLimit, detail::viewTable(*host->tools)));
    }
    for (const auto& tool : *host->tools)
        if (!tool.exposed.view.empty() && std::ranges::none_of(host->resources, [&](const auto& resource) {
                return resource.name == tool.exposed.view;
            }))
            throw std::invalid_argument("The MCP tool '" + tool.name + "' names the view '" + tool.exposed.view + "', which the application does not have");
    auto service = std::make_unique<Service>(host, host->options.directory);
    app.mcpCatalog().commit(host->tools);  // the listener is open: a failure before this leaves the catalogue to complete
    app.closeOnShutdown(service->owner(), service->closer());
    return service;
}

}  // namespace webfront::mcp
