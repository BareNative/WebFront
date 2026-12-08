// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-11-22
//
// WebFront — automation
// Role: The automation facade of the shared MCP transport: its protocol, its session and its token options (ADR-025, ADR-026).
// Thread: worker-safe | Alloc: unrestricted
// LLM: security sensitive; the HTTP screening and the listener are in mcp/transport/Http.hpp

// MCP over Streamable HTTP for the automation of a developer window (ADR-025): the shared loopback listener of
// mcp/transport/Http.hpp, serving the developer tools of `Mcp.hpp` for one automation session.

#pragma once
#if defined(WEBFRONT_DISTRIBUTION) && WEBFRONT_DISTRIBUTION
    #error "WebFront automation does not exist in a distribution build (WEBFRONT_DISTRIBUTION, ADR-025)"
#endif
#include "../mcp/transport/Http.hpp"
#include "Channel.hpp"
#include "Mcp.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace webfront::automation::mcphttp {
using webfront::mcp::transport::Answer;
using webfront::mcp::transport::BindError;
using webfront::mcp::transport::clientConfiguration;
using webfront::mcp::transport::configurationFile;
using webfront::mcp::transport::headerLimit;
using webfront::mcp::transport::maxSessions;
using webfront::mcp::transport::protocolVersion;
using webfront::mcp::transport::refusal;
using webfront::mcp::transport::screen;
using webfront::mcp::transport::Screening;

/// The automation facade: one conversation per MCP session over the same automation session, which closes the listener.
template <typename Backend>
class Facade {
public:
    using Conversation = Mcp<Backend>;
    explicit Facade(std::shared_ptr<Backend> controller) : backend(std::move(controller)) { }
    std::unique_ptr<Conversation> converse(const std::string&) {
        return std::make_unique<Conversation>(*backend);
    }
    bool closed() const {
        return backend->isClosed();
    }
    void failed() {
        backend->close("MCP listener failed");
    }

private:
    std::shared_ptr<Backend> backend;
};

/// Validate options at each independent entry point: enableAutomation, direct Automation construction and direct Server
/// construction. The outer checks precede allocation/session creation; Server must also protect its own callers.
inline void validateTokenOptions(const std::optional<std::string>& fixed, bool authentication) {
    if (!authentication && fixed)
        throw std::invalid_argument("A fixed MCP token cannot be combined with disabled authentication");
    if (fixed && (fixed->size() < 32 || fixed->size() > 1024 || !std::ranges::all_of(*fixed, [](unsigned char c) {
                      return c >= 0x21 && c <= 0x7e;
                  })))
        throw std::invalid_argument("MCP token must contain 32 to 1024 visible ASCII characters without spaces");
}

/// The MCP sessions of an automation session, without a listener. The controller must outlive it.
template <typename Backend>
class Endpoint : public webfront::mcp::transport::Endpoint<Facade<Backend>> {
public:
    explicit Endpoint(Backend& controller)
        : webfront::mcp::transport::Endpoint<Facade<Backend>>(
              std::make_shared<Facade<Backend>>(std::shared_ptr<Backend>(std::shared_ptr<Backend>{}, &controller))) { }
};

/// The loopback listener of an automation session. It writes `mcp.json` into `directory` (an existing private directory
/// outside the project) and removes it when it stops. Closing the session stops it; so does `stop()`.
template <typename Backend = Session>
class Server : public webfront::mcp::transport::Server<Facade<Backend>> {
public:
    /// @param port 0 (the default) lets the OS choose; a chosen port is never replaced: when it is taken the constructor throws
    /// @throws std::system_error naming the address, the port and the cause when the listener cannot be bound
    Server(std::shared_ptr<Backend>     controller,
           const std::filesystem::path& directory,
           unsigned short               port           = 0,
           std::optional<std::string>   fixedToken     = std::nullopt,
           bool                         authentication = true)
        : webfront::mcp::transport::Server<Facade<Backend>>(std::make_shared<Facade<Backend>>(std::move(controller)),
                                                            directory,
                                                            "webfront",
                                                            selectToken(std::move(fixedToken), authentication),
                                                            port) { }

private:
    static std::optional<std::string> selectToken(std::optional<std::string> fixed, bool authentication) {
        validateTokenOptions(fixed, authentication);
        if (!authentication)
            return std::nullopt;
        return fixed ? std::move(fixed) : std::optional<std::string>{webfront::mcp::transport::nonce()};
    }
};
}  // namespace webfront::automation::mcphttp
