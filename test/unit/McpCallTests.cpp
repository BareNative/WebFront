// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: The life of an MCP call: ResultTask tools, each cause of a stop, the drain at shutdown and the write switch (ADR-030 section 7).
// Thread: thread-safe | Alloc: unrestricted
// LLM: real loopback sockets; a waiting tool is observed through its start and the destruction of its frame

#include "McpHttpHarness.hpp"
#include <webfront/mcp/Application.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::test::mcp;

namespace mcpcalltests {
namespace mcp = webfront::mcp;
using namespace std::chrono_literals;

struct Probe {
    int pin{};
};

bool eventually(auto&& condition) {
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

/// What a waiting tool shows: that it started, and that its frame is gone. `release` lets it finish.
struct Watch {
    std::atomic<int>  started{0};
    std::atomic<int>  gone{0};
    std::atomic<int>  finished{0};
    std::atomic<bool> release{false};
};
struct Gone {
    Watch& watch;
    explicit Gone(Watch& observed) : watch(observed) { }
    Gone(const Gone&) = delete;
    ~Gone() {
        ++watch.gone;
    }
};

webfront::ResultTask<int> waitForRelease(webfront::WebFront& app, Watch& watch) {
    const Gone gone{watch};
    ++watch.started;
    while (!watch.release)
        co_await app.resumeAfter(2ms);  // a stop request ends the tool here
    ++watch.finished;
    co_return 7;
}

webfront::Task idleTask() {
    co_return;
}

webfront::ResultTask<int> stoppedByItself() {
    co_await stdexec::just_stopped();
    co_return 1;
}

struct Running {
    webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
    std::thread        server;
    void               start() {
        server = std::thread([this] {
            app.run();
        });
    }
    void stop() {
        app.stop();
        if (server.joinable())
            server.join();
    }
    ~Running() {
        stop();
    }
};

struct Client {
    unsigned short port;
    std::string    token;
    std::string    session;
    explicit Client(const mcp::Service& service) {
        const auto url = service.url();
        port           = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        token          = service.clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        session        = "Mcp-Session-Id: " + openSession(port, token) + "\r\n";
    }
    [[nodiscard]] std::string send(std::string_view body) const {
        return roundTrip(port, post(port, token, body, session)).body;
    }
    [[nodiscard]] std::string call(std::string_view name, std::string_view arguments = "{}", unsigned id = 7) const {
        return send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + std::string(name)
                    + "\",\"arguments\":" + std::string(arguments) + "}}");
    }
    [[nodiscard]] std::future<std::string> later(std::string name, unsigned id = 7) const {
        return std::async(std::launch::async, [this, name = std::move(name), id] {
            return call(name, "{}", id);
        });
    }
    /// A request whose id is given as it is written on the wire.
    [[nodiscard]] std::future<std::string> laterWithId(std::string name, std::string id) const {
        return std::async(std::launch::async, [this, name = std::move(name), id = std::move(id)] {
            return send("{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + name + "\",\"arguments\":{}}}");
        });
    }
    [[nodiscard]] int cancelWithId(std::string_view id) const {
        return roundTrip(port,
                         post(port,
                              token,
                              "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":" + std::string(id) + "}}",
                              session))
            .status;
    }
    [[nodiscard]] int cancel(unsigned id) const {
        return roundTrip(port,
                         post(port,
                              token,
                              "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":" + std::to_string(id) + "}}",
                              session))
            .status;
    }
};

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}
bool answered(std::future<std::string>& call) {
    return call.wait_for(10s) == std::future_status::ready;
}
}  // namespace mcpcalltests

template <>
struct webfront::bridge::Struct<mcpcalltests::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &mcpcalltests::Probe::pin)};
};

