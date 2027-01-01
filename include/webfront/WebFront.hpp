// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2022-01-18
//
// WebFront — core
// Role: Main orchestration API: BasicWF owns the HTTP server, the connected browsers, the registered callbacks and the server thread.
// Thread: ui-loop | Alloc: unrestricted
// LLM: public API; read AGENTS.md invariants and the class contracts before the implementation

#pragma once

#include "BridgeError.hpp"
#include "Broadcast.hpp"
#include "Callers.hpp"
#include "DeferredCalls.hpp"
#include "details/CppFunction.hpp"
#include "details/SpaceState.hpp"
#include "dom/Document.hpp"
#include "frontend/Frontend.hpp"
#include "frontend/HostedWindow.hpp"
#include "frontend/StartupTrace.hpp"
#include "frontend/Url.hpp"
#include "frontend/WindowControl.hpp"
#include "http/HTTPServer.hpp"
#include "Introspection.hpp"
#include "JsFunction.hpp"
#include "JsFunctionSender.hpp"
#include "mcp/DeferredTools.hpp"
#include "NetworkExposure.hpp"
#include "networking/TCPNetworkingStdnet.hpp"
#include "ReadBinding.hpp"
#include "Stream.hpp"
#include "system/DefaultFS.hpp"
#include "system/IndexFS.hpp"
#include "system/WindowsCompat.hpp"
#include "Task.hpp"
#include "UISubscribers.hpp"
#include "ViewAssociation.hpp"
#include "Watches.hpp"
#include "weblink/ChannelTransport.hpp"
#include "weblink/DomBatch.hpp"
#include "weblink/Messages.hpp"
#include "weblink/WebLink.hpp"
#include "weblink/WebSocketTransport.hpp"

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace webfront {

namespace pty::detail {
struct PageRegistration;
}  // namespace pty::detail

template <typename App>
class BasicSpace;

namespace detail {
template <typename App>
struct BridgeHost;
}  // namespace detail

inline constexpr std::string_view version = "1.7.1";

namespace testing {
/// Test-only access to the connection identifiers of an application; not part of the API.
template <typename Application>
struct ConnectionIds;
/// Test-only access to the launch secret of an application; not part of the API.
template <typename Application>
struct LaunchSecret;
}  // namespace testing

using NetProvider     = networking::TCPStdnet;
using ConnectionError = std::runtime_error;

template <typename WebFront>
class BasicUI {
    WebFront*         webFront;  ///< Never null: the only constructor takes a reference, and there is no default constructor.
    WebLinkId         webLinkId;
    WebLinkGeneration generation;

public:
    BasicUI(WebFront& wf, WebLinkId id, WebLinkGeneration connectionGeneration) : webFront(&wf), webLinkId(id), generation(connectionGeneration) { }

    /// Identifies this browser's connection among those connected. The 16-bit identifier of a released connection
    /// is reused after 65,536 later connections; the value also carries the connection's generation, which is never
    /// reused, so id() alone does not tell two connections apart over time: compare values instead.
    [[nodiscard]] WebLinkId id() const noexcept {
        return webLinkId;
    }

    /// Two values are equal when they belong to the same application, have the same id() and the same connection
    /// generation. A value never refers to a connection other than its own: once that connection closes, the value
    /// reaches no browser (calls are dropped, typed calls fail, pendingWrites() is 0), even after its identifier is
    /// reused, and it equals no later connection's value. Removing values in subscribeUIClosed is still advisable, to
    /// free them and keep stale ones out of an "authorized clients" list. A value must not outlive its application:
    /// comparing or using it afterwards reads a dangling application address, whose result is meaningless. Assigning a
    /// value is not atomic: a container of values shared between threads needs a lock.
    [[nodiscard]] friend bool operator==(const BasicUI& a, const BasicUI& b) noexcept {
        return a.webFront == b.webFront && a.webLinkId == b.webLinkId && a.generation == b.generation;
    }

    /**
     * @brief Injects a Javascript script in the client
     *
     * @param script
     */
    void addScript(std::string_view script) const {
        const auto link = webFront->findLink(webLinkId, generation);
        if (!link)
            throw ConnectionError("Connection with client lost");
        link->sendCommand(msg::TextCommand(msg::TxtOpcode::injectScript, script));
    }

    /// Queues one DOM command on the bridge context. Rejections arrive at wfDom.rejected(batchId, reason).
    void sendDomBatch(const msg::DomBatch& batch) const {
        const auto link = webFront->findLink(webLinkId, generation);
        if (!link)
            throw ConnectionError("Connection with client lost");
        link->sendCommand(batch);
    }

    /// One shared DOM document for this connection; call only on the server thread.
    [[nodiscard]] auto document() const {
        return dom::Document<BasicUI>{*this};
    }

private:
    template <typename>
    friend class dom::Document;
    template <typename>
    friend struct detail::BridgeHost;
    [[nodiscard]] auto domState() const {
        return webFront->domState(webLinkId, generation);
    }

public:
    /// The frames queued for this browser and not yet written to the network; 0 once its connection is gone.
    [[nodiscard]] std::size_t pendingWrites() const {
        const auto link = webFront->findLink(webLinkId, generation);
        return link ? link->pendingWrites() : 0;
    }

    /**
     * @brief Creates a Javascript function object.
     *
     * @param functionName
     * @return JsFunction<WebFront>
     */
    [[nodiscard]] JsFunction<WebFront> jsFunction(std::string_view functionName) const {
        return JsFunction{functionName, *webFront, webLinkId, generation};
    }

    template <typename R>
    [[nodiscard]] JsFunction<WebFront, R> jsFunction(std::string_view functionName) const {
        return JsFunction<WebFront, R>{functionName, *webFront, webLinkId, generation};
    }

    /** @brief Starts a coroutine owned by the application; the returned handle can cancel it. */
    TaskHandle spawn(Task task) const {
        return webFront->spawn(std::move(task));
    }

    /// A sender completing once at most `limit` frames await the network for this browser, or at once when it is gone;
    /// co_await propagates the task's stop token. It paces output to a browser that reads slower than it is written.
    [[nodiscard]] auto writesAtMost(std::size_t limit) const {
        using Link = typename decltype(webFront->findLink(webLinkId, generation))::element_type;
        return detail::WritesAtMost<Link>{webFront->findLink(webLinkId, generation), limit};
    }

    /// A sender completing on the server context after the duration; see BasicWF::resumeAfter.
    template <typename Rep, typename Period>
    [[nodiscard]] auto resumeAfter(std::chrono::duration<Rep, Period> duration) const {
        return webFront->resumeAfter(duration);
    }

    /// True when this connection proved, with the secret of this launch, that it comes from the view of an embedded
    /// frontend of this application (CEF, WebView2, WKWebView, WebKitGTK). The system browser never is: no secret is
    /// given to it, whatever its address. False once the connection is gone.
    [[nodiscard]] bool isEmbeddedView() const {
        return webFront->isEmbeddedView(webLinkId, generation);
    }

    /// The view this connection proved to be, among those a host mounted with BasicWF::viewProofs(); 0 for any other
    /// connection (the application's own view, the system browser, a remote client) and once the connection is gone. It
    /// stays after the view is replaced, when isEmbeddedView() turns false: a graphics session tells the two apart.
    [[nodiscard]] std::uint64_t viewId() const {
        return webFront->viewIdOf(webLinkId, generation);
    }

    /// What this connection holds of its view, to keep with work done later on its behalf (graphics::Session::defer):
    /// empty once the connection is gone or when it proved no hosted view.
    [[nodiscard]] ViewGrant viewGrant() const {
        return webFront->viewGrantOf(webLinkId, generation);
    }

    /// The native window this connection's view lives in, for a native dialog's parent (ADR-020). Only the view of an
    /// embedded frontend has one: any other connection (the system browser, a remote client, a loopback peer) gets
    /// `notEmbedded`, so a dialog never attaches to a window that is not the caller's. Otherwise the answers and the
    /// thread rule of frontend::NativeWindow::get() apply: call it on the interface thread (BasicWF::uiExecutor()).
    [[nodiscard]] frontend::NativeWindowResult nativeWindow() const {
        return webFront->nativeWindowOf(webLinkId, generation);
    }

    /// The browser this connection comes from, as webfront::Pairing names and revokes it (NetworkExposure::pairing); empty for
    /// a connection that was not paired. It says which browser, not who uses it, and never that it is local.
    [[nodiscard]] std::string pairedClient() const {
        return webFront->pairedClientOf(webLinkId, generation);
    }

    /// The secondary window this connection's view lives in, named as BasicWF::openSecondaryWindow() was given it (the name
    /// may be empty); nothing for the first window, for a connection that is no view of an embedded frontend, and once the
    /// connection is gone. The window proved it at the handshake with a secret of its own: the page does not choose it.
    [[nodiscard]] std::optional<std::string> windowPage() const {
        return webFront->windowPageOf(webLinkId, generation);
    }

    /// Control of the window this connection's view lives in, the first one or a secondary one (see windowPage()), on the
    /// interface thread (uiExecutor()); `unsupported` for a connection that is not a view of an embedded frontend. A view a
    /// host mounted (viewId()) answers with the window its container says it is in, such as a scene window.
    [[nodiscard]] frontend::WindowControlRef windowControl() const {
        return webFront->windowControlOf(webLinkId, generation);
    }

    /// The interface loop of the window this connection's view lives in: that of the frontend (BasicWF::uiExecutor()), or
    /// that of the window a host mounted the view in. It runs nothing for a hosted view without such a window.
    [[nodiscard]] frontend::UIExecutor uiExecutor() const {
        return webFront->uiExecutorOf(webLinkId, generation);
    }

    /// Whether openSecondaryWindow() can open a window beside the one this connection's view lives in.
    [[nodiscard]] bool canShowSecondaryWindow() const {
        return webFront->canShowSecondaryWindowFor(webLinkId, generation);
    }

    /// Opens `page` in a second window beside the one this connection's view lives in, as BasicWF::openSecondaryWindow()
    /// does beside the window of the frontend: same page names, same exceptions, and the thread rule of that function with
    /// uiExecutor(). A page opened from a second window is one more window of the first.
    void openSecondaryWindow(std::string_view page, WindowOptions options = {}) const {
        webFront->openSecondaryWindowFor(webLinkId, generation, page, std::move(options));
    }

    /// The only criterion of a "local client" for system services (ADR-020, rule 3): an embedded view, or a
    /// loopback peer when the application set WebFrontConfig::trustLoopbackClients. The address is otherwise never
    /// consulted. False once the connection is gone.
    [[nodiscard]] bool isLocalClient() const {
        return webFront->isLocalClient(webLinkId, generation);
    }

    /// The path on which this browser opened its bridge, decoded and normalized as a file request reads it (a '+' stays a
    /// '+', "%20" is a space), without the query: by default the directory of its page, "/" for a page at the root, "/a/b/" for `/a/b/index.html`. Under a
    /// space, the path within it: "/" for a page of `/s/abc/`, "/sub/" for one of `/s/abc/sub/`. The client chooses it,
    /// so it locates the page and proves nothing. Still known to the closed handlers; empty once the connection is released.
    [[nodiscard]] std::string path() const {
        return webFront->pathOf(webLinkId, generation);
    }

    /// The path of the space this browser belongs to ("/s/abc/"), empty outside a space or once the connection is released.
    [[nodiscard]] std::string spacePath() const {
        return webFront->spacePathOf(webLinkId, generation);
    }

    /// The identity the page of this connection announced: 32 hexadecimal characters it drew when it loaded, the same on
    /// each of its reconnections, to give a page back its state. The client chooses it: it proves nothing, and must not
    /// grant anything. Empty for a client that announces none. Still known to the closed handlers.
    [[nodiscard]] std::string pageId() const {
        return webFront->pageIdOf(webLinkId, generation);
    }

    /// A read URL on `route` for this browser's connection: the page reads it with `<img>`, `<video>`, `fetch` or a
    /// download; `path` is what the route's handler receives (ReadGrant::rest). Unless `options.transferable`, the URL
    /// works only from the browser client of this connection and only while the connection is open; it stays valid for
    /// repeated requests (byte ranges). Throws ReadRefused when the connection is gone, when it is not the view of an
    /// embedded frontend and WebFrontConfig::remoteFileTransport was not declared, or when the options are unacceptable.
    [[nodiscard]] std::string grantRead(const ReadRoute& route, std::string_view path, ReadOptions options = {}) const {
        // A generation is only unique within its application: a route of another one would own the wrong connection.
        if (route.binding().get() != webFront->readBinding.get())
            throw ReadRefused("The read route belongs to another application");
        return route.binding()->grant(generation, route.id(), route.prefix(), path, std::move(options));
    }

    /// Lazy typed call; co_await propagates the receiver's stop token. Cancellation
    /// stops waiting locally; a JavaScript function already dispatched keeps running.
    template <typename R = void>
    [[nodiscard]] JsFunctionSender<WebFront, R> jsFunctionSender(std::string_view functionName) const {
        return JsFunctionSender<WebFront, R>{functionName, *webFront, webLinkId, generation};
    }
};

namespace detail {
/// The application that currently shows a window through `Frontend`, process-wide like the frontend itself: only one
/// show() at a time can own it, so a second application's request never reaches the first's window.
template <typename Frontend>
struct FrontendSessionOwner {
    static inline std::atomic<const void*> owner{nullptr};
};

/// True for the loopback address of either family, including an IPv4 loopback seen through a dual-stack socket (::ffff:127.0.0.1).
template <typename Address>
[[nodiscard]] bool isLoopbackAddress(const Address& address) {
    if (address.is_loopback())
        return true;
    if constexpr (requires {
                      address.is_v6();
                      address.to_v6().is_v4_mapped();
                      address.to_v6().to_bytes();
                  }) {
        if (address.is_v6()) {
            const auto v6 = address.to_v6();
            return v6.is_v4_mapped() && v6.to_bytes()[12] == 127;
        }
    }
    return false;
}

template <frontend::FrontendType Frontend>
inline int ensureFrontendInitialized() {
    static std::once_flag initialized;
    std::call_once(initialized, [] {
        frontend::detail::traceStartup("frontend initialization");
        // Through a pointer the optimizer does not follow: the initialize() of a frontend that is not compiled always throws,
        // and MSVC would report the trace below as unreachable (C4702).
        void (*volatile initializeFrontend)() = [] {
            Frontend::initialize();
        };
        initializeFrontend();
        frontend::detail::traceStartup("frontend initialized");
    });
    return 0;
}

/// Like makeCppFunctionHandler for a callback that answers later: it returns the sender of the callback, which owns the decoded
/// arguments and the calling UI (they live in its operation state). A callback that takes them by reference, a coroutine for instance, can thus
/// use them until it completes, long after this handler returned.
template <http::BuffersPolicyType Policy, typename... Args, typename Function>
auto makeDeferredHandler(Function&& function) {
    using StoredFunction = std::decay_t<Function>;
    auto callable        = std::make_shared<StoredFunction>(std::forward<Function>(function));

    return [callable = std::move(callable)](std::span<const std::byte> data, auto&&... caller) {
        // The caller (the calling UI) is kept with the arguments, as a copy: a callback taking it by reference lives as long as them.
        using State = std::pair<std::tuple<std::decay_t<decltype(caller)>...>, std::tuple<Args...>>;
        auto state  = std::make_shared<State>(std::tuple<std::decay_t<decltype(caller)>...>{caller...}, std::tuple<Args...>{});
        try {
            std::apply(
                [&](auto&... decoded) {
                    (msg::FunctionCall<Policy>::decodeParameter(decoded, data), ...);
                },
                state->second);
            if (!data.empty())
                throw std::runtime_error("Function call contains trailing parameter data");
        } catch (const std::exception& error) {
            throw detail::makeBridgeError(bridge_code::malformed, error.what());
        }
        auto sender = std::apply(
            [&](auto&... kept) {
                return std::apply(
                    [&](auto&... decoded) {
                        return std::invoke(*callable, kept..., decoded...);
                    },
                    state->second);
            },
            state->first);
        // The callable is kept with the state until the sender completes: its coroutine refers to the callable's captures,
        // which must outlive a registration released meanwhile (a space destroyed while the call runs).
        if constexpr (is_stream<decltype(sender)>::value) {
            // The producer of a stream may refer to the arguments and to the callable too: they live as long as it does.
            sender.produce = [state = std::move(state), callable, produce = std::move(sender.produce)](auto out) {
                return produce(std::move(out));
            };
            return sender;
        } else
            return networking::ex::let_value(networking::ex::just(std::move(state), callable), [sender = std::move(sender)](auto&, auto&) mutable {
                return std::move(sender);
            });
    };
}

// Bridges a deduced <Return, tuple<DecayedArgs...>> pair back to the explicit-template cppFunction
// overload, so the deduced and explicit registration paths share one dispatch/response implementation.
template <typename R, typename Tuple>
struct ApplyArgs;
template <typename R, typename... Args>
struct ApplyArgs<R, std::tuple<Args...>> {
    template <typename Self, typename Function, typename... Extra>
    static bool invoke(Self& self, std::string functionName, Function&& function, Extra&&... extra) {
        return self.template cppFunction<R, Args...>(std::move(functionName), std::forward<Function>(function), std::forward<Extra>(extra)...);
    }
};

/// The TypeScript type of what a callback that answers later resolves its Promise with: the result of a task
/// (ResultTask<R>), the single value of another sender when its completions can be read without an environment, else `unknown`.
template <typename Sender>
struct DeferredTypescript {
    static std::string name() {
        if constexpr (requires { typename deferred_value_t<Sender>::type; })
            return inspect::typescriptType<typename deferred_value_t<Sender>::type>();
        else
            return "unknown";
    }
    static void declare(std::vector<inspect::StructureDeclaration>& structures) {
        if constexpr (requires { typename deferred_value_t<Sender>::type; })
            inspect::detail::declareStructures<typename deferred_value_t<Sender>::type>(structures);
    }
};
template <typename Result, typename Environment>
struct DeferredTypescript<networking::ex::task<Result, Environment>> {
    static std::string name() {
        return inspect::typescriptType<Result>();
    }
    static void declare(std::vector<inspect::StructureDeclaration>& structures) {
        inspect::detail::declareStructures<Result>(structures);
    }
};

/// A self-contained return message carrying only 'error'.
template <typename Net, http::BuffersPolicyType Policy>
websocket::Frame<Net> makeFailureFrame(msg::CallId callId, const std::exception& error) {
    msg::FunctionReturn<Policy> failure;
    failure.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(failure.header().data()), failure.header().size())};
    failure.encodeParameter(error, frame);
    frame.freeze();
    return frame;
}

/// WebFront's own rejection of a call, with one of the codes of the bridge (bridge_code). Internal: the public ways to
/// reject (BridgeError thrown by a callback, WebLink::sendError) can never carry a reserved code.
template <typename Net, http::BuffersPolicyType Policy, typename Link>
void rejectWithBridgeCode(Link& link, msg::CallId callId, std::string_view code, const std::string& message) {
    if (callId != 0)
        link.sendFrame(makeFailureFrame<Net, Policy>(callId, makeBridgeError(code, message)));
}

/// A self-contained return message carrying `value`; throws when the value cannot be encoded (a string over the message size).
template <typename Net, http::BuffersPolicyType Policy, typename Value>
websocket::Frame<Net> encodeValueFrame(msg::CallId callId, const Value& value) {
    msg::FunctionReturn<Policy> result;
    result.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(result.header().data()), result.header().size())};
    if constexpr (!std::is_void_v<Value>)
        result.encodeParameter(value, frame);
    frame.freeze();
    return frame;
}

/// A self-contained message carrying one value of the stream that answers `callId`; throws when it cannot be encoded.
template <typename Net, http::BuffersPolicyType Policy, typename Value>
websocket::Frame<Net> encodeStreamItem(msg::CallId callId, const Value& value) {
    msg::StreamItem<Policy> item;
    item.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(item.header().data()), item.header().size())};
    item.encodeParameter(value, frame);
    item.setParametersCount(1);
    frame.freeze();
    return frame;
}

/// A stream item of no value: it opens the stream that answers `callId`.
template <typename Net, http::BuffersPolicyType Policy>
websocket::Frame<Net> encodeStreamOpening(msg::CallId callId) {
    msg::StreamItem<Policy> item;
    item.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(item.header().data()), item.header().size())};
    frame.freeze();
    return frame;
}

/// A self-contained return message carrying `value`, or the failure of its encoding.
template <typename Net, http::BuffersPolicyType Policy, typename Value>
websocket::Frame<Net> makeValueFrame(msg::CallId callId, const Value& value) {
    try {
        return encodeValueFrame<Net, Policy>(callId, value);
    } catch (const std::exception& error) {
        return makeFailureFrame<Net, Policy>(callId, error);
    }
}

