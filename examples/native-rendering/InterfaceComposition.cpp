// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: The Boing Ball and a web interface in one GPU frame: a windowless CEF view lends its images, an X11 window shows both.
// Thread: ui-loop | Alloc: unrestricted
// LLM: docs/NATIVE_RENDERING_EXAMPLE.md; Linux, CEF and Vulkan; exit 77 is "this machine cannot", with the reason

#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>

// After CEF's headers: Xlib.h, which the engine includes, defines names they use.
#include "ChildProcesses.hpp"
#include "InterfaceMeasure.hpp"
#include "Presenter.hpp"
#include "VulkanInterfaceEngine.hpp"
#include "X11InputMethod.hpp"
#include "X11Typist.hpp"
#include <webfront/components/graphics/NativeInput.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace {
using namespace std::chrono_literals;
using namespace nativerender;
namespace graphics = webfront::graphics;

// The example serves the page and mounts its own view: the application's frontend is never opened.
using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

// A transparent page: an opaque block, a half-transparent one, and nothing elsewhere. The checks below read these places.
constexpr const char* page = R"html(<!DOCTYPE html><html><head><style>
html,body{margin:0;background:transparent;overflow:hidden;font:16px sans-serif;color:#000}
.block{position:absolute;left:24px;width:160px;height:72px;line-height:72px;text-align:center}
#solid{top:24px;background:#10c080}
#veil{top:112px;background:rgba(255,255,255,0.5)}
#spinner{position:absolute;left:24px;top:200px;width:40px;height:40px;background:#f0a020;animation:turn 1s linear infinite}
@keyframes turn{to{transform:rotate(1turn)}}
#list{position:absolute;left:24px;top:260px;width:160px;height:28px}
</style></head><body><div id="solid" class="block">interface</div><div id="veil" class="block">half</div>
<select id="list"><option>one</option><option>two</option><option>three</option></select>
<input id="field" style="position:absolute;left:24px;top:310px;width:220px"><input id="other" style="position:absolute;left:24px;top:350px;width:220px">
<script src="WebFront.js"></script><script>
if (location.hash === '#animated') document.body.insertAdjacentHTML('beforeend', '<div id="spinner"></div>');
window.ui = { focus: id => document.getElementById(id).focus(), block: ms => { webFront.cppFunction('ui.blocking')(); setTimeout(() => { const end = Date.now() + Number(ms); while (Date.now() < end) {} }, 50); } };
let pressed = 0;
addEventListener('keydown', () => { document.getElementById('solid').style.background = ++pressed % 2 ? '#c04010' : '#10c080'; });
for (const id of ['field', 'other']) {
    const input = document.getElementById(id);
    input.addEventListener('focus', () => { const box = input.getBoundingClientRect(); webFront.cppFunction('ui.field')(id, box.left, box.top, box.height); });
    input.addEventListener('input', () => webFront.cppFunction('ui.typed')(id, input.value));
}
webFront.ready.then(() => webFront.cppFunction('ui.ready')());
</script></body></html>)html";

struct Options {
    double      seconds{4};
    bool        cpu{false};
    std::string expectRefusal{};  ///< The words of the cause a refusal of the shared images must hold, or the run proves nothing (77).
    std::string supported{};      ///< Words of the name of a device on which shared images must work: their absence is then a failure.
    bool        fallback{false};
    bool        block{false};
    bool        animated{false};
    bool        resize{false};
    bool        popup{false};
    bool        loseDevice{false};      ///< The engine's device answers that it is lost: another takes over.
    bool        killGpuProcess{false};  ///< CEF's GPU process is killed while it lends images.
    std::string measure{};              ///< A directory: the run is recorded there instead of checked.
    bool        engineOnly{false};
    bool        inputs{false};          ///< While measuring, a key every quarter of a second.
    bool        ime{false};             ///< Type into the page for `seconds`: the window's keys go through the X input method.
    bool        imeInject{false};       ///< Check the page's side of a composition with events given to the view, no input method.
    std::string imeCheck{};             ///< `table` or `compose`: type real keys through the system's input method, and check them.
    double      scale{1};               ///< The scale of the display the window pretends to be on.
    int         width{960};
    int         height{540};
    std::string device;
    std::string capture;
};

constexpr int unavailable = 77;

struct Loop {
    std::mutex                                     mutex;
    std::condition_variable                        woken;
    bool                                           due{true};
    std::optional<webfront::cef::OffscreenRuntime> runtime;
    std::function<void()>                          turn{};  ///< What the host does each time round: its window's events.

    void wake() {
        {
            const std::scoped_lock lock{mutex};
            due = true;
        }
        woken.notify_all();
    }
    /// Turns the loop until `done` or `timeout`: CEF's work and the calls posted to this thread.
    template <typename Predicate>
    bool until(Predicate done, std::chrono::milliseconds timeout) {
        const auto limit = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < limit) {
            const auto sleep = runtime->pump();
            if (turn)
                turn();
            if (done())
                return true;
            std::unique_lock lock{mutex};
            woken.wait_for(lock, sleep, [&] {
                return due;
            });
            due = false;
        }
        return done();
    }
    void run(std::chrono::milliseconds duration) {
        static_cast<void>(until(
            [] {
                return false;
            },
            duration));
    }
};

/// The window of the example. Xlib is asked from this thread only; the engine has a connection of its own.
struct Window {
    ::Display* display{nullptr};
    ::Window   handle{0};
    ::Atom     closing{0};  ///< The window manager asks the window to close.