const Scenario mcpDeferredTools{"A tool may answer later with a ResultTask", [] {
                                    using namespace mcpcalltests;
                                    Running running;
                                    auto&   app  = running.app;
                                    int     done = 0;
                                    app.cppFunction(
                                        "measure",
                                        [&app](Probe probe) -> webfront::ResultTask<int> {
                                            co_await app.resumeAfter(5ms);
                                            co_return probe.pin * 2;
                                        },
                                        webfront::callers::anyone,
                                        mcp::expose{.model = true, .readOnly = true, .description = "Measure later"});
                                    app.cppFunction(
                                        "byReference",
                                        [&app](const Probe& probe) -> webfront::ResultTask<int> {
                                            co_await app.resumeAfter(5ms);
                                            co_return probe.pin;  // the page's arguments are gone by now: the copy is the coroutine's
                                        },
                                        webfront::callers::anyone,
                                        mcp::expose{.model = true, .readOnly = true, .description = "Shared, by reference"});
                                    app.mcpTool(
                                        "note",
                                        [&](const mcp::Call& call, const Probe& probe) -> webfront::ResultTask<void> {
                                            co_await app.resumeAfter(5ms);
                                            done = call.tool == "note" ? probe.pin : -1;  // both outlive the wait
                                        },
                                        mcp::expose{.model = true, .description = "Note later"});
                                    app.mcpTool(
                                        "fail",
                                        [&]() -> webfront::ResultTask<int> {
                                            co_await app.resumeAfter(5ms);
                                            if (done != -2)  // always: MSVC wants a co_return the compiler can reach
                                                throw webfront::BridgeError("bench:lost", "the probe moved");
                                            co_return 0;
                                        },
                                        mcp::expose{.model = true, .description = "Fail later"});
                                    const auto service = mcp::serve(app, {.name = "bench"});
                                    running.start();
                                    const Client client{*service};
                                    then("its result, its acknowledgement and its failure are those of the task", [&] {
                                        check(contains(client.call("measure", R"({"pin":21})"), R"("structuredContent":{"value":42})"));
                                        check(contains(client.call("note", R"({"pin":9})"), "Done."));
                                        check(contains(client.call("fail"), R"("code":"bench:lost")"));
                                        check(contains(client.call("measure", R"({"pin":"x"})"), "webfront.malformed"));
                                        running.stop();
                                        check(done == 9);
                                    });
                                }};

const Scenario mcpCallStops{"A waiting call is stopped by its cancellation, its session, its service or its delay", [] {
                                using namespace mcpcalltests;
                                Running                  running;
                                Watch                    watch;
                                std::mutex               mutex;
                                std::vector<std::string> codes;
                                running.app.mcpTool(
                                    "wait",
                                    [&] {
                                        return waitForRelease(running.app, watch);
                                    },
                                    mcp::expose{.model = true, .description = "Wait"});
                                const auto service = mcp::serve(running.app, {.name = "bench", .onCall = [&](const mcp::CallReport& report) {
                                                                                  const std::scoped_lock lock{mutex};
                                                                                  codes.push_back(report.code);
                                                                              }});
                                running.start();
                                const Client client{*service};
                                const auto   stopped = [&](std::future<std::string>& call, std::string_view code) {
                                    require(answered(call));
                                    check(contains(call.get(), code));
                                    check(eventually([&] {
                                        return watch.gone == 1;
                                    }));
                                    check(watch.finished == 0);
                                    check(eventually([&] {
                                        const std::scoped_lock lock{mutex};
                                        return codes.size() == 1 && codes.front() == code;
                                    }));
                                };
                                const auto started = [&] {
                                    return eventually([&] {
                                        return watch.started == 1;
                                    });
                                };
                                then("a cancellation of its request stops it", [&] {
                                    auto call = client.later("wait", 4);
                                    require(started());
                                    check(contains(client.call("wait", "{}", 4), "still in progress"));
                                    check(client.cancel(5) == 202);  // another request: no effect
                                    check(call.wait_for(100ms) == std::future_status::timeout);
                                    check(client.cancel(4) == 202);
                                    stopped(call, "webfront.cancelled");
                                });
                                then("a cancellation names its request by value, however it is written", [&] {
                                    auto call = client.laterWithId("wait", "\"run\"");
                                    require(started());
                                    check(client.cancelWithId("\"\\u0072un\"") == 202);
                                    stopped(call, "webfront.cancelled");
                                });
                                then("the end of its session stops it", [&] {
                                    auto call = client.later("wait");
                                    require(started());
                                    const auto deletion = "DELETE /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(client.port)
                                                          + "\r\nAuthorization: Bearer " + client.token + "\r\n" + client.session + "\r\n";
                                    check(roundTrip(client.port, deletion).status == 204);
                                    stopped(call, "webfront.cancelled");
                                });
                                then("the eviction of its session stops it", [&] {
                                    auto call = client.later("wait");
                                    require(started());
                                    for (std::size_t index = 0; index < webfront::mcp::transport::maxSessions; ++index)
                                        Client{*service};
                                    stopped(call, "webfront.cancelled");
                                });
                                then("closing the service stops it", [&] {
                                    auto call = client.later("wait");
                                    require(started());
                                    service->close();
                                    stopped(call, "webfront.cancelled");
                                });
                            }};

