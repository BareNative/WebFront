// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — components/pairing
// Role: Admits to an exposed application the browsers that opened an address holding a one-time secret (ADR-035).
// Thread: thread-safe | Alloc: unrestricted
// LLM: security sensitive; never log a secret, a cookie or an address of entrance(); a paired browser is admitted, never local

#pragma once

#include "../../automation/Credentials.hpp"
#include "../../frontend/Url.hpp"
#include "../../NetworkExposure.hpp"
#include "../../ViewAssociation.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront {

struct PairingOptions {
    /// How long an address drawn by entrance() or addresses() may be opened.
    std::chrono::seconds secretLifetime{std::chrono::minutes{10}};
    /// The refused secrets after which every address not yet used is withdrawn: draw new ones.
    unsigned maxAttempts = 20;
};

/// A browser that was paired, for the application to list and revoke.
struct PairedClient {
    std::string                           id;  ///< Not a secret: UI::pairedClient() gives the same.
    std::chrono::system_clock::time_point since;
};

/**
 * @brief The pairing of the browsers of an exposed application: give it to NetworkExposure::pairing, and keep it to draw
 * addresses and revoke browsers (ADR-035, docs/NETWORK_EXPOSURE.md).
 *
 * An address holds a secret in its fragment, which the browser sends in no request. The page it opens exchanges the secret,
 * once, for a cookie; nothing else is served without that cookie. Whoever reads an address may use it: it is no account, and
 * a paired browser gets no authority over the machine (UI::isLocalClient() stays false). Clients last as long as this object.
 */
class Pairing final : public ClientGate {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    static constexpr std::string_view path         = "/webfront/pair/";
    static constexpr std::string_view secretHeader = "X-WebFront-Pairing";
    /// The addresses waiting to be opened; drawing one more withdraws the oldest.
    static constexpr std::size_t maxPending = 8;

    explicit Pairing(
        PairingOptions options = {},
        Clock          clock =
            [] {
                return std::chrono::steady_clock::now();
            })
        : limits(options), now(std::move(clock)) {
        if (limits.secretLifetime.count() <= 0 || limits.secretLifetime > std::chrono::hours{24})
            throw std::invalid_argument("webfront::Pairing: an address lasts between one second and a day");
        if (limits.maxAttempts == 0)
            throw std::invalid_argument("webfront::Pairing: maxAttempts cannot be zero");
    }

    /// Draws a secret and returns the page that exchanges it, then opens `page`: relative to the application's address, for a
    /// host that shows a page itself.
    [[nodiscard]] std::string entrance(std::string_view page) override {
        auto             secret = automation::channel::nonce();
        std::string      target = std::string(path.substr(1)) + "#" + secret + "/" + frontend::detail::encodePageReference(page);
        std::scoped_lock lock{mutex};
        if (pending.size() >= maxPending)
            pending.pop_front();
        pending.push_back({std::move(secret), now() + limits.secretLifetime});
        attempts = 0;
        return target;
    }

    /// Draws one secret and returns the address to open at each public origin of the application: the first browser to open
    /// any of them uses it. Throws std::logic_error before the application is constructed.
    [[nodiscard]] std::vector<std::string> addresses(std::string_view page = "index.html") {
        std::vector<std::string> urls;
        {
            std::scoped_lock lock{hostMutex};
            if (!attached)
                throw std::logic_error("webfront::Pairing::addresses(): no application uses this pairing yet");
            urls = host.publicOrigins;
        }
        const auto target = entrance(page);
        for (auto& url : urls)
            url += "/" + target;
        return urls;
    }

    /// Withdraws the addresses that were not used yet.
    void withdraw() {
        std::scoped_lock lock{mutex};
        pending.clear();
    }

    [[nodiscard]] std::vector<PairedClient> clients() const {
        std::scoped_lock          lock{mutex};
        std::vector<PairedClient> result;
        for (const auto& [id, client] : paired)
            result.push_back({id, client.since});
        return result;
    }

    /// Refuses a browser from now on and closes its pages; an answer being sent finishes. False when it is not paired. Not to
    /// be called with a lock that a callback of the application takes.
    bool revoke(const std::string& client) {
        {
            std::scoped_lock lock{mutex};
            if (paired.erase(client) == 0)
                return false;
        }
        std::scoped_lock lock{hostMutex};
        if (host.revoked)
            host.revoked(client);
        return true;
    }

    /// Withdraws the addresses and revokes every browser.
    void revokeAll() {
        withdraw();
        for (const auto& client : clients())
            revoke(client.id);
    }

    // What the application uses.

    void attach(Host application) override {
        std::scoped_lock lock{hostMutex};
        if (attached)
            throw std::logic_error("webfront::Pairing: one pairing serves one application");
        attached = true;
        host     = std::move(application);
        std::scoped_lock names{mutex};
        cookieName = "wf-paired-" + host.port;  // cookies are shared by the ports of a host
    }
    void detach() noexcept override {
        std::scoped_lock lock{hostMutex};  // waits for a revocation that is closing pages
        host.revoked = nullptr;
    }

    [[nodiscard]] bool admits(const std::string& client) const override {
        std::scoped_lock lock{mutex};
        return paired.contains(client);
    }

