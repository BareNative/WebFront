// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The C++ side of the execution of an agent's script: nested calls, limits, cancellation and shutdown (ADR-032, #947).
// Thread: thread-safe | Alloc: unrestricted
// LLM: the engine is a test double; no browser, a real application context and real loopback sockets for the other sessions

#include "McpHttpHarness.hpp"
#include <webfront/mcp/Code.hpp>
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

namespace mcpcodetests {
namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;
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

/// An engine that does what the test tells it, from the thread that starts it or from any other.
class Scripted final : public code::Engine, public std::enable_shared_from_this<Scripted> {
public:
    std::function<void(const std::shared_ptr<code::Channel>&)> program;
    std::atomic<int>                                           stops{0};
    std::atomic<bool>                                          throwOnStart{false};
    std::string                                                received;

    void start(std::string script, std::weak_ptr<code::Channel> target) override {
        if (throwOnStart)
            throw std::runtime_error("no view");
        received = std::move(script);
        {
            const std::scoped_lock lock{mutex};
            channel = target;
        }
        if (program)
            program(target.lock());
    }
    void stop() noexcept override {
        ++stops;
    }
    [[nodiscard]] std::shared_ptr<code::Channel> reach() const {
        const std::scoped_lock lock{mutex};
        return channel.lock();
    }

private:
    mutable std::mutex           mutex;
    std::weak_ptr<code::Channel> channel;
};

/// What an execution reports, kept for the test.
struct Told {
    std::mutex                 mutex;
    std::vector<code::Outcome> outcomes;
    void                       operator()(code::Outcome outcome) {
        const std::scoped_lock lock{mutex};
        outcomes.push_back(std::move(outcome));
    }
    [[nodiscard]] std::size_t count() {
        const std::scoped_lock lock{mutex};
        return outcomes.size();
    }
    [[nodiscard]] code::Outcome first() {
        const std::scoped_lock lock{mutex};
        return outcomes.at(0);
    }
};

/// A result that the script received, kept until the test reads it.
struct Received {
    std::mutex                    mutex;
    std::vector<code::ToolResult> results;
    void                          add(code::ToolResult result) {
        const std::scoped_lock lock{mutex};
        results.push_back(std::move(result));
    }
    [[nodiscard]] std::size_t count() {
        const std::scoped_lock lock{mutex};
        return results.size();
    }
    [[nodiscard]] code::ToolResult at(std::size_t index) {
        const std::scoped_lock lock{mutex};
        return results.at(index);
    }
};

struct Watch {
    std::atomic<int>  started{0};
    std::atomic<int>  finished{0};
    std::atomic<bool> release{false};
};

struct Running {
    webfront::WebFront            app{webfront::WebFrontConfig{.port = "0"}};
    std::thread                   server;
    std::mutex                    reports;
    std::vector<mcp::CallReport>  seen;
    std::atomic<std::size_t>      lastExecutionSeen{0};
    Watch                         watch;
    std::unique_ptr<mcp::Service> service;

    explicit Running(std::function<bool(std::string_view, std::string_view)> offer = {}) {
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
            "maybe_write",
            [this](const mcp::Call& call) {
                lastExecutionSeen = call.execution;
                return call.writesAllowed();
            },
            mcp::expose{.model = true, .description = "Reads, and writes when allowed", .writesConditionally = true});
        app.mcpTool(
            "explode",
            []() -> int {
                throw webfront::BridgeError("bench:overheated", "The probe overheated");
            },
            mcp::expose{.model = true, .readOnly = true, .description = "Fails with a code of its own"});
        app.mcpTool("nothing", [] { }, mcp::expose{.model = true, .readOnly = true, .description = "Returns nothing"});
        app.mcpTool("panel", [](const Probe&) { }, mcp::expose{.app = true, .description = "Only a view calls it"});
        app.mcpTool(
            "wait",
            [this]() -> webfront::ResultTask<int> {
                ++watch.started;
                while (!watch.release)
                    co_await app.resumeAfter(2ms);
                ++watch.finished;
                co_return 7;
            },
            mcp::expose{.model = true, .readOnly = true, .description = "Waits to be released"});
        service = mcp::serve(app,
                             {.name = "bench",
                              .onCall =
                                  [this](const mcp::CallReport& report) {
                                      const std::scoped_lock lock{reports};
                                      seen.push_back(report);
                                  },
                              .offerTool = std::move(offer)});
        server  = std::thread([this] {
            app.run();
        });
    }
    ~Running() {
        watch.release = true;
        service.reset();
        app.stop();
        if (server.joinable())
            server.join();
    }
    std::shared_ptr<webfront::mcp::detail::Host> host() const {
        return service->shared();
    }
    [[nodiscard]] std::vector<mcp::CallReport> reported() {
        const std::scoped_lock lock{reports};
        return seen;
    }
    [[nodiscard]] code::Execution::Request request(std::string script = "return 1", code::Reach reach = code::Reach::run, code::Limits limits = {}) const {
        return {
            .script  = std::move(script),
            .reach   = reach,
            .limits  = limits,
            .context = mcp::Call{.tool = "code_run", .session = 3, .client = "agent", .visibility = {}}
        };
    }
};

