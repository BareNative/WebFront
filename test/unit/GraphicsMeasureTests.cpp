// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The presentation measure of #925 on synthetic traces: percentiles, missed sequences and intervals, absent data, claims.
// Thread: worker-safe | Alloc: unrestricted
// LLM: pure computation; every expected value below is computed by hand in its comment

#include <webfront/components/graphics/Measure.hpp>
#include <webfront/testing/Bdd.hpp>

#include <locale>
#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics::measure;

namespace {
constexpr Nanoseconds ms = 1'000'000;

/// `count` frames from sequence 0, `period` apart, each stage `offset` after the previous one, only for the stages listed.
Trace regular(std::size_t count, Nanoseconds period, std::vector<Stage> recorded, Source display = Source::none) {
    Trace trace;
    trace.name     = "regular";
    trace.clock    = "CLOCK_MONOTONIC";
    trace.targetHz = 1000.0 / (static_cast<double>(period) / 1e6);
    trace.display  = DisplayKind::physical;
    trace.sources  = {Source::cpuClock, Source::cpuClock, Source::gpuTimestamp, display};
    for (std::size_t i = 0; i < count; ++i) {
        FrameRecord frame;
        frame.sequence = i;
        for (const auto stage : recorded)
            frame.at[static_cast<std::size_t>(stage)] = static_cast<Nanoseconds>(i) * period + static_cast<Nanoseconds>(stage) * ms;
        trace.frames.push_back(frame);
    }
    return trace;
}

const StageSummary& of(const Summary& summary, Stage stage) {
    return summary.stages[static_cast<std::size_t>(stage)];
}

bool mentions(const std::vector<std::string>& lines, std::string_view text) {
    for (const auto& line : lines)
        if (line.find(text) != std::string::npos)
            return true;
    return false;
}
}  // namespace

const Scenario percentilesAreNearestRank{"The percentiles of the intervals are nearest-rank", {"graphics-measure"}, [] {
                                             given("a hundred frames whose intervals are 1 ms, 2 ms, ... 100 ms", [] {
                                                 Trace trace;
                                                 trace.targetHz = 0;
                                                 trace.sources  = {Source::cpuClock, Source::none, Source::none, Source::none};
                                                 Nanoseconds at = 0;
                                                 trace.frames.push_back({
                                                     .sequence = 0,
                                                     .at       = {at, std::nullopt, std::nullopt, std::nullopt}
                                                 });
                                                 for (std::uint64_t i = 1; i <= 100; ++i) {
                                                     at += static_cast<Nanoseconds>(i) * ms;  // the interval between frame i-1 and i is i ms
                                                     trace.frames.push_back({
                                                         .sequence = i,
                                                         .at       = {at, std::nullopt, std::nullopt, std::nullopt}
                                                     });
                                                 }
                                                 then("p50 is the 50th value, p95 the 95th and p99 the 99th", [&] {
                                                     const auto  summary    = summarize(trace);
                                                     const auto& production = of(summary, Stage::production);
                                                     require(production.intervalMs.has_value());
                                                     checkEqual(production.intervalMs->p50, 50.0);
                                                     checkEqual(production.intervalMs->p95, 95.0);
                                                     checkEqual(production.intervalMs->p99, 99.0);
                                                     checkEqual(production.intervalMs->max, 100.0);
                                                     checkEqual(production.recorded, std::size_t{101});
                                                 });
                                                 then("the order of the frames in the trace does not matter", [&] {
                                                     auto shuffled = trace;
                                                     std::ranges::reverse(shuffled.frames);
                                                     check(toJson(summarize(shuffled)) == toJson(summarize(trace)));
                                                 });
                                             });
                                             given("a single frame", [] {
                                                 then("there is no interval, and the summary says so instead of reporting zero", [] {
                                                     const auto summary = summarize(regular(1, 16 * ms, {Stage::production}));
                                                     check(!of(summary, Stage::production).intervalMs.has_value());
                                                 });
                                             });
                                         }};

