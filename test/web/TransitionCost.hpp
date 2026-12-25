// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — test/web
// Role: What following a panel at each frame of its transition costs, by the three routing paths, on Linux (#1226).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a measure run by hand under test/tools/WithGnomeShell.sh, never by CTest; the window of the example; docs/INPUT_ROUTING_MEASURE.md

#pragma once

#include "../../examples/native-rendering/SceneStage.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <unistd.h>

namespace transitioncost {

namespace gfx = webfront::graphics;
using namespace std::chrono_literals;

inline constexpr int transitions = 12;  ///< In a block, one every 400 ms: each lasts 300.

/// A page that opens and closes the panel of the example with a publisher of its own, and notes when each publication leaves. WebKit rounds
/// its clock to the millisecond.
inline constexpr const char* page = R"js(
(async () => {
    const {regions} = await import('/glass.mjs');
    const {publishRegions, collectRegions} = await import('/@webfront/regions/index.mjs');
    regions.dispose();
    const sent = [], plain = webFront.cppFunction.bind(webFront);
    webFront.cppFunction = (name) => {
        const call = plain(name);
        return !name.startsWith('graphics.regions.publish') ? call : (...values) => {
            sent.push(`${values[1]} ${values[2]} ${performance.timeOrigin + performance.now()}`);
            return call(...values);
        };
    };
    const wait = (time) => new Promise((resolve) => setTimeout(resolve, time));
    const box = document.querySelector('#native-scene .box');
    globalThis.transitionCost = {
        async block(follow) {
            const publisher = publishRegions(webFront, follow ? {follow: 'animations'} : {});
            await publisher.ready;
            await wait(300);
            sent.length = 0;
            this.state = 'ready';
            while (this.state !== 'go') await wait(5);
            for (let index = 0; index < )js"
                                    R"js(COUNT; ++index) {
                document.querySelector('#native-panel').click();
                await wait(400);
            }
            this.sent = sent.join(' ');
            this.state = 'over';
            while (this.state !== 'end') await wait(5);
            publisher.dispose();
            await wait(100);
            this.state = 'idle';
        },
        // One measure of the regions of the page while the panel moves, without the call to C++.
        measure() {
            const start = performance.now();
            for (let index = 0; index < 2000; ++index) {
                box.style.transform = `translateX(-${index % 100}px)`;
                collectRegions(window);
            }
            box.style.transform = '';
            return (performance.now() - start) / 2000 * 1000;
        },
    };
    globalThis.transitionCost.state = 'idle';
})();
'started';
)js";

/// The processor time of this process, and of the web processes it started, in milliseconds.
struct Spent {
    double host{0}, web{0};
};
inline double processorTime(int process) {
    double          nanoseconds = 0;
    std::error_code gone;
    for (const auto& task : std::filesystem::directory_iterator("/proc/" + std::to_string(process) + "/task", gone)) {
        std::ifstream file{task.path() / "schedstat"};
        double        ran = 0;
        if (file >> ran)
            nanoseconds += ran;
    }
    return nanoseconds / 1e6;
}
inline Spent spent() {
    std::map<int, std::pair<int, std::string>> processes;  // the parent and the name of each
    std::error_code                            gone;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", gone)) {
        const auto name = entry.path().filename().string();
        if (!std::ranges::all_of(name, [](char digit) {
                return digit >= '0' && digit <= '9';
            }))
            continue;
        std::ifstream file{entry.path() / "stat"};
        std::string   line;
        std::getline(file, line);
        const auto open = line.find('('), close = line.rfind(')');
        if (close == std::string::npos)
            continue;
        std::istringstream rest{line.substr(close + 1)};
        char               state  = 0;
        int                parent = 0;
        rest >> state >> parent;
        processes[std::stoi(name)] = {parent, line.substr(open + 1, close - open - 1)};
    }
    Spent      result{.host = processorTime(getpid())};
    const auto ours = [&](int process) {
        for (auto found = processes.find(process); found != processes.end(); found = processes.find(found->second.first))
            if (found->first == getpid())
                return true;
        return false;
    };
    for (const auto& [process, known] : processes)
        if (known.second.starts_with("WebKitWebProces") && ours(process))
            result.web += processorTime(process);
    return result;
}

struct Block {
    std::size_t         published{0}, heard{0};
    Spent               time{};
    std::vector<double> delays{};  ///< From the call of the page to the listener, in milliseconds.
};

inline double at(std::vector<double> values, double rank) {
    if (values.empty())
        return 0;
    std::ranges::sort(values);
    return values[std::min(values.size() - 1, static_cast<std::size_t>(rank * static_cast<double>(values.size())))];
}

