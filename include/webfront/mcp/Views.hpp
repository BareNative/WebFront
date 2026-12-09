// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — mcp
// Role: The MCP Apps views of an application (ADR-030 section 5): one HTML document each, their domains and their registry.
// Thread: bridge-io | Alloc: heap-init
// LLM: security sensitive; a view never declares the loopback in its domains

// A view is a page of the application that a host shows in its conversation, served as the resource
// `ui://<application>/<view>`. webfront_mcp_view() (cmake/WebFrontMcpView.cmake) builds one self-contained document and
// registers it before main(); a program may also give views to webfront::mcp::serve itself.

#pragma once

#include "transport/Json.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront::mcp {

/// The media type of a view (MCP Apps).
inline constexpr std::string_view viewMimeType = "text/html;profile=mcp-app";

struct View {
    std::string              name;               ///< The `.view` of the tools it shows: letters, digits, `_`, `-`.
    std::string              html;               ///< The whole document, with everything it uses.
    std::vector<std::string> connectDomains{};   ///< Origins it may connect to; none by default.
    std::vector<std::string> resourceDomains{};  ///< Origins it may load from; none by default.
};

namespace detail {

inline bool validViewName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 128)
        return false;
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

/// Whether `origin` is a public `https://` or `wss://` origin, which may start with `*.`: never this machine, nor a
/// private, link-local or shared address of its network, whose services a view must not reach.
inline bool validViewDomain(std::string_view origin) noexcept {
    if (origin.starts_with("https://"))
        origin.remove_prefix(8);
    else if (origin.starts_with("wss://"))
        origin.remove_prefix(6);
    else
        return false;
    if (const auto colon = origin.rfind(':'); colon != std::string_view::npos) {
        const auto port = origin.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string_view::npos || std::stoi(std::string(port)) < 1
            || std::stoi(std::string(port)) > 65535)
            return false;
        origin = origin.substr(0, colon);
    }
    if (origin.starts_with("*."))
        origin.remove_prefix(2);
    if (origin.empty() || origin.front() == '.' || origin.back() == '.' || origin.find("..") != std::string_view::npos)
        return false;
    std::string host;
    for (const char c : origin) {
        const bool upper = c >= 'A' && c <= 'Z';
        if (!(upper || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
            return false;
        host += upper ? static_cast<char>(c - 'A' + 'a') : c;
    }
    if (host == "localhost" || host.ends_with(".localhost"))
        return false;
    const auto lastDot = host.rfind('.');
    const char last    = host[lastDot == std::string::npos ? 0 : lastDot + 1];
    if (last >= 'a' && last <= 'z')
        return true;  // a name
    // Otherwise an address, spelled as four decimal numbers: no other spelling of the loopback gets through.
    std::array<int, 4> octets{};
    std::size_t        numbers = 0, start = 0;
    while (start <= host.size()) {
        auto end = host.find('.', start);
        if (end == std::string::npos)
            end = host.size();
        const auto part = std::string_view(host).substr(start, end - start);
        if (part.empty() || part.size() > 3 || part.find_first_not_of("0123456789") != std::string_view::npos || (part.size() > 1 && part.front() == '0')
            || numbers == 4)
            return false;
        octets[numbers] = std::stoi(std::string(part));
        if (octets[numbers] > 255)
            return false;
        ++numbers;
        start = end + 1;
    }
    if (numbers != 4)
        return false;
    const auto [a, b, c, d] = octets;
    static_cast<void>(c), static_cast<void>(d);
    // This host, a private network, link-local (with the metadata services of the clouds), shared address space, multicast and reserved.
    return !(a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b <= 127) || (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31)
             || (a == 192 && b == 168));
}

/// @throws std::invalid_argument for a view that cannot be served
inline void checkView(const View& view) {
    if (!validViewName(view.name))
        throw std::invalid_argument("A view name is 1 to 128 letters, digits, '_' or '-'");
    if (view.html.empty())
        throw std::invalid_argument("The view '" + view.name + "' is empty");
    try {  // json::quote copies the other bytes as they are: a document that is not UTF-8 would make an answer that is not JSON
        transport::validateInput(json::quote(view.html), view.html.size() * 6 + 16);
    } catch (const std::exception&) {
        throw std::invalid_argument("The view '" + view.name + "' is not valid UTF-8");
    }
    for (const auto* domains : {&view.connectDomains, &view.resourceDomains})
        for (const auto& domain : *domains)
            if (!validViewDomain(domain))
                throw std::invalid_argument("The view '" + view.name + "' declares '" + domain + "', which is not a public https or wss origin");
}

/// The views registered before main() by webfront_mcp_view().
inline std::vector<View>& registeredViews() {
    static std::vector<View> views;
    return views;
}

/// `ui://<application>/<view>`, the application's name percent-encoded.
inline std::string viewUri(std::string_view application, std::string_view view) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string                uri    = "ui://";
    for (const char c : application) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            uri += c;
        } else {
            const auto byte = static_cast<unsigned char>(c);
            uri            += '%';
            uri            += digits[byte >> 4];
            uri            += digits[byte & 15];
        }
    }
    return uri + "/" + std::string(view);
}

}  // namespace detail

/// Adds a view to those every service of this program offers. webfront_mcp_view() calls it before main().
inline bool registerView(View view) {
    detail::registeredViews().push_back(std::move(view));
    return true;
}

}  // namespace webfront::mcp
