// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — mcp
// Role: The engine of an agent's script in a web view: a Worker in a sandboxed frame, and the page that relays its calls (ADR-032, #948).
// Thread: ui-loop | Alloc: unrestricted
// LLM: security sensitive; the sandbox never opens the bridge, the page relays and the C++ decides

// An execution (Code.hpp) runs its script in a Worker, inside an `<iframe sandbox="allow-scripts">` of a web view. A
// document served by this relay, with a Content-Security-Policy of its own, hosts the Worker; the page of the view runs a
// small script (`scripts::runner`, injected with UI::addScript when a run starts) that creates a fresh frame for each
// execution, checks where every message comes from and relays calls through three functions of the bridge. Neither the
// frame nor the Worker can reach the bridge, the document of the page, the network or the storage:
//
//   script (Worker) --postMessage--> sandbox frame --postMessage--> page --cppFunction--> C++ (Execution::call)
//
// Nothing here is part of the core's embedded resources (ADR-016): the scripts are literals of this header, which an
// application that does not include it never serves.

#pragma once

#include "../WebFront.hpp"
#include "Code.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace webfront::mcp::code {

namespace scripts {

/// The path under which the relay serves the document of the sandbox.
inline constexpr std::string_view routePrefix = "/webfront/code/";
inline constexpr std::string_view sandboxPath = "/webfront/code/sandbox.html";
/// How many messages the frame accepts from the Worker of one run before it stops it.
inline constexpr std::uint32_t defaultMaxMessages = 40000;

/// What the page of the view runs. It creates one frame per run, hands the script to it once the frame says it is ready,
/// and relays what comes back to C++ by three bridge functions. A message counts only from the frame of its run and with
/// the key of its run; the sizes of what it relays are bounded here and again by C++.
inline constexpr std::string_view runner = R"JS(
(() => {
    "use strict";
    if (window.webfrontCode)
        return;
    const sandboxUrl = "/webfront/code/sandbox.html";
    const maxRuns = 4, maxToolBytes = 128, maxArgumentBytes = 60000, maxLogLines = 2000, maxLogBytes = 262144, maxCalls = 32;
    const runs = new Map();
    const tell = (name, ...values) => {
        // A bridge call always returns a Promise, which rejects when the connection is gone: nothing to do then.
        webFront.cppFunction(name)(...values).catch(() => {});
    };
    const key = () => {
        const bytes = new Uint8Array(16);
        crypto.getRandomValues(bytes);
        return Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
    };
    const finish = (run, ok, value, code, message) => {
        const state = runs.get(run);
        if (!state)
            return;
        runs.delete(run);
        state.frame.remove();
        tell("webfront.code.done", run, ok, value, code, message);
    };
    const answer = (state, id, ok, value, code, message) => {
        state.frame.contentWindow?.postMessage({type: "result", key: state.key, id, ok, value, code, message}, "*");
    };
    const handle = (run, state, message) => {
        if (!message || typeof message !== "object")
            return;
        if (message.type === "ready") {
            if (!state.started) {
                state.started = true;
                state.frame.contentWindow.postMessage({type: "run", key: state.key, script: state.script}, "*");
                state.script = null;
            }
            return;
        }
        if (message.key !== state.key || !state.started)
            return;
        if (message.type === "call") {
            const {id, tool, args} = message;
            if (!Number.isSafeInteger(id) || typeof tool !== "string" || typeof args !== "string")
                return;
            if (tool.length > maxToolBytes || args.length > maxArgumentBytes || state.calls >= maxCalls) {
                answer(state, id, false, "null", "webfront.code.limit", "The call is larger than the page relays, or too many calls are in progress");
                return;
            }
            ++state.calls;
            state.ids.add(id);
            tell("webfront.code.call", run, id, tool, args);
        } else if (message.type === "log") {
            if (typeof message.text !== "string")
                return;
            if (state.lines >= maxLogLines || state.bytes >= maxLogBytes) {
                // Said once, so that the owner knows the log was cut here and not by its own bound.
                if (!state.logFull) {
                    state.logFull = true;
                    tell("webfront.code.log", run, "[the log was cut: the page relays no more lines]");
                }
                return;
            }
            ++state.lines;
            state.bytes += message.text.length;
            tell("webfront.code.log", run, message.text.slice(0, 4112));  // 4096 characters and the mark of a line the frame cut
        } else if (message.type === "done") {
            finish(run, message.ok === true, typeof message.value === "string" ? message.value : "null",
                   typeof message.code === "string" ? message.code : "", typeof message.message === "string" ? message.message : "");
        }
    };
    window.addEventListener("message", (event) => {
        for (const [run, state] of runs)
            if (event.source === state.frame.contentWindow) {
                handle(run, state, event.data);
                return;
            }
    });
    window.webfrontCode = Object.freeze({
        // Called by C++: a fresh frame for this run.
        start(run, script) {
            if (typeof run !== "string" || typeof script !== "string" || runs.has(run))
                return;
            if (runs.size >= maxRuns) {
                tell("webfront.code.done", run, false, "null", "webfront.code.limit", "The view runs too many scripts at once");
                return;
            }
            const frame = document.createElement("iframe");
            frame.setAttribute("sandbox", "allow-scripts");
            frame.setAttribute("referrerpolicy", "no-referrer");
            frame.setAttribute("aria-hidden", "true");
            frame.tabIndex = -1;
            // Out of sight, but laid out in the window: a sandboxed frame has a process of its own, and an engine gives a process
            // that shows no frame what the machine has left (Chromium on Windows: the idle priority), so that a script did not
            // start for fifteen seconds on a busy machine (#1115). The properties, since a policy may refuse a style attribute.
            Object.assign(frame.style, {position: "fixed", left: "0", top: "0", width: "1px", height: "1px", border: "0", opacity: "0", pointerEvents: "none"});
            runs.set(run, {frame, key: key(), script, at: performance.now(), started: false, calls: 0, ids: new Set(), lines: 0, bytes: 0, logFull: false});
            frame.src = sandboxUrl;
            (document.body || document.documentElement).appendChild(frame);
        },
        // Called by C++: the result of a call of the script.
        result(run, id, ok, value, code, message) {
            const state = runs.get(run);
            if (state && state.ids.delete(id)) {
                --state.calls;
                answer(state, id, ok, value, code, message);
            }
        },
        // Called by C++: the execution ended, whatever the cause.
        stop(run) {
            const state = runs.get(run);
            if (state) {
                runs.delete(run);
                state.frame.remove();
            }
        },
        // The frames of the runs in progress, for the tests.
        running() {
            return runs.size;
        },
        // Where each run is, for the tests: whether its frame said it was ready, how long ago it was made, how much it relayed.
        describe() {
            return Array.from(runs.values(), (state) => (state.started ? "script sent" : "frame not ready") + " "
                + Math.round(performance.now() - state.at) + " ms ago, " + state.lines + " lines, " + state.calls + " calls").join("; ");
        },
    });
})();
)JS";

