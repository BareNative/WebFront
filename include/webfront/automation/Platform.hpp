// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-29
//
// WebFront — automation
// Role: The automation spelling of the shared native declarations (mcp/transport/Platform.hpp).
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: include-order shim; do not add logic

#pragma once
#include "../mcp/transport/Platform.hpp"

#ifndef _WIN32
namespace webfront::automation {
namespace platform = webfront::mcp::transport::platform;
}  // namespace webfront::automation
#endif
