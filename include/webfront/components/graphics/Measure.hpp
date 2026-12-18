// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — components/graphics
// Role: The protocol to compare presentation paths: a trace of frames per stage, its summary and its export (#925, #901).
// Thread: worker-safe | Alloc: unrestricted
// LLM: pure computation, standard library only; a measure that was not made is absent, never zero, and a submission trace never claims a displayed rate


// Production, submission, presentation and observed display are four different instants, and a path that only knows the
// first two must not speak of the last. A `Trace` records, for each frame, the stamps that exist with the source of each
// stage; `summarize()` computes intervals (nearest-rank p50, p95 and p99), missed sequences and intervals, input-to-image latency
// and says in `unavailable` what the trace cannot tell. `toJson()` and `samplesCsv()` are the format that the measures of
// the real adapters (#902, #903) are compared in.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace webfront::graphics::measure {

/// Nanoseconds on the clock named by the trace.
using Nanoseconds = std::int64_t;

enum class Stage : std::uint8_t {
    production,    ///< The engine has the frame's content (its state is computed or its commands recorded).
    submission,    ///< The frame is handed to the GPU queue.
    presentation,  ///< The GPU or the presentation engine reports it finished or queued for display.
    display,       ///< The frame was seen by the display: a compositor's or panel's feedback, or an external capture.
};
inline constexpr std::array<Stage, 4> stages{Stage::production, Stage::submission, Stage::presentation, Stage::display};

[[nodiscard]] constexpr std::string_view toString(Stage stage) noexcept {
    switch (stage) {
        case Stage::production:
            return "production";
        case Stage::submission:
            return "submission";
        case Stage::presentation:
            return "presentation";
        case Stage::display:
            return "display";
    }
    return "unknown";
}

/// Where the stamps of a stage come from. `none` is a stage that was not measured.
enum class Source : std::uint8_t {
    none,
    cpuClock,            ///< The program's own monotonic clock around a call.
    simulated,           ///< An engine without a GPU: the stamps say when the simulation finished.
    gpuTimestamp,        ///< GPU timestamp queries, calibrated to the clock of the trace.
    presentFeedback,     ///< The presentation engine's feedback (a swapchain's present timing or statistics).
    compositorFeedback,  ///< The compositor's own report of when it showed the frame (Wayland presentation feedback, DWM).
    externalCapture,     ///< A camera, a photodiode or a capture card looking at the display.
};

[[nodiscard]] constexpr std::string_view toString(Source source) noexcept {
    switch (source) {
        case Source::none:
            return "none";
        case Source::cpuClock:
            return "cpu-clock";
        case Source::simulated:
            return "simulated";
        case Source::gpuTimestamp:
            return "gpu-timestamp";
        case Source::presentFeedback:
            return "present-feedback";
        case Source::compositorFeedback:
            return "compositor-feedback";
        case Source::externalCapture:
            return "external-capture";
    }
    return "unknown";
}

/// Whether stamps of this source say when pixels were shown, rather than when work was queued or finished.
[[nodiscard]] constexpr bool observesDisplay(Source source) noexcept {
    return source == Source::compositorFeedback || source == Source::externalCapture;
}

/// What showed the frames. Only a physical display says anything about what a user sees.
enum class DisplayKind : std::uint8_t { unknown, physical, virtualMachine, xvfb };

[[nodiscard]] constexpr std::string_view toString(DisplayKind kind) noexcept {
    switch (kind) {
        case DisplayKind::unknown:
            return "unknown";
        case DisplayKind::physical:
            return "physical";
        case DisplayKind::virtualMachine:
            return "virtual-machine";
        case DisplayKind::xvfb:
            return "xvfb";
    }
    return "unknown";
}

struct FrameRecord {
    std::uint64_t                             sequence{};
    std::array<std::optional<Nanoseconds>, 4> at{};     ///< By Stage; absent when not recorded.
    std::optional<Nanoseconds>                input{};  ///< The input this frame is the first to answer, when it answers one.
};

