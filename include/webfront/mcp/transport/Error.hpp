// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — mcp/transport
// Role: The failure of a channel, apart from the platform headers of the sockets.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: an unknown outcome, never a refusal

#pragma once
#include <stdexcept>

namespace webfront::mcp::transport {
/// The channel to the peer failed: the outcome of the request in flight is unknown.
class TransportError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
}  // namespace webfront::mcp::transport