/// A return message without value.
template <typename Net, http::BuffersPolicyType Policy>
websocket::Frame<Net> makeVoidFrame(msg::CallId callId) {
    msg::FunctionReturn<Policy> result;
    result.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(result.header().data()), result.header().size())};
    frame.freeze();
    return frame;
}

/// `record`, when the function has one, counts each call and its failure, whether it comes from the arguments, from the
/// callback or from the encoding of its value (ADR-027, section 7).
template <typename Net, http::BuffersPolicyType Policy, typename R, typename Callable>
auto makeCppFunctionResponder(Callable&& callable, std::shared_ptr<inspect::FunctionRecord> record = {}) {
    return [callable = std::forward<Callable>(callable),
            record   = std::move(record)](std::span<const std::byte> data, auto& link, msg::CallId callId, auto&&... caller) mutable {
        msg::FunctionReturn<Policy> result;
        result.setCallId(callId);
        websocket::Frame<Net>      frame{std::span(reinterpret_cast<const std::byte*>(result.header().data()), result.header().size())};
        const inspect::CallMeasure measure{record.get()};  // the handler owns the record while it runs
        // A failure may come from the callback or from encoding its value (a string over the wire
        // limit), which can leave 'result' partly encoded: failures are sent in a fresh message.
        try {
            if constexpr (std::is_void_v<R>)
                callable(data, caller...);
            else {
                auto value = callable(data, caller...);
                result.encodeParameter(value, frame);
                frame.freeze();
            }
        } catch (const std::exception& error) {
            measure.failed(error.what());
            frame = makeFailureFrame<Net, Policy>(callId, error);
        } catch (...) {
            measure.failed("Unknown C++ exception");
            frame = makeFailureFrame<Net, Policy>(callId, std::runtime_error{"Unknown C++ exception"});
        }
        if (callId != 0)
            link.sendFrame(std::move(frame));
    };
}
}  // namespace detail

namespace detail {
/// What an application that serves a document root is told once: a document root holds development files, and the
/// development path of an interface is not hand-written pages there but TypeScript/TSX in ui/ built by wf.
inline constexpr std::string_view developmentPathNote =
    "WebFront: serving local files from documentRoot (development only). The intended development path is a TypeScript/TSX "
    "interface in ui/, built with `wf dev` in the terminal of app.bootstrap(\"developer\"); an agent can run wf through MCP "
    "(docs/DEVELOPING_WITH_AGENTS.md).";

/// Set once the process has written developmentPathNote.
inline std::atomic_flag developmentPathNoted;

/// Where the note goes: std::cerr when null. Tests point it at a stream of their own.
inline std::ostream* developmentPathOutput = nullptr;

/// Writes developmentPathNote unless it was written already. @return whether this call wrote it
inline bool noteDevelopmentPath() {
    if (developmentPathNoted.test_and_set())
        return false;
    (developmentPathOutput ? *developmentPathOutput : std::cerr) << developmentPathNote << '\n';
    return true;
}
}  // namespace detail

/// Returns `text` when it is a port number: decimal digits, from 0 to 65535, without a sign or a leading zero ("0" asks for a
/// free port). Anything else (a service name such as "http", "00", "65536") throws std::invalid_argument naming `origin`,
/// because the resolver would accept some of those and bind a port other than the one announced.
[[nodiscard]] inline std::string validatedPort(std::string_view text, std::string_view origin) {
    unsigned value = 0;
    bool     valid = !text.empty() && text.size() <= 5 && (text.size() == 1 || text.front() != '0');
    for (const char c : text) {
        valid = valid && c >= '0' && c <= '9';
        if (valid)
            value = value * 10 + static_cast<unsigned>(c - '0');
    }
    if (!valid || value > 65535)
        throw std::invalid_argument(std::string(origin) + " must be a port number from 0 to 65535 (0 asks for a free port), not '" + std::string(text) + "'");
    return std::string(text);
}

/// The port that the environment variable WEBFRONT_PORT asks for, when it is set and not empty ("0" asks for a free port). A
/// value that is not a port number throws std::invalid_argument.
[[nodiscard]] inline std::optional<std::string> environmentPort() {
    std::string value;
#ifdef _WIN32
    // std::getenv is deprecated for MSVC (C4996, an error with /WX); _dupenv_s copies the value.
    char*  buffer = nullptr;
    size_t length = 0;
    if (_dupenv_s(&buffer, &length, "WEBFRONT_PORT") == 0 && buffer != nullptr) {
        value = buffer;
        std::free(buffer);
    }
#else
    if (const char* found = std::getenv("WEBFRONT_PORT"))
        value = found;
#endif
    if (value.empty())
        return std::nullopt;
    return validatedPort(value, "WEBFRONT_PORT");
}

/// The port of a configuration that does not choose one: WEBFRONT_PORT when it is set, "9002" otherwise. A server created
/// from such a configuration (an empty `WebFrontConfig::port`) also falls back to a free port when "9002" is taken.
[[nodiscard]] inline std::string defaultPort() {
    return environmentPort().value_or("9002");
}

/**
 * @brief Configuration for the newcomer-friendly default construction of BasicWF.
 *
 * An empty documentRoot means no local document root is configured: the default filesystem
 * (webfront::fs::DefaultFS) then performs no local filesystem access at all and serves only its
 * embedded assets. Setting documentRoot enables serving local files for development; see
 * webfront::fs::DefaultFS for the precedence between the embedded bridge script, the configured
 * root, and the embedded fallback page.
 */
struct WebFrontConfig {
    /// An address other than the loopback ones needs `exposure`: refused at construction otherwise (ADR-035).
    std::string address{"127.0.0.1"};
    /// "0" requests an ephemeral port with TCPStdnet. The frontend receives the bound port. Empty (the default) takes
    /// defaultPort(): WEBFRONT_PORT, else 9002, and then, 9002 being taken, a free port, so that several applications start side
    /// by side. A port that is chosen, here or by WEBFRONT_PORT, is never replaced: when it is taken the start fails.
    std::string           port{};
    std::filesystem::path documentRoot{};
    ContentPolicy         contentPolicy{};
    /// Initial window of the embedded frontends; the title defaults to the executable's name.
    WindowOptions window{};
    /// Treats a connection whose peer address is the loopback as a local client (UI::isLocalClient) although it is
    /// not the view of an embedded frontend. This reintroduces a decision by address: it is unsafe on a shared machine
    /// and behind a local proxy or an SSH tunnel, which also arrive from the loopback. Off by default (ADR-020).
    bool trustLoopbackClients = false;
    /// How the application declares that a connection other than the view of an embedded frontend (the system browser
    /// among them) reaches it, which decides whether such a connection may read files (ADR-020 rule 3). Never deduced
    /// from an address or a `Forwarded` header. `loopbackAttested` is refused at construction unless `address` is a
    /// loopback address; the other declarations are the integrator's word, which WebFront does not verify.
    RemoteFileTransport remoteFileTransport = RemoteFileTransport::refused;
    /// Allows the optional PtyPage component. Requires a literal loopback bind and a bridge policy limited to the application's Origin.
    bool allowPtyPages = false;
    /// The delay after which a typed call to JavaScript (`jsFunction<R>`, `jsFunctionSender<R>`) that the browser has
    /// not answered fails with `webfront.timeout`; zero, the default, waits until the answer or the disconnection.
    std::chrono::milliseconds callTimeout{0};
    /// The bounds of persistent HTTP connections: idle timeout, requests per connection and idle connections.
    http::KeepAliveOptions keepAlive{};
    /// PEM identity for the optional HTTPS provider (webfront/tls/WebFront.hpp).
    std::shared_ptr<tls::Credentials> tlsCredentials{};
    /// The view of an embedded frontend loads its pages through its engine's own resource scheme, from the origin
    /// "webfront://app", instead of HTTP (ADR-017). The frontend must be one that knows how (frontend::supportsDirectViews),
    /// and the platform one where a connection can be made inside the process (not Windows): refused otherwise.
    bool directView = false;
    /// False: no socket listens, on any address. The application is then reached by its direct view only: `directView` is
    /// required, `port` is ignored and port() is empty. The system browser and the developer environment need a listener.
    bool listen = true;
    /// False, the default: the constructor initializes the frontend, and throws when its engine or its display cannot be used.
    /// True: the constructor leaves the frontend alone and the first show(), start() or initializeFrontend() initializes it,
    /// before the server starts. An application that only calls run() then serves without a window nor a graphical session,
    /// and one whose initialization failed can still call run(): one application type covers both (docs/FRONTENDS.md, "One
    /// application type, with or without its window"). CEF is initialized by the constructor all the same
    /// (frontend::initializesFirst), which opens no display.
    bool deferFrontend = false;
    /// What the application declares when other machines reach it, by its listener or by a reverse proxy: see NetworkExposure.
    /// Its public origins may open the bridge, `contentPolicy.allowMissingOrigin` is then false whatever it was, and
    /// `allowAnyBridgeOrigin`, `trustLoopbackClients`, `allowPtyPages` and the developer environment are refused.
    std::optional<NetworkExposure> exposure{};
};

namespace detail {
/// Binds the server of a configuration: its port, or, when the configuration leaves the port empty and WEBFRONT_PORT is not
/// set, 9002 and then a free port if 9002 is taken. Any other failure, and any chosen port in use, propagates.
template <typename ServerType>
ServerType makeHttpServer(const WebFrontConfig& config, std::string_view preferred = "9002", http::HostCheck hosts = http::HostCheck::declared) {
    http::ServerAccess access{.listen = config.listen, .hosts = hosts};
    if (config.exposure && config.exposure->pairing)
        access.gate = [gate = config.exposure->pairing](const http::Request& request, bool ownOrigin) {
            return gate->answer(request, ownOrigin);
        };
    if (!config.listen) {
        if (!config.directView)
            throw std::invalid_argument("WebFront: an application that does not listen needs a direct view (WebFrontConfig::directView)");
    }
    if (config.directView && !ServerType::internalConnections)
        throw std::invalid_argument("WebFront: a direct view needs a connection made inside the process, which this platform or network "
                                    "provider does not offer");
    if (!config.listen)
        return ServerType(config.address, {}, config.documentRoot, config.contentPolicy, {}, config.tlsCredentials, access);
    if (!config.port.empty())
        return ServerType(config.address, config.port, config.documentRoot, config.contentPolicy, {}, config.tlsCredentials, access);
    const auto chosen = environmentPort();
    if (chosen)
        return ServerType(config.address, *chosen, config.documentRoot, config.contentPolicy, {}, config.tlsCredentials, access);
    try {
        return ServerType(config.address, std::string(preferred), config.documentRoot, config.contentPolicy, {}, config.tlsCredentials, access);
    } catch (const std::system_error& error) {
        if (error.code() != std::errc::address_in_use)
            throw;
    }
    return ServerType(config.address, "0", config.documentRoot, config.contentPolicy, {}, config.tlsCredentials, access);
}
}  // namespace detail

namespace detail {
/// Refuses the configurations whose declaration WebFront can disprove, before anything is bound.
inline const std::string& checkedAddress(const WebFrontConfig& config) {
    if (config.remoteFileTransport == RemoteFileTransport::loopbackAttested && !isLoopbackName(config.address))
        throw std::invalid_argument("remoteFileTransport::loopbackAttested needs a server that listens on the loopback only, not '" + config.address + "'");
    return config.address;
}

/// Refuses a listener beyond the loopback that declares nothing, and a declaration that is incomplete or contradicts the rest of
/// the configuration; otherwise applies it to the content policy. `secure`: the server itself speaks HTTPS. Nothing is bound yet.
inline WebFrontConfig checkedExposure(WebFrontConfig config, bool secure) {
    const bool loopback = isLoopbackName(config.address) || config.address == "localhost";
    if (!config.exposure) {
        if (config.listen && !loopback)
            throw std::invalid_argument("WebFront: listening on '" + config.address
                                        + "' lets other machines reach the application: declare WebFrontConfig::exposure (public origins, clients, "
                                          "transport), or listen on 127.0.0.1. See docs/NETWORK_EXPOSURE.md");
        return config;
    }
    auto&      exposure = *config.exposure;
    const auto conflict = [](const char* option) {
        throw std::invalid_argument(std::string("WebFront: ") + option + " is refused to an application that declares WebFrontConfig::exposure");
    };
    if (!config.listen)
        conflict("listen = false");
    if (config.trustLoopbackClients)
        conflict("trustLoopbackClients");
    if (config.allowPtyPages)
        conflict("allowPtyPages");
    if (config.contentPolicy.allowAnyBridgeOrigin)
        conflict("contentPolicy.allowAnyBridgeOrigin");
    exposure.publicOrigins = checkedPublicOrigins(exposure, secure);
    if (config.remoteFileTransport != RemoteFileTransport::refused && exposure.transport != RemoteFileTransport::refused
        && config.remoteFileTransport != exposure.transport)
        throw std::invalid_argument("WebFront: remoteFileTransport and exposure.transport declare two different transports");
    if (config.remoteFileTransport == RemoteFileTransport::loopbackAttested)
        conflict("remoteFileTransport::loopbackAttested");
    auto& allowed = config.contentPolicy.bridgeAllowedOrigins;
    allowed.insert(allowed.end(), exposure.publicOrigins.begin(), exposure.publicOrigins.end());
    config.contentPolicy.allowMissingOrigin = false;
    return config;
}

inline WebFrontConfig checkedPtyPageConfig(WebFrontConfig config) {
    if (config.allowPtyPages) {
        if (!isLoopbackName(config.address) || (config.address.contains(':') && config.address != "::1"))
            throw std::invalid_argument("PTY pages require a literal loopback listening address (127.x.y.z or ::1)");
        if (config.contentPolicy.allowMissingOrigin || config.contentPolicy.allowAnyBridgeOrigin || !config.contentPolicy.bridgeAllowedOrigins.empty())
            throw std::invalid_argument("PTY pages require a bridge policy limited to the application's own Origin");
    }
    return config;
}

/// The read binding of a configuration, which is refused here, before anything is bound, if its declaration is false.
inline std::shared_ptr<ReadBinding> makeReadBinding(const WebFrontConfig& config, bool secure = false) {
    checkedAddress(config);
    if (secure && !isLoopbackName(config.address))
        std::cerr << "WebFront: TLS listener outside loopback. Handshake cryptography runs on the I/O thread, "
                     "and bursts can delay established connections or cause denial of service. See docs/TLS.md.\n";
    return std::make_shared<ReadBinding>(ReadBinding::Options{.remote = config.remoteFileTransport, .secure = secure});
}
}  // namespace detail

template <typename NetProvider,
          typename Filesystem,
          http::BuffersPolicyType Policy   = http::DefaultBuffersPolicy,
          frontend::FrontendType  Frontend = frontend::DefaultFrontend>
class BasicWF {
    template <typename>
    friend struct detail::BridgeHost;
    template <typename>
    friend class BasicSpace;

public:
    using Net              = NetProvider;
    using BufferPolicy     = Policy;
    using FrontendProvider = Frontend;
    using UI               = BasicUI<BasicWF<Net, Filesystem, Policy, Frontend>>;
    /// The part of the application that one user's pages see when it serves several (see spaces()).
    using Space = BasicSpace<BasicWF>;
    /// Decides, for a segment under a family's prefix that has no space, to create it (`Space{app, prefix, segment}`) and
    /// return nothing, or to refuse it with the reply returned (404 for an unknown session, 503 for a full server...).
    using SpaceResolver = std::function<std::optional<http::RouteReply>(std::string_view segment)>;

private:
    using CppHandler        = std::function<void(std::span<const std::byte>, WebLink<Net, Policy>&, msg::CallId, UI)>;
    using SpaceState        = detail::SpaceState<UI, CppHandler>;
    using SpaceRegistryType = detail::SpaceRegistry<SpaceState>;

public:
    // Newcomer-friendly defaults: loopback address, port 9002 (a free one when it is taken), no local document root.
    BasicWF() : BasicWF(WebFrontConfig{}) { }

    explicit BasicWF(WebFrontConfig config)
        : BasicWF(detail::checkedExposure(detail::checkedPtyPageConfig(std::move(config)), networking::secureTransport<Net>), CheckedConfig{}) { }

private:
    struct CheckedConfig {
        /// The deprecated constructor alone skips checkedExposure(), and then no name is checked either.
        bool undeclaredListener = false;
    };
    BasicWF(WebFrontConfig config, CheckedConfig checked)
        : readBinding(detail::makeReadBinding(config, networking::secureTransport<Net>)),
          httpServer((initializeUnlessDeferred(config),
                      detail::makeHttpServer<http::Server<Net, Filesystem, Policy>>(config,
                                                                                    "9002",
                                                                                    checked.undeclaredListener ? http::HostCheck::none
                                                                                    : config.exposure          ? http::HostCheck::required
                                                                                                               : http::HostCheck::declared))),
          httpAddress(config.address),
          httpPort(httpServer.port()),
          httpDocRoot(config.documentRoot),
          contentPolicy(std::move(config.contentPolicy)),
          clientGate(config.exposure ? std::move(config.exposure->pairing) : nullptr),
          publicOrigins(config.exposure ? std::move(config.exposure->publicOrigins) : std::vector<std::string>{}),
          windowOptions(std::move(config.window)),
          trustLoopbackClients(config.trustLoopbackClients),
          ptyPagesAllowed(config.allowPtyPages),
          defaultCallTimeout(checkedCallDelay(config.callTimeout)),
          idsCounter(0),
          directAccess(makeDirectAccess(config.directView)) {
        httpServer.setKeepAlive(config.keepAlive);  // `config` still holds it: the members only moved other fields
        // Links are created on the server thread, outside the lock: identifiers are only assigned here.
        httpServer.onUpgrade([this](typename Net::Socket&& socket, const http::UpgradeSpace& resolved) {
            // The very space resolved for the upgrade request, never another that took its segment since: one destroyed
            // meanwhile (checked when the link is registered, under the lock its destruction takes) leaves the socket to close.
            auto space = std::static_pointer_cast<SpaceState>(resolved.target);
            if (!resolved.path.empty() && !space)
                return;
            bool loopbackPeer = false;
            if constexpr (requires(std::error_code& error) { socket.remote_endpoint(error).address().is_loopback(); }) {
                if (trustLoopbackClients) {
                    std::error_code error;
                    const auto      peer = socket.remote_endpoint(error);
                    loopbackPeer         = !error && detail::isLoopbackAddress(peer.address());
                }
            }
            registerLink(
                [&] {
                    return weblink::webSocketTransport<Net, Policy>(std::move(socket), httpServer.taskScope());
                },
                std::move(space),
                loopbackPeer,
                resolved.requestPath,
                resolved.client);
        });
        // The exchange of the binding secret for the client cookie; the secret is part of the path, so it is never logged.
        readBinding->useNamespace(httpPort);
        bindRoute = httpServer.addRoute(std::string(ReadBinding::bindPath), readBinding->exchangeHandler(), true);
        // Last: a constructor that throws leaves no gate that calls it.
        if (clientGate)
            clientGate->attach({.port = httpPort, .publicOrigins = publicOrigins, .revoked = [this](const std::string& client) {
                                    closeClientPages(client);
                                }});
        frontend::detail::traceStartup("application constructed");
    }

    static void initializeUnlessDeferred(const WebFrontConfig& config) {
        if (!config.deferFrontend || frontend::initializesFirst<Frontend>)
            initializeFrontend();
    }

    /// What the adapter of the view receives with its launch: the proof, the origin and, for a direct view, the way in.
    [[nodiscard]] ViewLaunch viewLaunch() const {
        return ViewLaunch{viewSecret, viewOrigin(), directAccess, publicOrigins};
    }
    /// The proof of the secondary window showing `page`: a secret of its own, the same for every window of that page, so a
    /// connection tells which window it comes from (UI::windowPage). A page shows one window at a time (opening it again
    /// brings that window to the front), so the page names the window; a page that outlives its closed window would reach
    /// the next window of that page, which the frontends prevent by ending the page with its window (#702, #708).
    [[nodiscard]] ViewLaunch viewLaunch(std::string_view page) {
        std::scoped_lock lock{windowSecretsMutex};
        auto             found = windowSecrets.find(page);
        if (found == windowSecrets.end())
            found = windowSecrets.emplace(std::string(page), detail::newViewSecret()).first;
        return ViewLaunch{found->second, viewOrigin(), directAccess};
    }