struct Trace {
    std::string                  name{};
    std::string                  clock{};  ///< "CLOCK_MONOTONIC", "QueryPerformanceCounter", "mach_absolute_time", or the calibration used.
    std::array<Source, 4>        sources{Source::none, Source::none, Source::none, Source::none};
    DisplayKind                  display{DisplayKind::unknown};
    double                       targetHz{0};       ///< The cadence the path was asked for; 0 when none.
    std::vector<FrameRecord>     frames{};
    std::optional<double>        cpuPercent{};      ///< Of one core, over the run.
    std::optional<double>        gpuPercent{};
    std::optional<std::uint32_t> copiesPerFrame{};  ///< Copies of the image between its production and the display; 0 for none.
};

struct Percentiles {
    double p50{0};
    double p95{0};
    double p99{0};
    double max{0};
};

struct StageSummary {
    Stage       stage{};
    Source      source{Source::none};
    std::size_t recorded{0};
    std::size_t missedSequences{0};  ///< Frames between the first and the last recorded one that have no stamp here.
    /// Intervals longer than 1.5 periods of the target cadence; absent (`null` in the exports) without a target cadence, which is
    /// not the same as no late interval.
    std::optional<std::size_t> missedIntervals{};
    std::optional<Percentiles> intervalMs{};  ///< Between the stamps of consecutive frames; absent with fewer than two.
};

struct Summary {
    std::string               name{};
    std::string               clock{};  ///< The clock of the stamps (`Trace::clock`), kept with the numbers it explains.
    double                    targetHz{0};
    double                    periodMs{0};
    std::vector<StageSummary> stages{};
    /// The rate the display showed frames at; present only when stamps that observe the display exist.
    std::optional<double>        displayedHz{};
    std::optional<Percentiles>   inputToImageMs{};
    Stage                        latencyEnd{Stage::display};  ///< The stage the latency was measured to.
    DisplayKind                  display{DisplayKind::unknown};
    std::optional<double>        cpuPercent{};
    std::optional<double>        gpuPercent{};
    std::optional<std::uint32_t> copiesPerFrame{};
    /// What the trace cannot tell, each with its reason: absence is stated, never zero.
    std::vector<std::string> unavailable{};
    std::vector<std::string> notes{};
};

/// @brief Nearest-rank percentile of `sorted` (ascending, not empty): the value at rank ceil(p * n), 1 based.
[[nodiscard]] inline double nearestRank(const std::vector<double>& sorted, double p) {
    const auto n    = static_cast<double>(sorted.size());
    auto       rank = static_cast<std::size_t>(std::ceil(p * n));
    rank            = std::clamp<std::size_t>(rank, 1, sorted.size());
    return sorted[rank - 1];
}

[[nodiscard]] inline std::optional<Percentiles> percentiles(std::vector<double> values) {
    if (values.empty())
        return std::nullopt;
    std::ranges::sort(values);
    return Percentiles{nearestRank(values, 0.50), nearestRank(values, 0.95), nearestRank(values, 0.99), values.back()};
}

