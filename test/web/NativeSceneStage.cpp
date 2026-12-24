// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: The stage of the native rendering example in a real window, one source for the three systems: its engine, its page and its window.
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes frame, scene, scene-copy, hud, command, fullscreen, satellite, loss, close, absent; exit 77 when the machine lacks what a mode proves

#include "../../examples/native-rendering/SceneStage.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace gfx   = webfront::graphics;
namespace scene = webfront::scene;
using nativerender::SceneEngine;
using nativerender::SceneStage;
using nativerender::SetPaused;
using nativerender::StageOptions;
using namespace std::chrono_literals;

/// The colour of a pixel of the scene as the engine writes it: B, G, R, A of a little-endian word.
std::uint32_t reference(const boing::Scene& scene, int x, int y) {
    const auto rgba = boing::pixel(scene, x, y);
    return 0xFF000000U | ((rgba & 0xFFU) << 16) | (rgba & 0xFF00U) | ((rgba >> 16) & 0xFFU);
}
bool differ(std::uint32_t found, std::uint32_t expected, int tolerance) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((expected >> shift) & 0xFF)) > tolerance)
            return true;
    return false;
}

bool pumpUntil(scene::Window& window, const std::function<bool()>& done, std::chrono::milliseconds within = 20s) {
    for (const auto limit = std::chrono::steady_clock::now() + within; !done();) {
        if (std::chrono::steady_clock::now() > limit)
            return false;
        window.pumpFor(10ms);
    }
    return true;
}
/// Whether the script gives `expected` in the page of the stage.
bool waitFor(scene::Window& window, const std::string& script, const std::string& expected) {
    return pumpUntil(window, [&] {
        const auto value = window.evaluate(script, 2s);
        return value && *value == expected;
    });
}
const std::string telemetryArrived = "String(document.querySelector('#native-scene [name=telemetry]') !== null && "
                                     "!document.querySelector('#native-scene [name=telemetry]').textContent.startsWith('waiting'))";

/// The frame of the engine, compared with the reference ray tracer without any window.
int frame() {
    SceneEngine engine;
    if (const auto why = engine.prepare(); !why.empty()) {
        std::cout << "skipped: " << why << '\n';
        return 77;
    }
    nativerender::Settings settings;
    for (const std::uint32_t load : {1U, 8U}) {  // the ordinary ball, then the glass one
        settings.load      = load;
        const auto asked   = nativerender::frameAt(1, 100, settings, 320, 240);
        const auto written = engine.renderToMemory(asked);
        if (!written)
            throw std::runtime_error("no frame: " + written.error());
        int wrong = 0;
        for (int y = 0; y < asked.ball.height; ++y)
            for (int x = 0; x < asked.ball.width; ++x)
                if (differ((*written)[static_cast<std::size_t>(y * asked.ball.width + x)], reference(asked.ball, x, y), 12))
                    ++wrong;
        std::cout << engine.deviceName() << ", load " << load << ": " << wrong << " of " << written->size() << " pixels differ\n";
        if (wrong * 100 > static_cast<int>(written->size()) * 2)
            throw std::runtime_error("the frame of the engine is not the scene");
    }
    return 0;
}

/// An area of the window the page draws over, in logical units.
struct Area {
    double left{0}, top{0}, right{0}, bottom{0};
};
std::vector<Area> hudAreas(scene::Window& window) {
    const auto text = window.evaluate("[...document.querySelectorAll('#native-scene .box, #hud-mark')].map((e) => { const r = e.getBoundingClientRect(); "
                                      "return [r.left - 2, r.top - 2, r.right + 2, r.bottom + 2].join(' '); }).join(' ')");
    std::vector<Area>  areas;
    std::istringstream values{text.value_or("")};
    for (Area area; values >> area.left >> area.top >> area.right >> area.bottom;)
        areas.push_back(area);
    return areas;
}

/// Paused, what the window composited is the reference of the scene that the engine showed last: a wrong stride, size, orientation
/// or channel order shows here.
std::string shownMatches(SceneStage& stage, bool underPage) {
    std::string why;
    const bool  same = pumpUntil(stage.window, [&] {
        const auto geometry = stage.window.surface().snapshot().geometry;
        const auto drawn    = stage.window.renderContent(2s);
        const auto shown    = stage.engine.presentedScene();
        if (!geometry || !drawn || !shown) {
            why = drawn ? "nothing was presented: " + stage.engine.lastFailure() : drawn.error();
            return false;
        }
        const auto pixels = geometry->pixels();
        if (shown->width != pixels.width || shown->height != pixels.height) {
            why = "the frame shown is not of the size of the surface";
            return false;
        }
        const auto covered = underPage ? hudAreas(stage.window) : std::vector<Area>{};
        if (underPage && covered.empty()) {
            why = "the page has no panel yet";
            return false;
        }
        int wrong = 0, total = 0;
        for (int y = 4; y < shown->height - 4; y += 13)
            for (int x = 4; x < shown->width - 4; x += 11) {
                const double left = geometry->bounds.x + (x + 0.5) / geometry->scale, top = geometry->bounds.y + (y + 0.5) / geometry->scale;
                if (std::ranges::any_of(covered, [&](const Area& area) {
                        return left >= area.left && left <= area.right && top >= area.top && top <= area.bottom;
                    }))
                    continue;
                ++total;
                if (differ(drawn->at(left, top), reference(*shown, x, y), 12))
                    ++wrong;
            }
        why = std::to_string(wrong) + " of " + std::to_string(total) + " samples differ from the reference scene";
        // The edges of the scene and rounding differ by a little between the shader and the CPU.
        return total > 0 && wrong * 100 <= total * 2;
    });
    if (same)
        std::cout << why << '\n';
    return same ? std::string{} : why;
}