/// Calls a tool of the script and keeps what comes back.
void call(const std::shared_ptr<code::Channel>& channel, Received& received, std::string tool, std::string arguments = "{}") {
    channel->call(std::move(tool), std::move(arguments), [&received](code::ToolResult result) {
        received.add(std::move(result));
    });
}

}  // namespace mcpcodetests

template <>
struct webfront::bridge::Struct<mcpcodetests::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &mcpcodetests::Probe::pin)};
};

const Scenario mcpCodeCalls{"The calls of a script follow the path of a direct call", [] {
                                using namespace mcpcodetests;
                                Received received;  // what an execution may still write is declared before the service that stops it
                                Told     told;
                                Running  running;
                                auto     engine = std::make_shared<Scripted>();

                                then("parallel calls are answered and reported as the calls of their execution", [&] {
                                    engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                        call(channel, received, "measure", R"({"pin":4})");
                                        call(channel, received, "measure", R"({"pin":5})");
                                        call(channel, received, "maybe_write");
                                    };
                                    const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                    require(eventually([&] {
                                        return received.count() == 3;
                                    }));
                                    const auto results = std::vector{received.at(0), received.at(1), received.at(2)};
                                    for (const auto& result : results)
                                        require(result.succeeded);
                                    check(results[0].value.find("8") != std::string::npos || results[1].value.find("8") != std::string::npos);
                                    check(results[0].value.find("10") != std::string::npos || results[1].value.find("10") != std::string::npos);
                                    engine->reach()->succeed(R"({"sum":18})");
                                    require(eventually([&] {
                                        return told.count() == 1;
                                    }));
                                    const auto outcome = told.first();
                                    check(outcome.succeeded);
                                    requireEqual(outcome.value, std::string(R"({"sum":18})"));
                                    requireEqual(outcome.calls, std::size_t{3});
                                    check(outcome.execution == execution->number() && outcome.execution != 0);
                                    requireEqual(engine->stops.load(), 1);
                                    requireEqual(running.lastExecutionSeen.load(), outcome.execution);  // a tool sees that a script calls it
                                    std::size_t nested = 0;
                                    for (const auto& report : running.reported())
                                        if (report.nested) {
                                            ++nested;
                                            check(report.execution == outcome.execution);
                                            check(report.session == 3 && report.client == "agent");
                                            check(report.succeeded);
                                        }
                                    requireEqual(nested, std::size_t{3});
                                });
                                then("a call of a tool that returns nothing gives null, and a structure its structured content", [&] {
                                    engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                        call(channel, received, "nothing");
                                        call(channel, received, "measure", R"({"pin":1})");
                                    };
                                    const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                    require(eventually([&] {
                                        return received.count() == 2;
                                    }));
                                    std::string seen;
                                    for (std::size_t i = 0; i < 2; ++i)
                                        seen += received.at(i).value + ";";
                                    check(seen.find("null") != std::string::npos);
                                    check(seen.find(R"({"value":2})") != std::string::npos);
                                    execution->cancel(webfront::bridge_code::cancelled, "done with it");
                                });
                                then("an error of a tool is given to the script with its code, and the script goes on", [&] {
                                    engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                        call(channel, received, "explode");
                                    };
                                    const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                    require(eventually([&] {
                                        return received.count() == 1;
                                    }));
                                    const auto result = received.at(0);
                                    check(!result.succeeded);
                                    requireEqual(result.code, std::string("bench:overheated"));
                                    requireEqual(result.message, std::string("The probe overheated"));
                                    check(!execution->ended());
                                    engine->reach()->succeed("true");
                                    require(eventually([&] {
                                        return told.count() == 1;
                                    }));
                                    check(told.first().succeeded);
                                });
                            }};

