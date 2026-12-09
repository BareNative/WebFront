// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: The recipe of the measure example (ADR-030, first milestone) as a terminal client and as a client with MCP Apps.
// Thread: ui-loop | Alloc: unrestricted
// LLM: real loopback HTTP; no host renders the view here (test/web mcp-view-specs.mjs does)

#include "../../examples/mcp-measure/Bench.hpp"
#include "McpHttpHarness.hpp"
#include <webfront/mcp/Application.hpp>

#include <cstdio>
#include <string>
#include <thread>

using namespace webfront::test::mcp;

int main() {
    measure_example::Bench bench;
    webfront::WebFront     app{webfront::WebFrontConfig{.port = "0"}};
    measure_example::declare(app, bench);
    const auto service = webfront::mcp::serve(app, {.name = "measure"});
    // Joined whatever happens below: a thread still joinable at the end of the scope would terminate the process.
    struct Server {
        webfront::WebFront& app;
        std::thread         thread{[this] {
            app.run();
        }};
        ~Server() {
            app.stop();
            if (thread.joinable())
                thread.join();
        }
    } server{app};
    const auto url    = service->url();
    const auto port   = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
    const auto token  = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
    int        status = 0;
    const auto expect = [&status](bool held, const std::string& what, const std::string& answer) {
        if (!held) {
            std::fprintf(stderr, "%s: %s\n", what.c_str(), answer.c_str());
            status = 1;
        }
    };
    const auto has = [](const std::string& text, std::string_view part) {
        return text.find(part) != std::string::npos;
    };
    const auto client = [&](std::string_view hello) {
        return [&, session = "Mcp-Session-Id: " + openSession(port, token, hello) + "\r\n"](std::string_view method, std::string_view params) {
            const auto body = "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"" + std::string(method) + "\",\"params\":" + std::string(params) + "}";
            return roundTrip(port, post(port, token, body, session)).body;
        };
    };

    const auto terminal = client(initialize);
    auto       answer   = terminal("tools/list", "{}");
    expect(has(answer, "\"measure\"") && !has(answer, "history") && !has(answer, "ui://"), "the terminal catalogue", answer);
    answer = terminal("tools/call", R"({"name":"measure","arguments":{"pin":3}})");
    expect(has(answer, R"("text":"{\"value\":0.601,\"unit\":\"V\",\"sample\":1}")"), "the textual result", answer);
    answer = terminal("tools/call", R"({"name":"history","arguments":{}})");
    expect(has(answer, "Unknown tool"), "a tool of the view alone", answer);
    for (const auto* pin : {R"({"name":"measure","arguments":{"pin":16}})", R"({"name":"measure","arguments":{"pin":-1}})"}) {
        answer = terminal("tools/call", pin);
        expect(has(answer, "webfront.malformed"), "a pin out of its range", answer);
    }

    const auto viewer = client(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{"extensions":{"io.modelcontextprotocol/ui":{"mimeTypes":["text/html;profile=mcp-app"]}}},"clientInfo":{"name":"viewer","version":"1"}}})");
    answer = viewer("tools/list", "{}");
    expect(has(answer, "\"resourceUri\":\"ui://measure/measure\""), "the view of measure", answer);
    answer = viewer("resources/read", R"({"uri":"ui://measure/measure"})");
    expect(has(answer, "data-webfront-view") && has(answer, "webfront-tools") && has(answer, "webFront.cppFunction(\\\"measure\\\")")
               && has(answer, "\\\"history\\\":")  // the table of the tools a view may call lists the tool of the view alone
               && !has(answer, "src=\\\"measure.js\\\""),
           "the document of the view",
           answer.substr(0, 300));
    // The button of the view measures on the same simulation.
    answer = viewer("tools/call", R"({"name":"measure","arguments":{"pin":3}})");
    expect(has(answer, R"("structuredContent":{"value":0.602,"unit":"V","sample":2})"), "the measure of the view", answer);
    answer = viewer("tools/call", R"({"name":"history","arguments":{}})");
    expect(has(answer, R"("volts":[0.601,0.602])"), "the history of the view", answer);

    return status;
}
