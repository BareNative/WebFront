// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: Schedule of the benchmark's frame source: one tick per period, missed ticks counted, never caught up.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: benchmark support; a source slower than its period must report skipped ticks, not burst

#pragma once

#include <chrono>
#include <cstdint>

namespace image_stream_bench {

/// Ticks of a source at a fixed rate. When preparing a frame takes longer than the period, the ticks that went by are
/// reported as missed and the next tick is the first one in the future: the source never bursts to catch up.
template <class Clock>
class Pacer {
public:
    using Duration  = typename Clock::duration;
    using TimePoint = typename Clock::time_point;

    Pacer(TimePoint start, Duration period) : tick_(start), period_(period) { }

    /// Moves to the next tick, given the time `now` at which the previous work ended. Returns how many ticks had already
    /// passed (and are lost); `tick()` is then strictly after `now` when missed, or the regular next tick otherwise.
    [[nodiscard]] std::uint64_t advance(TimePoint now) {
        tick_ += period_;
        if (period_ <= Duration::zero() || tick_ > now)
            return 0;
        const auto missed = static_cast<std::uint64_t>((now - tick_) / period_) + 1;
        tick_            += period_ * static_cast<typename Duration::rep>(missed);
        return missed;
    }

    [[nodiscard]] TimePoint tick() const {
        return tick_;
    }

private:
    TimePoint tick_;
    Duration  period_;
};

}  // namespace image_stream_bench