const Scenario missedAreCounted{
    "Missed sequences and late intervals are counted apart",
    {"graphics-measure"},
    [] {
        given("a 100 Hz trace of 20 frames where frame 7 never reached the presentation and frame 12 came 18 ms after frame 11", [] {
            auto trace = regular(20, 10 * ms, {Stage::production, Stage::submission, Stage::presentation});
            trace.frames[7].at[static_cast<std::size_t>(Stage::presentation)].reset();
            for (std::size_t i = 12; i < trace.frames.size(); ++i)
                for (auto& stamp : trace.frames[i].at)
                    if (stamp)
                        *stamp += 8 * ms;  // frame 12 is 18 ms after frame 11: late; later ones keep a regular rhythm
            const auto summary = summarize(trace);
            then("the presentation misses exactly one sequence, and the submission none", [&] {
                checkEqual(of(summary, Stage::presentation).missedSequences, std::size_t{1});
                checkEqual(of(summary, Stage::submission).missedSequences, std::size_t{0});
                checkEqual(of(summary, Stage::presentation).recorded, std::size_t{19});
            });
            then("only the interval over 1.5 periods is late, and the two intervals around the missing frame are not intervals", [&] {
                checkEqual(of(summary, Stage::submission).missedIntervals.value_or(99), std::size_t{1});
                // 19 stamped frames: 17 intervals, because 6->8 spans the missing frame 7
                checkEqual(of(summary, Stage::presentation).missedIntervals.value_or(99), std::size_t{1});
                require(of(summary, Stage::presentation).intervalMs.has_value());
                checkEqual(of(summary, Stage::presentation).intervalMs->max, 18.0);
            });
        });
    }};

const Scenario submissionsDoNotClaimADisplay{
    "A trace of submissions never announces a displayed rate",
    {"graphics-measure"},
    [] {
        given("production, submission and presentation at 240 Hz and no display stamp", [] {
            const auto trace   = regular(240, 4'166'667, {Stage::production, Stage::submission, Stage::presentation});
            const auto summary = summarize(trace);
            then("no displayed rate exists, and the reason says that nothing observes the display", [&] {
                check(!summary.displayedHz.has_value());
                check(mentions(summary.unavailable, "displayed rate: no stamp observes the display"));
                check(mentions(summary.unavailable, "display: not measured"));
            });
            then("the JSON carries null, not a number", [&] {
                const auto json = toJson(summary);
                check(json.find("\"displayedHz\":null") != std::string::npos);
            });
        });
        given("the same frames whose presentation stamps come from a GPU timestamp source named as a display", [] {
            auto trace = regular(10, 4'166'667, {Stage::production, Stage::submission, Stage::presentation, Stage::display});
            trace.sources[static_cast<std::size_t>(Stage::display)] = Source::presentFeedback;  // when presented, not when shown
            then("a present feedback is not a display observation either", [&] {
                check(!summarize(trace).displayedHz.has_value());
            });
        });
    }};

const Scenario displayedRateNeedsADisplayStamp{
    "A displayed rate comes from stamps that observe the display, and a virtual screen is flagged",
    {"graphics-measure"},
    [] {
        given("240 frames a second observed by the compositor", [] {
            auto trace = regular(241, 4'166'667, {Stage::production, Stage::submission, Stage::presentation, Stage::display}, Source::compositorFeedback);
            then("on a physical display the rate is measured and no caveat is added", [&] {
                const auto summary = summarize(trace);
                require(summary.displayedHz.has_value());
                check(std::abs(*summary.displayedHz - 240.0) < 0.01);
                check(!mentions(summary.notes, "not what a user would see"));
            });
            then("on Xvfb or a virtual machine the rate is kept but says it is not what a screen shows", [&] {
                for (const auto kind : {DisplayKind::xvfb, DisplayKind::virtualMachine, DisplayKind::unknown}) {
                    trace.display      = kind;
                    const auto summary = summarize(trace);
                    check(summary.displayedHz.has_value());
                    check(mentions(summary.notes, "not what a user would see"));
                }
            });
        });
    }};