/// The Worker's own program, run before the script: it gives the script `tools` and `console`, and turns off what the
/// policy of the document already forbids. A function so that the document can turn it into the source of the Worker.
inline constexpr std::string_view workerMain = R"JS(
function workerMain(harden) {
    const post = self.postMessage.bind(self);
    const pending = new Map();
    let next = 1;
    if (harden) {
        // A second line behind the Content-Security-Policy, never the first: the policy refuses the network and importScripts.
        // The capabilities are attributes of the prototypes of the global object, not only of the object: a getter left
        // there could be taken and called on `self`. Each name is removed all along the chain.
        for (const name of ["fetch", "XMLHttpRequest", "WebSocket", "EventSource", "importScripts", "indexedDB", "caches", "Worker",
                            "SharedWorker", "BroadcastChannel", "WebTransport", "FileReaderSync"]) {
            for (let target = self; target && target !== Object.prototype; target = Object.getPrototypeOf(target)) {
                try {
                    Object.defineProperty(target, name, {value: undefined, configurable: false, writable: false});
                } catch (error) { }
            }
        }
    }
    class ToolError extends Error {
        constructor(code, message) {
            super(message);
            this.name = "ToolError";
            this.code = code;
        }
    }
    const call = (tool, args) => new Promise((resolve, reject) => {
        let text;
        try {
            text = JSON.stringify(args === undefined ? {} : args);
        } catch (error) {
            reject(new ToolError("webfront.malformed", "The arguments of " + tool + " cannot be serialized to JSON: " + error.message));
            return;
        }
        if (typeof text !== "string") {
            reject(new ToolError("webfront.malformed", "The arguments of " + tool + " must be a JSON object"));
            return;
        }
        const id = next++;
        pending.set(id, {resolve, reject});
        post({type: "call", id, tool, args: text});
    });
    const tools = new Proxy(Object.freeze({}), {get: (_, name) => typeof name === "string" ? (args) => call(name, args) : undefined});
    const show = (value) => {
        if (typeof value === "string")
            return value;
        try {
            const json = JSON.stringify(value);
            return json === undefined ? String(value) : json;
        } catch (error) {
            return String(value);
        }
    };
    const write = (...values) => post({type: "log", text: values.map(show).join(" ")});
    const logger = Object.freeze({log: write, info: write, warn: write, error: write, debug: write});
    const fail = (error) => post({
        type: "done", ok: false, value: "null", code: "webfront.code.script",
        message: error && error.message !== undefined ? (error.name ? error.name + ": " : "") + error.message : String(error),
    });
    const run = (script) => {
        // The script is data until here, after the hardening above: it is compiled as the body of a function, and nothing it
        // contains can run before, or beside, what this program set up.
        let body;
        try {
            body = new (Object.getPrototypeOf(async function () { }).constructor)("tools", "console", script);
        } catch (error) {
            fail(error);
            return;
        }
        Promise.resolve().then(() => body(tools, logger)).then((value) => {
            let json;
            try {
                json = JSON.stringify(value);
            } catch (error) {
                fail(new TypeError("The result of the script cannot be serialized to JSON: " + error.message));
                return;
            }
            post({type: "done", ok: true, value: json === undefined ? "null" : json, code: "", message: ""});
        }, fail);
    };
    let started = false;
    self.onmessage = (event) => {
        const message = event.data;
        if (!message)
            return;
        if (message.type === "script" && !started && typeof message.script === "string") {
            started = true;
            run(message.script);
            return;
        }
        if (message.type !== "result" || !pending.has(message.id))
            return;
        const {resolve, reject} = pending.get(message.id);
        pending.delete(message.id);
        if (!message.ok) {
            reject(new ToolError(message.code, message.message));
            return;
        }
        try {
            resolve(JSON.parse(message.value));
        } catch (error) {
            reject(new ToolError("webfront.malformed", "The result of the tool is not JSON"));
        }
    };
    self.addEventListener("unhandledrejection", (event) => fail(event.reason));
    self.onerror = (message) => {
        fail(new Error(String(message)));
        return true;
    };
}
)JS";

