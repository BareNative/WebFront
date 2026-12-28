// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: The Boing Ball and a web interface in one Metal image: a windowless CEF view lends its images, a window of macOS shows both.
// Thread: ui-loop | Alloc: unrestricted
// LLM: docs/NATIVE_RENDERING_EXAMPLE.md; macOS, CEF; the counterpart of InterfaceComposition.cpp; exit 77 is "this machine cannot", with the reason

#include "ChildProcesses.hpp"
#include "InterfacePage.hpp"
#include "MetalInterfaceOverlay.hpp"
#include "MetalSceneEngine.hpp"
#include "Presenter.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include <CoreGraphics/CGGeometry.h>

namespace {
using namespace std::chrono_literals;
using namespace nativerender;
namespace graphics = webfront::graphics;

// The example serves the page and mounts its own view: the application's frontend is never opened.
using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

constexpr int unavailable = 77;

struct Options {
    double      seconds{3};
    bool        cpu{false};
    bool        unaccelerated{false};  ///< The browser is started without its GPU: the shared images are asked for, and refused.
    bool        fallback{false};
    bool        block{false};
    bool        animated{false};
    bool        resize{false};
    bool        popup{false};
    bool        killGpuProcess{false};
    int         width{960};
    int         height{540};
    std::string capture;
};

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

/// The window of the example and the layer the engine presents into. Interface thread.
struct Window {
    id window{nullptr}, layer{nullptr};

    [[nodiscard]] std::string open(int width, int height) {
        const metal::Pool scope;
        const auto        application = metal::send(metal::classNamed("NSApplication"), "sharedApplication");
        metal::send<void>(application, "setActivationPolicy:", 0L);  // regular
        const CGRect bounds{
            {                        100,                          100},
            {static_cast<CGFloat>(width), static_cast<CGFloat>(height)}
        };
        window = metal::send(metal::send(metal::classNamed("NSWindow"), "alloc"),
                             "initWithContentRect:styleMask:backing:defer:",
                             bounds,
                             15UL,  // titled, closable, miniaturizable, resizable
                             2UL,
                             static_cast<BOOL>(false));
        if (!window)
            return "no window: a WindowServer session is required";
        metal::send<void>(window, "setReleasedWhenClosed:", static_cast<BOOL>(false));
        metal::send<void>(window, "setTitle:", metal::send(metal::classNamed("NSString"), "stringWithUTF8String:", "WebFront - scene and interface"));
        metal::send<void>(window, "setAcceptsMouseMovedEvents:", static_cast<BOOL>(true));
        layer           = metal::send(metal::classNamed("CAMetalLayer"), "new");
        const auto view = metal::send(window, "contentView");
        metal::send<void>(view, "setLayer:", layer);
        metal::send<void>(view, "setWantsLayer:", static_cast<BOOL>(true));
        metal::send<void>(window, "makeKeyAndOrderFront:", static_cast<id>(nullptr));
        return {};
    }
    void resize(int width, int height) const {
        metal::send<void>(window, "setContentSize:", CGSize{static_cast<CGFloat>(width), static_cast<CGFloat>(height)});
    }
    [[nodiscard]] graphics::Geometry geometry() const {
        const auto         size = metal::send<CGRect>(metal::send(window, "contentView"), "frame").size;
        graphics::Geometry result;
        result.bounds = {0, 0, size.width, size.height};
        result.scale  = metal::send<CGFloat>(window, "backingScaleFactor");
        return result;
    }
    /// Gives the events that wait to `page`, a windowless view, then to AppKit, which moves and closes the window.
    void events(webfront::cef::OffscreenContainer& page) {
        const metal::Pool scope;
        const auto        application = metal::send(metal::classNamed("NSApplication"), "sharedApplication");
        const auto        mode        = metal::send(metal::classNamed("NSString"), "stringWithUTF8String:", "kCFRunLoopDefaultMode");
        while (const auto event =
                   metal::send(application, "nextEventMatchingMask:untilDate:inMode:dequeue:", ~0UL, static_cast<id>(nullptr), mode, static_cast<BOOL>(true)))
            if (metal::send(event, "window") != window || !give(event, page))
                metal::send<void>(application, "sendEvent:", event);
        if (const bool now = metal::send<BOOL>(window, "isKeyWindow"); now != focused) {
            focused = now;
            page.focus(now);
        }
    }
    /// Posts a click or a key as the system would, at a place of the page: for the checks.
    void postClick(double x, double y) const {
        const metal::Pool scope;
        const auto        height = geometry().bounds.height;
        for (const unsigned long type : {leftDown, leftUp})
            post(metal::send(metal::classNamed("NSEvent"),
                             "mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:",
                             type,
                             CGPoint{x, height - y},
                             0UL,
                             0.0,
                             metal::send<long>(window, "windowNumber"),
                             static_cast<id>(nullptr),
                             0L,
                             1L,
                             1.0F));
    }
    void postKey(unsigned short code, const char* character) const {
        const metal::Pool scope;
        const auto        text = metal::send(metal::classNamed("NSString"), "stringWithUTF8String:", character);
        for (const unsigned long type : {keyDown, keyUp})
            post(metal::send(metal::classNamed("NSEvent"),
                             "keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:",
                             type,
                             CGPoint{},
                             0UL,
                             0.0,
                             metal::send<long>(window, "windowNumber"),
                             static_cast<id>(nullptr),
                             text,
                             text,
                             static_cast<BOOL>(false),
                             code));
    }
    Window()                         = default;
    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    ~Window() {
        metal::send<void>(window, "close");
        metal::send<void>(layer, "release");
        metal::send<void>(window, "release");
    }

private:
    static constexpr unsigned long leftDown = 1, leftUp = 2, rightDown = 3, rightUp = 4, moved = 5, leftDragged = 6, rightDragged = 7;  // NSEventType
    static constexpr unsigned long keyDown = 10, keyUp = 11, scrolled = 22;

