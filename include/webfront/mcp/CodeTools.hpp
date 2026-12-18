// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — mcp
// Role: The tools code_read, code_run and code_api of an application's MCP: an agent's script, its activation and its catalogue per client (ADR-032, #950).
// Thread: thread-safe | Alloc: unrestricted
// LLM: opt-in; an application that does not include this header or call enable() has no tool that runs code

// An application activates the scripts of an agent explicitly:
//
//     auto code    = webfront::mcp::code::CodeTools<App>::enable(app, {.clients = ...});  // before serve
//     auto service = webfront::mcp::serve(app, {.name = "...", .offerTool = code->offer()});
//     code->attach(*service);                                                             // once the catalogue is served
//
// `code_read` runs a script that may call the tools that only read; `code_run` one that may call every tool of the model
// (the write switch and the audience of each tool keep deciding, as for a direct call); `code_api` gives the TypeScript
// declarations of both. None of the three is callable by a script. Each call of a tool by a script is a call of the
// application, reported with its execution number (CallReport::execution).

#pragma once

#include "../WebFront.hpp"
#include "CodeRunner.hpp"
#include "Declarations.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace webfront::mcp::code {

namespace names {
inline constexpr std::string_view read = "code_read";
inline constexpr std::string_view run  = "code_run";
inline constexpr std::string_view api  = "code_api";
}  // namespace names

template <typename App>
class CodeTools : public std::enable_shared_from_this<CodeTools<App>> {
public:
    struct Options {
        /// Which clients are offered the three tools and may call them, by the name they gave `initialize`. Empty: all of them.
        std::function<bool(std::string_view client)> clients{};
        /// Without `code_run`: a script may then only read.
        bool allowRun = true;
        /// Bounds of a script.
        Limits limits{};
        /// How the view that runs the scripts is chosen and opened.
        typename ScriptRunner<App>::Options runner{};
    };

    /// Registers the tools on `app`. Before `mcp::serve`.
    /// @throws std::invalid_argument when the application already has a tool of one of these names
    /// @throws std::logic_error once the catalogue is served
    [[nodiscard]] static std::shared_ptr<CodeTools> enable(App& app, Options options = {}) {
        auto tools = std::shared_ptr<CodeTools>(new CodeTools(app, std::move(options)));
        // The names are checked before one is taken: a refusal leaves the catalogue as it was, and `enable` can be tried again.
        const auto taken = app.mcpCatalog().snapshot();
        for (const auto& tool : *taken)
            if (tools->ours(tool.name))
                throw std::invalid_argument("The application already has a tool named '" + tool.name + "': the tools that run scripts cannot be enabled");
        tools->registerTools();
        return tools;
    }

    /// For `Options::offerTool` of the service: the catalogue of a client that is not admitted has none of the three tools.
    [[nodiscard]] std::function<bool(std::string_view, std::string_view)> offer() const {
        return [self = std::weak_ptr<const CodeTools>(this->shared_from_this())](std::string_view tool, std::string_view client) {
            const auto owner = self.lock();
            return !owner || !owner->ours(tool) || owner->admits(client);
        };
    }

    /// Gives the tools the service whose catalogue they run against. Before the first call of a client.
    /// @throws std::logic_error when it was done already
    void attach(Service& service) {
        const std::scoped_lock lock{mutex};
        if (runner)
            throw std::logic_error("The tools that run scripts are attached to a service already");
        served = service.shared();
        runner = std::make_unique<ScriptRunner<App>>(app, service.shared(), settings.runner);
    }

    /// The runner the tools use, once attached: the views and the scripts that wait for one.
    /// @throws std::logic_error before `attach`
    [[nodiscard]] ScriptRunner<App>& scripts() {
        const std::scoped_lock lock{mutex};
        if (!runner)
            throw std::logic_error("The tools that run scripts are not attached to a service");
        return *runner;
    }

