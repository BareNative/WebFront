// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — core
// Role: Signature deduction of a callback given to cppFunction, and the decoding of its arguments.
// Thread: worker-safe | Alloc: unrestricted
// LLM: internal; shared by WebFront.hpp and the light Bridge.hpp, keep it free of the server and the senders

#pragma once

#include "../BridgeError.hpp"
#include "../http/BuffersPolicy.hpp"
#include "../weblink/Messages.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace webfront::detail {

/// Decodes Args from the call data and invokes the callable with them, preceded by 'caller' (the
/// calling UI, for callables that take it as their first parameter, or nothing).
template <http::BuffersPolicyType Policy, typename R, typename... Args, typename Function>
auto makeCppFunctionHandler(Function&& function) {
    using StoredFunction = std::decay_t<Function>;
    auto callable        = std::make_shared<StoredFunction>(std::forward<Function>(function));

    return [callable = std::move(callable)](std::span<const std::byte> data, auto&&... caller) -> R {
        std::tuple<Args...> parameters;
        auto                deserializeAndCall = [&]<std::size_t... Is>(std::tuple<Args...>& tuple, std::index_sequence<Is...>) -> R {
            // Arguments that cannot be decoded as the callback declared them reject with the `webfront.malformed` code.
            try {
                (msg::FunctionCall<Policy>::decodeParameter(std::get<Is>(tuple), data), ...);
                if (!data.empty())
                    throw std::runtime_error("Function call contains trailing parameter data");
            } catch (const std::exception& error) {
                throw detail::makeBridgeError(bridge_code::malformed, error.what());
            }
            if constexpr (std::is_void_v<R>) {
                std::invoke(*callable, caller..., std::get<Is>(tuple)...);
                return;
            } else
                return std::invoke(*callable, caller..., std::get<Is>(tuple)...);
        };

        return deserializeAndCall(parameters, std::index_sequence_for<Args...>());
    };
}

// --- Callable signature inference for cppFunction(name, callable), without explicit <R, Args...> ---

// Primary template intentionally has no Return/DecayedArgs members: has_callable_traits below
// treats their absence as "inference unsupported", so unmatched T (generic lambdas, functors with
// an overloaded or templated operator(), non-callables) fail detection instead of a specialization.
template <typename T>
struct callable_traits_impl { };

template <typename R, typename... Args>
struct callable_traits_impl<R (*)(Args...)> {
    using Return      = R;
    using DecayedArgs = std::tuple<std::decay_t<Args>...>;
    using RawArgs     = std::tuple<Args...>;
};
template <typename R, typename... Args>
struct callable_traits_impl<R (*)(Args...) noexcept> : callable_traits_impl<R (*)(Args...)> { };

template <typename R, typename... Args>
struct callable_traits_impl<std::function<R(Args...)>> {
    using Return      = R;
    using DecayedArgs = std::tuple<std::decay_t<Args>...>;
    using RawArgs     = std::tuple<Args...>;
};

template <typename C, typename R, typename... Args>
struct callable_traits_impl<R (C::*)(Args...)> {
    using Return      = R;
    using DecayedArgs = std::tuple<std::decay_t<Args>...>;
    using RawArgs     = std::tuple<Args...>;
};
template <typename C, typename R, typename... Args>
struct callable_traits_impl<R (C::*)(Args...) const> : callable_traits_impl<R (C::*)(Args...)> { };
template <typename C, typename R, typename... Args>
struct callable_traits_impl<R (C::*)(Args...) noexcept> : callable_traits_impl<R (C::*)(Args...)> { };
template <typename C, typename R, typename... Args>
struct callable_traits_impl<R (C::*)(Args...) const noexcept> : callable_traits_impl<R (C::*)(Args...)> { };

// A generic lambda or a functor with an overloaded operator() has no single &T::operator() (taking
// its address, or picking an overload, is ill-formed without explicit template arguments), so this
// correctly evaluates to false for exactly the callables that need explicit cppFunction<R, Args...>.
template <typename T, typename = void>
struct has_call_operator : std::false_type { };
template <typename T>
struct has_call_operator<T, std::void_t<decltype(&T::operator())>> : std::true_type { };

// Function pointers and std::function have no operator() member, so their traits apply directly;
// lambdas/functors route through their (single, non-overloaded, non-template) operator() member.
template <typename T, bool = has_call_operator<T>::value>
struct callable_traits : callable_traits_impl<T> { };
template <typename T>
struct callable_traits<T, true> : callable_traits_impl<decltype(&T::operator())> { };

template <typename T, typename = void>
struct has_callable_traits_impl : std::false_type { };
template <typename T>
struct has_callable_traits_impl<T, std::void_t<typename callable_traits<T>::Return, typename callable_traits<T>::DecayedArgs>> : std::true_type { };

template <typename T>
concept has_callable_traits = has_callable_traits_impl<T>::value;

/// Passes the calling UI, received as an lvalue, as the callable's declared first parameter type
/// Caller (UI, const UI&, UI& or UI&&), followed by the decoded parameters.
template <typename Caller, typename Function>
auto adaptCaller(Function&& function) {
    return [function = std::forward<Function>(function)](auto& caller, auto&&... args) mutable -> decltype(auto) {
        return std::invoke(function, static_cast<Caller>(caller), std::forward<decltype(args)>(args)...);
    };
}

/// True when a callable's first parameter is the application's UI: the calling browser is then
/// passed to it instead of being read from the call data.
template <typename UI, typename... Args>
struct takes_caller : std::false_type { };
template <typename UI, typename First, typename... Rest>
struct takes_caller<UI, First, Rest...> : std::is_same<std::remove_cvref_t<First>, UI> { };

/// The deduced parameters to register: the decayed ones, except a caller UI, which keeps its declared
/// type so that adaptCaller can pass it as a mutable or rvalue reference.
template <typename UI, typename RawArgs, typename DecayedArgs>
struct caller_aware_args {
    using type = DecayedArgs;
};
template <typename UI, typename RawFirst, typename... RawRest, typename DecayedFirst, typename... DecayedRest>
struct caller_aware_args<UI, std::tuple<RawFirst, RawRest...>, std::tuple<DecayedFirst, DecayedRest...>> {
    using type = std::conditional_t<std::is_same_v<DecayedFirst, UI>, std::tuple<RawFirst, DecayedRest...>, std::tuple<DecayedFirst, DecayedRest...>>;
};

}  // namespace webfront::detail