    std::shared_ptr<const DirectAccess> makeDirectAccess(bool direct) {
        if (!direct)
            return {};
        if constexpr (http::Server<Net, Filesystem, Policy>::internalConnections) {
            directGate->connect = [this] {
                return httpServer.openInternalConnection();
            };
            directGate->bridge = [this](DirectAccess::Send send, std::function<void()> stopped) {
                const auto transport = makeChannelTransport(std::move(send), std::move(stopped));
                // Refused during shutdown: the transport is stopped, and what the adapter gives it afterwards is dropped.
                static_cast<void>(attachTransport(transport));
                return DirectAccess::Bridge{.receive =
                                                [transport](std::vector<std::byte> message) {
                                                    transport->receive(std::move(message));
                                                },
                                            .closed =
                                                [transport] {
                                                    transport->closed();
                                                }};
            };
            // The access may outlive the application in the hands of an adapter or a host: it reaches the server through
            // a gate that the destructor closes, and refuses afterwards.
            return std::make_shared<const DirectAccess>(
                DirectAccess{.connect =
                                 [gate = directGate] {
                                     std::scoped_lock lock{gate->mutex};
                                     if (!gate->connect)
                                         throw std::runtime_error("WebFront: the application of this view is gone");
                                     return gate->connect();
                                 },
                             .host = httpServer.listens() ? detail::applicationHost(httpAddress) + ":" + httpPort : std::string("app"),
                             .openBridge =
                                 [gate = directGate](DirectAccess::Send send, std::function<void()> stopped) {
                                     std::scoped_lock lock{gate->mutex};
                                     if (!gate->bridge)
                                         throw std::runtime_error("WebFront: the application of this view is gone");
                                     return gate->bridge(std::move(send), std::move(stopped));
                                 }});
        } else
            return {};  // refused when the server was made: never reached
    }

    /// Registers the connection of a page over the transport `makeTransport()` returns, then starts it. On the server
    /// thread only: identifiers are assigned here. The transport is made once the identifier is reserved and never when the
    /// space of the page was destroyed meanwhile, so that a refused socket simply closes.
    template <typename MakeTransport>
    void registerLink(MakeTransport&& makeTransport, std::shared_ptr<SpaceState> space, bool loopbackPeer, std::string path, std::string client = {}) {
        WebLinkId         id{};
        WebLinkGeneration generation{};
        {
            std::scoped_lock lock{linksMutex};
            if (space && !space->alive)
                return;
            while (webLinks.contains(idsCounter))
                ++idsCounter;
            id         = idsCounter++;
            generation = ++generationCounter;
        }
        auto link = std::make_shared<WebLink<Net, Policy>>(
            std::forward<MakeTransport>(makeTransport)(),
            id,
            [this](WebLinkEvent event) {
                onEvent(event);
            },
            false);
        {
            std::scoped_lock lock{linksMutex};
            // Revoked since its upgrade was admitted. A later revocation finds the connection: it takes this lock.
            if (!client.empty() && !clientGate->admits(client))
                return;
            if (space) {
                if (!space->alive)
                    return;  // destroyed meanwhile: the link, never started, closes its transport
                ++space->pages;
            }
            webLinks.emplace(id,
                             Connection{.link           = link,
                                        .generation     = generation,
                                        .thread         = std::this_thread::get_id(),
                                        .closed         = false,
                                        .stage          = Connection::Stage::handshaking,
                                        .deferred       = {},
                                        .viewAssociated = false,
                                        .loopbackPeer   = loopbackPeer,
                                        .space          = std::move(space),
                                        .path           = std::move(path),
                                        .client         = std::move(client)});
        }
        link->start();  // registered first: every event it dispatches finds it
    }

public:
    [[nodiscard]] bool allowsPtyPages() const noexcept {
        return ptyPagesAllowed;
    }

    /// Whether the application declared that other machines reach it (WebFrontConfig::exposure).
    [[nodiscard]] bool isExposed() const noexcept {
        return !publicOrigins.empty();
    }

    /// Listens on every interface and serves `docRoot` without any declaration, as it always has; the next major version
    /// listens on the loopback only (ADR-035).
    [[deprecated("It listens on every interface. Pass a WebFrontConfig{.port = ..., .documentRoot = ...}, and its exposure to be "
                 "reached from other machines (docs/NETWORK_EXPOSURE.md)")]]
    explicit BasicWF(std::string_view port, std::filesystem::path docRoot = ".")
        : BasicWF(WebFrontConfig{.address = "0.0.0.0", .port = std::string(port), .documentRoot = std::move(docRoot)},
                  CheckedConfig{.undeclaredListener = true}) { }

    // Each UI and the server callbacks hold the application's address: it never moves.
    BasicWF(const BasicWF&)            = delete;
    BasicWF& operator=(const BasicWF&) = delete;

    /** @brief The listening port, including the OS-assigned TCPStdnet port when configured with "0". */
    std::string_view port() const noexcept {
        return httpPort;
    }

    ~BasicWF() noexcept {
        if (clientGate)
            clientGate->detach();
        {
            // No direct access reaches this application any more; one that is connecting finishes first.
            std::scoped_lock lock{directGate->mutex};
            directGate->connect = nullptr;
            directGate->bridge  = nullptr;
        }
        {
            // A space destroyed after its application only releases what it holds.
            std::scoped_lock lock{spaceRegistry->mutex};
            spaceRegistry->attached = false;
        }
        closeServices();
        stopAndJoinServer();
        // Coroutine cleanup may use its UI, so links stay alive through the join.
        httpServer.drainUntilJoined();
        releaseLinks();
        closePtyPages();
    }

    /** @brief Stops and joins owned work before returning. Call outside server callbacks,
     * after any external callers of run()/runOne() have returned. Safe to repeat.
     */
    void shutdown() {
        closeServices();
        stopAndJoinServer();
        // Application coroutine cleanup may still use its UI: retain links until join.
        httpServer.drain();
        releaseLinks();
        closePtyPages();
    }

    /// The origin of the application's pages in an embedded view: the direct one when the view is direct (ADR-017).
    [[nodiscard]] std::string viewOrigin() const {
        return directAccess ? std::string(detail::directOrigin) : detail::browserOrigin(httpAddress, httpPort, networking::secureTransport<Net>);
    }

    /// Whether the view loads its pages without HTTP (WebFrontConfig::directView).
    [[nodiscard]] bool hasDirectView() const noexcept {
        return static_cast<bool>(directAccess);
    }

    /// The way in for a view that loads its pages without HTTP, or null when the view is not direct: what the frontend
    /// receives in ViewLaunch::direct, for a host that shows the view itself.
    [[nodiscard]] std::shared_ptr<const DirectAccess> directViewAccess() const noexcept {
        return directAccess;
    }

    /// Whether a socket accepts browsers (WebFrontConfig::listen).
    [[nodiscard]] bool listens() const noexcept {
        return httpServer.listens();
    }

    /** @brief Runs `work` on the server context, from any thread; false when it is refused because the application shuts
     * down. For the adapters that hand to the bridge what their toolkit gave them on its own thread (ADR-017).
     */
    bool post(std::function<void()> work) {
        return httpServer.post(std::move(work));
    }

    /** @brief Connects a page over a transport that is not the WebSocket of the embedded server: the direct channel of a
     * frontend's view (weblink::ChannelTransport, ADR-017). Thread-safe. The link is created on the server context and
     * the page is then handled as any other: handshake, `onUIStarted`, calls in both directions, closure. Returns false
     * when the application shuts down, in which case the transport is stopped.
     *
     * The caller answers for what a WebSocket upgrade checks on the HTML path: that the channel belongs to the main frame
     * of a document of the application's origin. A page reached this way is outside every space (docs/SPACES.md).
     */
    bool attachTransport(std::shared_ptr<weblink::Transport<Net>> transport) {
        if (!transport)
            throw std::invalid_argument("attachTransport requires a transport");
        const auto posted = post([this, transport] {
            registerLink(
                [&] {
                    return transport;
                },
                nullptr,
                false,
                {});
        });
        if (!posted)
            transport->stop();
        return posted;
    }

    /// The channel of a frontend's view as a transport of this application's bridge: its messages reach the server
    /// context through post(), and one larger than the buffers policy allows closes it. `send` and `stopped` are those of
    /// weblink::Channel. Give the result to attachTransport(), and its receive() and closed() to the view.
    [[nodiscard]] std::shared_ptr<weblink::ChannelTransport<Net>> makeChannelTransport(std::function<void(std::vector<std::byte>, weblink::Channel::Done)> send,
                                                                                       std::function<void()> stopped = {}) {
        return weblink::ChannelTransport<Net>::create({.post =
                                                           [this](std::function<void()> work) {
                                                               return post(std::move(work));
                                                           },
                                                       .send           = std::move(send),
                                                       .stopped        = std::move(stopped),
                                                       .maxMessageSize = http::maxMessageSize<Policy>()});
    }

    /** @brief Thread-safe while the application lives. Starts on the server thread.
     * Rejected calls return a stopped handle without starting the body.
     * Accepted tasks can start before shutdown cancels and drains them.
     * Ignoring the returned handle keeps the task running until completion or shutdown.
     */
    TaskHandle spawn(Task task) {
        return httpServer.startTask(std::move(task));
    }

    /** @brief Answers the `GET` and `HEAD` requests under `prefix` (absolute, ending with '/') with a reply produced at
     * run time and streamed in chunks of bounded size (see http::RouteReply). The handler runs on a worker thread, not on
     * the server context. The route precedes the file providers, never masks the embedded `WebFront.js`, and lasts as long
     * as the returned registration; an overlapping prefix throws std::invalid_argument. Thread-safe.
     */
    [[nodiscard]] http::RouteTable::Registration addRoute(std::string prefix, http::RouteHandler handler) {
        return httpServer.addRoute(std::move(prefix), std::move(handler));
    }

    /** @brief The same, with the options of http::RouteOptions: `postBodyLimit` makes the route answer `POST` too, with a
     * body bounded by `Content-Length` and given to the handler whole (RouteRequest::body). See docs/HTTP_ASSETS.md.
     */
    [[nodiscard]] http::RouteTable::Registration addRoute(std::string prefix, http::RouteHandler handler, http::RouteOptions options) {
        return httpServer.addRoute(std::move(prefix), std::move(handler), std::move(options));
    }

    /** @brief Answers the root path `/` itself (with any query), for `GET` and `HEAD`, before the file providers that would
     * serve the document root's `index.html`: a lobby that hands out a session and redirects to it with
     * `http::redirectReply`, for instance. Only `/`: `/index.html` and every other path keep their routes and files, and
     * the root of a space (spaces(), `/s/abc/`) still serves its `index.html`. One root route at a time; lasts as long as
     * the returned registration. `options` as for addRoute (`secretPath` is refused). Throws std::invalid_argument for an
     * empty handler or a second root route. Thread-safe. See docs/SPACES.md (a session lobby).
     */
    [[nodiscard]] http::RouteTable::Registration addRootRoute(http::RouteHandler handler, http::RouteOptions options = {}) {
        return httpServer.addRootRoute(std::move(handler), std::move(options));
    }

    /** @brief Declares that the segment following `prefix` (absolute, ending with '/', such as "/s/") is a secret, a capability
     * such as a session's identifier: WebFront never writes it to its logs, for files, routes, WebSocket upgrades and their
     * failures alike ("/s/<id>/index.html" is logged with a star in place of `<id>`), nor the message of an error raised
     * while serving such a path. A family of spaces (spaces()) always masks its segment so. Throws std::invalid_argument
     * for a malformed prefix. Thread-safe; declare the prefixes before the pages can request them.
     */
    void addSecretPrefix(std::string_view prefix) {
        httpServer.addSecretPrefix(prefix);
    }

    /** @brief Declares a family of spaces under `prefix` (absolute, ending with '/', such as "/s/"): an HTTP request or a
     * WebSocket whose path starts with `prefix + segment + "/"` belongs to the space `segment` (see BasicSpace), and is
     * served as its path without that start would be at the root: a page with relative URLs works at `/s/abc/` as at `/`.
     *
     * `resolver` is called on the server context for a segment that has no space: it creates the space, which the
     * application owns (`std::make_unique<Space>(app, prefix, segment)`), and returns nothing, or returns the reply that
     * refuses it, which reaches the browser; returning nothing without creating the space answers 404. A space may also be
     * created beforehand, outside the resolver. Without a call to spaces(), nothing changes for the application. Throws
     * std::invalid_argument for a malformed prefix, a prefix that overlaps another family's, or an empty resolver.
     * Thread-safe; declare the families before the pages can request them.
     */
    void spaces(std::string prefix, SpaceResolver resolver) {
        if (!resolver)
            throw std::invalid_argument("A family of spaces needs a resolver");
        httpServer.mount(prefix,
                         [this, prefix, resolve = std::make_shared<const SpaceResolver>(std::move(resolver))](std::string_view segment) -> http::MountAnswer {
                             const auto path   = prefix + std::string(segment) + "/";
                             const auto routes = [&]() -> std::optional<http::MountAnswer> {
                                 if (const auto found = spaceRegistry->find(path))
                                     return http::MountAnswer{.routes = found->routeTable(), .refusal = {}, .target = found};
                                 return std::nullopt;
                             };
                             if (auto existing = routes())
                                 return std::move(*existing);
                             if (!detail::validSpaceSegment(segment))
                                 return {.routes = nullptr, .refusal = http::textReply(http::Response::notFound, "Not Found\n"), .target = nullptr};
                             if (auto refusal = (*resolve)(segment))
                                 return {.routes = nullptr, .refusal = std::move(refusal), .target = nullptr};
                             if (auto created = routes())
                                 return std::move(*created);
                             return {.routes = nullptr, .refusal = http::textReply(http::Response::notFound, "Not Found\n"), .target = nullptr};
                         });
        std::scoped_lock lock{spaceRegistry->mutex};
        spaceRegistry->families.push_back(std::move(prefix));
    }

    /** @brief Registers a route whose URLs are read grants (UI::grantRead): `handler` is called only for a request that
     * presents a valid token and, unless the grant is transferable, the cookie of the client of the connection that owns
     * the grant (ADR-020, rule 4). Every answer is neutralized: `no-store`, `no-referrer`, `nosniff`, a sandboxing
     * Content-Security-Policy, and an attachment disposition outside the passive types; HTML, XML, JavaScript and
     * WebAssembly are announced as application/octet-stream. `prefix` is under "/webfront/services/" (the cookie's
     * path) and is not "/webfront/services/bind/", which belongs to the exchange. Same rules as addRoute otherwise.
     */
    [[nodiscard]] ReadRoute addReadRoute(std::string prefix, ReadHandler handler) {
        if (!handler)
            throw std::invalid_argument("A read route needs a handler");
        if (!prefix.starts_with(ReadBinding::servicesPath) || prefix.size() == ReadBinding::servicesPath.size() || prefix.starts_with(ReadBinding::bindPath))
            throw std::invalid_argument("A read route lives under " + std::string(ReadBinding::servicesPath) + ", not under "
                                        + std::string(ReadBinding::bindPath));
        auto id           = automation::channel::nonce();  // this registration's identity: its grants work nowhere else
        auto registration = httpServer.addRoute(prefix, readBinding->readHandler(id, prefix, std::move(handler)), true, [](http::RouteReply& reply) {
            detail::hardenRead(reply, {});
        });
        return ReadRoute{std::move(id), prefix, readBinding, std::move(registration)};
    }

    /// Revokes the read grant of a URL returned by UI::grantRead (or of its token); an unknown one is ignored.
    void revokeRead(std::string_view urlOrToken) {
        readBinding->revoke(urlOrToken);
    }

    /** @brief A sender completing on the server context once the duration has elapsed. co_await propagates the
     * task's stop token: a stop request (TaskHandle::requestStop, shutdown) completes it stopped at once.
     */
    template <typename Rep, typename Period>
    [[nodiscard]] auto resumeAfter(std::chrono::duration<Rep, Period> duration) {
        return httpServer.resumeAfter(duration);
    }

    /// WebFrontConfig::callTimeout: the delay of a typed call to JavaScript that sets none of its own.
    [[nodiscard]] std::chrono::milliseconds callTimeout() const noexcept {
        return defaultCallTimeout;
    }

    /// A call delay needs the timer of the network provider: refused before anything is sent when there is none.
    /// @throws std::logic_error for a positive delay without Net::ResumeAfter
    static std::chrono::milliseconds checkedCallDelay(std::chrono::milliseconds delay) {
        if constexpr (!requires(typename Net::Acceptor& acceptor) { Net::ResumeAfter(acceptor, std::chrono::milliseconds(1)); })
            if (delay > std::chrono::milliseconds::zero())
                throw std::logic_error("A call delay requires Net::ResumeAfter");
        return delay;
    }

    /// Starts the delay of the registered call `id` to a browser: it fails with `webfront.timeout` if it is still
    /// unanswered after `delay` (zero or less: no delay). For JsFunction and JsFunctionSender.
    /// `delay` has passed checkedCallDelay().
    void armCallDeadline(const std::weak_ptr<detail::PendingCalls<Policy>>& calls, msg::CallId id, std::chrono::milliseconds delay) {
        const auto pending = calls.lock();
        if (delay <= std::chrono::milliseconds::zero() || !pending)
            return;
        if constexpr (requires(typename Net::Acceptor& acceptor) { Net::ResumeAfter(acceptor, std::chrono::milliseconds(1)); }) {
            // One task of the application per bounded call, stopped as soon as the call ends.
            const auto handle = spawn(expireCall(calls, id, delay));
            pending->arm(id, [handle] {
                handle.requestStop();
            });
        }
    }

    /** @brief Initializes the frontend unless it is already, once per process and frontend type. Needed only with
     * WebFrontConfig::deferFrontend, to learn before show() whether the engine and the display can be used: throws what the
     * frontend's initialize() throws, the server being untouched, so run() can then serve without the window. show() and
     * start() begin with it. Call it on the thread of show().
     */
    static void initializeFrontend() {
        detail::ensureFrontendInitialized<Frontend>();
    }

    void run() {
        httpServer.run();
    }
    void runOne() {
        httpServer.runOne();
    }

    void stop() {
        httpServer.stop();
    }

    /// Sets the application's handler for each connected browser, replacing any previous one.
    void onUIStarted(std::function<void(UI)>&& handler) {
        uiStartedHandler = std::move(handler);
    }

    /// The interface thread of the frontend: available while an embedded frontend's loop runs (or the system browser's
    /// optional loop mode), never for a frontend without one. See frontend/UIExecutor.hpp for the completion rules.
    [[nodiscard]] frontend::UIExecutor uiExecutor() const {
        if constexpr (requires {
                          { Frontend::uiExecutor() } -> std::same_as<frontend::UIExecutor>;
                      })
            return Frontend::uiExecutor();
        else
            return {};
    }

    /// The proofs a host's own views present (ADR-031): pass them to graphics::Session::attach(). A connection that
    /// presents one is an embedded view of this application (UI::isEmbeddedView, UI::viewId) until the proof is revoked.
    /// The documents of such a view are those this server serves.
    [[nodiscard]] std::shared_ptr<ViewProofs> viewProofs() {
        hostedViews->serveFrom(viewOrigin());
        return hostedViews;
    }

    /// The native window of the frontend (see frontend/NativeWindow.hpp), or a handle that answers `unsupported` for a
    /// frontend without one. It names the window, not a connection: UI::nativeWindow() also checks that the caller's view
    /// is that window.
    [[nodiscard]] frontend::NativeWindow nativeWindow() const {
        if constexpr (requires {
                          { Frontend::nativeWindow() } -> std::same_as<frontend::NativeWindow>;
                      })
            return Frontend::nativeWindow();
        else
            return {};
    }

    /// Control of the window of the frontend (position, state, menus, tray; docs/FRONTENDS.md), usable on its interface
    /// thread. `unsupported` for a frontend without one.
    [[nodiscard]] frontend::WindowControlRef windowControl() const {
        if constexpr (requires {
                          { Frontend::windowControl() } -> std::same_as<frontend::WindowControlRef>;
                      })
            return Frontend::windowControl();
        else
            return {};
    }
    /// Control of the secondary window showing `page`, the string given to openSecondaryWindow() (docs/FRONTENDS.md), on the
    /// interface thread: `notOpen` until that window opens, `closed` once it closed. `unsupported` for a frontend without
    /// secondary windows, unless a window that a host made (viewProofs()) showed that page.
    [[nodiscard]] frontend::WindowControlRef windowControl(std::string_view page) const {
        if (hostedPages->holderOf(page))
            return hostedPages->control(page);
        if constexpr (requires {
                          { Frontend::windowControl(page) } -> std::same_as<frontend::WindowControlRef>;
                      }) {
            const auto control = Frontend::windowControl(page);
            const auto now     = control.get();
            if (now || now.error() != frontend::WindowFailure::notOpen || !hostedPages->knows(page))
                return control;
        }
        // The frontend never showed that page: the window of a host that did, closed since, says so.
        return hostedPages->knows(page) ? hostedPages->control(page) : frontend::WindowControlRef{};
    }

