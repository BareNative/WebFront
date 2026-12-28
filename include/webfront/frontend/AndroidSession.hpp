// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — frontend
// Role: One page of the Android WebView frontend, written against the host's port: resources, bridge, origin rules and navigation, with no JNI.
// Thread: ui-loop | Alloc: unrestricted
// LLM: toolkit-independent; resource() blocks the engine's request thread, everything else runs on the interface thread (the main thread)

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../ContentPolicy.hpp"
#include "../ViewAssociation.hpp"
#include "DirectBridge.hpp"
#include "DirectResources.hpp"
#include "EmbeddedFrontend.hpp"
#include "ScriptDialogs.hpp"
#include "Url.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if !defined(_WIN32)

namespace webfront::frontend::detail::android {

/// The origin the system WebView gives the application's pages: the only host the engine treats as a secure context without a
/// certificate (WebViewAssetLoader's), measured by #1081. WebFront maps it to the direct origin of the application (ADR-017).
inline constexpr std::string_view engineOrigin = "https://appassets.androidplatform.net";

/// What a session asks of the Java side that owns the WebView. The JNI adapter implements it over the `WebFrontView` class and
/// the tests over a double; nothing of the toolkit crosses this interface.
class HostPort {
public:
    virtual ~HostPort() = default;
    /// Runs `work` on the interface thread (the main thread), from any thread, in the order of the calls. May drop it once the host is gone.
    virtual void runOnInterface(std::function<void()> work) = 0;
    /// On the interface thread: navigates the WebView to `url`.
    virtual void load(const std::string& url) = 0;
    /// On the interface thread: answers the message `handle` of the page (the text is `<number>|<answer>` or `<number>!<reason>`).
    virtual void answer(std::uint64_t handle, const std::string& text) = 0;
    /// On the interface thread: answers the message `handle` of the page that came as bytes (the frame is `<serial><status><payload>`, the
    /// status `|` for an answer and `!` for a refusal).
    virtual void answerBinary(std::uint64_t handle, const std::string& frame) = 0;
    /// On the interface thread: hands `url` to the system (a browser, a mail or phone application).
    virtual void openExternally(const std::string& url) = 0;
    /// On the interface thread, once: removes the WebView and forgets the session.
    virtual void destroy() = 0;
};

/// What the engine gets for a request of its origin: a status, header fields and a body.
struct Resource {
    int                                              status = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string                                      body;
};

/// What the engine does with a navigation.
enum class NavigationDecision { allow, external, block };

/// The values of a request that the engine gives and the application's server must see as its own.
[[nodiscard]] inline std::string directValueOf(std::string_view value) {
    if (value.starts_with(engineOrigin))
        return std::string(webfront::detail::directOrigin) + std::string(value.substr(engineOrigin.size()));
    return std::string(value);
}

/**
 * @brief The page of one WebView, without the toolkit (ADR-017, ADR-033): its resources, its bridge and its rules.
 *
 * `resource()` is called by the engine's request threads and blocks until the application's server answers; every other
 * member runs on the interface thread, which is the one the bridge of the page and the application's sends are joined to.
 * What the page posts is judged here (the main frame of the application's origin only), never by the Java side.
 */
class Session {
public:
    Session(std::shared_ptr<HostPort> given, std::string address, ViewOptions given_options)
        : host(std::move(given)), options(std::move(given_options)), policy(address, options.contentPolicy), url(std::move(address)) {
        if (!host)
            throw std::invalid_argument("An Android session needs its host");
        if (!options.launch.direct)
            throw std::logic_error("AndroidWebViewFrontend: Android pages come from the application's own origin; set WebFrontConfig::directView "
                                   "(the HTTP path needs a listening socket, which this frontend does not give a page by default)");
        const auto toInterface = [host = host](std::function<void()> work) {
            host->runOnInterface(std::move(work));
        };
        // The answers of the application are consumed by the request thread that waits for them: no hand-off to the interface thread.
        resources = std::make_shared<DirectResources>(options.launch.direct, [](std::function<void()> work) {
            work();
        });
        if (options.launch.direct->openBridge) {
            bridge  = DirectBridge::create(options.launch.direct, toInterface);
            channel = "wf" + webfront::detail::newViewSecret().substr(0, 32);
        }
    }
    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;