/// The body of the script of the sandbox document: it waits for the script from the page, makes a Worker from it and
/// forwards, in both directions, the few kinds of message the protocol has.
inline constexpr std::string_view sandbox = R"JS(
(() => {
    "use strict";
    const host = window.parent;
    const harden = %%HARDEN%%;
    let worker = null, address = null, key = null, received = 0, over = false;
    // A script that posts without end leaves a queue of messages that this frame, and the page when it shares its thread,
    // must still dispatch after the run was stopped, delaying the next run by seconds (#1067). What a script may post is
    // bounded where it is received, as its results are: far above the 2000 lines of log the page relays and the calls it
    // allows, beyond which the Worker is stopped and the run ends.
    const maxMessages = %%MESSAGES%%;
    const send = (message) => host.postMessage(Object.assign({key}, message), "*");
    const fail = (message) => send({type: "done", ok: false, value: "null", code: "webfront.code.script", message});
    const text = (value, limit) => typeof value === "string" ? value.slice(0, limit) : "";
    // What the protocol bounds is refused when it is over, never cut: a result that was cut could still be valid JSON.
    const limit = 1 << 22;
    const tooLarge = (value) => typeof value === "string" && value.length > limit;
    const forward = (message) => {
        if (!message || typeof message !== "object")
            return;
        if (message.type === "call" && Number.isSafeInteger(message.id) && typeof message.tool === "string" && typeof message.args === "string")
            send({type: "call", id: message.id, tool: message.tool, args: message.args});
        else if (message.type === "log")
            send({type: "log", text: typeof message.text === "string" && message.text.length > 4096 ? message.text.slice(0, 4096) + " [line cut]" : text(message.text, 4096)});
        else if (message.type === "done") {
            // A script can post this itself: a failure of the Worker is a failure of the script, whatever code it claims.
            if (tooLarge(message.value))
                send({type: "done", ok: false, value: "null", code: "webfront.code.limit", message: "The result of the script exceeds " + limit + " characters"});
            else
                send({type: "done", ok: message.ok === true, value: text(message.value, limit) || "null", code: message.ok === true ? "" : "webfront.code.script", message: text(message.message, 4096)});
        }
    };
    const start = (script) => {
        // The source of the Worker does not hold the script: it is sent once the Worker has set itself up.
        const source = "(" + workerMain.toString() + ")(" + harden + ");\n";
        address = URL.createObjectURL(new Blob([source], {type: "text/javascript"}));
        try {
            worker = new Worker(address);
        } catch (error) {
            fail("The Worker could not start: " + error.message);
            return;
        }
        worker.onmessage = (event) => {
            if (over)
                return;
            if (++received > maxMessages) {
                over = true;
                worker.onmessage = null;
                worker.terminate();
                send({type: "done", ok: false, value: "null", code: "webfront.code.limit", message: "The script posted more than " + maxMessages + " messages"});
                return;
            }
            forward(event.data);
        };
        worker.onerror = (event) => {
            event.preventDefault();
            fail(text(event.message, 4096) || "The script could not be loaded");
        };
        worker.onmessageerror = () => fail("A message of the script could not be read");
        worker.postMessage({type: "script", script});
    };
    window.addEventListener("message", (event) => {
        if (event.source !== host)
            return;
        const message = event.data;
        if (!message || typeof message !== "object")
            return;
        if (message.type === "run" && worker === null && typeof message.script === "string" && typeof message.key === "string") {
            key = message.key;
            start(message.script);
        } else if (message.type === "result" && message.key === key && worker !== null) {
            const refused = tooLarge(message.value);
            worker.postMessage({type: "result", id: message.id, ok: refused ? false : message.ok === true, value: refused ? "" : text(message.value, limit),
                                code: refused ? "webfront.code.limit" : text(message.code, 64),
                                message: refused ? "The result of the tool exceeds " + limit + " characters" : text(message.message, 4096)});
        }
    });
    host.postMessage({type: "ready"}, "*");
})();
)JS";

