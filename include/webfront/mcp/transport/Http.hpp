// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-11-22
//
// WebFront — mcp/transport
// Role: MCP over Streamable HTTP on a loopback listener of its own, shared by the automation and application MCPs.
// Thread: worker-safe | Alloc: unrestricted
// LLM: security sensitive; every request is screened on headers before its body is read

// MCP over Streamable HTTP, served by the application itself on its own loopback listener (ADR-025, ADR-030 section 4).
//
// `Server` listens on 127.0.0.1 only, on a port of its own (never the page's), and answers one path, `/mcp`, with the
// protocol of its facade: JSON responses only, no server stream. Every request is screened on its headers before its body
// is read: exact `Host` (DNS rebinding), no `Origin` nor `Sec-Fetch-*` other than `Sec-Fetch-Mode: cors` (web pages), then a Bearer token compared in
// constant time, then the media types and the announced length. The token is written with the URL in `mcp.json`, a
// private client configuration in the facade's private directory. Admission bounds the peers that have not authenticated:
// a bounded queue of unauthenticated peers with a two-second deadline, and separate workers for the authenticated
// requests. When the listener closes (its facade closed, or `stop()`), the clients it had accepted, or that wait in its
// backlog, have up to a second to complete their requests, which are then answered instead of reset.
//
// This component compiles in a distribution build: the guard of ADR-025 (point 8) is on the automation's entry points.

#pragma once
#include "../../http/HTTPServer.hpp"
#include "Json.hpp"
#include "Sockets.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <concepts>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::mcp::transport {
/// The MCP revision of this profile, checked in `MCP-Protocol-Version` once a session is initialized.
inline constexpr std::string_view protocolVersion = "2025-11-25";
/// The request line and the headers, together.
inline constexpr std::size_t headerLimit = 8192;
/// The MCP sessions one listener keeps; the least recently used is evicted beyond.
inline constexpr std::size_t maxSessions = 16;
/// The name of the client configuration file in the private directory.
inline constexpr const char* configurationFile = "mcp.json";

/// An HTTP answer; the server adds `Content-Length` and `Connection: close` (one request per connection).
struct Answer {
    int                                              status = 200;
    std::vector<std::pair<std::string, std::string>> headers{};
    std::string                                      body{};

    static std::string_view reason(int status) {
        switch (status) {
            case 100:
                return "Continue";
            case 200:
                return "OK";
            case 202:
                return "Accepted";
            case 204:
                return "No Content";
            case 400:
                return "Bad Request";
            case 401:
                return "Unauthorized";
            case 403:
                return "Forbidden";
            case 404:
                return "Not Found";
            case 405:
                return "Method Not Allowed";
            case 406:
                return "Not Acceptable";
            case 411:
                return "Length Required";
            case 413:
                return "Content Too Large";
            case 415:
                return "Unsupported Media Type";
            case 421:
                return "Misdirected Request";
            case 431:
                return "Request Header Fields Too Large";
            case 501:
                return "Not Implemented";
            case 503:
                return "Service Unavailable";
            default:
                return "Internal Server Error";
        }
    }
    std::string serialize() const {
        std::string text = "HTTP/1.1 " + std::to_string(status) + " " + std::string(reason(status)) + "\r\n";
        for (const auto& [name, value] : headers)
            text += name + ": " + value + "\r\n";
        if (!body.empty())
            text += "Content-Type: application/json\r\n";
        // HTTP forbids Content-Length on a 204 answer, even a zero one (RFC 9110, 8.6).
        if (status != 204)
            text += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        text += "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n";
        return text + body;
    }
};

/// A refusal of the transport, before any MCP message: a short JSON body that quotes nothing of the request.
inline Answer refusal(int status, std::string_view message) {
    return {.status = status, .headers = {}, .body = "{\"error\":" + json::quote(message) + "}"};
}

