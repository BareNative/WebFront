// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: Prints and writes what a measured window recorded, the same way on each system whose window measures itself (#932).
// Thread: worker-safe | Alloc: unrestricted
// LLM: no toolkit; the format is that of docs/PRESENTATION_MEASURE.md, computed by Measure.hpp

#pragma once

#include <webfront/components/graphics/Measure.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace nativerender {

/// `WEBFRONT_DISPLAY_KIND` as the bench reads it; unknown otherwise.
inline webfront::graphics::measure::DisplayKind declaredDisplay() {
    using webfront::graphics::measure::DisplayKind;
#if defined(_MSC_VER)
    #pragma warning(push)
    #pragma warning(disable : 4996)  // read once, on the thread that runs the example
#endif
    const char* value = std::getenv("WEBFRONT_DISPLAY_KIND");
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif
    const std::string_view kind = value ? value : "";
    if (kind == "physical")
        return DisplayKind::physical;
    if (kind == "virtual-machine")
        return DisplayKind::virtualMachine;
    return DisplayKind::unknown;
}

/// @brief Prints the summary of `trace` and `notes`, and writes `<layout>.json` and `<layout>.csv` into `output` unless it is empty.
/// False when a requested file was not written.
inline bool writeRunReport(const std::string&                        output,
                           const webfront::graphics::measure::Trace& trace,
                           const std::vector<std::string>&           notes,
                           std::string_view                          layout = "panel") {
    namespace measure = webfront::graphics::measure;
    auto summary      = measure::summarize(trace);
    summary.notes.insert(summary.notes.end(), notes.begin(), notes.end());
    for (const auto& item : summary.stages)
        if (item.intervalMs)
            std::printf("%.*s: %zu frames, interval p50 %.2f ms, p95 %.2f ms, p99 %.2f ms, max %.2f ms\n",
                        static_cast<int>(toString(item.stage).size()),
                        toString(item.stage).data(),
                        item.recorded,
                        item.intervalMs->p50,
                        item.intervalMs->p95,
                        item.intervalMs->p99,
                        item.intervalMs->max);
    if (summary.inputToImageMs)
        std::printf("input posted to the controls to %.*s: p50 %.2f ms, p95 %.2f ms, p99 %.2f ms\n",
                    static_cast<int>(toString(summary.latencyEnd).size()),
                    toString(summary.latencyEnd).data(),
                    summary.inputToImageMs->p50,
                    summary.inputToImageMs->p95,
                    summary.inputToImageMs->p99);
    if (summary.displayedHz)
        std::printf("displayed rate %.2f Hz\n", *summary.displayedHz);
    for (const auto& note : notes)
        std::printf("%s\n", note.c_str());
    if (output.empty())
        return true;
    std::error_code ignored;  // the writes below say whether the directory serves
    std::filesystem::create_directories(output, ignored);
    bool       written = true;
    const auto write   = [&](const char* extension, const std::string& content) {
        const auto    path = std::filesystem::path(output) / (std::string(layout) + extension);
        std::ofstream stream(path, std::ios::binary);
        stream << content;
        stream.close();
        if (!stream) {
            std::fprintf(stderr, "the measures were not written to %s\n", path.string().c_str());
            written = false;
        }
    };
    write(".json", measure::toJson(summary) + "\n");
    write(".csv", measure::samplesCsv(trace));
    return written;
}

}  // namespace nativerender