    /// Whether `tool` is one of the tools this instance registered. With `allowRun` off the application may have a `code_run`
    /// of its own: it is neither hidden nor withheld from a script.
    [[nodiscard]] bool ours(std::string_view tool) const noexcept {
        return tool == names::read || tool == names::api || (tool == names::run && settings.allowRun);
    }
    [[nodiscard]] bool admits(std::string_view client) const {
        return !settings.clients || settings.clients(client);
    }

private:
    CodeTools(App& application, Options options) : app(application), settings(std::move(options)) { }

    std::vector<std::string> withheld() const {
        std::vector<std::string> list{std::string(code::names::read), std::string(code::names::api)};
        if (settings.allowRun)
            list.push_back(std::string(code::names::run));
        return list;
    }

    static std::string_view scriptHelp() noexcept {
        return " The argument `script` is the body of an async function in JavaScript (not TypeScript): use `await`, and `return` a JSON value. "
               "It sees `tools`, an object with one async function per tool (`await tools.name({...})`, rejecting with an error that has `code` and "
               "`message`), and `console.log`. It has no network, no file and no page. Call `code_api` for the declarations of `tools`. Calls that "
               "do not depend on one another can run together with `Promise.all`.";
    }

    void registerTools() {
        // The tools hold the tools weakly: the catalogue they are in keeps the service, which keeps the runner they own.
        std::weak_ptr<CodeTools> self    = this->shared_from_this();
        auto                     scripts = [self](Reach reach) {
            return [self, reach](const Call& call, std::string arguments) -> ResultTask<JsonResult> {
                const auto owner = self.lock();
                if (!owner)
                    throw webfront::detail::makeBridgeError(bridge_code::cancelled, "The tools that run scripts are gone");
                return owner->execute(owner, reach, call, std::move(arguments));
            };
        };
        const std::string input =
            R"({"type":"object","properties":{"script":{"type":"string","description":"The body of an async function"}},"required":["script"],"additionalProperties":false})";
        const std::string output =
            R"({"type":"object","properties":{"value":{"description":"What the script returned, as JSON"},"log":{"type":"string"},"logCut":{"type":"boolean"},"calls":{"type":"integer"}},"required":["value","log","calls"]})";
        app.mcpTool(std::string(names::read),
                    scripts(Reach::read),
                    mcp::expose{.model       = true,
                                .readOnly    = true,
                                .description = "Runs a script that reads: it may call the tools of this application that only read, several at once if it "
                                               "wishes, and return what it keeps."
                                               + std::string(scriptHelp())},
                    JsonSchema{.input = input, .output = output});
        if (settings.allowRun)
            app.mcpTool(
                std::string(names::run),
                scripts(Reach::run),
                mcp::expose{.model = true,
                            .description =
                                "Runs a script that may call every tool of this application for the model, those that write included while writes are allowed."
                                + std::string(scriptHelp()),
                            .writesConditionally = true},
                JsonSchema{.input = input, .output = output});
        app.mcpTool(
            std::string(names::api),
            [self](const Call& call, std::string) -> ResultTask<JsonResult> {
                const auto owner = self.lock();
                if (!owner)
                    throw webfront::detail::makeBridgeError(bridge_code::cancelled, "The tools that run scripts are gone");
                if (!owner->admits(call.client))
                    throw webfront::detail::makeBridgeError(bridge_code::denied, "This client may not run scripts");
                co_return owner->describe(call.client);
            },
            mcp::expose{.model       = true,
                        .readOnly    = true,
                        .description = "TypeScript declarations of the `tools` object that code_read and code_run scripts receive."},
            JsonSchema{.input  = R"({"type":"object","additionalProperties":false})",
                       .output = R"({"type":"object","properties":{"read":{"type":"string"},"run":{"type":"string"}},"required":["read"]})"});
    }