namespace detail {
inline std::string trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    return std::string(text);
}
inline std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}
/// The single value of a header; empty when it is missing, nullopt when it is repeated.
inline std::optional<std::string> single(const http::Request& request, std::string_view name) {
    const auto values = request.getHeadersValues(name);
    if (values.size() > 1)
        return std::nullopt;
    return values.empty() ? std::string{} : trimmed(values.front());
}
inline bool present(const http::Request& request, std::string_view name) {
    return !request.getHeadersValues(name).empty();
}
/// Whether the `Accept` headers accept `application/json`. As RFC 9110 (12.5.1) requires, the quality that applies is the one
/// of the most specific matching range: `application/json`, then `application/*`, then `*/*`. A quality of zero refuses, so
/// `application/json;q=0, */*` refuses JSON; `application/jsonp` matches nothing.
inline bool acceptsJson(const http::Request& request) {
    int  specificity = 0;  // of the range that applies so far: 3 exact, 2 application/*, 1 */*, 0 none
    bool accepted    = false;
    for (const auto& header : request.getHeadersValues("Accept")) {
        std::string_view rest{header};
        while (!rest.empty()) {
            const auto comma = rest.find(',');
            const auto item  = rest.substr(0, comma);
            rest             = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            const auto semi  = item.find(';');
            const auto type  = lower(trimmed(item.substr(0, semi)));
            const int  level = type == "application/json" ? 3 : type == "application/*" ? 2 : type == "*/*" ? 1 : 0;
            if (level == 0)
                continue;
            bool refused = false;
            for (auto parameters = semi == std::string_view::npos ? std::string_view{} : item.substr(semi + 1); !parameters.empty();) {
                const auto next      = parameters.find(';');
                const auto parameter = trimmed(parameters.substr(0, next));
                parameters           = next == std::string_view::npos ? std::string_view{} : parameters.substr(next + 1);
                const auto equals    = parameter.find('=');
                if (equals == std::string::npos || lower(trimmed(std::string_view(parameter).substr(0, equals))) != "q")
                    continue;
                const auto quality = trimmed(std::string_view(parameter).substr(equals + 1));
                // A quality is 0 to 1 with up to three decimals: any non-zero digit makes it acceptable.
                refused = quality.find_first_of("123456789") == std::string::npos;
            }
            // A more specific range overrides a less specific one; between ranges of the same level, a refusal wins.
            if (level > specificity) {
                specificity = level;
                accepted    = !refused;
            } else if (level == specificity && refused)
                accepted = false;
        }
    }
    return accepted;
}
}  // namespace detail

/// What the headers alone decide: a refusal, or the length of the body to read before the request is handled.
struct Screening {
    std::optional<Answer> refusal{};
    std::size_t           length          = 0;
    bool                  expectsContinue = false;
};

/// Decides on the headers of a request, before its body is read: path, `Host`, `Origin` and `Sec-Fetch-*`, method,
/// the Bearer token, then the media types and the announced length of a `POST`. `port` is the listener's own.
inline Screening screen(const http::Request& request, unsigned short port, std::string_view token, bool authentication = true) {
    using detail::lower;
    // DNS rebinding: a name that resolves to 127.0.0.1 still carries its own Host. Only the two loopback spellings pass.
    const auto host  = detail::single(request, "Host");
    const auto local = ":" + std::to_string(port);
    if (!host || (lower(*host) != "127.0.0.1" + local && lower(*host) != "localhost" + local))
        return {.refusal = refusal(421, "This listener answers 127.0.0.1 and localhost only")};
    // A browser sends Origin on every POST, and Sec-Fetch-Site beside the other Sec-Fetch-* to a loopback URL: no web page
    // may reach the route, the application's own page included. A native MCP client sends neither, but the `fetch` of
    // Node.js, and of the editors built on it (VS Code), adds `Sec-Fetch-Mode: cors` alone: that header and value pass.
    if (detail::present(request, "Origin") || std::ranges::any_of(request.headers, [](const auto& header) {
            const auto name = detail::lower(header.name);
            return name.starts_with("sec-fetch-") && !(name == "sec-fetch-mode" && header.value == "cors");
        }))
        return {.refusal = refusal(403, "Requests from web pages are refused")};
    if (request.uri != "/mcp")
        return {.refusal = refusal(404, "Not found")};
    using Method = http::Request::Method;
    if (request.method != Method::Post && request.method != Method::Delete) {
        // GET has no server stream in this profile; OPTIONS (a CORS preflight) gets no Access-Control-* header either.
        auto answer = refusal(405, "This MCP endpoint accepts POST and DELETE");
        answer.headers.emplace_back("Allow", "POST, DELETE");
        return {.refusal = std::move(answer)};
    }
    const auto authorization = detail::single(request, "Authorization");
    bool       authorized    = !authentication;
    if (authentication && authorization && !authorization->empty()) {
        const auto space = authorization->find(' ');
        if (space != std::string::npos && lower(authorization->substr(0, space)) == "bearer")
            authorized = sameToken(detail::trimmed(std::string_view(*authorization).substr(space + 1)), token);
    }
    if (!authorized) {
        auto answer = refusal(401, "A valid Bearer token is required");
        answer.headers.emplace_back("WWW-Authenticate", "Bearer");
        return {.refusal = std::move(answer)};
    }
    if (detail::present(request, "Transfer-Encoding"))
        return {.refusal = refusal(501, "Chunked bodies are not supported")};
    const auto length = http::routing::contentLength(request);
    if (length == http::routing::malformedLength)
        return {.refusal = refusal(400, "Malformed Content-Length")};
    if (request.method == Method::Delete) {
        if (length && *length != 0)
            return {.refusal = refusal(400, "DELETE has no body")};
        return {};
    }
    const auto type = detail::single(request, "Content-Type");
    if (!type || lower(detail::trimmed(std::string_view(*type).substr(0, type->find(';')))) != "application/json")
        return {.refusal = refusal(415, "The body must be application/json")};
    if (!detail::acceptsJson(request))
        return {.refusal = refusal(406, "Accept must include application/json")};
    if (!length)
        return {.refusal = refusal(411, "Content-Length is required")};
    if (*length > messageLimit)
        return {.refusal = refusal(413, "The body exceeds " + std::to_string(messageLimit) + " bytes")};
    return {.refusal = std::nullopt, .length = static_cast<std::size_t>(*length), .expectsContinue = http::routing::expectsContinue(request)};
}