/// The document of the sandbox, for the Worker of one run. The nonce lets its one script run and nothing else.
inline std::string sandboxDocument(std::string_view nonce, bool harden, std::uint32_t maxMessages = defaultMaxMessages) {
    std::string script(sandbox);
    script.replace(script.find("%%HARDEN%%"), 10, harden ? "true" : "false");
    script.replace(script.find("%%MESSAGES%%"), 12, std::to_string(maxMessages));
    return "<!doctype html>\n<meta charset=\"utf-8\">\n<title>webfront code sandbox</title>\n<script nonce=\"" + std::string(nonce) + "\">\n"
           + std::string(workerMain) + "\n" + script + "</script>\n";
}

/// The policy of that document: no network, no storage, no frames, no styles, no images, only its own script and Workers
/// made from a `blob:` it creates. The `sandbox` directive keeps the document opaque whoever frames it.
inline std::string sandboxPolicy(std::string_view nonce) {
    // 'unsafe-eval' is for the Worker, which compiles the script it was given as data; the document runs one script, its own,
    // and receives no text it could compile.
    return "default-src 'none'; script-src 'nonce-" + std::string(nonce)
           + "' 'unsafe-eval'; worker-src blob:; connect-src 'none'; img-src 'none'; style-src 'none'; frame-src 'none'; form-action 'none'; base-uri 'none'; "
             "frame-ancestors 'self'; sandbox allow-scripts";
}

}  // namespace scripts