    bool          focused{false};
    std::uint32_t buttons{0};  ///< Held in the page.

    static void post(id event) {
        metal::send<void>(metal::send(metal::classNamed("NSApplication"), "sharedApplication"), "postEvent:atStart:", event, static_cast<BOOL>(false));
    }
    /// The Windows code of a key that types nothing: the view takes the key's character from it. A key that types needs none, since
    /// CEF finds `key`, `code` and `keyCode` in the system's code and the character on macOS.
    [[nodiscard]] static int windowsCode(unsigned short code) {
        switch (code) {
            case 36:
                return 0x0d;                 // enter
            case 48:
                return 0x09;                 // tab
            case 51:
                return 0x08;                 // backspace
            case 53:
                return 0x1b;                 // escape
            case 115:
                return 0x24;                 // home
            case 117:
                return 0x2e;                 // delete
            case 119:
                return 0x23;                 // end
            case 123:
                return 0x25;                 // left
            case 124:
                return 0x27;                 // right
            case 125:
                return 0x28;                 // down
            case 126:
                return 0x26;                 // up
            default:
                return code == 0 ? 'A' : 0;  // a system code of 0 reads as unknown: that key is A on an ANSI keyboard
        }
    }
    /// Gives an event of the window to the page. False when AppKit has to see it too.
    bool give(id event, webfront::cef::OffscreenContainer& page) {
        const auto                        type  = metal::send<unsigned long>(event, "type");
        const auto                        flags = metal::send<unsigned long>(event, "modifierFlags");
        const webfront::cef::KeyModifiers keys{.shift   = (flags & 1UL << 17) != 0,
                                               .control = (flags & 1UL << 18) != 0,
                                               .alt     = (flags & 1UL << 19) != 0,
                                               .meta    = (flags & 1UL << 20) != 0};
        if (type == keyDown || type == keyUp) {
            if (keys.meta)
                return false;  // the system's shortcuts
            const auto     text  = metal::send(event, "characters");
            const char32_t typed = metal::send<unsigned long>(text, "length") > 0 ? static_cast<char32_t>(metal::send<char16_t>(text, "characterAtIndex:", 0UL))
                                                                                  : U'\0';
            const auto     code  = metal::send<unsigned short>(event, "keyCode");
            // AppKit gives the arrows a character of its private area, which types nothing.
            const bool types = typed == U'\r' || (typed >= 0x20 && typed != 0x7f && (typed < 0xf700 || typed > 0xf8ff));
            auto       held  = keys;
            held.altGraph    = keys.alt && types;  // Option makes a character: text, not a shortcut
            page.key({.down = type == keyDown, .code = windowsCode(code), .nativeCode = code, .character = types ? typed : U'\0', .modifiers = held});
            return true;
        }
        const auto view  = metal::send(window, "contentView");
        const auto point = metal::send<CGPoint>(view, "convertPoint:fromView:", metal::send<CGPoint>(event, "locationInWindow"), static_cast<id>(nullptr));
        const auto size  = geometry().bounds;
        const graphics::Point at{point.x, size.height - point.y};
        const bool            inside = at.x >= 0 && at.y >= 0 && at.x < size.width && at.y < size.height;
        if (type == scrolled && inside) {
            // AppKit counts a positive delta upwards and to the left, by lines without a precise device.
            const double unit = metal::send<BOOL>(event, "hasPreciseScrollingDeltas") ? 1 : 16;
            page.wheel({.position = at,
                        .deltaX   = -unit * metal::send<CGFloat>(event, "scrollingDeltaX"),
                        .deltaY   = -unit * metal::send<CGFloat>(event, "scrollingDeltaY")},
                       keys);
            return false;
        }
        const auto before = buttons;
        auto       phase  = before == 0 ? graphics::PointerPhase::hover : graphics::PointerPhase::moved;
        if (type == leftDown || type == rightDown) {
            if (!inside)
                return false;  // the title bar
            buttons |= type == leftDown ? 1U : 2U;
            if (before == 0)
                phase = graphics::PointerPhase::began;
        } else if (type == leftUp || type == rightUp) {
            buttons &= type == leftUp ? ~1U : ~2U;
            if (before == buttons)
                return false;  // pressed elsewhere
            if (buttons == 0)
                phase = graphics::PointerPhase::ended;
        } else if ((type != moved && type != leftDragged && type != rightDragged) || (before == 0 && !inside))
            return false;
        page.pointer({.contact  = 1,
                      .type     = graphics::PointerType::mouse,
                      .phase    = phase,
                      .position = at,
                      .buttons  = buttons,
                      .time     = std::chrono::steady_clock::now().time_since_epoch()},
                     keys);
        return false;
    }
};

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
    std::ofstream(root / "index.html") << interfacePage;

