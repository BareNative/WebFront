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
#include "Tools.hpp"
#include "transport/Credentials.hpp"
#include "transport/Http.hpp"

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

/// A call that a worker of the listener awaits and the application's context performs: one of the two ends it, once.
class PendingCall {
public:
    /// Publishes the result of the call; only the first one counts.
    void complete(std::string result) {
        const std::scoped_lock lock{mutex};
        if (!answer)
            answer = std::move(result);
        changed.notify_all();
    }
    /// Ends the call without its work: it does not start if it has not, and a late result is dropped.
    void abandon(std::string_view code, std::string_view message) {
        abandoned = true;
        complete(errorResult(code, message));
    }
    [[nodiscard]] bool isAbandoned() const noexcept {
        return abandoned;
    }
    std::string wait(std::chrono::steady_clock::time_point deadline) {
        std::unique_lock lock{mutex};
        if (!changed.wait_until(lock, deadline, [this] {
                return answer.has_value();
            })) {
            abandoned = true;
            answer    = errorResult(bridge_code::timeout, "The call was not answered within its delay; its effect is unknown");
        }
        return std::exchange(*answer, {});  // read once; the call may stay listed a while
    }

private:
    std::mutex                 mutex;
    std::condition_variable    changed;
    std::optional<std::string> answer;
    std::atomic<bool>          abandoned{false};
};

/// What the sessions of a service share: its tools, its observer and the way onto the application's context.
/// The calls waiting for the application's context at once. A call that timed out stays queued until the application
/// runs it; this bounds what an unresponsive application accumulates.
inline constexpr std::size_t maxQueuedCalls = 64;

struct Host {
    std::shared_ptr<const std::vector<Tool>> tools;
    Options                                  options;
    std::function<void(Task)>                post;  // app.spawn, only under `mutex` while `closed` is false
    std::mutex                               mutex;
    std::set<std::shared_ptr<PendingCall>>   pending;
    bool                                     closed = false;
    std::atomic<std::size_t>                 sessions{0};
    std::atomic<std::size_t>                 queued{0};  ///< The tasks of calls that were posted and not yet destroyed.

    /// Refuses further calls and ends those that wait.
    void close() {
        const std::scoped_lock lock{mutex};
        closed = true;
        for (const auto& call : pending)
            call->abandon(bridge_code::cancelled, "The MCP service closed; the effect of the call is unknown");
    }

    /// Runs the tool and reports it. On the application's context.
    std::string run(const Tool& tool, const std::string& arguments, const Call& context) {
        CallReport  report{.tool       = context.tool,
                           .session    = context.session,
                           .client     = context.client,
                           .visibility = context.visibility,
                           .duration   = {},
                           .succeeded  = false,
                           .code       = {},
                           .arguments  = options.reportArguments ? arguments : std::string{}};
        const auto  start = std::chrono::steady_clock::now();
        std::string result;
        const auto  failed = [&](std::string_view code, std::string_view message) {
            report.code = code;
            result      = errorResult(code, message);
        };
        try {
            const auto value = tool.invoke(arguments, context);
            result           = "{\"content\":[{\"type\":\"text\",\"text\":" + json::quote(value.text) + "}]"
                               + (value.structured.empty() ? "" : ",\"structuredContent\":" + value.structured) + ",\"isError\":false}";
            report.succeeded = true;
        } catch (const values::ValueError& error) {
            failed(bridge_code::malformed, error.what());
        } catch (const BridgeError& error) {
            failed(error.code(), error.what());
        } catch (const std::exception& error) {
            failed(bridge_code::generic, error.what());
        } catch (...) {
            failed(bridge_code::generic, "Unknown C++ exception");
        }
        report.duration = std::chrono::steady_clock::now() - start;
        if (options.onCall) {
            try {
                options.onCall(report);
            } catch (const std::exception& error) {
                log::warn("The MCP observer of '{}' failed: {}", report.tool, error.what());
            } catch (...) {
                log::warn("The MCP observer of '{}' failed", report.tool);
            }
        }
        return result;
    }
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
            call->abandon(bridge_code::cancelled, "The application did not run the call");
    }
};

