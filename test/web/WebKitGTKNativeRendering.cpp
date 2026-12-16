// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: The Linux stage of the native rendering example in a real GTK 4 window: its Vulkan engine, its page and its window (#930).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes frame, command, scene, scene-copy, loss, close, no-vulkan, no-display; exit 77 when the machine lacks what a mode proves

#include "../../examples/native-rendering/GtkWindow.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {

namespace gfx = webfront::graphics;
namespace gtk = webfront::frontend::gtksurface;
using nativerender::Controls;
using nativerender::VulkanDmabufEngine;
using Stage = nativerender::gtkstage::Stage;

/// Where Vulkan is known to run (the CI image, on lavapipe), its absence is a failure and not a skip.
bool vulkanRequired() {
    const char* value = std::getenv("WEBFRONT_TEST_VULKAN");
    return value && std::string_view(value) == "require";
}

bool pumpUntil(gtk::Window& window, const std::function<bool()>& done, std::chrono::milliseconds within = std::chrono::seconds(15)) {
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!done()) {
        if (std::chrono::steady_clock::now() > limit)
            return false;
        nativerender::gtkstage::pumpFor(window, std::chrono::milliseconds(10));
    }
    return true;
}

/// Whether the script gives `expected` in the page of the stage.
bool waitFor(gtk::Window& window, const std::string& script, const std::string& expected) {
    return pumpUntil(
        window,
        [&] {
            const auto value = window.evaluate(script, std::chrono::seconds(2));
            return value && *value == expected;
        },
        std::chrono::seconds(20));
}

const std::string telemetryArrived = "String(document.querySelector('#native-scene [name=telemetry]') !== null && "
                                     "!document.querySelector('#native-scene [name=telemetry]').textContent.startsWith('waiting'))";

/// The page's commands reach the scene, a refused value rejects its Promise; `marker` keeps the calls of one run apart.
std::string driveCommand(Stage& stage, double azimuth) {
    const auto text = std::to_string(azimuth);
    static_cast<void>(stage.window.evaluate("window.cameraDone = 'pending'; webFront.cppFunction('scene.camera')(" + text
                                            + ", 0.5, 7).then(() => { window.cameraDone = 'ok'; }, (e) => { window.cameraDone = String(e); })"));
    if (!pumpUntil(stage.window, [&] {
            const auto camera = stage.controls.snapshot().first.camera;
            return std::abs(camera.azimuth - azimuth) < 1e-6 && camera.distance == 7;
        }))
        return "the command of the page did not reach the controls of the engine";
    if (!waitFor(stage.window, "window.cameraDone", "ok"))
        return "the Promise of the camera command did not settle as fulfilled";
    static_cast<void>(stage.window.evaluate("globalThis.refusal = 'pending'; webFront.cppFunction('scene.camera')(" + text
                                            + ", 0.5, 1e9).then(() => { globalThis.refusal = 'accepted'; }, () => { globalThis.refusal = 'rejected'; })"));
    if (!waitFor(stage.window, "globalThis.refusal", "rejected"))
        return "a command with a value out of range was not rejected";
    if (stage.controls.snapshot().first.camera.distance != 7)
        return "a refused command changed the scene";
    return {};
}

/// How many of the sampled pixels of `drawn` differ from what the reference ray tracer computes for `scene` (R, G, B of boing::pixel).
std::pair<int, int> mismatches(const gtk::Rendered& drawn, const boing::Scene& scene) {
    int wrong = 0, total = 0;
    for (int y = 4; y < scene.height - 4; y += 13)
        for (int x = 4; x < scene.width - 4; x += 11) {
            const auto rgba     = boing::pixel(scene, x, y);
            const auto expected = 0xFF000000U | ((rgba & 0xFFU) << 16) | (rgba & 0xFF00U) | ((rgba >> 16) & 0xFFU);  // B, G, R, A
            ++total;
            const auto found = drawn.at(x + 0.5, y + 0.5);
            for (int shift = 0; shift < 24; shift += 8)
                if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > 12) {
                    ++wrong;
                    break;
                }
        }
    return {wrong, total};
}

