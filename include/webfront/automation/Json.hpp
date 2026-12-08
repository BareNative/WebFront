// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-28
//
// WebFront — automation
// Role: The automation spelling of the bounded JSON input handling (mcp/transport/Json.hpp).
// Thread: worker-safe | Alloc: heap-init
// LLM: input validation with explicit limits; reject before parsing anything large

#pragma once
#include "../mcp/transport/Json.hpp"

namespace webfront::automation {
using webfront::mcp::transport::messageLimit;
using webfront::mcp::transport::Object;
using webfront::mcp::transport::objectJson;
using webfront::mcp::transport::stringArray;
using webfront::mcp::transport::stringValue;
using webfront::mcp::transport::validateInput;
}  // namespace webfront::automation
