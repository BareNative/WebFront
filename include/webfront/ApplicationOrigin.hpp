// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-18
//
// WebFront — core
// Role: Canonical application authority (host, port, scheme) shared by the HTTP server and the frontend URL builders.
// Thread: worker-safe | Alloc: heap-init
// LLM: pure string helpers; keep in sync with the origin checks of ContentPolicy.hpp

#pragma once

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace webfront::detail {

inline void validateApplicationAddress(std::string_view address) {
    if (address.empty())
        throw std::invalid_argument("WebFront: empty frontend address");
    if (address.find_first_of("/?#@ \t\r\n\\\"'") != std::string_view::npos)
        throw std::invalid_argument("WebFront: invalid frontend address");
}

inline std::string applicationHost(std::string_view address) {
    validateApplicationAddress(address);
    if (address == "0.0.0.0")
        return "127.0.0.1";
    if (address == "::")
        return "[::1]";
    if (address.find(':') != std::string_view::npos && address.front() != '[')
        return "[" + std::string(address) + "]";
    return std::string(address);
}

/// The scheme and the origin of a page that an embedded view loads without HTTP, through its engine's own resource
/// scheme (ADR-017). One fixed origin: a view shows one application, and no browser can be given a page of this scheme.
inline constexpr std::string_view directScheme = "webfront";
inline constexpr std::string_view directOrigin = "webfront://app";

/** @brief Canonical application authority shared by the HTTP server and frontend URL builders. */
inline std::string applicationOrigin(std::string_view address, std::string_view port, bool secure = false) {
    if (port.empty())
        throw std::invalid_argument("WebFront: empty frontend port");
    if (port.find_first_not_of("0123456789") != std::string_view::npos)
        throw std::invalid_argument("WebFront: invalid frontend port");
    return (secure ? "https://" : "http://") + applicationHost(address) + ":" + std::string(port);
}

/// True when `address` parses as the IPv6 address ::1 in any spelling (::1, 0:0:0:0:0:0:0:1, 0::0001...).
[[nodiscard]] inline bool isIPv6Loopback(std::string_view address) {
    if (address.find(':') == std::string_view::npos)
        return false;
    const auto compress = address.find("::");
    if (compress != std::string_view::npos && address.find("::", compress + 1) != std::string_view::npos)
        return false;
    const auto groups = [](std::string_view text, std::vector<unsigned>& out) {
        while (!text.empty()) {
            const auto colon = text.find(':');
            const auto group = text.substr(0, colon);
            if (group.empty() || group.size() > 4)
                return false;
            unsigned value = 0;
            for (const char c : group) {
                const unsigned digit = c >= '0' && c <= '9'   ? static_cast<unsigned>(c - '0')
                                       : c >= 'a' && c <= 'f' ? static_cast<unsigned>(c - 'a' + 10)
                                       : c >= 'A' && c <= 'F' ? static_cast<unsigned>(c - 'A' + 10)
                                                              : 16u;
                if (digit > 15)
                    return false;
                value = value * 16 + digit;
            }
            out.push_back(value);
            if (colon == std::string_view::npos)
                break;
            text.remove_prefix(colon + 1);
            if (text.empty())
                return false;  // a trailing single colon
        }
        return true;
    };
    std::vector<unsigned> head, tail;
    if (compress == std::string_view::npos) {
        if (!groups(address, head) || head.size() != 8)
            return false;
    } else {
        if (!groups(address.substr(0, compress), head) || !groups(address.substr(compress + 2), tail) || head.size() + tail.size() > 7)
            return false;
    }
    std::vector<unsigned> all = head;
    all.insert(all.end(), 8 - head.size() - tail.size(), 0u);
    all.insert(all.end(), tail.begin(), tail.end());
    return all.size() == 8
           && std::all_of(all.begin(),
                          all.end() - 1,
                          [](unsigned g) {
                              return g == 0;
                          })
           && all.back() == 1;
}

/// True for the literal loopback addresses a server can be configured with: 127.x.y.z and ::1 in any spelling, bracketed or not.
[[nodiscard]] inline bool isLoopbackName(std::string_view address) {
    if (address.size() > 2 && address.front() == '[' && address.back() == ']')
        address = address.substr(1, address.size() - 2);
    // "localhost" is a name, resolved later by the server to whatever the host says: only literal addresses are verifiable here.
    if (isIPv6Loopback(address))
        return true;
    if (!address.starts_with("127."))
        return false;
    // Four decimal octets of 0 to 255 without leading zeros: the string must read the same to every resolver (127.256.0.1 or
    // 127.0.0.010 are not literal addresses, and a resolver could take them for names).
    int      octets      = 0;
    unsigned value       = 0;
    int      digits      = 0;
    bool     leadingZero = false;
    for (const char c : address) {
        if (c == '.') {
            if (digits == 0)
                return false;
            ++octets;
            value       = 0;
            digits      = 0;
            leadingZero = false;
        } else if (c >= '0' && c <= '9') {
            if (digits == 1 && leadingZero)
                return false;
            leadingZero = digits == 0 && c == '0';
            value       = value * 10 + static_cast<unsigned>(c - '0');
            if (++digits > 3 || value > 255)
                return false;
        } else {
            return false;
        }
    }
    return octets == 3 && digits > 0;
}

}  // namespace webfront::detail
