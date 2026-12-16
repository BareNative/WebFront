// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: The Linux stage of the native rendering example in a real GTK 4 window: its Vulkan engine, its page and its window (#930).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes frame, command, scene, scene-copy, loss, close, no-vulkan, no-display, and over the scene (#931) input, static-hud,
// animated-hud, overlay-refused, overlay-fallback; exit 77 when the machine lacks what a mode proves. `input` injects X events and
// so runs only on a private X server

#include "../../examples/native-rendering/GtkWindow.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include <dlfcn.h>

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

/// An area of the window the page draws over, in logical units.
struct Area {
    double             left{0}, top{0}, right{0}, bottom{0};
    [[nodiscard]] bool contains(double x, double y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

/// The colour of a pixel of the scene as the window stores it: B, G, R, A of a little-endian word.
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

/// How many of the sampled pixels of `drawn` differ from what the reference ray tracer computes for `scene`, outside `covered`.
std::pair<int, int> mismatches(const gtk::Rendered& drawn, const boing::Scene& scene, const std::vector<Area>& covered) {
    int wrong = 0, total = 0;
    for (int y = 4; y < scene.height - 4; y += 13)
        for (int x = 4; x < scene.width - 4; x += 11) {
            if (std::ranges::any_of(covered, [&](const Area& area) {
                    return area.contains(x, y);
                }))
                continue;
            ++total;
            if (differ(drawn.at(x + 0.5, y + 0.5), reference(scene, x, y), 12))
                ++wrong;
        }
    return {wrong, total};
}

/// The picture shows the frames of the engine: paused, what GTK composited is compared with the reference of the same scene. A wrong
/// stride, modifier or channel order shows here, which a single colour would not.
std::string shownMatches(Stage& stage, const std::function<std::vector<Area>()>& covered = {}) {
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
            result = mismatches(*drawn, *scene, covered ? covered() : std::vector<Area>{});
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

// --- The page over the scene (#931) ------------------------------------------------------------------------------------------------

/// The rectangle of an element of the page, in logical units of the window, which the view fills in the overlay layout.
std::optional<Area> elementArea(gtk::Window& window, const std::string& selector) {
    const auto text = window.evaluate(
        "(() => { const e = document.querySelector('" + selector
        + "'); if (!e) return ''; const r = e.getBoundingClientRect(); return [r.left, r.top, r.right, r.bottom].join(' '); })()");
    if (!text || text->empty())
        return std::nullopt;
    Area               area;
    std::istringstream values{*text};
    values >> area.left >> area.top >> area.right >> area.bottom;
    return values ? std::optional{area} : std::nullopt;
}

/// The controls of the page and the moving mark, with the margin a translation covers.
std::vector<Area> hudAreas(gtk::Window& window) {
    std::vector<Area> areas;
    if (const auto box = elementArea(window, "#native-scene .box"))
        areas.push_back({box->left - 2, box->top - 2, box->right + 2, box->bottom + 2});
    if (const auto mark = elementArea(window, "#hud-mark"))
        areas.push_back({mark->left - 130, mark->top - 2, mark->right + 130, mark->bottom + 2});
    return areas;
}

/// The page's panel is translucent: over a paused scene, a point of it must be the blend of the panel's colour and the scene's,
/// which shows both that the alpha is kept and that the page is above the scene.
std::string translucentPanel(Stage& stage) {
    const auto box = elementArea(stage.window, "#native-scene .box");
    if (!box)
        return "the page has no panel";
    const auto scene = stage.engine.presentedScene();
    const auto drawn = stage.window.renderContent(std::chrono::seconds(2));
    if (!scene || !drawn)
        return "the window was not drawn";
    // Inside the padding of the panel, clear of its border, of its rounded corners and of any control.
    const int  x = static_cast<int>(box->left) + 6, y = static_cast<int>((box->top + box->bottom) / 2);
    const auto under = reference(*scene, x, y);
    const auto blend = [&](int shift, double panel) {
        return static_cast<std::uint32_t>(panel * 0.72 + static_cast<double>((under >> shift) & 0xFF) * 0.28 + 0.5) << shift;
    };
    const auto expected = blend(0, 22) | blend(8, 16) | blend(16, 14);  // rgba(14, 16, 22, .72), as B, G, R
    const auto found    = drawn->at(x + 0.5, y + 0.5);
    if (differ(found, expected, 14))
        return "the panel over the scene is " + std::to_string(found) + ", the blend is " + std::to_string(expected);
    return {};
}

/// The script of the page stops answering: the engine presents and the window shows meanwhile. The page is blocked for longer
/// than everything measured meanwhile can take (the waits below and two renderings of at most 2 s each, under 5.5 s), so that
/// a slow rendering on a loaded machine never outlives the block and leaves nothing to say.
std::string blockedScript(Stage& stage) {
    static_cast<void>(stage.controls.post(nativerender::SetPaused{false}));
    static_cast<void>(stage.window.evaluate("setTimeout(() => { const end = performance.now() + 6000; while (performance.now() < end) {} }, 0); 'ok'"));
    nativerender::gtkstage::pumpFor(stage.window, std::chrono::milliseconds(100));
    if (stage.window.evaluate("'awake'", std::chrono::milliseconds(200)))
        return "the script of the page was not blocked";
    const auto started   = std::chrono::steady_clock::now();
    const auto presented = stage.engine.presentedFrames();
    const auto shown     = stage.window.images()->shownFrames();
    const auto before    = stage.window.renderContent(std::chrono::seconds(2));
    nativerender::gtkstage::pumpFor(stage.window, std::chrono::milliseconds(600));
    const auto after    = stage.window.renderContent(std::chrono::seconds(2));
    const auto measured = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    if (!before || !after)
        return "the window was not rendered while the script of the page was blocked: " + (before ? after.error() : before.error());
    if (stage.window.evaluate("'awake'", std::chrono::milliseconds(100)))
        return "the script of the page was blocked for too short a time to say anything, after " + std::to_string(measured) + " ms of measures";
    const auto during = stage.engine.presentedFrames() - presented;
    const auto onTop  = stage.window.images()->shownFrames() - shown;
    std::cout << "page script blocked: " << during << " frames presented, " << onTop << " shown by GTK, over " << measured << " ms\n";
    if (during < 10 || onTop < 10)
        return "the scene stopped with the script of the page";
    if (before->pixels == after->pixels)
        return "the window did not change while the script of the page was blocked";
    if (!waitFor(stage.window, "'awake'", "awake"))
        return "the page never answered again";
    return {};
}

int hud(nativerender::Mode mode) {
    nativerender::gtkstage::Options options;
    options.mode = mode;
    return nativerender::runGtkWindow(options, [mode](Stage& stage) -> std::string {
        if (stage.session.selection().configuration.composition != gfx::Composition::overlay)
            return "the session is not an overlay";
        if (!waitFor(stage.window, telemetryArrived, "true"))
            return "the page of the example never received the telemetry of the engine";
        static_cast<void>(stage.controls.post(nativerender::SetPaused{true}));
        const auto covered = [&] {
            return hudAreas(stage.window);
        };
        if (auto why = shownMatches(stage, covered); !why.empty())
            return "under the page: " + why;
        if (auto why = translucentPanel(stage); !why.empty())
            return why;
        for (const auto& [width, height] : {
                 std::pair{ 760, 520},
                 std::pair{1000, 660}
        }) {
            stage.window.resize(width, height);
            if (!pumpUntil(stage.window, [&] {
                    return stage.window.pictureSize() == std::pair{width, height};
                }))
                return "the picture did not take the new size";
            if (auto why = shownMatches(stage, covered); !why.empty())
                return "after a resize under the page: " + why;
            if (auto why = translucentPanel(stage); !why.empty())
                return "after a resize: " + why;
        }
        // What a second of the running scene gives, with the page above it.
        static_cast<void>(stage.controls.post(nativerender::SetPaused{false}));
        nativerender::gtkstage::pumpFor(stage.window, std::chrono::milliseconds(300));
        const auto ticks = stage.window.evaluate("String(window.hudTicks || 0)");
        stage.window.recordFrameTimings(true);
        const auto presented = stage.engine.presentedFrames();
        nativerender::gtkstage::pumpFor(stage.window, std::chrono::seconds(1));
        const auto timed   = stage.window.frameTimings();
        const auto painted = timed.size();
        const auto frames  = stage.engine.presentedFrames() - presented;
        const auto after   = stage.window.evaluate("String(window.hudTicks || 0)");
        stage.window.recordFrameTimings(false);
        if (!ticks || !after)
            return "the page did not answer";
        const auto moved = std::stol(*after) - std::stol(*ticks);
        std::cout << toString(mode) << ": a second of the loop gave " << frames << " engine frames, " << painted << " frames painted by GTK, " << moved
                  << " animation frames of the page\n";
        std::vector<double> intervals;
        for (std::size_t i = 1; i < timed.size(); ++i)
            if (timed[i].presented > 0 && timed[i - 1].presented > 0)
                intervals.push_back(static_cast<double>(timed[i].presented - timed[i - 1].presented) / 1000.0);
        std::ranges::sort(intervals);
        if (!timed.empty())
            std::cout << "painted over " << (timed.back().painted - timed.front().painted) / 1000 << " ms, " << intervals.size()
                      << " intervals between GTK's presentation times (estimates on Wayland)"
                      << (intervals.empty() ? std::string{} : ", median " + std::to_string(intervals[intervals.size() / 2]) + " ms") << '\n';
        if (frames < 20)
            return "the scene barely moved under the page";
        if (mode == nativerender::Mode::animatedHud && moved < 10)
            return "the page did not animate";
        return blockedScript(stage);
    });
}

/// Real events of the X server (XTest), as a user's: only ever on a server of this test's own.
class Pointer {
    using Display = void*;
    void* x11     = dlopen("libX11.so.6", RTLD_NOW);
    void* xtest   = dlopen("libXtst.so.6", RTLD_NOW);
    template <typename Function>
    static Function symbol(void* module, const char* name) {
        const auto found = module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
        if (!found)
            throw std::runtime_error(std::string("XTest is unavailable: ") + name);
        return found;
    }
    int (*flush)(Display)                                                                         = symbol<decltype(flush)>(x11, "XFlush");
    unsigned long (*rootOf)(Display)                                                              = symbol<decltype(rootOf)>(x11, "XDefaultRootWindow");
    int (*translate)(Display, unsigned long, unsigned long, int, int, int*, int*, unsigned long*) = symbol<decltype(translate)>(x11, "XTranslateCoordinates");
    unsigned long (*createWindow)(Display, unsigned long, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long) =
        symbol<decltype(createWindow)>(x11, "XCreateSimpleWindow");
    int (*mapWindow)(Display, unsigned long)                    = symbol<decltype(mapWindow)>(x11, "XMapWindow");
    int (*destroyWindow)(Display, unsigned long)                = symbol<decltype(destroyWindow)>(x11, "XDestroyWindow");
    int (*setFocus)(Display, unsigned long, int, unsigned long) = symbol<decltype(setFocus)>(x11, "XSetInputFocus");
    unsigned char (*keycodeOf)(Display, unsigned long)          = symbol<decltype(keycodeOf)>(x11, "XKeysymToKeycode");
    int (*motion)(Display, int, int, int, unsigned long)        = symbol<decltype(motion)>(xtest, "XTestFakeMotionEvent");
    int (*button)(Display, unsigned, int, unsigned long)        = symbol<decltype(button)>(xtest, "XTestFakeButtonEvent");
    int (*key)(Display, unsigned, int, unsigned long)           = symbol<decltype(key)>(xtest, "XTestFakeKeyEvent");

public:
    gtk::Window&  window;
    Display       display{nullptr};
    unsigned long top{0};                  ///< The stage's own X window.
    unsigned long other{0};
    int           offsetX{0}, offsetY{0};  ///< Root position of the page's origin.

    explicit Pointer(gtk::Window& stage) : window(stage) {
        const char* isPrivate = std::getenv("WEBFRONT_TEST_PRIVATE_DISPLAY");
        if (!isPrivate || std::string_view(isPrivate) != "1")
            throw std::runtime_error("this mode injects X events: it runs only where WEBFRONT_TEST_PRIVATE_DISPLAY=1 says the display is its own");
        const auto open = symbol<Display (*)(const char*)>(x11, "XOpenDisplay");
        display         = open(nullptr);
        if (!display)
            throw std::runtime_error("no X display");
        const auto query = symbol<int (*)(Display, const char*, int*, int*, int*)>(x11, "XQueryExtension");
        if (int a = 0, b = 0, c = 0; query(display, "XWAYLAND", &a, &b, &c))
            throw std::runtime_error("this is the X server of a Wayland desktop: no event is injected into it");
    }
    Pointer(const Pointer&)            = delete;
    Pointer& operator=(const Pointer&) = delete;
    ~Pointer() {
        if (other)
            destroyWindow(display, other);
        symbol<int (*)(Display)>(x11, "XCloseDisplay")(display);
    }
    /// GTK and the web process see one event before the next is made.
    void settle(int milliseconds = 60) {
        flush(display);
        nativerender::gtkstage::pumpFor(window, std::chrono::milliseconds(milliseconds));
    }
    /// Learns where the page is on the root window from what the page says of a pointer move, and focuses the stage's window.
    std::string calibrate() {
        static_cast<void>(window.evaluate("window.seen = ''; addEventListener('mousemove', (e) => { window.seen = e.clientX + ' ' + e.clientY; }); 'ok'"));
        for (int attempt = 0; attempt < 20; ++attempt) {
            motion(display, 0, 500 + attempt % 2, 400, 0);
            settle(100);
            const auto seen = window.evaluate("window.seen");
            if (seen && !seen->empty()) {
                std::istringstream values{*seen};
                int                x = 0, y = 0;
                values >> x >> y;
                offsetX    = 500 + attempt % 2 - x;
                offsetY    = 400 - y;
                int childX = 0, childY = 0;
                translate(display, rootOf(display), rootOf(display), 500, 400, &childX, &childY, &top);
                setFocus(display, top, 1 /*RevertToPointerRoot*/, 0);
                settle();
                return top ? std::string{} : std::string{"no window under the pointer"};
            }
        }
        return "the page never saw the pointer";
    }
    void moveTo(double x, double y) {
        motion(display, 0, offsetX + static_cast<int>(x), offsetY + static_cast<int>(y), 0);
        settle();
    }
    void press(unsigned which, double x, double y) {
        moveTo(x, y);
        button(display, which, 1, 0);
        settle(30);
        button(display, which, 0, 0);
        settle();
    }
    void click(const Area& area) {
        press(1, (area.left + area.right) / 2, (area.top + area.bottom) / 2);
    }
    void tap(unsigned long keysym) {
        const auto code = keycodeOf(display, keysym);
        key(display, code, 1, 0);
        key(display, code, 0, 0);
        settle();
    }
    void type(std::string_view text) {
        for (const char letter : text)
            tap(static_cast<unsigned char>(letter));
    }
    /// Another window of the desktop takes the keyboard, then gives it back.
    void takeFocus() {
        if (!other) {
            other = createWindow(display, rootOf(display), 1150, 10, 60, 60, 0, 0, 0);
            mapWindow(display, other);
            settle(200);
        }
        setFocus(display, other, 1, 0);
        settle(200);
    }
    void giveFocusBack() {
        setFocus(display, top, 1, 0);
        settle(200);
    }
};

/// Click, typing, scroll and focus return with real events: the page receives them, over transparent areas too, and what concerns
/// the scene reaches the engine through the bridge.
int input() {
    nativerender::gtkstage::Options options;
    options.mode = nativerender::Mode::staticHud;
    return nativerender::runGtkWindow(options, [](Stage& stage) -> std::string {
        auto& window = stage.window;
        if (!waitFor(window, telemetryArrived, "true"))
            return "the page of the example never received the telemetry of the engine";
        Pointer pointer{window};
        if (auto why = pointer.calibrate(); !why.empty())
            return why;

        // A click on a control of the page: its command reaches the engine.
        const auto pause = elementArea(window, "#native-scene [name=paused]");
        if (!pause)
            return "no pause control";
        pointer.click(*pause);
        if (!pumpUntil(window, [&] {
                return stage.controls.snapshot().first.paused;
            }))
            return "a click on the pause control did not pause the engine";

        // Keys on the focused control: a click puts the slider somewhere, each arrow moves it by one. The load is what a frame
        // costs: the slider is bounded first, so that llvmpipe on the CI runners still finishes the frames in flight at the close
        // (at 35 passes and more one takes seconds, and the window cannot get its surface back in time).
        static constexpr std::uint32_t lightLoad = 7;  // from 8 the scene also turns the ball into glass
        static_cast<void>(window.evaluate("document.querySelector('#native-scene [name=load]').max = '" + std::to_string(lightLoad) + "'"));
        const auto load = elementArea(window, "#native-scene [name=load]");
        if (!load)
            return "no load control";
        pointer.click(*load);
        if (!pumpUntil(window, [&] {
                return stage.controls.snapshot().first.load > 1;
            }))
            return "a click on the slider did not reach the engine";
        const auto before = stage.controls.snapshot().first.load;
        for (int press = 0; press < 3; ++press)
            pointer.tap(0xff53);  // XK_Right
        if (!pumpUntil(window, [&] {
                return stage.controls.snapshot().first.load == before + 3;
            }))
            return "three arrow keys moved the load from " + std::to_string(before) + " to " + std::to_string(stage.controls.snapshot().first.load);
        if (const auto reached = stage.controls.snapshot().first.load; reached > lightLoad)
            return "the test left the scene at a load of " + std::to_string(reached) + ", too heavy for a software driver to close";

        // Typing and scrolling, in elements the test adds beside the page's own controls.
        static_cast<void>(window.evaluate(R"js((() => {
            const root = document.getElementById('native-scene');
            const field = root.appendChild(document.createElement('input'));
            field.id = 'typed';
            field.style.cssText = 'position:fixed;left:600px;top:40px;width:200px;pointer-events:auto';
            const list = root.appendChild(document.createElement('div'));
            list.id = 'scrolled';
            list.style.cssText = 'position:fixed;left:600px;top:120px;width:200px;height:100px;overflow:auto;pointer-events:auto;background:#123';
            list.innerHTML = '<div style="height:1000px">scroll</div>';
            window.focusEvents = [];
            addEventListener('blur', () => focusEvents.push('blur'));
            addEventListener('focus', () => focusEvents.push('focus'));
            addEventListener('mousedown', (e) => { window.hit = e.target.id || e.target.tagName; });
            return 'ok';
        })())js"));
        const auto field = elementArea(window, "#typed");
        const auto list  = elementArea(window, "#scrolled");
        if (!field || !list)
            return "the elements of the test were not added";
        pointer.click(*field);
        pointer.type("abc");
        if (!waitFor(window, "document.getElementById('typed').value", "abc"))
            return "what was typed did not arrive in the field of the page";
        pointer.press(5, list->left + 50, list->top + 50);  // the wheel, down
        pointer.press(5, list->left + 50, list->top + 50);
        if (!waitFor(window, "String(document.getElementById('scrolled').scrollTop > 0)", "true"))
            return "the wheel did not scroll the list of the page";

        // The focus goes to another window of the desktop, and comes back to the same field.
        pointer.click(*field);
        pointer.takeFocus();
        if (!waitFor(window, "String(focusEvents.includes('blur'))", "true"))
            return "the page was not told it lost the focus";
        pointer.type("zz");
        if (!waitFor(window, "document.getElementById('typed').value", "abc"))
            return "keys reached the page without the focus";
        pointer.giveFocusBack();
        if (!waitFor(window, "String(focusEvents.includes('focus'))", "true"))
            return "the page was not told it had the focus again";
        pointer.type("d");
        if (!waitFor(window, "document.getElementById('typed').value", "abcd"))
            return "the field did not get the keyboard back with the window";

        // A transparent area is the page's too: the scene under it receives nothing, and the field loses its focus.
        pointer.press(1, 900, 500);
        if (!waitFor(window, "String(window.hit === 'HTML' || window.hit === 'BODY' || window.hit === 'native-scene')", "true"))
            return "a click on a transparent area did not reach the page";
        if (!waitFor(window, "String(document.activeElement.id !== 'typed')", "true"))
            return "the field kept the focus after a click elsewhere";
        return {};
    });
}

/// A display on which the page would hide the scene (a probe page that is opaque stands for it) is refused, and gets the panel
/// only when that was asked for.
int overlayRefused(bool fallback) {
    nativerender::gtkstage::Options options;
    options.mode          = nativerender::Mode::staticHud;
    options.panelFallback = fallback;
    options.probePage     = "<!doctype html><html style='background:#000'><body style='background:#000'></body></html>";
    bool refused          = false;
    options.refused       = [&](const std::string&) {
        refused = true;
    };
    bool       drove = false;
    const auto code  = nativerender::runGtkWindow(options, [&](Stage& stage) -> std::string {
        drove = true;
        if (stage.session.selection().configuration.composition != gfx::Composition::adjacentViewport)
            return "the fallback is not the panel";
        if (!pumpUntil(stage.window, [&] {
                return stage.engine.presentedFrames() > 10;
            }))
            return "no frame was presented beside the panel";
        return {};
    });
    if (code == 77 && !refused)
        return 77;  // the stage never reached the proof: no Vulkan device or no display
    if (fallback)
        return code == 0 && drove && refused ? 0 : (code == 77 ? 77 : 1);
    if (code != 77 || drove) {
        std::cerr << "an opaque page was accepted over the scene, or the refusal was not strict: " << code << '\n';
        return 1;
    }
    return 0;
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
        if (mode == "input")
            return input();
        if (mode == "static-hud")
            return hud(nativerender::Mode::staticHud);
        if (mode == "animated-hud")
            return hud(nativerender::Mode::animatedHud);
        if (mode == "overlay-refused")
            return overlayRefused(false);
        if (mode == "overlay-fallback")
            return overlayRefused(true);
        if (mode == "no-vulkan" || mode == "no-display") {
            // The setup of the CTest case removes the Vulkan driver or the display: the stage says why and ends as skipped.
            if (const auto code = nativerender::runGtkWindow({.seconds = 1}); code != 77) {
                std::cerr << "the stage did not report the missing backend: " << code << '\n';
                return 1;
            }
            return 0;
        }
        std::cerr << "usage: webkitgtk_native_rendering frame|command|scene|scene-copy|loss|close|no-vulkan|no-display|input|static-hud|"
                     "animated-hud|overlay-refused|overlay-fallback\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
