// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-11-04
//
// WebFront — core
// Role: Proof that a connection comes from the view of an embedded frontend of this application (ADR-020 rule 3).
// Thread: bridge-io | Alloc: heap-init
// LLM: security contract; the secret never travels over HTTP, read the header comment first

// Proof that a connection comes from the view of an embedded frontend of this application (ADR-020, rule 3).
//
// An address proves nothing: a remote browser behind a local proxy or an SSH tunnel, or another user of the machine,
// also arrives from the loopback. The adapter of an embedded frontend therefore hands a per-launch secret to its own
// view, in the process, and WebFront.js presents it in the WebSocket handshake. The secret is random, compared in
// constant time, never served over HTTP and never given to the system browser (a command line or a history could
// disclose it, and a remote browser would present it first). It does not protect against a script admitted into the
// view (ADR-008): such a script shares the authority of the bridge and could read the secret before WebFront.js.

#pragma once

#include "ApplicationOrigin.hpp"
#include "automation/Credentials.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront {

namespace frontend {
class HostedWindow;  // frontend/HostedWindow.hpp
}

/// What a view that loads its pages without HTTP asks the application for (ADR-017): given to the adapter with the launch.
struct DirectAccess {
    /// A connection to the application's server that crosses no network; the caller owns the descriptor it returns and
    /// gives it to http::exchange() on a worker thread. Throws when the application shuts down. Thread-safe.
    std::function<int()> connect;
    /// The `Host` of the requests: the authority of the HTTP server when it also listens, "app" otherwise.
    std::string host;

    /// What the adapter keeps of the bridge of one page: it gives each message of the page to `receive` and tells `closed`
    /// when the page or the view goes away, from its own thread.
    struct Bridge {
        std::function<void(std::vector<std::byte>)> receive;
        std::function<void()>                       closed;
    };
    /// Hands one message to the page and calls its second argument once the view took it (weblink::Channel::send).
    using Send = std::function<void(std::vector<std::byte>, std::function<void(std::error_code)>)>;
    /// Connects a page of the view to the application over the adapter's own channel, in place of a WebSocket: `send`
    /// carries the messages to the page, `stopped` is told once that the bridge no longer sends nor accepts anything.
    /// The adapter answers for the channel belonging to the main frame of a document of the direct origin. Throws when
    /// the application is gone. Thread-safe.
    std::function<Bridge(Send send, std::function<void()> stopped)> openBridge;
};

/// What an embedded frontend needs to prove its view: the secret to hand to the view, and the origin that may receive it.
struct ViewLaunch {
    /// Empty when the launch has no secret to give (a test double, an adapter that cannot inject one).
    std::string secret;
    /// The application's origin ("http://127.0.0.1:9002"): the adapter exposes the secret to documents of this origin only.
    /// The direct origin ("webfront://app") when the view loads its pages through its engine's own scheme.
    std::string origin;
    /// Set when the view is direct: the adapter registers the scheme of the direct origin and serves it from here.
    std::shared_ptr<const DirectAccess> direct{};
    /// Where browsers of other machines find the application (NetworkExposure::publicOrigins): for a frontend that announces it.
    std::vector<std::string> publicOrigins{};
};

namespace detail {

/// The name of the property the adapter defines on the window of the view, and WebFront.js reads then removes.
inline constexpr std::string_view viewSecretProperty = "__webfrontView";

/// A fresh random secret: 64 hexadecimal characters (256 bits), valid for one application only.
inline std::string newViewSecret() {
    return automation::channel::nonce();
}

/// True when `presented` is the secret of this launch. Every byte of the launch secret is compared whatever the presented
/// bytes are, and a difference of length is folded into the result, so the time depends only on the (public) secret length.
[[nodiscard]] inline bool viewSecretMatches(std::string_view launchSecret, std::string_view presented) noexcept {
    if (launchSecret.empty())
        return false;
    std::size_t mismatch = launchSecret.size() ^ presented.size();
    for (std::size_t index = 0; index < launchSecret.size(); ++index) {
        const unsigned char given = index < presented.size() ? static_cast<unsigned char>(presented[index]) : 0;
        mismatch                 |= static_cast<std::size_t>(static_cast<unsigned char>(launchSecret[index]) ^ given);
    }
    return mismatch == 0;
}

/// The application origin prepared for injection: lowercase, without the default port. The script below lets the
/// browser's URL parser finish serialization, including compression of IPv6 and its embedded IPv4 notation.
[[nodiscard]] inline std::string browserOrigin(std::string_view address, std::string_view port, bool secure = false) {
    auto origin = applicationOrigin(address, port, secure);
    std::ranges::transform(origin, origin.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (port == (secure ? "443" : "80"))
        origin.resize(origin.size() - port.size() - 1);
    return origin;
}

/// The JavaScript that gives `secret` to the document when, and only when, it is a top-level document of origin `origin`.
/// Returns an empty script (no association) unless `secret` is lowercase hexadecimal and `origin` is made of the characters
/// of a plain http origin: nothing else can be written in a string literal without escaping, and nothing is escaped here.
[[nodiscard]] inline std::string viewSecretScript(std::string_view secret, std::string_view origin) {
    const auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    };
    const auto isOrigin = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || std::string_view{":/.[]-"}.contains(c);
    };
    if (secret.empty() || origin.empty() || !std::ranges::all_of(secret, isHex) || !std::ranges::all_of(origin, isOrigin))
        return {};
    std::string script = "if (window === window.top && location.origin === new URL('";
    script            += origin;
    script            += "').origin) Object.defineProperty(window, '";
    script            += viewSecretProperty;
    script            += "', {value: '";
    script            += secret;
    script            += "', configurable: true});";
    return script;
}

}  // namespace detail

