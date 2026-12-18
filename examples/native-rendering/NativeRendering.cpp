// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: Native rendering example: the Boing Ball scene presented into a surface of a host, driven through the four modes.
// Thread: ui-loop | Alloc: unrestricted
// LLM: example entry point; this build runs on the test host with the engine that draws nothing; real hosts come with their adapters

#include "Engine.hpp"
#include "GtkWindow.hpp"
#include "MacWindow.hpp"
#include "Presenter.hpp"
#include "SceneControls.hpp"
#include "SceneUI.hpp"
#include "WinWindow.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The scene of docs/NATIVE_RENDERING_EXAMPLE.md, presented with the contract of docs/NATIVE_RENDERING.md. The application
// owns the engine and its thread; the host owns the window and its loop; WebFront only carries the commands of the web
// interface and the telemetry of the engine. No pixel crosses the bridge.
//
//   WebFrontNativeRendering [--mode engine-only|panel|static-hud|animated-hud|all] [--load 1..64] [--seconds n] [--rate hz] [--window] [--cpu-copy]
//   [--panel-fallback] [--report] [--output dir] [--size WxH] [--block-js] [--minimize] [--cpu]
//
// `--window` (macOS built with WEBFRONT_EMBED_WKWEBVIEW, or Windows with WEBFRONT_EMBED_WEBVIEW2 and the Vulkan headers): the real stage, an AppKit window with
// the scene ray traced by a compute shader (Metal or Vulkan; on the CPU with --cpu) into the surface it lends and the page of the commands beside it
// (docs/NATIVE_RENDERING_MACOS.md, docs/NATIVE_RENDERING_WINDOWS.md); it runs for --seconds, or until closed when --seconds is 0. On Linux
// (WEBFRONT_EMBED_WEBKITGTK and the Vulkan headers) it is a GTK 4 window whose engine renders with a compute shader and hands the window DMA-BUF images, or
// pixels with --cpu-copy (docs/NATIVE_RENDERING_LINUX.md).
// --report and --output measure the window; --block-js and --minimize disturb the middle of a measured macOS or Windows run, one
// at a time.
//
// This executable runs without any graphics SDK on the host of the test component and the engine of `SimulatedEngine`: it
// exercises the attachment, the surface lifecycle and the pacing, and prints what each mode submitted. A host with a real
// toolkit supplies its own container and engine (docs/NATIVE_RENDERING_EXAMPLE.md).