    /// Tells `handler` the page of each secondary window that closes from now on, whoever closed it (its user,
    /// requestClose(page), or the end of the first window), on the interface thread and for as long as the returned
    /// subscription lives. The page is the string given to openSecondaryWindow(). The second windows of the windows a host
    /// made are told in the same way, on their own interface thread.
    [[nodiscard]] frontend::WindowClosedSubscription subscribeWindowClosed(std::function<void(const std::string&)> handler) {
        if constexpr (requires {
                          { Frontend::whenSecondaryWindowClosed(handler) } -> std::same_as<frontend::WindowClosedSubscription>;
                      }) {
            if (auto subscription = Frontend::whenSecondaryWindowClosed(handler)) {
                hostedPages->alsoTell(subscription);
                return subscription;
            }
        }
        return hostedPages->whenClosed(std::move(handler));
    }

    /// Adds a handler for each browser that connects from now on, called after the onUIStarted
    /// handler and the earlier subscribers. It stays registered while the returned subscription
    /// lives; components use this so they never replace the application's handler.
    [[nodiscard]] UISubscription subscribeUIStarted(std::function<void(UI)> handler) {
        return uiSubscribers->subscribe(std::move(handler));
    }

    /// Adds a handler called on the server thread when a browser closes its connection, or the connection fails
    /// (a failed write included), while the returned subscription lives. Its UI no longer reaches the browser: the
    /// connection is released after the handlers, then calls to it are dropped and typed calls fail. Application
    /// shutdown, which stops every connection itself, notifies no handler.
    [[nodiscard]] UISubscription subscribeUIClosed(std::function<void(UI)> handler) {
        return uiClosedSubscribers->subscribe(std::move(handler));
    }
    /// The link of a connected browser, shared with the caller so that it stays valid while used, from any thread;
    /// null once its connection closed and was released, or when `id` now belongs to a later connection (another generation).
    [[nodiscard]] std::shared_ptr<WebLink<Net, Policy>> findLink(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found == webLinks.end() || found->second.generation != generation ? nullptr : found->second.link;
    }

private:
    template <typename>
    friend class BasicUI;
    template <typename>
    friend class Broadcast;
    template <typename>
    friend struct testing::ConnectionIds;  // lets a test start the identifiers near their wrap
    template <typename>
    friend struct testing::LaunchSecret;   // lets a test present the secret an embedded view would
    template <typename Network, frontend::FrontendType DeveloperFrontend, fs::Provider... Extra>
    friend class DeveloperAppWithNetwork;  // installs the inspectors' reserved functions (reservedCppFunction)

    /// Registers one of WebFront's own reserved functions (`webfront.inspector.*`), which cppFunction refuses to the
    /// application. Only the developer environment calls it, and a name already taken is an error, never ignored: the
    /// inspectors' callbacks are WebFront's or none (ADR-027, section 1).
    template <typename R, typename... Args>
    void reservedCppFunction(std::string functionName, auto&& function) {
        // No record: the inspectors do not list their own functions, whose calls would be those of the inspector itself.
        if (!cppFunctions.try_emplace(functionName, makeCppHandler<R, Args...>(std::forward<decltype(function)>(function))).second)
            throw std::logic_error("webfront: the reserved function " + functionName + " is already registered");
    }

    /// Sends `call` to each browser not reported closed whose onUIStarted handlers have returned: at once, on the
    /// calling thread and outside every lock. For a browser whose handlers are running, `call` is kept, within its
    /// limit, and sent on the server thread as soon as they return, after what they sent and in the order of the calls.
    /// Returns once `call` is queued or kept for every browser: a call that follows it (same thread, or synchronized
    /// after it) comes after it. Overlapping calls are not ordered: holding linksMutex while writing would not order
    /// them either, and would hold a WebFront lock while the write starts.
    /// With `only`, the browsers of that space alone.
    void sendToStartedLinks(const detail::BroadcastCall<Net>& call, const SpaceState* only = nullptr) {
        std::vector<std::shared_ptr<WebLink<Net, Policy>>> started;
        {
            std::scoped_lock lock{linksMutex};
            started.reserve(webLinks.size());
            for (auto& [id, connection] : webLinks) {
                if (connection.closed || (only && connection.space.get() != only))
                    continue;
                if (connection.stage == Connection::Stage::started)
                    started.push_back(connection.link);
                else if (connection.stage == Connection::Stage::starting)
                    call.deferInto(connection.deferred);
            }
        }
        // A browser whose send fails must not deprive the next ones of the call.
        for (const auto& link : started) {
            try {
                call.sendTo(*link);
            } catch (const std::exception& error) {
                log::error("A broadcast to a browser failed: {}", error.what());
            }
        }
    }

    /// The generation of the connection that now owns `id`: 0, which no connection has, when none does.
    WebLinkGeneration generationOf(WebLinkId id) const {
        return linkAndGeneration(id).second;
    }

    /// The link and generation of the connection that now owns `id`, read under one lock (null and 0 when none does).
    std::pair<std::shared_ptr<WebLink<Net, Policy>>, WebLinkGeneration> linkAndGeneration(WebLinkId id) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        if (found == webLinks.end())
            return {nullptr, WebLinkGeneration{0}};
        return {found->second.link, found->second.generation};
    }

    [[nodiscard]] bool isEmbeddedView(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation && !found->second.closed && provenView(found->second);
    }

    [[nodiscard]] std::optional<std::string> windowPageOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        if (found == webLinks.end() || found->second.generation != generation || found->second.closed || !provenView(found->second))
            return std::nullopt;
        if (found->second.viewId != 0) {
            const auto window = hostedViews->windowOf(found->second.viewId);
            return window ? window->page() : std::nullopt;
        }
        return found->second.windowPage;
    }

    /// Where the view of a connection is: a window of the frontend (with its page when it is a secondary one), or the window
    /// a host lends for the view it mounted, null when it lends none. Nothing for a connection that is no proven view.
    struct ViewPlace {
        std::optional<std::string>              page{};
        bool                                    hosted{false};
        std::shared_ptr<frontend::HostedWindow> window{};
    };
    [[nodiscard]] std::optional<ViewPlace> placeOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        if (found == webLinks.end() || found->second.generation != generation || found->second.closed || !provenView(found->second))
            return std::nullopt;
        if (found->second.viewId == 0)
            return ViewPlace{.page = found->second.windowPage};
        return ViewPlace{.hosted = true, .window = hostedViews->windowOf(found->second.viewId)};
    }

    [[nodiscard]] frontend::WindowControlRef windowControlOf(WebLinkId id, WebLinkGeneration generation) const {
        const auto place = placeOf(id, generation);
        if (!place)
            return {};
        if (place->hosted)
            return place->window ? place->window->control() : frontend::WindowControlRef{};
        if constexpr (requires(std::string_view page) {
                          { Frontend::windowControl(page) } -> std::same_as<frontend::WindowControlRef>;
                      })
            if (place->page)
                return Frontend::windowControl(*place->page);
        return place->page ? frontend::WindowControlRef{} : windowControl();
    }

    [[nodiscard]] frontend::UIExecutor uiExecutorOf(WebLinkId id, WebLinkGeneration generation) const {
        const auto place = placeOf(id, generation);
        if (place && place->hosted)
            return place->window ? place->window->uiExecutor() : frontend::UIExecutor{};
        return uiExecutor();
    }

    [[nodiscard]] bool canShowSecondaryWindowFor(WebLinkId id, WebLinkGeneration generation) const {
        const auto place = placeOf(id, generation);
        return place && place->hosted ? place->window != nullptr : canShowSecondaryWindow();
    }

    void openSecondaryWindowFor(WebLinkId id, WebLinkGeneration generation, std::string_view page, WindowOptions options) {
        const auto place = placeOf(id, generation);
        if (!place || !place->hosted)
            openSecondaryWindow(page, std::move(options));
        else if (place->window)
            openHostedPage(place->window, page, std::move(options));
        else
            throw std::logic_error("webfront::UI::openSecondaryWindow(): the container of this view lends no window");
    }

    /// Opens `page` beside the window a host lends, on its interface thread.
    void openHostedPage(std::shared_ptr<frontend::HostedWindow> beside, std::string_view page, WindowOptions options) {
        // A page already shown keeps its window, whichever of the application's windows it was opened from.
        if (auto holder = hostedPages->holderOf(page); holder && holder->uiExecutor().session() == beside->uiExecutor().session())
            beside = std::move(holder);
        if (options.background.empty())
            options.background = windowOptions.background;
        frontend::HostedPage wanted{.page    = std::string(page),
                                    .url     = viewOrigin() + "/" + frontend::detail::encodePageReference(page),
                                    .options = std::move(options),
                                    .proofs  = viewProofs(),
                                    .windows = hostedPages};
        try {
            frontend::invokeOnUIThread(beside->uiExecutor(), [&] {
                beside->openPage(std::move(wanted));
            });
        } catch (const frontend::UIExecutorUnavailable&) {
            throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): the window beside which to open the page has ended");
        }
    }
    /// The first window a host made that shows a page of this application, for a request that names no caller.
    [[nodiscard]] std::shared_ptr<frontend::HostedWindow> firstHostedWindow() const {
        for (auto& window : hostedViews->windows())
            if (!window->page())
                return window;
        return nullptr;
    }

    [[nodiscard]] std::uint64_t viewIdOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation && !found->second.closed ? found->second.viewId : 0;
    }

    [[nodiscard]] ViewGrant viewGrantOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        if (found == webLinks.end() || found->second.generation != generation || found->second.closed || found->second.viewId == 0)
            return {};
        return {found->second.viewId, found->second.viewProof, found->second.open};
    }

    [[nodiscard]] frontend::NativeWindowResult nativeWindowOf(WebLinkId id, WebLinkGeneration generation) const {
        // A view a host mounted is not in the frontend's window: a dialog never attaches to a window that is not the caller's.
        // Judged under one lock: a connection closing meanwhile must not turn a hosted view into one of the frontend's.
        {
            std::scoped_lock lock{linksMutex};
            const auto       found = webLinks.find(id);
            if (found == webLinks.end() || found->second.generation != generation || found->second.closed || !provenView(found->second)
                || found->second.viewId != 0)
                return std::unexpected(frontend::NativeWindowError::notEmbedded);
        }
        return nativeWindow().get();
    }

    [[nodiscard]] std::string spacePathOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation && found->second.space ? found->second.space->path : std::string{};
    }

    [[nodiscard]] std::string pathOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation ? found->second.path : std::string{};
    }

    [[nodiscard]] std::string pairedClientOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation ? found->second.client : std::string{};
    }

    [[nodiscard]] std::string pageIdOf(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation ? found->second.pageId : std::string{};
    }

    [[nodiscard]] bool isLocalClient(WebLinkId id, WebLinkGeneration generation) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(id);
        return found != webLinks.end() && found->second.generation == generation && !found->second.closed
               && (provenView(found->second) || (trustLoopbackClients && found->second.loopbackPeer));
    }

    /// The UI of the connection that now owns `id` (generation 0, reaching nothing, when none does).
    UI uiOf(WebLinkId id) {
        return UI{*this, id, generationOf(id)};
    }

    /// Internal DOM document storage, confined to the server thread.
    std::shared_ptr<dom::detail::State> domState(WebLinkId id, WebLinkGeneration generation) {
        std::shared_ptr<WebLink<Net, Policy>> link;
        {
            std::scoped_lock lock{linksMutex};
            const auto       found = webLinks.find(id);
            if (found == webLinks.end() || found->second.generation != generation || found->second.closed)
                throw ConnectionError("Connection with client lost");
            if (found->second.thread != std::this_thread::get_id())
                throw std::logic_error("DOM document requires the server thread");
            link = found->second.link;
        }
        // The connection's immutable server-thread identity was checked before touching this map.
        if (auto found = domDocuments.find(id); found != domDocuments.end())
            return found->second;
        auto state  = std::make_shared<dom::detail::State>();
        state->send = [weak = std::weak_ptr(link)](const msg::DomBatch& batch) {
            const auto connection = weak.lock();
            if (!connection)
                throw ConnectionError("Connection with client lost");
            connection->sendCommand(batch);
        };
        state->schedule = [this, id, generation, weak = std::weak_ptr(state)] {
            if (auto shared = weak.lock())
                static_cast<void>(spawn(flushDomAfter(UI{*this, id, generation}, std::move(shared))));
        };
        // Called under the document's release lock, which close() takes before the application releases it.
        state->post = [this, weak = std::weak_ptr(state)] {
            static_cast<void>(spawn(releaseDomWaits(weak)));
        };
        domDocuments.emplace(id, state);
        return state;
    }