// The tool lives in `host->tools`, which the task keeps alive.
inline Task performCall(Ticket ticket, std::shared_ptr<Host> host, const Tool* tool, std::string arguments, Call context) {
    if (!ticket.call->isAbandoned())
        ticket.call->complete(host->run(*tool, arguments, context));
    co_return;
}

/// The MCP protocol of one session. `receive` calls are serialized by the endpoint; `terminate` may come from any thread.
class Conversation {
public:
    explicit Conversation(std::shared_ptr<Host> service) : host(std::move(service)) { }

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
            return error(id, -32601, "Method not found");
        } catch (const std::exception& failure) {
            if (notification)
                return {};
            return error(id, invalid, failure.what());
        }
    }

    /// The transport ended this session: its calls end.
    void terminate() {
        const std::scoped_lock lock{mutex};
        terminated = true;
        for (const auto& pending : calls)
            pending->abandon(bridge_code::cancelled, "The MCP session ended; the effect of the call is unknown");
    }
    [[nodiscard]] bool isInitialized() const noexcept {
        return initialized;
    }
    [[nodiscard]] bool lastEnvelopeAccepted() const noexcept {
        return envelopeAccepted;
    }

private:
    std::shared_ptr<Host> host;
    std::size_t           number      = 0;
    std::string           client      = {};
    bool                  initialized = false, ready = false, envelopeAccepted = false;
    bool                  views = false;  // the client declared MCP Apps (ADR-030 section 5)

    std::mutex mutex;                     // `calls` and `terminated`
    // Owned, not weak: the last weak reference is released inside the standard library, which ThreadSanitizer does not see.
    std::vector<std::shared_ptr<PendingCall>> calls;
    bool                                      terminated = false;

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
        return reply(id,
                     "{\"protocolVersion\":" + json::quote(transport::protocolVersion) + ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":"
                         + json::quote(options.name) + ",\"version\":" + json::quote(options.version) + "}"
                         + (options.instructions.empty() ? "" : ",\"instructions\":" + json::quote(options.instructions)) + "}");
    }

    /// A session without MCP Apps has a textual catalogue: the tools of the model, without `_meta.ui`.
    [[nodiscard]] bool offered(const Tool& tool) const {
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
                list += ",\"_meta\":{\"ui\":{\"visibility\":[" + audiences + "]}}";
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
            .tool       = name,
            .session    = number,
            .client     = client,
            .visibility = {found->exposed.model, found->exposed.app}
        };
        auto pending = std::make_shared<PendingCall>();
        {
            const std::scoped_lock lock{mutex};
            std::erase_if(calls, [](const auto& call) {
                return call.use_count() == 1;  // answered: no one else holds it
            });
            calls.push_back(pending);
            if (terminated)
                pending->abandon(bridge_code::cancelled, "The MCP session ended");
        }
        {
            const std::scoped_lock lock{host->mutex};
            host->pending.insert(pending);
            if (host->closed)
                pending->abandon(bridge_code::cancelled, "The MCP service is closing");
            else if (host->queued >= maxQueuedCalls)
                pending->abandon(bridge_code::generic, "The application has too many calls waiting; this one did not start");
            else {
                try {
                    host->post(performCall(Ticket{pending, host}, host, found, std::move(arguments), std::move(context)));
                } catch (...) {
                    host->pending.erase(pending);  // nothing will wait for it
                    throw;
                }
            }
        }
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
              token(transport::nonce()),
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
    auto host     = std::make_shared<detail::Host>();
    host->tools   = app.mcpCatalog().snapshot();
    host->options = std::move(options);
    host->post    = [&app](Task task) {
        static_cast<void>(app.spawn(std::move(task)));
    };
    for (const auto& tool : *host->tools)
        if (!tool.exposed.view.empty())
            throw std::invalid_argument("The MCP tool '" + tool.name + "' names the view '" + tool.exposed.view + "', which the application does not have");
    auto service = std::make_unique<Service>(host, host->options.directory);
    app.mcpCatalog().commit(host->tools);  // the listener is open: a failure before this leaves the catalogue to complete
    app.closeOnShutdown(service->owner(), service->closer());
    return service;
}

}  // namespace webfront::mcp
