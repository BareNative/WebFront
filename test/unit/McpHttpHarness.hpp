// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — tests/unit
// Role: A raw loopback client of an MCP listener and the HTTP refusals of ADR-025, replayed against every facade.
// Thread: bridge-io | Alloc: unrestricted
// LLM: test helper; add a facade by calling checkHttpRefusals on its listener

#pragma once
#include <webfront/mcp/transport/Http.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cctype>
#include <chrono>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace webfront::test::mcp {
namespace transport = webfront::mcp::transport;

struct Reply {
    int         status = 0;
    std::string head, body;
    std::string header(std::string_view name) const {
        std::istringstream lines{head};
        std::string        line;
        const auto         lower = [](std::string text) {
            std::ranges::transform(text, text.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return text;
        };
        while (std::getline(lines, line)) {
            const auto colon = line.find(':');
            if (colon == std::string::npos || lower(line.substr(0, colon)) != lower(std::string(name)))
                continue;
            auto value = line.substr(colon + 1);
            while (!value.empty() && value.front() == ' ')
                value.erase(0, 1);
            while (!value.empty() && (value.back() == '\r' || value.back() == ' '))
                value.pop_back();
            return value;
        }
        return {};
    }
};

/// One request on a new connection, read until the listener closes it.
inline Reply roundTrip(unsigned short port, std::string_view bytes) {
    using webfront::bdd::require;
    [[maybe_unused]] transport::Runtime runtime;
    transport::Socket                   peer{transport::createSocket()};
    const auto                          address = transport::address(port);
    require(::connect(peer.value, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0);
    transport::send(peer.value, bytes);
    std::string text;
    const auto  start    = std::chrono::steady_clock::now();
    const auto  deadline = start + std::chrono::seconds{10};
    bool        closed   = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!transport::wait(peer.value, POLLIN, 50))
            continue;
        char       buffer[4096];
        const auto count = transport::SocketRead{}(peer.value, buffer, sizeof buffer);
        if (count <= 0) {
            closed = true;
            break;
        }
        text.append(buffer, static_cast<std::size_t>(count));
    }
    while (text.starts_with("HTTP/1.1 100"))
        text.erase(0, text.find("\r\n\r\n") + 4);
    Reply      result;
    const auto end = text.find("\r\n\r\n");
    if (end == std::string::npos) {  // an intermittent failure on Windows gives nothing else to work with (#1115)
        const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        std::cerr << "MCP reply without headers: " << text.size() << " bytes, " << (closed ? "connection closed" : "still open") << " after " << waited.count()
                  << " ms, request \"" << bytes.substr(0, bytes.find('\r')) << "\", received \"" << text.substr(0, 200) << "\"" << std::endl;
    }
    require(end != std::string::npos);
    result.head   = text.substr(0, end);
    result.body   = text.substr(end + 4);
    result.status = std::stoi(text.substr(9, 3));
    return result;
}

/// A well-formed `POST /mcp`; `extra` adds headers, each ending with CRLF.
inline std::string post(unsigned short port, std::string_view bearer, std::string_view body, std::string_view extra = {}) {
    return "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nAuthorization: Bearer " + std::string(bearer)
           + "\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\nContent-Length: " + std::to_string(body.size()) + "\r\n"
           + std::string(extra) + "\r\n" + std::string(body);
}

inline constexpr std::string_view initialize =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})";
inline constexpr std::string_view initializedNotification = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
inline constexpr std::string_view listTools               = R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})";

/// Opens an MCP session and returns its identifier.
inline std::string openSession(unsigned short port, std::string_view token, std::string_view hello = initialize) {
    using webfront::bdd::require;
    const auto first = roundTrip(port, post(port, token, hello));
    require(first.status == 200);
    const auto session = first.header("Mcp-Session-Id");
    require(session.size() == 32);
    require(roundTrip(port, post(port, token, initializedNotification, "Mcp-Session-Id: " + session + "\r\n")).status == 202);
    return session;
}

/// The refusals of ADR-025 (points 3 and 4) that the headers decide, against a listening facade.
inline void checkHttpRefusals(unsigned short port, std::string_view token) {
    using webfront::bdd::require;
    const auto host    = "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
    const auto bearer  = "Authorization: Bearer " + std::string(token) + "\r\n";
    const auto json    = std::string{"Content-Type: application/json\r\nAccept: application/json\r\n"};
    const auto length  = std::string{"Content-Length: 2\r\n"};
    const auto request = [&](std::string_view line, const std::string& headers) {
        return roundTrip(port, std::string(line) + " HTTP/1.1\r\n" + headers + "\r\n{}").status;
    };
    require(request("POST /mcp", "Host: example.com\r\n" + bearer + json + length) == 421);
    require(request("POST /mcp", host + "Origin: http://127.0.0.1\r\n" + bearer + json + length) == 403);
    require(request("POST /mcp", host + "Sec-Fetch-Site: cross-site\r\n" + bearer + json + length) == 403);
    require(request("POST /mcp", host + "Sec-Fetch-Mode: no-cors\r\n" + bearer + json + length) == 403);
    // Sent alone by the `fetch` of Node.js, hence by VS Code: the request reaches the session, with the token only.
    require(roundTrip(port, post(port, token, initialize, "Sec-Fetch-Mode: cors\r\n")).status == 200);
    require(request("POST /mcp", host + "Sec-Fetch-Mode: cors\r\n" + json + length) == 401);
    require(request("POST /other", host + bearer + json + length) == 404);
    require(request("GET /mcp", host + bearer) == 405);
    require(request("OPTIONS /mcp", host + bearer) == 405);
    require(request("POST /mcp", host + json + length) == 401);
    require(request("POST /mcp", host + "Authorization: Bearer " + std::string(64, '0') + "\r\n" + json + length) == 401);
    require(request("POST /mcp", host + bearer + "Content-Type: text/plain\r\nAccept: application/json\r\n" + length) == 415);
    require(request("POST /mcp", host + bearer + "Content-Type: application/json\r\nAccept: text/html\r\n" + length) == 406);
    require(request("POST /mcp", host + bearer + json) == 411);
    require(request("POST /mcp", host + bearer + json + "Content-Length: 1000000\r\n") == 413);
    require(request("POST /mcp", host + bearer + json + "Transfer-Encoding: chunked\r\n") == 501);
    const auto session = "Mcp-Session-Id: " + openSession(port, token) + "\r\n";
    require(roundTrip(port, post(port, token, listTools, "MCP-Protocol-Version: 1999-01-01\r\n" + session)).status == 400);
    require(roundTrip(port, post(port, token, listTools, "Mcp-Session-Id: " + std::string(32, 'f') + "\r\n")).status == 404);
}
}  // namespace webfront::test::mcp
