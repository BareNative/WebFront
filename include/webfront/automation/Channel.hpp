// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-28
//
// WebFront — automation
// Role: The automation spelling of the shared MCP sockets and private files, and the rule that keeps them out of the project.
// Thread: worker-safe | Alloc: unrestricted
// LLM: security sensitive; never follow a swapped path, keep reads and writes bounded

// The sockets and private files are those of mcp/transport/Sockets.hpp, under the names automation has always used.

#pragma once
#include "../mcp/transport/Sockets.hpp"
#include "Credentials.hpp"
#include "Session.hpp"

#include <filesystem>

namespace webfront::automation::channel {
using webfront::mcp::transport::acceptSocket;
using webfront::mcp::transport::address;
using webfront::mcp::transport::close;
using webfront::mcp::transport::createSocket;
using webfront::mcp::transport::Handle;
using webfront::mcp::transport::invalid;
using webfront::mcp::transport::nonblocking;
using webfront::mcp::transport::nonInheritable;
using webfront::mcp::transport::PrivateDirectory;
using webfront::mcp::transport::readEndpoint;
using webfront::mcp::transport::receive;
using webfront::mcp::transport::removeWithRetry;
using webfront::mcp::transport::retryableSocketError;
using webfront::mcp::transport::Runtime;
using webfront::mcp::transport::send;
using webfront::mcp::transport::Socket;
using webfront::mcp::transport::socketError;
using webfront::mcp::transport::SocketRead;
using webfront::mcp::transport::SocketWrite;
using webfront::mcp::transport::transientRemovalFailure;
using webfront::mcp::transport::wait;
using webfront::mcp::transport::waitUntil;
using webfront::mcp::transport::writeEndpoint;
#ifndef _WIN32
using webfront::mcp::transport::Descriptor;
using webfront::mcp::transport::readEndpointFile;
#endif

inline std::filesystem::path outsideProject(const Session& controller, const std::filesystem::path& requested) {
    const auto project     = std::filesystem::path(Object(controller.describe()).string("project"));
    const auto destination = std::filesystem::weakly_canonical(std::filesystem::absolute(requested));
    // The developer bridge reads project files: the MCP token must live elsewhere.
    // Filesystem identity also handles case-insensitive Windows spellings of the same directory.
    for (auto parent = destination.parent_path(); !parent.empty();) {
        std::error_code error;
        if (std::filesystem::equivalent(project, parent, error))
            throw std::invalid_argument("The automation directory must be outside the developer project");
        const auto next = parent.parent_path();
        if (next == parent)
            break;
        parent = next;
    }
    return destination;
}
}  // namespace webfront::automation::channel