/// @brief The intervals the trace allows, summarized. Pure: the same trace gives the same summary.
[[nodiscard]] inline Summary summarize(const Trace& trace) {
    Summary summary;
    summary.name           = trace.name;
    summary.clock          = trace.clock;
    summary.targetHz       = trace.targetHz;
    summary.periodMs       = trace.targetHz > 0 ? 1000.0 / trace.targetHz : 0;
    summary.display        = trace.display;
    summary.cpuPercent     = trace.cpuPercent;
    summary.gpuPercent     = trace.gpuPercent;
    summary.copiesPerFrame = trace.copiesPerFrame;

    std::vector<FrameRecord> frames = trace.frames;
    std::ranges::sort(frames, {}, &FrameRecord::sequence);

    for (const auto stage : stages) {
        const auto   index = static_cast<std::size_t>(stage);
        StageSummary item;
        item.stage  = stage;
        item.source = trace.sources[index];
        std::vector<double>          intervals;
        std::optional<std::uint64_t> previousSequence;
        std::optional<Nanoseconds>   previousStamp;
        std::optional<std::uint64_t> first, last;
        for (const auto& frame : frames) {
            const auto& stamp = frame.at[index];
            if (!stamp)
                continue;
            ++item.recorded;
            if (!first)
                first = frame.sequence;
            last = frame.sequence;
            if (previousSequence && frame.sequence == *previousSequence + 1) {
                const double ms = static_cast<double>(*stamp - *previousStamp) / 1e6;
                intervals.push_back(ms);
                if (summary.periodMs > 0) {
                    if (!item.missedIntervals)
                        item.missedIntervals = 0;  // an interval was evaluated: zero is a measurement from here on
                    if (ms > 1.5 * summary.periodMs)
                        ++*item.missedIntervals;
                }
            }
            previousSequence = frame.sequence;
            previousStamp    = stamp;
        }
        if (first && last)
            item.missedSequences = static_cast<std::size_t>(*last - *first + 1) - item.recorded;
        item.intervalMs = percentiles(std::move(intervals));
        if (item.recorded == 0 && item.source != Source::none)
            summary.notes.push_back(std::string(toString(stage)) + ": the source " + std::string(toString(item.source)) + " recorded no stamp");
        if (item.recorded > 0 && item.source == Source::none)
            summary.notes.push_back(std::string(toString(stage)) + ": stamps exist but their source is not named");
        if (item.recorded == 0)
            summary.unavailable.push_back(std::string(toString(stage)) + ": not measured");
        summary.stages.push_back(std::move(item));
    }

    // A displayed rate needs stamps that observe the display, and says nothing a user would see off a physical one.
    const auto& shown = summary.stages[static_cast<std::size_t>(Stage::display)];
    if (shown.recorded >= 2 && observesDisplay(shown.source)) {
        std::optional<Nanoseconds> firstStamp, lastStamp;
        for (const auto& frame : frames)
            if (const auto& stamp = frame.at[static_cast<std::size_t>(Stage::display)]) {
                if (!firstStamp)
                    firstStamp = stamp;
                lastStamp = stamp;
            }
        const double seconds = static_cast<double>(*lastStamp - *firstStamp) / 1e9;
        if (seconds > 0)
            summary.displayedHz = static_cast<double>(shown.recorded - 1) / seconds;
        if (trace.display != DisplayKind::physical)
            summary.notes.push_back("the display is " + std::string(toString(trace.display)) + ": its rate is not what a user would see on a physical screen");
    } else {
        summary.unavailable.push_back("displayed rate: no stamp observes the display (a trace of submissions or presentations does not tell it)");
    }

    // Input to image: to the display when it was observed, else to the deepest stage there is, and it says which.
    // The end is the deepest stage that a frame answering an input was stamped at, and the display only counts when its stamps
    // observe the display: compositor feedback of other frames, or a stamp that is a promise, does not make it an end.
    Stage end = Stage::production;
    for (const auto stage : stages) {
        if (stage == Stage::display && !observesDisplay(summary.stages[static_cast<std::size_t>(stage)].source))
            continue;
        const bool answered = std::ranges::any_of(frames, [&](const FrameRecord& frame) {
            return frame.input && frame.at[static_cast<std::size_t>(stage)];
        });
        if (answered)
            end = stage;
    }
    summary.latencyEnd = end;
    std::vector<double> latencies;
    for (const auto& frame : frames)
        if (frame.input)
            if (const auto& stamp = frame.at[static_cast<std::size_t>(end)])
                latencies.push_back(static_cast<double>(*stamp - *frame.input) / 1e6);
    summary.inputToImageMs = percentiles(std::move(latencies));
    if (!summary.inputToImageMs)
        summary.unavailable.push_back("input latency: no frame answers a recorded input");
    else if (end != Stage::display)
        summary.notes.push_back("input latency is measured to " + std::string(toString(end)) + ", not to the display");

    if (!trace.cpuPercent)
        summary.unavailable.push_back("cpu: not measured");
    if (!trace.gpuPercent)
        summary.unavailable.push_back("gpu: not measured");
    if (!trace.copiesPerFrame)
        summary.unavailable.push_back("copies: not counted");
    if (trace.targetHz <= 0)
        summary.unavailable.push_back("missed intervals: no target cadence");
    return summary;
}