/// The script a host's adapter runs at the start of the documents of a view it mounts, so that WebFront.js presents the
/// view's proof: empty when there is no secret or the launch is not well formed.
[[nodiscard]] inline std::string viewLaunchScript(const ViewLaunch& launch) {
    return detail::viewSecretScript(launch.secret, launch.origin);
}

/// Which proof a presented secret is: `view` 0 when it is none.
struct ViewMatch {
    std::uint64_t view{0};
    std::uint64_t proof{0};  ///< Never reused: a view given a new proof does not restore the holders of the old one.
};

/// What one connection holds: the view it proved to be, with which proof, and whether it is still open. A value, to keep
/// with work done later on behalf of that connection.
struct ViewGrant {
    std::uint64_t view{0};
    std::uint64_t proof{0};
    /// Turns false when the connection closes; empty when there is no connection.
    std::shared_ptr<const std::atomic<bool>> open{};

    [[nodiscard]] bool connected() const noexcept {
        return open && *open;
    }
};

/// The proofs of the views a host mounts itself (ADR-031): one secret per view, matched in the WebSocket handshake like
/// the launch secret and revoked with the view. Thread-safe.
class ViewProofs {
    struct Proof {
        std::uint64_t                           serial{0};
        std::string                             secret;
        std::shared_ptr<frontend::HostedWindow> window{};
    };
    mutable std::mutex             mutex;
    std::string                    origin;
    std::map<std::uint64_t, Proof> proofs;
    std::uint64_t                  serials{0};

public:
    /// The origin the views' documents are served from, given with every proof issued afterwards.
    void serveFrom(std::string applicationOrigin) {
        std::lock_guard lock(mutex);
        origin = std::move(applicationOrigin);
    }

    /// A new proof for the view `view`, which replaces any proof it already had. 0 names no view.
    [[nodiscard]] ViewLaunch issue(std::uint64_t view) {
        if (view == 0)
            throw std::invalid_argument("webfront::ViewProofs: 0 names no view");
        auto            secret = detail::newViewSecret();
        std::lock_guard lock(mutex);
        proofs[view] = {++serials, secret, {}};
        return {std::move(secret), origin};
    }

    /// The window the view `view` is in, for the application to control on behalf of its page: said by the container that
    /// mounts the view, once its proof is issued and before its page can connect. Ignored without a proof.
    void hostedBy(std::uint64_t view, std::shared_ptr<frontend::HostedWindow> window) {
        std::lock_guard lock(mutex);
        if (const auto found = proofs.find(view); found != proofs.end())
            found->second.window = std::move(window);
    }
    /// That window; null for a view without a proof, or whose container says nothing of its window.
    [[nodiscard]] std::shared_ptr<frontend::HostedWindow> windowOf(std::uint64_t view) const {
        std::lock_guard lock(mutex);
        const auto      found = proofs.find(view);
        return found == proofs.end() ? nullptr : found->second.window;
    }
    /// The windows of the views that have a proof, in the order the views were mounted.
    [[nodiscard]] std::vector<std::shared_ptr<frontend::HostedWindow>> windows() const {
        std::lock_guard                                      lock(mutex);
        std::vector<std::shared_ptr<frontend::HostedWindow>> result;
        for (const auto& [view, proof] : proofs)
            if (proof.window)
                result.push_back(proof.window);
        return result;
    }

    void revoke(std::uint64_t view) noexcept {
        std::lock_guard lock(mutex);
        proofs.erase(view);
    }

    [[nodiscard]] bool active(std::uint64_t view) const noexcept {
        std::lock_guard lock(mutex);
        return proofs.contains(view);
    }
    /// Whether the proof numbered `proof` is still the view's.
    [[nodiscard]] bool active(std::uint64_t view, std::uint64_t proof) const noexcept {
        std::lock_guard lock(mutex);
        const auto      found = proofs.find(view);
        return found != proofs.end() && found->second.serial == proof;
    }

    /// The proof `presented` is. Every proof is compared, each in constant time.
    [[nodiscard]] ViewMatch match(std::string_view presented) const noexcept {
        std::lock_guard lock(mutex);
        ViewMatch       found;
        for (const auto& [view, proof] : proofs)
            if (detail::viewSecretMatches(proof.secret, presented))
                found = {view, proof.serial};
        return found;
    }
};

}  // namespace webfront
