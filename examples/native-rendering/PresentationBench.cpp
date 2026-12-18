// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: The bench of docs/PRESENTATION_MEASURE.md: the four modes of the native rendering example, repeated, exported as JSON and CSV.
// Thread: ui-loop | Alloc: unrestricted
// LLM: manual measurement tool, never run by CTest as a measure; on the test host it observes production, submission and a simulated completion only

#include "Engine.hpp"
#include "Presenter.hpp"
#include "SceneControls.hpp"
#include <webfront/components/graphics/Measure.hpp>
#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A campaign is one command: the same scene at the same load, resolution and cadence in each mode, with a warm-up, a
// duration and repetitions that the command line sets, each run exported as a trace (CSV) and a summary (JSON). The page
// is simulated here by a thread that receives the telemetry and, with --block-js, stops answering for one second in the
// middle of the run: the engine must not notice. Only this bench blocks the JavaScript.
//
// On the test host the engine is `SimulatedEngine`: the traces have production, submission and a simulated completion,
// and no stamp that observes a display, so the summary says so and claims no displayed rate. A real engine and host plug
// into the same `measure::Trace` (docs/PRESENTATION_MEASURE.md).

// LCOV_EXCL_START - a measurement tool; the analysis it uses is covered by GraphicsMeasureTests.cpp.
namespace {
using namespace std::chrono_literals;
namespace measure = webfront::graphics::measure;
using nativerender::Mode;

struct Options {
    std::vector<Mode>     modes{Mode::engineOnly, Mode::panel, Mode::staticHud, Mode::animatedHud};
    double                warmup{0.5}, seconds{2.0}, rate{60.0};
    unsigned              repeat{3}, load{1}, gpuMicroseconds{2000};
    bool                  blockJs{false};
    measure::DisplayKind  display{measure::DisplayKind::unknown};
    bool                  displayGiven{false};
    std::filesystem::path output;
};

/// An environment variable, read where `std::getenv` is deprecated (MSVC, C4996, an error under /WX).
[[nodiscard]] std::optional<std::string> environment(const char* name) {
#ifdef _MSC_VER
    char*       value = nullptr;
    std::size_t size  = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value)
        return std::nullopt;
    std::string result{value};
    std::free(value);
    return result;
#else
    if (const char* value = std::getenv(name))
        return std::string{value};
    return std::nullopt;
#endif
}

[[nodiscard]] measure::DisplayKind detectDisplay() {
    if (const auto declared = environment("WEBFRONT_DISPLAY_KIND")) {
        const std::string_view text = *declared;
        if (text == "physical")
            return measure::DisplayKind::physical;
        if (text == "virtual-machine")
            return measure::DisplayKind::virtualMachine;
        if (text == "xvfb")
            return measure::DisplayKind::xvfb;
    }
    if (const auto authority = environment("XAUTHORITY"); authority && authority->find("xvfb") != std::string::npos)
        return measure::DisplayKind::xvfb;
    std::ifstream cpuinfo{"/proc/cpuinfo"};
    for (std::string line; std::getline(cpuinfo, line);)
        if (line.starts_with("flags") && line.find(" hypervisor") != std::string::npos)
            return measure::DisplayKind::virtualMachine;
    return measure::DisplayKind::unknown;
}

/// The value of an option read whole: "nan", "inf", trailing text or a number out of range is an invalid value, not a conversion
/// that is undefined further on.
double number(const std::string& text) {
    if (const auto value = nativerender::parseFinite(text))
        return *value;
    throw std::invalid_argument("number");
}
unsigned count(const std::string& text, std::uint32_t limit) {
    if (const auto value = nativerender::parseCount(text, limit))
        return *value;
    throw std::invalid_argument("count");
}