int drawn(const StageOptions& options) {
    const bool over       = options.mode != nativerender::Mode::panel;
    bool       notOffered = false;  // said by the running stage itself: one that failed to start stays a failure
    const auto status     = nativerender::runSceneStage(options, [&](SceneStage& stage) -> std::string {
        const bool copied = stage.window.configuration().presentation == gfx::Presentation::cpuImageCopy;
        if (copied && !options.cpuCopy && !over) {
            notOffered = true;
            return "the import of images is not offered";
        }
        if (!copied && options.cpuCopy)
            return "the presentation is not the one asked for";
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page never received the telemetry of the engine";
        if (!stage.controls.post(SetPaused{true}))
            return "pausing was refused";
        if (auto why = shownMatches(stage, over); !why.empty())
            return why;
        const auto before = stage.window.surface().snapshot().geometry.value_or(gfx::Geometry{}).bounds;
        stage.window.native().resize(static_cast<int>(before.width) - 140, static_cast<int>(before.height) - 90);
        if (!pumpUntil(stage.window, [&] {
                const auto now = stage.window.surface().snapshot().geometry;
                return now && now->bounds.width < before.width && now->bounds.height < before.height;
            }))
            return "the window was not resized";
        if (auto why = shownMatches(stage, over); !why.empty())
            return "after a resize: " + why;
        return {};
    });
    if (notOffered)
        std::cout << "skipped: this machine does not import the images of the engine\n";
    return notOffered ? 77 : status;
}

/// The commands of the page reach the scene, and one that is out of range rejects its Promise and changes nothing.
int command() {
    return nativerender::runSceneStage({}, [](SceneStage& stage) -> std::string {
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page never received the telemetry of the engine";
        const auto send = [&](const std::string& distance) {
            static_cast<void>(stage.window.evaluate("globalThis.answer = 'pending'; webFront.cppFunction('scene.camera')(0.9, 0.5, " + distance
                                                    + ").then(() => { globalThis.answer = 'done'; }, () => { globalThis.answer = 'refused'; }); 'ok'"));
        };
        send("7");
        if (!waitFor(stage.window, "globalThis.answer", "done"))
            return "the command of the page did not settle as fulfilled";
        const auto camera = stage.controls.snapshot().first.camera;
        if (std::abs(camera.azimuth - 0.9) > 1e-6 || camera.distance != 7)
            return "the command of the page did not reach the engine";
        send("1e9");
        if (!waitFor(stage.window, "globalThis.answer", "refused") || stage.controls.snapshot().first.camera.distance != 7)
            return "a command out of range was not refused";
        if (!waitFor(stage.window, "String(document.querySelector('#native-scene [name=fullscreen]') !== null)", "true"))
            return "the page has no full screen button";
        return {};
    });
}

/// The button of the page puts the window in full screen and back, the engine still presenting.
int fullscreen() {
    return nativerender::runSceneStage({}, [](SceneStage& stage) -> std::string {
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page never received the telemetry of the engine";
        for (const bool wanted : {true, false}) {
            static_cast<void>(stage.window.evaluate("document.querySelector('#native-scene [name=fullscreen]').click(); 'ok'", 2s));
            if (!pumpUntil(stage.window, [&] {
                    return stage.window.isFullscreen() == wanted;
                }))
                return wanted ? "the button did not put the window in full screen" : "the button did not give the window its size back";
            const auto from = stage.engine.statistics().presented;
            if (!pumpUntil(stage.window, [&] {
                    return stage.engine.statistics().presented > from + 3;
                }))
                return "the engine stopped presenting: " + stage.engine.lastFailure();
        }
        return {};
    });
}

