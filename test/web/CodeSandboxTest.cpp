// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: Runs agent scripts in a Worker of a sandboxed frame of a real web view and checks what they reach and what they cannot (ADR-032, #948, #951).
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test of webfront/mcp/CodeView.hpp; every refusal has a witness that shows the same request reaches the server from the page

#include "../unit/McpHttpHarness.hpp"
#include "CodeEngineApp.hpp"
#include <webfront/mcp/Application.hpp>
#include <webfront/mcp/CodeTools.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace mcp       = webfront::mcp;
namespace code      = webfront::mcp::code;
namespace transport = webfront::mcp::transport;
using namespace std::chrono_literals;

using code_engine::App;
using code_engine::hiddenWindow;
using code_engine::UI;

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

long long milliseconds(std::chrono::steady_clock::duration duration) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
}

/// A second loopback listener that only counts the connections it gets: the witness of what never reaches a route, such
/// as a WebSocket, and a port the application's own origin check knows nothing of.
class Counter {
public:
    Counter() {
        auto address = transport::address(0);
        if (::bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof address) || ::listen(listener.value, 16))
            throw std::runtime_error("The counting listener cannot listen");
#ifdef _WIN32
        int size = sizeof address;
#else
        socklen_t size = sizeof address;
#endif
        if (::getsockname(listener.value, reinterpret_cast<sockaddr*>(&address), &size))
            throw std::runtime_error("The counting listener has no port");
        bound = ntohs(address.sin_port);
    }
    /// Starts counting, once a page connected. Not at construction: CEF runs main again in its subprocesses, and its zygote
    /// must have a single thread when the frontend hands it over.
    void start() {
        if (worker.joinable())
            return;
        worker = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested())
                if (transport::wait(listener.value, POLLIN, 50)) {
                    const auto peer = ::accept(listener.value, nullptr, nullptr);
                    if (peer != transport::invalid) {
                        const transport::Socket closing{peer};
                        ++accepted;
                    }
                }
        });
    }
    [[nodiscard]] unsigned short port() const noexcept {
        return bound;
    }
    [[nodiscard]] int count() const noexcept {
        return accepted.load();
    }

private:
    [[maybe_unused]] transport::Runtime runtime;
    transport::Socket                   listener{transport::createSocket()};
    std::atomic<int>                    accepted{0};
    unsigned short                      bound = 0;
    std::jthread                        worker;
};

std::string environment(const char* name) {
#ifdef _MSC_VER
    char*       value = nullptr;
    std::size_t size  = 0;
    if (_dupenv_s(&value, &size, name) || !value)
        return {};
    std::string result{value};
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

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
        if (wait.wait_for(expireAfter) != std::future_status::ready) {
            // A long delay used up is not what a test asked for: say what the page does then, so that a failure on a slow machine
            // shows whether the frame never started the script or the page was busy (#1067). The short delays of the floods are
            // expected to run out and cost nothing more.
            if (expireAfter >= 5s) {
                auto       answer  = view.jsFunction<int>("probeFrames")();
                const auto asked   = std::chrono::steady_clock::now();
                const bool replied = answer.wait_for(3s) == std::future_status::ready;
                std::cerr << "A script did not end within " << milliseconds(expireAfter) << " ms: the page "
                          << (replied ? "answered after " + std::to_string(milliseconds(std::chrono::steady_clock::now() - asked)) + " ms with "
                                            + std::to_string(answer.get()) + " frame(s)"
                                      : std::string("did not answer within 3000 ms"));
                if (replied) {
                    auto       state = view.jsFunction<std::string>("probeRuns")();
                    const auto where = state.wait_for(3s) == std::future_status::ready ? state.get() : std::string("no answer");
                    std::cerr << " [" << where << ']';
                }
                std::cerr << '\n';
            }
            execution->expire();
        }
        return wait.get();
    }

    [[nodiscard]] int frames() {
        return view.jsFunction<int>("probeFrames")().get();
    }
};

