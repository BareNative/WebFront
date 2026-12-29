// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: The application's MCP (ADR-030): its catalogue, its protocol over HTTP, the calls on the application's context and its lifecycle.
// Thread: thread-safe | Alloc: unrestricted
// LLM: real loopback sockets; no browser

#include "InjectableNetworking.hpp"
#include "McpHttpHarness.hpp"
#include "TemporaryDirectory.hpp"
#include <webfront/mcp/Application.hpp>
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::test::mcp;

namespace mcpapplicationtests {
namespace mcp = webfront::mcp;

struct Probe {
    int pin{};
};
struct Reading {
    double      value{};
    std::string unit;
};

/// An application whose server runs on its own thread, as after show() or start().
struct Running {
    webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
    std::thread        server;
    std::thread::id    serverThread;
    void               start() {
        server       = std::thread([this] { app.run(); });
        serverThread = server.get_id();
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

constexpr std::string_view viewsHello =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{"extensions":{"io.modelcontextprotocol/ui":{"mimeTypes":["text/html;profile=mcp-app"]}}},"clientInfo":{"name":"viewer","version":"1"}}})";

/// A client of one service, with its MCP session.
struct Client {
    unsigned short port;
    std::string    token;
    std::string    session;
    Client(const mcp::Service& service, std::string_view hello = initialize) {
        const auto url = service.url();
        port           = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        token          = service.clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        session        = "Mcp-Session-Id: " + openSession(port, token, hello) + "\r\n";
    }
    [[nodiscard]] std::string send(std::string_view body) const {
        return roundTrip(port, post(port, token, body, session)).body;
    }
    [[nodiscard]] std::string call(std::string_view name, std::string_view arguments = "{}", unsigned id = 7) const {
        return send("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + std::string(name)
                    + "\",\"arguments\":" + std::string(arguments) + "}}");
    }
};

/// A page that is no embedded view, over an injected socket.
struct PageNet : webfront::testing::InjectableNetworking {
    static inline bool accepted{};
    static auto        Accept(Acceptor&) {
        return webfront::networking::ex::then(webfront::networking::ex::just(), []() -> webfront::testing::InjectableSocket {
            if (std::exchange(accepted, true))
                throw std::system_error(std::make_error_code(std::errc::operation_canceled));
            return webfront::testing::InjectableSocket{};
        });
    }
};
struct Page {
    struct Fresh {
        Fresh() {
            webfront::testing::InjectableSocket::reset();
            PageNet::accepted = false;
        }
    } fresh;
    webfront::BasicWF<PageNet, webfront::fs::DefaultFS> app{webfront::WebFrontConfig{.port = "0"}};

    void connect() {
        const std::string upgrade = "GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        webfront::testing::InjectableSocket::receive(std::as_bytes(std::span(upgrade)));
        webfront::msg::Handshake handshake;
        webfront::testing::InjectableSocket::receive(
            webfront::testing::clientFrame(std::span(reinterpret_cast<const std::byte*>(handshake.header().data()), handshake.header().size())));
    }
    static void call(const std::string& name, webfront::msg::CallId callId) {
        webfront::msg::FunctionCall<> message;
        message.setCallId(callId);
        webfront::websocket::Frame<PageNet> frame{std::span(reinterpret_cast<const std::byte*>(message.header().data()), message.header().size())};
        message.encodeParameter(name, frame);
        message.setParametersCount(1);
        frame.freeze();
        webfront::testing::InjectableSocket::receive(webfront::testing::clientFrame(webfront::testing::messagePayload(frame)));
    }
    ~Page() {
        app.shutdown();
        webfront::testing::InjectableSocket::reset();
    }
};

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}
}  // namespace mcpapplicationtests

template <>
struct webfront::bridge::Struct<mcpapplicationtests::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &mcpapplicationtests::Probe::pin, 0, 30)};
};
template <>
struct webfront::bridge::Struct<mcpapplicationtests::Reading> {
    static constexpr std::string_view name = "Reading";
    static constexpr auto fields = std::tuple{field("value", &mcpapplicationtests::Reading::value), field("unit", &mcpapplicationtests::Reading::unit)};
};