const Scenario mcpStoppedTool{"A tool that stops itself is reported as cancelled, as its client is answered", [] {
                                  using namespace mcpcalltests;
                                  Running                  running;
                                  std::mutex               mutex;
                                  std::vector<std::string> codes;
                                  running.app.mcpTool(
                                      "quit",
                                      [] {
                                          return stoppedByItself();
                                      },
                                      mcp::expose{.model = true, .description = "Stops"});
                                  const auto service = mcp::serve(running.app, {.name = "bench", .onCall = [&](const mcp::CallReport& report) {
                                                                                    const std::scoped_lock lock{mutex};
                                                                                    codes.push_back(report.code);
                                                                                }});
                                  running.start();
                                  const Client client{*service};
                                  then("the report and the answer carry the same code", [&] {
                                      check(contains(client.call("quit"), "webfront.cancelled"));
                                      check(eventually([&] {
                                          const std::scoped_lock lock{mutex};
                                          return codes.size() == 1 && codes.front() == "webfront.cancelled";
                                      }));
                                  });
                              }};

const Scenario mcpReportFirst{"The observer is told of a call before its client is answered", [] {
                                  using namespace mcpcalltests;
                                  Running           running;
                                  std::atomic<bool> reported{false};
                                  running.app.mcpTool(
                                      "quick",
                                      [] {
                                          return 1;
                                      },
                                      mcp::expose{.model = true, .description = "Quick"});
                                  const auto service = mcp::serve(running.app, {.name = "bench", .onCall = [&](const mcp::CallReport&) {
                                                                                    std::this_thread::sleep_for(150ms);  // a slow audit log
                                                                                    reported = true;
                                                                                }});
                                  running.start();
                                  const Client client{*service};
                                  then("the answer leaves once the report is written", [&] {
                                      check(contains(client.call("quick"), "\"isError\":false"));
                                      check(reported.load());
                                  });
                              }};

const Scenario mcpLateAttach{"A call ended before its task is attached hands the task back, to be stopped where no lock is held", [] {
                                 using namespace mcpcalltests;
                                 webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                 const auto         handle = app.spawn(idleTask());
                                 then("the task of an ended call is returned, that of a live one is kept", [&] {
                                     mcp::detail::PendingCall ended, live;
                                     ended.abandon(webfront::bridge_code::cancelled, "ended first");
                                     check(ended.attach(handle).has_value());
                                     check(!live.attach(handle).has_value());
                                 });
                             }};

const Scenario mcpCallDeadline{"A call that outlives its delay is stopped and answered as timed out", [] {
                                   using namespace mcpcalltests;
                                   Running running;
                                   Watch   watch;
                                   running.app.mcpTool(
                                       "wait",
                                       [&] {
                                           return waitForRelease(running.app, watch);
                                       },
                                       mcp::expose{.model = true, .description = "Wait"});
                                   const auto service = mcp::serve(running.app, {.name = "bench", .callTimeout = 200ms});
                                   running.start();
                                   const Client client{*service};
                                   then("its task is stopped and its late result never published", [&] {
                                       check(contains(client.call("wait"), "webfront.timeout"));
                                       check(eventually([&] {
                                           return watch.gone == 1;
                                       }));
                                       check(watch.finished == 0);
                                   });
                               }};