/// The requests a script tries, each of them reaching the witness of the server when it is let through.
constexpr std::string_view requests = R"JS(
const attempt = async (name, work) => {
    try {
        await Promise.race([work(), new Promise((_, reject) => setTimeout(() => reject(new Error('silent')), 3000))]);
        out[name] = 'reached';
    } catch (e) { out[name] = 'refused'; }
};
const settled = (target) => new Promise((resolve, reject) => { target.onopen = resolve; target.onerror = () => reject(new Error('refused')); });
await attempt('fetch', () => fetch(origin + '/witness/fetch'));
await attempt('xhr', () => new Promise((resolve, reject) => {
    const x = new XMLHttpRequest();
    x.open('GET', origin + '/witness/xhr');
    x.onload = resolve;
    x.onerror = () => reject(new Error('xhr'));
    x.send();
}));
await attempt('websocket', () => settled(new WebSocket(socket + '/witness/ws')));
await attempt('otherport', () => settled(new WebSocket(counted + '/socket')));
await attempt('eventsource', () => settled(new EventSource(origin + '/witness/sse')));
await attempt('import', () => import(origin + '/witness/module.js'));
await attempt('font', () => new FontFace('witness', 'url(' + origin + '/witness/font)').load());
await attempt('worker', () => new Promise((resolve, reject) => {
    const source = "fetch('" + origin + "/witness/nested').then(() => postMessage('reached'), () => postMessage('refused'));";
    const address = URL.createObjectURL(new Blob([source], {type: 'text/javascript'}));
    const worker = new Worker(address);
    worker.onmessage = (event) => event.data === 'reached' ? resolve() : reject(new Error('nested'));
    worker.onerror = () => reject(new Error('worker'));
}));
)JS";

std::string valueOf(const code::Outcome& outcome) {
    return outcome.succeeded ? outcome.value : "FAILED " + outcome.code + ": " + outcome.message;
}

