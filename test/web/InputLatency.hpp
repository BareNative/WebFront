// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — test/web
// Role: What the measures of input latency share: the three paths, the three loads of the page, and the cost of the router itself (#1003).
// Thread: worker-safe | Alloc: unrestricted
// LLM: no toolkit here; used by WKWebViewInputLatency.hpp (macOS) and WebKitGTKInputLatency.hpp (Linux); docs/INPUT_ROUTING_MEASURE.md

#pragma once

#include <webfront/components/graphics/Measure.hpp>
#include <webfront/components/graphics/Regions.hpp>
#include <webfront/components/graphics/Routing.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace inputlatency {

namespace gfx = webfront::graphics;

enum class Path : std::uint8_t { toolkit, page, regions };
enum class Load : std::uint8_t { idle, animated, blocked };

[[nodiscard]] inline const char* toString(Path path) {
    return path == Path::toolkit ? "toolkit" : path == Path::page ? "page" : "regions";
}
[[nodiscard]] inline const char* toString(Load load) {
    return load == Load::idle ? "idle" : load == Load::animated ? "animated" : "blocked 1 s";
}

/// Nanoseconds of std::chrono::steady_clock, the clock of `Trace`.
[[nodiscard]] inline std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// p50 / p95 / p99, or that there is nothing to say.
[[nodiscard]] inline std::string text(const std::optional<gfx::measure::Percentiles>& value) {
    if (!value)
        return "not measured";
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << value->p50 << " / " << value->p95 << " / " << value->p99;
    return out.str();
}

/// What routing itself costs with as many regions as a publication may hold, and publications in a burst.
inline void measureRouter() {
    auto             queue = std::make_shared<gfx::SceneInputQueue>();
    gfx::InputRouter router{queue};
    router.surface(1,
                   {
                       .bounds = {.x = 0, .y = 0, .width = 1000, .height = 1000}
    });
    router.view(1);
    gfx::RegionSet set{.view = 1, .generation = 1, .document = 1, .sequence = 0, .viewportWidth = 1000, .viewportHeight = 1000};
    set.epoch = router.epoch();
    for (std::size_t index = 0; index < gfx::maxRegions; ++index)
        set.regions.push_back({.x = static_cast<double>(index), .y = 0, .width = 1, .height = 1, .kind = gfx::RegionKind::page});
    std::vector<double> publish, locate;
    for (int round = 0; round < 10000; ++round) {
        set.sequence = static_cast<std::uint64_t>(round) + 1;
        auto start   = now();
        if (router.publish(set) != gfx::RegionsVerdict::accepted)
            throw std::runtime_error("a publication of the burst was refused");
        publish.push_back(static_cast<double>(now() - start) / 1e3);
        start                   = now();
        volatile const auto who = router.recipientAt({999, 999});  // no region: every one is looked at
        static_cast<void>(who);
        locate.push_back(static_cast<double>(now() - start) / 1e3);
    }
    const auto published = gfx::measure::percentiles(std::move(publish));
    const auto located   = gfx::measure::percentiles(std::move(locate));
    std::cout << "\nrouter, " << gfx::maxRegions << " regions, 10000 publications in a row (microseconds, p50 / p95 / p99)\n"
              << "publish: " << published->p50 << " / " << published->p95 << " / " << published->p99 << '\n'
              << "recipientAt, no region matching: " << located->p50 << " / " << located->p95 << " / " << located->p99 << '\n';
}

}  // namespace inputlatency
