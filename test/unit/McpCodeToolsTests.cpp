// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/unit
// Role: The tools code_read, code_run and code_api: activation, catalogue per client, declarations, and the refusal of a headless application (ADR-032, #950).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the scripts themselves run in a real view (test/web/CodeSandboxTest.cpp); here there is none

#include "McpHttpHarness.hpp"
#include <webfront/mcp/CodeTools.hpp>
#include <webfront/testing/Bdd.hpp>

#include <memory>
#include <string>
#include <thread>

using namespace webfront::bdd;
using namespace webfront::test::mcp;

namespace mcpcodetoolstests {
namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;

struct Probe {
    int pin{};
};
}  // namespace mcpcodetoolstests

template <>
struct webfront::bridge::Struct<mcpcodetoolstests::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &mcpcodetoolstests::Probe::pin)};
};

namespace mcpcodetoolstests {
struct Running {
    webfront::WebFront                                   app{webfront::WebFrontConfig{.port = "0"}};
    std::shared_ptr<code::CodeTools<webfront::WebFront>> tools;
    std::unique_ptr<mcp::Service>                        service;
    std::thread                                          server;

    explicit Running(code::CodeTools<webfront::WebFront>::Options options = {}, std::function<bool(std::string_view, std::string_view)> hide = {}) {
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
        tools        = code::CodeTools<webfront::WebFront>::enable(app, std::move(options));
        auto offered = tools->offer();
        service      = mcp::serve(app, {.name = "bench", .offerTool = [offered, hide](std::string_view tool, std::string_view client) {
                                       return offered(tool, client) && (!hide || hide(tool, client));
                                        }});
        tools->attach(*service);
        server = std::thread([this] {
            app.run();
        });
    }
    ~Running() {
        service.reset();
        app.stop();
        if (server.joinable())
            server.join();
    }
};

struct Client {
    unsigned short port;
    std::string    token;
    std::string    session;
    Client(const mcp::Service& service, std::string_view name) {
        const auto url = service.url();
        port           = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        token          = service.clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        const auto hello =
            std::string(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":")")
            + std::string(name) + R"(","version":"1"}}})";
        session = "Mcp-Session-Id: " + openSession(port, token, hello) + "\r\n";
    }
    [[nodiscard]] std::string send(std::string_view body) const {
        return roundTrip(port, post(port, token, body, session)).body;
    }
    [[nodiscard]] std::string list() const {
        return send(listTools);
    }
    [[nodiscard]] std::string call(std::string_view name, std::string_view arguments = "{}") const {
        return send("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"" + std::string(name)
                    + "\",\"arguments\":" + std::string(arguments) + "}}");
    }
};

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

}  // namespace mcpcodetoolstests

using namespace mcpcodetoolstests;
using namespace std::chrono_literals;

const Scenario codeToolsCatalogue{"The tools that run scripts are in the catalogue of the clients that are admitted, and of no other", [] {
                                      code::CodeTools<webfront::WebFront>::Options options;
                                      options.clients = [](std::string_view client) {
                                          return client == "agent";
                                      };
                                      Running running{options};
                                      then("an admitted client sees the three, with code_read marked read-only", [&] {
                                          const Client agent{*running.service, "agent"};
                                          const auto   listing = agent.list();
                                          for (const auto name : {"code_read", "code_run", "code_api", "measure", "set_stage"})
                                              check(contains(listing, std::string("\"name\":\"") + name + "\""));
                                          const auto read = listing.find("\"name\":\"code_read\"");
                                          const auto run  = listing.find("\"name\":\"code_run\"");
                                          check(listing.find("\"readOnlyHint\":true", read) < run);
                                          check(listing.find("\"readOnlyHint\":false", run) != std::string::npos);
                                      });
                                      then("another client sees the other tools only, and cannot call the three", [&] {
                                          const Client outsider{*running.service, "outsider"};
                                          const auto   listing = outsider.list();
                                          check(!contains(listing, "code_"));
                                          check(contains(listing, "\"name\":\"measure\""));
                                          check(contains(outsider.call("code_run", R"({"script":"return 1"})"), "Unknown tool"));
                                      });
                                  }};

const Scenario codeToolsApi{"code_api tells a script what it may call, and never the tools that run scripts", [] {
                                Running      running;
                                const Client agent{*running.service, "agent"};
                                const auto   answer = agent.call("code_api");
                                then("the reading script has the tools that read only", [&] {
                                    check(contains(answer, "measure("));
                                    const auto read = answer.substr(0,
                                                                    answer.find("\\\"run\\\"") == std::string::npos ? answer.size()
                                                                                                                    : answer.find(",\\\"run\\\""));
                                    check(!contains(read, "set_stage("));
                                });
                                then("the writing script has all the tools of the model, and none of the three", [&] {
                                    check(contains(answer, "set_stage("));
                                    check(!contains(answer, "code_run(") && !contains(answer, "code_read(") && !contains(answer, "code_api("));
                                });
                            }};