const Scenario mcpShutdownDrains{"The application drains a suspended call before its dependencies go", [] {
                                     using namespace mcpcalltests;
                                     struct Bench {
                                         std::atomic<bool>& alive;
                                         explicit Bench(std::atomic<bool>& flag) : alive(flag) {
                                             alive = true;
                                         }
                                         Bench(const Bench&) = delete;
                                         ~Bench() {
                                             alive = false;
                                         }
                                     };
                                     std::atomic<bool>             alive{false}, aliveAtStop{false};
                                     Watch                         watch;
                                     std::future<std::string>      call;
                                     std::unique_ptr<mcp::Service> service;
                                     std::unique_ptr<Client>       client;
                                     {
                                         Bench   bench{alive};
                                         Running running;  // destroyed before `bench`, which its tool uses
                                         running.app.mcpTool(
                                             "measure",
                                             [&]() -> webfront::ResultTask<int> {
                                                 struct AtEnd {
                                                     std::atomic<bool>&       observed;
                                                     const std::atomic<bool>& dependency;
                                                     ~AtEnd() {
                                                         observed = dependency.load();
                                                     }
                                                 } atEnd{aliveAtStop, alive};
                                                 co_return co_await waitForRelease(running.app, watch);
                                             },
                                             mcp::expose{.model = true, .description = "Measure"});
                                         service = mcp::serve(running.app, {.name = "bench"});
                                         running.start();
                                         client = std::make_unique<Client>(*service);
                                         call   = client->later("measure");
                                         require(eventually([&] {
                                             return watch.started == 1;
                                         }));
                                     }
                                     then("the call ended while the application and its dependencies were there", [&] {
                                         check(watch.gone == 1);
                                         check(aliveAtStop.load());
                                         require(answered(call));
                                         check(contains(call.get(), "webfront.cancelled"));
                                     });
                                 }};

const Scenario mcpWriteSwitch{
    "The write switch is checked on the application's context just before a tool starts",
    [] {
        using namespace mcpcalltests;
        Running running;
        auto&   app = running.app;
        Watch   watch;
        int     writes = 0, loads = 0;
        app.mcpTool(
            "write",
            [&] {
                ++writes;
            },
            mcp::expose{.model = true, .description = "Write"});
        app.mcpTool(
            "read",
            [] {
                return 1;
            },
            mcp::expose{.model = true, .readOnly = true, .description = "Read"});
        app.mcpTool(
            "run",
            [&](const mcp::Call& call) {
                // The verdict is always readable; the optional load happens only while writes are allowed.
                if (!call.writesAllowed())
                    return std::string("passed; not loaded: writes are off");
                ++loads;
                return std::string("passed and loaded");
            },
            mcp::expose{.model = true, .description = "Run the bench", .writesConditionally = true});
        app.mcpTool(
            "slow",
            [&] {
                return waitForRelease(app, watch);
            },
            mcp::expose{.model = true, .description = "Write slowly"});
        checkThrows<std::invalid_argument>([&] {
            app.mcpTool("both", [] { }, mcp::expose{.model = true, .readOnly = true, .description = "Both", .writesConditionally = true});
        });
        checkThrows<std::invalid_argument>([&] {  // nothing in it could read the switch
            app.mcpTool("blind", [] { }, mcp::expose{.model = true, .description = "Blind", .writesConditionally = true});
        });
        checkThrows<std::invalid_argument>([&] {
            app.cppFunction("shared", [] { }, webfront::callers::anyone, mcp::expose{.model = true, .description = "Shared", .writesConditionally = true});
        });
        // The fields keep the order they had: an initializer written by position keeps its meaning.
        check(mcp::expose{true, false, false, {}, "Measures"}.description == "Measures");
        const auto   service = mcp::serve(app, {.name = "bench"});
        const Client client{*service};

        then("a write queued before the switch closes is refused without effect", [&] {
            auto queued = client.later("write");
            check(queued.wait_for(200ms) == std::future_status::timeout);  // the server does not run yet
            service->setWritesAllowed(false);
            running.start();
            require(answered(queued));
            const auto answer = queued.get();
            check(contains(answer, "webfront.denied"));
            check(contains(client.call("read"), R"("isError":false)"));
            running.stop();
            check(writes == 0);
        });
        then("a tool that writes on a condition answers in both positions of the switch", [&] {
            running.start();
            service->setWritesAllowed(false);
            check(contains(client.call("run"), "not loaded"));
            service->setWritesAllowed(true);
            check(contains(client.call("run"), "passed and loaded"));
            const auto list = client.send(listTools);
            check(contains(list, R"("name":"run")"));
            running.stop();
            check(loads == 1);
        });
        then("a write already started goes to its end", [&] {
            running.start();
            auto call = client.later("slow");
            require(eventually([&] {
                return watch.started == 1;
            }));
            service->setWritesAllowed(false);
            watch.release = true;
            require(answered(call));
            check(contains(call.get(), R"("structuredContent":{"value":7})"));
            check(contains(client.call("write"), "webfront.denied"));
        });
    }};