/// The four blocks of a path, in an order that a drift does not favour: without, with, with, without.
inline std::string measure(nativerender::SceneStage& stage, const std::string& path) {
    using Clock       = std::chrono::system_clock;  // the one a page can read
    auto&      window = stage.window;
    const auto state  = [&](const std::string& expected) {
        for (const auto limit = std::chrono::steady_clock::now() + 20s; std::chrono::steady_clock::now() < limit; window.pumpFor(5ms))
            if (const auto now = window.evaluate("String(globalThis.transitionCost?.state)", 2s); now && *now == expected)
                return true;
        return false;
    };
    std::string script = page;
    script.replace(script.find("COUNT"), 5, std::to_string(transitions));
    for (const auto limit = std::chrono::steady_clock::now() + 20s;; window.pumpFor(20ms)) {
        const auto ready = window.evaluate("String(typeof webFront === 'object' && !!document.querySelector('#native-scene .box'))", 2s);
        if (ready && *ready == "true")
            break;
        if (std::chrono::steady_clock::now() > limit)
            return "the page of the stage did not come";
    }
    static_cast<void>(window.evaluate(script, 5s));
    if (!state("idle"))
        return "the page did not start the measure";

    std::map<std::pair<std::uint64_t, std::uint64_t>, double> heard;
    stage.regions.onRegions([&](const gfx::RegionSet* set, const gfx::Geometry&) {
        if (set)
            heard[{set->document, set->sequence}] = std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
    });
    std::map<bool, Block> blocks;
    for (const bool follow : {false, true, true, false}) {
        static_cast<void>(window.evaluate(std::string("transitionCost.block(") + (follow ? "true" : "false") + "); 'ok'", 2s));
        if (!state("ready"))
            return "the publisher is not heard";
        heard.clear();
        const auto before = spent();
        static_cast<void>(window.evaluate("transitionCost.state = 'go'", 2s));
        window.pumpFor(std::chrono::milliseconds(400 * transitions + 100));  // no script meanwhile
        const auto after = spent();
        if (!state("over"))
            return "the transitions did not end";
        std::istringstream sent{window.evaluate("transitionCost.sent", 2s).value_or("")};
        auto&              block    = blocks[follow];
        std::uint64_t      document = 0, sequence = 0;
        for (double left = 0; sent >> document >> sequence >> left;) {
            ++block.published;
            if (const auto found = heard.find({document, sequence}); found != heard.end()) {
                ++block.heard;
                block.delays.push_back(found->second - left);
            }
        }
        block.time.host += after.host - before.host;
        block.time.web  += after.web - before.web;
        static_cast<void>(window.evaluate("transitionCost.state = 'end'", 2s));
        if (!state("idle"))
            return "the publisher did not end";
    }
    stage.regions.onRegions({});
    for (const auto& [follow, block] : blocks) {
        const double count = 2.0 * transitions;
        std::printf("| %s | %s | %.1f | %zu / %zu | %.0f / %.0f | %.1f | %.1f |\n",
                    path.c_str(),
                    follow ? "each frame" : "at the end",
                    static_cast<double>(block.published) / count,
                    block.heard,
                    block.published,
                    at(block.delays, 0.5),
                    at(block.delays, 0.95),
                    block.time.web / count,
                    block.time.host / count);
    }
    const auto once = window.evaluate("String(transitionCost.measure().toFixed(1))", 20s);
    std::printf("measuring the regions of the page once: %s us\n", once.value_or("?").c_str());
    std::fflush(stdout);
    return {};
}

inline int run() {
    std::printf("| path | published | publications in a transition | heard / sent | page to listener, ms p50 / p95 | web process, ms of processor in a "
                "transition | host, ms |\n");
    for (const auto input : {gfx::InputRouting::toolkit, gfx::InputRouting::page, gfx::InputRouting::regions}) {
        nativerender::StageOptions options;
        options.mode         = input == gfx::InputRouting::toolkit ? nativerender::Mode::panel : nativerender::Mode::staticHud;
        options.overlayInput = input == gfx::InputRouting::toolkit ? gfx::InputRouting::page : input;
        options.rate         = 1;  // what is measured is the page and its host, not the scene
        const int status     = nativerender::runSceneStage(options, [&](nativerender::SceneStage& stage) {
            if (stage.window.configuration().input != input)
                return std::string("the window routes its inputs otherwise");
            return measure(stage, std::string(toString(input)));
        });
        if (status != 0)
            return status;
    }
    return 0;
}

}  // namespace transitioncost
