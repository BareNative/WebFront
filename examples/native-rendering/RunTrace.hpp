// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: One trace of a run of a real stage: the engine's frames, the instants the display showed them and the inputs they answer (#932).
// Thread: worker-safe | Alloc: unrestricted
// LLM: pure computation, no toolkit; all instants are nanoseconds of one clock, the caller converts before

#pragma once

#include "Presenter.hpp"
#include <webfront/components/graphics/Measure.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace nativerender {

/// @brief What a run records, on one clock. `displayed` and `inputs` are keyed by frame sequence and settings revision.
struct RunSamples {
    std::vector<FrameEvent>               events;
    std::map<std::uint64_t, std::int64_t> displayed;  ///< Frame sequence, the instant the display showed it.
    std::map<std::uint64_t, std::int64_t> inputs;     ///< Settings revision, the instant the input that made it was posted.
};

/// @brief The value under which `quantile` (in [0, 1]) of the values fall, by the nearest rank; 0 without a value.
[[nodiscard]] inline double quantileOf(std::vector<double> values, double quantile) {
    if (values.empty())
        return 0;
    std::ranges::sort(values);
    const auto rank = static_cast<std::size_t>(std::ceil(quantile * static_cast<double>(values.size())));
    return values[std::min(values.size() - 1, rank == 0 ? 0 : rank - 1)];
}

/// @brief The frames produced in [from, to], with the stamps that fall in it: a stage that ends after the window is not known to
/// have happened in the run. An input is answered by the first frame the display showed that was made with its revision or a
/// later one: a frame the display dropped answers nothing, and a run in which the display reported nothing has no answered
/// input. On a path that has no display feedback at all (`displayReports` false), the first such frame made answers. A frame
/// that answers several inputs keeps the oldest, which waited longest.
[[nodiscard]] inline std::vector<webfront::graphics::measure::FrameRecord>
runFrames(const RunSamples& samples, std::int64_t from, std::int64_t to, bool displayReports = true) {
    namespace measure = webfront::graphics::measure;
    auto events       = samples.events;
    std::ranges::sort(events, {}, &FrameEvent::sequence);
    std::vector<measure::FrameRecord> frames;
    auto                              pending = samples.inputs.begin();  // the oldest input no frame has answered
    const auto                        at      = [](measure::FrameRecord& frame, measure::Stage stage) -> auto& {
        return frame.at[static_cast<std::size_t>(stage)];
    };
    for (const auto& event : events) {
        if (event.produced < from || event.produced > to)
            continue;
        measure::FrameRecord frame;
        frame.sequence                        = event.sequence;
        at(frame, measure::Stage::production) = event.produced;
        if (event.submitted <= to)
            at(frame, measure::Stage::submission) = event.submitted;
        if (event.completed <= to)
            at(frame, measure::Stage::presentation) = event.completed;
        if (const auto shown = samples.displayed.find(event.sequence); shown != samples.displayed.end() && shown->second <= to)
            at(frame, measure::Stage::display) = shown->second;
        const bool answers = !displayReports || at(frame, measure::Stage::display).has_value();
        if (answers && pending != samples.inputs.end() && pending->first <= event.settingsRevision) {
            frame.input = pending->second;
            while (pending != samples.inputs.end() && pending->first <= event.settingsRevision)
                ++pending;
        }
        frames.push_back(frame);
    }
    return frames;
}

/// The frames the display showed in [from, to), whenever they were produced.
[[nodiscard]] inline std::size_t displayedBetween(const RunSamples& samples, std::int64_t from, std::int64_t to) {
    return static_cast<std::size_t>(std::ranges::count_if(samples.displayed, [&](const auto& shown) {
        return shown.second >= from && shown.second < to;
    }));
}

/// The longest time in [from, to] without a new frame on the display, the edges of the window included. An interval of the
/// summary only spans two consecutive frames: a frame the display dropped hides the hole it leaves, which this does not.
[[nodiscard]] inline std::int64_t longestWithoutDisplay(const RunSamples& samples, std::int64_t from, std::int64_t to) {
    std::vector<std::int64_t> shown;
    for (const auto& [sequence, at] : samples.displayed)
        if (at >= from && at <= to)
            shown.push_back(at);
    std::ranges::sort(shown);
    std::int64_t longest = 0, previous = from;
    for (const auto at : shown) {
        longest  = std::max(longest, at - previous);
        previous = at;
    }
    return std::max(longest, to - previous);
}

}  // namespace nativerender