public:
    /// The browsers connected now: a closed connection is released shortly after its closure. Counts connections still
    /// in their handshake or onUIStarted handlers too: not the number of browsers a broadcast or forEachUI reaches.
    [[nodiscard]] std::size_t connectedBrowsers() const {
        std::scoped_lock lock{linksMutex};
        return webLinks.size();
    }

    /// Calls `function(ui)` for each browser not reported closed whose onUIStarted handlers had returned when the call
    /// started; a browser whose handlers are running is not visited. Callable from any thread; `function` runs on the
    /// calling thread, outside every WebFront lock, so it may call the UI, but ui.document() needs the server thread.
    /// A starting browser that is skipped misses the call: send states that every browser must follow with broadcast().
    template <std::invocable<UI> Function>
    void forEachUI(Function&& function) {
        forEachUIIn(nullptr, std::forward<Function>(function));
    }

    /// A function object calling `functionName` on every started browser, fire-and-forget, from any thread; see
    /// BroadcastOptions for slow browsers.
    [[nodiscard]] Broadcast<BasicWF> broadcast(std::string_view functionName, BroadcastOptions options = {}) {
        return Broadcast<BasicWF>{functionName, *this, options};
    }

    /// Whether a C++ function of that name is registered.
    [[nodiscard]] bool hasCppFunction(std::string_view functionName) const {
        return cppFunctions.contains(functionName);
    }

    /**
     * @brief Registers a function which will be callable from Javascript.
     *
     * When the first of Args is UI, the callable receives the browser that called it there, and only
     * the remaining parameters come from JavaScript.
     *
     * @tparam R ReturnType of the CppFunction
     * @tparam Args parameters of the CppFunction
     * @param functionName
     * @param function
     * @param location where the function is registered, which the inspectors show (ADR-027, section 7): leave its default
     * @return false when a function of that name was already registered, which stays registered
     * @throws std::invalid_argument for a name starting with `webfront.inspector.`, reserved to WebFront (ADR-027)
     */
    template <typename R, typename... Args>
    bool cppFunction(std::string functionName, auto&& function, std::source_location location = std::source_location::current()) {
        refuseReservedName(functionName);
        return registerCppFunction<R, Args...>(std::move(functionName), std::forward<decltype(function)>(function), location);
    }

    /// As cppFunction, for the callers `requirement` admits only (webfront::callers): WebFront refuses the others with
    /// `webfront.denied`, without running the function.
    template <typename R, typename... Args>
    bool
    cppFunction(std::string functionName, auto&& function, callers::Requirement requirement, std::source_location location = std::source_location::current()) {
        refuseReservedName(functionName);
        return registerCppFunction<R, Args...>(std::move(functionName), std::forward<decltype(function)>(function), location, std::move(requirement));
    }

    /**
     * @brief Registers a function which will be callable from Javascript, deducing its return type
     * and parameter types from the callable itself.
     *
     * Supports ordinary and mutable lambdas, function pointers, and std::function. Generic lambdas,
     * functors with an overloaded operator(), and other callables that don't have a single concrete
     * operator() cannot be deduced this way; use the explicit cppFunction<ReturnType, ArgTypes...>
     * overload for those.
     *
     * @param functionName
     * @param function
     * @param location where the function is registered, which the inspectors show (ADR-027, section 7): leave its default
     * @return false when a function of that name was already registered, which stays registered
     * @throws std::invalid_argument for a name starting with `webfront.inspector.`, reserved to WebFront (ADR-027)
     */
    template <typename Function>
    bool cppFunction(std::string functionName, Function&& function, std::source_location location = std::source_location::current()) {
        using Callable = std::remove_cvref_t<Function>;
        static_assert(detail::has_callable_traits<Callable>,
                      "webfront::BasicWF::cppFunction: could not deduce this callable's signature. Generic "
                      "lambdas, overloaded operator(), and other advanced callables require explicit "
                      "cppFunction<ReturnType, ArgTypes...>(name, callable).");
        using Traits = detail::callable_traits<Callable>;
        using Args   = typename detail::caller_aware_args<UI, typename Traits::RawArgs, typename Traits::DecayedArgs>::type;
        return detail::ApplyArgs<typename Traits::Return, Args>::invoke(*this, std::move(functionName), std::forward<Function>(function), location);
    }

    /// As above with the requirement the caller must meet, deducing the signature from the callable.
    template <typename Function>
    bool cppFunction(std::string          functionName,
                     Function&&           function,
                     callers::Requirement requirement,
                     std::source_location location = std::source_location::current()) {
        using Callable = std::remove_cvref_t<Function>;
        static_assert(detail::has_callable_traits<Callable>,
                      "webfront::BasicWF::cppFunction: could not deduce this callable's signature. Generic "
                      "lambdas, overloaded operator(), and other advanced callables require explicit "
                      "cppFunction<ReturnType, ArgTypes...>(name, callable, requirement).");
        using Traits = detail::callable_traits<Callable>;
        using Args   = typename detail::caller_aware_args<UI, typename Traits::RawArgs, typename Traits::DecayedArgs>::type;
        return detail::ApplyArgs<typename Traits::Return, Args>::invoke(*this,
                                                                        std::move(functionName),
                                                                        std::forward<Function>(function),
                                                                        std::move(requirement),
                                                                        location);
    }

    /**
     * @brief Registers a function for the page and, as a tool, for the application's MCP (webfront/mcp/Application.hpp,
     * ADR-030): one declaration when the name, the argument and the result suit both. The page is admitted by
     * `requirement`, evaluated as for any C++ function; MCP has its own admission and never reads that requirement.
     *
     * The function takes only business arguments (nothing, or one structure described with bridge::Struct) and returns a
     * value of the MCP contract: neither the calling UI nor an mcp::Call, which only one of the two sides could give.
     *
     * @return false when a function of that name was already registered, which stays registered
     * @throws std::invalid_argument for a reserved name or an incomplete declaration (description, audience)
     * @throws std::logic_error once the MCP catalogue is served
     */
    template <typename Function>
    bool cppFunction(std::string          functionName,
                     Function&&           function,
                     callers::Requirement requirement,
                     mcp::expose          exposed,
                     std::source_location location = std::source_location::current()) {
        using Callable = std::decay_t<Function>;
        static_assert(detail::has_callable_traits<Callable>,
                      "webfront::BasicWF::cppFunction: a function exposed to MCP has one concrete signature (no generic lambda)");
        using Traits = detail::callable_traits<Callable>;
        return [&]<typename... Args>(std::type_identity<std::tuple<Args...>>) {
            return addExposedFunction<typename Traits::Return, Args...>(std::move(functionName),
                                                                        std::forward<Function>(function),
                                                                        std::move(requirement),
                                                                        std::move(exposed),
                                                                        location);
        }(std::type_identity<typename Traits::DecayedArgs>{});
    }

    /**
     * @brief Registers a tool of the application's MCP alone, which the page cannot call. The function may take a first
     * parameter `const webfront::mcp::Call&`, which describes the call, then nothing or one described structure.
     * @throws std::invalid_argument for a reserved or duplicate name or an incomplete declaration
     * @throws std::logic_error once the MCP catalogue is served
     */
    template <typename Function>
    void mcpTool(std::string name, Function&& function, mcp::expose exposed) {
        using Callable = std::decay_t<Function>;
        static_assert(detail::has_callable_traits<Callable>, "webfront::BasicWF::mcpTool: a tool has one concrete signature (no generic lambda)");
        using Traits = detail::callable_traits<Callable>;
        [&]<typename... Args>(std::type_identity<std::tuple<Args...>>) {
            addMcpTool<typename Traits::Return, Args...>(std::move(name), std::forward<Function>(function), std::move(exposed));
        }(std::type_identity<typename Traits::DecayedArgs>{});
    }

    /**
     * @brief Registers a tool of the application's MCP whose schemas the application writes, for values the value contract
     * does not describe. The function takes the arguments as JSON text (std::string or std::string_view), after an
     * optional `const webfront::mcp::Call&`, and returns a webfront::mcp::JsonResult or a ResultTask of it. It checks its
     * arguments itself. The tool is of the model alone.
     * @throws std::invalid_argument for a reserved or duplicate name, an incomplete declaration, `.app` or a schema that
     * is not an object
     * @throws std::logic_error once the MCP catalogue is served
     */
    template <typename Function>
    void mcpTool(std::string name, Function&& function, mcp::expose exposed, mcp::JsonSchema schema) {
        mcpTools.check(name, exposed);
        auto shared = std::make_shared<std::decay_t<Function>>(std::forward<Function>(function));
        mcpTools.add(mcp::detail::makeJsonTool(std::move(name), std::move(exposed), std::move(schema), std::move(shared)));
    }

    /// The tools of this application, which webfront::mcp::serve serves. For that function.
    [[nodiscard]] mcp::detail::Catalog& mcpCatalog() noexcept {
        return mcpTools;
    }
    /// Runs `close` when the application shuts down, before its server stops: a service that waits for work of the
    /// application ends there. For the services of WebFront (webfront::mcp::serve).
    void closeOnShutdown(std::weak_ptr<void> owner, std::function<void()> close) {
        std::erase_if(serviceClosers, [](const auto& closer) {
            return closer.first.expired();  // the service is gone: its hook would only stay
        });
        serviceClosers.emplace_back(std::move(owner), std::move(close));
    }

    /**
     * @brief The C++ functions registered now, the application's and its spaces', in the order of their registration: name,
     * signature written in TypeScript, where each was registered, whether it receives the calling UI or answers later, and
     * the counts of its calls (ADR-027, section 7). A copy taken at one moment; callable from any thread. The functions of
     * WebFront's own inspectors (`webfront.inspector.*`) are not listed. Empty in a distribution build, which records nothing.
     */
    [[nodiscard]] std::vector<inspect::FunctionInfo> registeredFunctions() const {
        return functionRegistry->list();
    }

    /**
     * Declares a JavaScript function this application expects of its page, with its C++ signature, such as
     * `app.expectJsFunction<void(std::string)>("chart.draw")` for `ui.jsFunction("chart.draw")(text)`, or
     * `<double(int)>` for `ui.jsFunction<double>`. Nothing is called: `wf bindings` writes it into `interface JsFunctions`,
     * which the page checks with `satisfies`. Declaring again with the same signature does nothing; another signature or
     * an invalid name throws std::invalid_argument. Does nothing in a distribution build. Thread-safe.
     */
    template <typename Signature>
    void expectJsFunction(std::string_view functionName) {
        if constexpr (inspect::introspection)
            expectSignature(functionName, static_cast<Signature*>(nullptr));
    }

    /// The counter of the calls C++ makes to the JavaScript function `functionName`, null while no inspector can read it
    /// (outside the developer environment, and in a distribution build). For the bridge's own call objects.
    [[nodiscard]] std::shared_ptr<inspect::JsCallCounter> jsCallCounter(std::string_view functionName) const {
        return jsCalls ? jsCalls->counter(functionName) : nullptr;
    }

    /// Where a call object that may start its calls later finds that counter then (JsFunctionSender); null in a
    /// distribution build. It stays valid after the application is gone.
    [[nodiscard]] const std::shared_ptr<inspect::JsCallSource>& jsCallSource() const noexcept {
        return jsCalls;
    }

    /**
     * @brief Declares a watch: an object or a container of the application that the inspectors of the developer environment
     * show as a tree and refresh (ADR-027, section 5; docs/WATCHES.md). The watch exists while the returned handle lives.
     *
     * `source` reaches the object, and every operation of the inspectors (a page, a pass of differences, a value, a write)
     * runs whole inside the access it defines:
     * - a visitor, `[&](webfront::inspect::Visit<const T> visit) { std::scoped_lock lock{m}; visit(object); }`, is called by
     *   WebFront and calls the visit once with the object under its own lock: it is the form of an object shared between
     *   threads, and `Visit<T>` makes the watch writable;
     * - an accessor, `[&] -> const T& { return object; }`, returns a reference, read on the thread that runs the operation
     *   (correct only for an object that thread alone touches), or a copy. A lock taken inside an accessor protects nothing.
     *
     * `executor` (`app.uiExecutor()`, a host's loop: anything whose `schedule()` gives a sender) is the thread that owns the
     * object: the source and the whole operation run there, in the order the calls were received. Without one they run on
     * the server thread, the one of the `cppFunction` callbacks. An accessor that returns a non-constant reference is
     * writable with an executor only.
     *
     * `mutator`, `[](T& object, std::string_view path, std::string_view text) { ... }`, applies a write its own way and
     * throws to refuse it; without one a value is assigned. Values are writable only when the source is.
     *
     * Destroying the handle waits for an operation that another thread started: destroy it outside every lock the source
     * takes and outside the executor. Destroying it from the operation itself terminates the process, after a diagnostic.
     * The overloads that take a `std::shared_ptr<State>` never wait and allow both: see below.
     *
     * Outside the developer environment (`bootstrap("developer")`), and in a distribution build, nothing is registered and
     * the handle is empty: declare the watches after bootstrap(). Inside, a watch costs an entry in a table until an
     * inspector reads it. Callable from any thread.
     *
     * @throws std::invalid_argument for an empty name, a name longer than 256 bytes, or the name of a live watch
     */
    template <inspect::WatchSource Source>
    [[nodiscard]] inspect::Watch watch(std::string name, Source&& source, std::source_location location = std::source_location::current()) {
        using Shape = inspect::SourceShape<std::decay_t<Source>>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   std::shared_ptr<inspect::NoState>{},
                                   inspect::NoExecutor{},
                                   inspect::NoMutator{});
    }
    template <inspect::WatchSource Source, inspect::WatchExecutor Executor>
    [[nodiscard]] inspect::Watch watch(std::string name, Source&& source, Executor executor, std::source_location location = std::source_location::current()) {
        using Shape = inspect::SourceShape<std::decay_t<Source>>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   std::shared_ptr<inspect::NoState>{},
                                   std::move(executor),
                                   inspect::NoMutator{});
    }
    template <inspect::WatchSource Source, inspect::WatchMutator<typename inspect::SourceShape<std::decay_t<Source>>::Object> Mutator>
    [[nodiscard]] inspect::Watch watch(std::string name, Source&& source, Mutator mutator, std::source_location location = std::source_location::current()) {
        using Shape = inspect::SourceShape<std::decay_t<Source>>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   std::shared_ptr<inspect::NoState>{},
                                   inspect::NoExecutor{},
                                   std::move(mutator));
    }
    template <inspect::WatchSource                                                               Source,
              inspect::WatchExecutor                                                             Executor,
              inspect::WatchMutator<typename inspect::SourceShape<std::decay_t<Source>>::Object> Mutator>
    [[nodiscard]] inspect::Watch
    watch(std::string name, Source&& source, Executor executor, Mutator mutator, std::source_location location = std::source_location::current()) {
        using Shape = inspect::SourceShape<std::decay_t<Source>>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   std::shared_ptr<inspect::NoState>{},
                                   std::move(executor),
                                   std::move(mutator));
    }

    /**
     * @brief Declares a watch whose source owns its state: each operation keeps `owner` alive while it runs, and the source
     * captures nothing else by reference. It receives the state, `[](State& state, inspect::Visit<T> visit) {
     * std::scoped_lock lock{state.mutex}; visit(state.value); }` (or `[](State& state) -> T& { ... }`).
     *
     * Destroying the handle then never waits: it may be destroyed under the lock the source takes, and from the operation
     * itself (source, visitor or mutator). An operation in progress ends on a state that still lives, and its answer is
     * replaced by the refusal `webfront.inspector.unknown`. It is the form to choose when the order of destruction cannot
     * be guaranteed. The other parameters are those of the overloads above.
     */
    template <typename State, inspect::OwnedWatchSource<State> Source>
    [[nodiscard]] inspect::Watch
    watch(std::string name, std::shared_ptr<State> owner, Source&& source, std::source_location location = std::source_location::current()) {
        using Shape = inspect::OwnedSourceShape<std::decay_t<Source>, State>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   requireOwner(std::move(owner)),
                                   inspect::NoExecutor{},
                                   inspect::NoMutator{});
    }
    template <typename State, inspect::OwnedWatchSource<State> Source, inspect::WatchExecutor Executor>
    [[nodiscard]] inspect::Watch
    watch(std::string name, std::shared_ptr<State> owner, Source&& source, Executor executor, std::source_location location = std::source_location::current()) {
        using Shape = inspect::OwnedSourceShape<std::decay_t<Source>, State>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   requireOwner(std::move(owner)),
                                   std::move(executor),
                                   inspect::NoMutator{});
    }
    template <typename State,
              inspect::OwnedWatchSource<State>                                                               Source,
              inspect::WatchMutator<typename inspect::OwnedSourceShape<std::decay_t<Source>, State>::Object> Mutator>
    [[nodiscard]] inspect::Watch
    watch(std::string name, std::shared_ptr<State> owner, Source&& source, Mutator mutator, std::source_location location = std::source_location::current()) {
        using Shape = inspect::OwnedSourceShape<std::decay_t<Source>, State>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   requireOwner(std::move(owner)),
                                   inspect::NoExecutor{},
                                   std::move(mutator));
    }
    template <typename State,
              inspect::OwnedWatchSource<State>                                                               Source,
              inspect::WatchExecutor                                                                         Executor,
              inspect::WatchMutator<typename inspect::OwnedSourceShape<std::decay_t<Source>, State>::Object> Mutator>
    [[nodiscard]] inspect::Watch watch(std::string            name,
                                       std::shared_ptr<State> owner,
                                       Source&&               source,
                                       Executor               executor,
                                       Mutator                mutator,
                                       std::source_location   location = std::source_location::current()) {
        using Shape = inspect::OwnedSourceShape<std::decay_t<Source>, State>;
        return declareWatch<Shape>(std::move(name),
                                   location,
                                   std::forward<Source>(source),
                                   requireOwner(std::move(owner)),
                                   std::move(executor),
                                   std::move(mutator));
    }

private:
    template <typename State>
    static std::shared_ptr<State> requireOwner(std::shared_ptr<State> owner) {
        if (!owner)
            throw std::invalid_argument("webfront::BasicWF::watch(): an owning watch needs the state it owns");
        return owner;
    }

    template <typename Shape, typename Source, typename State, typename Executor, typename Mutator>
    [[nodiscard]] inspect::Watch
    declareWatch(std::string name, const std::source_location& location, Source&& source, std::shared_ptr<State> owner, Executor executor, Mutator mutator) {
        inspect::WatchRegistry::checkName(name);
        if constexpr (inspect::introspection) {
            const auto registry = inspectorRegistry();
            if (!registry)
                return {};
            const auto id = registry->add(inspect::makeWatch<Shape>(std::move(name),
                                                                    inspect::locationText(location),
                                                                    std::forward<Source>(source),
                                                                    std::move(owner),
                                                                    std::move(executor),
                                                                    std::move(mutator)));
            return inspect::Watch{registry, id};
        } else {
            static_cast<void>(location), static_cast<void>(source), static_cast<void>(owner), static_cast<void>(executor), static_cast<void>(mutator);
            return {};
        }
    }

    /// The names of the inspectors belong to WebFront: an application can neither hide one nor pose as one (ADR-027, section 1).
    static void refuseReservedName(std::string_view functionName) {
        if (inspect::isReservedName(functionName))
            throw std::invalid_argument("webfront::BasicWF::cppFunction(): names starting with 'webfront.inspector.' are reserved to WebFront");
    }

    template <typename R, typename... Args>
    bool
    addExposedFunction(std::string functionName, auto&& function, callers::Requirement requirement, mcp::expose exposed, const std::source_location& location) {
        static_assert((!std::same_as<Args, UI> && ...) && (!std::same_as<Args, mcp::Call> && ...),
                      "A function shared with MCP takes only business arguments: neither UI nor mcp::Call. Register two "
                      "adapters, app.cppFunction for the page and app.mcpTool for MCP, that call the same operation");
        static_assert(
            [] {
                if constexpr (mcp::detail::ResultTaskOf<std::remove_cvref_t<R>>::value)
                    return !mcp::values::detail::borrowedText<typename mcp::detail::ResultTaskOf<std::remove_cvref_t<R>>::Type>;
                else
                    return true;
            }(),
            "A function shared with MCP that answers later returns an owning type (std::string, not std::string_view): the page "
            "encodes its answer after the coroutine that forwards the arguments is gone");
        refuseReservedName(functionName);
        if (cppFunctions.contains(functionName))
            return false;
        if (exposed.writesConditionally)
            throw std::invalid_argument("The MCP tool '" + functionName + "' reads the write switch through mcp::Call: register it with app.mcpTool");
        mcpTools.check(functionName, exposed);
        // One callable object for both sides: a state it keeps is the same state.
        auto       shared      = std::make_shared<std::decay_t<decltype(function)>>(std::forward<decltype(function)>(function));
        const auto publishedTo = mcp::detail::audiences(exposed);
        auto       tool        = mcp::detail::makeAnyTool<false, R, Args...>(functionName, std::move(exposed), shared);
        const bool added       = registerCppFunction<R, Args...>(std::move(functionName),
                                                                 sharedFunction<R, Args...>(std::move(shared)),
                                                                 location,
                                                                 std::move(requirement),
                                                                 publishedTo);
        if (added)
            mcpTools.add(std::move(tool));
        return added;
    }

    /// A coroutine that owns what it forwards: a function returning a ResultTask may take its argument by reference.
    template <typename R, typename Callable, typename... Args>
    static R forwardLater(std::shared_ptr<Callable> function, std::remove_cvref_t<Args>... arguments) {
        co_return co_await std::invoke(*function, std::move(arguments)...);
    }

    /// What the page runs for a function it shares with MCP.
    template <typename R, typename... Args, typename Callable>
    static auto sharedFunction(std::shared_ptr<Callable> function) {
        return [function = std::move(function)](Args... arguments) -> R {
            if constexpr (mcp::detail::ResultTaskOf<std::remove_cvref_t<R>>::value)
                return forwardLater<R, Callable, Args...>(function, std::move(arguments)...);
            else
                return std::invoke(*function, std::move(arguments)...);
        };
    }

    template <typename R, typename First = void, typename... Rest>
    void addMcpTool(std::string name, auto&& function, mcp::expose exposed) {
        auto           shared     = std::make_shared<std::decay_t<decltype(function)>>(std::forward<decltype(function)>(function));
        constexpr bool contextual = std::same_as<First, mcp::Call>;
        if constexpr (!contextual) {
            if (exposed.writesConditionally)
                throw std::invalid_argument("The MCP tool '" + name + "' reads the write switch through mcp::Call: it takes `const mcp::Call&` first");
        }
        mcpTools.check(name, exposed);
        if constexpr (std::is_void_v<First>)
            mcpTools.add(mcp::detail::makeAnyTool<false, R>(std::move(name), std::move(exposed), std::move(shared)));
        else if constexpr (contextual)
            mcpTools.add(mcp::detail::makeAnyTool<true, R, Rest...>(std::move(name), std::move(exposed), std::move(shared)));
        else
            mcpTools.add(mcp::detail::makeAnyTool<false, R, First, Rest...>(std::move(name), std::move(exposed), std::move(shared)));
    }

    template <typename R, typename... Args>
    bool registerCppFunction(std::string                 functionName,
                             auto&&                      function,
                             const std::source_location& location,
                             callers::Requirement        requirement = {},
                             std::string_view            publishedTo = {}) {
        if (cppFunctions.contains(functionName))
            return false;
        // The record is listed once the registration is accepted: nothing reads a function that is not registered.
        const auto record = recordFunction<R, Args...>(functionName, location);
        if (record) {
            record->access    = requirement.label();
            record->audiences = publishedTo;
        }
        auto       handler = guarded(functionName, std::move(requirement), makeCppHandler<R, Args...>(std::forward<decltype(function)>(function), record));
        const bool added   = cppFunctions.try_emplace(std::move(functionName), std::move(handler)).second;
        if (added)
            publishFunction(record);
        return added;
    }

    /// The handler behind the requirement of its registration: a caller it refuses gets `webfront.denied`, and the function
    /// does not run. Without a requirement the handler is returned as it is; a distribution build then says so once.
    CppHandler guarded(std::string_view functionName, callers::Requirement requirement, CppHandler handler) {
        if (!requirement.declared()) {
#if defined(WEBFRONT_DISTRIBUTION) && WEBFRONT_DISTRIBUTION
            log::warn("The C++ function '{}' declares no access requirement: state webfront::callers::anyone if every browser may call it", functionName);
#endif
            return handler;
        }
        return [name        = std::string(functionName),
                requirement = std::move(requirement),
                handler     = std::move(handler)](std::span<const std::byte> data, WebLink<Net, Policy>& link, msg::CallId callId, UI caller) mutable {
            bool admitted = false;
            try {
                const std::string path = caller.spacePath();
                admitted               = requirement.admits({caller.isEmbeddedView(), caller.isLocalClient(), path, static_cast<std::size_t>(caller.id())});
            } catch (const std::exception& error) {
                log::warn("The access requirement of '{}' failed: {}", name, error.what());
            } catch (...) {
                log::warn("The access requirement of '{}' failed", name);
            }
            if (admitted)
                return handler(data, link, callId, caller);
            log::warn("Refused a call to '{}' from browser {}: it requires {}", name, caller.id(), requirement.label());
            detail::rejectWithBridgeCode<Net, Policy>(link, callId, bridge_code::denied, "C++ function '" + name + "' requires " + requirement.label());
        };
    }

    /// Lists the record of a function whose registration was accepted (null in a distribution build).
    void publishFunction(const std::shared_ptr<inspect::FunctionRecord>& record) {
        if (record)
            functionRegistry->publish(record);
    }

    template <typename R, typename... Args>
    void expectSignature(std::string_view functionName, R (*)(Args...)) {
        // The declarations of the page name bitsets apart from containers of bytes.
        const inspect::BitsetNaming                naming;
        std::vector<inspect::StructureDeclaration> structures;
        (inspect::detail::declareStructures<Args>(structures), ...);
        if constexpr (!std::is_void_v<R>)
            inspect::detail::declareStructures<R>(structures);
        functionRegistry->expect(functionName,
                                 inspect::typescriptExpectedSignature({inspect::typescriptType<Args>()...}, inspect::typescriptType<R>()),
                                 std::move(structures));
    }

    /// What the inspectors keep of a function about to be registered (ADR-027, section 7), owned by its handler and not
    /// listed until publishFunction(): a registration that is refused, or a function released with its space, takes its
    /// record with it. Null in a distribution build. `scope` is the path of the space that registers it.
    template <typename R, typename... Args>
    [[nodiscard]] std::shared_ptr<inspect::FunctionRecord>
    recordFunction(std::string_view functionName, const std::source_location& location, std::string_view scope = {}) {
        if constexpr (inspect::introspection) {
            constexpr bool           caller   = detail::takes_caller<UI, Args...>::value;
            constexpr bool           streamed = detail::is_stream<std::remove_cvref_t<R>>::value;
            constexpr bool           deferred = detail::deferred_result<R> || streamed;
            std::vector<std::string> parameters{inspect::typescriptType<Args>()...};
            if (caller)
                parameters.erase(parameters.begin());  // the calling UI does not come from JavaScript
            std::string result;
            if constexpr (streamed)
                result = inspect::typescriptType<typename std::remove_cvref_t<R>::value_type>();
            else if constexpr (deferred)
                result = detail::DeferredTypescript<std::remove_cvref_t<R>>::name();
            else
                result = inspect::typescriptType<R>();
            auto record =
                functionRegistry->prepare(functionName, inspect::typescriptSignature(parameters, result, streamed), caller, deferred, location, scope);
            // The declarations of the page name bitsets apart from containers of bytes.
            const inspect::BitsetNaming naming;
            std::vector<std::string>    declared{inspect::typescriptType<Args>()...};
            if (caller)
                declared.erase(declared.begin());
            std::string answered;
            if constexpr (streamed)
                answered = inspect::typescriptType<typename std::remove_cvref_t<R>::value_type>();
            else if constexpr (deferred)
                answered = detail::DeferredTypescript<std::remove_cvref_t<R>>::name();
            else
                answered = inspect::typescriptType<R>();
            record->wholeSignature = inspect::typescriptWholeSignature(declared, answered, streamed);
            (inspect::detail::declareStructures<Args>(record->structures), ...);
            if constexpr (streamed)
                inspect::detail::declareStructures<typename std::remove_cvref_t<R>::value_type>(record->structures);
            else if constexpr (deferred)
                detail::DeferredTypescript<std::remove_cvref_t<R>>::declare(record->structures);
            else
                inspect::detail::declareStructures<R>(record->structures);
            return record;
        } else {
            return nullptr;
        }
    }

public:
    enum class WindowAction { none, closeWindow };
#ifdef _MSC_VER
    // A Frontend::open() that unconditionally throws (e.g. CEFFrontend::open() when CEF support
    // isn't compiled in) makes the returns below provably unreachable for that instantiation, both
    // here and in openAndRun() below it (which calls openWindow()). MSVC detects this via inlining
    // and, uniquely among our compilers, flags it as an error under /WX; it's expected, not a bug,
    // so it's suppressed narrowly rather than relaxed project-wide.
    #pragma warning(push)
    #pragma warning(disable : 4702)