/// What a conversation makes of one message: its answer (none for a notification), or `wait`, which produces the answer
/// of a request that completes later. The endpoint calls `wait` once, after it released the session's lock, so that the
/// following messages of the session, a cancellation among them, are handled meanwhile; it never waits for a
/// notification. A wait ends when its facade closes (`closing`) or its session ends (`terminate`): the listener joins
/// its workers only after that. It also ends at the deadline the endpoint gives it, where it abandons the work and
/// answers so: a client that left cannot hold a worker. A disconnection alone cancels nothing (MCP).
struct Reply {
    std::optional<std::string>                                                 answer{};
    std::function<std::string(std::chrono::steady_clock::time_point deadline)> wait{};

    Reply() = default;
    Reply(std::optional<std::string> immediate) : answer(std::move(immediate)) { }
    /// The answer that `produce` gives once the request completes.
    static Reply later(std::function<std::string(std::chrono::steady_clock::time_point)> produce) {
        Reply reply;
        reply.wait = std::move(produce);
        return reply;
    }
};

/// What a listener serves. A facade owns its own catalogue and authority: two facades of one process share no token, no
/// MCP session and no private directory. `converse` creates the MCP protocol of a new session, whose identifier it gets.
/// A conversation takes one JSON-RPC message at a time (the endpoint serializes them) and says whether its `initialize`
/// succeeded and whether the last message had a valid envelope. `closed` stops the listener; `failed` reports that the
/// listener could not go on.
///
/// `closing` says the listener stops, for whatever reason: the facade ends its pending waits and from then on answers
/// without waiting. `terminate` says the same of one session, deleted or evicted. Both may be called from any thread,
/// while `receive` or a wait run on others.
template <typename Facade>
concept FacadeType = requires(Facade facade, const std::string& session, typename Facade::Conversation& conversation, std::string_view message) {
    { facade.converse(session) } -> std::same_as<std::unique_ptr<typename Facade::Conversation>>;
    { facade.closed() } -> std::convertible_to<bool>;
    facade.failed();
    { facade.closing() } noexcept;  // told from a destructor too
    conversation.terminate();
    { conversation.receive(message) } -> std::convertible_to<Reply>;
    { conversation.isInitialized() } -> std::convertible_to<bool>;
    { conversation.lastEnvelopeAccepted() } -> std::convertible_to<bool>;
};

/// How long the answer of a request is awaited by default (ADR-025, point 7).
inline constexpr std::chrono::seconds answerDeadline{30};

/// Until when an answer is written to its client. Waiting for it and writing it share one delay, counted from the moment
/// a worker took the request; an answer that used it all still has a short time to leave.
inline std::chrono::steady_clock::time_point writeDeadline(std::chrono::steady_clock::time_point taken, std::chrono::steady_clock::time_point answered) {
    return std::max<std::chrono::steady_clock::time_point>(taken + answerDeadline, answered + std::chrono::seconds{2});
}

/// The MCP sessions of a listener and the handling of a screened request. Thread-safe: the workers share it.
template <FacadeType Facade>
class Endpoint {
public:
    /// @param patience how long a deferred answer is awaited
    explicit Endpoint(std::shared_ptr<Facade> served, std::chrono::milliseconds patience = answerDeadline)
        : facade(std::move(served)), answerWithin(patience) { }

