// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The measured runs of the native rendering example, in the stage that each system has for them.
// Thread: ui-loop | Alloc: unrestricted
// LLM: an instrument, not a model for an application: that is SceneStage.hpp; these stages use the adapters and engines that present by themselves

#pragma once

#include "GtkWindow.hpp"
#include "MacWindow.hpp"
#include "OverlayMeasure.hpp"
#include "SceneControls.hpp"
#include "WinWindow.hpp"

#include <cstdint>
#include <iostream>
#include <string>

namespace nativerender {

struct MeasuredRun {
    double        seconds{0};
    std::uint32_t load{1};
    double        rate{60};
    Mode          mode{Mode::panel};
    bool          panelFallback{false};
    bool          cpuCopy{false};
    bool          report{false};
    std::string   output{};
    bool          blockJs{false};
    bool          minimize{false};
    bool          changeScreen{false};
    bool          cpu{false};
    int           sceneWidth{0};
    int           sceneHeight{0};
    std::string   interfaceMeasure{};  ///< A directory: the overlay is measured with the interface of the composition example.
    bool          animated{false};
};

/// Runs the measure, or says which option this system does not have (status 2).
inline int runMeasuredWindow(const MeasuredRun& run) {
    const auto refuse = [](const char* why) {
        std::cerr << why << '\n';
        return 2;
    };
    if (!run.interfaceMeasure.empty()) {
#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK) && defined(WEBFRONT_VULKAN_ENGINE)
        return measureOverlay({.directory = run.interfaceMeasure,
                               .seconds   = run.seconds,
                               .width     = run.sceneWidth > 0 ? run.sceneWidth : 960,
                               .height    = run.sceneHeight > 0 ? run.sceneHeight : 540,
                               .animated  = run.animated,
                               .block     = run.blockJs});
#else
        return refuse("--interface-measure is of the Linux window with WebKitGTK and Vulkan only");
#endif
    }
#if defined(__APPLE__) || defined(_WIN32)
    if (run.cpuCopy || run.panelFallback)
        return refuse("--cpu-copy and --panel-fallback in a measured run are of the Linux window only");
    #if defined(__APPLE__)
    if (run.sceneWidth > 0)
        return refuse("--size is of the Linux and Windows windows only");
    if (run.mode != Mode::panel)
        return refuse("a measured run of macOS lays the page out beside the scene only: --mode panel (the default)");
    #endif
    if (run.blockJs && run.mode == Mode::engineOnly)
        return refuse("--block-js needs a page: engine-only has none");
    if (int{run.blockJs} + int{run.minimize} + int{run.changeScreen} > 1)
        return refuse("--block-js, --minimize and --change-screen are measured one at a time");
    if (run.report && !(run.seconds >= 3))
        return refuse("a measured macOS or Windows run needs --seconds of at least 3");
#else
    if (run.mode == Mode::engineOnly)
        return refuse("--mode engine-only is of the measured Windows window only");
    if (run.cpu)
        return refuse("--cpu is of the macOS and Windows windows only");
    if (run.blockJs || run.minimize)
        return refuse("--block-js and --minimize are of the macOS and Windows windows only");
    if (run.changeScreen && !(run.seconds >= 3))
        return refuse("--change-screen needs --seconds of at least 3");
#endif
#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK) && defined(WEBFRONT_VULKAN_ENGINE)
    return runGtkWindow({.seconds       = run.seconds,
                         .load          = run.load,
                         .rate          = run.rate,
                         .cpuCopy       = run.cpuCopy,
                         .mode          = run.mode,
                         .panelFallback = run.panelFallback,
                         .probePage     = {},
                         .refused       = {},
                         .report        = run.report,
                         .sceneWidth    = run.sceneWidth,
                         .sceneHeight   = run.sceneHeight,
                         .output        = run.output,
                         .changeScreen  = run.changeScreen});
#elif defined(__APPLE__) && defined(WEBFRONT_EMBED_WKWEBVIEW)
    return runMacWindow(run.seconds,
                        run.load,
                        run.rate,
                        {},
                        {.report = run.report, .output = run.output, .blockJs = run.blockJs, .minimize = run.minimize, .changeScreen = run.changeScreen},
                        run.cpu ? MetalEngine::Shading::cpu : MetalEngine::Shading::gpu);
#elif defined(_WIN32) && defined(WEBFRONT_EMBED_WEBVIEW2) && defined(WEBFRONT_VULKAN_ENGINE)
    return runWinWindow(run.seconds,
                        run.load,
                        run.rate,
                        {},
                        run.cpu ? VulkanEngine::Shading::cpu : VulkanEngine::Shading::gpu,
                        {.report       = run.report,
                         .output       = run.output,
                         .blockJs      = run.blockJs,
                         .minimize     = run.minimize,
                         .changeScreen = run.changeScreen,
                         .mode         = run.mode,
                         .sceneWidth   = run.sceneWidth,
                         .sceneHeight  = run.sceneHeight});
#else
    return refuse("--window: this build has no native scene; the configuration of CMake said what it lacked (docs/NATIVE_RENDERING_EXAMPLE.md)");
#endif
}

}  // namespace nativerender
