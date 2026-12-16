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
#include <cmath>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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
        bytes          += body.size();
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

constexpr std::size_t bodyLimit = std::size_t{1} << 22;

/// What a tool answered, read from the real response: the structured content of its result, or nothing when it is an error.
std::optional<std::string> structured(const std::string& body) {
    const webfront::mcp::transport::Object top{body, bodyLimit};
    if (!top.has("result"))
        return std::nullopt;
    const webfront::mcp::transport::Object result{top.raw("result"), bodyLimit};
    if (result.has("isError") && result.raw("isError") == "true")
        return std::nullopt;
    if (!result.has("structuredContent"))
        return std::nullopt;
    return result.raw("structuredContent");
}

struct Volts {
    std::string pin;
    double      volts{};
};
std::optional<Volts> measurement(const std::string& body) {
    const auto content = structured(body);
    if (!content)
        return std::nullopt;
    const webfront::mcp::transport::Object object{*content, bodyLimit};
    return Volts{object.string("pin"), std::stod(object.raw("volts"))};
}

struct Page {
    std::vector<std::string> lines;
    std::optional<int>       next;
};
std::optional<Page> page(const std::string& body) {
    const auto content = structured(body);
    if (!content)
        return std::nullopt;
    const webfront::mcp::transport::Object object{*content, bodyLimit};
    Page                                   result;
    const auto                             text = object.raw("lines");  // the reader borrows it
    webfront::json::Reader                 reader{text};
    reader.array([&] {
        result.lines.push_back(reader.string());
    });
    if (object.has("next") && object.raw("next") != "null")
        result.next = std::stoi(object.raw("next"));
    return result;
}

}  // namespace