void cases(Suite& suite, Witness& witness, const Counter& counter, const std::string& origin, const std::string& socket) {
    const std::string counted = "ws://127.0.0.1:" + std::to_string(counter.port());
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
    // The positive control: the page makes the requests that a script will be refused, and the server is reached.
    {
        const std::string control = "(async () => {\nconst out = {};\nconst origin = '" + origin + "', socket = '" + socket + "', counted = '" + counted
                                    + "';\n" + std::string(requests) + "window.probeControl = out;\n})();";
        suite.view.addScript(control);
        std::string reached;
        for (int i = 0; i < 100 && reached.empty(); ++i) {
            std::this_thread::sleep_for(100ms);
            reached = suite.view.jsFunction<std::string>("probeControlResult")().get();
        }
        std::cout << "control, from the page: " << reached << '\n';
        // What the server received, not what the page made of the answer: a text reply is no event stream, font or socket.
        // WebSocket upgrades never reach a route, and the policy of the application's page allows no Worker from a blob.
        for (const auto* path : {"/witness/fetch", "/witness/xhr", "/witness/sse", "/witness/module.js", "/witness/font"})
            suite.expect(witness.count(path) >= 1, std::string("the witness saw the page: ") + path);
        suite.expect(counter.count() >= 1, "the counting listener saw the page's WebSocket");
    }
    // What is refused. The policy of the document alone: the globals are left in place for this run.
    suite.relay.hardenGlobals(false);
    {
        const auto before    = witness.total("/witness/") - witness.count("/witness/page");
        const int  connected = counter.count();
        // The violations the engine reports in the Worker are the only direct sight of a refused WebSocket.
        const std::string script  = "const out = {}, violated = [];\nself.addEventListener('securitypolicyviolation', "
                                    "(e) => violated.push(e.effectiveDirective));\nconst origin = '"
                                    + origin + "', socket = '" + socket + "', counted = '" + counted + "';\n" + std::string(requests)
                                    + "await attempt('importScripts', async () => importScripts(origin + '/witness/script.js'));\n"
                                      "await attempt('indexedDB', () => new Promise((resolve, reject) => { const r = indexedDB.open('x'); r.onsuccess = "
                                      "resolve; r.onerror = () => reject(new Error('idb')); }));\n"
                                      "await attempt('caches', () => caches.open('x'));\n"
                                      "await attempt('opfs', () => navigator.storage.getDirectory());\n"
                                      "try { self.location.href = origin + '/witness/navigation'; } catch (e) { }\n"
                                      "await attempt('websocketstream', () => new WebSocketStream(socket + '/witness/wss').opened);\n"
                                      "await attempt('wasm', () => WebAssembly.instantiate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0])));\n"
                                      "await new Promise((resolve) => setTimeout(resolve, 100));\nout.violated = [...new Set(violated)].sort();\n"
                                      "return out;\n";
        const auto        outcome = suite.run(script, code::Reach::run, 40s, code::Limits{.duration = 40s});
        suite.expect(outcome.succeeded, "the attempts ran: " + valueOf(outcome));
        std::cout << "policy alone, from the script: " << outcome.value << '\n';
        for (const auto* name :
             {"fetch", "xhr", "websocket", "otherport", "eventsource", "import", "font", "worker", "importScripts", "indexedDB", "opfs", "websocketstream"})
            suite.expect(outcome.value.find(std::string("\"") + name + "\":\"refused\"") != std::string::npos,
                         std::string("refused: ") + name + " in " + outcome.value);
        // CacheStorage is not covered by the policy: an engine may let an opaque origin open a cache (WebKitGTK and WKWebView
        // do). The hardened run below removes it, and the matrix of the engines (#951) says what each one does. WebAssembly
        // is compiled or not by the engine; without imports it reaches nothing.
        std::cout << "CacheStorage, policy alone: " << (outcome.value.find("\"caches\":\"refused\"") != std::string::npos ? "refused" : "reached") << '\n';
        suite.expect(witness.total("/witness/") - witness.count("/witness/page") == before, "the server was not reached by the script");
        suite.expect(counter.count() == connected, "the script connected to no other port: " + std::to_string(counter.count() - connected));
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
    // The frame is laid out in the window, unseen and out of the pointer's way: an engine starves the process of a frame that is not
    // rendered on a busy machine (#1115).
    {
        const auto box = suite.view.jsFunction<std::string>("probeFrameBox")().get();
        suite.expect(box == "0 0 1 1 0 none", "the frame of a script is one transparent pixel of the page: " + box);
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
    // The script can post to the frame by itself. What it forges is its own result, and no more than that.
    {
        const auto forged = suite.run("self.postMessage({type: 'call', id: 1e15, tool: 'x'.repeat(200), args: '{}'});\n"
                                      "self.postMessage({type: 'call', id: 'a', tool: 5, args: {}});\nself.postMessage({type: 'log', text: 42});\n"
                                      "self.postMessage({type: 'ready'});\nself.postMessage(null);\n"
                                      "self.postMessage({type: 'done', ok: false, key: 'other', code: 'webfront.code.viewlost', message: 'forged'});\n"
                                      "await new Promise(() => { });");
        suite.expect(!forged.succeeded && forged.code == code::codes::script && forged.message == "forged",
                     "a forged failure is a failure of the script: " + valueOf(forged));
        const auto text = suite.run("self.postMessage({type: 'done', ok: true, value: '}{'});\nawait new Promise(() => { });");
        suite.expect(!text.succeeded && text.code == webfront::bridge_code::malformed, "a forged result that is not JSON: " + valueOf(text));
        const auto deep = suite.run("self.postMessage({type: 'done', ok: true, value: '['.repeat(200000)});\nawait new Promise(() => { });");
        suite.expect(!deep.succeeded && deep.code == webfront::bridge_code::malformed, "a forged result nested too deep: " + valueOf(deep));
        const auto next = suite.run("return 5;");
        suite.expect(next.succeeded && next.value == "5", "the next script runs after forged messages: " + valueOf(next));
    }
    // Floods of messages: the delay still ends the script and the page answers afterwards.
    {
        for (const auto& [name, script] : {
                 std::pair{   "logs",
                           "for (let i = 0; i < 200000; ++i) self.postMessage({type: 'log', text: 'x'});\n"
                           "await new Promise(() => { });"                            },
                 std::pair{  "calls",
                           "for (let i = 1; i <= 100000; ++i) self.postMessage({type: 'call', id: i, tool: 'measure', args: "
                           "'{\"pin\":1}'});\nawait new Promise(() => { });"          },
                 std::pair{"endless", "while (true) self.postMessage({type: 'junk'});"}
        }) {
            const auto start   = std::chrono::steady_clock::now();
            const auto outcome = suite.run(script, code::Reach::run, 1s);
            const auto ended   = std::chrono::steady_clock::now();
            suite.expect(!outcome.succeeded, std::string("a flood of ") + name + " ends: " + valueOf(outcome));
            suite.expect(suite.frames() == 0, std::string("the frame of a flood of ") + name + " is gone");
            const auto answered = std::chrono::steady_clock::now();
            const auto next     = suite.run("return 6;");
            suite.expect(next.succeeded && next.value == "6", std::string("the next script runs after a flood of ") + name + ": " + valueOf(next));
            std::cout << "flood of " << name << ": ended " << outcome.code << " after " << milliseconds(ended - start) << " ms, page answered in "
                      << milliseconds(answered - ended) << " ms\n";
        }
    }
    // What a script posts is bounded where the frame receives it: past the bound the Worker is stopped and the run ends at once,
    // not at its delay, and what it left in the queue is short (#1067).
    {
        // A low bound, so that the check does not depend on how fast the engine delivers messages: on the Windows runner the frame had
        // not counted 40 000 of them after 10 s, while the page answered at once.
        suite.relay.maxMessages(500);
        const auto start   = std::chrono::steady_clock::now();
        const auto outcome = suite.run("for (let i = 0; i < 3000; ++i) self.postMessage({type: 'junk'});\nawait new Promise(() => { });",
                                       code::Reach::run,
                                       10s);
        suite.relay.maxMessages(code::scripts::defaultMaxMessages);
        suite.expect(!outcome.succeeded && outcome.code == code::codes::limit && outcome.message.find("messages") != std::string::npos,
                     "a script that posts without end is stopped by the frame: " + valueOf(outcome));
        suite.expect(std::chrono::steady_clock::now() - start < 8s, "it is stopped before its delay");
        suite.expect(suite.frames() == 0, "the frame of the script that posted without end is gone");
        const auto next = suite.run("return 8;");
        suite.expect(next.succeeded && next.value == "8", "the next script runs after the posts: " + valueOf(next));
    }
    // Memory: nothing bounds it. The probe allocates up to a size of its own, then records how far the engine let it go. The
    // default is modest so that an ordinary run does not weigh on the machine; WEBFRONT_CODE_MEMORY_MIB asks for more.
    {
        const std::string asked   = environment("WEBFRONT_CODE_MEMORY_MIB");
        const std::string size    = asked.empty() ? "256" : asked;
        const auto        start   = std::chrono::steady_clock::now();
        const auto        outcome = suite.run(
            "const keep = [];\ntry { while (keep.length * 64 < " + size
                + ") keep.push(new Uint8Array(64 << 20).fill(1)); }\ncatch (e) { return {mib: keep.length * 64, stopped: e.name}; }\n"
                  "return {mib: keep.length * 64, stopped: null};",
            code::Reach::run,
            60s,
            code::Limits{.duration = 60s});
        std::cout << "memory, asked " << size << " MiB: " << valueOf(outcome) << " in " << milliseconds(std::chrono::steady_clock::now() - start) << " ms\n";
        suite.expect(suite.frames() == 0, "the frame of the allocating script is gone");
        const auto next = suite.run("return 7;");
        suite.expect(next.succeeded && next.value == "7", "the next script runs after the allocation: " + valueOf(next));
    }
    // What a script costs through the real bridge: a whole run, then one call after the other.
    {
        std::vector<long long> runs;
        for (int i = 0; i < 5; ++i) {
            const auto start = std::chrono::steady_clock::now();
            const auto empty = suite.run("return 1;");
            runs.push_back(milliseconds(std::chrono::steady_clock::now() - start));
            suite.expect(empty.succeeded, "an empty script: " + valueOf(empty));
        }
        std::ranges::sort(runs);
        const auto calls = suite.run("const start = performance.now();\nfor (let i = 0; i < 100; ++i) await tools.measure({pin: 1});\n"
                                     "return Math.round(performance.now() - start);");
        suite.expect(calls.succeeded, "100 calls one after the other: " + valueOf(calls));
        std::cout << "latency: a whole empty run " << runs[2] << " ms (median of 5, " << runs.front() << " to " << runs.back() << "), 100 calls in "
                  << calls.value << " ms\n";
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

int runCodeSandbox(int argc, char** argv) {
    hiddenWindow = argc > 1 && std::string_view(argv[1]) == "--hidden";
#if !defined(WEBFRONT_TEST_HIDDEN_VIEW)
    if (hiddenWindow) {
        std::cerr << "This frontend has no hidden window\n";
        return 2;
    }
#elif defined(__APPLE__)
    if (hiddenWindow) {
        // A hidden WKWebView needs macOS 14 (docs/WKWEBVIEW.md): 77 is the skip code of the case.
        if (!__builtin_available(macOS 14.0, *)) {
            std::cout << "A hidden WKWebView needs macOS 14 or later: skipped\n";
            return 77;
        }
    }
#endif
    std::cout << std::unitbuf;        // a run that CTest kills still says how far it went
    try {
        std::atomic<int> failed{-1};  // a page that never starts is a failure
        Witness          witness;
        Counter          counter;
        {
            // The application's own page may connect to the counting listener, so that it is the sandbox that refuses it.
            App app{
                webfront::WebFrontConfig{.port          = "0",
                                         .contentPolicy = {.contentSecurityPolicy = "default-src 'self'; connect-src 'self' ws://127.0.0.1:* "
                                                                                    "http://127.0.0.1:*; script-src 'self' 'unsafe-inline' "
                                                                                    "'wasm-unsafe-eval'; object-src 'none'; base-uri 'self'"}}
            };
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
                // A script is given a type the engine runs, so that only a refusal keeps it from running.
                const bool module = std::string_view(request.path).ends_with(".js");
                return webfront::http::textReply(webfront::http::Response::ok,
                                                 module ? "self.witnessed = true;" : "reached",
                                                 module ? "text/javascript; charset=utf-8" : "text/plain; charset=utf-8");
            });
            std::optional<Suite> suite;
            std::jthread         worker;
            app.onUIStarted([&](UI ui) {
                counter.start();
                ui.addScript(
                    "window.probeFrames = () => window.webfrontCode ? window.webfrontCode.running() : 0;"
                    "window.probeFrameBox = () => window.frameBox || 'no frame';"
                    "new MutationObserver((changes) => { for (const change of changes) for (const node of change.addedNodes) if (node.nodeName === 'IFRAME') {"
                    " const box = node.getBoundingClientRect(), style = getComputedStyle(node);"
                    " window.frameBox = [box.left, box.top, box.width, box.height, style.opacity, style.pointerEvents].join(' '); } })"
                    ".observe(document, {childList: true, subtree: true});"
                    "window.probeRuns = () => window.webfrontCode ? window.webfrontCode.describe() : '';"
                    "window.probeControlResult = () => window.probeControl ? JSON.stringify(window.probeControl) : '';"
                    "window.probeEngine = () => navigator.userAgent + ' | ' + document.visibilityState;"
                    "fetch('/witness/page').catch(() => { });");
                if (suite)
                    return;
                suite.emplace(app, *service, runner, ui);
                const std::string origin = "http://127.0.0.1:" + std::string(app.port());
                const std::string socket = "ws://127.0.0.1:" + std::string(app.port());
                worker                   = std::jthread([&, origin, socket] {
                    try {
                        std::this_thread::sleep_for(300ms);  // the first fetch of the page reaches the server
                        std::cout << "engine: " << suite->view.jsFunction<std::string>("probeEngine")().get() << " | window "
                                  << (hiddenWindow ? "hidden" : "visible") << '\n';
                        cases(*suite, witness, counter, origin, socket);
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