const Scenario inputLatencyNamesItsEnd{
    "The latency from an input names the stage it was measured to",
    {"graphics-measure"},
    [] {
        given("inputs 3 ms before the frame that answers them", [] {
            auto trace = regular(10, 10 * ms, {Stage::production, Stage::submission, Stage::presentation});
            for (const std::size_t at : {2U, 5U, 8U})
                trace.frames[at].input = trace.frames[at].at[static_cast<std::size_t>(Stage::production)].value() - 3 * ms;
            then("it is measured to the presentation, with that said", [&] {
                const auto summary = summarize(trace);
                require(summary.inputToImageMs.has_value());
                checkEqual(summary.latencyEnd, Stage::presentation);
                checkEqual(summary.inputToImageMs->p50, 5.0);  // 3 ms before production, which is 2 ms before the presentation stamp
                check(mentions(summary.notes, "input latency is measured to presentation, not to the display"));
            });
            then("with a display stamp it is measured to the display and no caveat remains", [&] {
                auto shown = regular(10, 10 * ms, {Stage::production, Stage::submission, Stage::presentation, Stage::display}, Source::compositorFeedback);
                for (const std::size_t at : {2U, 5U, 8U})
                    shown.frames[at].input = shown.frames[at].at[static_cast<std::size_t>(Stage::production)].value() - 3 * ms;
                const auto summary = summarize(shown);
                checkEqual(summary.latencyEnd, Stage::display);
                checkEqual(summary.inputToImageMs->p50, 6.0);
                check(!mentions(summary.notes, "not to the display"));
            });
            then("a display stamp from present feedback alone is not an end", [&] {
                auto promised = regular(10, 10 * ms, {Stage::production, Stage::submission, Stage::presentation, Stage::display}, Source::presentFeedback);
                for (const std::size_t at : {2U, 5U, 8U})
                    promised.frames[at].input = promised.frames[at].at[static_cast<std::size_t>(Stage::production)].value() - 3 * ms;
                const auto summary = summarize(promised);
                checkEqual(summary.latencyEnd, Stage::presentation);
                check(summary.inputToImageMs.has_value());
            });
            then("a display stamp on frames that answer no input does not hide the latency that exists", [&] {
                auto other = regular(10, 10 * ms, {Stage::production, Stage::submission, Stage::presentation});
                for (const std::size_t at : {2U, 5U, 8U})
                    other.frames[at].input = other.frames[at].at[static_cast<std::size_t>(Stage::production)].value() - 3 * ms;
                other.sources[static_cast<std::size_t>(Stage::display)]      = Source::compositorFeedback;
                other.frames[9].at[static_cast<std::size_t>(Stage::display)] = 99 * ms;
                other.frames[0].at[static_cast<std::size_t>(Stage::display)] = 1 * ms;
                const auto summary                                           = summarize(other);
                require(summary.inputToImageMs.has_value());
                checkEqual(summary.latencyEnd, Stage::presentation);
            });
            then("with no input the latency is unavailable, not zero", [&] {
                const auto summary = summarize(regular(10, 10 * ms, {Stage::production}));
                check(!summary.inputToImageMs.has_value());
                check(mentions(summary.unavailable, "input latency"));
            });
        });
    }};

const Scenario absentDataIsStated{"What was not measured is listed as unavailable", {"graphics-measure"}, [] {
                                      given("a trace with no counters", [] {
                                          const auto summary = summarize(regular(5, 10 * ms, {Stage::production}));
                                          then("cpu, gpu, copies and the missing stages are named, and nothing is invented", [&] {
                                              check(mentions(summary.unavailable, "cpu: not measured"));
                                              check(mentions(summary.unavailable, "gpu: not measured"));
                                              check(mentions(summary.unavailable, "copies: not counted"));
                                              check(mentions(summary.unavailable, "submission: not measured"));
                                              check(!summary.cpuPercent.has_value() && !summary.copiesPerFrame.has_value());
                                              const auto json = toJson(summary);
                                              check(json.find("\"cpuPercent\":null") != std::string::npos);
                                              check(json.find("\"copiesPerFrame\":null") != std::string::npos);
                                          });
                                      });
                                      given("a trace with counters and a target of zero", [] {
                                          auto trace           = regular(5, 10 * ms, {Stage::production});
                                          trace.targetHz       = 0;
                                          trace.cpuPercent     = 12.5;
                                          trace.copiesPerFrame = 0;
                                          const auto summary   = summarize(trace);
                                          then("a copy count of zero is a measure, and the missing cadence is stated", [&] {
                                              require(summary.copiesPerFrame.has_value());
                                              checkEqual(*summary.copiesPerFrame, 0U);
                                              check(!mentions(summary.unavailable, "copies"));
                                              check(mentions(summary.unavailable, "no target cadence"));
                                          });
                                      });
                                      given("an empty trace", [] {
                                          then("every stage is unavailable and the export still works", [] {
                                              const auto summary = summarize(Trace{});
                                              checkEqual(summary.stages.size(), std::size_t{4});
                                              for (const auto& stage : summary.stages)
                                                  checkEqual(stage.recorded, std::size_t{0});
                                              check(toJson(summary).find("\"format\":\"webfront.presentation-summary.v1\"") != std::string::npos);
                                          });
                                      });
                                  }};