const Scenario mcpCodeAdmission{
    "A script is held to the audience and the write switch of a direct call",
    [] {
        using namespace mcpcodetests;
        Received received;
        Told     told;
        Running  running;
        auto     engine = std::make_shared<Scripted>();

        then("a tool of a view alone, and an unknown one, are unknown tools", [&] {
            engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                call(channel, received, "panel", R"({"pin":1})");
                call(channel, received, "absent");
            };
            const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
            require(eventually([&] {
                return received.count() == 2;
            }));
            for (std::size_t i = 0; i < 2; ++i) {
                check(!received.at(i).succeeded);
                requireEqual(received.at(i).code, std::string(webfront::bridge_code::notFound));
            }
            execution->cancel(webfront::bridge_code::cancelled, "done");
        });
        then("a write cut in the middle of a script refuses the next write and lets the reads go on", [&] {
            engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                call(channel, received, "set_stage", R"({"pin":1})");
            };
            const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
            require(eventually([&] {
                return received.count() == 1;
            }));
            check(received.at(0).succeeded);
            running.service->setWritesAllowed(false);
            call(engine->reach(), received, "set_stage", R"({"pin":2})");
            call(engine->reach(), received, "measure", R"({"pin":3})");
            require(eventually([&] {
                return received.count() == 3;
            }));
            check(!received.at(1).succeeded);
            requireEqual(received.at(1).code, std::string(webfront::bridge_code::denied));
            check(received.at(2).succeeded);
            running.service->setWritesAllowed(true);
            execution->cancel(webfront::bridge_code::cancelled, "done");
        });
        then("a script that only reads reaches the tools that never write, not those that write on a condition", [&] {
            engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                call(channel, received, "measure", R"({"pin":1})");
                call(channel, received, "set_stage", R"({"pin":1})");
                call(channel, received, "maybe_write");
            };
            const auto execution = code::Execution::start(running.host(), engine, running.request("return 1", code::Reach::read), std::ref(told));
            require(eventually([&] {
                return received.count() == 3;
            }));
            std::size_t succeeded = 0;
            for (std::size_t i = 0; i < 3; ++i)
                succeeded += received.at(i).succeeded ? 1U : 0U;
            requireEqual(succeeded, std::size_t{1});
            execution->cancel(webfront::bridge_code::cancelled, "done");
        });
    }};

