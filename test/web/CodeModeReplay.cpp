// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: Replays the tasks of docs/CODE_MODE_BASELINE.md with the executor and with direct calls, and checks their answers (ADR-032, #952).
// Thread: ui-loop | Alloc: unrestricted
// LLM: no model runs here: the "direct" mode is a deterministic client that issues one call per turn, so the counts are those of the protocol, not of a model

#include "../../examples/mcp-code/Fixture.hpp"
#include "../unit/McpHttpHarness.hpp"
#include <webfront/mcp/CodeTools.hpp>

#include <atomic>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace {

namespace mcp  = webfront::mcp;
namespace code = webfront::mcp::code;
namespace http = webfront::test::mcp;
using namespace std::chrono_literals;

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS>, WEBFRONT_TEST_FRONTEND>;
using UI  = App::UI;

struct Client {
    unsigned short port;
    std::string    token;
    std::string    session;
    std::size_t    requests = 0;  ///< The calls of tools the client sent: the turns of a model.
    std::size_t    bytes    = 0;  ///< The characters of what came back: what a model would read.
    std::size_t    sent     = 0;  ///< The characters of the names and arguments it wrote.

    explicit Client(const mcp::Service& service) {
        const auto url = service.url();
        port           = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
        token          = service.clientEnvironment().at("WEBFRONT_MCP_TOKEN");
        session        = "Mcp-Session-Id: " + http::openSession(port, token) + "\r\n";
    }
    std::string call(const std::string& name, const std::string& arguments = "{}") {
        ++requests;
        sent           += name.size() + arguments.size();
        const auto body = http::roundTrip(port,
                                          http::post(port,
                                                     token,
                                                     "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(requests + 10)
                                                         + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + name + "\",\"arguments\":" + arguments + "}}",
                                                     session))
                              .body;
        bytes += body.size();
        return body;
    }
};

struct Row {
    std::string task, mode;
    std::size_t turns{}, nested{}, characters{}, written{};
    bool        correct = false;
};

/// What a model reads once to write scripts: the declarations of the tools.
struct Api {
    std::size_t characters{};
};

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

}  // namespace

