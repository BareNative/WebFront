// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-29
//
// WebFront — mcp/transport
// Role: Shared native declarations: WinSock must precede Windows for every include order.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: include-order shim; do not add logic

#pragma once
#include <cerrno>
#include <cstddef>
#ifdef _WIN32
    // WinSock must precede Windows, and BCrypt requires Windows' type declarations.
    #ifndef NOMINMAX
        #define NOMINMAX
        #define WEBFRONT_MCP_PLATFORM_RESTORE_NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
        #define WEBFRONT_MCP_PLATFORM_RESTORE_LEAN
    #endif
// clang-format off
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <sddl.h>
    // clang-format on
    #ifdef WEBFRONT_MCP_PLATFORM_RESTORE_LEAN
        #undef WEBFRONT_MCP_PLATFORM_RESTORE_LEAN
        #undef WIN32_LEAN_AND_MEAN
    #endif
    #ifdef WEBFRONT_MCP_PLATFORM_RESTORE_NOMINMAX
        #undef WEBFRONT_MCP_PLATFORM_RESTORE_NOMINMAX
        #undef NOMINMAX
    #endif
#else
    #include <arpa/inet.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <sys/socket.h>
    #include <sys/stat.h>
    #include <unistd.h>
    #if defined(__APPLE__)
        #include <stdlib.h>  // arc4random_buf
    #endif
    #if defined(__linux__)
        #include <sys/random.h>
    #endif
#endif

#ifndef _WIN32
namespace webfront::mcp::transport::platform {
/// Fills `bytes` from the operating system's entropy; false when it cannot. Apple's SDKs for iOS declare no `getentropy`
/// (and ship no sys/random.h), so Darwin uses arc4random_buf, which cannot fail and is seeded by the kernel.
inline bool entropy(void* bytes, std::size_t size) noexcept {
    #if defined(__APPLE__)
    arc4random_buf(bytes, size);
    return true;
    #else
    return getentropy(bytes, size) == 0;
    #endif
}

inline constexpr bool retryablePosixError(int code) {
    if (code == EINTR || code == EAGAIN)
        return true;
    #if EWOULDBLOCK != EAGAIN
    if (code == EWOULDBLOCK)
        return true;
    #endif
    return false;
}
}  // namespace webfront::mcp::transport::platform
#endif