    [[nodiscard]] http::GateAnswer answer(const http::Request& request, bool ownOrigin) override {
        auto       client = clientOf(request);
        const auto target = request.uri.substr(0, request.uri.find('?'));
        if (target == path) {
            if (request.method == http::Request::Method::Get || request.method == http::Request::Method::Head)
                return {.reply = page(http::Response::ok, pairingPage(automation::channel::nonce())), .client = {}};
            if (request.method == http::Request::Method::Post)
                return {.reply = exchange(request, ownOrigin, std::move(client)), .client = {}};
        }
        if (client.empty())
            return {.reply = page(http::Response::forbidden, Document{std::string(refusal), "default-src 'none'"}), .client = {}};
        return {.reply = {}, .client = std::move(client)};
    }

private:
    struct Secret {
        std::string                           value;
        std::chrono::steady_clock::time_point expiry;
    };
    struct Client {
        std::string                           secret;
        std::chrono::system_clock::time_point since;
    };
    struct Document {
        std::string text, policy;
    };

    // The link is a navigation started by this very page: a cookie that SameSite=Strict withheld from one started by another
    // site is then sent.
    static constexpr std::string_view refusal =
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
        "<title>Not paired</title><h1>This browser is not paired</h1><p>Open the address that the application announced, or "
        "ask it for a new one.</p><p>Already paired? <a href=\"\">Open this page again</a>.</p></html>\n";

    static Document pairingPage(const std::string& nonce) {
        return {"<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
                "<title>Pairing</title><p id=\"said\" role=\"status\">Pairing this browser needs JavaScript.</p><script nonce=\""
                    + nonce + R"(">
const say = text => { document.getElementById("said").textContent = text; };
const [, secret, page] = /^#([0-9a-f]{64})\/(.*)$/.exec(location.hash) ?? [];
history.replaceState(null, "", location.pathname);
say("Pairing this browser...");
if (!secret) say("This address holds no pairing secret. Ask the application for a new one.");
else fetch(location.pathname, {method: "POST", headers: {")"
                    + std::string(secretHeader) + R"(": secret}}).then(answer => {
    if (!answer.ok) return say("This address was already used, has expired or was withdrawn. Ask the application for a new one.");
    const target = new URL(page || "index.html", location.origin + "/");
    if (target.origin === location.origin) location.replace(target);
    else say("This browser is paired.");
}).catch(() => say("The application did not answer."));
</script></html>
)",
                "default-src 'none'; script-src 'nonce-" + nonce + "'; connect-src 'self'"};
    }

    static http::RouteReply page(http::Response::StatusCode status, Document document) {
        auto reply = http::textReply(status, std::move(document.text), "text/html; charset=utf-8");
        reply.headers.emplace_back("Content-Security-Policy", std::move(document.policy) + "; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
        protect(reply);
        return reply;
    }

    static void protect(http::RouteReply& reply) {
        reply.headers.emplace_back("Cache-Control", "no-store");
        reply.headers.emplace_back("Referrer-Policy", "same-origin");
        reply.headers.emplace_back("X-Content-Type-Options", "nosniff");
    }

    /// The paired client whose cookie the request presents; empty when there is none.
    [[nodiscard]] std::string clientOf(const http::Request& request) const {
        const auto       cookies = detail::requestCookies(request);
        std::scoped_lock lock{mutex};
        for (const auto& [name, value] : cookies) {
            const auto dot = value.find('.');
            if (name != cookieName || dot == std::string::npos)
                continue;
            const auto found = paired.find(value.substr(0, dot));
            if (found != paired.end() && detail::viewSecretMatches(found->second.secret, std::string_view(value).substr(dot + 1)))
                return found->first;
        }
        return {};
    }

    http::RouteReply exchange(const http::Request& request, bool ownOrigin, std::string client) {
        http::RouteReply reply;
        reply.contentLength = 0;
        protect(reply);
        const auto presented = request.getHeadersValues(secretHeader);
        // Another site can neither pair a browser of its visitors nor use the attempts up.
        if (!ownOrigin || presented.size() != 1) {
            reply.status = http::Response::forbidden;
            return reply;
        }
        std::scoped_lock lock{mutex};
        const bool       valid = take(presented.front());
        if (!client.empty() && paired.contains(client))
            return reply;  // already paired: its cookie stays
        if (!valid) {
            if (++attempts >= limits.maxAttempts)
                pending.clear();
            reply.status = http::Response::forbidden;
            return reply;
        }
        const auto id     = automation::channel::nonce().substr(0, 16);
        const auto secret = automation::channel::nonce();
        // The page's own scheme: a proxy may hide the HTTPS that the browser sees, and Secure is refused to a page in HTTP.
        const auto origin = request.getHeaderValue("Origin");
        const bool secure = origin && std::string_view(*origin).starts_with("https://");
        reply.headers.emplace_back("Set-Cookie", cookieName + "=" + id + "." + secret + "; Path=/; HttpOnly; SameSite=Strict" + (secure ? "; Secure" : ""));
        paired.emplace(id, Client{secret, std::chrono::system_clock::now()});
        return reply;
    }

    /// Uses a pending secret up; false when it is unknown or expired. Every one is compared. Caller holds the lock.
    bool take(std::string_view presented) {
        const auto instant = now();
        std::erase_if(pending, [instant](const Secret& secret) {
            return instant >= secret.expiry;
        });
        return std::erase_if(pending,
                             [presented](const Secret& secret) {
                                 return detail::viewSecretMatches(secret.value, presented);
                             })
               != 0;
    }

    const PairingOptions          limits;
    const Clock                   now;
    mutable std::mutex            mutex;  // never held while `host` is called
    std::deque<Secret>            pending;
    std::map<std::string, Client> paired;
    unsigned                      attempts = 0;
    std::string                   cookieName{"wf-paired"};
    std::mutex                    hostMutex;
    bool                          attached = false;
    Host                          host;
};

}  // namespace webfront