std::optional<Options> parse(int argc, char** argv) {
    Options options;
    options.display = detectDisplay();
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        const auto             value    = [&]() -> std::optional<std::string> {
            if (index + 1 >= argc) {
                std::cerr << argument << " needs a value\n";
                return std::nullopt;
            }
            return std::string{argv[++index]};
        };
        try {
            if (argument == "--block-js") {
                options.blockJs = true;
                continue;
            }
            const auto text = value();
            if (!text)
                return std::nullopt;
            if (argument == "--mode") {
                if (*text == "all")
                    continue;
                const auto mode = nativerender::parseMode(*text);
                if (!mode) {
                    std::cerr << "unknown mode " << *text << '\n';
                    return std::nullopt;
                }
                options.modes = {*mode};
            } else if (argument == "--warmup") {
                options.warmup = number(*text);
            } else if (argument == "--seconds") {
                options.seconds = number(*text);
            } else if (argument == "--rate") {
                options.rate = number(*text);
            } else if (argument == "--repeat") {
                options.repeat = count(*text, 1000);
            } else if (argument == "--load") {
                options.load = count(*text, nativerender::maxLoad);
            } else if (argument == "--gpu-us") {
                options.gpuMicroseconds = count(*text, 1'000'000);
            } else if (argument == "--output") {
                options.output = *text;
            } else if (argument == "--display") {
                if (*text == "physical")
                    options.display = measure::DisplayKind::physical;
                else if (*text == "virtual-machine")
                    options.display = measure::DisplayKind::virtualMachine;
                else if (*text == "xvfb")
                    options.display = measure::DisplayKind::xvfb;
                else if (*text == "auto")
                    options.display = detectDisplay();
                else
                    throw std::invalid_argument("display");
            } else {
                std::cerr << "unknown option " << argument << '\n';
                return std::nullopt;
            }
        } catch (const std::exception&) {
            std::cerr << "invalid value for " << argument << '\n';
            return std::nullopt;
        }
    }
    if (options.warmup < 0 || options.warmup > 3600 || options.seconds <= 0 || options.seconds > 3600 || options.rate < 1 || options.rate > 1000
        || options.repeat < 1 || options.repeat > 1000 || options.load < 1 || options.load > nativerender::maxLoad
        || (options.blockJs && options.seconds < 3)) {
        std::cerr << "--warmup >= 0, --seconds in (0, 3600] (at least 3 with --block-js), --rate in [1, 1000], --repeat in [1, 1000], --load in [1, 64]\n";
        return std::nullopt;
    }
    return options;
}

/// A page that receives the telemetry on its own thread; with `block` it stops for a second in the middle.
class SimulatedPage {
public:
    explicit SimulatedPage(bool block)
        : blocking(block), worker([this] {
              run();
          }) { }
    SimulatedPage(const SimulatedPage&)            = delete;
    SimulatedPage& operator=(const SimulatedPage&) = delete;
    ~SimulatedPage() {
        {
            const std::scoped_lock lock{mutex};
            done = true;
        }
        changed.notify_all();
        worker.join();
    }
    /// Sets when the stall happens (from the real start of the measured window) and wakes the page for it, whether or not a message
    /// arrives.
    void arm(std::chrono::steady_clock::time_point when) {
        {
            const std::scoped_lock lock{mutex};
            at    = when;
            armed = true;
        }
        changed.notify_all();
    }
    /// Never waits: a value replaces the one still queued, as the bridge's own queue is drained later by the page.
    void receive(const nativerender::Telemetry& value) {
        {
            const std::scoped_lock lock{mutex};
            if (pending)
                ++replaced;
            pending = value;
        }
        changed.notify_one();
    }
    /// Whether the stall ran to its end.
    [[nodiscard]] bool stallRan() const {
        const std::scoped_lock lock{mutex};
        return stalled;
    }
    [[nodiscard]] unsigned replacedValues() const {
        const std::scoped_lock lock{mutex};
        return replaced;
    }

private:
    void run() {
        std::unique_lock lock{mutex};
        bool             blocked = false;
        for (;;) {
            const auto due = [&] {
                return blocking && armed && !blocked && std::chrono::steady_clock::now() >= at;
            };
            // The stall comes at its time whether or not a telemetry message arrives: the page is woken for it.
            // Arming is itself a reason to wake: the wait is then restarted with the deadline.
            const auto armedBefore = armed;
            if (blocking && armed && !blocked)
                changed.wait_until(lock, at, [&] {
                    return done || pending;
                });
            else
                changed.wait(lock, [&] {
                    return done || pending || armed != armedBefore;
                });
            if (done)
                return;
            pending.reset();
            if (due()) {
                blocked = true;
                lock.unlock();
                std::this_thread::sleep_for(1s);  // a script of the page that runs for a second
                lock.lock();
                stalled = true;
            }
        }
    }
    bool                                   blocking;
    std::chrono::steady_clock::time_point  at;
    mutable std::mutex                     mutex;
    std::condition_variable                changed;
    std::optional<nativerender::Telemetry> pending;
    unsigned                               replaced{0};
    bool                                   done{false};
    bool                                   stalled{false};
    bool                                   armed{false};
    std::jthread                           worker;
};

struct RunResult {
    measure::Trace   trace;
    measure::Summary summary;
    unsigned         replacedTelemetry{0};
    bool             stalled{false};  ///< The stall that --block-js asks for ran to its end.
};

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// The CPU time of the process, or nothing where the C library does not give it: Microsoft's `clock()` is elapsed time, which would
/// report a full core for an engine that sleeps.
std::optional<double> processCpuSeconds() {
#ifdef _WIN32
    return std::nullopt;
#else
    return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
}