    MetalSceneEngine      engine;
    MetalInterfaceOverlay overlay;
    if (const auto why = engine.prepare(); !why.empty()) {
        std::cerr << "unavailable: " << why << '\n';
        return unavailable;
    }
    if (const auto why = overlay.prepare(engine.nativeDevice()); !why.empty()) {
        std::cerr << "the interface cannot be composed: " << why << '\n';
        return 1;
    }
    std::cout << "Metal device: " << engine.deviceName() << '\n';
    engine.drawOver(overlay);
    overlay.keepCaptures(true);
    Window window;
    if (const auto why = window.open(options.width, options.height); !why.empty()) {
        std::cerr << "unavailable: " << why << '\n';
        return unavailable;
    }

    App                    app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
    std::mutex             mutex;
    std::optional<App::UI> browser;
    std::atomic<bool>      blocking{false};
    Loop                   loop;
    app.cppFunction("ui.ready", [&](App::UI ui) {
        const std::scoped_lock lock{mutex};
        browser = ui;
        loop.wake();
    });
    app.cppFunction("ui.field", [](std::string, double, double, double) { });
    app.cppFunction("ui.typed", [](std::string, std::string) { });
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
                                                          .accelerated = !options.cpu && !options.unaccelerated});
    const std::string origin = "http://127.0.0.1:" + std::string(app.port());

    /// One view and its session, by the composition asked for.
    struct View {
        graphics::UiTextureExchange                        exchange;
        std::shared_ptr<webfront::cef::OffscreenContainer> container;
        graphics::Session                                  session;
    };
    auto       geometry = window.geometry();
    const auto show     = [&](graphics::Composition composition) -> std::optional<View> {
        // One more than the images in flight, so that the interface never lacks one: the engine would show the scene alone.
        graphics::UiTextureExchange exchange{
            std::make_shared<MetalInterfaceTextureFactory>(std::make_shared<MetalInterfaceDevice>(engine.nativeDevice())),
            {.composition = composition, .framesInFlight = 3}
        };
        auto container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin + "/", {}});
        auto session   = graphics::Session::attach(
            loop.runtime->executor(),
            container,
            {.capabilities = {.preferred = {composition, graphics::Presentation::nativeTarget, graphics::InputRouting::page}},
             .url          = origin + "/index.html" + (options.animated ? "#animated" : ""),
             .proofs       = app.viewProofs()});
        if (!session) {
            std::cerr << "refused: " << session.error().message << '\n';
            return std::nullopt;
        }
        overlay.compose(exchange);
        if (!container->hostSurface({.kind = graphics::SurfaceKind::cocoaLayer, .handle = window.layer, .release = [] { }, .geometry = geometry}))
            throw std::runtime_error("the host refused its surface");
        return View{std::move(exchange), std::move(container), std::move(*session)};
    };
    const auto ready = [&](View& shown) {
        const auto proved = [&] {
            const auto state = shown.container->sharedImagesProof();
            return state == graphics::UiProofState::confirmed || state == graphics::UiProofState::notNeeded;
        };
        const auto there = [&] {
            const std::scoped_lock lock{mutex};
            return browser && shown.exchange.statistics().copies > 0 && proved();
        };
        static_cast<void>(loop.until(
            [&] {
                return !shown.container->failure().empty() || there();
            },
            10s));
        return shown.container->failure().empty() && there();
    };

    auto composition = options.cpu ? graphics::Composition::uiTextureUpload : graphics::Composition::uiTexture;
    auto view        = show(composition);
    if (!view || !ready(*view)) {
        if (view)
            std::cerr << "the interface failed: "
                      << (view->container->failure().empty() ? std::string("no image, or no connection of the page") : view->container->failure()) << '\n';
        if (composition != graphics::Composition::uiTexture)
            return 1;
        if (!options.fallback)
            return unavailable;
        // The application lists the CPU path: it asks for it by name, nothing changes path by itself (ADR-031).
        std::cerr << "falling back to uploaded pixels, as asked\n";
        overlay.compose(std::nullopt);
        view.reset();
        {
            const std::scoped_lock lock{mutex};
            browser.reset();
        }
        composition = graphics::Composition::uiTextureUpload;
        view        = show(composition);
        if (!view || !ready(*view)) {
            std::cerr << "the CPU path is unavailable too\n";
            return 1;
        }
    } else if (options.unaccelerated) {
        std::cerr << "shared images were offered without acceleration\n";
        return 1;
    }
    std::cout << "interface: " << (composition == graphics::Composition::uiTexture ? "shared IOSurfaces" : "pixels painted in memory, uploaded") << '\n';

    Controls           controls{Settings{.load = 1}};
    Presenter::Options presenting;
    presenting.width         = 0;  // that of the surface
    presenting.height        = 0;
    presenting.maxInFlight   = 2;
    presenting.frameInterval = 16667us;
    Presenter presenter{view->session.surface(), engine, controls, presenting};
    presenter.start();
    loop.turn = [&] {
        window.events(*view->container);
        if (const auto now = window.geometry(); now.bounds != geometry.bounds || now.scale != geometry.scale) {
            geometry = now;
            view->container->hostGeometry(geometry);
        }
    };
    loop.run(500ms);  // the first paints of a page follow one another

    int        status = 0;
    const auto fail   = [&](const std::string& why) {
        std::cerr << why << '\n';
        status = 1;
    };
    const auto presented = [&] {
        return engine.statistics().presented;
    };
    {
        const auto copiesBefore = view->exchange.statistics().copies, framesBefore = presented();
        loop.run(std::chrono::milliseconds(static_cast<int>(options.seconds * 1000)));
        const auto copies = view->exchange.statistics().copies - copiesBefore, frames = presented() - framesBefore;
        std::printf("%llu frames presented, %llu images of the interface copied\n",
                    static_cast<unsigned long long>(frames),
                    static_cast<unsigned long long>(copies));
        if (frames == 0)
            fail("nothing was presented: " + engine.lastFailure());
        if (!options.animated && copies > 2)
            fail("a still interface was copied again");
        if (options.animated && copies < 2)
            fail("the animated interface was not copied again");
    }

    // A drop-down list is composed above the page at its place, and leaves with it.
    if (options.popup) {
        // Through the window, as a user's: this checks its inputs too.
        view->container->focus(true);
        window.postClick(100, 274);
        const bool shown = loop.until(
            [&] {
                const auto last = overlay.capture();
                const auto x    = static_cast<std::uint32_t>(last.popup.x) + last.popup.size.width / 2;
                const auto y    = static_cast<std::uint32_t>(last.popup.y) + last.popup.size.height / 2;
                if (last.popup.size.width == 0 || last.composed.empty() || x >= last.width || y >= last.height)
                    return false;
                const auto at = std::size_t{y} * last.width + x;
                return last.composed[at] != last.scene[at];  // the centre of the list is opaque
            },
            5s);
        window.postKey(53, "\x1b");  // Escape
        const bool gone = loop.until(
            [&] {
                return overlay.capture().popup.size.width == 0;
            },
            5s);
        if (!shown || !gone)
            fail(shown ? "the drop-down list did not leave the frames" : "the drop-down list was not composed");
        else
            std::printf("a drop-down list was composed above the page, and left the frames\n");
    }

    if (options.resize) {
        window.resize(options.width - 160, options.height - 90);  // smaller: the screen always has the room
        const auto wanted = [&] {
            const auto pixels = window.geometry().pixels();
            return graphics::UiSize{static_cast<std::uint32_t>(pixels.width), static_cast<std::uint32_t>(pixels.height)};
        };
        const auto before = overlay.capture().width;
        if (!loop.until(
                [&] {
                    const auto last = overlay.capture();
                    return last.width < before && graphics::UiSize{last.width, last.height} == wanted() && last.interfaceSize == wanted();
                },
                5s))
            fail("the frames did not follow the window's new size");
        else
            std::printf("the scene and the interface follow the window's new size\n");
    }

    // Another process lends images again, or the view says why it gives none. The scene goes on.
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
            const auto after = presented();
            const bool drawn = loop.until(
                [&] {
                    return presented() >= after + 2;
                },
                10s);
            if (!settled || !drawn)
                fail(settled ? "the scene stopped with CEF's GPU process" : "no image and no reason after CEF's GPU process died");
            else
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
        const auto before = presented();
        loop.run(700ms);  // inside the blocked second
        const auto during = presented() - before;
        std::printf("%llu frames presented during 0.7 s of blocked JavaScript\n", static_cast<unsigned long long>(during));
        if (!blocking || during < 20)
            fail("the presentation stopped with the page's JavaScript");
    }

    // An interface lost on the way leaves the scene alone on screen.
    if (!explained && !view->container->failure().empty())
        fail("the interface was lost during the run: " + view->container->failure());
    if (engine.failedFrames() > 0)
        fail("frames failed: " + engine.lastFailure());
    if (!presenter.stop())
        fail("the engine did not finish its frames");
    loop.turn          = {};
    const auto capture = overlay.capture();
    if (!checkCapture(capture, geometry.scale))
        status = 1;
    else
        std::printf("the last image, %u x %u, is the scene under the interface\n", capture.width, capture.height);
    if (!options.capture.empty() && !writePpm(options.capture, capture))
        fail("the capture cannot be written");
    overlay.compose(std::nullopt);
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
            else if (argument == "--no-acceleration")
                options.unaccelerated = true;
            else if (argument == "--fallback")
                options.fallback = true;
            else if (argument == "--block")
                options.block = true;
            else if (argument == "--animated")
                options.animated = true;
            else if (argument == "--resize")
                options.resize = true;
            else if (argument == "--popup")
                options.popup = true;
            else if (argument == "--kill-gpu-process")
                options.killGpuProcess = options.animated = true;  // a still page would ask for no image
            else if (argument == "--seconds")
                options.seconds = std::stod(value());
            else if (argument == "--capture")
                options.capture = value();
            else {
                std::cerr << "usage: " << argv[0]
                          << " [--cpu | --no-acceleration] [--fallback] [--block] [--animated] [--resize] [--popup] [--kill-gpu-process] [--seconds s] "
                             "[--capture file.ppm]\n";
                return 2;
            }
        }
        if (!(options.seconds > 0 && options.seconds <= 600)) {
            std::cerr << "--seconds must be in (0, 600]\n";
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