/// The page of the scene asks the window service: its window, a satellite of its own, and the scene that goes on beside both.
int satellite() {
    std::vector<std::string> closed;
    const auto               status = nativerender::runSceneStage({}, [&](SceneStage& stage) -> std::string {
        const auto watching = stage.app.subscribeWindowClosed([&](const std::string& page) {
            closed.push_back(page);
        });
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page never received the telemetry of the engine";
        std::string answer;
        const auto  ask = [&](const std::string& call) {
            static_cast<void>(stage.window.evaluate("globalThis.answer = ''; (async () => { const call = (name, ...values) => "
                                                    "webFront.cppFunction('webfront.services.window.' + name)(...values); try { answer = JSON.stringify(await "
                                                    + call + ") ?? 'void'; } catch (error) { answer = '!' + (error.code ?? error.message); } })(); 'ok'"));
            answer.clear();
            static_cast<void>(pumpUntil(stage.window, [&] {
                answer = stage.window.evaluate("globalThis.answer", 2s).value_or("");
                return !answer.empty();
            }));
            std::cout << call << " -> " << answer << '\n';
            return answer;
        };
        if (ask("(await call('placement'))[3] > 0") != "true")
            return "the page cannot read the placement of its window: " + answer;
        if (ask("call('setTitle', 'Scene of the page')") != "void" || ask("call('title')") != "\"Scene of the page\"")
            return "the page cannot set the title of its window: " + answer;
        static_cast<void>(stage.window.evaluate("globalThis.told = ''; globalThis.webfrontWindowEvents = (source, id) => { told = source + ':' + id; }; 'ok'"));
        if (ask("call('watchWindows')") != "void" || ask("call('openSatellite', '?panel=1', 'Panel', 360, 240, '')") != "void")
            return "the page cannot open a satellite: " + answer;
        const auto from = stage.engine.statistics().presented;
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.statistics().presented > from + 3;
            }))
            return "the engine stopped presenting beside the satellite: " + stage.engine.lastFailure();
        if (ask("call('closeWindow', '?panel=1')") != "true" || !waitFor(stage.window, "globalThis.told", "window:?panel=1"))
            return "the page is not told that its satellite closed: " + answer;
        // The scene ends first: the satellite goes with it.
        if (ask("call('openSatellite', '?panel=2', 'Panel', 360, 240, '')") != "void")
            return "the page cannot open another satellite: " + answer;
        stage.window.close();
        return stage.window.closed() && closed == std::vector<std::string>{"?panel=1", "?panel=2"} ? "" : "the satellite did not end with the scene";
    });
    return status;
}

/// The surface goes and another comes with frames in flight: the engine follows.
int loss() {
    return nativerender::runSceneStage({}, [](SceneStage& stage) -> std::string {
        const auto presented = [&](std::uint64_t more) {
            const auto from = stage.engine.statistics().presented;
            return pumpUntil(stage.window, [&] {
                return stage.engine.statistics().presented > from + more;
            });
        };
        if (!presented(5))
            return "no frame was presented: " + stage.engine.lastFailure();
        const auto lost = stage.window.surface().snapshot().generation;
        stage.window.native().dropTarget("the test destroyed the target");
        if (!pumpUntil(stage.window, [&] {
                const auto now = stage.window.surface().snapshot();
                return now.generation > lost && now.presentable();
            }))
            return "no new surface was made after the loss";
        return presented(5) ? std::string{} : "the frames did not resume: " + stage.engine.lastFailure();
    });
}

/// The window closes under an engine that draws: the stage says whether everything came back.
int close() {
    return nativerender::runSceneStage({}, [](SceneStage& stage) -> std::string {
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.statistics().presented > 5;
            }))
            return "no frame was presented: " + stage.engine.lastFailure();
        stage.window.close();
        if (!pumpUntil(stage.window, [&] {
                return stage.window.closed();
            }))
            return "the window did not close";
        return stage.window.surface().borrow() ? "a closed window still lends a surface" : "";
    });
}

/// Without a display or a device, a run that is skipped and never one that succeeds.
int absent() {
    const auto status = nativerender::runSceneStage({}, [](SceneStage&) -> std::string {
        return "a stage opened without a display";
    });
    if (status != 77)
        throw std::runtime_error("the stage ended with " + std::to_string(status));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    StageOptions           options;
    try {
        if (mode == "frame")
            return frame();
        if (mode == "scene")
            return drawn(options);
        if (mode == "scene-copy") {
            options.cpuCopy = true;
            return drawn(options);
        }
        if (mode == "hud") {
            options.mode = nativerender::Mode::staticHud;
            return drawn(options);
        }
        if (mode == "command")
            return command();
        if (mode == "fullscreen")
            return fullscreen();
        if (mode == "satellite")
            return satellite();
        if (mode == "loss")
            return loss();
        if (mode == "close")
            return close();
        if (mode == "absent")
            return absent();
        std::cerr << "usage: native_scene_stage <frame|scene|scene-copy|hud|command|fullscreen|satellite|loss|close|absent>\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
}
