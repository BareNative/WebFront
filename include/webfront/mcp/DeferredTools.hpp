// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — mcp
// Role: Tools that answer later: a function returning a ResultTask, run with the stop token of its call (ADR-030 section 7).
// Thread: bridge-io | Alloc: unrestricted
// LLM: arguments and mcp::Call live in the coroutine frame until the function's task completes

#pragma once

#include "../Task.hpp"
#include "Tools.hpp"

#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace webfront::mcp::detail {

struct DeferredTool {
    /// Receives the result of a call, or its failure when the result is null.
    using Done = std::function<void(values::Result* result, std::exception_ptr failure)>;
    /// The task of one call. It calls `done` once, or not at all when it is stopped.
    std::function<Task(std::string arguments, Call context, Done done)> start;
};

template <typename T>
struct ResultTaskOf : std::false_type { };
template <typename Value, typename Environment>
struct ResultTaskOf<networking::ex::task<Value, Environment>> : std::true_type {
    using Type = Value;
};

template <bool Contextual, typename R, typename Function, typename... Args>
Task runDeferred(std::shared_ptr<Function> function, std::string arguments, Call context, DeferredTool::Done done) {
    using Value = typename ResultTaskOf<R>::Type;
    std::exception_ptr failure;
    try {
        // Decoded before the function runs, and alive as long as its task.
        auto decoded = [&] {
            if constexpr (sizeof...(Args) == 0) {
                values::decodeEmpty(arguments);
                return std::tuple<>{};
            } else
                return std::tuple{values::decode<std::remove_cvref_t<Args>...>(arguments)};
        }();
        auto sender = std::apply(
            [&](auto&&... argument) {
                if constexpr (Contextual)
                    return std::invoke(*function, std::as_const(context), std::move(argument)...);
                else
                    return std::invoke(*function, std::move(argument)...);
            },
            std::move(decoded));
        if constexpr (std::is_void_v<Value>) {
            co_await std::move(sender);
            auto result = values::acknowledgement();
            done(&result, nullptr);
        } else {
            auto result = values::encode<Value>(co_await std::move(sender));
            done(&result, nullptr);
        }
    } catch (...) {
        failure = std::current_exception();
    }
    if (failure)
        done(nullptr, failure);
}

/// The tool of `function`, whether it answers at once or with a ResultTask.
template <bool Contextual, typename R, typename... Args, typename Function>
Tool makeAnyTool(std::string name, expose exposed, std::shared_ptr<Function> function) {
    if constexpr (ResultTaskOf<std::remove_cvref_t<R>>::value) {
        using Value = typename ResultTaskOf<std::remove_cvref_t<R>>::Type;
        static_assert(toolSignature<std::remove_cvref_t<Value>, Args...>,
                      "An MCP tool takes nothing or one structure described with webfront::bridge::Struct, and returns nothing or a "
                      "value of the contract of webfront/mcp/Values.hpp (docs/BRIDGE_TYPES.md)");
        Tool tool     = describeTool<std::remove_cvref_t<Value>, Args...>(std::move(name), std::move(exposed));
        tool.deferred = std::make_shared<const DeferredTool>(
            DeferredTool{[function = std::move(function)](std::string arguments, Call context, DeferredTool::Done done) {
                return runDeferred<Contextual, std::remove_cvref_t<R>, Function, Args...>(function, std::move(arguments), std::move(context), std::move(done));
            }});
        return tool;
    } else
        return makeTool<Contextual, R, Args...>(std::move(name), std::move(exposed), std::move(function));
}

}  // namespace webfront::mcp::detail
