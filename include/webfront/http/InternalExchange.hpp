// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — http
// Role: One HTTP exchange over an internal connection of the server: what a view's resource scheme asks in place of a socket.
// Thread: worker-safe | Alloc: unrestricted
// LLM: blocking, for a worker thread, never the interface thread; the server end is the ordinary request pipeline

#pragma once

#if !defined(_WIN32)

    #include <cerrno>
    #include <charconv>
    #include <cstddef>
    #include <cstdint>
    #include <optional>
    #include <stdexcept>
    #include <string>
    #include <string_view>
    #include <system_error>
    #include <utility>
    #include <vector>

    #include <sys/socket.h>
    #include <unistd.h>

namespace webfront::http {

/// A request that came by no connection: a resource an embedded view asked through its engine's own scheme (ADR-017).
struct InternalRequest {
    std::string method = "GET";
    /// The request target: an absolute path, with its query ("/index.html", "/data?id=3").
    std::string target = "/";
    /// The `Host` the pipeline reads (it names the origin in a default Content-Security-Policy).
    std::string host = "app";
    /// The other fields, as the engine gave them (`Range`, `Content-Type`...). `Host`, `Connection` and `Content-Length`
    /// are written by the exchange and ignored here.
    std::vector<std::pair<std::string, std::string>> headers{};
    std::string                                      body{};
};

/// The answer of the server: the status, the fields and the whole body.
struct InternalResponse {
    int                                              status = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string                                      body;

    /// The first field of that name, compared without case.
    [[nodiscard]] std::optional<std::string_view> header(std::string_view name) const {
        for (const auto& [field, value] : headers)
            if (sameField(field, name))
                return value;
        return {};
    }

    [[nodiscard]] static bool sameField(std::string_view a, std::string_view b) {
        if (a.size() != b.size())
            return false;
        for (std::size_t index = 0; index < a.size(); ++index) {
            const auto lower = [](char c) {
                return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
            };
            if (lower(a[index]) != lower(b[index]))
                return false;
        }
        return true;
    }
};

namespace internal {

/// Closes the descriptor of an internal connection when the exchange ends, whatever ends it.
class InternalConnection {
public:
    explicit InternalConnection(int owned) : descriptor(owned) { }
    InternalConnection(const InternalConnection&)            = delete;
    InternalConnection& operator=(const InternalConnection&) = delete;
    ~InternalConnection() {
        if (descriptor >= 0)
            ::close(descriptor);
    }

    void send(std::string_view bytes) const {
        while (!bytes.empty()) {
    #if defined(MSG_NOSIGNAL)
            const auto sent = ::send(descriptor, bytes.data(), bytes.size(), MSG_NOSIGNAL);
    #else
            const auto sent = ::send(descriptor, bytes.data(), bytes.size(), 0);
    #endif
            if (sent < 0) {
                if (errno == EINTR)
                    continue;
                throw std::system_error(errno, std::generic_category(), "internal connection: send");
            }
            bytes.remove_prefix(static_cast<std::size_t>(sent));
        }
    }

    /// Appends what arrived to `into`; false at the end of the stream.
    bool receive(std::string& into) const {
        char buffer[16384];
        for (;;) {
            const auto count = ::recv(descriptor, buffer, sizeof buffer, 0);
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                throw std::system_error(errno, std::generic_category(), "internal connection: receive");
            }
            into.append(buffer, static_cast<std::size_t>(count));
            return count != 0;
        }
    }

private:
    int descriptor;
};

inline std::string_view trimmedField(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
        text.remove_suffix(1);
    return text;
}

/// The status and the fields of a response head (without its final empty line); nothing for what is not one.
inline std::optional<InternalResponse> parseResponseHead(std::string_view head) {
    InternalResponse response;
    const auto       lineEnd = head.find("\r\n");
    const auto       status  = head.substr(0, lineEnd);
    // "HTTP/1.1 200 OK"
    if (!status.starts_with("HTTP/1.") || status.size() < 12 || status[8] != ' ')
        return {};
    const auto code = status.substr(9, 3);
    if (std::from_chars(code.data(), code.data() + code.size(), response.status).ec != std::errc{} || response.status < 100)
        return {};
    auto rest = lineEnd == std::string_view::npos ? std::string_view{} : head.substr(lineEnd + 2);
    while (!rest.empty()) {
        const auto end   = rest.find("\r\n");
        const auto line  = rest.substr(0, end);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0)
            return {};
        response.headers.emplace_back(std::string(line.substr(0, colon)), std::string(trimmedField(line.substr(colon + 1))));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 2);
    }
    return response;
}

}  // namespace internal

