// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: Measures the native overlay with the scene, the interface and the record of the composition example (#1078, Linux).
// Thread: ui-loop | Alloc: unrestricted
// LLM: compared with `WebFrontNativeInterface --measure` (docs/INTERFACE_TEXTURE.md); the web engines differ, and so do the last stages

#pragma once

#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK) && defined(WEBFRONT_VULKAN_ENGINE)

    #include "GtkWindow.hpp"
    #include "InterfaceMeasure.hpp"
    #include "InterfacePage.hpp"

    #include <atomic>
    #include <memory>
    #include <optional>

    #include <unistd.h>

namespace nativerender {

struct OverlayMeasure {
    std::string directory;  ///< Where the record is written.
    double      seconds{10};
    int         width{960};
    int         height{540};
    bool        animated{false};
    bool        block{false};  ///< The page's JavaScript is held for a second in the middle of the run.
};

inline int measureOverlay(const OverlayMeasure& wanted) {
    using namespace std::chrono_literals;
    namespace measure = webfront::graphics::measure;
    using UI          = gtkstage::App::UI;
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-overlay-" + std::to_string(::getpid()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    std::filesystem::create_directories(folder.path);
    std::ofstream(folder.path / "index.html") << interfacePage;

    struct Page {
        std::mutex        mutex;
        std::optional<UI> browser;
        std::atomic<bool> stalling{false};
    } page;
    interfacemeasure::Recorder recorder;
    gtkstage::Options          options;
    options.mode         = Mode::staticHud;
    options.sceneWidth   = wanted.width;
    options.sceneHeight  = wanted.height;
    options.documentRoot = folder.path;
    options.fragment     = wanted.animated ? "#animated" : "";
    options.observe      = [&recorder](const FrameEvent& event) {
        recorder.observe(event);
    };
    options.functions = [&page](gtkstage::App& app) {
        app.cppFunction("ui.ready", [&page](UI ui) {
            const std::scoped_lock lock{page.mutex};
            page.browser = ui;
        });
        app.cppFunction("ui.blocking", [&page] {
            page.stalling = true;
        });
        app.cppFunction("ui.field", [](std::string, double, double, double) { });
        app.cppFunction("ui.typed", [](std::string, std::string) { });
    };
    return runGtkWindow(options, [&](gtkstage::Stage& stage) -> std::string {
        const auto browser = [&page] {
            const std::scoped_lock lock{page.mutex};
            return page.browser;
        };
        for (const auto limit = std::chrono::steady_clock::now() + 10s; !browser() && std::chrono::steady_clock::now() < limit;)
            gtkstage::pumpFor(stage.window, 10ms);
        const auto ui = browser();
        if (!ui)
            return "the page did not connect";
        // The size a GTK window is opened at takes its title bar in; the one it is given later does not.
        gtkstage::pumpFor(stage.window, 200ms);
        if (const auto [w, h] = stage.window.pictureSize(); w != wanted.width || h != wanted.height)
            stage.window.resize(wanted.width, wanted.height);
        gtkstage::pumpFor(stage.window, 1500ms);  // warm-up, that of the composition example
        const auto [width, height] = stage.window.pictureSize();
        if (width != wanted.width || height != wanted.height)
            return "the measure is not valid: the scene is " + std::to_string(width) + "x" + std::to_string(height) + ", not the size asked for";

        stage.window.recordFrameTimings(true);
        recorder.start();
        interfacemeasure::Load                               load;
        const auto                                           began   = std::chrono::steady_clock::now();
        const auto                                           length  = std::chrono::duration<double>(wanted.seconds);
        bool                                                 blocked = false;
        std::optional<std::chrono::steady_clock::time_point> stalledAt;
        while (std::chrono::steady_clock::now() - began < length) {
            gtkstage::pumpFor(stage.window, 5ms);
            load.follow();
            const auto now = std::chrono::steady_clock::now();
            if (page.stalling && !stalledAt)
                stalledAt = now;
            if (wanted.block && !blocked && now - began >= length / 2) {
                blocked = true;
                ui->jsFunction("ui.block")(1000);
            }
        }
        // The page stalls for 1 s, 50 ms after it said so: a run that ended before measured something else.
        if (wanted.block && !(stalledAt && std::chrono::steady_clock::now() - *stalledAt >= 1100ms))
            return "the measure is not valid: the page did not stall for its second during the run";
        measure::Trace trace{.name  = std::string("overlay") + (wanted.animated ? "-animated" : "-still") + (wanted.block ? "-blocked" : ""),
                             .clock = "CLOCK_MONOTONIC"};
        trace.frames   = recorder.take();
        trace.sources  = {measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::none};
        trace.display  = interfacemeasure::declaredDisplay();
        trace.targetHz = options.rate;
        load.finish(trace);
        const auto processes = interfacemeasure::processTree();
        const auto memory    = interfacemeasure::proportionalMegabytes(processes);
        // What GTK painted of them: it is what goes to the compositor, page and scene together.
        std::vector<double> intervals;
        const auto&         painted = stage.window.frameTimings();
        for (std::size_t index = 1; index < painted.size(); ++index)
            intervals.push_back(static_cast<double>(painted[index].painted - painted[index - 1].painted) / 1000);
        const auto paint = measure::percentiles(std::move(intervals));
        if (!paint || trace.frames.empty())
            return "the measure is not valid: nothing was painted";
        std::ostringstream run;
        run << "{\"framesPaintedByGtk\":" << painted.size() << ",\"paintIntervalMs\":{\"p50\":" << paint->p50 << ",\"p95\":" << paint->p95
            << ",\"p99\":" << paint->p99 << "},\"frames\":" << trace.frames.size() << ",\"memoryMiB\":" << memory << "}\n";
        if (!interfacemeasure::write(wanted.directory, trace, run.str()))
            return "the measure was not written";
        std::printf("measure %s: %zu frames, %zu painted by GTK, %.0f MiB (PSS, %zu processes)\n",
                    trace.name.c_str(),
                    trace.frames.size(),
                    painted.size(),
                    memory,
                    processes.size());
        return {};
    });
}

}  // namespace nativerender

#endif
