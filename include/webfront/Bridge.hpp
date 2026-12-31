// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — core
// Role: The light header of a unit that only registers C++ functions and calls JavaScript ones: BridgeUI and BridgeFunctions (ADR-029).
// Thread: worker-safe | Alloc: unrestricted
// LLM: public API; never include the server, the networking, stdexec or WebFront.hpp here, it is what the header avoids

#pragma once

#include "BridgeError.hpp"
#include "Callers.hpp"
#include "details/CppFunction.hpp"
#include "details/TypescriptNames.hpp"
#include "http/BuffersPolicy.hpp"
#include "mcp/Tools.hpp"
#include "weblink/Messages.hpp"
#include "weblink/PendingCalls.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace webfront {

namespace detail {

/// One browser, seen without the application type. Implemented where the application is instantiated (BridgeHost.hpp).
/// A `message` is a whole bridge message, header first; the implementation writes the call identifier into its header.
class BridgeTarget {
public:
    BridgeTarget()                               = default;
    BridgeTarget(const BridgeTarget&)            = delete;
    BridgeTarget& operator=(const BridgeTarget&) = delete;
    virtual ~BridgeTarget()                      = default;

    /// A call that ignores its result: dropped when the browser is gone.
    virtual void send(std::string_view name, std::span<const std::byte> message) const = 0;
    /// A call with a result. `complete` receives the whole return message and says whether it could be decoded as what the
    /// caller expects; `reject` is told the failure. One of the two is called, possibly before call() returns.
    virtual void call(std::string_view                                name,
                      std::vector<std::byte>                          message,
                      std::function<bool(std::span<const std::byte>)> complete,
                      std::function<void(std::exception_ptr)>         reject,
                      std::chrono::milliseconds                       delay) const = 0;

    [[nodiscard]] virtual std::chrono::milliseconds callTimeout() const                                   = 0;
    virtual void                                    checkCallDelay(std::chrono::milliseconds delay) const = 0;
    [[nodiscard]] virtual std::size_t               id() const                                            = 0;
    [[nodiscard]] virtual bool                      isEmbeddedView() const                                = 0;
    [[nodiscard]] virtual bool                      isLocalClient() const                                 = 0;
    [[nodiscard]] virtual std::string               spacePath() const                                     = 0;
    [[nodiscard]] virtual std::size_t               pendingWrites() const                                 = 0;
};

/// A bridge message being encoded. As with a websocket frame, the encoder lends its buffers, some before it has written
/// them: finish() copies them, while the encoding object and the encoded values still live.
struct MessageBytes {
    std::vector<std::span<const std::byte>> buffers;

    void addBuffer(std::span<const std::byte> buffer) {
        buffers.push_back(buffer);
    }
    /// The whole message, header first.
    template <typename Message>
    [[nodiscard]] std::vector<std::byte> finish(const Message& message) const {
        std::vector<std::byte> bytes(message.header().begin(), message.header().end());
        for (const auto buffer : buffers)
            bytes.insert(bytes.end(), buffer.begin(), buffer.end());
        return bytes;
    }
};

/// What a callback answered: the return message, and the failure's text when it is one (for the inspectors' count).
struct BridgeAnswer {
    std::vector<std::byte>     message;
    std::optional<std::string> failure;
};

/// What cppFunction registered through BridgeFunctions, for the application's unit to add.
struct BridgeRegistration {
    std::string          name{};
    std::source_location location{};
    callers::Requirement requirement{};
    bool                 takesCaller = false;

    // The TypeScript of the signature, empty in a distribution build.
    std::vector<std::string>                   parameters{};          // without the calling browser
    std::string                                result{};
    std::vector<std::string>                   declaredParameters{};  // as wf bindings writes them (bitsets named)
    std::string                                declaredResult{};
    std::vector<inspect::StructureDeclaration> structures{};

    std::function<BridgeAnswer(std::span<const std::byte> data, std::shared_ptr<const BridgeTarget> caller)> invoke{};
    std::optional<mcp::detail::Tool> tool{};  // the function as a tool of the application's MCP, when it is exposed
};

class BridgeRegistrar {
public:
    BridgeRegistrar()                                  = default;
    BridgeRegistrar(const BridgeRegistrar&)            = delete;
    BridgeRegistrar& operator=(const BridgeRegistrar&) = delete;
    virtual ~BridgeRegistrar()                         = default;
    virtual bool add(BridgeRegistration registration)  = 0;
};

/// A callback that answers later returns a sender, a coroutine or a stream: those need the whole application header.
template <typename R>
concept answers_later = requires { typename R::sender_concept; } || requires { typename R::promise_type; } || requires(R r) {
    r.produce;
    r.window;
};

}  // namespace detail

