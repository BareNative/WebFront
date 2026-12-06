// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/unit
// Role: The frame source schedule of image_stream_bench: missed ticks counted, never caught up.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: a slow encoder must count its missed ticks and never burst afterwards

#include "../web/ImageStreamPacing.hpp"
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <cstdint>

using namespace webfront::bdd;
using namespace std::chrono_literals;

namespace {
struct FakeClock {
    using duration   = std::chrono::nanoseconds;
    using time_point = std::chrono::time_point<FakeClock>;
};
using Pacer       = image_stream_bench::Pacer<FakeClock>;
const auto origin = FakeClock::time_point{};
}  // namespace

const Scenario imageStreamPacing{"The image stream source counts missed ticks and never bursts", [] {
                                     then("a source that keeps up misses nothing", [] {
                                         Pacer pacer(origin, 10ms);
                                         requireEqual(pacer.advance(origin + 4ms), std::uint64_t{0});
                                         requireEqual(pacer.advance(origin + 12ms), std::uint64_t{0});
                                         require(pacer.tick() == origin + 20ms);
                                     });
                                     then("a frame longer than the period counts the ticks that went by", [] {
                                         Pacer      pacer(origin, 10ms);
                                         const auto now = origin + 34ms;
                                         requireEqual(pacer.advance(now), std::uint64_t{3});  // ticks at 10, 20 and 30 ms
                                         require(pacer.tick() > now);
                                         require(pacer.tick() == origin + 40ms);
                                     });
                                     then("a tick that falls exactly on the end of the work is missed, and the next is in the future", [] {
                                         Pacer pacer(origin, 10ms);
                                         requireEqual(pacer.advance(origin + 10ms), std::uint64_t{1});
                                         require(pacer.tick() == origin + 20ms);
                                     });
                                 }};
