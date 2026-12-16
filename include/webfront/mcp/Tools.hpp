// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — mcp
// Role: What an application declares for its MCP (ADR-030 sections 2 and 8): `expose`, `Call` and the catalogue built before the service opens.
// Thread: bridge-io | Alloc: heap-init
// LLM: no socket and no server here: Bridge.hpp includes this header (ADR-029)

// A tool is a function the application exposed on purpose; a function registered for the page alone is never one. The
// catalogue is filled during the application's setup, like its C++ functions, and is closed by the first
// `webfront::mcp::serve` (Application.hpp). Registering is not thread-safe.

#pragma once

#include "../BridgeError.hpp"
#include "Values.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace webfront::mcp {

/// Declares a function as a tool of the application's MCP: for whom (`model`, `app`: at least one), whether it only reads,
/// the view that shows it and what it does. The page's access requirement does not apply to MCP, which has its own
/// admission (the token of the service).
struct expose {
    bool        model    = false;  ///< The model of the client may call it.
    bool        app      = false;  ///< A view of MCP Apps may call it.
    bool        readOnly = false;  ///< It never changes anything (`readOnlyHint`).
    std::string view{};            ///< The view that shows it, empty without one.
    std::string description{};     ///< What it does, as the model reads it.
    /// It reads, and changes something only when the write switch lets it, which it checks itself (Call::writesAllowed):
    /// only a tool of `mcpTool` that takes the `const mcp::Call&` can.
    bool writesConditionally = false;
};

/// The audiences a tool was declared for. It is a declaration, not a proof of who calls (ADR-030 section 8).
struct Visibility {
    bool model = false;
    bool app   = false;
};

/// The context of one call of a tool registered for MCP alone, which receives it as its first parameter (`const Call&`).
struct Call {
    std::string                              tool;
    std::size_t                              session = 0;    ///< The MCP session, numbered by this service in the order of their `initialize`.
    std::string                              client;         ///< The name the client declares: it proves nothing.
    Visibility                               visibility;
    /// The execution of the script that makes this call, 0 for a call a client makes itself (ADR-032). A tool may read it to
    /// tell a script from a person's request; the rules it is subject to are those of a direct call.
    std::size_t                              execution = 0;
    std::shared_ptr<const std::atomic<bool>> writeSwitch{};  // set by the service

    /// Whether the application allows writes now (Service::setWritesAllowed). A tool with `writesConditionally` reads it
    /// just before it changes something.
    [[nodiscard]] bool writesAllowed() const noexcept {
        return !writeSwitch || writeSwitch->load();
    }
};

/// The schemas of a tool whose application writes them, for values the value contract does not describe (maps, a value of
/// several types, free objects): `mcpTool` with a fourth argument. Both are JSON objects of `"type":"object"`.
struct JsonSchema {
    std::string input;     ///< The `inputSchema`. It is announced, not enforced: the function checks its arguments.
    std::string output{};  ///< The `outputSchema`, empty to announce none; with one, every result has structured content.
};

/// What such a tool answers.
struct JsonResult {
    std::string structured{};  ///< The `structuredContent`, a JSON object, or empty for none.
    std::string text{};        ///< The text for the model, UTF-8; empty to give `structured`.
};