    /// Handles a request that `screen` accepted, with its whole body.
    Answer handle(const http::Request& request, std::string_view body) {
        const auto identifier = detail::single(request, "Mcp-Session-Id");
        if (!identifier)
            return refusal(400, "Mcp-Session-Id is repeated");
        // Every message of an initialized session, its termination included, names a supported revision (or none, which
        // MCP lets the server read as its default); a rejected one has no effect on the session.
        const auto negotiated       = detail::single(request, "MCP-Protocol-Version");
        const bool supportedVersion = negotiated && (negotiated->empty() || *negotiated == protocolVersion);
        const auto unsupported      = [] {
            return rpcError(400, -32600, "Unsupported MCP-Protocol-Version; this server supports " + std::string(protocolVersion));
        };
        if (request.method == http::Request::Method::Delete) {
            if (identifier->empty())
                return refusal(400, "DELETE needs Mcp-Session-Id");
            if (!known(*identifier))
                return refusal(404, "Unknown or terminated MCP session");
            if (!supportedVersion)
                return unsupported();
            std::shared_ptr<Conversation> ended;
            {
                const std::scoped_lock lock{mutex};
                const auto             found = conversations.find(*identifier);
                if (found == conversations.end())
                    return refusal(404, "Unknown or terminated MCP session");
                ended = std::move(found->second);
                conversations.erase(found);
            }
            ended->mcp->terminate();
            return {.status = 204};
        }
        const auto start = body.find_first_not_of(" \t\r\n");
        if (start != std::string_view::npos && body[start] == '[')
            return rpcError(400, -32600, "Batches are not supported");
        std::string method;
        bool        isRequest = false;
        try {
            const Object message{body};
            method    = message.has("method") ? message.string("method") : std::string{};
            isRequest = message.has("id") && message.has("method");
            if (!message.has("method")) {
                // A response of the client: this server sends no request, so there is nothing to route it to. It is
                // still checked: a JSON-RPC 2.0 response with an id and exactly one of result and error.
                if (message.string("jsonrpc") != "2.0" || !message.has("id") || message.has("result") == message.has("error"))
                    return rpcError(400, -32600, "Expected a JSON-RPC 2.0 request, notification or response");
                if (identifier->empty())
                    return rpcError(400, -32600, "Missing Mcp-Session-Id");
                if (!known(*identifier))
                    return refusal(404, "Unknown or terminated MCP session");
                return supportedVersion ? Answer{.status = 202} : unsupported();
            }
        } catch (const std::exception& failure) {
            return rpcError(400, -32700, failure.what());
        }
        if (identifier->empty()) {
            if (method != "initialize" || !isRequest)
                return rpcError(400, -32600, "Missing Mcp-Session-Id: initialize first");
            const auto created      = nonce().substr(0, 32);
            auto       conversation = std::make_shared<Conversation>(facade->converse(created));
            // A protocol that reads the headers of the request that opens its session gets them before the message.
            if constexpr (requires { conversation->mcp->opening(request); })
                conversation->mcp->opening(request);
            // The session exists only once its protocol accepted initialize: a deferred answer is awaited first.
            Reply first = conversation->mcp->receive(body);
            if (first.wait)
                first.answer = first.wait(std::chrono::steady_clock::now() + answerWithin);
            auto& response = first.answer;
            if (!response)
                return rpcError(400, -32600, "initialize is a request");
            Answer answer{.status = 200, .headers = {}, .body = std::move(*response)};
            // The answer quotes the request's id and may exceed the request limit: success is read from the profile.
            if (conversation->mcp->isInitialized()) {
                answer.headers.emplace_back("Mcp-Session-Id", created);
                std::shared_ptr<Conversation> evicted;
                {
                    const std::scoped_lock lock{mutex};
                    if (conversations.size() >= maxSessions) {
                        const auto oldest = std::ranges::min_element(conversations, {}, [](const auto& item) {
                            return item.second->used;
                        });
                        evicted           = std::move(oldest->second);
                        conversations.erase(oldest);
                    }
                    // The time initialize waited is not a time without activity.
                    conversation->used = std::chrono::steady_clock::now();
                    conversations.emplace(created, std::move(conversation));
                }
                if (evicted)
                    evicted->mcp->terminate();
            }
            return answer;
        }
        std::shared_ptr<Conversation> conversation;
        {
            const std::scoped_lock lock{mutex};
            const auto             found = conversations.find(*identifier);
            if (found == conversations.end())
                return rpcError(404, -32600, "Unknown or terminated MCP session");
            if (!supportedVersion)
                return unsupported();
            conversation = found->second;
        }
        Reply reply;
        {
            const std::scoped_lock lock{conversation->mutex};
            reply = conversation->mcp->receive(body);
            // Only an accepted message counts as activity for the eviction of the least recently used session: a supported
            // revision and a valid JSON-RPC envelope. `used` is only ever written and read under the registry's lock.
            if (conversation->mcp->lastEnvelopeAccepted()) {
                const std::scoped_lock registry{mutex};
                conversation->used = std::chrono::steady_clock::now();
            }
        }
        if (reply.wait && isRequest)
            reply.answer = reply.wait(std::chrono::steady_clock::now() + answerWithin);
        if (!reply.answer)
            return {.status = 202};
        return {.status = 200, .headers = {}, .body = std::move(*reply.answer)};
    }
    /// The number of live MCP sessions.
    std::size_t sessions() const {
        const std::scoped_lock lock{mutex};
        return conversations.size();
    }

private:
    struct Conversation {
        explicit Conversation(std::unique_ptr<typename Facade::Conversation> protocol) : mcp(std::move(protocol)) { }
        std::mutex                                     mutex;
        std::unique_ptr<typename Facade::Conversation> mcp;
        std::chrono::steady_clock::time_point          used = std::chrono::steady_clock::now();
    };
    std::shared_ptr<Facade>                              facade;
    std::chrono::milliseconds                            answerWithin;
    mutable std::mutex                                   mutex;
    std::map<std::string, std::shared_ptr<Conversation>> conversations;

