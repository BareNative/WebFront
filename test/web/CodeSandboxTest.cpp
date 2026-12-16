// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: Runs agent scripts in a Worker of a sandboxed frame of a real web view and checks what they reach and what they cannot (ADR-032, #948).
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test of webfront/mcp/CodeView.hpp; every refusal has a witness that shows the same request reaches the server from the page

#include "../unit/McpHttpHarness.hpp"
#include <webfront/mcp/Application.hpp>
#include <webfront/mcp/CodeTools.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace {

namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;
using namespace std::chrono_literals;

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS>, WEBFRONT_TEST_FRONTEND>;
using UI  = App::UI;

struct Probe {
    int pin{};
};

}  // namespace

template <>
struct webfront::bridge::Struct<Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &Probe::pin)};
};

namespace {

/// How many times the server was reached, by path: the witness that a refused request would have arrived.
class Witness {
public:
    void hit(std::string path) {
        const std::scoped_lock lock{mutex};
        ++hits[std::move(path)];
    }
    [[nodiscard]] int count(const std::string& path) {
        const std::scoped_lock lock{mutex};
        const auto             found = hits.find(path);
        return found == hits.end() ? 0 : found->second;
    }
    [[nodiscard]] int total(std::string_view prefix) {
        const std::scoped_lock lock{mutex};
        int                    sum = 0;
        for (const auto& [path, count] : hits)
            if (path.starts_with(prefix))
                sum += count;
        return sum;
    }

private:
    std::mutex                 mutex;
    std::map<std::string, int> hits;
};

webfront::Task invoke(std::function<void()> work) {
    work();
    co_return;
}

struct Suite {
    Suite(App& application, mcp::Service& serving, code::ScriptRunner<App>& running, UI where)
        : app(application), service(serving), runner(running), relay(running.views()), view(std::move(where)) { }
    App&                     app;
    mcp::Service&            service;
    code::ScriptRunner<App>& runner;
    code::ViewRelay<App>&    relay;
    UI                       view;
    std::vector<std::string> failures;
    int                      checks = 0;

    void expect(bool condition, const std::string& what) {
        ++checks;
        if (!condition) {
            failures.push_back(what);
            std::cerr << "FAILED: " << what << '\n';
        }
    }

    /// Runs `script` in a new frame of the view and waits for its end; `expireAfter` is the delay the owner would give it.
    code::Outcome run(std::string script, code::Reach reach = code::Reach::run, std::chrono::milliseconds expireAfter = 20s, code::Limits limits = {}) {
        auto                             ended = std::make_shared<std::promise<code::Outcome>>();
        auto                             wait  = ended->get_future();
        std::shared_ptr<code::Execution> execution;
        std::promise<void>               started;
        app.spawn(invoke([&] {
            execution = code::Execution::start(service.shared(),
                                               relay.engine(view),
                                               {
                                                   .script  = std::move(script),
                                                   .reach   = reach,
                                                   .limits  = limits,
                                                   .context = mcp::Call{.tool = "code_run", .session = 1, .client = "test", .visibility = {}}
            },
                                               [ended](code::Outcome outcome) {
                                                   ended->set_value(std::move(outcome));
                                               });
            started.set_value();
        }));
        started.get_future().wait();
        if (wait.wait_for(expireAfter) != std::future_status::ready)
            execution->expire();
        return wait.get();
    }