namespace detail {

struct DeferredTool;  // DeferredTools.hpp

/// One tool. `invoke` validates the whole argument object, runs the function and encodes its result; it throws
/// values::ValueError for an argument outside the contract, and lets the function's exceptions through, a result that cannot be encoded being a
/// std::runtime_error (the function ran).
struct Tool {
    std::string                                                                    name;
    expose                                                                         exposed;
    std::string                                                                    inputSchema;
    std::string                                                                    outputSchema;       ///< Empty for `void`.
    std::function<values::Result(std::string_view arguments, const Call& context)> invoke;             ///< Empty for a deferred tool.
    std::shared_ptr<const DeferredTool>                                            deferred{};
    std::string                                                                    shapes{};           ///< `{"in":...,"out":...}` for views.
    bool                                                                           ownSchema = false;  ///< Schemas of the application (JsonSchema).
};

/// Whether a function of this signature can be a tool: nothing or one described structure of the value contract, and a
/// result of that contract.
template <typename R, typename... Args>
inline constexpr bool toolSignature = false;
template <typename R>
inline constexpr bool toolSignature<R> = values::Output<R>;
template <typename R, typename A>
inline constexpr bool toolSignature<R, A> = values::Output<R> && values::Input<std::remove_cvref_t<A>>;

/// A tool without its function: name, declaration and schemas.
template <typename Value, typename... Args>
Tool describeTool(std::string name, expose exposed) {
    Tool tool;
    tool.name    = std::move(name);
    tool.exposed = std::move(exposed);
    if constexpr (sizeof...(Args) == 0)
        tool.inputSchema = values::emptyInputSchema();
    else
        tool.inputSchema = values::inputSchema<std::remove_cvref_t<Args>...>();
    tool.outputSchema = values::outputSchema<Value>();
    std::string in = "null", out = "null";
    if constexpr (sizeof...(Args) != 0)
        ((in = values::detail::shapeOf<std::remove_cvref_t<Args>>()), ...);
    if constexpr (!std::is_void_v<Value>)
        out = values::detail::shapeOf<std::remove_cvref_t<Value>>();
    tool.shapes = "{\"in\":" + in + ",\"out\":" + out + "}";
    return tool;
}

/// Builds the tool of `function`, which the page may share. `Contextual` says its first parameter is `const Call&`.
template <bool Contextual, typename R, typename... Args, typename Function>
Tool makeTool(std::string name, expose exposed, std::shared_ptr<Function> function) {
    static_assert(toolSignature<std::remove_cvref_t<R>, Args...>,
                  "An MCP tool takes nothing or one structure described with webfront::bridge::Struct, and returns nothing or a "
                  "value of the contract of webfront/mcp/Values.hpp (docs/BRIDGE_TYPES.md)");
    using Value = std::remove_cvref_t<R>;
    Tool tool   = describeTool<Value, Args...>(std::move(name), std::move(exposed));
    tool.invoke = [function = std::move(function)](std::string_view arguments, [[maybe_unused]] const Call& context) {
        const auto run = [&](auto&&... argument) {
            const auto call = [&]() -> R {
                if constexpr (Contextual)
                    return std::invoke(*function, context, std::forward<decltype(argument)>(argument)...);
                else
                    return std::invoke(*function, std::forward<decltype(argument)>(argument)...);
            };
            if constexpr (std::is_void_v<Value>) {
                call();
                return values::acknowledgement();
            } else {
                auto produced = call();
                try {
                    return values::encode<Value>(std::move(produced));
                } catch (const values::ValueError& error) {
                    // The function ran: this is no refusal of the arguments, and a client must not retry as if nothing happened.
                    throw std::runtime_error(std::string("The tool ran, but its result cannot be sent: ") + error.what());
                }
            }
        };
        if constexpr (sizeof...(Args) == 0) {
            values::decodeEmpty(arguments);
            return run();
        } else
            return run(values::decode<std::remove_cvref_t<Args>...>(arguments));
    };
    return tool;
}

/// A tool name every client accepts: 1 to 128 letters, digits, `_`, `-` or `.`.
inline bool validToolName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 128)
        return false;
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    return true;
}

/// The tools of an application.
class Catalog {
public:
    /// @throws std::invalid_argument for a declaration that cannot be a tool
    /// @throws std::logic_error once the catalogue is served
    void check(std::string_view name, const expose& exposed) const {
        if (served)
            throw std::logic_error("The MCP catalogue is built before webfront::mcp::serve: '" + std::string(name) + "' comes too late");
        if (!validToolName(name))
            throw std::invalid_argument("An MCP tool name is 1 to 128 letters, digits, '_', '-' or '.'");
        if (name.starts_with(BridgeError::reservedPrefix))
            throw std::invalid_argument("MCP tool names starting with 'webfront.' are reserved to WebFront");
        if (exposed.description.empty())
            throw std::invalid_argument("The MCP tool '" + std::string(name) + "' needs a description");
        if (exposed.readOnly && exposed.writesConditionally)
            throw std::invalid_argument("The MCP tool '" + std::string(name) + "' cannot both only read and write on a condition");
        if (!exposed.model && !exposed.app)
            throw std::invalid_argument("The MCP tool '" + std::string(name) + "' needs an audience: model, app or both");
        for (const auto& tool : tools)
            if (tool.name == name)
                throw std::invalid_argument("The MCP tool '" + std::string(name) + "' is declared twice");
    }
    void add(Tool tool) {
        check(tool.name, tool.exposed);
        tools.push_back(std::move(tool));
    }
    /// What a service would serve, without closing the catalogue yet.
    [[nodiscard]] std::shared_ptr<const std::vector<Tool>> snapshot() const {
        return served ? served : std::make_shared<const std::vector<Tool>>(tools);
    }
    /// Closes the catalogue on what a service now serves.
    void commit(std::shared_ptr<const std::vector<Tool>> snapshot) {
        if (!served)
            served = std::move(snapshot);
    }
    /// Closes the catalogue and gives what a service serves.
    [[nodiscard]] std::shared_ptr<const std::vector<Tool>> seal() {
        commit(snapshot());
        return served;
    }

private:
    std::vector<Tool>                        tools;
    std::shared_ptr<const std::vector<Tool>> served;
};

/// The audiences of a declaration, as the development registry shows them.
inline std::string audiences(const expose& exposed) {
    return exposed.model ? (exposed.app ? "model, app" : "model") : "app";
}

}  // namespace detail
}  // namespace webfront::mcp
