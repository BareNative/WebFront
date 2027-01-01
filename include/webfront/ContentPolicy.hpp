// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-18
//
// WebFront — core
// Role: Shared per-application content rules (origins, popups, navigation, deployment headers) applied by every frontend and the HTTP server.
// Thread: worker-safe | Alloc: heap-init
// LLM: public API; see docs/CONTENT_POLICY.md before changing defaults

#pragma once

#include "ApplicationOrigin.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront {

enum class PopupPolicy { block, systemBrowser };

/** @brief Shared per-application content rules. See docs/CONTENT_POLICY.md for scope and defaults. */
struct ContentPolicy {
    std::vector<std::string> bridgeAllowedOrigins{};
    std::vector<std::string> navigationAllowedOrigins{};
    bool                     allowAnyBridgeOrigin{false};
    bool                     allowAnyNavigation{false};
    bool                     allowMissingOrigin{true};
    PopupPolicy              popups{PopupPolicy::block};
    bool                     devToolsEnabled{true};
    bool                     contextMenusEnabled{true};
    /// `Referrer-Policy` of every reply the HTTP server writes, unless the reply sets its own; empty: no header.
    std::string referrerPolicy{};
    /// `X-Content-Type-Options: nosniff` on every reply the HTTP server writes, unless the reply sets its own.
    bool noSniff{false};
    /// `Cache-Control` of the HTML files the HTTP server serves (not the routes, which set their own); empty: no header.
    std::string htmlCacheControl{};
    /// The pages that may open the bridge from a frame: prefixes of the directory of the page ("/widgets/"), "/" for all.
    /// Empty (the default): a page in an `<iframe>` or `<frame>` gets no bridge. The page itself says it is framed, which
    /// stops embedding a page of the application, not a script of the same origin that means to reach the bridge.
    std::vector<std::string> framedBridgePaths{};
    /// `Content-Security-Policy` of the HTML files served from embedded assets. Unset: defaultContentSecurityPolicy(), which
    /// loads from the application's own origin only. It admits inline scripts, which UI::addScript() needs, so it does not
    /// stop injected markup from running. Empty: no header. A reply that sets the header
    /// itself (a route) and the files of a document root or of the developer environment are left as they are.
    std::optional<std::string> contentSecurityPolicy{};
};