    JsonResult describe(std::string_view client) {
        std::shared_ptr<webfront::mcp::detail::Host> host;
        {
            const std::scoped_lock lock{mutex};
            host = served;
        }
        if (!host)
            throw webfront::detail::makeBridgeError(bridge_code::notFound, "The tools that run scripts are not attached to a service");
        // The declarations are those of the catalogue this client was offered, the one its script will see.
        auto without = withheld();
        if (host->options.offerTool)
            for (const auto& tool : *host->tools)
                if (!host->options.offerTool(tool.name, client))
                    without.push_back(tool.name);
        DeclarationOptions options{.readOnlyOnly = true, .without = std::move(without)};
        std::string        structured = "{\"read\":" + json::quote(webfront::mcp::detail::declarationsOf(*host->tools, host->options.name, options));
        if (settings.allowRun) {
            options.readOnlyOnly = false;
            structured          += ",\"run\":" + json::quote(webfront::mcp::detail::declarationsOf(*host->tools, host->options.name, options));
        }
        return {.structured = structured + "}", .text = {}};
    }

    static std::string field(const std::string& text) {
        const transport::Object arguments{text};
        arguments.only({"script"});
        if (!arguments.has("script"))
            throw webfront::detail::makeBridgeError(bridge_code::malformed, "The argument `script` is required");
        return arguments.string("script");
    }

    /// The result of a script that ended, for the model.
    static JsonResult answer(const Outcome& outcome) {
        if (!outcome.succeeded) {
            std::string message = outcome.message;
            if (!outcome.log.empty())
                message += "\nLog of the script:\n" + outcome.log;
            throw webfront::detail::makeBridgeError(outcome.code, message);
        }
        return {.structured = "{\"value\":" + outcome.value + ",\"log\":" + json::quote(outcome.log) + ",\"logCut\":" + (outcome.logCut ? "true" : "false")
                              + ",\"calls\":" + std::to_string(outcome.calls) + "}",
                .text       = {}};
    }

    ResultTask<JsonResult> execute(std::shared_ptr<CodeTools> keep, Reach reach, Call call, std::string arguments) {
        static_cast<void>(keep);  // the tools stay while the script runs
        if (!admits(call.client))
            throw webfront::detail::makeBridgeError(bridge_code::denied, "This client may not run scripts");
        auto               script  = field(arguments);
        ScriptRunner<App>* running = nullptr;
        {
            const std::scoped_lock lock{mutex};
            running = runner.get();
        }
        if (!running)
            throw webfront::detail::makeBridgeError(bridge_code::notFound, "The tools that run scripts are not attached to a service");
        struct Told {
            std::mutex             mutex;
            std::optional<Outcome> outcome;
        };
        auto told   = std::make_shared<Told>();
        auto handle = std::make_shared<Handle>();
        // The call that ends before its script (cancelled, timed out, its session closed) stops it.
        struct Guard {
            std::shared_ptr<Handle> handle;
            ~Guard() {
                handle->cancel();
            }
        } guard{handle};
        const auto deadline = std::chrono::steady_clock::now() + settings.limits.duration;
        running->run(
            {.script = std::move(script), .reach = reach, .limits = settings.limits, .context = std::move(call), .withheld = withheld()},
            [told](Outcome outcome) {
                const std::scoped_lock lock{told->mutex};
                told->outcome = std::move(outcome);
            },
            handle);
        bool expired = false;
        for (;;) {
            {
                const std::scoped_lock lock{told->mutex};
                if (told->outcome)
                    co_return answer(*told->outcome);
            }
            if (!expired && std::chrono::steady_clock::now() >= deadline) {
                expired = true;
                if (!handle->expire()) {
                    // The script still waited for a view: it never ran, and its delay is used up all the same.
                    const std::scoped_lock lock{told->mutex};
                    Outcome                late;
                    late.code     = std::string(bridge_code::timeout);
                    late.message  = "The script did not start within its delay: no view could run it. Nothing was executed.";
                    told->outcome = std::move(late);
                }
                continue;
            }
            co_await app.resumeAfter(std::chrono::milliseconds{5});
        }
    }

    App&                                         app;
    Options                                      settings;
    std::mutex                                   mutex;
    std::shared_ptr<webfront::mcp::detail::Host> served;
    std::unique_ptr<ScriptRunner<App>>           runner;
};

}  // namespace webfront::mcp::code