const Scenario mcpCallIdReuse{"An answered call frees its request id, even while its task still runs", [] {
                                  using namespace mcpcalltests;
                                  Running running;
                                  running.app.mcpTool(
                                      "one",
                                      [] {
                                          return 1;
                                      },
                                      mcp::expose{.model = true, .description = "One"});
                                  const auto service = mcp::serve(running.app,
                                                                  {.name = "bench", .onCall = [](const mcp::CallReport&) {
                                                                       std::this_thread::sleep_for(200ms);  // the task is not over when its answer leaves
                                                                   }});
                                  running.start();
                                  const Client client{*service};
                                  then("the next request with the same id runs", [&] {
                                      check(contains(client.call("one"), R"("structuredContent":{"value":1})"));
                                      check(contains(client.call("one"), R"("structuredContent":{"value":1})"));
                                      running.stop();
                                  });
                              }};

const Scenario mcpOwnSchemaTools{
    "A tool whose application writes the schemas takes and answers any JSON object",
    [] {
        using namespace mcpcalltests;
        constexpr std::string_view input  = R"({"type":"object","properties":{"operations":{"type":"array","items":{"type":"object"}}}})";
        constexpr std::string_view output = R"({"type":"object"})";
        Running                    running;
        auto&                      app = running.app;
        app.mcpTool(
            "echo",
            [](std::string_view arguments) {
                return mcp::JsonResult{.structured = std::string(arguments), .text = {}};
            },
            mcp::expose{.model = true, .readOnly = true, .description = "Echo"},
            mcp::JsonSchema{.input = std::string(input), .output = std::string(output)});
        app.mcpTool(
            "later",
            [&app](const mcp::Call& call, std::string arguments) -> webfront::ResultTask<mcp::JsonResult> {
                co_await app.resumeAfter(5ms);
                co_return mcp::JsonResult{.structured = {}, .text = call.tool + " " + arguments};
            },
            mcp::expose{.model = true, .description = "Answer later"},
            mcp::JsonSchema{.input = R"({"type":"object"})"});
        app.mcpTool(
            "broken",
            [](const std::string& arguments) {
                if (arguments == "{}")
                    throw webfront::BridgeError("bench:lost", "the probe moved");
                return mcp::JsonResult{.structured = "[1]", .text = {}};
            },
            mcp::expose{.model = true, .description = "Fail"},
            mcp::JsonSchema{.input = R"({"type":"object"})"});
        app.mcpTool(
            "huge",
            [](std::string_view) {
                return mcp::JsonResult{.structured = {}, .text = std::string(200, 'x')};
            },
            mcp::expose{.model = true, .description = "Too long"},
            mcp::JsonSchema{.input = R"({"type":"object"})"});

        then("a declaration that cannot be served is refused", [&] {
            const auto none = [](std::string_view) {
                return mcp::JsonResult{};
            };
            const auto refused = [&](mcp::expose exposed, mcp::JsonSchema schema) {
                try {
                    app.mcpTool("refused", none, std::move(exposed), std::move(schema));
                } catch (const std::invalid_argument&) {
                    return true;
                }
                return false;
            };
            const mcp::expose     model{.model = true, .description = "A tool"};
            const mcp::JsonSchema object{.input = R"({"type":"object"})"};
            check(refused({.model = true, .app = true, .description = "A tool"}, object));
            check(refused({.model = true, .description = "A tool", .writesConditionally = true}, object));
            check(refused(model, {.input = ""}));
            check(refused(model, {.input = "[]"}));
            check(refused(model, {.input = R"({"type":"string"})"}));
            check(refused(model, {.input = R"({"type":"object"})", .output = "{"}));
        });

        const auto service = mcp::serve(app, {.name = "bench", .resultLimit = 128});
        running.start();
        const Client client{*service};
        then("the schemas are announced as written", [&] {
            const auto list = client.send(listTools);
            check(contains(list, std::string(R"("inputSchema":)") + std::string(input)));
            check(contains(list, std::string(R"("outputSchema":)") + std::string(output)));
        });
        then("the arguments reach the function and its result the client, at once or later", [&] {
            const auto echoed = client.call("echo", R"({"operations":[{"op":"add","at":{"a":"g1"}}],"value":"5"})");
            check(contains(echoed, R"("structuredContent":{"operations":[{"op":"add","at":{"a":"g1"}}],"value":"5"})"));
            check(contains(echoed, R"("isError":false)"));
            check(contains(client.call("later", R"({"n":1})"), R"(later {\"n\":1})"));
        });
        then("a failure, a result that cannot be sent and arguments that are no object are errors", [&] {
            check(contains(client.call("broken"), R"("code":"bench:lost")"));
            check(contains(client.call("broken", R"({"n":1})"), "not a JSON object"));
            check(contains(client.call("echo", R"({"n":1})"), R"("isError":false)"));
            check(contains(client.call("huge"), "exceeds 128 bytes"));
            check(contains(client.call("echo", "[]"), "webfront.malformed"));
            check(contains(client.call("later", R"({"a":1,"a":2})"), "webfront.malformed"));
            check(contains(client.call("echo", R"({"operation":{"target":"a","target":"b"}})"), "webfront.malformed"));
            check(contains(client.call("echo", R"({"operations":[1,[{"op":"a","op":"b"}]]})"), "webfront.malformed"));
            check(contains(client.call("echo", R"({"operations":[ {"op":"a"}, {"op":"b"} ]})"), R"("isError":false)"));
        });
    }};