    [[nodiscard]] int frames() {
        return view.jsFunction<int>("probeFrames")().get();
    }
};

std::string valueOf(const code::Outcome& outcome) {
    return outcome.succeeded ? outcome.value : "FAILED " + outcome.code + ": " + outcome.message;
}

void cases(Suite& suite, Witness& witness, const std::string& origin, const std::string& socket) {
    // The tools reach the script, in parallel, and its log and result come back.
    {
        const auto outcome = suite.run(
            "const [a, b] = await Promise.all([tools.measure({pin: 4}), tools.measure({pin: 5})]);\nconsole.log('hello', 3);\nreturn {a, b};");
        suite.expect(outcome.succeeded && outcome.value == R"({"a":{"value":8},"b":{"value":10}})", "parallel calls: " + valueOf(outcome));
        suite.expect(outcome.log == "hello 3\n" && outcome.calls == 2, "the log and the number of calls: [" + outcome.log + "]");
    }
    // The error of a tool reaches the script with its code and it goes on.
    {
        const auto outcome = suite.run("try { await tools.explode(); } catch (e) { return [e.name, e.code, e.message]; }");
        suite.expect(outcome.succeeded && outcome.value == R"(["ToolError","bench:overheated","The probe overheated"])", "a caught error: " + valueOf(outcome));
    }
    // A write cut in the middle of a script: the next write is refused and the reads go on.
    {
        suite.service.setWritesAllowed(false);
        const auto outcome = suite.run("const out = {};\ntry { await tools.set_stage({pin: 1}); } catch (e) { out.code = e.code; }\nout.read = (await "
                                       "tools.measure({pin: 3})).value;\nreturn out;");
        suite.service.setWritesAllowed(true);
        suite.expect(outcome.succeeded && outcome.value == R"({"code":"webfront.denied","read":6})", "the write switch: " + valueOf(outcome));
    }
    // A script that may only read does not reach a tool that writes, nor the tool of a view.
    {
        const auto outcome = suite.run("const out = [];\nfor (const tool of ['set_stage', 'panel', 'absent'])\n    try { await tools[tool]({pin: 1}); "
                                       "out.push('called'); } catch (e) { out.push(e.code); }\nreturn out;",
                                       code::Reach::read);
        suite.expect(outcome.succeeded && outcome.value == R"(["webfront.notFound","webfront.notFound","webfront.notFound"])",
                     "the reach of a reading script: " + valueOf(outcome));
    }
    // What is refused. The policy of the document alone: the globals are left in place for this run.
    suite.relay.hardenGlobals(false);
    suite.expect(witness.total("/witness/page") >= 1, "the witness: the page itself reaches the server");
    {
        const std::string script =
            "const out = {};\n"
            "const attempt = async (name, work) => { try { await work(); out[name] = 'reached'; } catch (e) { out[name] = 'refused'; } };\n"
            "const origin = '"
            + origin + "', socket = '" + socket
            + "';\n"
              "await attempt('fetch', () => fetch(origin + '/witness/fetch'));\n"
              "await attempt('xhr', () => new Promise((resolve, reject) => { const x = new XMLHttpRequest(); x.open('GET', origin + '/witness/xhr'); x.onload "
              "= resolve; x.onerror = () => reject(new Error('xhr')); x.send(); }));\n"
              "await attempt('websocket', () => new Promise((resolve, reject) => { const w = new WebSocket(socket + '/witness/ws'); w.onopen = resolve; "
              "w.onerror = () => reject(new Error('ws')); w.onclose = () => reject(new Error('ws')); }));\n"
              "await attempt('eventsource', () => new Promise((resolve, reject) => { const s = new EventSource(origin + '/witness/sse'); s.onopen = resolve; "
              "s.onerror = () => reject(new Error('sse')); }));\n"
              "await attempt('importScripts', async () => importScripts(origin + '/witness/script.js'));\n"
              "await attempt('indexedDB', () => new Promise((resolve, reject) => { const r = indexedDB.open('x'); r.onsuccess = resolve; r.onerror = () => "
              "reject(new Error('idb')); }));\n"
              "await attempt('caches', () => caches.open('x'));\n"
              "return out;\n";
        const auto outcome = suite.run(script);
        suite.expect(outcome.succeeded, "the attempts ran: " + valueOf(outcome));
        for (const auto& name : {"fetch", "xhr", "websocket", "eventsource", "importScripts", "indexedDB"})
            suite.expect(outcome.value.find(std::string("\"") + name + "\":\"refused\"") != std::string::npos,
                         std::string("refused: ") + name + " in " + outcome.value);
        // CacheStorage is not covered by the policy: an engine may let an opaque origin open a cache (WebKitGTK does). The
        // hardened run below removes it, and the matrix of the engines (#951) says what each one does.
        std::cout << "CacheStorage, policy alone: " << (outcome.value.find("\"caches\":\"refused\"") != std::string::npos ? "refused" : "reached") << '\n';
        suite.expect(witness.total("/witness/fetch") + witness.total("/witness/xhr") + witness.total("/witness/ws") + witness.total("/witness/sse")
                             + witness.total("/witness/script")
                         == 0,
                     "the server was not reached by the script");
    }
    suite.relay.hardenGlobals(true);
    {
        const auto outcome = suite.run("return ['fetch', 'XMLHttpRequest', 'WebSocket', 'EventSource', 'importScripts', 'indexedDB', 'caches', "
                                       "'Worker'].map((name) => typeof self[name]);");
        suite.expect(outcome.succeeded
                         && outcome.value == R"(["undefined","undefined","undefined","undefined","undefined","undefined","undefined","undefined"])",
                     "the hardened globals: " + valueOf(outcome));
    }
    // Neither the page, nor its document, nor its bridge, nor the storage.
    {
        const auto outcome = suite.run("return [typeof window, typeof document, typeof webFront, typeof parent, typeof top, typeof localStorage, typeof "
                                       "sessionStorage, typeof cppFunction, typeof location.href];");
        suite.expect(outcome.succeeded
                         && outcome.value == R"(["undefined","undefined","undefined","undefined","undefined","undefined","undefined","undefined","string"])",
                     "no page, document, bridge or storage: " + valueOf(outcome));
    }
    // An endless loop is stopped by the owner, the frame goes, the page answers at once and the next script runs.
    {
        const auto outcome = suite.run("while (true) { }", code::Reach::run, 600ms);
        suite.expect(!outcome.succeeded && outcome.code == webfront::bridge_code::timeout, "an endless loop ends at its delay: " + valueOf(outcome));
        const auto before = std::chrono::steady_clock::now();
        suite.expect(suite.frames() == 0, "the frame of the stopped script is gone");
        suite.expect(std::chrono::steady_clock::now() - before < 2s, "the page answers while no script runs");
        const auto next = suite.run("return 1 + 1;");
        suite.expect(next.succeeded && next.value == "2", "the next script runs: " + valueOf(next));
    }
    // The text of a script is data: closing the wrapper does not run anything before the setup of the Worker, and on an
    // engine where the policy alone does not cover CacheStorage, the removal of the globals still holds.
    {
        const auto inject = suite.run("}, false); await caches.open('x'); workerMain(async (tools, console) => {");
        suite.expect(!inject.succeeded && inject.code == code::codes::script, "a script that tries to close its wrapper is a script error: " + valueOf(inject));
        // The getter on the prototype of the global object is gone as well: nothing is left to take and call on `self`.
        const auto chain = suite.run(
            "const found = [];\nfor (let p = self; p; p = Object.getPrototypeOf(p))\n  for (const name of ['caches', 'indexedDB', 'fetch', 'WebSocket']) {\n"
            "    const d = Object.getOwnPropertyDescriptor(p, name);\n    if (d && (d.get || typeof d.value === 'function')) found.push(name);\n  }\nreturn "
            "found;");
        suite.expect(chain.succeeded && chain.value == "[]", "no capability is left on the prototype chain: " + valueOf(chain));
        const auto after = suite.run("return typeof caches;");
        suite.expect(after.succeeded && after.value == "\"undefined\"", "caches are still removed after it: " + valueOf(after));
    }
    // What the page relays is refused when it is over its bound, not cut into a valid-looking result.
    {
        const auto huge = suite.run("return 'x'.repeat(5 * 1024 * 1024);");
        suite.expect(!huge.succeeded && huge.code == code::codes::limit, "a result of 5 MiB: " + valueOf(huge));
        const auto longLine = suite.run("console.log('z'.repeat(10000));\nreturn 1;");
        suite.expect(longLine.succeeded && longLine.log.find("[line cut]") != std::string::npos, "a long line says it was cut");
    }
    // What a script may send back is bounded where it is received, whatever the engine does with the message.
    {
        const auto big = suite.run("return 'x'.repeat(2 * 1024 * 1024);");
        suite.expect(!big.succeeded && big.code == code::codes::limit, "a result over its limit: " + valueOf(big));
        const auto flood = suite.run("for (let i = 0; i < 20000; ++i) console.log('line ' + i + ' ' + 'y'.repeat(100));\nreturn 'done';");
        suite.expect(flood.succeeded && flood.logCut && flood.log.size() <= 16 * 1024 + 64,
                     "a log over its limit is cut and says so: " + std::to_string(flood.log.size()));
        const auto many = suite.run(
            "const out = [];\nfor (let i = 0; i < 300; ++i) out.push(tools.measure({pin: 1}));\nreturn (await Promise.all(out)).length;");
        // The page relay refuses what it would have to hold (a tool error the script does not catch) or C++ ends the run first,
        // according to which comes first on that engine: both end it, and nothing runs on.
        suite.expect(!many.succeeded && (many.code == code::codes::limit || many.message.find("too many calls") != std::string::npos),
                     "more calls than the limit: " + valueOf(many));
        // One call after the other never has many in progress: it is the total that ends it.
        const auto sequence = suite.run("let sum = 0;\nfor (let i = 0; i < 300; ++i) sum += await tools.measure({pin: 1});\nreturn sum;");
        suite.expect(!sequence.succeeded && sequence.code == code::codes::limit && sequence.message.find("calls") != std::string::npos,
                     "more calls than the limit, one after the other: " + valueOf(sequence));
        const auto next = suite.run("return 3;");
        suite.expect(next.succeeded && next.value == "3", "the next script runs after the limits: " + valueOf(next));
    }
    // What the script cannot return, throws or cannot be parsed.
    {
        const auto cyclic = suite.run("const a = {};\na.self = a;\nreturn a;");
        suite.expect(!cyclic.succeeded && cyclic.code == code::codes::script && cyclic.message.find("serialized") != std::string::npos,
                     "a result that is not JSON: " + valueOf(cyclic));
        const auto none = suite.run("const nothing = 1;");
        suite.expect(none.succeeded && none.value == "null", "no result is null: " + valueOf(none));
        const auto thrown = suite.run("throw new Error('boom');");
        suite.expect(!thrown.succeeded && thrown.code == code::codes::script && thrown.message == "Error: boom", "a script that throws: " + valueOf(thrown));
        const auto broken = suite.run("return (");
        suite.expect(!broken.succeeded && broken.code == code::codes::script, "a script that does not parse: " + valueOf(broken));
        const auto arguments = suite.run("const a = {};\na.self = a;\ntry { await tools.measure(a); } catch (e) { return e.code; }");
        suite.expect(arguments.succeeded && arguments.value == R"("webfront.malformed")", "arguments that are not JSON: " + valueOf(arguments));
    }
    suite.expect(suite.frames() == 0 && suite.relay.running() == 0, "no frame and no run are left");
    // The view that proves itself is the one that is picked: a visible window of this application.
    {
        const auto picked = suite.runner.pick();
        suite.expect(picked.has_value() && picked->id() == suite.view.id(), "the view with the proof of the launch is picked");
    }
    // Through the runner, a script runs in that view as in the direct case.
    {
        auto ended = std::make_shared<std::promise<code::Outcome>>();
        auto wait  = ended->get_future();
        suite.runner.run(
            {
                .script  = "return await tools.measure({pin: 7});",
                .reach   = code::Reach::run,
                .limits  = {},
                .context = mcp::Call{.tool = "code_run", .session = 1, .client = "test", .visibility = {}}
        },
            [ended](code::Outcome outcome) {
                ended->set_value(std::move(outcome));
            });
        const bool ready = wait.wait_for(10s) == std::future_status::ready;
        suite.expect(ready && wait.get().value == R"({"value":14})", "a script started by the runner");
    }
    // The runner keeps the clock: a script that never ends is stopped at the duration of its limits, with nobody to expire it.
    {
        auto         ended = std::make_shared<std::promise<code::Outcome>>();
        auto         wait  = ended->get_future();
        code::Limits quick;
        quick.duration = 400ms;
        suite.runner.run(
            {
                .script  = "while (true) { }",
                .reach   = code::Reach::run,
                .limits  = quick,
                .context = mcp::Call{.tool = "code_run", .session = 1, .client = "test", .visibility = {}}
        },
            [ended](code::Outcome outcome) {
                ended->set_value(std::move(outcome));
            });
        const bool ready   = wait.wait_for(10s) == std::future_status::ready;
        const auto outcome = ready ? wait.get() : code::Outcome{};
        suite.expect(ready && !outcome.succeeded && outcome.code == webfront::bridge_code::timeout,
                     "the runner stops a script at its duration: " + valueOf(outcome));
        suite.expect(suite.frames() == 0, "and its frame goes");
        const auto next = suite.run("return 4;");
        suite.expect(next.succeeded && next.value == "4", "the next script runs: " + valueOf(next));
    }
    // An MCP client runs a script through code_run, as an agent does: the answer carries the value and the log, the calls are
    // reported as nested, and a script that throws is a tool error with the code of the script.
    {
        const auto url     = suite.service.url();
        const auto port    = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        const auto token   = suite.service.clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        const auto hello   = std::string(webfront::test::mcp::initialize);
        const auto session = "Mcp-Session-Id: " + webfront::test::mcp::openSession(port, token, hello) + "\r\n";
        const auto call    = [&](std::string_view name, std::string_view arguments) {
            return webfront::test::mcp::roundTrip(port,
                                                  webfront::test::mcp::post(port,
                                                                            token,
                                                                            "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\""
                                                                                + std::string(name) + "\",\"arguments\":" + std::string(arguments) + "}}",
                                                                            session))
                .body;
        };
        const auto good = call(
            "code_run",
            R"({"script":"console.log('seen'); const r = await Promise.all([tools.measure({pin: 1}), tools.measure({pin: 2})]); return r.map((x) => x.value);"})");
        suite.expect(good.find(R"("value":[2,4])") != std::string::npos && good.find("seen") != std::string::npos
                         && good.find(R"("calls":2)") != std::string::npos,
                     "code_run through MCP: " + good);
        const auto bad = call("code_run", R"({"script":"throw new Error('nope');"})");
        suite.expect(bad.find("\"isError\":true") != std::string::npos && bad.find("webfront.code.script") != std::string::npos
                         && bad.find("nope") != std::string::npos,
                     "a script that throws through MCP: " + bad);
        const auto nested = call("code_run", R"({"script":"try { await tools.code_run({script: 'return 1'}); } catch (e) { return e.code; }"})");
        suite.expect(nested.find("webfront.notFound") != std::string::npos, "a script cannot start a script: " + nested);
        const auto timed = call("code_read", R"({"script":"try { await tools.set_stage({pin: 1}); } catch (e) { return e.code; }"})");
        suite.expect(timed.find("webfront.notFound") != std::string::npos, "a reading script does not reach a tool that writes: " + timed);
    }
    // The page that reloads while a script runs loses it: the owner is told at once, with the code of the loss.
    {
        auto ended = std::make_shared<std::promise<code::Outcome>>();
        auto wait  = ended->get_future();
        suite.runner.run(
            {
                .script  = "await new Promise((resolve) => setTimeout(resolve, 60000));",
                .reach   = code::Reach::run,
                .limits  = {},
                .context = mcp::Call{.tool = "code_run", .session = 1, .client = "test", .visibility = {}}
        },
            [ended](code::Outcome outcome) {
                ended->set_value(std::move(outcome));
            });
        std::this_thread::sleep_for(500ms);
        suite.view.addScript("location.reload();");
        const bool ready   = wait.wait_for(10s) == std::future_status::ready;
        const auto outcome = ready ? wait.get() : code::Outcome{};
        suite.expect(ready && !outcome.succeeded && outcome.code == code::codes::viewLost,
                     "a reload ends the script with the loss of the view: " + valueOf(outcome));
    }
}

}  // namespace

