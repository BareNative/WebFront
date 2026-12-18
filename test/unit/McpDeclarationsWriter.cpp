// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: Writes the TypeScript declarations of a catalogue with a tool of each form the value contract admits (ADR-032, #945).
// Thread: worker-safe | Alloc: heap-init
// LLM: tool of the developer journey; wf check type-checks its output

// Writes to the file given as argument the declarations of a catalogue whose tools take and return each form of the value
// contract (boolean, text, numbers with bounds, described structures, optional and vector members, nothing) and give their
// own schemas for what the contract does not describe (a dictionary, a value of several types). The developer journey
// type-checks a module that calls them with wf check.

#include <webfront/mcp/Declarations.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace mcp = webfront::mcp;

namespace {
struct Range {
    double low{};
    double high{};
};
struct Probe {
    std::uint8_t               pin{};
    std::string                label;
    bool                       average{};
    std::optional<int>         samples;
    std::vector<Range>         ranges;
    std::optional<std::string> note;
};
struct Reading {
    double              value{};
    std::string         unit;
    std::optional<int>  samples;
    std::vector<double> history;
    Range               range;
};
}  // namespace

template <>
struct webfront::bridge::Struct<Range> {
    static constexpr std::string_view name   = "Range";
    static constexpr auto             fields = std::tuple{field("low", &Range::low), field("high", &Range::high)};
};
template <>
struct webfront::bridge::Struct<Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &Probe::pin, 0, 30),
                                                          field("label", &Probe::label),
                                                          field("average", &Probe::average),
                                                          field("samples", &Probe::samples),
                                                          field("ranges", &Probe::ranges),
                                                          field("note", &Probe::note)};
};
template <>
struct webfront::bridge::Struct<Reading> {
    static constexpr std::string_view name   = "Reading";
    static constexpr auto             fields = std::tuple{field("value", &Reading::value),
                                                          field("unit", &Reading::unit),
                                                          field("samples", &Reading::samples),
                                                          field("history", &Reading::history),
                                                          field("range", &Reading::range)};
};

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: mcp_declarations <output.d.ts>\n";
        return 64;
    }
    webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
    app.mcpTool(
        "measure",
        [](const Probe&) {
            return Reading{};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "Measure a signal on a pin"});
    app.mcpTool(
        "is_ready",
        [] {
            return true;
        },
        mcp::expose{.model = true, .readOnly = true, .description = "Whether the bench is ready"});
    app.mcpTool(
        "name",
        [] {
            return std::string{"bench"};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "The name of the bench"});
    app.mcpTool(
        "pins",
        [] {
            return std::vector<int>{1, 2};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "The pins in use"});
    app.mcpTool("reset", [] { }, mcp::expose{.model = true, .description = "Reset the bench"});
    app.mcpTool(
        "settings",
        [](const std::string&) {
            return mcp::JsonResult{};
        },
        mcp::expose{.model = true, .readOnly = true, .description = "The settings, by name"},
        mcp::JsonSchema{
            .input = R"({"type":"object","properties":{"prefix":{"type":"string"}}})",
            .output =
                R"({"type":"object","properties":{"values":{"type":"object","additionalProperties":{"anyOf":[{"type":"string"},{"type":"number"},{"type":"boolean"}]}}},"required":["values"]})"});
    app.mcpTool(
        "legacy",
        [](const std::string&) {
            return mcp::JsonResult{.text = "done"};
        },
        mcp::expose{.model = true, .description = "A tool that announces no result"},
        mcp::JsonSchema{.input = R"({"type":"object","properties":{"what":{"type":"string"}}})"});
    app.mcpTool("view_only", [](const Probe&) { }, mcp::expose{.app = true, .description = "A tool for a view alone"});

    const std::filesystem::path output = argv[1];
    if (output.has_parent_path())
        std::filesystem::create_directories(output.parent_path());
    std::ofstream file(output, std::ios::binary);
    file << mcp::typeScriptDeclarations(app, "journey");
    if (!file.flush()) {
        std::cerr << "cannot write " << output << "\n";
        return 1;
    }
}