const Scenario mcpCatalogue{
    "A tool of the application's MCP is declared whole, once, before the service opens",
    [] {
        using namespace mcpapplicationtests;
        webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
        const auto         anyone  = webfront::callers::anyone;
        const mcp::expose  exposed = {.model = true, .description = "Measures"};
        const auto         measure = [](Probe probe) { return Reading{.value = probe.pin * 1.5, .unit = "V"}; };
        require(app.cppFunction("measure", measure, anyone, exposed));
        require(app.cppFunction("pageOnly", [] { }));

        then("a name already taken by the page stays as it was", [&] {
            check(!app.cppFunction("pageOnly", measure, anyone, exposed));
            check(!app.cppFunction("measure", measure, anyone, exposed));
        });
        then("an incomplete or reserved declaration is refused, and registers nothing", [&] {
            checkThrows<std::invalid_argument>([&] { app.cppFunction("silent", measure, anyone, mcp::expose{.model = true}); });
            checkThrows<std::invalid_argument>([&] { app.cppFunction("hidden", measure, anyone, mcp::expose{.description = "No audience"}); });
            for (const auto* name : {"webfront.session", "a name", ""})
                checkThrows<std::invalid_argument>([&] { app.mcpTool(name, [] { }, exposed); });
            app.mcpTool("only", [] { }, exposed);
            checkThrows<std::invalid_argument>([&] { app.mcpTool("only", [] { }, exposed); });
            checkThrows<std::invalid_argument>([&] { app.cppFunction("only", measure, anyone, exposed); });
            check(!app.hasCppFunction("silent"));
            check(!app.hasCppFunction("only"));
        });
        then("the development registry shows the declared audiences", [&] {
            if constexpr (webfront::inspect::introspection) {
                for (const auto& function : app.registeredFunctions()) {
                    if (function.name == "measure")
                        check(function.mcp == "model");
                    if (function.name == "pageOnly")
                        check(function.mcp.empty());
                }
            }
        });
        then("a service that does not open leaves the catalogue open", [&] {
            webfront::WebFront other{webfront::WebFrontConfig{.port = "0"}};
            other.mcpTool("tied", [] { }, mcp::expose{.model = true, .view = "ghost", .description = "Tied to no view"});
            checkThrows<std::invalid_argument>([&] { static_cast<void>(mcp::serve(other, {.name = "bench"})); });
            checkNothrow([&] { other.mcpTool("later", [] { }, mcp::expose{.model = true, .description = "Declared after the failure"}); });
        });
        then("a function is shared by its name as well as by its address", [&] {
            static const auto named = [] { return 3; };
            int (*plain)()          = +named;
            check(app.cppFunction("byName", *plain, anyone, exposed));
            check(app.cppFunction("byAddress", plain, anyone, exposed));
        });
        then("serving needs a name and closes the catalogue", [&] {
            checkThrows<std::invalid_argument>([&] { static_cast<void>(mcp::serve(app, {.name = ""})); });
            checkThrows<std::invalid_argument>([&] { static_cast<void>(mcp::serve(app, {.name = "bench", .callTimeout = std::chrono::milliseconds{0}})); });
            const auto service = mcp::serve(app, {.name = "bench"});
            checkThrows<std::logic_error>([&] { app.mcpTool("late", [] { }, exposed); });
            checkThrows<std::logic_error>([&] { app.cppFunction("later", measure, anyone, exposed); });
        });
    }};