    bool open(int width, int height) {
        display = XOpenDisplay(nullptr);
        if (!display)
            return false;
        handle = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height), 0, 0, 0);
        XSelectInput(display, handle, KeyPressMask | KeyReleaseMask | FocusChangeMask);
        closing = XInternAtom(display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display, handle, &closing, 1);
        XStoreName(display, handle, "WebFront - scene and interface");
        XMapWindow(display, handle);
        XSync(display, False);
        return true;
    }
    ~Window() {
        if (display) {
            if (handle)
                XDestroyWindow(display, handle);
            XCloseDisplay(display);
        }
    }
};

/// Compares the last composed frame with what source-over of a premultiplied interface must give at three places.
bool checkCapture(const ComposedCapture& capture) {
    if (capture.composed.empty() || capture.width < 200 || capture.height < 200) {
        std::cerr << "no composed frame was captured\n";
        return false;
    }
    const auto at = [&](const std::vector<std::uint32_t>& pixels, std::uint32_t x, std::uint32_t y) {
        return pixels[std::size_t{y} * capture.width + x];
    };
    const auto near = [](std::uint32_t a, std::uint32_t b) {
        for (int shift = 0; shift < 24; shift += 8)
            if (std::abs(static_cast<int>((a >> shift) & 0xff) - static_cast<int>((b >> shift) & 0xff)) > 3)
                return false;
        return true;
    };
    bool       good  = true;
    const auto check = [&](bool value, const char* what, std::uint32_t got) {
        if (!value) {
            std::fprintf(stderr, "capture: %s (got %08x)\n", what, got);
            good = false;
        }
    };
    // B, G, R, A in memory: 0xAARRGGBB as a little-endian word.
    check(near(at(capture.composed, 32, 32), 0xff10c080), "the opaque block of the page does not cover the scene", at(capture.composed, 32, 32));
    const auto under = at(capture.scene, 32, 120);
    const auto half  = 0xff000000U | (((under & 0xfefefe) >> 1) + 0x808080);
    check(near(at(capture.composed, 32, 120), half), "the half-transparent block is not mixed with the scene", at(capture.composed, 32, 120));
    const auto x = capture.width - 40, y = capture.height - 40;
    check(near(at(capture.composed, x, y), at(capture.scene, x, y)), "the scene does not show through the transparent page", at(capture.composed, x, y));
    return good;
}

bool writePpm(const std::string& path, const ComposedCapture& capture) {
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << capture.width << ' ' << capture.height << "\n255\n";
    for (const auto pixel : capture.composed) {
        const char colour[3]{static_cast<char>(pixel >> 16), static_cast<char>(pixel >> 8), static_cast<char>(pixel)};
        file.write(colour, 3);
    }
    return static_cast<bool>(file);
}

/// Types into the page through the input method of the system and checks what arrives, and where its candidates appear. The input
/// method is the one the environment runs: `table` expects IBus with the Cangjie 5 table, `compose` a layout with dead keys.
template <typename Container, typename Field, typename Typed, typename Value>
int checkInputMethod(Loop&                     loop,
                     Container&                container,
                     const graphics::Geometry& geometry,
                     const Options&            options,
                     ::Window                  window,
                     const Field&              field,
                     const Typed&              typed,
                     const Value&              value) {
    nativerendering::X11Typist typist{window};
    int                        status = 0;
    const auto                 expect = [&](bool good, const std::string& what) {
        std::printf("%s: %s\n", good ? "seen" : "FAILED", what.c_str());
        if (!good) {
            std::printf("    the page has: %s\n", value().c_str());
            status = 1;
        }
    };
    const auto type = [&](std::initializer_list<KeySym> symbols) {
        for (const auto symbol : symbols) {
            if (!typist.press(symbol))
                expect(false, "no key of the layout gives symbol " + std::to_string(symbol));
            loop.run(80ms);  // a typist's pace: the input method answers each key through its own process
        }
    };
    typist.focus(true);
    loop.run(500ms);
    if (options.imeCheck == "compose") {
        type({XK_dead_acute, XK_e});
        expect(typed("field", "\u00e9"), "a dead acute then e gives one e acute");
        type({XK_dead_circumflex, XK_o, XK_t});
        expect(typed("field", "\u00e9\u00f4t"), "a dead circumflex then o, then a plain key");
        return status;
    }
    // Cangjie 5: `a` is U+65E5, `ab` U+660E, the first candidate of each, taken with the space bar.
    std::vector<nativerendering::X11Typist::Box> candidates;
    const auto                                   shown = [&](bool wanted) {
        return loop.until(
            [&] {
                candidates = typist.popups();
                return candidates.empty() != wanted;
            },
            5s);
    };
    const auto near = [&](const std::string& what) {
        const auto caret = container.caret();
        expect(caret.has_value(), "the page reports its caret");
        if (!caret || candidates.empty())
            return;
        const auto  spot = graphics::candidateSpot(*caret, geometry.scale);
        const auto& box  = candidates.front();
        const int   left = std::abs(box.x - spot.x), below = box.y - spot.y;
        std::printf("candidates %d x %d at (%d, %d), spot (%d, %d), scale %.1f\n", box.width, box.height, box.x, box.y, spot.x, spot.y, geometry.scale);
        expect(left <= 40 && below >= -4 && below <= 60, what);
    };
    type({XK_a});
    expect(shown(true), "the input method shows its candidates");
    near("they are under the caret from the first key");
    type({XK_b});
    loop.run(300ms);
    expect(shown(true), "they stay at the second key");
    near("they are under the caret after the second key");
    expect(typed("field", "\u660e"), "the page shows the text being composed");
    type({XK_space});
    expect(shown(false), "the candidates go once the choice is made");
    loop.run(300ms);
    expect(typed("field", "\u660e"), "the chosen character reaches the field whole");

    type({XK_a, XK_b});
    field("other");
    loop.run(500ms);
    type({XK_a, XK_space});
    expect(typed("other", "\u65e5"), "another field starts from nothing: what was being composed is dropped");

    type({XK_a, XK_b});
    typist.focus(false);
    loop.run(500ms);
    typist.focus(true);
    loop.run(500ms);
    type({XK_a, XK_space});
    expect(typed("other", "\u65e5\u65e5"), "a window that lost the keyboard starts from nothing too");

    type({XK_a, XK_b, XK_BackSpace, XK_BackSpace});
    loop.run(300ms);
    expect(typed("other", "\u65e5\u65e5"), "a composition erased key by key leaves nothing");
    type({XK_a, XK_b});  // the run then closes the view while composing
    return status;
}

