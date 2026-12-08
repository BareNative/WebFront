// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-29
//
// WebFront — automation
// Role: The automation spelling of the shared credentials (mcp/transport/Credentials.hpp).
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: security sensitive; sameToken is constant-time for equal lengths

#pragma once
#include "../mcp/transport/Credentials.hpp"
#include "Platform.hpp"

namespace webfront::automation::channel {
using webfront::mcp::transport::nonce;
using webfront::mcp::transport::sameToken;
}  // namespace webfront::automation::channel