/// What a view must have to run scripts: the route of the sandbox document and the three functions the runner calls. One
/// relay per application, alive as long as the application serves scripts.
template <typename App>
class ViewRelay {
public:
    using UI = typename App::UI;

    struct Options {
        /// Also remove from the Worker the globals the policy forbids. Always on in production; the tests turn it off to
        /// show that the policy alone refuses them.
        bool hardenGlobals = true;
        /// What the frame accepts from the Worker of a run before it stops it; the tests lower it to show the refusal at once.
        std::uint32_t maxMessages = scripts::defaultMaxMessages;
    };

    /// @throws std::logic_error when the application already has a relay
    /// @throws std::invalid_argument when the route is taken
    [[nodiscard]] static std::shared_ptr<ViewRelay> install(App& app, Options options = {}) {
        // Every name is checked before one is taken: a refusal leaves the application as it was, so that it can install again.
        for (const auto* name : {"webfront.code.call", "webfront.code.log", "webfront.code.done"})
            if (app.hasCppFunction(name))
                throw std::logic_error(std::string("The application has a function named ") + name + ": the relay of the scripts cannot be installed");
        auto relay = std::shared_ptr<ViewRelay>(new ViewRelay(options));
        auto state = relay->state;
        // The route first: it is the one a conflict can leave behind without harm, and its registration ends with `relay`.
        relay->route = app.addRoute(std::string(scripts::routePrefix), [harden = relay->harden, messages = relay->messages](const http::RouteRequest& request) {
            if (request.path != scripts::sandboxPath)
                return http::textReply(http::Response::notFound, "Not found");
            const auto nonce = transport::nonce();
            auto reply = http::textReply(http::Response::ok, scripts::sandboxDocument(nonce, harden->load(), messages->load()), "text/html; charset=utf-8");
            reply.headers.emplace_back("Content-Security-Policy", scripts::sandboxPolicy(nonce));
            reply.headers.emplace_back("Cache-Control", "no-store");
            reply.headers.emplace_back("X-Content-Type-Options", "nosniff");
            reply.headers.emplace_back("Referrer-Policy", "no-referrer");
            return reply;
        });
        relay->closedSubscription = app.subscribeUIClosed([state](UI view) {
            state->closed(view);
        });
        // A name that is taken is a refusal of the whole installation, never a relay that loses what the page sends it.
        if (!app.template cppFunction<void, UI, std::string, std::int32_t, std::string, std::string>(
                "webfront.code.call",
                [state](UI view, std::string run, std::int32_t id, std::string tool, std::string arguments) {
                    state->call(view, run, id, std::move(tool), std::move(arguments));
                }))
            throw std::logic_error("The application already relays the scripts of an agent");
        if (!app.template cppFunction<void, UI, std::string, std::string>("webfront.code.log", [state](UI view, std::string run, std::string text) {
                state->log(view, run, text);
            }))
            throw std::logic_error("The application has a function named webfront.code.log: the relay of the scripts cannot be installed");
        if (!app.template cppFunction<void, UI, std::string, bool, std::string, std::string, std::string>(
                "webfront.code.done",
                [state](UI view, std::string run, bool ok, std::string value, std::string code, std::string message) {
                    state->done(view, run, ok, std::move(value), std::move(code), std::move(message));
                }))
            throw std::logic_error("The application has a function named webfront.code.done: the relay of the scripts cannot be installed");
        return relay;
    }

    /// An engine that runs one script in `view`. The application chooses the view (it must be one it has reason to
    /// trust); the relay serves only the calls that come from it.
    [[nodiscard]] std::shared_ptr<Engine> engine(UI view) {
        return std::make_shared<ViewEngine>(state, std::move(view));
    }