template <typename Policy, typename Result>
class BasicBridgeJsFunction;

/**
 * @brief One connected browser, without the type of the application: what a unit that includes only this header calls.
 *
 * Made from the application's UI with `webfront::bridgeUI(ui)` (declared by WebFront.hpp), or received by a function
 * registered through BridgeFunctions that takes it as its first parameter. Copies refer to the same connection, with the
 * guarantees of UI: once the connection is gone, calls are dropped and typed calls fail. It must not outlive its application.
 */
template <typename Policy = http::DefaultBuffersPolicy>
class BasicBridgeUI {
public:
    explicit BasicBridgeUI(std::shared_ptr<const detail::BridgeTarget> browser) : target(std::move(browser)) { }

    /// As UI::jsFunction: fire-and-forget.
    [[nodiscard]] auto jsFunction(std::string_view functionName) const {
        return BasicBridgeJsFunction<Policy, void*>{std::string(functionName), target};
    }
    /// As UI::jsFunction<R>: the call returns a std::future<R>.
    template <typename R>
    [[nodiscard]] auto jsFunction(std::string_view functionName) const {
        return BasicBridgeJsFunction<Policy, R>{std::string(functionName), target};
    }

    /// UI::id()
    [[nodiscard]] std::size_t id() const {
        return target->id();
    }
    /// UI::isEmbeddedView()
    [[nodiscard]] bool isEmbeddedView() const {
        return target->isEmbeddedView();
    }
    /// UI::isLocalClient()
    [[nodiscard]] bool isLocalClient() const {
        return target->isLocalClient();
    }
    /// UI::spacePath()
    [[nodiscard]] std::string spacePath() const {
        return target->spacePath();
    }
    /// UI::pendingWrites()
    [[nodiscard]] std::size_t pendingWrites() const {
        return target->pendingWrites();
    }

private:
    std::shared_ptr<const detail::BridgeTarget> target;
};

/// The callable of BasicBridgeUI::jsFunction. `Result` is `void*` for the untyped form, which ignores the result.
template <typename Policy, typename Result>
class BasicBridgeJsFunction {
    static constexpr bool ignored = std::is_same_v<Result, void*>;

public:
    BasicBridgeJsFunction(std::string functionName, std::shared_ptr<const detail::BridgeTarget> browser)
        : name(std::move(functionName)), target(std::move(browser)), delay(target->callTimeout()) { }

    /// As JsFunction::timeout.
    [[nodiscard]] BasicBridgeJsFunction timeout(std::chrono::milliseconds limit) const {
        static_assert(!ignored, "A call that ignores its result has no delay: use jsFunction<R>");
        target->checkCallDelay(limit);
        auto bounded  = *this;
        bounded.delay = limit;
        return bounded;
    }

    auto operator()(auto&&... arguments) const {
        msg::FunctionCall<Policy> command;
        detail::MessageBytes      frame;
        command.encodeParameter(name, frame);
        (command.encodeParameter(std::forward<decltype(arguments)>(arguments), frame), ...);
        command.setParametersCount(static_cast<std::uint8_t>(1 + sizeof...(arguments)));
        auto message = frame.finish(command);

        if constexpr (ignored)
            target->send(name, message);
        else {
            auto promise = std::make_shared<std::promise<Result>>();
            auto future  = promise->get_future();
            target->call(
                name,
                std::move(message),
                [promise](std::span<const std::byte> returned) {
                    try {
                        const auto& answer = *msg::FunctionReturn<Policy>::castFromRawData(returned);
                        if constexpr (std::is_void_v<Result>) {
                            detail::decodeReturn<void>(answer);
                            promise->set_value();
                        } else
                            promise->set_value(detail::decodeReturn<Result>(answer));
                        return true;
                    } catch (...) {
                        promise->set_exception(std::current_exception());
                        return false;
                    }
                },
                [promise](std::exception_ptr failure) {
                    promise->set_exception(std::move(failure));
                },
                delay);
            return future;
        }
    }

private:
    std::string                                 name;
    std::shared_ptr<const detail::BridgeTarget> target;
    std::chrono::milliseconds                   delay;
};