int main() {
    try {
        std::vector<Row> rows;
        std::atomic<int> failed{0};
        {
            App             app{webfront::WebFrontConfig{.port = "0"}};
            mcp_code::Bench bench;
            bench.declare(app);
            std::atomic<std::size_t> nested{0};
            auto                     tools   = code::CodeTools<App>::enable(app);
            const auto               service = mcp::serve(app,
                                                          {.name = "bench",
                                                           .onCall =
                                                               [&nested](const mcp::CallReport& report) {
                                                     if (report.nested)
                                                         ++nested;
                                                 },
                                                           .offerTool = tools->offer()});
            tools->attach(*service);
            std::jthread      worker;
            std::atomic<bool> started{false};
            app.onUIStarted([&](UI) {
                if (started.exchange(true))
                    return;
                worker = std::jthread([&] {
                    try {
                        std::this_thread::sleep_for(400ms);
                        const auto expected = mcp_code::expectedDigests();
                        auto       record   = [&](std::string task, std::string mode, const Client& client, std::size_t calls, bool correct) {
                            rows.push_back({std::move(task), std::move(mode), client.requests, calls, client.bytes, client.sent, correct});
                            if (!correct)
                                ++failed;
                        };
                        {
                            Client declarations{*service};
                            declarations.call("code_api");
                            std::cout << "code_api, read once per conversation: " << declarations.bytes << " characters\n";
                        }
                        // The loop of measurements.
                        {
                            Client      direct{*service};
                            auto        list = direct.call("list_pins");
                            double      best = -1;
                            std::string bestPin;
                            for (int i = 0; i < 24; ++i) {
                                const auto pin = mcp_code::pinName(i);
                                if (!pin.starts_with("P1"))
                                    continue;
                                direct.call("measure", "{\"pin\":\"" + pin + "\"}");
                                if (mcp_code::voltsOf(i) > best) {
                                    best    = mcp_code::voltsOf(i);
                                    bestPin = pin;
                                }
                            }
                            record("measures", "direct", direct, 0, !bestPin.empty() && has(list, "P23"));
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call(
                                "code_read",
                                R"({"script":"const pins = (await tools.list_pins()).pins.filter((p) => p.startsWith('P1'));\nconst all = await Promise.all(pins.map((pin) => tools.measure({pin})));\nall.sort((a, b) => b.volts - a.volts);\nreturn {pin: all[0].pin, volts: all[0].volts, count: all.length};"})");
                            const bool ok = has(answer, "\"pin\":\"" + bestPin + "\"");
                            record("measures", "webfront-code", script, nested.load() - before, ok);
                        }
                        // The search in a large result.
                        {
                            Client direct{*service};
                            bool   found = false;
                            for (int offset = 0; offset < mcp_code::logLines && !found; offset += 500)
                                found = has(direct.call("read_log", "{\"offset\":" + std::to_string(offset) + ",\"limit\":500}"), "OVERCURRENT");
                            record("log search", "direct", direct, 0, found);
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call(
                                "code_read",
                                R"({"script":"let offset = 0;\nwhile (offset !== null) {\n  const page = await tools.read_log({offset, limit: 500});\n  const at = page.lines.findIndex((l) => l.includes('OVERCURRENT'));\n  if (at >= 0) return {line: offset + at, before: page.lines.slice(Math.max(0, at - 3), at)};\n  offset = page.next;\n}\nreturn null;"})");
                            record("log search", "webfront-code", script, nested.load() - before, has(answer, "\"line\":14227") && has(answer, "line 14224"));
                        }
                        // The sequential build.
                        {
                            bench.reset();
                            Client direct{*service};
                            int    wrong = 0;
                            for (int stage = 1; stage <= 8 && wrong == 0; ++stage) {
                                direct.call("set_stage", "{\"stage\":" + std::to_string(stage) + "}");
                                if (!has(direct.call("build_state"), "\"digest\":\"" + expected[static_cast<std::size_t>(stage - 1)] + "\""))
                                    wrong = stage;
                            }
                            record("sequential build", "direct", direct, 0, wrong == mcp_code::faultyStage);
                            bench.reset();
                            std::string digests = "[";
                            for (const auto& digest : expected)
                                digests += (digests.size() > 1 ? ",\"" : "\"") + digest + "\"";
                            digests                 += "]";
                            const auto        before = nested.load();
                            Client            script{*service};
                            const std::string text = "const expected = " + digests
                                                     + ";\nfor (let stage = 1; stage <= 8; ++stage) {\n  await tools.set_stage({stage});\n  if ((await "
                                                       "tools.build_state()).digest !== expected[stage - 1]) return {stage};\n}\nreturn {stage: null};";
                            const auto answer = script.call("code_run", "{\"script\":" + webfront::json::quote(text) + "}");
                            record("sequential build", "webfront-code", script, nested.load() - before, has(answer, "\"stage\":6"));
                        }
                        // The short variant: where code costs more.
                        {
                            bench.reset();
                            Client direct{*service};
                            direct.call("measure", R"({"pin":"P1"})");
                            direct.call("build_state");
                            record("short", "direct", direct, 0, true);
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call("code_read",
                                                            R"({"script":"return [await tools.measure({pin: 'P1'}), await tools.build_state()];"})");
                            record("short", "webfront-code", script, nested.load() - before, has(answer, "\"pin\":\"P1\""));
                        }
                    } catch (const std::exception& error) {
                        std::cerr << "FAILED: " << error.what() << '\n';
                        ++failed;
                    }
                    app.requestClose();
                });
            });
            app.show();
            worker = {};
        }
        std::cout << "| Task | Mode | Turns of the model | Calls inside the script | Characters read | Characters written | Correct |\n| --- | --- | ---: | "
                     "---: | ---: | ---: | --- |\n";
        for (const auto& row : rows)
            std::cout << "| " << row.task << " | " << row.mode << " | " << row.turns << " | " << row.nested << " | " << row.characters << " | " << row.written
                      << " | " << (row.correct ? "yes" : "NO") << " |\n";
        return failed == 0 && rows.size() == 8 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