RunResult runOnce(const Options& options, Mode mode, unsigned repetition) {
    using namespace nativerender;
    webfront::graphics::testing::TestLoop loop;
    auto                                  container = webfront::graphics::testing::TestContainer::make();
    webfront::graphics::AttachOptions     attach;
    attach.capabilities.preferred = {webfront::graphics::Composition::overlay,
                                     webfront::graphics::Presentation::nativeTarget,
                                     webfront::graphics::InputRouting::toolkit};
    attach.url                    = "app://scene";
    auto session                  = webfront::graphics::Session::attach(loop.executor(), container, std::move(attach));
    if (!session) {
        std::cerr << "no surface host: " << session.error().message << '\n';
        std::exit(1);
    }

    SimulatedEngine engine{false, std::chrono::microseconds{options.gpuMicroseconds}};
    Controls        controls{
        Settings{.load = options.load, .mode = mode}
    };

    SimulatedPage page{options.blockJs};

    std::mutex              recorded;
    std::vector<FrameEvent> events;
    events.reserve(static_cast<std::size_t>((options.warmup + options.seconds) * options.rate * 2) + 64);
    Presenter::Options presenting;
    presenting.frameInterval = std::chrono::microseconds{static_cast<long>(1e6 / options.rate)};
    // The telemetry rate is what the modes change: none, a first value, ten a second, one for each frame.
    switch (mode) {
        case Mode::engineOnly:
            break;
        case Mode::staticHud:
            presenting.telemetryEvery = 24h;
            break;
        case Mode::panel:
            presenting.telemetryEvery = 100ms;
            break;
        case Mode::animatedHud:
            presenting.telemetryEvery = 1ms;
            break;
    }
    if (mode != Mode::engineOnly)
        presenting.publish = [&page](const Telemetry& value) {
            page.receive(value);
        };
    presenting.observe = [&](const FrameEvent& event) {
        const std::scoped_lock lock{recorded};
        events.push_back(event);
    };

    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();
    if (!container->present()) {
        std::cerr << "the host refused its surface\n";
        std::exit(1);
    }

    // The input: a camera change every 100 ms from the measured window on, each stamped when it is posted.
    std::map<std::uint64_t, std::int64_t> inputAt;
    // The warm-up starts when the surface is presentable (everything above was set up), so each mode gets the one that was asked for.
    const auto measured = std::chrono::steady_clock::now()
                          + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(options.warmup));
    std::this_thread::sleep_until(measured);
    // One start and one end for the input, the frames and the CPU: a late wake-up moves the window, not part of it.
    const auto began        = std::chrono::steady_clock::now();
    const auto measuredFrom = nowNs();
    const auto finish       = began + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(options.seconds));
    const auto cpuStart     = processCpuSeconds();
    // The stall is in the middle of the window that is measured, whenever that window really started.
    page.arm(began + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(options.seconds / 2)));
    for (unsigned step = 0; std::chrono::steady_clock::now() < finish; ++step) {
        const auto stamp  = nowNs();
        const auto posted = controls.post(SetCamera{
            {0.4 + 0.01 * (step % 50), 0.35, 6.0}
        });
        if (posted)
            inputAt[*posted] = stamp;
        std::this_thread::sleep_until(std::min(std::chrono::steady_clock::now() + 100ms, finish));  // never past the window
    }
    const auto cpuEnd  = processCpuSeconds();
    const auto sampled = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    // The window is the one that was asked for, not the moment the loop noticed that it was over.
    const auto measuredTo = measuredFrom + static_cast<std::int64_t>(options.seconds * 1e9);
    static_cast<void>(container->close());
    loop.runUntilIdle();
    if (!presenter.stop() || session->awaitIdle(2s).value_or(webfront::graphics::IdleStatus::timedOut) != webfront::graphics::IdleStatus::idle) {
        std::cerr << "the engine did not give the surface back\n";
        std::exit(1);
    }

    measure::Trace trace;
    trace.name     = std::string{toString(mode)} + "#" + std::to_string(repetition);
    trace.clock    = "std::chrono::steady_clock";
    trace.sources  = {measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::simulated, measure::Source::none};
    trace.display  = options.display;
    trace.targetHz = options.rate;
    {
        const std::scoped_lock lock{recorded};
        std::ranges::sort(events, {}, &FrameEvent::sequence);
        std::uint64_t answered = 0;
        for (const auto& event : events) {
            if (event.produced < measuredFrom || event.produced > measuredTo)
                continue;
            // A frame made in the window keeps the stamps that are in it; one that ends after the window is not presented, as far as
            // this run can say.
            measure::FrameRecord frame;
            frame.sequence                                                 = event.sequence;
            frame.at[static_cast<std::size_t>(measure::Stage::production)] = event.produced;
            if (event.submitted <= measuredTo)
                frame.at[static_cast<std::size_t>(measure::Stage::submission)] = event.submitted;
            if (event.completed <= measuredTo)
                frame.at[static_cast<std::size_t>(measure::Stage::presentation)] = event.completed;
            // The first frame made with a revision answers the input that created it.
            if (event.settingsRevision > answered)
                if (const auto input = inputAt.find(event.settingsRevision); input != inputAt.end())
                    frame.input = input->second;
            answered = std::max(answered, event.settingsRevision);
            trace.frames.push_back(frame);
        }
    }
    // The CPU time is divided by the wall time between its two samples, not by the duration that was asked for.
    if (sampled > 0 && cpuStart && cpuEnd)
        trace.cpuPercent = 100.0 * (*cpuEnd - *cpuStart) / sampled;
    return {trace, measure::summarize(trace), page.replacedValues(), page.stallRan()};
}