const Scenario mcpCodeLimits{
    "Each bound of an execution ends it, with a code that says which",
    [] {
        using namespace mcpcodetests;
        Told       told;
        Running    running;
        auto       engine = std::make_shared<Scripted>();
        const auto ended  = [&](std::size_t count) {
            return eventually([&] {
                return told.count() == count;
            });
        };

        then("a script that is empty, too large or not UTF-8 never starts", [&] {
            code::Limits tiny;
            tiny.scriptBytes = 8;
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("", code::Reach::run), std::ref(told)));
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("return 123456789", code::Reach::run, tiny), std::ref(told)));
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("return '\xff'"), std::ref(told)));
            require(ended(3));
            requireEqual(told.outcomes[0].code, std::string(code::codes::script));
            requireEqual(told.outcomes[1].code, std::string(code::codes::limit));
            requireEqual(told.outcomes[2].code, std::string(webfront::bridge_code::malformed));
            check(engine->received.empty());  // the engine was never given them
        });
        then("more calls than the limit end the execution", [&] {
            code::Limits few;
            few.calls = 2;
            Received received;
            engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                for (int i = 0; i < 3; ++i)
                    call(channel, received, "measure", R"({"pin":1})");
            };
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("return 1", code::Reach::run, few), std::ref(told)));
            require(ended(1));
            const auto outcome = told.outcomes[0];
            check(!outcome.succeeded);
            requireEqual(outcome.code, std::string(code::codes::limit));
            check(outcome.message.find("calls") != std::string::npos);
        });
        then("more calls in progress than the limit end the execution and stop what was in progress", [&] {
            code::Limits narrow;
            narrow.concurrent = 2;
            Received received;
            engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                for (int i = 0; i < 3; ++i)
                    call(channel, received, "wait");
            };
            const auto before = told.count();
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("return 1", code::Reach::run, narrow), std::ref(told)));
            require(ended(before + 1));
            requireEqual(told.outcomes[before].code, std::string(code::codes::limit));
            check(eventually([&] {
                return running.watch.finished.load() == 0;
            }));
            running.watch.release = true;
            std::this_thread::sleep_for(50ms);
            check(received.count() == 0);  // the calls abandoned with the execution are not answered to the script
            running.watch.release = false;
        });
        then("a result over its limit ends the execution, and the log is cut instead", [&] {
            code::Limits tight;
            tight.resultBytes = 8;
            tight.logBytes    = 10;
            const auto before = told.count();
            engine->program   = [&](const std::shared_ptr<code::Channel>& channel) {
                channel->log("abcdef");
                channel->log("ghijklmnop");
                channel->succeed(R"("a result that is too long")");
            };
            static_cast<void>(code::Execution::start(running.host(), engine, running.request("return 1", code::Reach::run, tight), std::ref(told)));
            require(ended(before + 1));
            const auto outcome = told.outcomes[before];
            requireEqual(outcome.code, std::string(code::codes::limit));
            check(outcome.logCut);
            requireEqual(outcome.log, std::string("abcdef\nghi"));
        });
        then("a result that is not JSON is refused", [&] {
            const auto before = told.count();
            engine->program   = [&](const std::shared_ptr<code::Channel>& channel) {
                channel->succeed("{not json");
            };
            static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
            require(ended(before + 1));
            requireEqual(told.outcomes[before].code, std::string(webfront::bridge_code::malformed));
        });
        // The reader of JSON recurses once a level: a script that posts its own `done` chooses the text it reads.
        then("a result nested deeper than a message may be is refused before it is parsed", [&] {
            const auto before = told.count();
            engine->program   = [&](const std::shared_ptr<code::Channel>& channel) {
                channel->succeed(std::string(200'000, '['));
            };
            static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
            require(ended(before + 1));
            requireEqual(told.outcomes[before].code, std::string(webfront::bridge_code::malformed));
        });
        // The answer of a script wraps its value in an object, and the whole is bounded as a message: 32 levels.
        then("the deepest result still fits in the answer that wraps it", [&] {
            for (const std::size_t depth : {std::size_t{31}, std::size_t{32}}) {
                const auto value  = std::string(depth, '[') + std::string(depth, ']');
                const auto before = told.count();
                engine->program   = [&](const std::shared_ptr<code::Channel>& channel) {
                    channel->succeed(value);
                };
                static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                require(ended(before + 1));
                checkEqual(told.outcomes[before].succeeded, depth == 31);
                if (told.outcomes[before].succeeded)
                    webfront::mcp::transport::validateInput("{\"value\":" + told.outcomes[before].value + "}");
            }
        });
    }};

const Scenario mcpCodeEnd{"Whatever ends an execution stops its engine and its calls, and reports once", [] {
                              using namespace mcpcodetests;
                              Received received;
                              Told     told;
                              Running  running;
                              auto     engine = std::make_shared<Scripted>();

                              then("a cancellation ends a script waiting for a tool, and the late result is dropped", [&] {
                                  engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                      call(channel, received, "wait");
                                  };
                                  const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                  require(eventually([&] {
                                      return running.watch.started.load() == 1;
                                  }));
                                  execution->cancel(webfront::bridge_code::cancelled, "The client cancelled");
                                  require(eventually([&] {
                                      return told.count() == 1;
                                  }));
                                  requireEqual(told.first().code, std::string(webfront::bridge_code::cancelled));
                                  requireEqual(engine->stops.load(), 1);
                                  running.watch.release = true;
                                  std::this_thread::sleep_for(60ms);
                                  requireEqual(received.count(), std::size_t{0});
                                  execution->cancel(webfront::bridge_code::cancelled, "again");  // reports once
                                  static_cast<void>(engine->reach());                            // nothing left to reach
                                  requireEqual(told.count(), std::size_t{1});
                              });
                              then("the delay is an end like another", [&] {
                                  running.watch.release = false;
                                  engine->program       = [&](const std::shared_ptr<code::Channel>&) { };
                                  const auto before     = told.count();
                                  const auto execution  = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                  execution->expire();
                                  require(eventually([&] {
                                      return told.count() == before + 1;
                                  }));
                                  requireEqual(told.outcomes[before].code, std::string(webfront::bridge_code::timeout));
                              });
                              then("a script that throws, a view that is lost and an engine that cannot start end it with their code", [&] {
                                  const auto before = told.count();
                                  engine->program   = [&](const std::shared_ptr<code::Channel>& channel) {
                                      channel->fail(code::codes::script, "ReferenceError: x is not defined");
                                  };
                                  static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                  engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                      channel->fail(code::codes::viewLost, "The view closed");
                                  };
                                  static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                  engine->program      = {};
                                  engine->throwOnStart = true;
                                  static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                  engine->throwOnStart = false;
                                  require(eventually([&] {
                                      return told.count() == before + 3;
                                  }));
                                  requireEqual(told.outcomes[before].code, std::string(code::codes::script));
                                  requireEqual(told.outcomes[before + 1].code, std::string(code::codes::viewLost));
                                  requireEqual(told.outcomes[before + 2].code, std::string(code::codes::script));
                              });
                              then("closing the service ends the scripts and joins them before it returns", [&] {
                                  running.watch.release = false;
                                  engine->program       = [&](const std::shared_ptr<code::Channel>& channel) {
                                      call(channel, received, "wait");
                                  };
                                  const auto before    = told.count();
                                  const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                  require(eventually([&] {
                                      return running.watch.started.load() >= 1;
                                  }));
                                  running.service->close();
                                  requireEqual(told.count(), before + 1);  // reported before close() returned
                                  requireEqual(told.outcomes[before].code, std::string(webfront::bridge_code::cancelled));
                                  check(execution->ended());
                                  static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                  requireEqual(told.count(), before + 2);  // a closed service takes no script
                              });
                          }};