#endif
    WindowAction openWindow(std::string_view htmlFilename) {
        initializeFrontend();
        // The thread of this application's show(): requestClose() recognizes the session that is its own by it.
        // Only the show() that takes the frontend's session ownership can be asked to close; one that finds it taken (another
        // application's window, or its own interface thread calling show() again) is refused below, before the frontend.
        struct Showing {
            BasicWF& self;
            bool     owns;
            explicit Showing(BasicWF& owner) : self(owner), owns(false) {
                const void* none = nullptr;
                owns             = detail::FrontendSessionOwner<Frontend>::owner.compare_exchange_strong(none, &self);
                if (owns) {
                    self.showThread = std::this_thread::get_id();
                    ++self.showEpoch;  // odd: owns the session
                }
            }
            ~Showing() {
                if (owns) {
                    ++self.showEpoch;  // even: a reader that saw the odd value and sees this one reads nothing
                    self.showThread                               = std::thread::id{};
                    detail::FrontendSessionOwner<Frontend>::owner = nullptr;
                }
            }
        } showing{*this};
        // A frontend that can be asked to close has one primary session at a time: a show() that did not take the ownership must
        // not open one that nobody could close (the first may end before this one attaches, and the frontend would accept it).
        if constexpr (frontend::endsOnRequest<Frontend>) {
            if (!showing.owns)
                throw std::logic_error("webfront::BasicWF::show(): another application is already showing a window through this frontend");
        }
        constexpr bool acceptsViewLaunch = requires(const ViewLaunch& launch) {
            Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy, windowOptions, launch);
        };
        // A direct view is loaded by the adapter's own scheme: a frontend that does not know it would be sent to an
        // origin nothing serves.
        if (directAccess && !frontend::supportsDirectViews<Frontend>)
            throw std::logic_error("webfront::BasicWF::show(): this frontend cannot show a direct view (WebFrontConfig::directView)");
        if constexpr (networking::secureTransport<Net>)
            static_assert(acceptsViewLaunch, "An HTTPS frontend must accept ViewLaunch in open()");
        // The frontend's browser is admitted like any other; a direct view comes by no socket.
        bool direct = false;
        if constexpr (frontend::supportsDirectViews<Frontend>)
            direct = directAccess && frontend::providesViewProof<Frontend>();
        const auto entrance = clientGate && !direct ? clientGate->entrance(htmlFilename) : std::string{};
        if (!entrance.empty())
            htmlFilename = entrance;
        if constexpr (acceptsViewLaunch)
            Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy, windowOptions, viewLaunch());
        else if constexpr (requires { Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy, windowOptions); })
            Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy, windowOptions);
        else if constexpr (requires { Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy); })
            Frontend::open(httpAddress, httpPort, htmlFilename, contentPolicy);
        else if constexpr (requires { Frontend::open(httpAddress, httpPort, htmlFilename); })
            Frontend::open(httpAddress, httpPort, htmlFilename);
        else
            Frontend::open(httpPort, htmlFilename);
        if constexpr (requires { Frontend::closeServerAfterOpen(); })
            return Frontend::closeServerAfterOpen() ? WindowAction::closeWindow : WindowAction::none;
        else if constexpr (Frontend::action == frontend::Action::closeServerAfterOpen)
            return WindowAction::closeWindow;
        else
            return WindowAction::none;
    }

    // Starts the server in a background thread and opens the frontend. An embedded window's close
    // or a frontend exception stops and joins the server. An external browser keeps it running.
    void openAndRun(std::string_view htmlFilename) {
        if (launched)
            throw std::logic_error("webfront::BasicWF::show(): this application was started with start(); it has no window loop to run");
        // One show() at a time per application: a second call (from another thread, or re-entrantly from the interface
        // thread) is refused before it touches anything. Its error path stops the server, which belongs to the first call.
        if (showRunning.exchange(true))
            throw std::logic_error("webfront::BasicWF::show(): this application is already showing; its server and window are left untouched");
        struct ShowDone {
            std::atomic<bool>& running;
            ~ShowDone() {
                running = false;
            }
        } showDone{showRunning};
        initializeFrontend();  // a failure leaves the server as it was: not started, and run() can still serve
        shown = true;
        startServerThread();
        WindowAction action;
        try {
            action = openWindow(htmlFilename);
        } catch (...) {
            stop();
            if (serverThread.joinable())
                serverThread.join();
            throw;
        }
        if (action == WindowAction::closeWindow) {
            stop();
            if (serverThread.joinable())
                serverThread.join();
        }
    }
#ifdef _MSC_VER
    #pragma warning(pop)
#endif

    // Starts the server and opens the page on the calling thread. Embedded frontends return after
    // window closure and server shutdown; the system browser waits for Enter and leaves the server running. With
    // WebFrontConfig::deferFrontend, the frontend is initialized first: if that throws, the server was not started and run()
    // can still serve. An exception of the opening itself has stopped the server for good.
    void show(std::string_view page = "index.html") {
        // Once per process, and never for an application whose document root is the project of its developer environment.
        if (!httpDocRoot.empty() && !developerEnvironment)
            detail::noteDevelopmentPath();
        openAndRun(page);
    }

    /** @brief Starts the server on its own thread, opens the page and returns at once: the calling thread keeps its
     * own loop (docs/HOST_INTEGRATION.md). Nothing is read from the console and nothing waits for the interface.
     *
     * Only for a frontend that can open without running a loop, which it declares with `launch()`: the system browser
     * (the default `webfront::WebFront`). An embedded window lives in the loop of `show()`; such a frontend is refused at
     * compile time. Call it once per application, on the thread that owns it, instead of show(): a second start(), or
     * a start() or show() after the other (also once show() has stopped its server), throws std::logic_error and leaves the running server untouched.
     * If the opening throws, the server is stopped and joined before the exception propagates, as for show(); that
     * application cannot be started again (the stopped server is not re-armed): construct another. Otherwise the
     * server runs until stop(), shutdown() or destruction; register callbacks and handlers before the call.
     *
     * The frontend receives the address, the port, the page and, when its launch() takes it, the content policy. It gets
     * no WindowOptions and no view-association proof: an interface that is launched and left is an external browser,
     * which show() does not give them either (ADR-020).
     */
    void start(std::string_view page = "index.html") {
        constexpr bool secure    = networking::secureTransport<Net>;
        constexpr bool canLaunch = secure ? requires { Frontend::launchHttps(std::string_view{}, std::string_view{}, std::string_view{}); }
                                          : requires { Frontend::launch(std::string_view{}, std::string_view{}, std::string_view{}); };
        if constexpr (secure)
            static_assert(canLaunch, "webfront::BasicWF::start(): an HTTPS frontend must provide launchHttps(address, port, page)");
        else
            static_assert(canLaunch,
                          "webfront::BasicWF::start(): this frontend opens its window inside the loop of show(), which keeps the "
                          "calling thread. Call show() on the interface thread and end it with requestClose(), or run the "
                          "application in a webfront::UIThread when the frontend allows a secondary thread "
                          "(docs/HOST_INTEGRATION.md).");
        if constexpr (canLaunch) {
            initializeFrontend();  // before anything starts: a failure leaves the application as it was
            if (shown || serverThread.joinable() || launched.exchange(true))
                throw std::logic_error("webfront::BasicWF::start(): the application is already started; call start() once, instead of show()");
            if (!httpDocRoot.empty() && !developerEnvironment)
                detail::noteDevelopmentPath();
            startServerThread();
            try {
                const auto entrance = clientGate ? clientGate->entrance(page) : std::string{};
                if (!entrance.empty())
                    page = entrance;
                if constexpr (secure && requires { Frontend::launchHttps(httpAddress, httpPort, page, publicOrigins); })
                    Frontend::launchHttps(httpAddress, httpPort, page, publicOrigins);
                else if constexpr (secure)
                    Frontend::launchHttps(httpAddress, httpPort, page);
                else if constexpr (requires { Frontend::launch(httpAddress, httpPort, page, publicOrigins); })
                    Frontend::launch(httpAddress, httpPort, page, publicOrigins);
                else if constexpr (requires { Frontend::launch(httpAddress, httpPort, page, contentPolicy); })
                    Frontend::launch(httpAddress, httpPort, page, contentPolicy);
                else
                    Frontend::launch(httpAddress, httpPort, page);
            } catch (...) {
                stopAndJoinServer();  // stopped for good: the server is not re-armed, so `launched` stays set
                throw;
            }
        }
    }

    /** @brief Asks the interface that show() is running to end, as if the user had closed the window; show() then
     * returns on its own thread. Callable from any thread while the application lives, never blocking.
     *
     * Returns false when the request reached nothing: this application is not showing a window (the frontend's
     * session, if any, belongs to another application), the frontend has no window of its own to close (the system
     * browser), no window is open yet, or it already closed. A caller that must end a session whose window may still be
     * opening repeats the request until show() has returned, as webfront::UIThread::stop() does.
     */
    bool requestClose() {
        if constexpr (frontend::CanRequestClose<Frontend>) {
            // The frontend is process-wide: a window it shows may belong to another application. Only the show() that took
            // the session's ownership (an odd epoch) asks; and a frontend that publishes its interface thread must also
            // be running a session on that show()'s thread. A second open() refused for another session owns nothing.
            const auto epoch = showEpoch.load();
            if (epoch % 2 == 0)
                return false;
            if constexpr (requires {
                              { Frontend::uiExecutor() } -> std::same_as<frontend::UIExecutor>;
                          }) {
                bool publishesSessions = true;  // false: the frontend in use has no executor (an empty handle), so no session to name
                if constexpr (requires {
                                  { Frontend::publishesUIExecutor() } -> std::same_as<bool>;
                              })
                    publishesSessions = Frontend::publishesUIExecutor();
                if (publishesSessions) {
                    const auto shows   = showThread.load();
                    const auto session = Frontend::uiExecutor().session();
                    // The same epoch after the reads: this show() owned the session throughout, and its thread is busy
                    // inside open(), so a session on that thread is this application's.
                    if (!session || session->thread != shows || showEpoch.load() != epoch)
                        return false;
                    // Another application may open a window between this check and the toolkit call: a frontend that
                    // takes the session checks it again where the request runs, so that it never closes a later one.
                    if constexpr (requires {
                                      { Frontend::requestClose(session) } -> std::same_as<bool>;
                                  })
                        return Frontend::requestClose(session);
                }
            }
            if (showEpoch.load() != epoch)
                return false;
            if constexpr (requires {
                              { Frontend::requestClose() } -> std::same_as<bool>;
                          })
                return Frontend::requestClose();
            else
                return Frontend::requestClose(std::nullopt);  // only the form that takes a session, and none is published
        } else {
            return false;
        }
    }

    /// Whether the frontend type can show a second window of the application (see openSecondaryWindow()). A frontend that
    /// chooses at run time, as NativeOrBrowserFrontend does, may still refuse it: canShowSecondaryWindow() tells.
    static constexpr bool supportsSecondaryWindow =
        requires(std::string_view text, const ContentPolicy& policy, const WindowOptions& window, const ViewLaunch& launch) {
            Frontend::openSecondaryWindow(text, text, text, policy, window, launch);
            { Frontend::uiExecutor() } -> std::same_as<frontend::UIExecutor>;
        };

    /** @brief Whether openSecondaryWindow() can open a window with the frontend chosen at run time, once show() runs: false
     * when the frontend type cannot (supportsSecondaryWindow), and for NativeOrBrowserFrontend once it fell back to the system
     * browser (the frontend is initialized when the first application is constructed, or by show() with
     * WebFrontConfig::deferFrontend). Use it to offer the action or not.
     */
    [[nodiscard]] static bool canShowSecondaryWindow() {
        if constexpr (!supportsSecondaryWindow)
            return false;
        else if constexpr (requires {
                               { Frontend::secondaryWindowsAvailable() } -> std::convertible_to<bool>;
                           })
            return Frontend::secondaryWindowsAvailable();
        else
            return true;
    }

    /** @brief Opens `page` in a second native window beside the one show() runs, served by the same server (#616).
     *
     * The page reaches the same `cppFunction`s and the same `jsFunction` subscribers as the first one (each window is
     * one more connected browser: `onUIStarted` and `subscribeUIStarted` see it), and receives the same view-association
     * proof, so it is an embedded view of this application and not an external browser. The title, the size and the
     * background come from `options` (an empty background takes the application's). Opening a page that a secondary
     * window already shows brings that window to the front instead of opening another. A window is identified by the page
     * string exactly as given, query included: "a.html?x=1" and "a.html?x=2" are two windows, and requestClose(page) takes
     * the string that opened it. Closing the window of show() closes the others with it; closing a secondary window leaves
     * the rest running. A window that cannot start (its view refuses the navigation) throws the failure to the caller; a page
     * that fails to load later closes its window and the failure is written to stderr: this call has returned by then, so
     * nothing can throw it. The window follows the first one's visibility: a hidden application shows none.
     *
     * Callable from any thread while show() runs, and it waits for the interface thread: it returns once the window exists
     * (on the interface thread itself it runs at once). Called from a `cppFunction` callback, it holds the server's thread
     * until then, and with it every exchange of the application, also while a modal dialog keeps the interface thread busy;
     * there, run it on the interface thread instead (an operation scheduled with `app.uiExecutor()`), where it does not wait.
     * Under WebView2, a call made just after show() started waits until the first window's browser is created; on the
     * interface thread that call throws std::logic_error instead. Throws std::logic_error when this application is not
     * showing a window (also once the first window has closed), and when the frontend cannot show a second window (today the
     * WebKitGTK, WKWebView and WebView2 frontends can; the system browser and CEF refuse; canShowSecondaryWindow() tells it
     * beforehand). Window placement is left to the toolkit.
     *
     * While the frontend shows no window and a host shows a page of this application in its own (viewProofs(), such as a
     * scene window), the second window opens beside that one, on its interface thread; UI::openSecondaryWindow() names the
     * window by the browser that asks.
     */
    void openSecondaryWindow(std::string_view page, WindowOptions options = {}) {
        if (showEpoch.load() % 2 == 0)
            if (auto hosted = firstHostedWindow())
                return openHostedPage(std::move(hosted), page, std::move(options));
        if constexpr (supportsSecondaryWindow) {
            // One read: its parity and the session this call is bound to are those of the same instant. A second read could
            // land in a show() that started after the first one ended, and bind the call to a session it was not made for.
            const auto epoch = showEpoch.load();
            if (epoch % 2 == 0)
                throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): this application is not showing a window; call show() first");
            const auto executor = Frontend::uiExecutor();
            const auto session  = executor.session();
            if (!session || session->thread != showThread.load() || showEpoch.load() != epoch)
                throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): this application has no active interface session");
            if (options.background.empty())
                options.background = windowOptions.background;
            try {
                // Called on the interface thread, the frontend cannot wait for its first window to become ready: a caller on
                // another thread tries again while it is not (WebView2 just after show() started).
                frontend::invokeOnUIThreadWhenReady(executor, [&] {
                    if (showEpoch.load() != epoch || executor.session() != session)
                        throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): the interface session has ended");
                    Frontend::openSecondaryWindow(httpAddress, httpPort, page, contentPolicy, options, viewLaunch(page));
                });
            } catch (const frontend::UIExecutorUnavailable&) {
                throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): the interface session has ended");
            }
        } else {
            throw std::logic_error("webfront::BasicWF::openSecondaryWindow(): this frontend cannot show a second window of the application");
        }
    }

    /** @brief Asks the secondary window showing `page` to close, as if the user had closed it; callable from any thread.
     * Returns false when no such window is open (or the frontend has none). The window of show() ends with
     * requestClose(). Unlike requestClose(), it waits for the interface thread, as openSecondaryWindow() does: from a
     * `cppFunction` callback, run it on the interface thread instead.
     */
    bool requestClose(std::string_view page) {
        if (const auto beside = hostedPages->holderOf(page)) {
            bool closed = false;
            try {
                frontend::invokeOnUIThread(beside->uiExecutor(), [&] {
                    closed = beside->closePage(std::string(page));
                });
            } catch (const frontend::UIExecutorUnavailable&) {
                return false;
            }
            return closed;
        }
        if constexpr (supportsSecondaryWindow && requires {
                          { Frontend::closeSecondaryWindow(page) } -> std::same_as<bool>;
                      }) {
            const auto epoch = showEpoch.load();
            if (epoch % 2 == 0)
                return false;
            const auto executor = Frontend::uiExecutor();
            const auto session  = executor.session();
            if (!session || session->thread != showThread.load() || showEpoch.load() != epoch)
                return false;
            bool closed = false;
            try {
                frontend::invokeOnUIThread(executor, [&] {
                    if (showEpoch.load() == epoch && executor.session() == session)
                        closed = Frontend::closeSecondaryWindow(page);
                });
            } catch (const frontend::UIExecutorUnavailable&) {
                return false;
            }
            return closed;
        } else {
            return false;
        }
    }

protected:
    /// For the developer application: its document root is the project that wf builds, which is the development path.
    void useDeveloperEnvironment() noexcept {
        developerEnvironment = true;
        // Its preview and its test runner are frames that open their own bridge, and its pages need more than the default
        // Content-Security-Policy admits.
        httpServer.serveDeveloperEnvironment();
        // The environment's own dark theme under its pages: without a colour of the application's, an embedded view shows its
        // toolkit's white between the bootstrap page and the project's page (a flash on every navigation).
        if (windowOptions.background.empty())
            windowOptions.background = "#141821";
    }

    /// The table of the watches, null until the developer bootstrap enabled it.
    [[nodiscard]] std::shared_ptr<inspect::WatchRegistry> inspectorRegistry() const {
        std::scoped_lock lock{watchRegistryMutex};
        return watchRegistry;
    }

    /// Whether the application chose WebFrontConfig::trustLoopbackClients: a new connection that is not proven would then
    /// be a local client when its peer is the loopback (the inspectors' containers, ADR-027 section 8).
    [[nodiscard]] bool trustsLoopbackClients() const noexcept {
        return trustLoopbackClients;
    }