/// The picture shows the frames of the engine: paused, what GTK composited is compared with the reference of the same scene. A wrong
/// stride, modifier or channel order shows here, which a single colour would not.
std::string shownMatches(Stage& stage) {
    const auto size   = stage.window.pictureSize();
    const auto before = stage.engine.presentedFrames();
    if (!pumpUntil(stage.window, [&] {
            const auto presented = stage.engine.presentedSize();
            return stage.engine.presentedFrames() > before + 8 && static_cast<int>(presented.first) == size.first
                   && static_cast<int>(presented.second) == size.second;
        }))
        return "no frame of the size of the picture was presented: " + stage.engine.lastFailure();
    // Edges of the scene and rounding differ by a little between the shader and the CPU: a few samples may.
    std::pair<int, int> result{1, 0};
    std::string         why = "the window was not drawn";
    pumpUntil(
        stage.window,
        [&] {
            const auto scene = stage.engine.presentedScene();
            const auto drawn = stage.window.renderContent(std::chrono::seconds(2));
            if (!scene || !drawn) {
                why = drawn ? "no scene was presented" : drawn.error();
                return false;
            }
            result = mismatches(*drawn, *scene);
            return result.first * 100 <= result.second * 2;
        },
        std::chrono::seconds(10));
    if (result.second == 0)
        return why;
    if (result.first * 100 > result.second * 2)
        return std::to_string(result.first) + " of " + std::to_string(result.second) + " sampled pixels differ from the reference scene";
    std::cout << "picture " << size.first << "x" << size.second << ": " << result.first << " of " << result.second << " samples differ\n";
    return {};
}

int scene(bool copy) {
    auto options          = nativerender::gtkstage::Options{};
    options.cpuCopy       = copy;
    bool       notOffered = false;  // said by the running stage itself: a stage that failed to start stays a failure
    const auto outcome    = nativerender::runGtkWindow(options, [&](Stage& stage) -> std::string {
        const bool imported = stage.session.selection().configuration.presentation == gfx::Presentation::imageImport;
        if (!imported && !copy) {
            notOffered = true;
            return "imageImport is not offered";
        }
        if (imported == copy)
            return "the presentation is not the one asked for";
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page of the example never received the telemetry of the engine";
        if (!stage.controls.post(nativerender::SetPaused{true}))
            return "pausing was refused";
        if (auto why = shownMatches(stage); !why.empty())
            return why;
        const auto first = stage.window.pictureSize();
        // The window shrinks: the frames follow the picture and the panel keeps answering.
        stage.window.resize(520, 420);
        if (!pumpUntil(stage.window, [&] {
                return stage.window.pictureSize() == std::pair{520, 420};
            }))
            return "the picture did not take the new size (" + std::to_string(stage.window.pictureSize().first) + "x"
                   + std::to_string(stage.window.pictureSize().second) + " from " + std::to_string(first.first) + ")";
        if (auto why = shownMatches(stage); !why.empty())
            return "after a resize: " + why;
        stage.window.resize(800, 560);
        if (!pumpUntil(stage.window, [&] {
                return stage.window.pictureSize() == std::pair{800, 560};
            }))
            return "the picture did not grow again";
        if (auto why = shownMatches(stage); !why.empty())
            return "after growing: " + why;
        return driveCommand(stage, -1.1);
    });
    if (notOffered) {
        std::cout << "Skipped: this machine does not offer imageImport\n";
        return 77;
    }
    return outcome;
}

int command() {
    return nativerender::runGtkWindow({}, [](Stage& stage) -> std::string {
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page of the example never received the telemetry of the engine";
        return driveCommand(stage, 0.9);
    });
}

