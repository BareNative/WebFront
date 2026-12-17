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

/// @brief The frames produced in [from, to], with the stamps that fall in it: a stage that ends after the window is not known to
/// have happened in the run. The first frame made with a revision answers its input.
[[nodiscard]] inline std::vector<webfront::graphics::measure::FrameRecord> runFrames(const RunSamples& samples, std::int64_t from, std::int64_t to) {
    namespace measure = webfront::graphics::measure;
    auto events       = samples.events;
    std::ranges::sort(events, {}, &FrameEvent::sequence);
    std::vector<measure::FrameRecord> frames;
    std::uint64_t                     answered = 0;
    const auto                        at       = [](measure::FrameRecord& frame, measure::Stage stage) -> auto& {
        return frame.at[static_cast<std::size_t>(stage)];
    };
    for (const auto& event : events) {
        const bool first = event.settingsRevision > answered;
        answered         = std::max(answered, event.settingsRevision);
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
        if (first)
            if (const auto input = samples.inputs.find(event.settingsRevision); input != samples.inputs.end())
                frame.input = input->second;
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