const Scenario mcpApplicationProtocol{"An MCP client lists and calls the exposed tools of the application", [] {
                                          using namespace mcpapplicationtests;
                                          Running                      running;
                                          auto&                        app = running.app;
                                          std::vector<mcp::CallReport> reports;
                                          std::atomic<bool>            onServer{false};
                                          int                          writes = 0;
                                          std::atomic<int>             unsentRuns{0};
                                          std::atomic<int>             consulted{0};
                                          app.cppFunction(
                                              "measure",
                                              [&](Probe probe) {
                                                  onServer = std::this_thread::get_id() == running.serverThread;
                                                  return Reading{.value = probe.pin * 1.5, .unit = "V"};
                                              },
                                              webfront::callers::localView
                                                  && webfront::callers::when("counted",
                                                                             [&](const webfront::callers::Caller&) {
                                                                                 ++consulted;
                                                                                 return true;
                                                                             }),
                                              mcp::expose{.model = true, .app = true, .readOnly = true, .description = "Measure a pin"});
                                          auto functions = webfront::bridgeFunctions(app);
                                          require(functions.cppFunction(
                                              "light",
                                              [] { return std::string("from the light header"); },
                                              webfront::callers::anyone,
                                              mcp::expose{.model = true, .description = "Registered through Bridge.hpp"}));
                                          app.cppFunction("pageOnly", [] { });
                                          app.mcpTool("reset", [&] { ++writes; }, mcp::expose{.app = true, .description = "Reset the bench"});
                                          app.mcpTool(
                                              "unsendable",
                                              [&] {
                                                  ++unsentRuns;  // the effect is done before the result is found unsendable
                                                  return std::numeric_limits<double>::quiet_NaN();
                                              },
                                              mcp::expose{.model = true, .description = "Acts, then answers what cannot be sent"});
                                          app.mcpTool(
                                              "who",
                                              [](const mcp::Call& call) {
                                                  return call.tool + " " + std::to_string(call.session) + " " + call.client
                                                         + (call.visibility.model ? " model" : "") + (call.visibility.app ? " app" : "");
                                              },
                                              mcp::expose{.model = true, .description = "Describe the call"});
                                          app.mcpTool(
                                              "fail",
                                              [](Probe probe) -> bool {
                                                  if (probe.pin == 1)
                                                      throw webfront::BridgeError("bench:busy", "the bench is busy");
                                                  if (probe.pin == 2)
                                                      throw std::runtime_error("broken \xff");
                                                  return false;
                                              },
                                              mcp::expose{.model = true, .description = "Fail on demand"});
                                          const auto service = mcp::serve(app,
                                                                          {.name         = "bench",
                                                                           .version      = "2.1",
                                                                           .instructions = "Measure before concluding.",
                                                                           .onCall       = [&](const mcp::CallReport& report) { reports.push_back(report); }});
                                          running.start();

                                          then("the listener refuses what the developer listener refuses", [&] {
                                              const auto url = service->url();
                                              checkHttpRefusals(static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1))),
                                                                service->clientEnvironment().at("WEBFRONT_MCP_TOKEN"));
                                          });
                                          then("the token is in the private configuration and the environment, never in the URL", [&] {
                                              const auto token = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
                                              check(token.size() >= 32);
                                              check(!contains(service->url(), token));
                                              std::ifstream     file{service->configuration()};
                                              const std::string configuration{std::istreambuf_iterator<char>(file), {}};
                                              check(contains(configuration, token));
                                              check(contains(configuration, "\"bench\""));
                                              check(service->clientEnvironment().at("WEBFRONT_MCP_CONFIG") == service->configuration().string());
                                          });
                                          then("initialize announces the application and its tools", [&] {
                                              const auto url   = service->url();
                                              const auto port  = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
                                              const auto reply = roundTrip(port, post(port, service->clientEnvironment().at("WEBFRONT_MCP_TOKEN"), initialize));
                                              check(contains(reply.body, R"("serverInfo":{"name":"bench","version":"2.1"})"));
                                              check(contains(reply.body, R"("capabilities":{"tools":{},"resources":{}})"));
                                              check(contains(reply.body, "Measure before concluding."));
                                          });
                                          then("a client without MCP Apps sees the tools of the model only", [&] {
                                              const Client text{*service};
                                              const auto   list = text.send(listTools);
                                              check(contains(list, R"("name":"measure")"));
                                              check(contains(list, R"("name":"who")"));
                                              check(!contains(list, "pageOnly"));
                                              check(!contains(list, "reset"));
                                              check(!contains(list, "_meta"));
                                              check(contains(list, R"("readOnlyHint":true)"));
                                              check(contains(list, R"("maximum":30)"));
                                              check(contains(text.call("reset"), "Unknown tool"));
                                              check(contains(text.call("pageOnly"), "Unknown tool"));
                                              check(writes == 0);
                                          });
                                          then("a client that spells its MIME type with an escape is a client with MCP Apps", [&] {
                                              std::string hello(viewsHello);
                                              hello.replace(hello.find("text/html"), 9, "text\\/html");
                                              const Client viewer{*service, hello};
                                              check(contains(viewer.send(listTools), R"("visibility":["app"])"));
                                          });
                                          then("a client with MCP Apps also sees the tools of the views, with their visibility", [&] {
                                              const Client viewer{*service, viewsHello};
                                              const auto   list = viewer.send(listTools);
                                              check(contains(list, R"("visibility":["model","app"])"));
                                              check(contains(list, R"("visibility":["app"])"));
                                              const auto answer = viewer.call("reset");
                                              check(contains(answer, R"("isError":false)"));
                                              check(contains(answer, "Done."));
                                              check(!contains(answer, "structuredContent"));
                                              check(writes == 1);
                                          });
                                          then("a call runs on the application's context, whatever the page requires, and answers structured content", [&] {
                                              const Client text{*service};
                                              const auto   answer = text.call("measure", R"({"pin":4})");
                                              check(contains(answer, R"("structuredContent":{"value":6,"unit":"V"})"));
                                              check(contains(answer, R"("isError":false)"));
                                              check(onServer.load());
                                              check(consulted == 0);  // the page's requirement is not MCP's admission
                                              check(contains(text.call("light"), R"("structuredContent":{"value":"from the light header"})"));
                                              check(contains(text.call("who"), "who "));
                                              check(contains(text.call("who"), " test model"));
                                          });
                                          then("a failure carries a code, and the observer sees no argument", [&] {
                                              const Client text{*service};
                                              reports.clear();
                                              check(contains(text.call("measure", R"({"pin":31})"), R"("code":"webfront.malformed")"));
                                              check(contains(text.call("measure", R"({"pin":1,"x":2})"), "webfront.malformed"));
                                              check(contains(text.call("fail", R"({"pin":1})"), R"("code":"bench:busy")"));
                                              const auto broken = text.call("fail", R"({"pin":2})");
                                              check(contains(broken, "webfront.error"));
                                              check(contains(broken, "broken ?"));
                                              check(contains(text.call("fail", R"({"pin":3})"), R"("structuredContent":{"value":false})"));
                                              running.stop();  // the reports are written on the server thread
                                              require(reports.size() == 5);
                                              check(!reports[0].succeeded);
                                              check(reports[2].code == "bench:busy");
                                              check(reports[2].tool == "fail");
                                              check(reports[2].client == "test");
                                              check(reports[4].succeeded);
                                              check(reports[4].code.empty());
                                              for (const auto& report : reports)
                                                  check(report.arguments.empty());
                                          });
                                          then("a result that cannot be sent is no refusal of the arguments", [&] {
                                              const Client text{*service};
                                              reports.clear();
                                              const auto answer = text.call("unsendable");
                                              check(contains(answer, "webfront.error"));
                                              check(contains(answer, "The tool ran"));
                                              check(!contains(answer, "webfront.malformed"));
                                              check(unsentRuns == 1);
                                          });
                                          then("the name a client gives itself is cut and cleaned before the observer reads it", [&] {
                                              std::string hello(initialize);
                                              hello.replace(hello.find("\"test\""), 6, "\"a\\u001b[2J" + std::string(100, 'n') + "\"");
                                              const Client forged{*service, hello};
                                              reports.clear();
                                              check(contains(forged.call("who"), "who "));
                                              running.stop();
                                              require(reports.size() == 1);
                                              check(reports[0].client == "a?[2J" + std::string(59, 'n') + "...");
                                          });
                                      }};