/// The target is lost while frames are in flight: the engine stops, the window makes another surface and the frames resume.
int loss() {
    return nativerender::runGtkWindow({}, [](Stage& stage) -> std::string {
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.presentedFrames() > 10;
            }))
            return "no frame was presented: " + stage.engine.lastFailure();
        const auto generation = stage.session.surface().snapshot().generation;
        stage.window.dropTarget("the test destroyed the target");
        if (!pumpUntil(stage.window, [&] {
                return stage.session.surface().snapshot().generation > generation;
            }))
            return "no new surface was made after the loss";
        const auto resumed = stage.engine.presentedFrames();
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.presentedFrames() > resumed + 10;
            }))
            return "the frames did not resume on the new surface: " + stage.engine.lastFailure();
        if (stage.engine.failedFrames() != 0)
            return "frames failed: " + stage.engine.lastFailure();
        return {};
    });
}

/// The user closes the window while the engine draws: everything is given back.
int close() {
    return nativerender::runGtkWindow({}, [](Stage& stage) -> std::string {
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.presentedFrames() > 10;
            }))
            return "no frame was presented: " + stage.engine.lastFailure();
        stage.window.close();
        if (!pumpUntil(stage.window, [&] {
                return stage.window.closed();
            }))
            return "the window did not close";
        if (stage.session.surface().borrow())
            return "a closed window still lends a surface";
        return {};
    });
}

/// The reference ray tracer and the compute shader draw the same images.
int frame() {
    VulkanDmabufEngine engine;
    if (const auto why = engine.probe(); !why.empty()) {
        std::cout << "Skipped: " << why << '\n';
        return 77;
    }
    int status = 0;
    for (const bool glass : {false, true}) {
        nativerender::Frame frameToDraw = nativerender::frameAt(1, 100, nativerender::Settings{.load = glass ? 8U : 1U}, 320, 240);
        const auto          pixels      = engine.renderToMemory(frameToDraw);
        if (!pixels) {
            std::cerr << pixels.error() << '\n';
            return 1;
        }
        int wrong = 0;
        for (int y = 0; y < 240; ++y)
            for (int x = 0; x < 320; ++x) {
                const auto rgba     = boing::pixel(frameToDraw.ball, x, y);
                const auto expected = 0xFF000000U | ((rgba & 0xFFU) << 16) | (rgba & 0xFF00U) | ((rgba >> 16) & 0xFFU);
                const auto found    = (*pixels)[static_cast<std::size_t>(y) * 320 + static_cast<std::size_t>(x)];
                for (int shift = 0; shift < 24; shift += 8)
                    if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > 12) {
                        ++wrong;
                        break;
                    }
            }
        std::cout << (glass ? "glass" : "opaque") << " ball on " << engine.deviceName() << ": " << wrong << " of " << 320 * 240 << " pixels differ\n";
        // Edges and the noisy haze of the glass ball round differently; a wrong port differs over whole areas.
        if (wrong > 320 * 240 / 50)
            status = 1;
    }
    return status;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    try {
        if (vulkanRequired() && mode != "no-vulkan" && mode != "no-display") {
            VulkanDmabufEngine engine;
            if (const auto why = engine.probe(); !why.empty()) {
                std::cerr << why << '\n';
                return 1;
            }
        }
        if (mode == "frame")
            return frame();
        if (mode == "command")
            return command();
        if (mode == "scene")
            return scene(false);
        if (mode == "scene-copy")
            return scene(true);
        if (mode == "loss")
            return loss();
        if (mode == "close")
            return close();
        if (mode == "no-vulkan" || mode == "no-display") {
            // The setup of the CTest case removes the Vulkan driver or the display: the stage says why and ends as skipped.
            if (const auto code = nativerender::runGtkWindow({.seconds = 1}); code != 77) {
                std::cerr << "the stage did not report the missing backend: " << code << '\n';
                return 1;
            }
            return 0;
        }
        std::cerr << "usage: webkitgtk_native_rendering frame|command|scene|scene-copy|loss|close|no-vulkan|no-display\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