void print(const measure::Summary& summary, unsigned replaced) {
    const auto& presentation = summary.stages[static_cast<std::size_t>(measure::Stage::presentation)];
    const auto& submission   = summary.stages[static_cast<std::size_t>(measure::Stage::submission)];
    std::printf("%-16s submitted %zu (missed %zu, intervals %s late)",
                summary.name.c_str(),
                submission.recorded,
                submission.missedSequences,
                submission.missedIntervals ? std::to_string(*submission.missedIntervals).c_str() : "? ");
    if (presentation.intervalMs)
        std::printf(" | interval p50 %.2f p95 %.2f p99 %.2f ms", presentation.intervalMs->p50, presentation.intervalMs->p95, presentation.intervalMs->p99);
    if (summary.inputToImageMs)
        std::printf(" | input to %s p50 %.2f p95 %.2f ms",
                    std::string{toString(summary.latencyEnd)}.c_str(),
                    summary.inputToImageMs->p50,
                    summary.inputToImageMs->p95);
    if (summary.cpuPercent)
        std::printf(" | cpu %.1f%%", *summary.cpuPercent);
    std::printf(" | displayed rate %s | telemetry coalesced %u\n", summary.displayedHz ? "measured" : "unavailable", replaced);
    std::fflush(stdout);
}
}  // namespace

/// Writes a whole file and says which one failed: an unwritable destination must not leave a campaign that looks complete.
bool writeFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream out{path, std::ios::binary};
    out << content;
    out.close();
    if (!out) {
        std::cerr << "cannot write " << path.string() << '\n';
        return false;
    }
    return true;
}

int main(int argc, char** argv) {
    const auto options = parse(argc, argv);
    if (!options)
        return 2;
    if (!options->output.empty()) {
        std::error_code failure;
        std::filesystem::create_directories(options->output, failure);
        if (failure) {
            std::cerr << "cannot create " << options->output.string() << ": " << failure.message() << '\n';
            return 1;
        }
    }
    std::string all = "{\"format\":\"webfront.presentation-campaign.v1\",\"host\":\"test-host\",\"engine\":\"simulated\",\"parameters\":{\"warmupSeconds\":"
                      + measure::detail::number(options->warmup) + ",\"seconds\":" + measure::detail::number(options->seconds) + ",\"repeat\":"
                      + std::to_string(options->repeat) + ",\"rateHz\":" + measure::detail::number(options->rate) + ",\"load\":" + std::to_string(options->load)
                      + ",\"simulatedGpuMicroseconds\":" + std::to_string(options->gpuMicroseconds) + ",\"blockJavaScript\":"
                      + (options->blockJs ? "true" : "false") + ",\"display\":\"" + std::string{toString(options->display)} + "\"},\"runs\":[";
    bool        first  = true;
    int         status = 0;
    for (const auto mode : options->modes)
        for (unsigned repetition = 1; repetition <= options->repeat; ++repetition) {
            const auto result = runOnce(*options, mode, repetition);
            print(result.summary, result.replacedTelemetry);
            if (options->blockJs && !result.stalled) {
                std::cerr << "the simulated stall of the page did not run in " << toString(mode) << " #" << repetition << '\n';
                status = 1;
            }
            auto json = measure::toJson(result.summary);
            json.pop_back();  // the closing brace: what the page did is part of the run
            json += std::string{",\"scriptStalled\":"} + (result.stalled ? "true" : "false") + "}";
            all  += (first ? "" : ",") + json;
            first = false;
            if (!options->output.empty()) {
                const auto stem = std::string{toString(mode)} + "-" + std::to_string(repetition);
                if (!writeFile(options->output / (stem + ".csv"), measure::samplesCsv(result.trace))
                    || !writeFile(options->output / (stem + ".json"), json + "\n"))
                    return 1;
            }
        }
    all += "]}\n";
    if (!options->output.empty() && !writeFile(options->output / "campaign.json", all))
        return 1;
    return status;
}
// LCOV_EXCL_STOP