    bool known(const std::string& identifier) const {
        const std::scoped_lock lock{mutex};
        return conversations.contains(identifier);
    }
    static Answer rpcError(int status, int code, std::string_view message) {
        return {.status  = status,
                .headers = {},
                .body    = "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":" + std::to_string(code) + ",\"message\":" + json::quote(message) + "}}"};
    }
};

/// The client configuration of an instance: its URL and its token. `name` names the server for the client.
inline std::string clientConfiguration(std::string_view url, std::string_view token, std::string_view name = "webfront", bool authentication = true) {
    std::string server = "{\"type\":" + json::quote("http") + ",\"url\":" + json::quote(url);
    if (authentication)
        server += ",\"headers\":"
                  + objectJson({
                      {"Authorization", json::quote("Bearer " + std::string(token))}
        });
    server += "}";
    return "{\n  \"mcpServers\": {\n    " + json::quote(name) + ": " + server + "\n  }\n}\n";
}

/// A Bearer token a client can send back unchanged: 32 to 1024 visible ASCII characters, without spaces.
/// @throws std::invalid_argument otherwise
inline void validateToken(std::string_view token) {
    if (token.size() < 32 || token.size() > 1024 || !std::ranges::all_of(token, [](unsigned char c) {
            return c >= 0x21 && c <= 0x7e;
        }))
        throw std::invalid_argument("MCP token must contain 32 to 1024 visible ASCII characters without spaces");
}

/// A failure to bind or listen on the requested MCP port; retains the native error code.
class BindError : public std::system_error {
public:
    BindError(std::error_code cause, unsigned short port) : std::system_error(cause, "WebFront cannot listen for MCP on 127.0.0.1:" + std::to_string(port)) { }
    /// Whether the native error reports that the requested port is already in use.
    [[nodiscard]] bool addressInUse() const noexcept {
#ifdef _WIN32
        return code().value() == WSAEADDRINUSE;
#else
        return code().value() == EADDRINUSE;
#endif
    }
};