const Scenario mcpOwnSchemaNoResult{"A result limit of zero lets no result of such a tool out", [] {
                                        using namespace mcpcalltests;
                                        Running running;
                                        running.app.mcpTool(
                                            "empty",
                                            [](std::string_view) {
                                                return mcp::JsonResult{};  // the text WebFront gives it counts
                                            },
                                            mcp::expose{.model = true, .description = "Nothing"},
                                            mcp::JsonSchema{.input = R"({"type":"object"})"});
                                        const auto service = mcp::serve(running.app, {.name = "closed", .resultLimit = 0});
                                        running.start();
                                        check(contains(Client{*service}.call("empty"), "exceeds 0 bytes"));
                                    }};

const Scenario mcpOwnSchemaTwiceNamed{"A structured content that names a member twice, at any depth, is not sent", [] {
                                          using namespace mcpcalltests;
                                          Running running;
                                          running.app.mcpTool(
                                              "twice",
                                              [](std::string_view) {
                                                  return mcp::JsonResult{.structured = "\n \t"
                                                                                       R"({"items":[{"id":1,"id":2}]})",
                                                                         .text       = {}};
                                              },
                                              mcp::expose{.model = true, .description = "Twice"},
                                              mcp::JsonSchema{.input = R"({"type":"object"})"});
                                          const auto service = mcp::serve(running.app, {.name = "bench"});
                                          running.start();
                                          const auto answer = Client{*service}.call("twice");
                                          check(contains(answer, "named once"));
                                          check(contains(answer, R"("isError":true)"));
                                      }};