    /// The address of the first page, on the engine's origin.
    [[nodiscard]] const std::string& address() const noexcept {
        return url;
    }
    /// The name of the page's message port, a secret of the launch; empty when the application has no bridge.
    [[nodiscard]] const std::string& portName() const noexcept {
        return channel;
    }
    /// The script that runs at the start of the main document, before the page's own: the channel of the bridge and the proof of the view.
    [[nodiscard]] std::string documentStartScript() const {
        std::string script;
        if (bridge)
            script += DirectBridge::channelScriptOverPort(channel, engineOrigin);
        script += webfront::detail::viewSecretScript(options.launch.secret, engineOrigin);
        return script;
    }
    /// The same, for a WebView that carries ArrayBuffers (`WEB_MESSAGE_ARRAY_BUFFER`): the bytes of a message cross as bytes. The host picks the one
    /// its engine supports; the session answers each message in the form it came.
    [[nodiscard]] std::string binaryDocumentStartScript() const {
        std::string script;
        if (bridge)
            script += DirectBridge::channelScriptOverBinaryPort(channel, engineOrigin);
        script += webfront::detail::viewSecretScript(options.launch.secret, engineOrigin);
        return script;
    }
    /// What the page may be given: the origin rules of the document start script and of the message port.
    [[nodiscard]] static std::string_view origin() noexcept {
        return engineOrigin;
    }

    /// From any request thread of the engine: the answer of the application's server to a request of the engine's origin (a 503 when it
    /// did not answer: the application shut down, the exchange failed), and nothing for another origin. Blocks.
    [[nodiscard]] std::optional<Resource>
    resource(std::string_view method, std::string_view requestUrl, const std::vector<std::pair<std::string, std::string>>& headers) {
        const auto target = targetOf(requestUrl);
        if (!target)
            return std::nullopt;  // another origin: the engine's own rules and the content policy decide, never this session
        if (closed.load())
            return unanswered(503);
        http::InternalRequest asked;
        if (!method.empty())
            asked.method = std::string(method);
        asked.target = *target;
        asked.host   = resources->host();
        for (const auto& [name, value] : headers) {
            // The engine does not decode a Content-Encoding it is given for an intercepted request (measured by #1081): the server is
            // told that the page takes the bytes as they are.
            if (http::InternalResponse::sameField(name, "Accept-Encoding"))
                continue;
            asked.headers.emplace_back(name, directValueOf(value));
        }
        auto promise = std::make_shared<std::promise<std::optional<http::InternalResponse>>>();
        auto future  = promise->get_future();
        resources->ask(std::move(asked), [promise](std::optional<http::InternalResponse> response) {
            promise->set_value(std::move(response));
        });
        auto response = future.get();
        if (!response)
            return unanswered(503);
        Resource answer;
        answer.status = static_cast<int>(response->status);
        for (auto& [name, value] : response->headers) {
            // The framing of the internal connection is not the engine's business, and the engine sets the length of the body it is given. The
            // host reads the length of a HEAD answer, which has no body, and gives it to the engine as the size of an empty stream.
            if ((http::InternalResponse::sameField(name, "Content-Length") && method != "HEAD") || http::InternalResponse::sameField(name, "Connection")
                || http::InternalResponse::sameField(name, "Keep-Alive") || http::InternalResponse::sameField(name, "Transfer-Encoding"))
                continue;
            answer.headers.emplace_back(name, value);
        }
        answer.body = std::move(response->body);
        return answer;
    }

    [[nodiscard]] static Resource unanswered(int status) {
        // The engine's origin is not a host of the network: a request that fails must not be left to the engine, which would look for it there.
        return Resource{status, {{"Content-Type", "text/plain; charset=utf-8"}}, "The application did not answer"};
    }

    /// The request target ("/path?query") of a URL of the engine's origin, nothing for another origin.
    [[nodiscard]] static std::optional<std::string> targetOf(std::string_view requestUrl) {
        return DirectResources::targetOf(directValueOf(requestUrl));
    }

    /// On the interface thread: a message of the page (`<number>|<text>`), `handle` naming where its answer goes. Only the main
    /// frame of the application's origin is given the bridge: the port is no proof of origin, the frame is checked here.
    void message(std::uint64_t handle, bool mainFrame, std::string_view frameOrigin, std::string_view text) {
        const auto bar    = text.find('|');
        const auto number = bar == std::string_view::npos ? std::string("0") : std::string(text.substr(0, bar));
        const auto refuse = [&](std::string_view why) {
            host->answer(handle, number + "!" + std::string(why));
        };
        if (closed.load() || !bridge || !mainFrame || frameOrigin != engineOrigin)
            return refuse("The bridge is not offered to this frame");
        if (bar == std::string_view::npos || number.empty() || number.find_first_not_of("0123456789") != std::string::npos)
            return refuse("Malformed request");
        bridge->posted(text.substr(bar + 1), [host = host, handle, number](std::string value) {
            host->answer(handle, number + "|" + value);
        });
    }