int runCodeModeReplay() {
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
                        // The reports of the calls of a script arrive after their answers: wait until the count stops moving.
                        auto settled = [&nested] {
                            auto last = nested.load();
                            for (int stable = 0; stable < 10; ++stable) {
                                std::this_thread::sleep_for(20ms);
                                if (nested.load() != last) {
                                    last   = nested.load();
                                    stable = -1;
                                }
                            }
                            return last;
                        };
                        auto record = [&](std::string task, std::string mode, const Client& client, std::size_t calls, bool correct) {
                            if (!correct)
                                std::cerr << "INCORRECT: " << task << " (" << mode << ")\n";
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
                            const auto  list = structured(direct.call("list_pins"));
                            double      best = -1;
                            std::string bestPin;
                            bool        read = list.has_value();
                            if (list) {
                                const auto               names = webfront::mcp::transport::Object{*list, bodyLimit}.raw("pins");  // the reader borrows it
                                webfront::json::Reader   reader{names};
                                std::vector<std::string> pins;
                                reader.array([&] {
                                    pins.push_back(reader.string());
                                });
                                for (const auto& pin : pins) {
                                    if (!pin.starts_with("P1"))
                                        continue;
                                    const auto reading = measurement(direct.call("measure", "{\"pin\":\"" + pin + "\"}"));
                                    if (!reading || reading->pin != pin) {
                                        read = false;
                                        break;
                                    }
                                    if (reading->volts > best) {
                                        best    = reading->volts;
                                        bestPin = pin;
                                    }
                                }
                            }
                            // The pin the fixture defines as the highest, computed apart from the answers that were read.
                            double      truth = -1;
                            std::string truthPin;
                            int         truthCount = 0;
                            for (int i = 0; i < 24; ++i)
                                if (mcp_code::pinName(i).starts_with("P1")) {
                                    ++truthCount;
                                    if (mcp_code::voltsOf(i) > truth) {
                                        truth    = mcp_code::voltsOf(i);
                                        truthPin = mcp_code::pinName(i);
                                    }
                                }
                            record("measures", "direct", direct, 0, read && bestPin == truthPin && std::abs(best - truth) < 1e-9);
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call(
                                "code_read",
                                R"({"script":"const pins = (await tools.list_pins()).pins.filter((p) => p.startsWith('P1'));\nconst all = [];\nfor (let i = 0; i < pins.length; i += 8) all.push(...await Promise.all(pins.slice(i, i + 8).map((pin) => tools.measure({pin}))));\nall.sort((a, b) => b.volts - a.volts);\nreturn {pin: all[0].pin, volts: all[0].volts, count: all.length};"})");
                            // The answer is read, not searched: the pin, the voltage and the count must all be what the fixture defines.
                            bool ok = false;
                            std::cerr << "measures answer: " << answer.substr(0, 400) << " | expected " << truthPin << " " << truth << " " << truthCount
                                      << "\n";
                            if (const auto content = structured(answer)) {
                                const webfront::mcp::transport::Object value{
                                    webfront::mcp::transport::Object{*content, bodyLimit}
                                    .raw("value"),
                                    bodyLimit
                                };
                                ok = value.string("pin") == truthPin && std::abs(std::stod(value.raw("volts")) - truth) < 1e-9
                                     && value.raw("count") == std::to_string(truthCount);
                            }
                            record("measures", "webfront-code", script, settled() - before, ok);
                        }
                        // The search in a large result.
                        {
                            Client                   direct{*service};
                            std::optional<int>       foundAt;
                            std::vector<std::string> context;
                            for (int offset = 0; offset < mcp_code::logLines && !foundAt; offset += 500) {
                                const auto lines = page(direct.call("read_log", "{\"offset\":" + std::to_string(offset) + ",\"limit\":500}"));
                                if (!lines)
                                    break;
                                for (std::size_t i = 0; i < lines->lines.size(); ++i)
                                    if (lines->lines[i].find("OVERCURRENT") != std::string::npos) {
                                        foundAt = offset + static_cast<int>(i);
                                        for (std::size_t before = i >= 3 ? i - 3 : 0; before < i; ++before)
                                            context.push_back(lines->lines[before]);
                                        break;
                                    }
                            }
                            // The line and the three before it, as the fixture writes them.
                            bool exact = foundAt && *foundAt == mcp_code::overcurrentAt && context.size() == 3;
                            for (std::size_t i = 0; exact && i < context.size(); ++i)
                                exact = context[i] == mcp_code::logLine(mcp_code::overcurrentAt - 3 + static_cast<int>(i));
                            record("log search", "direct", direct, 0, exact);
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call(
                                "code_read",
                                R"({"script":"let offset = 0;\nwhile (offset !== null) {\n  const page = await tools.read_log({offset, limit: 500});\n  const at = page.lines.findIndex((l) => l.includes('OVERCURRENT'));\n  if (at >= 0) return {line: offset + at, before: page.lines.slice(Math.max(0, at - 3), at)};\n  offset = page.next;\n}\nreturn null;"})");
                            record("log search",
                                   "webfront-code",
                                   script,
                                   settled() - before,
                                   has(answer, "\"line\":14227") && has(answer, "line 14224") && has(answer, "line 14225") && has(answer, "line 14226"));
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
                            const std::string text   = "const expected = " + digests
                                                       + ";\nfor (let stage = 1; stage <= 8; ++stage) {\n  await tools.set_stage({stage});\n  if ((await "
                                                         "tools.build_state()).digest !== expected[stage - 1]) return {stage};\n}\nreturn {stage: null};";
                            const auto        answer = script.call("code_run", "{\"script\":" + webfront::json::quote(text) + "}");
                            record("sequential build", "webfront-code", script, settled() - before, has(answer, "\"stage\":6"));
                        }
                        // The short variant: where code costs more.
                        {
                            bench.reset();
                            Client direct{*service};
                            // Both answers are read and compared with what the fixture defines for a bench just reset.
                            const auto reading = measurement(direct.call("measure", R"({"pin":"P1"})"));
                            const auto state   = structured(direct.call("build_state"));
                            bool       right   = reading && reading->pin == "P1" && std::abs(reading->volts - mcp_code::voltsOf(1)) < 1e-9 && state;
                            if (right) {
                                const webfront::mcp::transport::Object built{*state, bodyLimit};
                                right = built.raw("stage") == "0" && built.string("digest") == "00000000";
                            }
                            record("short", "direct", direct, 0, right);
                            const auto before = nested.load();
                            Client     script{*service};
                            const auto answer = script.call("code_read",
                                                            R"({"script":"return [await tools.measure({pin: 'P1'}), await tools.build_state()];"})");
                            bool       both   = false;
                            if (const auto content = structured(answer)) {
                                const auto               value = webfront::mcp::transport::Object{*content, bodyLimit}.raw("value");
                                webfront::json::Reader   reader{value};
                                std::vector<std::string> elements;
                                reader.array([&] {
                                    elements.emplace_back(reader.rawValue());
                                });
                                if (elements.size() == 2) {
                                    const webfront::mcp::transport::Object measured{elements[0], bodyLimit}, built{elements[1], bodyLimit};
                                    both = measured.string("pin") == "P1" && std::abs(std::stod(measured.raw("volts")) - mcp_code::voltsOf(1)) < 1e-9
                                           && built.raw("stage") == "0" && built.string("digest") == "00000000";
                                }
                            }
                            record("short", "webfront-code", script, settled() - before, both);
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