/**
 * @brief Where a unit that includes only this header registers the C++ functions the page calls.
 *
 * Made by the unit that instantiates the application, with `webfront::bridgeFunctions(app)` or, for the functions of one
 * space (BasicWF::spaces), `webfront::bridgeFunctions(space)`. The functions are those of the application or of the space, as
 * if registered with its `cppFunction`. It must not outlive that application or that space.
 *
 * A callback answers at once. One that answers later (a sender, a coroutine, a webfront::Stream) is registered with
 * `cppFunction` in the unit that instantiates the application, where it may run a plain function of the light unit: see "Work
 * of a light unit that answers later" in docs/ASYNC_EXECUTION.md (ADR-029).
 */
template <typename Policy = http::DefaultBuffersPolicy>
class BasicBridgeFunctions {
public:
    using UI = BasicBridgeUI<Policy>;

    explicit BasicBridgeFunctions(std::shared_ptr<detail::BridgeRegistrar> application) : registrar(std::move(application)) { }

    /// As BasicWF::cppFunction<R, Args...>. A first parameter of type UI receives the calling browser.
    template <typename R, typename... Args>
    bool cppFunction(std::string functionName, auto&& function, std::source_location location = std::source_location::current()) {
        return add<R, Args...>(std::move(functionName), std::forward<decltype(function)>(function), location, {});
    }
    template <typename R, typename... Args>
    bool
    cppFunction(std::string functionName, auto&& function, callers::Requirement requirement, std::source_location location = std::source_location::current()) {
        return add<R, Args...>(std::move(functionName), std::forward<decltype(function)>(function), location, std::move(requirement));
    }
    /// The signature deduced from the callable, as BasicWF::cppFunction does.
    template <typename Function>
    bool cppFunction(std::string functionName, Function&& function, std::source_location location = std::source_location::current()) {
        return deduce(std::move(functionName), std::forward<Function>(function), location, {});
    }
    template <typename Function>
    bool cppFunction(std::string          functionName,
                     Function&&           function,
                     callers::Requirement requirement,
                     std::source_location location = std::source_location::current()) {
        return deduce(std::move(functionName), std::forward<Function>(function), location, std::move(requirement));
    }

    /// As BasicWF::cppFunction with an mcp::expose: the function is also a tool of the application's MCP, and takes only
    /// business arguments. That MCP exposes no function of a space: for one, throws std::logic_error.
    template <typename Function>
    bool cppFunction(std::string          functionName,
                     Function&&           function,
                     callers::Requirement requirement,
                     mcp::expose          exposed,
                     std::source_location location = std::source_location::current()) {
        using Callable = std::decay_t<Function>;
        static_assert(detail::has_callable_traits<Callable>,
                      "webfront::BridgeFunctions::cppFunction: a function exposed to MCP has one concrete signature (no generic lambda)");
        using Traits = detail::callable_traits<Callable>;
        return [&]<typename... Args>(std::type_identity<std::tuple<Args...>>) {
            using R = typename Traits::Return;
            static_assert((!std::same_as<Args, UI> && ...) && (!std::same_as<Args, mcp::Call> && ...),
                          "A function shared with MCP takes only business arguments: neither UI nor mcp::Call. Register two "
                          "adapters, one for the page and app.mcpTool for MCP, that call the same operation");
            auto shared = std::make_shared<Callable>(std::forward<Function>(function));
            auto tool   = mcp::detail::makeTool<false, R, Args...>(functionName, std::move(exposed), shared);
            return add<R, Args...>(
                std::move(functionName),
                [shared](Args... arguments) -> R {
                    return std::invoke(*shared, std::move(arguments)...);
                },
                location,
                std::move(requirement),
                std::move(tool));
        }(std::type_identity<typename Traits::DecayedArgs>{});
    }

private:
    std::shared_ptr<detail::BridgeRegistrar> registrar;

