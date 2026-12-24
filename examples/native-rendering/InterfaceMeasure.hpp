// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: What one run of the composition example records: frame stamps, input to frame, and the load of its processes (Linux).
// Thread: worker-safe | Alloc: unrestricted
// LLM: docs/PRESENTATION_MEASURE.md for the format; nothing here observes the display, and the summary must not say so

#pragma once

#include "Presenter.hpp"
#include <webfront/components/graphics/Measure.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <unistd.h>

namespace nativerender::interfacemeasure {

inline std::int64_t nowNanoseconds() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// The frames of the measured part of a run. observe() is the presenter's observer, on the engine thread.
class Recorder {
public:
    /// The number of the last image the browser published, and of the one the engine's last frame chose.
    std::function<std::uint64_t()> publishedImage{};
    std::function<std::uint64_t()> shownImage{};
    /// How many frames the engine presented: it finishes a frame it dropped as it finishes the others.
    std::function<std::uint64_t()> presented{};
    /// When the GPU finished the last frame: the presenter's own completion comes after the presentation call.
    std::function<std::int64_t()> drawnAt{};

    void start() {
        const std::scoped_lock lock{mutex};
        recording = true;
        counted   = presented ? presented() : 0;
    }
    /// An input was given to the page now: the first frame that composes another image answers it.
    void input() {
        const std::scoped_lock lock{mutex};
        if (pending)
            ++unanswered;  // the next image answers the oldest input still waiting: this one is not timed
        else
            pending = Pending{nowNanoseconds(), publishedImage ? publishedImage() : 0};
    }
    void observe(const FrameEvent& event) {
        namespace measure = webfront::graphics::measure;
        const std::scoped_lock lock{mutex};
        if (!recording)
            return;
        measure::FrameRecord record{.sequence = event.sequence};
        record.at[static_cast<std::size_t>(measure::Stage::production)] = measure::Nanoseconds{event.produced};
        // A dropped frame was neither submitted nor completed: it is a missed sequence of those stages, and answers no input.
        if (presented) {
            const auto now = presented();
            if (now == std::exchange(counted, now)) {
                frames.push_back(record);
                return;
            }
        }
        record.at[static_cast<std::size_t>(measure::Stage::submission)]   = measure::Nanoseconds{event.submitted};
        record.at[static_cast<std::size_t>(measure::Stage::presentation)] = measure::Nanoseconds{drawnAt ? drawnAt() : event.completed};
        // Only an image published after the input answers it: one painted before may still be on its way to a frame.
        if (pending && shownImage && shownImage() > pending->published) {
            record.input = measure::Nanoseconds{pending->time};
            pending.reset();
        }
        frames.push_back(record);
    }
    /// The inputs that have no latency of their own: given while an earlier one waited, or still waiting.
    [[nodiscard]] std::uint64_t untimedInputs() {
        const std::scoped_lock lock{mutex};
        return unanswered + (pending ? 1 : 0);
    }
    [[nodiscard]] std::vector<webfront::graphics::measure::FrameRecord> take() {
        const std::scoped_lock lock{mutex};
        recording = false;
        return std::move(frames);
    }

private:
    struct Pending {
        std::int64_t  time;
        std::uint64_t published;
    };
    std::mutex                                            mutex;
    bool                                                  recording{false};
    std::uint64_t                                         counted{0};
    std::uint64_t                                         unanswered{0};
    std::optional<Pending>                                pending;
    std::vector<webfront::graphics::measure::FrameRecord> frames;
};

/// The processes of this program: itself and its descendants (CEF's), from the children each thread lists in /proc.
/// Reading only them keeps the measure from paying for every process of the machine.
inline std::vector<int> processTree() {
    std::vector<int> tree{static_cast<int>(::getpid())};
    for (std::size_t next = 0; next < tree.size(); ++next) {
        std::error_code ended;  // a process or a thread may end while it is read
        for (std::filesystem::directory_iterator task{"/proc/" + std::to_string(tree[next]) + "/task", ended}, last; !ended && task != last;
             task.increment(ended)) {
            std::ifstream children(task->path() / "children");
            for (int child = 0; children >> child;)
                tree.push_back(child);
        }
    }
    return tree;
}

/// The processor time the processes used so far, in seconds.
inline double processorSeconds(const std::vector<int>& processes) {
    double ticks = 0;
    for (const int process : processes) {
        std::ifstream file("/proc/" + std::to_string(process) + "/stat");
        std::string   line;
        std::getline(file, line);
        const auto end = line.rfind(')');
        if (end == std::string::npos)
            continue;
        std::istringstream fields(line.substr(end + 2));
        std::string        skipped;
        for (int field = 3; field < 14; ++field)
            fields >> skipped;
        double user = 0, system = 0;
        fields >> user >> system;
        ticks += user + system;
    }
    return ticks / static_cast<double>(::sysconf(_SC_CLK_TCK));
}

/// The processor time of the program's processes over a run, followed one by one: CEF may start or end some meanwhile.
class ProcessorTime {
public:
    /// Call at the start, then regularly: what a process used since the last call before it ended is lost.
    void sample() {
        for (const int process : processTree()) {
            const auto used        = processorSeconds({process});
            const auto [at, added] = seen.try_emplace(process, Used{started ? 0 : used, used});
            if (!added)
                at->second.last = std::max(at->second.last, used);
        }
        started = true;
    }
    [[nodiscard]] double seconds() const {
        double total = 0;
        for (const auto& [process, used] : seen)
            total += used.last - used.first;
        return total;
    }

private:
    struct Used {
        double first, last;
    };
    std::map<int, Used> seen;
    bool                started{false};
};

/// The proportional set size of the processes, in MiB: shared pages are counted once between them.
inline double proportionalMegabytes(const std::vector<int>& processes) {
    double kilobytes = 0;
    for (const int process : processes) {
        std::ifstream file("/proc/" + std::to_string(process) + "/smaps_rollup");
        for (std::string line; std::getline(file, line);)
            if (line.starts_with("Pss:"))
                kilobytes += std::atof(line.c_str() + 4);
    }
    return kilobytes / 1024;
}

/// How busy the machine's only GPU that says so is, in percent: everyone's use of it, not this program's (amdgpu). Nothing
/// when several say so: which one the engine draws on is not known here.
inline std::optional<double> gpuBusy() {
    std::optional<double> only;
    for (int card = 0; card < 8; ++card) {
        std::ifstream file("/sys/class/drm/card" + std::to_string(card) + "/device/gpu_busy_percent");
        if (double busy = 0; file >> busy) {
            if (only)
                return std::nullopt;
            only = busy;
        }
    }
    return only;
}

/// The load of the program over a run: call `follow()` from its loop.
class Load {
public:
    Load() {
        processor.sample();
    }
    void follow() {
        const auto now = std::chrono::steady_clock::now();
        if (now < next)
            return;
        next += std::chrono::milliseconds(250);
        processor.sample();
        if (const auto busy = gpuBusy()) {
            gpu += *busy;
            ++samples;
        }
    }
    void finish(webfront::graphics::measure::Trace& trace) {
        processor.sample();
        trace.cpuPercent = 100 * processor.seconds() / std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        if (samples > 0)
            trace.gpuPercent = gpu / static_cast<double>(samples);
    }

private:
    ProcessorTime                         processor;
    std::chrono::steady_clock::time_point began{std::chrono::steady_clock::now()}, next{began};
    double                                gpu{0};
    std::size_t                           samples{0};
};

/// What shows the window, as `WEBFRONT_DISPLAY_KIND` declares it: only the person who runs it knows.
inline webfront::graphics::measure::DisplayKind declaredDisplay() {
    using webfront::graphics::measure::DisplayKind;
    const char*            value = std::getenv("WEBFRONT_DISPLAY_KIND");
    const std::string_view kind  = value ? value : "";
    return kind == "physical" ? DisplayKind::physical : kind == "xvfb" ? DisplayKind::xvfb : DisplayKind::unknown;
}

/// Writes the samples, the summary and `run`, what the protocol has no place for, under the name of the trace.
inline bool write(const std::filesystem::path& directory, const webfront::graphics::measure::Trace& trace, const std::string& run) {
    std::error_code ignored;  // the writes say whether the directory serves
    std::filesystem::create_directories(directory, ignored);
    const auto one = [&](const char* extension, const std::string& content) {
        const auto    path = directory / (trace.name + extension);
        std::ofstream file(path);
        file << content;
        file.close();
        if (!file)
            std::cerr << "cannot write " << path.string() << '\n';
        return static_cast<bool>(file);
    };
    return one(".csv", samplesCsv(trace)) && one(".json", toJson(summarize(trace))) && one(".run.json", run);
}

}  // namespace nativerender::interfacemeasure
