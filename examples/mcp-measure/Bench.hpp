// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — examples
// Role: The simulated bench of the measure example and its functions, shared by the window, a model and an MCP Apps view.
// Thread: thread-safe | Alloc: unrestricted
// LLM: a simulation, no hardware; the values are deterministic so that a test can check them

#pragma once

#include <webfront/WebFront.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace measure_example {

struct Probe {
    std::int32_t pin{};
};
struct Reading {
    double        value{};
    std::string   unit;
    std::uint32_t sample{};
};
struct History {
    std::vector<double> volts;
};

/// A bench of sixteen pins; each measure is the next sample of its simulation.
class Bench {
public:
    Reading measure(const Probe& probe) {
        const std::scoped_lock lock{mutex};
        ++samples;
        // One division, so that every platform gets the same double.
        const double volts = static_cast<double>(200 * probe.pin + static_cast<int>(samples % 100)) / 1000.0;
        history.volts.push_back(volts);
        if (history.volts.size() > 20)
            history.volts.erase(history.volts.begin());
        return {volts, "V", samples};
    }
    [[nodiscard]] History last() const {
        const std::scoped_lock lock{mutex};
        return history;
    }

private:
    mutable std::mutex mutex;
    std::uint32_t      samples = 0;
    History            history;
};

}  // namespace measure_example

template <>
struct webfront::bridge::Struct<measure_example::Probe> {
    static constexpr std::string_view name   = "Probe";
    static constexpr auto             fields = std::tuple{field("pin", &measure_example::Probe::pin, 0, 15)};
};
template <>
struct webfront::bridge::Struct<measure_example::Reading> {
    static constexpr std::string_view name   = "Reading";
    static constexpr auto             fields = std::tuple{field("value", &measure_example::Reading::value),
                                                          field("unit", &measure_example::Reading::unit),
                                                          field("sample", &measure_example::Reading::sample)};
};
template <>
struct webfront::bridge::Struct<measure_example::History> {
    static constexpr std::string_view name   = "History";
    static constexpr auto             fields = std::tuple{field("volts", &measure_example::History::volts)};
};

namespace measure_example {

/// Each function is declared once: for the page, the model and the view `measure`.
template <typename App>
void declare(App& app, Bench& bench) {
    app.cppFunction(
        "measure",
        [&bench](const Probe& probe) {
            return bench.measure(probe);
        },
        webfront::callers::anyone,  // a simulation: nothing here is private or written
        // `readOnly`: it changes nothing outside the example. The bench's own history grows with each measure, as a real
        // instrument's would, which is why a host should not retry or prefetch a measure.
        webfront::mcp::expose{.model       = true,
                              .app         = true,
                              .readOnly    = true,
                              .view        = "measure",
                              .description = "Measure the voltage of a pin of the simulated bench"});
    // For the view alone: the model does not see this tool.
    app.cppFunction(
        "history",
        [&bench] {
            return bench.last();
        },
        webfront::callers::anyone,  // a simulation: nothing here is private or written
        webfront::mcp::expose{.app = true, .readOnly = true, .description = "The last measures of the bench"});
}

}  // namespace measure_example