namespace detail {

inline std::string jsonString(std::string_view text) {
    std::string out{"\""};
    for (const char c : text) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    std::ostringstream hex;
                    hex << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(static_cast<unsigned char>(c));
                    out += hex.str();
                } else {
                    out += c;
                }
        }
    }
    out += '"';
    return out;
}

inline std::string number(double value) {
    if (!std::isfinite(value))
        return "null";
    std::ostringstream stream;
    stream.imbue(std::locale::classic());  // never the decimal comma of the application's locale: this is JSON and CSV
    stream << std::setprecision(9) << value;
    return stream.str();
}

inline std::string percentilesJson(const std::optional<Percentiles>& value) {
    if (!value)
        return "null";
    return "{\"p50\":" + number(value->p50) + ",\"p95\":" + number(value->p95) + ",\"p99\":" + number(value->p99) + ",\"max\":" + number(value->max) + "}";
}

template <typename T>
std::string optionalNumber(const std::optional<T>& value) {
    return value ? number(static_cast<double>(*value)) : "null";
}

inline std::string list(const std::vector<std::string>& values) {
    std::string out{"["};
    for (std::size_t i = 0; i < values.size(); ++i)
        out += (i ? "," : "") + jsonString(values[i]);
    return out + "]";
}

}  // namespace detail

/// @brief The summary as JSON, in the format of the comparisons (`"format": "webfront.presentation-summary.v1"`). Absent values are `null`.
[[nodiscard]] inline std::string toJson(const Summary& summary) {
    using namespace detail;
    std::string out = "{\"format\":\"webfront.presentation-summary.v1\",\"name\":" + jsonString(summary.name) + ",\"clock\":" + jsonString(summary.clock)
                      + ",\"targetHz\":" + number(summary.targetHz) + ",\"periodMs\":" + number(summary.periodMs)
                      + ",\"display\":" + jsonString(toString(summary.display)) + ",\"displayedHz\":" + optionalNumber(summary.displayedHz)
                      + ",\"inputToImageMs\":" + percentilesJson(summary.inputToImageMs) + ",\"latencyEnd\":" + jsonString(toString(summary.latencyEnd))
                      + ",\"cpuPercent\":" + optionalNumber(summary.cpuPercent) + ",\"gpuPercent\":" + optionalNumber(summary.gpuPercent)
                      + ",\"copiesPerFrame\":" + optionalNumber(summary.copiesPerFrame) + ",\"stages\":[";
    for (std::size_t i = 0; i < summary.stages.size(); ++i) {
        const auto& item = summary.stages[i];
        out             += (i ? "," : "") + std::string("{\"stage\":") + jsonString(toString(item.stage)) + ",\"source\":" + jsonString(toString(item.source))
                           + ",\"recorded\":" + std::to_string(item.recorded) + ",\"missedSequences\":" + std::to_string(item.missedSequences)
                           + ",\"missedIntervals\":" + (item.missedIntervals ? std::to_string(*item.missedIntervals) : std::string{"null"})
                           + ",\"intervalMs\":" + percentilesJson(item.intervalMs) + "}";
    }
    out += "],\"unavailable\":" + list(summary.unavailable) + ",\"notes\":" + list(summary.notes) + "}";
    return out;
}

/// @brief The samples of a trace as CSV, one frame per line, empty cells for absent stamps.
[[nodiscard]] inline std::string samplesCsv(const Trace& trace) {
    std::string out = "sequence,production_ns,submission_ns,presentation_ns,display_ns,input_ns\n";
    for (const auto& frame : trace.frames) {
        out += std::to_string(frame.sequence);
        for (const auto& stamp : frame.at)
            out += "," + (stamp ? std::to_string(*stamp) : std::string{});
        out += "," + (frame.input ? std::to_string(*frame.input) : std::string{}) + "\n";
    }
    return out;
}

/// @brief The time budget of one frame at `hz`, in milliseconds: 4.17 ms at 240 Hz.
[[nodiscard]] constexpr double frameBudgetMs(double hz) noexcept {
    return hz > 0 ? 1000.0 / hz : 0;
}

}  // namespace webfront::graphics::measure