const Scenario mcpCodeOtherSessions{
    "A script that waits does not keep other sessions from being served",
    [] {
        using namespace mcpcodetests;
        Received received;  // declared before the service, which stops an execution that is still alive when the scenario ends
        Told     told;
        Running  running;
        auto     engine = std::make_shared<Scripted>();
        engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
            for (int i = 0; i < 4; ++i)
                call(channel, received, "wait");
        };
        const auto execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
        require(eventually([&] {
            return running.watch.started.load() == 4;
        }));
        const auto url     = running.service->url();
        const auto port    = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        const auto token   = running.service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        const auto session = "Mcp-Session-Id: " + openSession(port, token) + "\r\n";
        const auto answer =
            roundTrip(port, post(port, token, R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"measure","arguments":{"pin":21}}})", session))
                .body;
        check(answer.find("42") != std::string::npos);
        running.watch.release = true;
        require(eventually([&] {
            return received.count() == 4;
        }));
        engine->reach()->succeed("null");
        require(eventually([&] {
            return told.count() == 1;
        }));
        check(told.first().succeeded);
    }};

const Scenario mcpCodeRaces{"An execution that is ended while it starts or reports is still stopped and still joined", [] {
                                using namespace mcpcodetests;
                                Told    told;
                                Running running;
                                then("refused calls count toward the budget, so that a script cannot loop on a tool that is not there", [&] {
                                    auto         engine = std::make_shared<Scripted>();
                                    code::Limits few;
                                    few.calls = 3;
                                    Received received;
                                    engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                        for (int i = 0; i < 5; ++i)
                                            call(channel, received, "absent", "{}");
                                    };
                                    static_cast<void>(
                                        code::Execution::start(running.host(), engine, running.request("return 1", code::Reach::run, few), std::ref(told)));
                                    require(eventually([&] {
                                        return told.count() == 1;
                                    }));
                                    requireEqual(told.first().code, std::string(code::codes::limit));
                                    requireEqual(told.first().calls, std::size_t{3});
                                });
                                then("an engine that starts after the execution was ended is stopped once it has started", [&] {
                                    // The engine starts slowly: the cancellation comes while start() runs, and its stop() comes before start() returns.
                                    struct Slow final : code::Engine {
                                        std::atomic<bool> inStart{false}, release{false}, startReturned{false}, stoppedAfterStart{false};
                                        std::atomic<int>  stops{0};
                                        void              start(std::string, std::weak_ptr<code::Channel>) override {
                                            inStart = true;
                                            while (!release)
                                                std::this_thread::sleep_for(1ms);
                                            startReturned = true;
                                        }
                                        void stop() noexcept override {
                                            if (startReturned)
                                                stoppedAfterStart = true;
                                            ++stops;
                                        }
                                    };
                                    auto                             engine = std::make_shared<Slow>();
                                    std::shared_ptr<code::Execution> execution;
                                    std::thread                      starter([&] {
                                        execution = code::Execution::start(running.host(), engine, running.request(), std::ref(told));
                                    });
                                    require(eventually([&] {
                                        return engine->inStart.load();
                                    }));
                                    running.host()->close();  // stops the executions: it waits for them, so it runs beside the slow start
                                    engine->release = true;
                                    starter.join();
                                    require(eventually([&] {
                                        return told.count() == 1;
                                    }));
                                    requireEqual(told.first().code, std::string(webfront::bridge_code::cancelled));
                                    check(engine->stoppedAfterStart.load());
                                });
                                then("the service waits for the owner of an execution to be told before it closes", [&] {
                                    Told              second;
                                    auto              engine = std::make_shared<Scripted>();
                                    std::atomic<bool> inCallback{false}, release{false}, callbackFinished{false};
                                    const auto        execution = code::Execution::start(running.host(), engine, running.request(), [&](code::Outcome) {
                                        inCallback = true;
                                        while (!release)
                                            std::this_thread::sleep_for(1ms);
                                        callbackFinished = true;
                                    });
                                    std::atomic<bool> closedAfterCallback{false};
                                    std::thread       closer([&] {
                                        running.host()->close();
                                        closedAfterCallback = callbackFinished.load();
                                    });
                                    require(eventually([&] {
                                        return inCallback.load();
                                    }));
                                    std::this_thread::sleep_for(80ms);  // close() is waiting for the callback, not past it
                                    check(!callbackFinished.load());
                                    release = true;
                                    closer.join();
                                    check(closedAfterCallback.load());
                                });
                            }};