const Scenario mcpApplicationLifecycle{"The application's MCP ends with its service or its application", [] {
                                           using namespace mcpapplicationtests;
                                           const mcp::expose exposed{.model = true, .description = "Answers"};

                                           then("destroying the service removes its configuration and its token does not come back", [&] {
                                               webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                               auto               service = mcp::serve(app, {.name = "bench"});
                                               const auto         file    = service->configuration();
                                               const auto         first   = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
                                               const auto         url     = service->url();
                                               const auto         port    = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
                                               service.reset();
                                               check(!std::filesystem::exists(file));
                                               check(!std::filesystem::exists(file.parent_path()));
                                               std::unique_ptr<mcp::Service> again;
                                               for (int attempt = 0; !again && attempt < 100; ++attempt) {
                                                   try {
                                                       again = mcp::serve(app, {.name = "bench", .port = port});
                                                   } catch (const transport::BindError& error) {
                                                       require(error.addressInUse());
                                                       std::this_thread::sleep_for(std::chrono::milliseconds(50));
                                                   }
                                               }
                                               require(again != nullptr);
                                               check(again->clientEnvironment().at("WEBFRONT_MCP_TOKEN") != first);
                                               check(roundTrip(port, post(port, first, initialize)).status == 401);
                                           });
                                           then("shutting the application down closes a service that is still held, and ends the call it waits for", [&] {
                                               auto running = std::make_unique<Running>();
                                               running->app.mcpTool("answer", [] { return 42; }, exposed);
                                               const auto   service = mcp::serve(running->app, {.name = "bench"});
                                               const auto   file    = service->configuration();
                                               const Client client{*service};
                                               // The server never runs: the call waits until the application leaves.
                                               auto pending = std::async(std::launch::async, [&] { return client.call("answer"); });
                                               check(pending.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout);
                                               running.reset();
                                               require(pending.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
                                               check(contains(pending.get(), "webfront.cancelled"));
                                               check(!std::filesystem::exists(file));
                                               service->close();
                                           });
                                           then("a call the application does not run in time is answered as timed out", [&] {
                                               Running running;
                                               int     runs = 0;
                                               running.app.mcpTool("answer", [&] { return ++runs; }, exposed);
                                               const auto   service = mcp::serve(running.app, {.name = "bench", .callTimeout = std::chrono::milliseconds(200)});
                                               const Client client{*service};
                                               check(contains(client.call("answer"), "webfront.timeout"));
                                               running.start();
                                               std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                               running.stop();
                                               check(runs == 0);  // the abandoned call never starts
                                           });
                                           then("an application that does not run holds a bounded number of calls", [&] {
                                               Running running;
                                               running.app.mcpTool("answer", [] { return 1; }, exposed);
                                               const auto   service = mcp::serve(running.app, {.name = "bench", .callTimeout = std::chrono::milliseconds(20)});
                                               const Client client{*service};
                                               for (unsigned id = 0; id < 64; ++id)
                                                   check(contains(client.call("answer", "{}", id + 10), "webfront.timeout"));
                                               check(contains(client.call("answer", "{}", 99), "too many calls waiting"));
                                               running.start();  // the queued calls start and leave
                                               std::this_thread::sleep_for(std::chrono::milliseconds(300));
                                               check(contains(client.call("answer", "{}", 100), "\"isError\":false"));
                                               running.stop();
                                           });
                                           then("a tool may close its own service", [&] {
                                               Running                       running;
                                               std::unique_ptr<mcp::Service> service;
                                               running.app.mcpTool("quit", [&] { service->close(); }, exposed);
                                               service = mcp::serve(running.app, {.name = "bench"});
                                               const Client client{*service};
                                               running.start();
                                               check(contains(client.call("quit"), "webfront.cancelled"));
                                               running.stop();
                                               check(!std::filesystem::exists(service->configuration()));
                                           });
                                       }};

const Scenario mcpPageAdmission{"The page keeps the whole requirement of a function it shares with MCP", [] {
                                    using namespace mcpapplicationtests;
                                    Page              page;
                                    int               runs = 0, consulted = 0;
                                    const mcp::expose exposed{.model = true, .description = "Answers"};
                                    const auto        proven = webfront::callers::when("proven", [&](const webfront::callers::Caller& caller) {
                                        ++consulted;
                                        return caller.embeddedView;
                                    });
                                    page.app.cppFunction("guarded", [&] { return ++runs; }, webfront::callers::anyone && proven, exposed);
                                    page.app.cppFunction("open", [] { return std::string("open to the page"); }, webfront::callers::anyone, exposed);
                                    page.connect();
                                    then("an ordinary page is refused the guarded function and runs the open one", [&] {
                                        Page::call("guarded", 2);
                                        check(webfront::testing::InjectableSocket::wrote(std::string(webfront::bridge_code::denied)));
                                        check(runs == 0);
                                        check(consulted == 1);
                                        Page::call("open", 3);
                                        check(webfront::testing::InjectableSocket::wrote("open to the page"));
                                    });
                                }};

const Scenario mcpViewTable{"The table of the tools a view may call is safe in its page and holds those of its audience only", [] {
                                using namespace mcpapplicationtests;
                                std::vector<mcp::detail::Tool> tools(2);
                                tools[0].name    = "shown";
                                tools[0].exposed = {.model = true, .app = true};
                                tools[0].shapes  = R"({"in":{"t":[["</script><b>",["s"]]]},"out":"n"})";
                                tools[1].name    = "model only";
                                tools[1].exposed = {.model = true};
                                tools[1].shapes  = R"({"in":null,"out":"n"})";
                                then("a tool of the model alone is absent, and a < never ends the element", [&] {
                                    const auto table = mcp::detail::viewTable(tools);
                                    check(contains(table, R"("shown")"));
                                    check(!contains(table, "model only"));
                                    check(!contains(table, "</script"));
                                    check(contains(table, "\\u003c/script>"));
                                });
                                then("a document without the bridge is served as it is, and the table counts in its size", [&] {
                                    const mcp::View plain{.name = "measure", .html = "<p>plain</p>"};
                                    check(contains(mcp::detail::makeResource(plain, "bench", 4096, "{\"x\":1}").read, "<p>plain</p>"));
                                    check(!contains(mcp::detail::makeResource(plain, "bench", 4096, "{\"x\":1}").read, "webfront-tools"));
                                    const mcp::View bridged{.name = "measure", .html = "<script data-webfront-view>x</script>"};
                                    check(contains(mcp::detail::makeResource(bridged, "bench", 4096, "{\"x\":1}").read, "webfront-tools"));
                                    checkThrows<std::invalid_argument>(
                                        [&] { static_cast<void>(mcp::detail::makeResource(bridged, "bench", 400, std::string(1000, ' '))); });
                                    const mcp::View twice{.name = "measure",
                                                          .html = "<script>'<script data-webfront-view'</script><script data-webfront-view>x</script>"};
                                    checkThrows<std::invalid_argument>([&] { static_cast<void>(mcp::detail::makeResource(twice, "bench", 4096, "{}")); });
                                });
                            }};

const Scenario mcpViewResources{
    "The views of an application are resources of the clients that show them",
    [] {
        using namespace mcpapplicationtests;
        webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
        app.mcpTool("measure", [] { return 1; }, mcp::expose{.model = true, .app = true, .view = "measure", .description = "Measure"});
        const mcp::View view{.name = "measure", .html = "<!DOCTYPE html><p>measure \"é\"</p>"};
        const auto      refused = [&](std::vector<mcp::View> views, std::size_t limit = 4096) {
            checkThrows<std::invalid_argument>([&] { static_cast<void>(mcp::serve(app, {.name = "my bench", .views = views, .resourceLimit = limit})); });
        };
        then("a tool names a view the application has, once, within the limit, without the loopback", [&] {
            refused({});
            refused({view, view});
            refused({view}, 100);
            refused({
                mcp::View{.name = "measure", .html = "<p>\xE9</p>"}
            });  // not UTF-8
            for (const auto* domain : {"https://localhost",
                                       "https://127.0.0.1:9",
                                       "http://example.com",
                                       "https://2130706433",
                                       "https://10.1.2.3",
                                       "https://192.168.0.9",
                                       "https://169.254.169.254",
                                       "https://172.31.0.1",
                                       "https://100.100.0.1",
                                       "https://256.1.1.1",
                                       "https://example.com:99999",
                                       "https://example.com:0"})
                refused({
                    mcp::View{.name = "measure", .html = "x", .connectDomains = {domain}}
                });
        });
        const auto service = mcp::serve(app, {.name = "my bench", .views = {view}});
        then("a client with MCP Apps lists and reads them, and its tools point to them", [&] {
            const Client viewer{*service, viewsHello};
            check(contains(viewer.send(listTools), R"("_meta":{"ui":{"resourceUri":"ui://my%20bench/measure","visibility":["model","app"]}})"));
            const auto list = viewer.send(R"({"jsonrpc":"2.0","id":3,"method":"resources/list"})");
            check(contains(list, R"("uri":"ui://my%20bench/measure","mimeType":"text/html;profile=mcp-app","name":"measure")"));
            check(contains(list, R"("_meta":{"ui":{"csp":{},"permissions":{}}})"));
            const auto read = viewer.send(R"({"jsonrpc":"2.0","id":4,"method":"resources/read","params":{"uri":"ui://my%20bench/measure"}})");
            check(contains(read, R"("text":"<!DOCTYPE html><p>measure \"é\"</p>")"));
            check(contains(viewer.send(R"({"jsonrpc":"2.0","id":5,"method":"resources/read","params":{"uri":"ui://my%20bench/other"}})"), "-32002"));
            check(contains(viewer.send(R"({"jsonrpc":"2.0","id":6,"method":"resources/list","params":{"cursor":"x"}})"), "-32602"));
            check(contains(viewer.send(R"({"jsonrpc":"2.0","id":7,"method":"resources/read","params":{}})"), "-32602"));
        });
        then("a terminal client sees no resource and no pointer to one", [&] {
            const Client text{*service};
            check(!contains(text.send(listTools), "ui://"));
            check(contains(text.send(R"({"jsonrpc":"2.0","id":3,"method":"resources/list"})"), R"("resources":[])"));
            check(contains(text.send(R"({"jsonrpc":"2.0","id":4,"method":"resources/read","params":{"uri":"ui://my%20bench/measure"}})"), "-32002"));
        });
    }};
