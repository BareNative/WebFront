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

#include <algorithm>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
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

/// Whether `schema` is a JSON object whose `type` is `object`, the only schema MCP takes for a tool.
inline void checkSchema(std::string_view tool, std::string_view which, std::string_view schema) {
    bool object = false;
    try {
        object = transport::Object{schema, std::numeric_limits<std::size_t>::max()}.string("type") == "object";
    } catch (const std::exception&) { }
    if (!object)
        throw std::invalid_argument("The " + std::string(which) + " of the MCP tool '" + std::string(tool) + R"(' is a JSON object of "type":"object")");
}

/// Refuses an object, at any depth of `value`, that names a member twice: two readers could take different ones. The
/// depth of a message is bounded before this runs.
inline void checkUniqueMembers(std::string_view value) {
    // A whole result may be preceded by the white space of JSON: its first character says what it is.
    value.remove_prefix(std::min(value.find_first_not_of(" \t\r\n"), value.size()));
    if (value.starts_with('{')) {
        const transport::Object object{value, std::numeric_limits<std::size_t>::max()};  // bounded before
        for (const auto& [name, member] : object.members())
            checkUniqueMembers(member);
    } else if (value.starts_with('[')) {
        json::Reader reader{value};
        reader.array([&] {
            checkUniqueMembers(reader.rawValue());
        });
    }
}

/// The arguments of a tool with its own schema: an object whose members are named once. The message names no value.
inline void checkArguments(std::string_view arguments) {
    try {
        [[maybe_unused]] const transport::Object object{arguments};  // an object, whatever else it is
        checkUniqueMembers(arguments);
    } catch (const std::exception&) {
        throw values::ValueError("The arguments are a JSON object whose members are named once");
    }
}

/// Checks the result of such a tool, once its size is bounded (Options::resultLimit), and gives it its text: what cannot
/// be sent is a std::runtime_error, since the function ran. `described` says the tool announces an output schema.
inline void checkJsonResult(values::Result& produced, bool described) {
    constexpr auto unbounded = std::numeric_limits<std::size_t>::max();  // the caller bounded it
    const auto     refuse    = [](const char* why) {
        throw std::runtime_error(std::string("The tool ran, but its result cannot be sent: ") + why);
    };
    if (!produced.structured.empty()) {
        try {
            [[maybe_unused]] const transport::Object object{produced.structured, unbounded};
            checkUniqueMembers(produced.structured);
        } catch (const std::exception&) {
            refuse("the structured content is not a JSON object whose members are named once");
        }
    } else if (described)
        refuse("a tool with an output schema answers a structured content");
    if (produced.text.empty())
        produced.text = produced.structured.empty() ? std::string{"Done."} : produced.structured;
    else {
        try {
            transport::validateInput(json::quote(produced.text), unbounded);
        } catch (const std::exception&) {
            refuse("the text is not UTF-8");
        }
    }
}

/// The task of one call of a tool with its own schema; `arguments` lives as long as the function's task.
template <bool Contextual, typename Function>
Task runDeferredJson(std::shared_ptr<Function> function, std::string arguments, Call context, DeferredTool::Done done) {
    std::exception_ptr failure;
    try {
        checkArguments(arguments);
        auto sender = [&] {
            if constexpr (Contextual)
                return std::invoke(*function, std::as_const(context), std::as_const(arguments));
            else
                return std::invoke(*function, std::as_const(arguments));
        }();
        auto           produced = co_await std::move(sender);
        values::Result result{.structured = std::move(produced.structured), .text = std::move(produced.text)};
        done(&result, nullptr);
    } catch (...) {
        failure = std::current_exception();
    }
    if (failure)
        done(nullptr, failure);
}

/// The tool of `function`, whose application writes the schemas. It takes the arguments as JSON text, after an optional
/// `const Call&`, and returns a JsonResult or a ResultTask<JsonResult>.
template <typename Function>
Tool makeJsonTool(std::string name, expose exposed, JsonSchema schema, std::shared_ptr<Function> function) {
    constexpr bool contextual = std::is_invocable_v<Function&, const Call&, const std::string&>;
    static_assert(contextual || std::is_invocable_v<Function&, const std::string&>,
                  "An MCP tool with its own schema takes its arguments as std::string or std::string_view, after an optional const mcp::Call&");
    using R = typename std::
        conditional_t<contextual, std::invoke_result<Function&, const Call&, const std::string&>, std::invoke_result<Function&, const std::string&>>::type;
    if (exposed.writesConditionally && !contextual)
        throw std::invalid_argument("The MCP tool '" + name + "' reads the write switch through mcp::Call: it takes `const mcp::Call&` first");
    if (exposed.app)
        throw std::invalid_argument("The MCP tool '" + name + "' has its own schema: it is a tool of the model, a view needs described structures");
    checkSchema(name, "input schema", schema.input);
    if (!schema.output.empty())
        checkSchema(name, "output schema", schema.output);

    Tool tool;
    tool.name         = std::move(name);
    tool.exposed      = std::move(exposed);
    tool.inputSchema  = std::move(schema.input);
    tool.outputSchema = std::move(schema.output);
    tool.ownSchema    = true;
    if constexpr (ResultTaskOf<R>::value) {
        static_assert(std::same_as<typename ResultTaskOf<R>::Type, JsonResult>, "An MCP tool with its own schema returns a JsonResult");
        tool.deferred = std::make_shared<const DeferredTool>(
            DeferredTool{[function = std::move(function)](std::string arguments, Call context, DeferredTool::Done done) {
                return runDeferredJson<contextual>(function, std::move(arguments), std::move(context), std::move(done));
            }});
    } else {
        static_assert(std::same_as<R, JsonResult>, "An MCP tool with its own schema returns a JsonResult");
        tool.invoke = [function = std::move(function)](std::string_view arguments, [[maybe_unused]] const Call& context) {
            checkArguments(arguments);
            const std::string owned{arguments};
            auto              produced = [&] {
                if constexpr (contextual)
                    return std::invoke(*function, context, owned);
                else
                    return std::invoke(*function, owned);
            }();
            return values::Result{.structured = std::move(produced.structured), .text = std::move(produced.text)};
        };
    }
    return tool;
}

}  // namespace webfront::mcp::detail