private:
    /// The run of show() that owns the interface: its epoch and the interface loop's session, empty when none runs. Read when a
    /// request is admitted (DeveloperAppWithNetwork, a friend), then checked on the interface thread with isCurrentShowSession():
    /// a request admitted for one run never opens or closes a window of the next one.
    struct ShowSession {
        std::uint64_t                      epoch{};
        std::optional<frontend::UISession> session;
    };
    [[nodiscard]] ShowSession currentShowSession() const {
        if constexpr (supportsSecondaryWindow) {
            const auto epoch = showEpoch.load();
            if (epoch % 2 == 0)
                return {};
            auto session = Frontend::uiExecutor().session();
            if (!session || session->thread != showThread.load() || showEpoch.load() != epoch)
                return {};
            return {epoch, std::move(session)};
        } else {
            return {};
        }
    }
    [[nodiscard]] bool isCurrentShowSession(const ShowSession& bound) const {
        if (!bound.session)
            return false;
        const auto now = currentShowSession();
        return now.epoch == bound.epoch && now.session == bound.session;
    }

    /// For the developer environment's bootstrap only (DeveloperAppWithNetwork, a friend): from now on, watch() registers in
    /// the table that the inspectors read (ADR-027). Returns that table. Private, so that no other subclass gives watch() a
    /// table without the bootstrap or in a distribution build, where the handle must stay empty (section 1).
    std::shared_ptr<inspect::WatchRegistry> enableInspectors() {
        std::scoped_lock lock{watchRegistryMutex};
        if (!watchRegistry) {
            watchRegistry             = std::make_shared<inspect::WatchRegistry>();
            watchRegistry->diagnostic = [](std::string_view message) {
                log::warn("{}", message);
            };
        }
        if (jsCalls)
            jsCalls->enable();
        return watchRegistry;
    }

    /// What the inspectors keep for the connection of `caller` (its memory of each watch), freed when it closes. Throws
    /// when the connection is gone.
    [[nodiscard]] std::shared_ptr<inspect::WatchSession> inspectorSession(const UI& caller) const {
        const auto registry   = inspectorRegistry();
        const auto generation = deferredCallsOf(caller).second;
        if (!registry || generation == 0)
            throw detail::makeBridgeError(bridge_code::disconnected, "The connection is closed");
        return registry->session(generation);
    }

    /// Frees what the inspectors keep for a connection that closed.
    void forgetInspectorSession(WebLinkGeneration generation) const noexcept {
        if (const auto registry = inspectorRegistry())
            registry->forget(generation);
    }

    /// For the inspectors' functions (DeveloperAppWithNetwork): what cppFunction registered, and the calls made to JavaScript.
    [[nodiscard]] const std::shared_ptr<inspect::FunctionRegistry>& inspectedFunctions() const noexcept {
        return functionRegistry;
    }
    [[nodiscard]] std::shared_ptr<inspect::JsCallRegistry> inspectedJsCalls() const {
        return jsCalls ? jsCalls->registry() : nullptr;
    }

    /// The browsers connected now, in the order of their identifiers, as the inspectors show them; `caller` is the one that asks.
    [[nodiscard]] std::vector<inspect::BrowserInfo> inspectedBrowsers(const UI& caller) const {
        return inspectedBrowsers(&caller);
    }
    /// The same when native code asks (`caller` null): no browser is the caller.
    [[nodiscard]] std::vector<inspect::BrowserInfo> inspectedBrowsers(const UI* caller) const {
        struct Seen {
            inspect::BrowserInfo                   info;
            std::shared_ptr<WebLink<Net, Policy>>  link;
            std::shared_ptr<detail::DeferredCalls> calls;
        };
        std::vector<Seen> seen;
        {
            std::scoped_lock lock{linksMutex};
            seen.reserve(webLinks.size());
            for (const auto& [id, connection] : webLinks) {
                inspect::BrowserInfo info;
                info.id           = id;
                info.embeddedView = !connection.closed && provenView(connection);
                info.localClient  = !connection.closed && (provenView(connection) || (trustLoopbackClients && connection.loopbackPeer));
                info.started      = connection.stage == Connection::Stage::started;
                info.closed       = connection.closed;
                info.caller       = caller != nullptr && *caller == UI{const_cast<BasicWF&>(*this), id, connection.generation};
                info.path         = connection.path;
                info.space        = connection.space ? connection.space->path : std::string{};
                seen.push_back({std::move(info), connection.link, connection.deferredCalls});
            }
        }
        // Outside linksMutex: each count takes the lock of what it counts.
        std::vector<inspect::BrowserInfo> browsers;
        browsers.reserve(seen.size());
        for (auto& [info, link, calls] : seen) {
            if (link) {
                info.pendingWrites  = link->pendingWrites();
                info.pendingResults = link->pendingResultCount();
            }
            info.pendingCalls = calls ? calls->pending() : 0;
            browsers.push_back(std::move(info));
        }
        return browsers;
    }

    /// The tasks of the server's scope that have not ended: connections, bridge loops and the application's coroutines.
    [[nodiscard]] std::size_t inspectedTasks() const noexcept {
        return httpServer.taskScope().activeTasks();
    }

    // The constructor has already bound and listened; this thread services the queued I/O.
    // Launch server only once or restart if previous thread ended
    void startServerThread() {
        if (!serverThread.joinable()) {
            serverThread = std::thread([this] {
                run();
            });
        }
    }

    friend struct pty::detail::PageRegistration;
    std::vector<std::function<void()>> ptyPageCleanups;

    mcp::detail::Catalog                                               mcpTools;
    std::vector<std::pair<std::weak_ptr<void>, std::function<void()>>> serviceClosers;

    void closeServices() noexcept {
        for (const auto& [owner, close] : std::exchange(serviceClosers, {})) {
            try {
                close();
            } catch (const std::exception& error) {
                log::warn("A service of the application did not close cleanly: {}", error.what());
            } catch (...) {
                log::warn("A service of the application did not close cleanly");
            }
        }
    }

    void closePtyPages() {
        for (const auto& cleanup : ptyPageCleanups)
            cleanup();
        ptyPageCleanups.clear();
    }

    void stopAndJoinServer() {
        stop();
        if (serverThread.joinable())
            serverThread.join();
    }

    /// forEachUI, restricted to the browsers of the space `only` when it is given.
    template <typename Function>
    void forEachUIIn(const SpaceState* only, Function&& function) {
        std::vector<UI> started;
        {
            std::scoped_lock lock{linksMutex};
            for (const auto& [id, connection] : webLinks)
                if (!connection.closed && connection.stage == Connection::Stage::started && (!only || connection.space.get() == only))
                    started.emplace_back(*this, id, connection.generation);
        }
        for (const auto& ui : started)
            std::invoke(function, ui);
    }

    [[nodiscard]] std::size_t browsersIn(const SpaceState* space) const {
        std::scoped_lock lock{linksMutex};
        return static_cast<std::size_t>(std::ranges::count_if(webLinks, [space](const auto& entry) {
            return !entry.second.closed && entry.second.space.get() == space;
        }));
    }

    /// Registers the space `segment` of the family `prefix` (BasicSpace's constructor).
    std::shared_ptr<SpaceState> attachSpace(std::string_view prefix, std::string_view segment) {
        if (!detail::validSpaceSegment(segment))
            throw std::invalid_argument("'" + std::string(segment)
                                        + "' cannot name a space: it is empty or '.', or holds '..', '/', '\\' or a control character");
        std::scoped_lock lock{spaceRegistry->mutex};
        if (std::ranges::find(spaceRegistry->families, prefix) == spaceRegistry->families.end())
            throw std::invalid_argument("No family of spaces was declared with the prefix '" + std::string(prefix) + "': call spaces() first");
        auto path = std::string(prefix) + std::string(segment) + "/";
        if (spaceRegistry->spaces.contains(path))
            throw std::logic_error("The space '" + path + "' exists already");
        auto state = std::make_shared<SpaceState>(path, std::string(segment));
        spaceRegistry->spaces.emplace(std::move(path), state);
        return state;
    }

    /// Closes the pages of a space being destroyed, already removed from the registry, and releases what it registered.
    /// Its pages are cut at once (no call reaches a function any more, no broadcast reaches them); their connections are
    /// released on the server context, where the application's closed handlers are told.
    void detachSpace(const std::shared_ptr<SpaceState>& space) {
        CutPages cut;
        {
            std::scoped_lock lock{linksMutex};
            space->alive = false;
            cut          = cutPages([&](const Connection& connection) {
                return connection.space == space;
            });
        }
        // Route handlers run on the server's workers, not on this thread: the space waits for those running, and none starts.
        space->routeGuard->retire();
        space->release();
        endPages(std::move(cut));
    }

    /// Closes the pages of a client that is no longer admitted, from any thread.
    void closeClientPages(const std::string& client) {
        CutPages cut;
        {
            std::scoped_lock lock{linksMutex};
            cut = cutPages([&](const Connection& connection) {
                return connection.client == client;
            });
        }
        endPages(std::move(cut));
    }

    struct CutPages {
        std::vector<std::pair<WebLinkId, WebLinkGeneration>> pages;
        std::vector<std::shared_ptr<WebLink<Net, Policy>>>   links;
    };
    /// Marks the selected pages closed: no call reaches a function any more, no broadcast reaches them. Caller holds linksMutex.
    template <typename Selected>
    CutPages cutPages(Selected selected) {
        CutPages cut;
        for (auto& [id, connection] : webLinks)
            if (!connection.closed && selected(connection)) {
                connection.closed = true;
                connection.deferred.clear();
                cut.pages.emplace_back(id, connection.generation);
                cut.links.push_back(connection.link);
            }
        return cut;
    }
    void endPages(CutPages cut) {
        for (const auto& link : cut.links)
            link->stop();  // a stopped link reports no closure: closeCutPages does what the closed event would
        if (!cut.pages.empty())
            static_cast<void>(httpServer.startTask(closeCutPages(std::move(cut.pages))));  // refused during shutdown, which releases them
    }

    Task closeCutPages(std::vector<std::pair<WebLinkId, WebLinkGeneration>> pages) {
        for (const auto& [id, generation] : pages) {
            std::shared_ptr<detail::DeferredCalls> stoppedCalls;
            {
                std::scoped_lock lock{linksMutex};
                const auto       found = webLinks.find(id);
                if (found == webLinks.end() || found->second.generation != generation)
                    continue;
                stoppedCalls = found->second.deferredCalls;
            }
            stoppedCalls->close();
            readBinding->close(generation);
            forgetInspectorSession(generation);
            if (auto found = domDocuments.find(id); found != domDocuments.end()) {
                found->second->close();
                domDocuments.erase(found);
            }
            uiClosedSubscribers->notify(UI{*this, id, generation});
            std::shared_ptr<WebLink<Net, Policy>> released;  // destroyed outside the lock
            std::scoped_lock                      lock{linksMutex};
            if (auto found = webLinks.find(id); found != webLinks.end() && found->second.generation == generation) {
                released = std::move(found->second.link);
                webLinks.erase(found);
            }
        }
        co_return;
    }

    // A released link is destroyed outside the lock, by its last owner: a call on another thread may still use it.
    Task releaseLink(WebLinkId id) {
        std::shared_ptr<WebLink<Net, Policy>> released;
        {
            std::scoped_lock lock{linksMutex};
            if (auto found = webLinks.find(id); found != webLinks.end()) {
                released = std::move(found->second.link);
                webLinks.erase(found);
            }
        }
        co_return;
    }

    void releaseLinks() {
        readBinding->shutdown();  // read URLs die with the application, and no grant is issued afterwards
        for (auto& [id, document] : domDocuments)
            document->close();
        domDocuments.clear();
        std::map<WebLinkId, Connection> released;
        {
            std::scoped_lock lock{linksMutex};
            released.swap(webLinks);
        }
        for (const auto& [id, connection] : released)
            connection.open->store(false);
        // Their closure is not reported during shutdown: what the inspectors kept for them is freed here.
        for (const auto& [id, connection] : released)
            forgetInspectorSession(connection.generation);
    }

    /// The type-erased handler of a C++ function, as cppFunction<R, Args...> registers it.
    template <typename R, typename... Args>
    CppHandler makeCppHandler(auto&& function, std::shared_ptr<inspect::FunctionRecord> record = {}) {
        if constexpr (detail::deferred_result<R> || detail::is_stream<std::remove_cvref_t<R>>::value)
            return makeDeferredHandler<R, Args...>(std::forward<decltype(function)>(function), std::move(record));
        else if constexpr (detail::takes_caller<UI, Args...>::value)
            return makeCallerHandler<R, Args...>(std::forward<decltype(function)>(function), std::move(record));
        else {
            auto callable  = detail::makeCppFunctionHandler<Policy, R, Args...>(std::forward<decltype(function)>(function));
            auto responder = detail::makeCppFunctionResponder<Net, Policy, R>(std::move(callable), std::move(record));
            return [responder](std::span<const std::byte> data, WebLink<Net, Policy>& link, msg::CallId callId, UI) mutable {
                responder(data, link, callId);
            };
        }
    }

    /// A callback that returns a sender (a ResultTask<R> among them) answers when it completes, not when it returns: the
    /// call is owned by the connection (its closure stops the work and drops the late answer) and by the server scope
    /// (shutdown stops and joins it). The answer is sent on the server context.
    template <typename R, typename... Args>
    CppHandler makeDeferredHandler(auto&& function, std::shared_ptr<inspect::FunctionRecord> record) {
        constexpr bool streamed = detail::is_stream<std::remove_cvref_t<R>>::value;
        // Naming the value type checks the contract at registration: one value at most, one kind of value completion.
        if constexpr (!streamed) {
            using DeferredValue [[maybe_unused]] = detail::deferred_value_t<R>;
        }
        const auto start = [this, record = std::move(record)](auto invoke, WebLink<Net, Policy>& link, msg::CallId callId, UI caller) {
            if constexpr (streamed) {
                std::weak_ptr<WebLink<Net, Policy>> to = findLink(caller.id(), deferredCallsOf(caller).second);
                this->startDeferred(
                    [this, invoke = std::move(invoke), to, callId]() mutable {
                        return runStream(invoke(), to, callId);
                    },
                    link,
                    callId,
                    caller,
                    record);
            } else
                this->startDeferred(std::move(invoke), link, callId, caller, record);
        };
        if constexpr (detail::takes_caller<UI, Args...>::value) {
            auto handler = registerDeferredHandler<Args...>(std::forward<decltype(function)>(function));
            return [start, handler](std::span<const std::byte> data, WebLink<Net, Policy>& link, msg::CallId callId, UI caller) mutable {
                start(
                    [&] {
                        return handler(data, caller);
                    },
                    link,
                    callId,
                    caller);
            };
        } else {
            auto handler = detail::makeDeferredHandler<Policy, Args...>(std::forward<decltype(function)>(function));
            return [start, handler](std::span<const std::byte> data, WebLink<Net, Policy>& link, msg::CallId callId, UI caller) mutable {
                start(
                    [&] {
                        return handler(data);
                    },
                    link,
                    callId,
                    caller);
            };
        }
    }

    template <typename Caller, typename... Args>
    auto registerDeferredHandler(auto&& function) {
        return detail::makeDeferredHandler<Policy, Args...>(detail::adaptCaller<Caller>(std::forward<decltype(function)>(function)));
    }

    /// The producer of a stream, whose return ends it as the answer of the call.
    template <typename T>
    ResultTask<void> runStream(Stream<T> stream, std::weak_ptr<WebLink<Net, Policy>> to, msg::CallId callId) {
        // The opening mark, an item of no value: it tells an empty stream from a callback that returns nothing.
        if (const auto link = to.lock(); link && callId != 0)
            link->sendFrame(detail::encodeStreamOpening<Net, Policy>(callId));
        const auto         window = stream.window;
        std::exception_ptr failure;
        try {
            co_await stream.produce(StreamWriter<T>{[this, to, callId, window](T value) {
                                                        return writeItem<T>(to, callId, std::move(value), window);
                                                    },
                                                    [this, to, callId](T value) {
                                                        return publishItem<T>(to, callId, std::move(value));
                                                    }});
        } catch (...) {
            failure = std::current_exception();
        }
        // A published value still held back leaves before the end or the failure of the call.
        if (const auto link = to.lock())
            link->releaseLatest(streamKey(callId));
        if (failure)
            std::rethrow_exception(failure);
    }

    [[nodiscard]] static std::string streamKey(msg::CallId callId) {
        return "webfront.stream." + std::to_string(callId);
    }

    template <typename T>
    ResultTask<void> writeItem(std::weak_ptr<WebLink<Net, Policy>> to, msg::CallId callId, T value, std::size_t window) {
        const auto token = co_await networking::ex::read_env(networking::ex::get_stop_token);
        if (token.stop_requested())
            co_await networking::ex::just_stopped();
        if (const auto link = to.lock(); link && callId != 0) {
            link->releaseLatest(streamKey(callId));  // a published value held back goes before this one
            link->sendFrame(detail::encodeStreamItem<Net, Policy>(callId, value));
        } else
            co_await networking::ex::just_stopped();  // nobody reads the stream any more
        co_await detail::WritesAtMost<WebLink<Net, Policy>>{to, window};
    }

    template <typename T>
    ResultTask<void> publishItem(std::weak_ptr<WebLink<Net, Policy>> to, msg::CallId callId, T value) {
        const auto token = co_await networking::ex::read_env(networking::ex::get_stop_token);
        if (token.stop_requested())
            co_await networking::ex::just_stopped();
        if (const auto link = to.lock(); link && callId != 0)
            link->sendLatest(std::make_shared<const websocket::Frame<Net>>(detail::encodeStreamItem<Net, Policy>(callId, value)), streamKey(callId), 1);
        else
            co_await networking::ex::just_stopped();
    }

    Task expireCall(std::weak_ptr<detail::PendingCalls<Policy>> calls, msg::CallId id, std::chrono::milliseconds delay) {
        co_await resumeAfter(delay);
        if (const auto pending = calls.lock())
            pending->expire(
                id,
                std::make_exception_ptr(detail::makeBridgeError(bridge_code::timeout, std::format("The call timed out after {} ms", delay.count()))));
    }

    /// Claims the call identifier, then calls the callback and hands the sender it returned to a task that answers when it
    /// completes. The claim comes first: a call refused as a duplicate, or on a closed connection, never runs the callback.
    template <typename Invoke>
    void startDeferred(Invoke invoke, WebLink<Net, Policy>& link, msg::CallId callId, UI caller, const std::shared_ptr<inspect::FunctionRecord>& record) {
        const auto [calls, generation] = deferredCallsOf(caller);
        const auto key                 = calls ? calls->reserve(callId) : 0;
        if (key == 0) {
            // The connection closed (nobody is left to answer), or a call with this identifier is still running: the common
            // reception drops such a call before it gets here, and this claim is the last guard.
            return;
        }
        // The call is counted now and timed until its answer: the measure goes with the task that answers.
        // It holds the record, not the registration: a space that releases the function meanwhile unlists it at once.
        inspect::CallMeasure                                   measure{record ? record->keep() : nullptr};
        std::optional<std::remove_cvref_t<decltype(invoke())>> sender;
        try {
            sender.emplace(invoke());
        } catch (const std::exception& error) {
            measure.failed(error.what());
            calls->finish(callId, key);
            if (callId != 0)
                link.sendFrame(detail::makeFailureFrame<Net, Policy>(callId, error));
            return;
        } catch (...) {
            measure.failed("Unknown C++ exception");
            calls->finish(callId, key);
            if (callId != 0)
                link.sendFrame(detail::makeFailureFrame<Net, Policy>(callId, std::runtime_error{"Unknown C++ exception"}));
            return;
        }
        const auto handle = spawn(respondLater(caller, generation, calls, callId, key, std::move(*sender), std::move(measure)));
        if (handle.stopRequested()) {
            // The server refused the task (it is shutting down): it never runs, so nothing would release the identifier.
            calls->finish(callId, key);
            return;
        }
        calls->attach(key, handle);
    }

    [[nodiscard]] bool callInFlight(WebLinkId id, WebLinkGeneration generation, msg::CallId callId) const {
        std::shared_ptr<detail::DeferredCalls> calls;
        {
            std::scoped_lock lock{linksMutex};
            const auto       found = webLinks.find(id);
            if (found == webLinks.end() || found->second.generation != generation)
                return false;
            calls = found->second.deferredCalls;
        }
        return calls->inFlight(callId);
    }

    std::pair<std::shared_ptr<detail::DeferredCalls>, WebLinkGeneration> deferredCallsOf(const UI& caller) const {
        std::scoped_lock lock{linksMutex};
        const auto       found = webLinks.find(caller.id());
        if (found == webLinks.end() || found->second.closed)
            return {nullptr, WebLinkGeneration{0}};
        return {found->second.deferredCalls, found->second.generation};
    }

    /// Awaits the sender of a deferred callback and sends its result, its failure, or `webfront.cancelled` when it
    /// completed stopped by something other than this call's own stop request. When that request was made (the
    /// connection closed, the application is stopping) nothing is sent: nobody is left to read it.
    template <typename Sender>
    Task respondLater(UI                                     caller,
                      WebLinkGeneration                      generation,
                      std::shared_ptr<detail::DeferredCalls> calls,
                      msg::CallId                            callId,
                      std::uint64_t                          key,
                      Sender                                 sender,
                      inspect::CallMeasure                   measure) {
        struct Finish {
            detail::DeferredCalls& calls;
            msg::CallId            callId;
            std::uint64_t          key;
            ~Finish() {
                calls.finish(callId, key);
            }
        } finish{*calls, callId, key};
        const auto                           token = co_await networking::ex::read_env(networking::ex::get_stop_token);
        std::optional<websocket::Frame<Net>> answer;
        try {
            auto stoppable = networking::ex::stopped_as_error(
                std::move(sender),
                std::make_exception_ptr(detail::makeBridgeError(bridge_code::cancelled, "The C++ callback was cancelled")));
            // One answer frame whether the sender completes with a value or without: the message is built where it completes.
            auto framed = networking::ex::then(std::move(stoppable), [callId](auto&&... values) -> websocket::Frame<Net> {
                if constexpr (sizeof...(values) == 0)
                    return detail::makeVoidFrame<Net, Policy>(callId);
                else
                    // A value that cannot be encoded throws here: the call then fails as its callback's exception would,
                    // and is counted so, as on the path of a callback that answers at once.
                    return detail::encodeValueFrame<Net, Policy>(callId, values...);
            });
            answer.emplace(co_await std::move(framed));
        } catch (const std::exception& error) {
            // A call stopped by its browser's disconnection or by the shutdown is a failure too: it gave no result.
            measure.failed(error.what());
            answer.emplace(detail::makeFailureFrame<Net, Policy>(callId, error));
        } catch (...) {
            measure.failed("Unknown C++ exception");
            answer.emplace(detail::makeFailureFrame<Net, Policy>(callId, std::runtime_error{"Unknown C++ exception"}));
        }
        measure = {};  // the call ends with its answer, not with this task
        if (token.stop_requested() || callId == 0)
            co_return;
        if (const auto link = findLink(caller.id(), generation))
            link->sendFrame(std::move(*answer));
    }

    template <typename R, typename Caller, typename... Args>
    CppHandler makeCallerHandler(auto&& function, std::shared_ptr<inspect::FunctionRecord> record) {
        auto adapted   = detail::adaptCaller<Caller>(std::forward<decltype(function)>(function));
        auto callable  = detail::makeCppFunctionHandler<Policy, R, Args...>(std::move(adapted));
        auto responder = detail::makeCppFunctionResponder<Net, Policy, R>(std::move(callable), std::move(record));
        return [responder](std::span<const std::byte> data, WebLink<Net, Policy>& link, msg::CallId callId, UI caller) mutable {
            responder(data, link, callId, caller);
        };
    }

    // Before the server: the routes' handlers use it, and the server drains them before it is destroyed.
    std::shared_ptr<ReadBinding>                    readBinding;
    http::Server<Net, Filesystem, Policy>           httpServer;
    http::RouteTable::Registration                  bindRoute;
    std::string                                     httpAddress;
    std::string                                     httpPort;
    std::filesystem::path                           httpDocRoot;
    ContentPolicy                                   contentPolicy;
    const std::shared_ptr<ClientGate>               clientGate;                             // null: no client is checked
    const std::vector<std::string>                  publicOrigins;                          // empty: the application declared no exposure
    WindowOptions                                   windowOptions;
    const std::string                               viewSecret  = detail::newViewSecret();  // this launch's proof of an embedded view
    const std::shared_ptr<ViewProofs>               hostedViews = std::make_shared<ViewProofs>();
    const std::shared_ptr<frontend::HostedPages>    hostedPages = std::make_shared<frontend::HostedPages>();
    mutable std::mutex                              windowSecretsMutex;
    std::map<std::string, std::string, std::less<>> windowSecrets;  // the proof of each secondary window, by its page
    const bool                                      trustLoopbackClients;
    const bool                                      ptyPagesAllowed;
    const std::chrono::milliseconds                 defaultCallTimeout;
    bool                                            developerEnvironment = false;
    mutable std::mutex                              watchRegistryMutex;
    std::shared_ptr<inspect::WatchRegistry>         watchRegistry;  // set once by enableInspectors(), read by watch() from any thread
    // What cppFunction registered (ADR-027, section 7); shared with the records' owners, which may outlive a registration.
    std::shared_ptr<inspect::FunctionRegistry> functionRegistry = std::make_shared<inspect::FunctionRegistry>();
    // The counters of the calls to JavaScript, empty until enableInspectors(); null in a distribution build. Never replaced.
    const std::shared_ptr<inspect::JsCallSource> jsCalls = inspect::introspection ? std::make_shared<inspect::JsCallSource>() : nullptr;
    std::atomic<bool>                            launched{false};     // start() was called
    std::atomic<std::thread::id>                 showThread{};        // the thread inside this application's Frontend::open(), if any
    std::atomic<std::uint64_t>                   showEpoch{0};        // odd while show() runs its frontend, changes at each entry and exit
    std::atomic<bool>                            showRunning{false};  // a show() of this application is in progress
    std::atomic<bool>                            shown{false};        // show() was called, whether or not its server still runs
    mutable std::mutex                           linksMutex;          // guards webLinks, read from any thread
    struct Connection {
        std::shared_ptr<WebLink<Net, Policy>> link;
        WebLinkGeneration                     generation;
        std::thread::id                       thread;
        bool                                  closed;
        enum class Stage { handshaking, starting, started };
        Stage                                   stage = Stage::handshaking;                                  // starting while its onUIStarted handlers run
        std::vector<detail::BroadcastCall<Net>> deferred;                                                    // sendToStartedLinks() calls while starting
        bool                                    viewAssociated = false;                                      // presented the launch secret of an embedded view
        std::uint64_t                           viewId         = 0;                                          // the hosted view whose proof it presented
        std::uint64_t                           viewProof      = 0;                                          // and which proof of that view
        std::shared_ptr<std::atomic<bool>>      open           = std::make_shared<std::atomic<bool>>(true);  // for ViewGrant
        bool                                    loopbackPeer   = false;  // peer address was the loopback (read only with trustLoopbackClients)
        std::shared_ptr<detail::DeferredCalls>  deferredCalls  = std::make_shared<detail::DeferredCalls>();  // calls a callback answers later
        std::shared_ptr<SpaceState>             space{};       // the space the page was loaded in; null outside the spaces
        std::string                             path{};        // the path of the upgrade, within the space (UI::path)
        std::string                             client{};      // the client its gate admitted (UI::pairedClient)
        std::string                             pageId{};      // what the page announced in its handshake (UI::pageId)
        std::optional<std::string>              windowPage{};  // the secondary window whose secret it presented (UI::windowPage)
    };
    /// Whether the connection is still the view of an embedded frontend: a hosted view loses it when its proof is revoked.
    [[nodiscard]] bool provenView(const Connection& connection) const {
        return connection.viewAssociated && (connection.viewId == 0 || hostedViews->active(connection.viewId, connection.viewProof));
    }
    std::map<WebLinkId, Connection> webLinks;
    WebLinkId                       idsCounter{0};
    /// What a DirectAccess reaches the server through, shared with every copy of it; emptied by the destructor.
    struct DirectGate {
        std::mutex                                                                     mutex;
        std::function<int()>                                                           connect;
        std::function<DirectAccess::Bridge(DirectAccess::Send, std::function<void()>)> bridge;
    };
    std::shared_ptr<DirectGate>                    directGate = std::make_shared<DirectGate>();
    std::shared_ptr<const DirectAccess>            directAccess;          // set when the view is direct (WebFrontConfig::directView)
    WebLinkGeneration                              generationCounter{0};  // guarded by linksMutex; the first connection is 1
    std::function<void(UI)>                        uiStartedHandler;
    std::shared_ptr<detail::UISubscribers<UI>>     uiSubscribers       = std::make_shared<detail::UISubscribers<UI>>();
    std::shared_ptr<detail::UISubscribers<UI>>     uiClosedSubscribers = std::make_shared<detail::UISubscribers<UI>>();
    std::map<std::string, CppHandler, std::less<>> cppFunctions;
    std::shared_ptr<SpaceRegistryType>             spaceRegistry = std::make_shared<SpaceRegistryType>();
    // Keyed by identifier alone: a document is closed and erased on its connection's closed event, before the link is
    // released and its identifier can be reused, so two connections never share an entry.
    std::map<WebLinkId, std::shared_ptr<dom::detail::State>> domDocuments;
    std::thread                                              serverThread;        // Background thread running the HTTP server
    std::atomic_flag                                         firstBrowserTraced;  // the startup trace names the first one only