/// The loopback listener of one facade. It writes `mcp.json` into `directory` (an existing private directory, of this
/// facade alone) and removes it when it stops. A closed facade stops it; so does `stop()`. Either answers the connected
/// clients first.
template <FacadeType Facade>
class Server {
public:
    /// @param served the facade, kept alive by the listener
    /// @param name the name of the server in the client configuration
    /// @param secret the Bearer token every request must carry; nullopt serves without authentication
    /// @param port 0 lets the OS choose; a chosen port is never replaced: when it is taken the constructor throws
    /// @param patience how long a deferred answer is awaited
    /// @throws std::system_error naming the address, the port and the cause when the listener cannot be bound
    Server(std::shared_ptr<Facade>      served,
           const std::filesystem::path& directory,
           std::string_view             name,
           std::optional<std::string>   secret,
           unsigned short               port     = 0,
           std::chrono::milliseconds    patience = answerDeadline)
        : facade(std::move(served)),
          endpoint(facade, patience),
          authenticate(secret.has_value()),
          token(checkedToken(std::move(secret))),
          listener(createSocket()),
          boundPort(bind(listener, port)),
          address("http://127.0.0.1:" + std::to_string(boundPort) + "/mcp"),
          file(directory / configurationFile) {
        nonblocking(listener.value);
        writeEndpoint(file, clientConfiguration(address, token, name, authenticate));
        try {
            worker = std::jthread([this](std::stop_token stop) {
                try {
                    serve(stop);
                } catch (...) {  // whatever the facade throws: an exception leaving a thread would end the program
                    listener.reset();
                    withdraw();
                    try {
                        facade->failed();
                    } catch (...) {  // the listener is over; nothing is left to tell
                    }
                }
            });
        } catch (...) {
            withdraw();  // no listener serves it: the configuration, with its token, must not stay
            throw;
        }
    }
    Server(const Server&)            = delete;
    Server& operator=(const Server&) = delete;
    ~Server() {
        stop();
    }
    /// `http://127.0.0.1:PORT/mcp`.
    const std::string& url() const {
        return address;
    }
    unsigned short port() const {
        return boundPort;
    }
    /// The private client configuration (`mcp.json`), which holds the token.
    const std::filesystem::path& configuration() const {
        return file;
    }
    /// Closes the listener, removes `mcp.json`, serves the requests that the clients already connected complete within a
    /// second, and waits for the requests in progress. Idempotent.
    void stop() {
        worker.request_stop();
        if (worker.joinable())
            worker.join();
        withdraw();
    }

private:
    [[maybe_unused]] Runtime runtime;
    std::shared_ptr<Facade>  facade;
    Endpoint<Facade>         endpoint;
    bool                     authenticate;
    std::string              token;
    Socket                   listener;
    unsigned short           boundPort;
    std::string              address;
    std::filesystem::path    file;
    std::once_flag           withdrawn;
    std::jthread             worker;

    // The workers of the authenticated requests, and a few more for the messages that never wait (a notification, a
    // response, a DELETE): a cancellation still reaches a listener whose workers all wait for their calls.
    static constexpr std::size_t maxConnections = 32, controlReserve = 8, maxPending = 64;
    // How long a closing listener still serves the requests of the clients it had accepted.
    static constexpr std::chrono::milliseconds closingGrace{1000};
    // Enough reads of 4 KiB for the largest acceptable request: its headers and a body of `messageLimit` bytes.
    static constexpr std::size_t wholeRequestReads = (headerLimit + messageLimit) / 4096 + 2;
    struct Connection {
        std::atomic<bool> finished{false};
        std::jthread      thread;
    };
    // An unauthenticated peer owns a bounded buffer and a descriptor, never a worker. Its headers, then its body, must
    // arrive within two seconds of its connection; a refused peer is drained until then so that the client reads its
    // answer instead of a reset.
    struct Pending {
        Socket                                socket;
        http::Request                         request{};
        std::size_t                           headerBytes = 0;
        std::optional<Screening>              screening{};
        std::string                           body{};
        bool                                  refused  = false;
        std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
        explicit Pending(Handle handle) : socket(handle) {
            nonblocking(handle);
        }
    };