    /// Turns the removal of the forbidden globals on or off for the runs that start from now on, for the tests that show
    /// that the policy alone refuses them.
    void hardenGlobals(bool on) noexcept {
        harden->store(on);
    }
    /// Changes what the frames of the runs that start from now on accept from their Worker, for the tests.
    void maxMessages(std::uint32_t count) noexcept {
        messages->store(count);
    }
    /// The scripts that wait for their end, for the tests.
    [[nodiscard]] std::size_t running() const {
        const std::scoped_lock lock{state->mutex};
        return state->runs.size();
    }

private:
    struct State {
        struct Run {
            std::weak_ptr<Channel> channel;
            UI                     view;
        };
        std::mutex                 mutex;
        std::map<std::string, Run> runs;

        [[nodiscard]] std::shared_ptr<Channel> reach(const UI& view, const std::string& run) {
            const std::scoped_lock lock{mutex};
            const auto             found = runs.find(run);
            if (found == runs.end() || !(found->second.view == view))
                return nullptr;  // a run the page does not own, or an ended one: nothing to tell
            return found->second.channel.lock();
        }
        void call(const UI& view, const std::string& run, std::int32_t id, std::string tool, std::string arguments) {
            const auto channel = reach(view, run);
            if (!channel)
                return;
            channel->call(std::move(tool), std::move(arguments), [view, run, id](ToolResult result) {
                try {
                    view.jsFunction("webfrontCode.result")(run,
                                                           id,
                                                           result.succeeded,
                                                           result.value.empty() ? std::string("null") : result.value,
                                                           result.code,
                                                           result.message);
                } catch (const std::exception&) {  // the page left: the execution learns it from the closing of the view
                }
            });
        }
        void log(const UI& view, const std::string& run, const std::string& text) {
            if (const auto channel = reach(view, run))
                channel->log(text);
        }
        void done(const UI& view, const std::string& run, bool ok, std::string value, std::string code, std::string message) {
            const auto channel = reach(view, run);
            if (!channel)
                return;
            if (ok)
                channel->succeed(std::move(value));
            else
                channel->fail(code.empty() ? std::string(codes::script) : code, message);
        }
        void closed(const UI& view) {
            std::vector<std::shared_ptr<Channel>> lost;
            {
                const std::scoped_lock lock{mutex};
                for (const auto& [run, entry] : runs)
                    if (entry.view == view)
                        if (auto channel = entry.channel.lock())
                            lost.push_back(std::move(channel));
            }
            for (const auto& channel : lost)
                channel->fail(codes::viewLost, "The view that ran the script went away");
        }
    };

    class ViewEngine final : public Engine {
    public:
        ViewEngine(std::shared_ptr<State> shared, UI where) : state(std::move(shared)), view(std::move(where)), run(transport::nonce().substr(0, 32)) { }
        void start(std::string script, std::weak_ptr<Channel> channel) override {
            {
                const std::scoped_lock lock{state->mutex};
                state->runs.emplace(run, typename State::Run{std::move(channel), view});
            }
            try {
                view.addScript(scripts::runner);
                view.jsFunction("webfrontCode.start")(run, script);
            } catch (...) {
                forget();
                throw;
            }
        }
        void stop() noexcept override {
            forget();
            try {
                view.jsFunction("webfrontCode.stop")(run);
            } catch (...) {  // the view is gone, and its frame with it
            }
        }

    private:
        void forget() noexcept {
            const std::scoped_lock lock{state->mutex};
            state->runs.erase(run);
        }
        std::shared_ptr<State> state;
        UI                     view;
        std::string            run;
    };

    explicit ViewRelay(Options options)
        : state(std::make_shared<State>()),
          harden(std::make_shared<std::atomic<bool>>(options.hardenGlobals)),
          messages(std::make_shared<std::atomic<std::uint32_t>>(options.maxMessages)) { }

    std::shared_ptr<State>                      state;
    std::shared_ptr<std::atomic<bool>>          harden;
    std::shared_ptr<std::atomic<std::uint32_t>> messages;
    http::RouteTable::Registration              route;
    UISubscription                              closedSubscription;
};

}  // namespace webfront::mcp::code