// LCOV_EXCL_START - interactive example; the scene, the commands and the presenter are covered by NativeRenderingTests.cpp.
namespace {
using namespace std::chrono_literals;

struct Options {
    std::vector<nativerender::Mode> modes{nativerender::Mode::panel};
    std::uint32_t                   load{1};
    double                          seconds{1.0};
    double                          rate{60.0};
    bool                            window{false};
    bool                            cpuCopy{false};
    bool                            panelFallback{false};
    bool                            report{false};
    bool                            blockJs{false};
    bool                            minimize{false};
    bool                            cpu{false};     ///< macOS and Windows: ray trace on the CPU, not with the compute shader.
    std::string                     output{};
    int                             sceneWidth{0};  ///< 0: the window's default size.
    int                             sceneHeight{0};
};

std::optional<Options> parse(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        const auto             value    = [&]() -> std::optional<std::string_view> {
            if (index + 1 >= argc) {
                std::cerr << argument << " needs a value\n";
                return std::nullopt;
            }
            return argv[++index];
        };
        try {
            if (argument == "--mode") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                if (*text == "all") {
                    options.modes = {nativerender::Mode::engineOnly, nativerender::Mode::panel, nativerender::Mode::staticHud, nativerender::Mode::animatedHud};
                } else if (const auto mode = nativerender::parseMode(*text)) {
                    options.modes = {*mode};
                } else {
                    std::cerr << "unknown mode " << *text << '\n';
                    return std::nullopt;
                }
            } else if (argument == "--load") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                const auto load = nativerender::parseCount(*text, nativerender::maxLoad);
                if (!load || *load < 1) {
                    std::cerr << "--load must be a whole number from 1 to " << nativerender::maxLoad << '\n';
                    return std::nullopt;
                }
                options.load = *load;
            } else if (argument == "--seconds") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                const auto seconds = nativerender::parseFinite(*text);
                if (!seconds) {
                    std::cerr << "--seconds is not a finite number\n";
                    return std::nullopt;
                }
                options.seconds = *seconds;
            } else if (argument == "--window") {
                options.window = true;
            } else if (argument == "--cpu-copy") {
                options.cpuCopy = true;
            } else if (argument == "--panel-fallback") {
                options.panelFallback = true;
            } else if (argument == "--report") {
                options.report = true;
            } else if (argument == "--block-js") {
                options.blockJs = true;
                options.report  = true;
            } else if (argument == "--cpu") {
                options.cpu = true;
            } else if (argument == "--minimize") {
                options.minimize = true;
                options.report   = true;
            } else if (argument == "--size") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                const auto x      = text->find('x');
                const auto width  = x == std::string_view::npos ? std::nullopt : nativerender::parseFinite(text->substr(0, x));
                const auto height = x == std::string_view::npos ? std::nullopt : nativerender::parseFinite(text->substr(x + 1));
                if (!width || !height || *width < 128 || *height < 128 || *width > 16384 || *height > 16384) {
                    std::cerr << "--size takes WIDTHxHEIGHT, from 128 to 16384\n";
                    return std::nullopt;
                }
                options.sceneWidth  = static_cast<int>(*width);
                options.sceneHeight = static_cast<int>(*height);
            } else if (argument == "--output") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                options.output = std::string(*text);
                options.report = true;
            } else if (argument == "--rate") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                const auto rate = nativerender::parseFinite(*text);
                if (!rate) {
                    std::cerr << "--rate is not a finite number\n";
                    return std::nullopt;
                }
                options.rate = *rate;
            } else {
                std::cerr << "unknown option " << argument << '\n';
                return std::nullopt;
            }
        } catch (const std::exception&) {
            std::cerr << "invalid value for " << argument << '\n';
            return std::nullopt;
        }
    }
    // 0 seconds is "until the window is closed": only the window can wait for that.
    if (options.seconds < 0 || (options.seconds == 0 && !options.window) || options.seconds > 3600 || options.rate < 1 || options.rate > 1000) {
        std::cerr << "--seconds must be in (0, 3600] (0 too with --window) and --rate in [1, 1000]\n";
        return std::nullopt;
    }
    return options;
}
}  // namespace

