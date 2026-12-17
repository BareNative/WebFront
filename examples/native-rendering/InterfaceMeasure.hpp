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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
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
    /// The image of the interface the last drawn frame composed.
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
            pending = Pending{nowNanoseconds(), shownImage ? shownImage() : 0};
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
        if (pending && shownImage && shownImage() != pending->image) {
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
        std::uint64_t image;
    };
    std::mutex                                            mutex;
    bool                                                  recording{false};
    std::uint64_t                                         counted{0};
    std::uint64_t                                         unanswered{0};
    std::optional<Pending>                                pending;
    std::vector<webfront::graphics::measure::FrameRecord> frames;
};

/// The processes of this program: itself and its descendants (CEF's), from /proc.
inline std::vector<int> processTree() {
    std::multimap<int, int> children;
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        std::ifstream file(entry.path() / "stat");
        std::string   line;
        std::getline(file, line);
        if (const auto end = line.rfind(')'); end != std::string::npos && end + 4 < line.size())
            children.emplace(std::atoi(line.c_str() + end + 4), std::stoi(name));
    }
    std::vector<int> tree{static_cast<int>(::getpid())};
    for (std::size_t next = 0; next < tree.size(); ++next)
        for (auto [it, last] = children.equal_range(tree[next]); it != last; ++it)
            tree.push_back(it->second);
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

/// How busy the first GPU that says so is, in percent: the whole machine's use of it, not this program's (amdgpu).
inline std::optional<double> gpuBusy() {
    for (int card = 0; card < 4; ++card) {
        std::ifstream file("/sys/class/drm/card" + std::to_string(card) + "/device/gpu_busy_percent");
        if (double busy = 0; file >> busy)
            return busy;
    }
    return std::nullopt;
}

}  // namespace nativerender::interfacemeasure