/**
 * @brief Sends `request` over the internal connection `descriptor` (http::Server::openInternalConnection), reads the whole
 * answer and closes the connection. Blocking: call it from a worker thread, never from the interface thread of a toolkit.
 *
 * The answer is what the server gives a browser for the same request: the routes, the files of the providers, the ranges,
 * the decoded content of a compressed asset and the headers of the content policy. `maxBody` bounds what is kept of the
 * body: a longer answer throws std::length_error. A connection that ends before a complete answer throws
 * std::runtime_error; an I/O failure throws std::system_error.
 */
inline InternalResponse exchange(int descriptor, const InternalRequest& request, std::size_t maxBody = 256 * 1024 * 1024) {
    const internal::InternalConnection connection(descriptor);
    const auto                         refused = [](std::string_view text) {
        return text.find_first_of("\r\n") != std::string_view::npos;
    };
    if (request.method.empty() || request.target.empty() || request.target.front() != '/' || refused(request.method) || refused(request.target)
        || request.target.find(' ') != std::string::npos || refused(request.host))
        throw std::invalid_argument("internal connection: malformed request");
    std::string head = request.method + " " + request.target + " HTTP/1.1\r\nHost: " + request.host + "\r\nConnection: close\r\n";
    for (const auto& [field, value] : request.headers) {
        if (InternalResponse::sameField(field, "Host") || InternalResponse::sameField(field, "Connection")
            || InternalResponse::sameField(field, "Content-Length") || InternalResponse::sameField(field, "Transfer-Encoding")
            || InternalResponse::sameField(field, "Upgrade"))
            continue;
        if (field.empty() || refused(field) || field.find(':') != std::string::npos || refused(value))
            throw std::invalid_argument("internal connection: malformed header field");
        head += field + ": " + value + "\r\n";
    }
    if (!request.body.empty() || request.method == "POST")
        head += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";
    head += "\r\n";
    connection.send(head);
    connection.send(request.body);

    // The head, skipping the interim answers (100 Continue), then the body: by its announced length, or to the end of the
    // connection, which this exchange asked the server to close.
    std::string                     received;
    std::optional<InternalResponse> response;
    bool                            open = true;
    for (;;) {
        const auto end = received.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (!open)
                throw std::runtime_error("internal connection: closed before a complete response");
            if (received.size() > 1024 * 1024)
                throw std::length_error("internal connection: response head too large");
            open = connection.receive(received);
            continue;
        }
        response = internal::parseResponseHead(std::string_view(received).substr(0, end));
        if (!response)
            throw std::runtime_error("internal connection: malformed response");
        received.erase(0, end + 4);
        if (response->status >= 200)
            break;
    }
    const bool                 bodiless = request.method == "HEAD" || response->status == 204 || response->status == 304;
    std::optional<std::size_t> length;
    if (const auto announced = response->header("Content-Length")) {
        std::size_t value = 0;
        if (std::from_chars(announced->data(), announced->data() + announced->size(), value).ec != std::errc{})
            throw std::runtime_error("internal connection: malformed Content-Length");
        length = value;
    }
    if (bodiless)
        return std::move(*response);
    if (length && *length > maxBody)
        throw std::length_error("internal connection: response body too large");
    while (open && (!length || received.size() < *length)) {
        open = connection.receive(received);
        // Checked after each read, the last one included: a body framed by the end of the connection has no announced size.
        if (!length && received.size() > maxBody)
            throw std::length_error("internal connection: response body too large");
    }
    if (length) {
        if (received.size() < *length)
            throw std::runtime_error("internal connection: closed before the announced body");
        received.resize(*length);
    }
    response->body = std::move(received);
    return std::move(*response);
}

}  // namespace webfront::http

#endif  // !defined(_WIN32)