int main(int argc, char** argv) {
    using namespace nativerender;
    const auto options = parse(argc, argv);
    if (!options)
        return 2;
    if ((options->cpuCopy || options->panelFallback || options->report || options->cpu || options->sceneWidth > 0) && !options->window) {
        std::cerr << "--cpu-copy, --panel-fallback, --report, --output, --size and --cpu need --window\n";
        return 2;
    }
#if !defined(__linux__)
    if (options->cpuCopy || options->panelFallback || options->sceneWidth > 0) {
        std::cerr << "--cpu-copy, --panel-fallback and --size are of the Linux window only\n";
        return 2;
    }
#endif
#if defined(__APPLE__) || defined(_WIN32)
    if (options->blockJs && options->minimize) {
        std::cerr << "--block-js and --minimize are measured one at a time\n";
        return 2;
    }
    if (options->report && !(options->seconds >= 3)) {
        std::cerr << "a measured macOS or Windows run needs --seconds of at least 3\n";
        return 2;
    }
#else
    if (options->cpu) {
        std::cerr << "--cpu is of the macOS and Windows windows only\n";
        return 2;
    }
    if (options->blockJs || options->minimize) {
        std::cerr << "--block-js and --minimize are of the macOS and Windows windows only\n";
        return 2;
    }
#endif
    if (options->window) {
#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK) && defined(WEBFRONT_VULKAN_ENGINE)
        if (options->modes.size() != 1 || options->modes.front() == nativerender::Mode::engineOnly) {
            std::cerr << "--window takes one layout: --mode panel (the default), static-hud or animated-hud\n";
            return 2;
        }
        return runGtkWindow({.seconds       = options->seconds,
                             .load          = options->load,
                             .rate          = options->rate,
                             .cpuCopy       = options->cpuCopy,
                             .mode          = options->modes.front(),
                             .panelFallback = options->panelFallback,
                             .probePage     = {},
                             .refused       = {},
                             .report        = options->report,
                             .sceneWidth    = options->sceneWidth,
                             .sceneHeight   = options->sceneHeight,
                             .output        = options->output});
#elif defined(__APPLE__) && defined(WEBFRONT_EMBED_WKWEBVIEW)
        if (options->modes != std::vector<nativerender::Mode>{nativerender::Mode::panel}) {
            std::cerr << "--window lays the page out beside the scene only: --mode panel (the default)\n";
            return 2;
        }
        return runMacWindow(options->seconds,
                            options->load,
                            options->rate,
                            {},
                            {.report = options->report, .output = options->output, .blockJs = options->blockJs, .minimize = options->minimize},
                            options->cpu ? MetalEngine::Shading::cpu : MetalEngine::Shading::gpu);
#elif defined(_WIN32) && defined(WEBFRONT_EMBED_WEBVIEW2) && defined(WEBFRONT_VULKAN_ENGINE)
        if (options->modes != std::vector<nativerender::Mode>{nativerender::Mode::panel}) {
            std::cerr << "--window lays the page out beside the scene only: --mode panel (the default)\n";
            return 2;
        }
        return runWinWindow(options->seconds,
                            options->load,
                            options->rate,
                            {},
                            options->cpu ? VulkanEngine::Shading::cpu : VulkanEngine::Shading::gpu,
                            {.report = options->report, .output = options->output, .blockJs = options->blockJs, .minimize = options->minimize});
#else
        std::cerr << "--window needs Linux and -DWEBFRONT_EMBED_WEBKITGTK=ON with the Vulkan headers, macOS and -DWEBFRONT_EMBED_WKWEBVIEW=ON, or "
                     "Windows and -DWEBFRONT_EMBED_WEBVIEW2=ON with the Vulkan headers (docs/NATIVE_RENDERING_LINUX.md, docs/NATIVE_RENDERING_MACOS.md, "
                     "docs/NATIVE_RENDERING_WINDOWS.md)\n";
        return 2;
#endif
    }

    // The host: a loop that the thread turns, and a container that stands for the window.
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
        return 1;
    }

    SimulatedEngine    engine{false, 2ms};
    Controls           controls{Settings{.load = options->load}};
    const auto         interval = std::chrono::microseconds{static_cast<long>(1e6 / options->rate)};
    Presenter::Options presenting;
    presenting.frameInterval = interval;
    Presenter presenter{session->surface(), engine, controls, presenting};
    presenter.start();
    if (!container->present()) {
        std::cerr << "the host refused its surface\n";
        return 1;
    }

    int status = 0;
    for (const auto mode : options->modes) {
        static_cast<void>(controls.post(SetMode{mode}));
        const auto before = presenter.telemetry();
        std::this_thread::sleep_for(std::chrono::duration<double>(options->seconds));
        const auto after = presenter.telemetry();
        std::printf("%-12.*s load %u: %u frames submitted, %u finished, %u dropped\n",
                    static_cast<int>(toString(mode).size()),
                    toString(mode).data(),
                    options->load,
                    after.submitted - before.submitted,
                    after.completed - before.completed,
                    after.droppedOnLoss - before.droppedOnLoss);
        if (after.completed == before.completed)
            status = 1;
    }
    static_cast<void>(container->close());
    loop.runUntilIdle();
    if (!presenter.stop() || session->awaitIdle(2s).value_or(webfront::graphics::IdleStatus::timedOut) != webfront::graphics::IdleStatus::idle
        || container->resources().surfaces != 0) {
        std::cerr << "the engine did not give the surface back\n";
        return 1;
    }
    return status;
}
// LCOV_EXCL_STOP