const Scenario codeToolsHeadless{"Without a view, a script is refused with a reason that says nothing ran", [] {
                                     Running      running;
                                     const Client agent{*running.service, "agent"};
                                     then("code_run and code_read give the code of the missing view", [&] {
                                         for (const auto name : {"code_run", "code_read"}) {
                                             const auto answer = agent.call(name, R"({"script":"return 1"})");
                                             check(contains(answer, "\"isError\":true"));
                                             check(contains(answer, "webfront.code.noview"));
                                             check(contains(answer, "Nothing was executed"));
                                         }
                                     });
                                     then("arguments that are not a script are refused", [&] {
                                         check(contains(agent.call("code_run", "{}"), "webfront.malformed"));
                                         check(contains(agent.call("code_run", R"({"script":"return 1","more":true})"), "isError"));
                                         // an empty script is judged by the execution, which a headless application never starts: the missing view comes first
                                         check(contains(agent.call("code_run", R"({"script":""})"), "webfront.code.noview"));
                                     });
                                 }};

const Scenario codeToolsReadOnly{"An application can offer reading scripts alone", [] {
                                     code::CodeTools<webfront::WebFront>::Options options;
                                     options.allowRun = false;
                                     Running      running{options};
                                     const Client agent{*running.service, "agent"};
                                     then("code_run is not in the catalogue and code_api gives the reading declarations", [&] {
                                         const auto listing = agent.list();
                                         check(contains(listing, "\"name\":\"code_read\""));
                                         check(!contains(listing, "\"name\":\"code_run\""));
                                         check(!contains(agent.call("code_api"), "set_stage("));
                                     });
                                 }};

const Scenario codeToolsWaiting{"A script that waits for a view and runs out of time is a timeout, and nothing ran", [] {
                                    code::CodeTools<webfront::WebFront>::Options options;
                                    options.limits.duration   = 150ms;
                                    options.runner.openHidden = [] { };
                                    options.runner.openDelay  = 30s;
                                    Running      running{options};
                                    const Client agent{*running.service, "agent"};
                                    then("the call ends with the code of the delay, not after the wait for the view", [&] {
                                        const auto started = std::chrono::steady_clock::now();
                                        const auto answer  = agent.call("code_run", R"({"script":"return 1"})");
                                        check(contains(answer, "\"isError\":true"));
                                        check(contains(answer, "webfront.timeout"));
                                        check(contains(answer, "Nothing was executed"));
                                        check(std::chrono::steady_clock::now() - started < 10s);
                                    });
                                }};

const Scenario codeToolsFilter{"code_api describes the catalogue of the client that asks, and enabling is all or nothing", [] {
                                   then("a tool withheld from a client is not in its declarations", [] {
                                       Running      running{{}, [](std::string_view tool, std::string_view client) {
                                                           return !(tool == "set_stage" && client == "agent");
                                                            }};
                                       const Client agent{*running.service, "agent"};
                                       const Client other{*running.service, "other"};
                                       const auto   seen = agent.call("code_api");
                                       check(contains(seen, "measure(") && !contains(seen, "set_stage("));
                                       check(contains(other.call("code_api"), "set_stage("));
                                   });
                                   then("a name that is taken refuses the whole activation, and it can be tried again", [] {
                                       webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                       app.mcpTool(
                                           "code_api",
                                           [](const mcp::Call&) {
                                               return 1;
                                           },
                                           mcp::expose{.model = true, .description = "Taken"});
                                       requireThrows<std::invalid_argument>([&] {
                                           static_cast<void>(code::CodeTools<webfront::WebFront>::enable(app));
                                       });
                                       // Named: GCC 13 destroys the temporary shared_ptr of *snapshot() before the loop reads it.
                                       const auto catalogue = app.mcpCatalog().snapshot();
                                       for (const auto& tool : *catalogue)
                                           check(tool.name != "code_read" && tool.name != "code_run");
                                   });
                               }};

const Scenario codeToolsOwnName{"With scripts that write off, an application's own code_run is left alone", [] {
                                    then("it stays in the catalogue of a client that is not admitted", [] {
                                        webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                        app.mcpTool(
                                            "code_run",
                                            [](const mcp::Call&) {
                                                return 1;
                                            },
                                            mcp::expose{.model = true, .readOnly = true, .description = "The application's own"});
                                        code::CodeTools<webfront::WebFront>::Options options;
                                        options.allowRun = false;
                                        options.clients  = [](std::string_view) {
                                            return false;
                                        };
                                        const auto tools   = code::CodeTools<webfront::WebFront>::enable(app, options);
                                        const auto offered = tools->offer();
                                        check(offered("code_run", "anyone"));
                                        check(!offered("code_read", "anyone"));
                                        check(!offered("code_api", "anyone"));
                                    });
                                }};