    /// On the interface thread: a message of the page that came as bytes (`<serial: 4 bytes><frame of DirectBridge::postedBinary>`), under the
    /// same rules as `message()`.
    void messageBinary(std::uint64_t handle, bool mainFrame, std::string_view frameOrigin, std::string_view bytes) {
        std::string serial(bytes.substr(0, std::min<std::size_t>(4, bytes.size())));
        serial.resize(4, '\0');
        const auto answer = [host = host, handle, serial](char status, std::string_view payload) {
            std::string frame = serial;
            frame.push_back(status);
            frame.append(payload);
            host->answerBinary(handle, frame);
        };
        if (bytes.size() < 5)
            return answer('!', "Malformed request");
        if (closed.load() || !bridge || !mainFrame || frameOrigin != engineOrigin)
            return answer('!', "The bridge is not offered to this frame");
        bridge->postedBinary(bytes.substr(4), [answer](std::string value) {
            answer('|', value);
        });
    }

    /// On the interface thread: what the engine does with a navigation. What is not the application's goes to the system,
    /// never into its view.
    [[nodiscard]] NavigationDecision navigation(std::string_view destination, bool mainFrame) noexcept {
        try {
            if (closed.load())
                return NavigationDecision::block;
            if (!mainFrame || policy.allowsNavigation(std::string(destination)))
                return NavigationDecision::allow;  // a frame inside the page: its content is judged by its origin when it posts
            for (const auto scheme : {"http:", "https:", "mailto:", "tel:"})
                if (destination.starts_with(scheme)) {
                    host->openExternally(std::string(destination));
                    break;
                }
        } catch (...) { }
        return NavigationDecision::block;
    }

    /// What becomes of a script dialog (`alert`, `confirm`, `prompt`, `beforeunload`) of the frame at `frameUrl`: a frame that is not the
    /// application's, or a closed session, gets a dismissed answer without a box; the application's test handler (ViewOptions::answerScriptDialog)
    /// answers in place of the box; otherwise the host shows its box and gives the answer back.
    struct DialogDecision {
        bool               show = false;
        ScriptDialogAnswer answer{};
    };
    [[nodiscard]] DialogDecision dialog(const ScriptDialog& dialog, std::string_view frameUrl) noexcept {
        try {
            if (closed.load() || !policy.isApplicationOrigin(frameUrl))
                return {};
            if (options.answerScriptDialog)
                return {false, options.answerScriptDialog(dialog)};
            return {true, {}};
        } catch (...) {
            return {};
        }
    }

    /// Whether the frame at `frameUrl` is the application's: the only page a file chooser, a permission or a download is granted to (the engine names no frame
    /// for a chooser: the page of the view is judged).
    [[nodiscard]] bool isApplicationFrame(std::string_view frameUrl) const noexcept {
        try {
            return !closed.load() && policy.isApplicationOrigin(frameUrl);
        } catch (...) {
            return false;
        }
    }

    /// On the interface thread: the main document is replaced (a navigation, a reload): the connections it held are lost.
    void documentGone() {
        if (bridge)
            bridge->documentGone();
    }

    /// On the interface thread: the engine's render process ended. Returns whether the view is to load its page again (ViewOptions::webProcessLost).
    [[nodiscard]] bool processLost(std::string_view reason) noexcept {
        if (bridge)
            bridge->documentGone();
        return reloadsAfterWebProcessLoss(options.webProcessLost, reason);
    }

    /// Loads the first page, on the interface thread.
    void load() {
        host->load(url);
    }

    /// On the interface thread: nothing the page or the application sends reaches the other side any more. Idempotent.
    void close() noexcept {
        if (closed.exchange(true))
            return;
        if (bridge)
            bridge->close();
        resources->close();
        host->destroy();
    }

    [[nodiscard]] bool isClosed() const noexcept {
        return closed.load();
    }
    [[nodiscard]] const ViewOptions& viewOptions() const noexcept {
        return options;
    }
    [[nodiscard]] std::size_t connectionCount() const noexcept {
        return bridge ? bridge->connectionCount() : 0;
    }

private:
    std::shared_ptr<HostPort>            host;
    ViewOptions                          options;
    webfront::detail::BoundContentPolicy policy;
    std::string                          url;
    std::string                          channel;
    std::shared_ptr<DirectResources>     resources;
    std::shared_ptr<DirectBridge>        bridge;
    std::atomic<bool>                    closed{false};
};

}  // namespace webfront::frontend::detail::android

#endif  // !defined(_WIN32)
