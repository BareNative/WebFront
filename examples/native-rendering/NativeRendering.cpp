// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — examples
// Role: Native rendering example: the Boing Ball scene presented into a surface of a host, driven through the four modes.
// Thread: ui-loop | Alloc: unrestricted
// LLM: example entry point; this build runs on the test host with the engine that draws nothing; real hosts come with their adapters

#include "Engine.hpp"
#include "MeasuredWindow.hpp"
#include "Presenter.hpp"
#include "SceneControls.hpp"
#if defined(WEBFRONT_NATIVE_SCENE)  // webfront_use_native_rendering() found the engine of this system
    #include "SceneStage.hpp"
#endif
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
//   WebFrontNativeRendering [--mode engine-only|panel|static-hud|animated-hud|all] [--load 1..64] [--seconds n] [--rate hz]
//   [--window [--panel-fallback] [--cpu-copy]]
//   [--window --report [--output dir] [--size WxH] [--block-js | --minimize | --change-screen] [--cpu]]
//   [--window --interface-measure dir [--animated] [--block-js] [--size WxH]]
//
// `--window`: the scene in a window of the system, its page beside it or over it, until closed when --seconds is 0. It is the same source on
// Windows, Linux and macOS (SceneStage.hpp): what an application writes, with the window and the presenters of the library.
// `--report`, and the options that go with it: a measured run (docs/PRESENTATION_MEASURE.md), in the stage of each system
// (MeasuredWindow.hpp), whose engine presents by itself and so can date its frames.
// `--interface-measure`: the overlay with the interface of WebFrontNativeInterface, to compare the two (docs/INTERFACE_TEXTURE.md).
//
// Without `--window`, this executable needs no graphics SDK: it runs on the host of the test component and the engine of `SimulatedEngine`: it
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
    bool                            changeScreen{false};
    bool                            cpu{false};     ///< macOS and Windows: ray trace on the CPU, not with the compute shader.
    std::string                     output{};
    int                             sceneWidth{0};  ///< 0: the window's default size.
    int                             sceneHeight{0};
    std::string                     interfaceMeasure{};
    bool                            animated{false};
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
            } else if (argument == "--animated") {
                options.animated = true;
            } else if (argument == "--interface-measure") {
                const auto text = value();
                if (!text)
                    return std::nullopt;
                options.interfaceMeasure = std::string(*text);
            } else if (argument == "--cpu") {
                options.cpu = true;
            } else if (argument == "--minimize") {
                options.minimize = true;
                options.report   = true;
            } else if (argument == "--change-screen") {
                options.changeScreen = true;
                options.report       = true;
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
    if ((!options->interfaceMeasure.empty() || options->animated) && !(options->window && !options->interfaceMeasure.empty() && options->seconds > 0)) {
        std::cerr << "--interface-measure needs --window and --seconds above 0, and --animated needs --interface-measure\n";
        return 2;
    }
    if (options->window) {
        if (options->modes.size() != 1 || (options->modes.front() == Mode::engineOnly && !options->report)) {
            std::cerr << "--window takes one layout: --mode panel (the default), static-hud or animated-hud, or engine-only with --report\n";
            return 2;
        }
        if (options->report || !options->output.empty() || options->cpu || options->sceneWidth > 0 || !options->interfaceMeasure.empty())
            return runMeasuredWindow({.seconds          = options->seconds,
                                      .load             = options->load,
                                      .rate             = options->rate,
                                      .mode             = options->modes.front(),
                                      .panelFallback    = options->panelFallback,
                                      .cpuCopy          = options->cpuCopy,
                                      .report           = options->report,
                                      .output           = options->output,
                                      .blockJs          = options->blockJs,
                                      .minimize         = options->minimize,
                                      .changeScreen     = options->changeScreen,
                                      .cpu              = options->cpu,
                                      .sceneWidth       = options->sceneWidth,
                                      .sceneHeight      = options->sceneHeight,
                                      .interfaceMeasure = options->interfaceMeasure,
                                      .animated         = options->animated});
#if defined(WEBFRONT_NATIVE_SCENE)
        return runSceneStage({.seconds       = options->seconds,
                              .load          = options->load,
                              .rate          = options->rate,
                              .mode          = options->modes.front(),
                              .panelFallback = options->panelFallback,
                              .cpuCopy       = options->cpuCopy,
                              .refused       = {},
                              .adapt         = {}});
#else
        std::cerr << "--window: this build has no native scene; the configuration of CMake said what it lacked (docs/NATIVE_RENDERING_EXAMPLE.md)\n";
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