/// How many GPUs the kernel gives to render with.
std::size_t renderNodes() {
    std::size_t     count = 0;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator{"/dev/dri", error})
        if (entry.path().filename().string().starts_with("renderD"))
            ++count;
    return count;
}

int run(const Options& options) {
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-interface-" + std::to_string(::getpid()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto root = folder.path / "page";
    std::filesystem::create_directories(root);
    std::ofstream(root / "index.html") << page;

    Window window;
    if (!window.open(options.width, options.height)) {
        std::cerr << "unavailable: no X11 display\n";
        return unavailable;
    }
    ::Display* rendering = XOpenDisplay(nullptr);
    struct Closing {
        ::Display* display;
        ~Closing() {
            if (display)
                XCloseDisplay(display);
        }
    } closing{rendering};
    std::unique_ptr<VulkanInterfaceEngine> engine;
    std::string                            deviceName;
    /// An engine on a device of its own; empty when done, else why not.
    const auto openEngine = [&]() -> std::string {
        auto device = std::make_shared<VulkanInterfaceDevice>();
        if (auto why = device->open(rendering, window.handle, options.device); !why.empty())
            return why;
        auto made = std::make_unique<VulkanInterfaceEngine>(device);
        if (auto why = made->prepare(); !why.empty())
            return why;
        std::cout << "Vulkan device: " << device->name << '\n';
        deviceName = device->name;
        engine     = std::move(made);
        return {};
    };
    if (const auto why = openEngine(); !why.empty()) {
        std::cerr << "unavailable: " << why << '\n';
        return unavailable;
    }

    App                    app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
    const auto             proofs = app.viewProofs();
    std::mutex             mutex;
    std::optional<App::UI> browser;
    int                    connections{0};  // of the page: a view that was kept connects once
    std::atomic<bool>      blocking{false};
    Loop                   loop;
    app.cppFunction("ui.ready", [&](App::UI ui) {
        const std::scoped_lock lock{mutex};
        browser = ui;
        ++connections;
        loop.wake();
    });
    std::string           focused;  // the field of the page that has the focus, and what each holds
    std::string           typedField, typedValue;
    bool                  fieldChanged{false};
    graphics::LogicalRect fieldBox{};
    app.cppFunction("ui.field", [&](std::string id, double left, double top, double height) {
        {
            const std::scoped_lock lock{mutex};
            focused      = std::move(id);
            fieldBox     = {left, top, 1, height};
            fieldChanged = true;
        }
        loop.wake();
    });
    app.cppFunction("ui.typed", [&](std::string id, std::string value) {
        {
            const std::scoped_lock lock{mutex};
            typedField = std::move(id);
            typedValue = std::move(value);
        }
        loop.wake();
    });
    app.cppFunction("ui.blocking", [&] {
        blocking = true;
        loop.wake();
    });
    std::thread server([&app] {
        app.run();
    });
    struct Stop {
        App&         app;
        std::thread& server;
        ~Stop() {
            app.stop();
            server.join();
        }
    } stop{app, server};

    loop.runtime.emplace(webfront::cef::OffscreenSettings{.wake =
                                                              [&loop] {
                                                                  loop.wake();
                                                              },
                                                          .profile     = folder.path / "profile",
                                                          .accelerated = !options.cpu});
    const std::string origin = "http://127.0.0.1:" + std::string(app.port());
    const std::string url    = origin + "/index.html" + (options.animated ? "#animated" : "");

    /// One view and its session, by the composition asked for.
    struct View {
        graphics::UiTextureExchange                        exchange;
        std::shared_ptr<webfront::cef::OffscreenContainer> container;
        std::optional<graphics::Session>                   session;
    };
    const auto show = [&](graphics::Composition composition) -> std::optional<View> {
        graphics::UiTextureExchange exchange{
            engine->textures(),
            {.composition = composition, .framesInFlight = 1}
        };
        auto container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin + "/", {}});
        auto session   = graphics::Session::attach(
            loop.runtime->executor(),
            container,
            {.capabilities = {.preferred = {composition, graphics::Presentation::nativeTarget, graphics::InputRouting::page}}, .url = url, .proofs = proofs});
        if (!session) {
            std::cerr << "unavailable: " << session.error().message << '\n';
            return std::nullopt;
        }
        return View{std::move(exchange), std::move(container), std::move(*session)};
    };

    auto               composition = options.cpu ? graphics::Composition::uiTextureUpload : graphics::Composition::uiTexture;
    auto               view        = show(composition);
    graphics::Geometry geometry;
    geometry.bounds  = {0, 0, static_cast<double>(options.width), static_cast<double>(options.height)};
    geometry.scale   = options.scale;
    geometry.visible = true;
    const auto lend  = [&](View& shown) {
        engine->compose(shown.exchange);
        return shown.container
            ->hostSurface({.kind = graphics::SurfaceKind::x11Window, .handle = reinterpret_cast<void*>(window.handle), .release = [] { }, .geometry = geometry})
            .has_value();
    };
    if (view && !lend(*view)) {
        std::cerr << "the host refused its surface\n";
        return 1;
    }

    // Ready: the page spoke, and either its first image is there or the view said why there will be none.
    // Shared images are provisional until the test image went through this engine (ADR-031, section 11.6): the proof runs
    // beside the interface's own view, so the page loads meanwhile. A refusal ends the interface's view with its cause.
    const auto proved = [](View& shown) {
        const auto state = shown.container->sharedImagesProof();
        return state == graphics::UiProofState::confirmed || state == graphics::UiProofState::notNeeded;
    };
    const auto ready = [&](View& shown) {
        static_cast<void>(loop.until(
            [&] {
                const std::scoped_lock lock{mutex};
                return !shown.container->failure().empty() || (browser && shown.exchange.statistics().copies > 0 && proved(shown));
            },
            10s));
        const std::scoped_lock lock{mutex};
        return browser.has_value() && shown.container->failure().empty() && shown.exchange.statistics().copies > 0 && proved(shown);
    };
    // 77 says that this machine cannot do what was asked: shared images only. A CPU path that fails is a failure.
    if (!view || !ready(*view)) {
        const auto why = !view                                ? std::string("the view cannot be attached")
                         : view->container->failure().empty() ? std::string("the page gave no image or did not connect")
                                                              : view->container->failure();
        if (composition != graphics::Composition::uiTexture) {
            std::cerr << "the interface failed: " << why << '\n';
            return 1;
        }
        std::cerr << "accelerated painting is unavailable: " << why << '\n';
        // On a machine with two GPUs the browser may have taken the other one: that refusal is no regression. With one, the same
        // words can only mean that this device no longer takes the browser's images.
        const bool anotherGpu = why.contains("another GPU") && renderNodes() > 1;
        if (!options.supported.empty() && deviceName.contains(options.supported) && !anotherGpu) {
            std::cerr << "it is supported on " << deviceName << ": this is a failure\n";
            return 1;
        }
        if (!options.fallback || !why.contains(options.expectRefusal))
            return unavailable;
        // The application lists the CPU path: it asks for it by name, nothing changes path by itself (ADR-031).
        std::cerr << "falling back to uploaded pixels, as asked\n";
        engine->compose(std::nullopt);
        view.reset();  // the session detaches and the view closes
        {
            const std::scoped_lock lock{mutex};
            browser.reset();
        }
        composition = graphics::Composition::uiTextureUpload;
        view        = show(composition);
        if (!view || !lend(*view) || !ready(*view)) {
            std::cerr << "the CPU path is unavailable too\n";
            return 1;
        }
    }
    if (composition == graphics::Composition::uiTexture && !options.expectRefusal.empty()) {
        std::cerr << "NOT VERIFIED: this device takes the shared images, nothing was refused\n";
        return unavailable;
    }
    if (composition == graphics::Composition::uiTexture)
        std::cout << "test image of four colours: imported by this device and read back\n";
    std::cout << "interface: " << (composition == graphics::Composition::uiTexture ? "shared GPU images" : "pixels painted in memory, uploaded") << '\n';

    Controls           controls{Settings{.load = 1}};
    Presenter::Options presenting;
    presenting.width         = 0;  // that of the surface
    presenting.height        = 0;
    presenting.maxInFlight   = 1;
    presenting.frameInterval = 16667us;
    interfacemeasure::Recorder recorder;
    recorder.publishedImage = [&view] {
        const auto latest = view->exchange.acquire();
        return latest ? latest->id().number : std::uint64_t{0};
    };
    recorder.shownImage = [&engine] {
        return engine->shownImage();
    };
    recorder.drawnAt = [&engine] {
        return engine->drawnAt();
    };
    recorder.presented = [&engine] {
        return engine->presented();
    };
    if (!options.measure.empty())
        presenting.observe = [&recorder](const FrameEvent& event) {
            recorder.observe(event);
        };
    if (options.engineOnly)
        engine->compose(std::nullopt);  // the view stays, nothing of it is composed
    std::optional<Presenter> presenter;
    const auto               present = [&] {
        engine->keepCaptures(options.measure.empty());  // reading frames back is no part of what is measured
        presenter.emplace(view->session->surface(), *engine, controls, presenting);
        presenter->start();
    };
    present();
    // The engine lost its device: all that was made with it goes, and another engine takes its place. The window, the view, its page and
    // their connection stay. The exchange asks the page for a new image, and shared images are proved again on the new device.
    int        recoveries = 0;
    const auto recover    = [&] {
        if (++recoveries > 3)
            throw std::runtime_error("the device is lost again and again");
        presenter.reset();
        engine.reset();  // its swapchain, before the window is given to another
        if (const auto why = openEngine(); !why.empty())
            throw std::runtime_error("the device was lost, and no other can be opened: " + why);
        view->exchange.replaceFactory(engine->textures());
        if (!options.engineOnly)
            engine->compose(view->exchange);
        present();
    };
    // The window's size is the view's and the frames': the presenter takes it from the surface's geometry.
    loop.turn = [&] {
        if (engine->deviceLost())
            recover();
        XWindowAttributes now{};
        if (XGetWindowAttributes(window.display, window.handle, &now) == 0 || now.width <= 0 || now.height <= 0)
            return;
        if (now.width == static_cast<int>(geometry.bounds.width) && now.height == static_cast<int>(geometry.bounds.height))
            return;
        geometry.bounds.width  = now.width;
        geometry.bounds.height = now.height;
        view->container->hostGeometry(geometry);
    };
    loop.run(500ms);  // the first paints of a page follow one another

    if (options.ime || options.imeInject || !options.imeCheck.empty()) {
        int status = 0;
        view->container->focus(true);
        const auto field = [&](const std::string& id) {
            std::optional<App::UI> target;
            {
                const std::scoped_lock lock{mutex};
                target = browser;
            }
            target->jsFunction("ui.focus")(id);  // fire and forget: its focus event answers
        };
        const auto typed = [&](const std::string& id, const std::string& value) {
            return loop.until(
                [&] {
                    const std::scoped_lock lock{mutex};
                    return typedField == id && typedValue == value;
                },
                3s);
        };
        const auto value = [&] {
            const std::scoped_lock lock{mutex};
            return typedField + " = " + typedValue;
        };
        if (options.imeInject) {
            // Events given to the view, not an input method: what the page does with a composition, and where its candidates go.
            field("field");
            loop.run(300ms);
            view->container->compose("かん");
            loop.run(300ms);
            const auto caret = view->container->caret();
            if (!caret) {
                std::cerr << "no caret was reported for the composition\n";
                status = 1;
            } else {
                const auto spot = graphics::candidateSpot(*caret, geometry.scale);
                std::printf("candidates at (%d, %d) for a caret at (%.1f, %.1f), scale %.1f\n", spot.x, spot.y, caret->x, caret->y, geometry.scale);
                if (spot.x < 24 || spot.y < 310 || spot.y > 360) {
                    std::cerr << "the candidates would not appear near the field\n";
                    status = 1;
                }
            }
            view->container->commit("漢字");
            if (!typed("field", "漢字")) {
                std::cerr << "the committed text did not arrive whole in the field\n";
                status = 1;
            }
            view->container->compose("あ");  // abandoned by a loss of focus
            loop.run(200ms);
            view->container->focus(false);
            view->container->focus(true);
            loop.run(300ms);
            view->container->commit("!");
            if (!typed("field", "漢字!")) {
                std::cerr << "a composition survived the loss of focus\n";
                status = 1;
            }
            std::printf("input method: injected events only (no real input method)\n");
        } else {
            nativerendering::X11InputMethod method;
            const bool                      real = method.open(window.display, window.handle);
            std::printf("input method: %s\n", real ? "a real one answered" : "none answered: plain keys only");
            method.composed = [&view](const std::string& text) {
                if (text.empty())
                    view->container->cancelComposition();
                else
                    view->container->compose(text);
            };
            method.focus(true);
            // The page knows its caret while it draws a composition; before the first one, the candidates go under the field.
            std::optional<graphics::LogicalRect> caret;
            bool                                 open = true;
            loop.turn                                 = [&, follow = loop.turn] {
                follow();
                while (XPending(window.display) > 0) {
                    XEvent event;
                    XNextEvent(window.display, &event);
                    if (method.filter(event))
                        continue;
                    if (event.type == ClientMessage && static_cast<::Atom>(event.xclient.data.l[0]) == window.closing) {
                        open = false;
                    } else if (event.type == FocusIn || event.type == FocusOut) {
                        const bool gained = event.type == FocusIn;
                        method.focus(gained);
                        view->container->focus(gained);
                    } else if (event.type == KeyPress || event.type == KeyRelease) {
                        const bool down = event.type == KeyPress;
                        const auto key  = down ? method.lookup(event.xkey) : nativerendering::X11InputMethod::release(event.xkey);
                        if (key.kind == nativerendering::XimKey::Kind::text) {
                            view->container->commit(key.text);
                        } else if (key.kind == nativerendering::XimKey::Kind::key) {
                            const bool     ascii     = key.text.size() == 1 && static_cast<unsigned char>(key.text[0]) >= 0x20
                                                       && static_cast<unsigned char>(key.text[0]) < 0x7f;
                            const char32_t character = ascii ? static_cast<char32_t>(static_cast<unsigned char>(key.text[0])) : U'\0';
                            if (down && !ascii && key.text.size() > 0 && static_cast<unsigned char>(key.text[0]) >= 0x80) {
                                view->container->commit(key.text);  // a character beyond ASCII: typed as text
                                continue;
                            }
                            // The key, not what Shift made of it: the symbol of its first level gives the virtual key.
                            const KeySym base = XLookupKeysym(&event.xkey, 0) != NoSymbol ? XLookupKeysym(&event.xkey, 0) : key.symbol;
                            int          code = 0;
                            if (base >= XK_a && base <= XK_z)
                                code = static_cast<int>(base - XK_a + 'A');
                            else if (base >= XK_A && base <= XK_Z)
                                code = static_cast<int>(base);
                            else if (base >= XK_0 && base <= XK_9)
                                code = static_cast<int>(base);
                            else if (base == XK_BackSpace)
                                code = 0x08;
                            else if (base == XK_Tab)
                                code = 0x09;
                            else if (base == XK_Return)
                                code = 0x0d;
                            else if (base == XK_Escape)
                                code = 0x1b;
                            else if (base == XK_space)
                                code = 0x20;
                            else if (base == XK_Left)
                                code = 0x25;
                            else if (base == XK_Up)
                                code = 0x26;
                            else if (base == XK_Right)
                                code = 0x27;
                            else if (base == XK_Down)
                                code = 0x28;
                            else if (base == XK_Home)
                                code = 0x24;
                            else if (base == XK_End)
                                code = 0x23;
                            else if (base == XK_Delete)
                                code = 0x2e;
                            else if (base < 0x80)  // punctuation: the virtual key of the US layout's key that types it
                                switch (base) {
                                    case ';':
                                        code = 0xba;
                                        break;
                                    case '=':
                                        code = 0xbb;
                                        break;
                                    case ',':
                                        code = 0xbc;
                                        break;
                                    case '-':
                                        code = 0xbd;
                                        break;
                                    case '.':
                                        code = 0xbe;
                                        break;
                                    case '/':
                                        code = 0xbf;
                                        break;
                                    case '`':
                                        code = 0xc0;
                                        break;
                                    case '[':
                                        code = 0xdb;
                                        break;
                                    case '\\':
                                        code = 0xdc;
                                        break;
                                    case ']':
                                        code = 0xdd;
                                        break;
                                    case '\'':
                                        code = 0xde;
                                        break;
                                    default:
                                        break;
                                }
                            const unsigned                    held = event.xkey.state;
                            const webfront::cef::KeyModifiers modifiers{.shift   = (held & ShiftMask) != 0,
                                                                        .control = (held & ControlMask) != 0,
                                                                        .alt     = (held & Mod1Mask) != 0,
                                                                        .meta    = (held & Mod4Mask) != 0};
                            view->container->key({.down       = down,
                                                  .code       = code,
                                                  .nativeCode = static_cast<int>(event.xkey.keycode),
                                                  .character  = down ? character : 0,
                                                  .modifiers  = modifiers});
                        }
                    }
                }
                bool changed = false;
                {
                    const std::scoped_lock lock{mutex};
                    changed = std::exchange(fieldChanged, false);
                    if (changed)
                        caret = fieldBox;
                }
                if (changed) {  // another field: what was being composed belongs to the one left
                    method.reset();
                    view->container->cancelComposition();
                }
                if (const auto now = view->container->caret())
                    caret = now;
                if (caret)
                    method.spot(graphics::candidateSpot(*caret, geometry.scale));
            };
            field("field");
            if (!options.imeCheck.empty()) {
                status = real ? checkInputMethod(loop, *view->container, geometry, options, window.handle, field, typed, value) : 1;
                if (!real)
                    std::cerr << "no input method answered: is one running, and does XMODIFIERS name it?\n";
                open = false;
            }
            static_cast<void>(loop.until(
                [&] {
                    return !open;
                },
                std::chrono::milliseconds(static_cast<int>(options.seconds * 1000))));
            view->container->cancelComposition();  // closing does not commit what was being composed
            loop.turn = {};                        // before the input method it captures goes out of scope
        }
        static_cast<void>(presenter->stop());
        loop.turn = {};
        engine->compose(std::nullopt);
        view.reset();
        loop.run(200ms);
        return status;
    }

    if (!options.measure.empty()) {
        std::optional<App::UI> target;
        {
            const std::scoped_lock lock{mutex};
            target = browser;
        }
        view->container->focus(true);
        loop.run(1500ms);  // warm-up
        interfacemeasure::ProcessorTime processor;
        processor.sample();
        const auto  copiedAt = view->exchange.statistics().copies;
        const auto  began    = std::chrono::steady_clock::now();
        const auto  length   = std::chrono::duration<double>(options.seconds);
        auto        nextKey = began, nextSample = began;
        double      gpu        = 0;
        std::size_t gpuSamples = 0;
        bool        blocked    = false;
        auto        stalledAt  = std::chrono::steady_clock::time_point{};  // when the page said it was about to stall
        const auto  follow     = loop.turn;
        loop.turn              = [&] {
            follow();
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextSample) {
                processor.sample();
                nextSample += 250ms;
                if (const auto busy = interfacemeasure::gpuBusy()) {
                    gpu += *busy;
                    ++gpuSamples;
                }
            }
            if (options.inputs && now >= nextKey) {
                nextKey += 250ms;
                recorder.input();
                view->container->key({.down = true, .code = 'A'});
                view->container->key({.down = false, .code = 'A'});
            }
            if (blocking && stalledAt == std::chrono::steady_clock::time_point{})
                stalledAt = now;
            if (options.block && !blocked && now - began >= length / 2) {
                blocked = true;
                target->jsFunction("ui.block")(1000);
            }
        };
        recorder.start();
        loop.run(std::chrono::duration_cast<std::chrono::milliseconds>(length));
        // The page stalls for 1 s, 50 ms after it said so: a run that ended before measured something else.
        const auto stalled = stalledAt != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() - stalledAt >= 1100ms;
        namespace measure  = graphics::measure;
        measure::Trace trace{.name  = std::string(options.engineOnly                                      ? "engine-only"
                                                  : composition == graphics::Composition::uiTextureUpload ? "uploaded"
                                                                                                          : "shared")
                                      + (options.animated ? "-animated" : "-still") + (options.inputs ? "-inputs" : "") + (options.block ? "-blocked" : ""),
                             .clock = "CLOCK_MONOTONIC"};
        trace.frames  = recorder.take();
        trace.sources = {measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::cpuClock, measure::Source::none};
        // Only the person who runs it knows what shows the window.
        const auto* kind = std::getenv("WEBFRONT_DISPLAY_KIND");
        trace.display    = kind && std::string_view(kind) == "physical" ? measure::DisplayKind::physical
                           : kind && std::string_view(kind) == "xvfb"   ? measure::DisplayKind::xvfb
                                                                        : measure::DisplayKind::unknown;
        trace.targetHz   = 60;
        processor.sample();
        trace.cpuPercent = 100 * processor.seconds() / std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        if (gpuSamples > 0)
            trace.gpuPercent = gpu / static_cast<double>(gpuSamples);
        const auto processes = interfacemeasure::processTree();
        const auto memory    = interfacemeasure::proportionalMegabytes(processes);
        const auto copies    = view->exchange.statistics().copies - copiedAt;
        loop.turn            = {};
        static_cast<void>(presenter->stop());
        // Records are made of dropped frames too: a measure needs frames on screen, and an engine that did not give up.
        const auto presented = std::ranges::any_of(trace.frames, [](const measure::FrameRecord& frame) {
            return frame.at[static_cast<std::size_t>(measure::Stage::presentation)].has_value();
        });
        // A lost view leaves the scene running without the interface the measure is about.
        const auto lost = view->container->failure();
        if (!presented || !engine->failure().empty() || !lost.empty()) {
            std::cerr << "the measure is not valid: " << (!presented ? std::string("no frame was presented") : lost.empty() ? engine->failure() : lost) << '\n';
            return 1;
        }
        if (options.block && !stalled) {
            std::cerr << "the measure is not valid: the page did not stall for its second during the run\n";
            return 1;
        }
        const std::filesystem::path directory{options.measure};
        std::filesystem::create_directories(directory);
        const auto write = [&](const char* extension, const std::string& content) {
            std::ofstream file(directory / (trace.name + extension));
            file << content;
            file.close();
            if (!file)
                std::cerr << "cannot write " << (directory / (trace.name + extension)).string() << '\n';
            return static_cast<bool>(file);
        };
        // The protocol's summary counts the copies of a frame; how many images of the interface the run copied is beside it.
        const auto run = "{\"imagesCopied\":" + std::to_string(copies) + ",\"frames\":" + std::to_string(trace.frames.size()) + "}\n";
        if (!write(".csv", measure::samplesCsv(trace)) || !write(".json", measure::toJson(measure::summarize(trace))) || !write(".run.json", run))
            return 1;
        std::printf("measure %s: %zu frames, %llu images copied, %.0f MiB (PSS, %zu processes)\n",
                    trace.name.c_str(),
                    trace.frames.size(),
                    static_cast<unsigned long long>(copies),
                    memory,
                    processes.size());
        if (options.inputs)
            std::printf("%llu inputs without a latency of their own\n", static_cast<unsigned long long>(recorder.untimedInputs()));
        return 0;
    }

    const auto copiesBefore = view->exchange.statistics().copies;
    const auto framesBefore = engine->composedFrames();
    loop.run(std::chrono::milliseconds(static_cast<int>(options.seconds * 1000)));
    const auto copies = view->exchange.statistics().copies - copiesBefore;
    const auto frames = engine->composedFrames() - framesBefore;
    std::printf("%llu frames composed and presented, %llu images of the interface copied\n",
                static_cast<unsigned long long>(frames),
                static_cast<unsigned long long>(copies));
    int status = 0;
    if (frames == 0) {
        std::cerr << "nothing was composed: " << engine->failure() << '\n';
        status = 1;
    }
    if (!options.animated && copies > 2) {
        std::cerr << "a still interface was copied again\n";
        status = 1;
    }
    if (options.animated && copies < 2) {
        std::cerr << "the animated interface was not copied again\n";
        status = 1;
    }

    // A drop-down list is composed above the page at its place, and leaves with it.
    if (options.popup) {
        const auto click = [&](graphics::PointerPhase phase, std::uint32_t buttons) {
            view->container->pointer({
                .contact  = 1,
                .type     = graphics::PointerType::mouse,
                .phase    = phase,
                .position = {100, 274},
                .buttons  = buttons,
                .time     = std::chrono::steady_clock::now().time_since_epoch()
            });
        };
        view->container->focus(true);
        click(graphics::PointerPhase::began, 1);
        click(graphics::PointerPhase::ended, 0);
        // The centre of the list in the frame: opaque, so the scene is no longer seen there.
        const auto covered = [&] {
            const auto last = engine->capture();
            if (last.popup.size.width == 0 || last.composed.empty())
                return false;
            const auto x = static_cast<std::uint32_t>(last.popup.x) + last.popup.size.width / 2;
            const auto y = static_cast<std::uint32_t>(last.popup.y) + last.popup.size.height / 2;
            if (x >= last.width || y >= last.height)
                return false;
            const auto at = std::size_t{y} * last.width + x;
            return last.composed[at] != last.scene[at];
        };
        const bool shown = loop.until(covered, 5s);
        view->container->key({.down = true, .code = 0x1b});  // Escape
        view->container->key({.down = false, .code = 0x1b});
        const bool gone = loop.until(
            [&] {
                return engine->capture().popup.size.width == 0;
            },
            5s);
        if (!shown || !gone) {
            std::cerr << (shown ? "the drop-down list did not leave the frames\n" : "the drop-down list was not composed\n");
            status = 1;
        } else
            std::printf("a drop-down list was composed above the page, and left the frames\n");
    }

    if (options.resize) {
        XResizeWindow(window.display, window.handle, static_cast<unsigned>(options.width + 160), static_cast<unsigned>(options.height + 90));
        XSync(window.display, False);
        const auto grown = [&] {
            const auto last = engine->capture();
            return last.width == static_cast<std::uint32_t>(options.width + 160) && last.height == static_cast<std::uint32_t>(options.height + 90)
                   && last.interface == graphics::UiSize{last.width, last.height};
        };
        if (!loop.until(grown, 5s)) {
            std::cerr << "the frames did not follow the window's new size\n";
            status = 1;
        } else
            std::printf("the scene and the interface follow the window's new size\n");
    }

    if (options.loseDevice) {
        const auto copied = view->exchange.statistics().copies;
        engine->loseDevice();
        const bool back = loop.until(
            [&] {
                return recoveries == 1 && engine->composedFrames() > 0 && view->exchange.statistics().copies > copied && proved(*view);
            },
            10s);
        const std::scoped_lock lock{mutex};
        if (!back || connections != 1) {
            std::cerr << (back ? "the page was not kept\n" : "the frames did not come back after the device was lost\n");
            status = 1;
        } else
            std::printf("the device was lost: another one composes the same page\n");
    }

    // What CEF does without its GPU process is CEF's: another one lends images again, or the view says why it gives none. The scene goes on.
    bool skipped = false, explained = false;
    if (options.killGpuProcess) {
        const auto copied = view->exchange.statistics().copies;
        skipped           = killProcesses("gpu-process") == 0;
        if (!skipped) {
            const bool settled = loop.until(
                [&] {
                    return view->exchange.statistics().copies > copied + 10 || !view->container->failure().empty();
                },
                15s);
            explained        = !view->container->failure().empty();
            const auto after = engine->presented();
            const bool drawn = loop.until(  // two frames more, whatever the rate the session presents at: a screen that sleeps gives one a second
                [&] {
                    return engine->presented() >= after + 2;
                },
                10s);
            if (!settled || !drawn) {
                std::cerr << (settled ? "the scene stopped with CEF's GPU process\n" : "no image and no reason after CEF's GPU process died\n");
                status = 1;
            } else
                std::cout << "CEF's GPU process died: " << (explained ? view->container->failure() : std::string("another one gives the images")) << '\n';
        }
    }

    if (options.block) {
        std::optional<App::UI> target;
        {
            const std::scoped_lock lock{mutex};
            target = browser;
        }
        target->jsFunction("ui.block")(1000);
        static_cast<void>(loop.until(
            [&] {
                return blocking.load();
            },
            5s));
        loop.run(150ms);
        const auto before = engine->composedFrames();
        loop.run(700ms);  // inside the blocked second
        const auto during = engine->composedFrames() - before;
        std::printf("%llu frames presented during 0.7 s of blocked JavaScript\n", static_cast<unsigned long long>(during));
        if (!blocking || during < 20) {
            std::cerr << "the presentation stopped with the page's JavaScript\n";
            status = 1;
        }
    }

    // An interface lost on the way (a copy refused, a render process gone) leaves the scene alone on screen.
    if (!explained && !view->container->failure().empty()) {
        std::cerr << "the interface was lost during the run: " << view->container->failure() << '\n';
        status = 1;
    }

    static_cast<void>(presenter->stop());
    loop.turn          = {};
    const auto capture = engine->capture();
    if (!checkCapture(capture))
        status = 1;
    if (!options.capture.empty() && !writePpm(options.capture, capture)) {
        std::cerr << "the capture cannot be written\n";
        status = 1;
    }
    engine->compose(std::nullopt);
    view.reset();
    loop.run(200ms);
    if (skipped && status == 0) {
        std::cout << "SKIPPED: this run had no GPU process of CEF to kill\n";
        return unavailable;
    }
    return status;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        webfront::cef::initialize();  // CEF's subprocesses are this program started again
        Options options;
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument = argv[i];
            const auto             value    = [&]() -> std::string {
                if (++i >= argc)
                    throw std::invalid_argument(std::string(argument) + " needs a value");
                return argv[i];
            };
            if (argument == "--cpu")
                options.cpu = true;
            else if (argument == "--supported")
                options.supported = value();
            else if (argument == "--expect-refusal")
                options.expectRefusal = value();
            else if (argument == "--fallback")
                options.fallback = true;
            else if (argument == "--block")
                options.block = true;
            else if (argument == "--measure")
                options.measure = value();
            else if (argument == "--engine-only")
                options.engineOnly = true;
            else if (argument == "--inputs")
                options.inputs = true;
            else if (argument == "--ime")
                options.ime = true;
            else if (argument == "--ime-inject")
                options.imeInject = true;
            else if (argument == "--ime-check")
                options.imeCheck = value();
            else if (argument == "--scale")
                options.scale = std::stod(value());
            else if (argument == "--popup")
                options.popup = true;
            else if (argument == "--resize")
                options.resize = true;
            else if (argument == "--lose-device")
                options.loseDevice = true;
            else if (argument == "--kill-gpu-process")
                options.killGpuProcess = options.animated = true;  // a still page would ask for no image
            else if (argument == "--animated")
                options.animated = true;
            else if (argument == "--seconds")
                options.seconds = std::stod(value());
            else if (argument == "--device")
                options.device = value();
            else if (argument == "--capture")
                options.capture = value();
            else {
                std::cerr << "usage: " << argv[0]
                          << " [--cpu] [--supported words] [--fallback [--expect-refusal words]] [--block] [--animated] [--resize] [--popup] [--lose-device] "
                             "[--kill-gpu-process] "
                             "[--ime | --ime-inject | "
                             "--ime-check table|compose] [--scale s] "
                             "[--measure dir [--engine-only] "
                             "[--inputs]] [--seconds s] "
                             "[--device name] [--capture file.ppm]\n";
                return 2;
            }
        }
        if (!(options.seconds > 0 && options.seconds <= 600)) {
            std::cerr << "--seconds must be in (0, 600]\n";
            return 2;
        }
        if (!(options.scale >= 0.5 && options.scale <= 4)) {
            std::cerr << "--scale must be in [0.5, 4]\n";
            return 2;
        }
        if (!options.imeCheck.empty() && options.imeCheck != "table" && options.imeCheck != "compose") {
            std::cerr << "--ime-check is table (candidates, Cangjie 5) or compose (dead keys)\n";
            return 2;
        }
        if (options.engineOnly && options.measure.empty()) {
            std::cerr << "--engine-only is a mode of --measure: the checks of a run need the interface\n";
            return 2;
        }
        if (!options.measure.empty() && (options.popup || options.resize || options.loseDevice || options.killGpuProcess || !options.capture.empty())) {
            std::cerr << "--popup, --resize, --lose-device, --kill-gpu-process and --capture belong to a run that checks, not to --measure\n";
            return 2;
        }
        // The first new image after a key answers it only while nothing else repaints the page.
        if (options.inputs && options.animated) {
            std::cerr << "--inputs cannot be measured with --animated: an animation frame would pass for the answer\n";
            return 2;
        }
        return run(options);
    } catch (const webfront::cef::CEFSubprocessExit& exit) {
        return exit.exit_code();
    } catch (const std::exception& error) {
        std::cerr << "WebFrontNativeInterface: " << error.what() << '\n';
        return 1;
    }
}
