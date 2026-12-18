// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — examples
// Role: The fixture of docs/CODE_MODE_BASELINE.md: five deterministic tools (seed 942) that an agent's script calls (ADR-032).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the data are a function of the seed alone, so that a difference between two modes is the mode's

#pragma once

#include <webfront/mcp/Application.hpp>
#include <webfront/WebFront.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mcp_code {

struct PinArguments {
    std::string pin;
};
struct Pins {
    std::vector<std::string> pins;
};
struct Measurement {
    std::string pin;
    double      volts{};
    std::string unit;
};
struct LogArguments {
    std::int32_t offset{};
    std::int32_t limit{};
};
struct LogPage {
    std::vector<std::string>    lines;
    std::optional<std::int32_t> next;
};
struct StageArguments {
    std::int32_t stage{};
};
struct StageResult {
    std::int32_t stage{};
    bool         ok{};
};
struct BuildState {
    std::int32_t stage{};
    std::string  digest;
};

}  // namespace mcp_code

template <>
struct webfront::bridge::Struct<mcp_code::PinArguments> {
    static constexpr std::string_view name   = "PinArguments";
    static constexpr auto             fields = std::tuple{field("pin", &mcp_code::PinArguments::pin)};
};
template <>
struct webfront::bridge::Struct<mcp_code::Pins> {
    static constexpr std::string_view name   = "Pins";
    static constexpr auto             fields = std::tuple{field("pins", &mcp_code::Pins::pins)};
};
template <>
struct webfront::bridge::Struct<mcp_code::Measurement> {
    static constexpr std::string_view name   = "Measurement";
    static constexpr auto             fields = std::tuple{field("pin", &mcp_code::Measurement::pin),
                                                          field("volts", &mcp_code::Measurement::volts),
                                                          field("unit", &mcp_code::Measurement::unit)};
};
template <>
struct webfront::bridge::Struct<mcp_code::LogArguments> {
    static constexpr std::string_view name   = "LogArguments";
    static constexpr auto             fields = std::tuple{field("offset", &mcp_code::LogArguments::offset, 0, 19999),
                                                          field("limit", &mcp_code::LogArguments::limit, 1, 500)};
};
template <>
struct webfront::bridge::Struct<mcp_code::LogPage> {
    static constexpr std::string_view name   = "LogPage";
    static constexpr auto             fields = std::tuple{field("lines", &mcp_code::LogPage::lines), field("next", &mcp_code::LogPage::next)};
};
template <>
struct webfront::bridge::Struct<mcp_code::StageArguments> {
    static constexpr std::string_view name   = "StageArguments";
    static constexpr auto             fields = std::tuple{field("stage", &mcp_code::StageArguments::stage, 1, 8)};
};
template <>
struct webfront::bridge::Struct<mcp_code::StageResult> {
    static constexpr std::string_view name   = "StageResult";
    static constexpr auto             fields = std::tuple{field("stage", &mcp_code::StageResult::stage), field("ok", &mcp_code::StageResult::ok)};
};
template <>
struct webfront::bridge::Struct<mcp_code::BuildState> {
    static constexpr std::string_view name   = "BuildState";
    static constexpr auto             fields = std::tuple{field("stage", &mcp_code::BuildState::stage), field("digest", &mcp_code::BuildState::digest)};
};