    static std::string checkedToken(std::optional<std::string> secret) {
        if (!secret)
            return {};
        validateToken(*secret);
        return std::move(*secret);
    }
    void withdraw() noexcept {
        // A reader on Windows (readEndpoint does not share deletion) delays the removal briefly; it is retried.
        std::call_once(withdrawn, [this] {
            removeWithRetry(file);
            removeWithRetry(file.string() + ".new");
        });
    }
    static void endWrites(Handle socket) noexcept {
#ifdef _WIN32
        ::shutdown(socket, SD_SEND);
#else
        ::shutdown(socket, SHUT_WR);
#endif
    }
    static unsigned short bind(Socket& socket, unsigned short requested) {
#ifdef _WIN32
        const BOOL exclusive = TRUE;
        (void)::setsockopt(socket.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#else
        const int reuse = 1;  // rebinding a chosen port after a restart; POSIX still refuses a port in use
        (void)::setsockopt(socket.value, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
        auto address = transport::address(requested);
        if (::bind(socket.value, reinterpret_cast<const sockaddr*>(&address), sizeof address) || ::listen(socket.value, 16)) {
            const std::error_code cause{socketError(), std::system_category()};
            throw BindError(cause, requested);
        }
#ifdef _WIN32
        int size = sizeof address;
#else
        socklen_t size = sizeof address;
#endif
        if (::getsockname(socket.value, reinterpret_cast<sockaddr*>(&address), &size))
            throw std::system_error(std::error_code{socketError(), std::system_category()}, "Cannot discover the MCP port");
        return ntohs(address.sin_port);
    }
    // A refusal fits in the empty send buffer of a fresh peer: never wait on an unauthenticated client.
    static void refuse(Pending& peer, const Answer& answer) {
        (void)SocketWrite{}(peer.socket.value, answer.serialize());
        endWrites(peer.socket.value);
        peer.refused = true;
    }
    // Feeds received bytes to a peer; returns true when its request is complete and accepted.
    bool feed(Pending& peer, std::string_view chunk) {
        if (!peer.screening) {
            try {
                const char* stop  = peer.request.consume(chunk.data(), chunk.data() + chunk.size());
                peer.headerBytes += static_cast<std::size_t>(stop - chunk.data());
                if (peer.headerBytes > headerLimit) {
                    refuse(peer, refusal(431, "The headers exceed " + std::to_string(headerLimit) + " bytes"));
                    return false;
                }
                if (!peer.request.completed())
                    return false;
                chunk.remove_prefix(static_cast<std::size_t>(stop - chunk.data()));
            } catch (const http::BadRequestException&) {
                refuse(peer, refusal(400, "Malformed HTTP request"));
                return false;
            }
            auto screening = screen(peer.request, boundPort, token, authenticate);
            if (screening.refusal) {
                refuse(peer, *screening.refusal);
                return false;
            }
            if (screening.expectsContinue && chunk.size() < screening.length)
                (void)SocketWrite{}(peer.socket.value, "HTTP/1.1 100 Continue\r\n\r\n");
            peer.screening = std::move(screening);
        }
        peer.body.append(chunk.substr(0, std::min(chunk.size(), peer.screening->length - peer.body.size())));
        return peer.body.size() == peer.screening->length;
    }
    void serve(std::stop_token stop) {
        std::list<Connection> connections;
        std::list<Pending>    pending;
        // Told once, before anything joins the workers (the connections are destroyed last, on a failure too): a wait
        // for a message the closed listener could not receive would never end.
        struct Closing {
            Facade& served;
            bool    told = false;
            void    tell() {
                if (!std::exchange(told, true))
                    served.closing();
            }
            ~Closing() {
                tell();
            }
        };
        struct Revoke {
            Server& owner;
            ~Revoke() {
                owner.listener.reset();
                owner.withdraw();
            }
        } revoke{*this};
        Closing closingFacade{*facade};
        while (!stop.stop_requested() && !facade->closed())
            step(connections, pending, true, std::chrono::steady_clock::time_point::max());
        // Closing (#720): a client connected before the listener closes is answered (a closed session says so) rather
        // than reset. The backlog is taken first, then the listener closes; the requests already sent are served for
        // a bounded time, whatever stopped the listener, since the session's closing also asks to stop it.
        for (std::size_t accepted = 0; accepted < maxPending && pending.size() < maxPending; ++accepted) {
            const auto handle = acceptSocket(listener.value);
            if (handle == invalid)
                break;
            pending.emplace_back(handle);
        }
        listener.reset();
        withdraw();
        closingFacade.tell();
        const auto closing = std::chrono::steady_clock::now() + closingGrace;
        while (!pending.empty() && std::chrono::steady_clock::now() < closing)
            step(connections, pending, false, closing);
        // A last pass without waiting: a request completed within the grace is served even if this thread ran late.
        for (auto& peer : pending)
            if (receive(connections, peer, wholeRequestReads))
                discard(peer);
    }
    // One round: reads the readable peers, dispatches their complete requests and, while `accepting`, takes a batch of
    // connections. A peer is closed at its deadline or at `limit`, after what it sent has been read: bytes left unread
    // would make the system answer it with a reset instead of the end of the stream.
    void step(std::list<Connection>& connections, std::list<Pending>& pending, bool accepting, std::chrono::steady_clock::time_point limit) {
        std::erase_if(connections, [](const Connection& connection) {
            return connection.finished.load();
        });
#ifdef _WIN32
        std::vector<WSAPOLLFD> items;
#else
        std::vector<pollfd> items;
#endif
        if (accepting)
            items.push_back({listener.value, POLLIN, 0});
        for (const auto& peer : pending)
            items.push_back({peer.socket.value, POLLIN, 0});
#ifdef _WIN32
        if (::WSAPoll(items.data(), static_cast<ULONG>(items.size()), 20) < 0)
            return;
#else
        if (::poll(items.data(), static_cast<nfds_t>(items.size()), 20) < 0)
            return;
#endif
        std::size_t index = accepting ? 1 : 0;
        for (auto peer = pending.begin(); peer != pending.end(); ++index) {
            // Read before the deadline applies: a request that arrived while this thread was not scheduled is served.
            bool keep = !items[index].revents || receive(connections, *peer, 1);
            // At its deadline, a peer is served if the rest of its request is already there; otherwise it is closed.
            if (keep && std::chrono::steady_clock::now() >= std::min(peer->deadline, limit)) {
                if (receive(connections, *peer, wholeRequestReads))
                    discard(*peer);
                keep = false;
            }
            if (keep)
                ++peer;
            else
                peer = pending.erase(peer);
        }
        // Drain a bounded batch, then serve the readable peers before accepting another batch.
        if (accepting && items.front().revents)
            for (std::size_t accepted = 0; accepted < maxPending; ++accepted) {
                const auto handle = acceptSocket(listener.value);
                if (handle == invalid)
                    break;
                if (pending.size() >= maxPending)
                    pending.pop_front();
                pending.emplace_back(handle);
            }
    }
    // Feeds a peer up to `reads` reads of what it already sent, without waiting. Returns whether it stays pending: false
    // once its request is dispatched, or when its client closed or failed.
    bool receive(std::list<Connection>& connections, Pending& peer, std::size_t reads) {
        char bytes[4096];
        for (std::size_t read = 0; read < reads; ++read) {
            const auto count = SocketRead{}(peer.socket.value, bytes, sizeof bytes);
            if (count == 0 || (count < 0 && !retryableSocketError(socketError())))
                return false;
            if (count < 0)
                return true;
            if (!peer.refused && feed(peer, std::string_view(bytes, static_cast<std::size_t>(count)))) {
                // The body is read here only when a reserved worker is all that is left.
                if (connections.size() >= maxConnections && (connections.size() >= maxConnections + controlReserve || !isControl(peer)))
                    refuse(peer, refusal(503, "The MCP listener is busy"));
                else {
                    dispatch(connections, peer);
                    return false;
                }
            }
        }
        return true;
    }
    static bool isControl(const Pending& peer) noexcept {
        if (peer.request.method == http::Request::Method::Delete)
            return true;
        try {
            const Object message{peer.body};
            return !message.has("id") || !message.has("method");
        } catch (const std::exception&) {
            return false;
        }
    }
    // Reads, without waiting, what a peer about to be closed has already sent.
    static void discard(Pending& peer) noexcept {
        char bytes[4096];
        for (int reads = 0; reads < 16; ++reads)
            if (SocketRead{}(peer.socket.value, bytes, sizeof bytes) <= 0)
                break;
    }
    void dispatch(std::list<Connection>& connections, Pending& peer) {
        auto&  connection = connections.emplace_back();
        Socket transfer{std::exchange(peer.socket.value, invalid)};
        try {
            connection.thread = std::jthread([this, handle = transfer.value, request = std::move(peer.request), body = std::move(peer.body), &connection] {
                respond(handle, request, body);
                connection.finished.store(true);
            });
            transfer.value    = invalid;
        } catch (const std::system_error&) {
            // No thread for this request: it is answered, and the listener goes on serving the others.
            connection.finished.store(true);
            (void)SocketWrite{}(transfer.value, refusal(503, "The MCP listener is busy").serialize());
            endWrites(transfer.value);
        } catch (...) {
            connection.finished.store(true);
            throw;
        }
    }
    void respond(Handle handle, const http::Request& request, const std::string& body) {
        Socket     peer{handle};
        const auto taken = std::chrono::steady_clock::now();
        Answer     answer;
        try {
            answer = endpoint.handle(request, body);
        } catch (...) {
            answer = refusal(500, "The MCP request failed");
        }
        try {
            send(peer.value, answer.serialize(), writeDeadline(taken, std::chrono::steady_clock::now()));
            endWrites(peer.value);
            // Let the client read the answer before the descriptor closes, without holding a worker for long.
            char       ignored[512];
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds{250};
            while (std::chrono::steady_clock::now() < until) {
                if (!waitUntil(peer.value, POLLIN, until))
                    continue;
                const auto count = SocketRead{}(peer.value, ignored, sizeof ignored);
                if (count == 0 || (count < 0 && !retryableSocketError(socketError())))
                    break;
            }
        } catch (const std::exception&) { }
    }
};
}  // namespace webfront::mcp::transport