const Scenario mcpSessionObserver{"The application is told of each session that opens, with the headers it asked for", [] {
                                      using namespace mcpcalltests;
                                      Running                         running;
                                      auto&                           app = running.app;
                                      std::mutex                      mutex;
                                      std::vector<mcp::SessionReport> told;
                                      app.mcpTool("noop", [] { }, mcp::expose{.model = true, .readOnly = true, .description = "Nothing"});
                                      then("a header that carries a credential or the session is refused", [&] {
                                          for (const auto* header : {"Authorization", "COOKIE", "proxy-authorization", "Mcp-Session-Id", ""}) {
                                              bool refused = false;
                                              try {
                                                  const auto service = mcp::serve(app, {.name = "bench", .sessionHeaders = {header}});
                                              } catch (const std::invalid_argument&) {
                                                  refused = true;
                                              }
                                              check(refused);
                                          }
                                      });
                                      const auto service = mcp::serve(app,
                                                                      {
                                                                          .name = "bench",
                                                                          .onSession =
                                                                              [&](const mcp::SessionReport& report) {
                                                                                  const std::scoped_lock lock{mutex};
                                                                                  told.push_back(report);
                                                                                                                     },
                                                                          .sessionHeaders = {"X-Bench-Client", "X-Absent"}
                                      });
                                      running.start();
                                      const auto url    = service->url();
                                      const auto port   = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
                                      const auto token  = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
                                      const auto opened = [&] {
                                          const std::scoped_lock lock{mutex};
                                          return told.size();
                                      };
                                      then("an initialize is reported with its declarations, and what is refused is not", [&] {
                                          check(roundTrip(port, post(port, "wrong", initialize)).status == 401);
                                          check(roundTrip(port, post(port, token, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})")).status
                                                == 200);
                                          const auto first = roundTrip(port, post(port, token, initialize, "x-bench-client: terminal\r\n"));
                                          check(first.status == 200);
                                          require(eventually([&] {
                                              return opened() == 1;
                                          }));
                                          const std::scoped_lock lock{mutex};
                                          checkEqual(told.front().client, "test");
                                          checkEqual(told.front().version, "1");
                                          checkEqual(told.front().session, 1U);
                                          checkEqual(told.front().headers.size(), 1U);
                                          checkEqual(told.front().headers.at("X-Bench-Client"), "terminal");
                                      });
                                  }};

const Scenario mcpApplicationToken{"The application may give the token its clients present", [] {
                                       using namespace mcpcalltests;
                                       Running running;
                                       auto&   app = running.app;
                                       app.mcpTool("noop", [] { }, mcp::expose{.model = true, .readOnly = true, .description = "Nothing"});
                                       then("a token too short, with a space or empty is refused, without being quoted", [&] {
                                           for (const auto& bad : {std::string(31, 'a'), std::string(31, 'a') + " b", std::string{}}) {
                                               bool refused = false;
                                               try {
                                                   const auto service = mcp::serve(app, {.name = "bench", .token = bad});
                                               } catch (const std::invalid_argument& error) {
                                                   refused = bad.empty() || !contains(error.what(), bad);
                                               }
                                               check(refused);
                                           }
                                       });
                                       const std::string token   = "chosen-by-the-person-0123456789abcdef";
                                       const auto        service = mcp::serve(app, {.name = "bench", .token = token});
                                       running.start();
                                       const auto url  = service->url();
                                       const auto port = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
                                       then("the given token admits, in the environment of the clients too, and no other does", [&] {
                                           checkEqual(service->clientEnvironment().at("WEBFRONT_MCP_TOKEN"), token);
                                           check(!openSession(port, token).empty());
                                           check(roundTrip(port, post(port, token + "x", initialize)).status == 401);
                                       });
                                   }};