    template <typename Function>
    bool deduce(std::string name, Function&& function, const std::source_location& location, callers::Requirement requirement) {
        using Callable = std::decay_t<Function>;
        static_assert(detail::has_callable_traits<Callable>,
                      "webfront::BridgeFunctions::cppFunction: could not deduce this callable's signature. Give it explicitly: "
                      "cppFunction<ReturnType, ArgTypes...>(name, callable).");
        if constexpr (detail::has_callable_traits<Callable>) {
            using Traits = detail::callable_traits<Callable>;
            using Args   = typename detail::caller_aware_args<UI, typename Traits::RawArgs, typename Traits::DecayedArgs>::type;
            return [&]<typename... A>(std::type_identity<std::tuple<A...>>) {
                return add<typename Traits::Return, A...>(std::move(name), std::forward<Function>(function), location, std::move(requirement));
            }(std::type_identity<Args>{});
        } else
            return false;
    }

    template <typename R, typename... Args>
    bool
    add(std::string name, auto&& function, const std::source_location& location, callers::Requirement requirement, std::optional<mcp::detail::Tool> tool = {}) {
        static_assert(!detail::answers_later<std::remove_cvref_t<R>>,
                      "webfront::BridgeFunctions registers callbacks that answer at once: register a sender, a coroutine or a stream "
                      "with cppFunction, on the application or the space, in a unit that includes WebFront.hpp");
        detail::BridgeRegistration registration{.name = std::move(name), .location = location, .requirement = std::move(requirement)};
        registration.tool = std::move(tool);
        if constexpr (detail::takes_caller<UI, Args...>::value) {
            registration.takesCaller = true;
            [&]<typename Caller, typename... Rest>(std::type_identity<std::tuple<Caller, Rest...>>) {
                describe<R, Rest...>(registration);
                bind<R, Rest...>(registration, detail::adaptCaller<Caller>(std::forward<decltype(function)>(function)), std::true_type{});
            }(std::type_identity<std::tuple<Args...>>{});
        } else {
            describe<R, Args...>(registration);
            bind<R, Args...>(registration, std::forward<decltype(function)>(function), std::false_type{});
        }
        return registrar->add(std::move(registration));
    }

    template <typename R, typename... Parameters>
    static void describe([[maybe_unused]] detail::BridgeRegistration& registration) {  // unused in a distribution build
        if constexpr (inspect::introspection) {
            registration.parameters = {inspect::typescriptType<Parameters>()...};
            registration.result     = inspect::typescriptType<R>();
            // The declarations of the page name bitsets apart from containers of bytes.
            const inspect::BitsetNaming naming;
            registration.declaredParameters = {inspect::typescriptType<Parameters>()...};
            registration.declaredResult     = inspect::typescriptType<R>();
            (inspect::detail::declareStructures<Parameters>(registration.structures), ...);
            inspect::detail::declareStructures<R>(registration.structures);
        }
    }

    template <typename R, typename... Parameters, typename Function, bool Caller>
    static void bind(detail::BridgeRegistration& registration, Function&& function, std::bool_constant<Caller>) {
        auto decoded        = detail::makeCppFunctionHandler<Policy, R, std::decay_t<Parameters>...>(std::forward<Function>(function));
        registration.invoke = [decoded = std::move(decoded)](std::span<const std::byte>                                   data,
                                                             [[maybe_unused]] std::shared_ptr<const detail::BridgeTarget> caller) mutable {
            // A failure may come from the callback or from encoding its value, which can leave a message partly encoded:
            // a failure is sent in a fresh one.
            try {
                msg::FunctionReturn<Policy> result;
                detail::MessageBytes        frame;
                const auto                  call = [&]() -> R {
                    if constexpr (Caller) {
                        UI browser{std::move(caller)};
                        return decoded(data, browser);
                    } else
                        return decoded(data);
                };
                if constexpr (std::is_void_v<R>) {
                    call();
                    return detail::BridgeAnswer{frame.finish(result), std::nullopt};
                } else {
                    auto value = call();  // lives until finish(): the frame borrows from it
                    result.encodeParameter(value, frame);
                    return detail::BridgeAnswer{frame.finish(result), std::nullopt};
                }
            } catch (const std::exception& error) {
                return failureOf(error);
            } catch (...) {
                return failureOf(std::runtime_error{"Unknown C++ exception"});
            }
        };
    }

    static detail::BridgeAnswer failureOf(const std::exception& error) {
        msg::FunctionReturn<Policy> result;
        detail::MessageBytes        frame;
        result.encodeParameter(error, frame);
        return {frame.finish(result), std::string(error.what())};
    }
};

using BridgeUI        = BasicBridgeUI<>;
using BridgeFunctions = BasicBridgeFunctions<>;

}  // namespace webfront