private:
    static Task flushDomAfter(UI ui, std::shared_ptr<dom::detail::State> state) {
        co_await ui.resumeAfter(std::chrono::milliseconds(1));
        state->scheduled = false;
        if (!state->alive)
            co_return;
        try {
            state->flush();
        } catch (const std::exception& error) {
            state->reject(state->batchId, error.what());
        }
    }

    static Task releaseDomWaits(std::weak_ptr<dom::detail::State> weak) {
        if (auto state = weak.lock(); state && state->alive) {
            try {
                state->sweep();
            } catch (const std::exception& error) {
                state->reject(state->batchId, error.what());
            }
        }
        co_return;
    }

    bool domCall(const WebLinkEvent& event, WebLink<Net, Policy>& link) {
        if (event.text == "wfDom.ready") {
            auto handler = detail::makeCppFunctionHandler<Policy, void>([this, id = event.webLinkId, generation = generationOf(event.webLinkId)] {
                auto state = domState(id, generation);
                state->check();
                if (state->ready)
                    return;  // Retrying a lost readiness acknowledgement must not reset the document.
                state->ready = true;
                state->wake();
            });
            detail::makeCppFunctionResponder<Net, Policy, void>(std::move(handler))(event.data, link, event.callId);
            return true;
        }
        const auto found = domDocuments.find(event.webLinkId);
        if (found == domDocuments.end() || !found->second->ready)
            return false;  // Low-level batch users retain their own callbacks until explicit connection.
        auto state = found->second;
        if (event.text == "wfDom.event") {
            auto handler = detail::makeCppFunctionHandler<Policy, void, std::uint32_t, std::uint32_t, std::string>(
                [state](std::uint32_t node, std::uint32_t name, std::string value) {
                    if (state->alive)
                        state->event(node, name, std::move(value));
                });
            detail::makeCppFunctionResponder<Net, Policy, void>(std::move(handler))(event.data, link, event.callId);
        } else if (event.text == "wfDom.revoked") {
            auto handler = detail::makeCppFunctionHandler<Policy, void, std::string>([state](std::string name) {
                if (state->alive)
                    state->revoke(name);
            });
            detail::makeCppFunctionResponder<Net, Policy, void>(std::move(handler))(event.data, link, event.callId);
        } else if (event.text == "wfDom.rejected") {
            auto handler = detail::makeCppFunctionHandler<Policy, void, std::uint32_t, std::string>([state](std::uint32_t id, std::string reason) {
                if (state->alive)
                    state->reject(id, std::move(reason));
            });
            detail::makeCppFunctionResponder<Net, Policy, void>(std::move(handler))(event.data, link, event.callId);
        } else
            return false;
        return true;
    }

    // After the onUIStarted handlers: the sends deferred meanwhile run in order, those arriving while they run too,
    // and only then do new sends reach the browser directly.
    void finishStarting(WebLinkId id) noexcept {
        for (;;) {
            std::vector<detail::BroadcastCall<Net>> deferred;
            std::shared_ptr<WebLink<Net, Policy>>   link;
            {
                std::scoped_lock lock{linksMutex};
                const auto       found = webLinks.find(id);
                if (found == webLinks.end())
                    return;
                if (found->second.deferred.empty() || found->second.closed) {
                    found->second.deferred.clear();
                    found->second.stage = Connection::Stage::started;
                    return;
                }
                deferred.swap(found->second.deferred);
                link = found->second.link;
            }
            for (const auto& call : deferred) {
                try {
                    call.sendTo(*link);
                } catch (const std::exception& error) {
                    log::error("A broadcast to a starting browser failed: {}", error.what());
                }
            }
        }
    }

    /// The secondary window whose secret `presented` is. Every secret is compared, each in constant time.
    [[nodiscard]] std::optional<std::string> secondaryWindowOf(std::string_view presented) const {
        std::scoped_lock           lock{windowSecretsMutex};
        std::optional<std::string> window;
        for (const auto& [page, secret] : windowSecrets)
            if (detail::viewSecretMatches(secret, presented))
                window = page;
        return window;
    }

    void onEvent(WebLinkEvent event) {
        switch (event.code) {
            case WebLinkEvent::Code::linked: {
                std::optional<WebLinkGeneration> bindKey;
                bool                             local = false;
                std::function<bool()>            stillLocal;  // a hosted view stops being local with its proof
                std::shared_ptr<SpaceState>      space;
                {
                    std::scoped_lock lock{linksMutex};
                    if (auto found = webLinks.find(event.webLinkId); found != webLinks.end()) {
                        found->second.stage  = Connection::Stage::starting;
                        found->second.pageId = event.page;
                        space                = found->second.space;
                        // Raised once, never lowered: the secret is judged at the single handshake WebLink dispatches.
                        const auto hosted       = hostedViews->match(event.text);
                        found->second.viewId    = hosted.view;
                        found->second.viewProof = hosted.proof;
                        if (hosted.view != 0)
                            stillLocal = [proofs = hostedViews, hosted] {
                                return proofs->active(hosted.view, hosted.proof);
                            };
                        if (auto window = secondaryWindowOf(event.text)) {
                            found->second.windowPage     = std::move(window);
                            found->second.viewAssociated = true;
                        }
                        found->second.viewAssociated = found->second.viewAssociated || found->second.viewId != 0
                                                       || detail::viewSecretMatches(viewSecret, event.text);
                        bindKey                      = found->second.generation;
                        local                        = found->second.viewAssociated;  // the only local transport (ADR-020, rule 3)
                    }
                }
                // Even when a handler throws: the browser must not keep collecting deferred sends.
                struct Started {
                    BasicWF*  app;
                    WebLinkId id;
                    ~Started() {
                        app->finishStarting(id);
                    }
                } started{this, event.webLinkId};
                const auto ui = uiOf(event.webLinkId);
                if (!firstBrowserTraced.test_and_set())
                    frontend::detail::traceStartup("first browser connected");
                if (bindKey) {
                    // The page swaps this one-time secret for the cookie that binds its reads to its browser client.
                    try {
                        ui.jsFunction("wfBind.exchange")(readBinding->open(*bindKey, local, std::move(stillLocal)));
                    } catch (const std::exception& error) {
                        log::error("The read binding could not be offered to a browser: {}", error.what());
                    }
                }
                if (uiStartedHandler)
                    uiStartedHandler(ui);
                uiSubscribers->notify(ui);
                if (space && space->alive) {
                    if (const auto handler = space->onStarted())
                        (*handler)(ui);  // the handler that was set, not a copy: its state persists
                    // A handler may destroy the space: the space's handlers that follow it are then not called.
                    space->started->notifyWhile(ui, [&space] {
                        return space->alive.load();
                    });
                }
                break;
            }
            case WebLinkEvent::Code::closed: {
                // Shutdown cancels the connections' writes, which then fail and report a closure: not a disconnection.
                if (httpServer.taskScope().stopRequested())
                    break;
                std::optional<WebLinkGeneration>       closedGeneration;
                std::shared_ptr<detail::DeferredCalls> stoppedCalls;
                std::shared_ptr<SpaceState>            space;
                bool                                   spaceEmptied = false;
                {
                    std::scoped_lock lock{linksMutex};
                    if (auto found = webLinks.find(event.webLinkId); found != webLinks.end()) {
                        space = found->second.space;
                        if (space && !found->second.closed)
                            spaceEmptied = --space->pages == 0 && space->alive;
                        found->second.closed = true;
                        found->second.open->store(false);
                        found->second.deferred.clear();
                        closedGeneration = found->second.generation;
                        stoppedCalls     = found->second.deferredCalls;
                    }
                }
                // The calls a callback has not answered are stopped and their late answers dropped, outside the lock: a
                // stop callback runs on this thread.
                if (stoppedCalls)
                    stoppedCalls->close();
                // Outside linksMutex: dropping the grants destroys their contexts, whose destructors may use the application.
                if (closedGeneration)
                    readBinding->close(*closedGeneration);  // its read URLs stop working at once
                if (closedGeneration)
                    forgetInspectorSession(*closedGeneration);
                if (auto found = domDocuments.find(event.webLinkId); found != domDocuments.end()) {
                    found->second->close();
                    domDocuments.erase(found);
                }
                const auto ui = uiOf(event.webLinkId);
                if (space)
                    space->closed->notifyWhile(ui, [&space] {
                        return space->alive.load();
                    });
                uiClosedSubscribers->notify(ui);
                if (spaceEmptied && space->alive) {
                    // The handler may destroy the space: it runs on a copy, and the state is kept by `space`.
                    if (const auto handler = space->onLastClosed())
                        (*handler)();
                }
                // The link is running this handler: it is released afterwards, by a task on the server context.
                // During shutdown the task is refused and the link goes with the application.
                static_cast<void>(httpServer.startTask(releaseLink(event.webLinkId)));
                break;
            }
            case WebLinkEvent::Code::cppFunctionCancelled: {
                std::shared_ptr<detail::DeferredCalls> calls;
                {
                    std::scoped_lock lock{linksMutex};
                    if (const auto found = webLinks.find(event.webLinkId); found != webLinks.end() && !found->second.closed)
                        calls = found->second.deferredCalls;
                }
                if (calls)
                    calls->stop(event.callId);
                break;
            }
            case WebLinkEvent::Code::cppFunctionCalled: {
                // Links are registered before they read, and released after their closure: the caller is registered.
                std::shared_ptr<WebLink<Net, Policy>> link;
                WebLinkGeneration                     generation{0};
                std::shared_ptr<SpaceState>           space;
                {
                    std::scoped_lock lock{linksMutex};
                    const auto       found = webLinks.find(event.webLinkId);
                    // A page of a destroyed space is closed before its link is released: its calls reach nothing.
                    if (found == webLinks.end() || found->second.closed)
                        break;
                    link       = found->second.link;
                    generation = found->second.generation;
                    space      = found->second.space;
                }
                // A browser that reuses the identifier of a call a callback has not answered yet breaks the protocol (its own
                // calls never do). Whatever the function, no second call and no answer with that identifier: an answer could
                // settle the first call's Promise, and the first call's own answer a later call that reuses the identifier.
                if (callInFlight(event.webLinkId, generation, event.callId)) {
                    log::error("Ignoring a call to '{}' that reuses the identifier {} of a call still running", event.text, event.callId);
                    break;
                }
                if constexpr (requires(typename Net::Acceptor& acceptor) { Net::ResumeAfter(acceptor, std::chrono::milliseconds(1)); }) {
                    if (domCall(event, *link))
                        break;
                } else if (event.text == "wfDom.ready") {
                    link->sendError(event.callId, "DOM API requires Net::ResumeAfter");
                    break;
                }
                // The space's own functions first, then the application's, which every space sees.
                if (const auto own = space ? space->function(event.text) : nullptr)
                    (*own)(event.data, *link, event.callId, UI{*this, event.webLinkId, generation});
                else if (auto function = cppFunctions.find(event.text); function != cppFunctions.end())
                    function->second(event.data, *link, event.callId, UI{*this, event.webLinkId, generation});
                else
                    detail::rejectWithBridgeCode<Net, Policy>(*link, event.callId, bridge_code::notFound, "C++ function '" + event.text + "' was not found");
                break;
            }
        }
    }
};

template <typename NetProvider, typename Filesystem, frontend::FrontendType Frontend, http::BuffersPolicyType Policy = http::DefaultBuffersPolicy>
using BasicWFWithFrontend = BasicWF<NetProvider, Filesystem, Policy, Frontend>;

using WebFront = BasicWF<NetProvider, fs::DefaultFS>;
template <frontend::FrontendType Frontend, http::BuffersPolicyType Policy = http::DefaultBuffersPolicy>
using WebFrontWithFrontend = BasicWF<NetProvider, fs::DefaultFS, Policy, Frontend>;
using UI                   = WebFront::UI;

#ifdef WEBFRONT_EMBED_CEF
inline constexpr bool cefAvailable = true;
#else
inline constexpr bool cefAvailable = false;
#endif

/**
 * @brief True when at least one embedded engine is compiled in: the platform's native web view (WEBFRONT_EMBED_WEBKITGTK,
 * WEBFRONT_EMBED_WEBVIEW2 or WEBFRONT_EMBED_WKWEBVIEW) or CEF (WEBFRONT_EMBED_CEF). Always defined, so applications need no
 * preprocessor test. Like frontend::nativeWebViewAvailable, it says nothing about the session (a missing display still fails at
 * run time).
 */
inline constexpr bool embeddedFrontendAvailable = frontend::nativeWebViewAvailable || cefAvailable;

namespace detail {
/// Stands in where no engine is compiled in: constructing the application throws std::runtime_error.
struct NoEmbeddedFrontend {
    static constexpr frontend::Action action{frontend::Action::closeServerAfterOpen};

    static void initialize() {
        throw std::runtime_error("no embedded web view engine in this build: configure with -DWEBFRONT_EMBED_WEBKITGTK=ON (Linux), "
                                 "-DWEBFRONT_EMBED_WEBVIEW2=ON (Windows), -DWEBFRONT_EMBED_WKWEBVIEW=ON (macOS) or -DWEBFRONT_EMBED_CEF=ON");
    }
    static void open(std::string_view, std::string_view) {
        initialize();
    }
};

using NativeOrAbsentFrontend = std::conditional_t<frontend::nativeWebViewAvailable, frontend::NativeWebViewFrontend, NoEmbeddedFrontend>;
// The native web view wins when both exist; CEF is the engine of a build that has no native one.
using EmbeddedFrontendType = std::conditional_t<frontend::nativeWebViewAvailable || !cefAvailable, NativeOrAbsentFrontend, frontend::CEFFrontend>;
}  // namespace detail

/**
 * @brief The application type with the embedded web view window. Always defined: without an engine in the build, constructing it
 * throws std::runtime_error, so falling back to the system browser is an ordinary try/catch. With
 * WebFrontConfig::deferFrontend, initializeFrontend() or show() throws instead, and the same object can serve with run(): the
 * program instantiates this application type only.
 */
using EmbeddedWebFront = WebFrontWithFrontend<detail::EmbeddedFrontendType>;

}  // namespace webfront

// Optional templates instantiate only when the developer/native facade is selected.
#include "DeveloperApp.hpp"
// Spaces use the callable traits above; BasicWF only names BasicSpace.
#include "Space.hpp"
// bridgeUI() and bridgeFunctions(), for the units that include only Bridge.hpp.
#include "BridgeHost.hpp"