const Scenario exportsAreStable{"The export is JSON and CSV with empty cells for absent stamps", {"graphics-measure"}, [] {
                                    given("a trace with a name that needs escaping and a frame missing a stage", [] {
                                        auto trace = regular(3, 10 * ms, {Stage::production, Stage::submission});
                                        trace.name = "a \"quoted\"\nname";
                                        trace.frames[1].at[static_cast<std::size_t>(Stage::submission)].reset();
                                        trace.frames[2].input = 5;
                                        then("the JSON escapes the name", [&] {
                                            const auto json = toJson(summarize(trace));
                                            check(json.find("\"name\":\"a \\\"quoted\\\"\\nname\"") != std::string::npos);
                                        });
                                        then("the CSV has one line a frame and an empty cell where nothing was recorded", [&] {
                                            const auto csv = samplesCsv(trace);
                                            check(csv.starts_with("sequence,production_ns,submission_ns,presentation_ns,display_ns,input_ns\n"));
                                            check(csv.find("\n1,10000000,,,,\n") != std::string::npos);
                                            check(csv.find("\n2,20000000,21000000,,,5\n") != std::string::npos);
                                        });
                                    });
                                    given("a frame budget", [] {
                                        then("240 Hz leaves 4.17 ms", [] {
                                            check(std::abs(frameBudgetMs(240) - 4.1667) < 0.001);
                                            checkEqual(frameBudgetMs(0), 0.0);
                                        });
                                    });
                                }};

namespace {
/// The decimal comma of some locales, without needing one to be installed.
struct CommaPunct : std::numpunct<char> {
    char do_decimal_point() const override {
        return ',';
    }
};
}  // namespace

const Scenario exportsIgnoreTheLocale{"The numbers of the exports use a decimal point whatever the global locale", {"graphics-measure"}, [] {
                                          given("a global locale with a decimal comma", [] {
                                              then("the JSON of a target of 59.5 Hz stays valid", [] {
                                                  const auto previous = std::locale::global(std::locale(std::locale::classic(), new CommaPunct));
                                                  auto       trace    = regular(3, 10 * ms, {Stage::production});
                                                  trace.targetHz      = 59.5;
                                                  const auto json     = toJson(summarize(trace));
                                                  std::locale::global(previous);
                                                  check(json.find("\"targetHz\":59.5") != std::string::npos);
                                                  check(json.find("59,5") == std::string::npos);
                                              });
                                          });
                                      }};

const Scenario exportsKeepTheClockAndTheUnmeasured{"The export names its clock and says null for what a missing cadence leaves unmeasured",
                                                   {"graphics-measure"},
                                                   [] {
                                                       given("a trace without a target cadence", [] {
                                                           then("missed intervals are null, not zero, and the clock is exported", [] {
                                                               auto trace      = regular(5, 16 * ms, {Stage::production, Stage::submission});
                                                               trace.targetHz  = 0;
                                                               trace.clock     = "std::chrono::steady_clock";
                                                               const auto json = toJson(summarize(trace));
                                                               check(json.find("\"clock\":\"std::chrono::steady_clock\"") != std::string::npos);
                                                               check(json.find("\"missedIntervals\":null") != std::string::npos);
                                                               check(json.find("\"missedIntervals\":0") == std::string::npos);
                                                           });
                                                           then("with a cadence a run without late intervals says zero", [] {
                                                               const auto json = toJson(summarize(regular(5, 16 * ms, {Stage::production})));
                                                               check(json.find("\"missedIntervals\":0") != std::string::npos);
                                                           });
                                                       });
                                                   }};

const Scenario unmeasuredStageHasNullMissedIntervals{"A stage without two consecutive stamps does not claim zero late intervals", {"graphics-measure"}, [] {
                                                         given("a trace with a cadence whose display stage has no stamp", [] {
                                                             then("only the stages with intervals report a count", [] {
                                                                 const auto summary = summarize(regular(6, 16 * ms, {Stage::production, Stage::submission}));
                                                                 check(of(summary, Stage::production).missedIntervals.has_value());
                                                                 check(!of(summary, Stage::display).missedIntervals.has_value());
                                                                 check(!of(summary, Stage::presentation).missedIntervals.has_value());
                                                             });
                                                         });
                                                     }};