namespace mcp_code {

inline constexpr std::uint32_t seed          = 942;
inline constexpr int           logLines      = 20000;
inline constexpr int           overcurrentAt = 14227;  ///< The line (0-based) of the one OVERCURRENT.
inline constexpr int           faultyStage   = 6;

/// The 24 pins: P0 to P23.
inline std::string pinName(int index) {
    return "P" + std::to_string(index);
}

inline std::uint32_t mix(std::uint32_t value) {
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    value ^= value >> 16;
    return value;
}

/// The voltage of a pin: from 0 to 5 V, in hundredths.
inline double voltsOf(int pin) {
    return static_cast<double>(mix(seed * 1000U + static_cast<std::uint32_t>(pin)) % 501U) / 100.0;
}

inline std::string logLine(int line) {
    if (line == overcurrentAt)
        return "line " + std::to_string(line) + " ch" + std::to_string(line % 7) + " OVERCURRENT on rail " + std::to_string(line % 5);
    return "line " + std::to_string(line) + " ch" + std::to_string(line % 7) + " rail " + std::to_string(line % 5) + " ok "
           + std::to_string(mix(seed + static_cast<std::uint32_t>(line)) % 1000U);
}

inline std::string chain(std::string previous, int stage, bool faulty) {
    std::uint32_t hash = 2166136261U;
    for (const char c : previous + "/" + std::to_string(stage) + (faulty ? "!" : ""))
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619U;
    char text[9];
    std::snprintf(text, sizeof text, "%08x", hash);
    return text;
}

/// The digest each stage should give when the build is sound: what the prompt of the third task states.
inline std::vector<std::string> expectedDigests() {
    std::vector<std::string> out;
    std::string              digest = "00000000";
    for (int stage = 1; stage <= 8; ++stage)
        out.push_back(digest = chain(digest, stage, false));
    return out;
}

/// The state of the build, and the five tools over it.
class Bench {
public:
    template <typename App>
    void declare(App& app) {
        const auto reads = [](const char* description) {
            return webfront::mcp::expose{.model = true, .readOnly = true, .description = description};
        };
        app.mcpTool(
            "list_pins",
            [] {
                Pins out;
                for (int i = 0; i < 24; ++i)
                    out.pins.push_back(pinName(i));
                return out;
            },
            reads("The 24 pins of the bench, P0 to P23"));
        app.mcpTool(
            "measure",
            [](const PinArguments& arguments) {
                if (arguments.pin.size() < 2 || arguments.pin[0] != 'P')
                    throw webfront::BridgeError("bench:unknown-pin", "No such pin");
                // The names the bench has are the only ones that count: a number outside `int` is never converted.
                int index = -1;
                for (int candidate = 0; candidate < 24 && index < 0; ++candidate)
                    if (pinName(candidate) == arguments.pin)
                        index = candidate;
                if (index < 0)
                    throw webfront::BridgeError("bench:unknown-pin", "No such pin");
                return Measurement{.pin = arguments.pin, .volts = voltsOf(index), .unit = "V"};
            },
            reads("The voltage of one pin"));
        app.mcpTool(
            "read_log",
            [](const LogArguments& arguments) {
                LogPage   page;
                const int end = std::min(logLines, arguments.offset + arguments.limit);
                for (int line = arguments.offset; line < end; ++line)
                    page.lines.push_back(logLine(line));
                if (end < logLines)
                    page.next = end;
                return page;
            },
            reads("A page of the log, at most 500 lines"));
        app.mcpTool(
            "set_stage",
            [this](const StageArguments& arguments) {
                const std::scoped_lock lock{mutex};
                if (arguments.stage != applied + 1)
                    return StageResult{.stage = arguments.stage, .ok = false};
                digest  = chain(digest, arguments.stage, arguments.stage == faultyStage);
                applied = arguments.stage;
                return StageResult{.stage = arguments.stage, .ok = true};
            },
            webfront::mcp::expose{.model = true, .description = "Applies the next stage of the build, from 1 to 8, in order"});
        app.mcpTool(
            "build_state",
            [this] {
                const std::scoped_lock lock{mutex};
                return BuildState{.stage = applied, .digest = digest};
            },
            reads("The last stage applied and the digest of the build so far"));
    }
    /// Starts again from the first stage.
    void reset() {
        const std::scoped_lock lock{mutex};
        applied = 0;
        digest  = "00000000";
    }

private:
    std::mutex  mutex;
    int         applied = 0;
    std::string digest  = "00000000";
};

}  // namespace mcp_code