int runCodeSandbox() {
    try {
        std::atomic<int> failed{0};
        Witness          witness;
        {
            App app{webfront::WebFrontConfig{.port = "0"}};
            app.mcpTool(
                "measure",
                [](const Probe& probe) {
                    return probe.pin * 2;
                },
                mcp::expose{.model = true, .readOnly = true, .description = "Measure a pin"});
            app.mcpTool(
                "set_stage",
                [](const Probe& probe) {
                    return probe.pin;
                },
                mcp::expose{.model = true, .description = "Apply a stage"});
            app.mcpTool(
                "explode",
                []() -> int {
                    throw webfront::BridgeError("bench:overheated", "The probe overheated");
                },
                mcp::expose{.model = true, .readOnly = true, .description = "Fails with a code of its own"});
            app.mcpTool("panel", [](const Probe&) { }, mcp::expose{.app = true, .description = "Only a view calls it"});
            auto tools   = code::CodeTools<App>::enable(app);
            auto service = mcp::serve(app, {.name = "sandbox", .offerTool = tools->offer()});
            tools->attach(*service);
            auto&                runner = tools->scripts();
            const auto           route  = app.addRoute("/witness/", [&witness](const webfront::http::RouteRequest& request) {
                witness.hit(std::string(request.path));
                return webfront::http::textReply(webfront::http::Response::ok, "reached");
            });
            std::optional<Suite> suite;
            std::jthread         worker;
            app.onUIStarted([&](UI ui) {
                ui.addScript("window.probeFrames = () => window.webfrontCode ? window.webfrontCode.running() : 0; fetch('/witness/page').catch(() => { });");
                if (suite)
                    return;
                suite.emplace(app, *service, runner, ui);
                const std::string origin = "http://127.0.0.1:" + std::string(app.port());
                const std::string socket = "ws://127.0.0.1:" + std::string(app.port());
                worker                   = std::jthread([&, origin, socket] {
                    try {
                        std::this_thread::sleep_for(300ms);  // the first fetch of the page reaches the server
                        cases(*suite, witness, origin, socket);
                    } catch (const std::exception& error) {
                        suite->failures.push_back(std::string("exception: ") + error.what());
                    }
                    failed = static_cast<int>(suite->failures.size());
                    std::cout << suite->checks << " checks, " << suite->failures.size() << " failed\n";
                    app.requestClose();
                });
            });
            app.show();
            worker = {};
        }
        return failed == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