namespace detail {

inline std::string lowerOriginText(std::string_view value) {
    std::string result(value);
    std::ranges::transform(result, result.begin(), [](unsigned char c) -> char {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
    return result;
}

struct OriginAuthority {
    std::string_view host;
    std::string_view port;
};

inline std::optional<OriginAuthority> ipv6OriginAuthority(std::string_view authority) {
    const auto close = authority.find(']');
    if (close == std::string_view::npos || close == 1)
        return {};
    const auto host = authority.substr(0, close + 1);
    if (host.substr(1, close - 1).find_first_not_of("0123456789abcdefABCDEF:.") != std::string_view::npos)
        return {};
    if (host.find(':') == std::string_view::npos)
        return {};
    const auto suffix = authority.substr(close + 1);
    if (suffix.empty())
        return OriginAuthority{host, {}};
    if (!suffix.starts_with(':') || suffix.size() == 1)
        return {};
    return OriginAuthority{host, suffix.substr(1)};
}

/// The 32 low bits an IPv6 address may end with in dotted form: four decimal numbers up to 255, without leading zeros.
inline std::optional<std::uint32_t> dottedIPv4(std::string_view text) {
    std::uint32_t result = 0;
    for (int part = 0; part < 4; ++part) {
        const auto dot    = text.find('.');
        const auto digits = text.substr(0, dot);
        if ((dot == std::string_view::npos) != (part == 3) || digits.empty() || digits.size() > 3 || (digits.size() > 1 && digits.front() == '0'))
            return {};
        std::uint32_t value = 0;
        for (const char digit : digits) {
            if (digit < '0' || digit > '9')
                return {};
            value = value * 10 + static_cast<std::uint32_t>(digit - '0');
        }
        if (value > 255)
            return {};
        result = result * 256 + value;
        text.remove_prefix(part == 3 ? text.size() : dot + 1);
    }
    return result;
}

/// The pieces of `text`, hexadecimal numbers of up to four digits separated by ':', added to `pieces`; the last one may be
/// an IPv4 address (two pieces) when `ending` says these are the last of the address.
inline bool addIPv6Pieces(std::string_view text, bool ending, std::vector<std::uint16_t>& pieces) {
    while (!text.empty()) {
        const auto colon = text.find(':');
        const auto piece = text.substr(0, colon);
        if (ending && colon == std::string_view::npos && piece.find('.') != std::string_view::npos) {
            const auto address = dottedIPv4(piece);
            if (!address)
                return false;
            pieces.push_back(static_cast<std::uint16_t>(*address >> 16U));
            pieces.push_back(static_cast<std::uint16_t>(*address & 0xFFFFU));
            return true;
        }
        std::uint16_t value  = 0;
        const auto    parsed = std::from_chars(piece.data(), piece.data() + piece.size(), value, 16);
        if (piece.empty() || piece.size() > 4 || parsed.ec != std::errc{} || parsed.ptr != piece.data() + piece.size())
            return false;
        pieces.push_back(value);
        if (colon == std::string_view::npos)
            return true;
        text.remove_prefix(colon + 1);
        if (text.empty())
            return false;  // a single ':' ends the address
    }
    return true;
}

/// The eight pieces of an IPv6 address written without brackets, or nothing for another text.
inline std::optional<std::array<std::uint16_t, 8>> ipv6Pieces(std::string_view text) {
    const auto                 gap = text.find("::");
    std::vector<std::uint16_t> head, tail;
    if (gap == std::string_view::npos) {
        if (!addIPv6Pieces(text, true, head) || head.size() != 8)
            return {};
    } else if (!addIPv6Pieces(text.substr(0, gap), false, head) || !addIPv6Pieces(text.substr(gap + 2), true, tail) || head.size() + tail.size() > 7) {
        return {};
    }
    std::array<std::uint16_t, 8> pieces{};
    std::ranges::copy(head, pieces.begin());
    std::ranges::copy(tail, pieces.end() - static_cast<std::ptrdiff_t>(tail.size()));
    return pieces;
}

/// "[...]" as an engine writes it in an origin (the URL standard): lower case, no leading zeros, and "::" for the first of
/// the longest runs of two zero pieces or more. Nothing for what is not an IPv6 address.
inline std::optional<std::string> serializedIPv6Host(std::string_view bracketed) {
    const auto pieces = ipv6Pieces(bracketed.substr(1, bracketed.size() - 2));
    if (!pieces)
        return {};
    std::size_t gapStart = 8, gapLength = 1;
    for (std::size_t start = 0, end = 0; start < 8; start = end + 1) {
        for (end = start; end < 8 && (*pieces)[end] == 0;)
            ++end;
        if (end - start > gapLength)
            gapStart = start, gapLength = end - start;
    }
    std::string result{"["};
    for (std::size_t index = 0; index < 8; ++index) {
        if (index == gapStart) {
            result += index == 0 ? "::" : ":";
            index  += gapLength - 1;
            continue;
        }
        std::array<char, 4> digits{};
        const auto          written = std::to_chars(digits.data(), digits.data() + digits.size(), (*pieces)[index], 16);
        result.append(digits.data(), written.ptr);
        if (index != 7)
            result += ':';
    }
    return result + "]";
}

inline std::optional<OriginAuthority> originAuthority(std::string_view authority) {
    if (authority.empty())
        return {};
    if (authority.front() == '[')
        return ipv6OriginAuthority(authority);
    const auto colon = authority.find(':');
    const auto host  = authority.substr(0, colon);
    if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") != std::string_view::npos)
        return {};
    if (colon == std::string_view::npos)
        return OriginAuthority{host, {}};
    const auto port = authority.substr(colon + 1);
    if (port.empty())
        return {};
    return OriginAuthority{host, port};
}

inline std::optional<unsigned> originPort(std::string_view port, unsigned defaultPort) {
    if (port.empty())
        return defaultPort;
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string_view::npos)
        return {};
    unsigned number = 0;
    for (char digit : port)
        number = number * 10 + static_cast<unsigned>(digit - '0');
    if (number > 65535)
        return {};
    return number;
}

struct OriginUrlParts {
    std::string      scheme;
    std::string_view authority;
};

inline std::optional<OriginUrlParts> originUrlParts(std::string_view url, bool originOnly) {
    const auto separator = url.find("://");
    if (separator == std::string_view::npos)
        return {};
    auto scheme = lowerOriginText(url.substr(0, separator));
    if (scheme != "http" && scheme != "https")
        return {};
    if (url.find_first_of("\\\r\n\t ") != std::string_view::npos)
        return {};
    const auto authorityText = url.substr(separator + 3);
    const auto end           = authorityText.find_first_of("/?#");
    if (originOnly && end != std::string_view::npos)
        return {};
    return OriginUrlParts{std::move(scheme), authorityText.substr(0, end)};
}

inline std::string serializedContentOrigin(std::string_view scheme, std::string_view host, unsigned port, unsigned defaultPort) {
    auto result = std::string(scheme) + "://" + lowerOriginText(host);
    if (port != defaultPort)
        result += ":" + std::to_string(port);
    return result;
}

/// The direct origin (ADR-017) when `url` is a URL of it, nothing otherwise. Exact: the scheme and the authority are fixed,
/// and whatever follows the authority starts a path, a query or a fragment. It is kept apart from contentOrigin(), which
/// stays HTTP(S) only: nothing that forwards a URL out of the application may take this scheme for a web address.
inline std::optional<std::string> directContentOrigin(std::string_view url, bool originOnly = false) {
    if (url.size() < directOrigin.size() || lowerOriginText(url.substr(0, directOrigin.size())) != directOrigin)
        return {};
    const auto rest = url.substr(directOrigin.size());
    if (url.find_first_of("\\\r\n\t ") != std::string_view::npos
        || (!rest.empty() && (originOnly || std::string_view{"/?#"}.find(rest.front()) == std::string_view::npos)))
        return {};
    return std::string(directOrigin);
}

// HTTP(S) origins only. Do not compare URL prefixes or trust the request's Host header.
// Fail closed on opaque origins, credentials, escapes and ambiguous URL syntax.
inline std::optional<std::string> contentOrigin(std::string_view url, bool originOnly = false) {
    const auto parts = originUrlParts(url, originOnly);
    if (!parts)
        return {};
    const auto authority = originAuthority(parts->authority);
    if (!authority)
        return {};
    const unsigned defaultPort = parts->scheme == "https" ? 443 : 80;
    const auto     port        = originPort(authority->port, defaultPort);
    if (!port)
        return {};
    if (!authority->host.starts_with('['))
        return serializedContentOrigin(parts->scheme, authority->host, *port, defaultPort);
    // Two spellings of an address are one origin: the engine names the page with its own (#831).
    const auto host = serializedIPv6Host(authority->host);
    if (!host)
        return {};
    return serializedContentOrigin(parts->scheme, *host, *port, defaultPort);
}

/**
 * @brief The URL a `blob:` URL was minted for (`blob:http://host:port/id` gives `http://host:port/id`), or empty.
 *
 * A page downloads a generated `Blob` by navigating to such a URL; its content always belongs to the page's own origin,
 * so the origin it names is the one the navigation policy must judge.
 */
inline std::string_view blobOriginUrl(std::string_view url) {
    constexpr std::string_view scheme = "blob:";
    if (url.size() <= scheme.size() || !std::ranges::equal(url.substr(0, scheme.size()), scheme, [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == b;
        }))
        return {};
    return url.substr(scheme.size());
}

/** @brief Validated snapshot shared by the HTTP and embedded-frontend policy hooks. */
class BoundContentPolicy {
public:
    /// `applicationUrl` is an HTTP(S) URL, or one of the direct origin for the pages a view loads through its engine's own
    /// scheme (ADR-017): only then are URLs of that scheme read as the application's.
    explicit BoundContentPolicy(std::string_view applicationUrl = "http://127.0.0.1:9002/", ContentPolicy options = {})
        : policy(std::move(options)), applicationOrigin(requireApplicationOrigin(applicationUrl)), direct(applicationOrigin == directOrigin) {
        normalize(policy.bridgeAllowedOrigins);
        normalize(policy.navigationAllowedOrigins);
        requireReferrerPolicy(policy.referrerPolicy);
        requireFieldValue("htmlCacheControl", policy.htmlCacheControl);
        requireContentOptions(policy);
    }

    /// The `Content-Security-Policy` of an embedded HTML file asked from `host` (the request's `Host`); empty: none.
    /// 'self' covers the WebSocket of the same origin in current engines; older WebKit needs it named, which the host the
    /// browser itself asked allows: the bind address would name another machine to a remote page.
    [[nodiscard]] std::string contentSecurityPolicy(std::string_view host) const {
        if (policy.contentSecurityPolicy)
            return *policy.contentSecurityPolicy;
        std::string value{"default-src 'self'; connect-src 'self'"};
        const bool  plain = !host.empty() && std::ranges::all_of(host, [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || std::string_view{".-:[]_"}.find(c) != std::string_view::npos;
        });
        if (plain)
            value.append(applicationOrigin.starts_with("https:") ? " wss://" : " ws://").append(host);
        value.append("; script-src 'self' 'unsafe-inline' 'wasm-unsafe-eval'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
                     "media-src 'self' blob:; object-src 'none'; base-uri 'self'");
        return value;
    }

    /// Whether a framed page of the directory `path` may open the bridge.
    [[nodiscard]] bool allowsFramedBridge(std::string_view path) const {
        return std::ranges::any_of(policy.framedBridgePaths, [path](const std::string& prefix) {
            return path.starts_with(prefix);
        });
    }

    /// Throws std::invalid_argument for what the constructor would refuse in `options`, without an application URL: the server
    /// calls it before it binds its port, so a bad configuration is never reported as a port in use.
    static void validate(const ContentPolicy& options) {
        for (const auto* origins : {&options.bridgeAllowedOrigins, &options.navigationAllowedOrigins})
            for (const auto& origin : *origins)
                (void)requireOrigin(origin);
        requireReferrerPolicy(options.referrerPolicy);
        requireFieldValue("htmlCacheControl", options.htmlCacheControl);
        requireContentOptions(options);
    }

    bool allowsBridge(std::optional<std::string_view> origin) const {
        if (!origin)
            return policy.allowMissingOrigin;
        const auto parsed = originOf(*origin, true);
        return parsed && (policy.allowAnyBridgeOrigin || isOwn(*parsed) || contains(policy.bridgeAllowedOrigins, *parsed));
    }

    /// Whether the server answers a request whose `Host` is `host`: a loopback name on any port (a port forward changes it),
    /// the application's own authority, or one of the allowed bridge origins, public origins included. Any other name is one
    /// that a foreign site may have resolved to this server (DNS rebinding). This authenticates no client, which writes
    /// the header it wants (ADR-035).
    [[nodiscard]] bool allowsHost(std::string_view host) const {
        const auto plain = contentOrigin("http://" + std::string(host), true);
        if (!plain)
            return false;
        const auto name = originAuthority(std::string_view(*plain).substr(std::string_view{"http://"}.size()))->host;
        if (name == "localhost" || isLoopbackName(name))
            return true;
        const auto secure = contentOrigin("https://" + std::string(host), true);
        return isOwn(*plain) || contains(policy.bridgeAllowedOrigins, *plain) || (secure && (isOwn(*secure) || contains(policy.bridgeAllowedOrigins, *secure)));
    }

    bool allowsNavigation(std::string_view url) const {
        if (const auto inner = blobOriginUrl(url); !inner.empty())
            url = inner;  // A Blob of an admitted origin (a generated download) is that origin's own content.
        const auto origin = originOf(url);
        return origin && (policy.allowAnyNavigation || isOwn(*origin) || contains(policy.navigationAllowedOrigins, *origin));
    }

    /// Whether `url` belongs to the application's own origin, whatever the navigation allow-list admits.
    bool isApplicationOrigin(std::string_view url) const {
        const auto origin = originOf(url);
        return origin && isOwn(*origin);
    }

    /// Whether the pages of this application come from the direct origin (ADR-017).
    [[nodiscard]] bool servesDirectViews() const noexcept {
        return direct;
    }

    /// The application's own origin, serialized as an engine writes it: lower case, without the default port.
    [[nodiscard]] const std::string& origin() const noexcept {
        return applicationOrigin;
    }

    // Popups always leave the embedded session. Only HTTP(S) is forwarded, never shell/file schemes.
    template <typename Launcher>
    void handlePopup(const std::string& url, bool userInitiated, Launcher&& launch) const {
        if (!userInitiated)
            return;
        if (policy.popups == PopupPolicy::systemBrowser && contentOrigin(url))
            std::forward<Launcher>(launch)(url);
    }

    const ContentPolicy& options() const noexcept {
        return policy;
    }

    /// Calls `visit(name, value)` for each header every HTTP reply carries unless it sets that header itself.
    template <typename Visitor>
    void forEachResponseHeader(Visitor&& visit) const {
        if (!policy.referrerPolicy.empty())
            visit(std::string_view{"Referrer-Policy"}, std::string_view{policy.referrerPolicy});
        if (policy.noSniff)
            visit(std::string_view{"X-Content-Type-Options"}, std::string_view{"nosniff"});
    }

private:
    ContentPolicy policy;
    std::string   applicationOrigin;
    bool          direct = false;  // the application's origin is the direct one (ADR-017)

    static void requireContentOptions(const ContentPolicy& options) {
        if (options.contentSecurityPolicy)
            requireFieldValue("contentSecurityPolicy", *options.contentSecurityPolicy);
        for (const auto& prefix : options.framedBridgePaths)
            if (!prefix.starts_with('/') || !prefix.ends_with('/'))
                throw std::invalid_argument("WebFront: a framed bridge path starts and ends with '/': " + prefix);
    }

    /// The origin of `url` as this policy reads it: HTTP(S), and the direct origin when the application has direct views.
    [[nodiscard]] std::optional<std::string> originOf(std::string_view url, bool originOnly = false) const {
        if (direct)
            if (auto own = directContentOrigin(url, originOnly))
                return own;
        return contentOrigin(url, originOnly);
    }
    [[nodiscard]] bool isOwn(std::string_view origin) const {
        return origin == applicationOrigin;
    }
    static std::string requireApplicationOrigin(std::string_view applicationUrl) {
        if (auto own = directContentOrigin(applicationUrl))
            return *own;
        return requireOrigin(applicationUrl, false);
    }
    static std::string requireOrigin(std::string_view value, bool originOnly = true) {
        if (auto origin = contentOrigin(value, originOnly))
            return *origin;
        throw std::invalid_argument("WebFront: content policy requires an HTTP(S) origin: " + std::string(value));
    }
    // The tokens of the Referrer Policy specification; a comma-separated list is a fallback chain for older browsers.
    static void requireReferrerPolicy(std::string_view value) {
        static constexpr std::array<std::string_view, 8> tokens{"no-referrer",
                                                                "no-referrer-when-downgrade",
                                                                "origin",
                                                                "origin-when-cross-origin",
                                                                "same-origin",
                                                                "strict-origin",
                                                                "strict-origin-when-cross-origin",
                                                                "unsafe-url"};
        if (value.empty())
            return;
        for (std::size_t start = 0;;) {
            const auto comma = value.find(',', start);
            auto       token = value.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
            while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
                token.remove_prefix(1);
            while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
                token.remove_suffix(1);
            if (std::ranges::find(tokens, token) == tokens.end())
                throw std::invalid_argument("WebFront: contentPolicy.referrerPolicy is not a Referrer-Policy value: " + std::string(value));
            if (comma == std::string_view::npos)
                return;
            start = comma + 1;
        }
    }
    // A header value that cannot split a response: no control character but the tab (RFC 9110 §5.5).
    static void requireFieldValue(std::string_view member, std::string_view value) {
        if (std::ranges::any_of(value, [](char c) {
                const auto byte = static_cast<unsigned char>(c);
                return (byte < 0x20 && c != '\t') || byte == 0x7f;
            }))
            throw std::invalid_argument("WebFront: contentPolicy." + std::string(member) + " holds a control character");
    }
    static void normalize(std::vector<std::string>& origins) {
        for (auto& origin : origins)
            origin = requireOrigin(origin);
    }
    static bool contains(const std::vector<std::string>& origins, const std::string& value) {
        return std::ranges::find(origins, value) != origins.end();
    }
};

}  // namespace detail
}  // namespace webfront