const Scenario mcpCodeJoin{"Closing the service joins an engine that is still starting, and does not wait forever for a blocked owner", [] {
                               using namespace mcpcodetests;
                               then("close returns after a start that was running has returned", [] {
                                   Told    told;
                                   Running running;
                                   struct Slow final : code::Engine {
                                       std::atomic<bool> inStart{false}, release{false}, startReturned{false};
                                       void              start(std::string, std::weak_ptr<code::Channel>) override {
                                           inStart = true;
                                           while (!release)
                                               std::this_thread::sleep_for(1ms);
                                           startReturned = true;
                                       }
                                       void stop() noexcept override { }
                                   };
                                   auto        engine = std::make_shared<Slow>();
                                   std::thread starter([&] {
                                       static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                   });
                                   require(eventually([&] {
                                       return engine->inStart.load();
                                   }));
                                   std::atomic<bool> closedBefore{false};
                                   std::thread       closer([&] {
                                       running.host()->close();
                                       closedBefore = !engine->startReturned.load();
                                   });
                                   std::this_thread::sleep_for(100ms);
                                   engine->release = true;
                                   starter.join();
                                   closer.join();
                                   check(!closedBefore.load());  // it did not return while start() was still running
                               });
                           }};

const Scenario mcpCodeCloseAll{"Closing the service stops every script, even when the owner of one blocks", [] {
                                   using namespace mcpcodetests;
                                   then("the second script is told to stop while the first owner is still blocked", [] {
                                       std::atomic<bool> release{false}, firstIn{false};
                                       Told              told;
                                       Running           running;
                                       auto              first  = std::make_shared<Scripted>();
                                       auto              second = std::make_shared<Scripted>();
                                       const auto        a      = code::Execution::start(running.host(), first, running.request(), [&](code::Outcome) {
                                           firstIn = true;
                                           while (!release)
                                               std::this_thread::sleep_for(1ms);
                                       });
                                       const auto        b      = code::Execution::start(running.host(), second, running.request(), std::ref(told));
                                       std::thread       closer([&] {
                                           running.host()->close();
                                       });
                                       require(eventually([&] {
                                           return told.count() == 1;
                                       }));  // the second ended while the first owner blocks
                                       release = true;
                                       closer.join();
                                       check(second->stops.load() >= 1);
                                       check(a->ended() && b->ended());
                                   });
                               }};

const Scenario mcpCodeOffer{"A script sees the catalogue its client was offered, no more", [] {
                                using namespace mcpcodetests;
                                Told     told;
                                Received received;
                                Running  running{[](std::string_view tool, std::string_view client) {
                                    return !(tool == "measure" && client == "agent");
                                }};
                                auto     engine = std::make_shared<Scripted>();
                                then("a tool withheld from the client is unknown to its script", [&] {
                                    engine->program = [&](const std::shared_ptr<code::Channel>& channel) {
                                        call(channel, received, "measure", R"({"pin":1})");
                                        call(channel, received, "explode");
                                    };
                                    static_cast<void>(code::Execution::start(running.host(), engine, running.request(), std::ref(told)));
                                    require(eventually([&] {
                                        return received.count() == 2;
                                    }));
                                    // the order of the answers is not fixed: one is the missing tool, the other the tool that fails by itself
                                    int missing = 0;
                                    for (std::size_t i = 0; i < 2; ++i)
                                        if (received.at(i).code == std::string(webfront::bridge_code::notFound))
                                            ++missing;
                                    requireEqual(missing, 1);
                                });
                            }};
