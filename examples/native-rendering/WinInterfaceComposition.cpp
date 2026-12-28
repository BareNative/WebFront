// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: The Boing Ball and a web interface in one Vulkan image: a windowless CEF view lends its images, a window of Windows shows both.
// Thread: ui-loop | Alloc: unrestricted
// LLM: docs/NATIVE_RENDERING_EXAMPLE.md; Windows, CEF; the counterpart of InterfaceComposition.cpp; exit 77 is "this machine cannot", with the reason

#include "ChildProcesses.hpp"
#include "InterfaceCapture.hpp"
#include "InterfacePage.hpp"
#include "Presenter.hpp"
#include "VulkanInterfaceEngine.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/system/WindowsCompat.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include <windowsx.h>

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
    bool        loseDevice{false};  ///< The engine's device answers that it is lost: another takes over.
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

/// The window of the example, which the engine presents into. Interface thread.
struct Window {
    HWND handle{nullptr};
    bool closed{false};  ///< Its user closed it.

    Window()                         = default;
    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    ~Window() {
        if (handle)
            DestroyWindow(handle);
    }

    [[nodiscard]] std::string open(int width, int height) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // refused when the manifest already chose
        WNDCLASSEXW kind{};
        kind.cbSize        = sizeof kind;
        kind.lpfnWndProc   = procedure;
        kind.hInstance     = GetModuleHandleW(nullptr);
        kind.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        kind.lpszClassName = L"WebFrontNativeInterface";
        RegisterClassExW(&kind);
        handle = CreateWindowExW(0,
                                 kind.lpszClassName,
                                 L"WebFront - scene and interface",
                                 WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT,
                                 CW_USEDEFAULT,
                                 width,
                                 height,
                                 nullptr,
                                 nullptr,
                                 kind.hInstance,
                                 this);
        if (!handle)
            return "no window can be made in this session";
        resize(width, height);
        ShowWindow(handle, SW_SHOWNORMAL);
        return {};
    }
    /// Gives the window's content this size, in the units of the page.
    void resize(int width, int height) const {
        const auto dpi = GetDpiForWindow(handle);
        RECT       frame{0, 0, MulDiv(width, static_cast<int>(dpi), 96), MulDiv(height, static_cast<int>(dpi), 96)};
        AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        SetWindowPos(handle, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    [[nodiscard]] double scale() const {
        return GetDpiForWindow(handle) / 96.0;
    }
    [[nodiscard]] graphics::Geometry geometry() const {
        RECT client{};
        GetClientRect(handle, &client);
        graphics::Geometry result;
        result.scale   = scale();
        result.bounds  = {0, 0, client.right / result.scale, client.bottom / result.scale};
        result.visible = client.right > 0 && client.bottom > 0;  // else minimized
        return result;
    }
    /// Gives the events that wait to `shown`, a windowless view, and to the system, which moves and closes the window.
    void events(webfront::cef::OffscreenContainer& shown) {
        page = &shown;
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);  // the character of a key waits behind it
            DispatchMessageW(&message);
        }
        if (const bool now = GetFocus() == handle; now != focused) {
            focused = now;
            shown.focus(now);
        }
        page = nullptr;
    }
    /// Posts a click or a key as the system would, at a place of the page: for the checks.
    void postClick(double x, double y) const {
        const auto at = MAKELPARAM(static_cast<int>(x * scale()), static_cast<int>(y * scale()));
        PostMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, at);
        PostMessageW(handle, WM_LBUTTONUP, 0, at);
    }
    void postKey(WPARAM code) const {
        const auto scan = static_cast<LPARAM>(MapVirtualKeyW(static_cast<UINT>(code), MAPVK_VK_TO_VSC)) << 16;
        PostMessageW(handle, WM_KEYDOWN, code, scan | 1);
        PostMessageW(handle, WM_KEYUP, code, scan | 1 | LPARAM{3} << 30);
    }

private:
    webfront::cef::OffscreenContainer* page{nullptr};  ///< While events() runs.
    bool                               focused{false};
    std::uint32_t                      buttons{0};     ///< Held in the page.
    char16_t                           high{0};        ///< The first half of a character given in two messages.

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM first, LPARAM second) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(second)->lpCreateParams));
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && message == WM_CLOSE) {
            self->closed = true;  // the run ends before the window goes
            return 0;
        }
        if (self && self->page && self->handle == window && self->give(message, first, second))
            return 0;
        return DefWindowProcW(window, message, first, second);
    }
    [[nodiscard]] static bool held(int key) {
        return GetKeyState(key) < 0;
    }
    [[nodiscard]] static webfront::cef::KeyModifiers modifiers() {
        return {.shift = held(VK_SHIFT), .control = held(VK_CONTROL), .alt = held(VK_MENU), .meta = held(VK_LWIN) || held(VK_RWIN)};
    }
    /// The characters the key just pressed types, which TranslateMessage() posted behind it.
    [[nodiscard]] std::u32string typed() {
        std::u32string text;
        MSG            next{};
        while (PeekMessageW(&next, handle, WM_CHAR, WM_DEADCHAR, PM_REMOVE)) {
            const auto unit = static_cast<char16_t>(next.wParam);
            if (next.message == WM_DEADCHAR)
                continue;  // it waits for the next key
            if (unit >= 0xd800 && unit < 0xdc00)
                high = unit;
            else if (unit >= 0xdc00 && unit < 0xe000) {
                if (high)
                    text += static_cast<char32_t>(0x10000 + ((high - 0xd800) << 10) + (unit - 0xdc00));
                high = 0;
            } else if (unit == u'\r' || (unit >= 0x20 && unit != 0x7f))
                text += unit;
        }
        return text;
    }
    /// Gives a message of the window to the page. False when the system has to see it too.
    bool give(UINT message, WPARAM first, LPARAM second) {
        auto keys = modifiers();
        switch (message) {
            case WM_KEYDOWN: {
                const auto text = typed();
                keys.altGraph   = !text.empty() && held(VK_RMENU);
                page->key({.down       = true,
                           .code       = static_cast<int>(first),
                           .nativeCode = static_cast<int>(second),
                           .character  = text.empty() ? U'\0' : text.front(),
                           .modifiers  = keys});
                for (std::size_t i = 1; i < text.size(); ++i)  // a dead key that did not combine with this one
                    page->key({.down = true, .code = VK_PACKET, .character = text[i], .modifiers = keys});
                return true;
            }
            case WM_KEYUP:
                page->key({.down = false, .code = static_cast<int>(first), .nativeCode = static_cast<int>(second), .modifiers = keys});
                return true;
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL: {
                POINT at{GET_X_LPARAM(second), GET_Y_LPARAM(second)};                       // of the screen
                ScreenToClient(handle, &at);
                const double turned = 100.0 * GET_WHEEL_DELTA_WPARAM(first) / WHEEL_DELTA;  // a notch, as Chromium scrolls it
                page->wheel(
                    {
                        .position = {at.x / scale(), at.y / scale()},
                        .deltaX   = message == WM_MOUSEHWHEEL ? turned : 0,
                        .deltaY   = message == WM_MOUSEHWHEEL ? 0 : -turned
                },
                    keys);
                return true;
            }
            case WM_MOUSEMOVE:
                pointer(buttons == 0 ? graphics::PointerPhase::hover : graphics::PointerPhase::moved, second, keys);
                return true;
            case WM_LBUTTONDOWN:
                press(1, second, keys);
                return true;
            case WM_RBUTTONDOWN:
                press(2, second, keys);
                return true;
            case WM_LBUTTONUP:
                release(1, second, keys);
                return true;
            case WM_RBUTTONUP:
                release(2, second, keys);
                return true;
            default:
                return false;
        }
    }
    void press(std::uint32_t button, LPARAM at, const webfront::cef::KeyModifiers& keys) {
        const auto before = buttons;
        buttons          |= button;
        SetCapture(handle);  // a drag goes on outside the window
        SetFocus(handle);
        pointer(before == 0 ? graphics::PointerPhase::began : graphics::PointerPhase::moved, at, keys);
    }
    void release(std::uint32_t button, LPARAM at, const webfront::cef::KeyModifiers& keys) {
        if (!(buttons & button))
            return;  // pressed elsewhere
        buttons &= ~button;
        pointer(buttons == 0 ? graphics::PointerPhase::ended : graphics::PointerPhase::moved, at, keys);
        if (buttons == 0)
            ReleaseCapture();
    }
    void pointer(graphics::PointerPhase phase, LPARAM at, const webfront::cef::KeyModifiers& keys) const {
        page->pointer(
            {
                .contact  = 1,
                .type     = graphics::PointerType::mouse,
                .phase    = phase,
                .position = {GET_X_LPARAM(at) / scale(), GET_Y_LPARAM(at) / scale()},
                .buttons  = buttons,
                .time     = std::chrono::steady_clock::now().time_since_epoch()
        },
            keys);
    }
};

int run(const Options& options) {
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-interface-" + std::to_string(GetCurrentProcessId()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto root = folder.path / "page";
    std::filesystem::create_directories(root);
    std::ofstream(root / "index.html") << interfacePage;

    Window window;
    if (const auto why = window.open(options.width, options.height); !why.empty()) {
        std::cerr << "unavailable: " << why << '\n';
        return unavailable;
    }
    std::unique_ptr<VulkanInterfaceEngine> engine;
    /// An engine on a device of its own; empty when done, else why not.
    const auto openEngine = [&]() -> std::string {
        auto device = std::make_shared<VulkanInterfaceDevice>();
        if (auto why = device->open(false, window.handle); !why.empty())
            return why;
        auto made = std::make_unique<VulkanInterfaceEngine>(device);
        if (auto why = made->prepare(); !why.empty())
            return why;
        std::cout << "Vulkan device: " << device->name << '\n';
        engine = std::move(made);
        engine->keepCaptures(true);
        return {};
    };
    if (const auto why = openEngine(); !why.empty()) {
        std::cerr << "unavailable: " << why << '\n';
        return unavailable;
    }

    App                    app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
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
        graphics::UiTextureExchange exchange{
            engine->textures(),
            {.composition = composition, .framesInFlight = 1}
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
        engine->compose(exchange);
        if (!container->hostSurface({.kind = graphics::SurfaceKind::win32Window, .handle = window.handle, .release = [] { }, .geometry = geometry}))
            throw std::runtime_error("the host refused its surface");
        return View{std::move(exchange), std::move(container), std::move(*session)};
    };
    const auto proved = [](View& shown) {
        const auto state = shown.container->sharedImagesProof();
        return state == graphics::UiProofState::confirmed || state == graphics::UiProofState::notNeeded;
    };
    const auto ready = [&](View& shown) {
        const auto there = [&] {
            const std::scoped_lock lock{mutex};
            return browser && shown.exchange.statistics().copies > 0 && proved(shown);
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
        engine->compose(std::nullopt);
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
    std::cout << "interface: " << (composition == graphics::Composition::uiTexture ? "shared D3D11 textures" : "pixels painted in memory, uploaded") << '\n';

    Controls           controls{Settings{.load = 1}};
    Presenter::Options presenting;
    presenting.width         = 0;  // that of the surface
    presenting.height        = 0;
    presenting.maxInFlight   = 1;
    presenting.frameInterval = 16667us;
    std::optional<Presenter> presenter;
    const auto               present = [&] {
        presenter.emplace(view->session.surface(), *engine, controls, presenting);
        presenter->start();
    };
    present();
    // The engine lost its device: another engine takes its place. The window, the view, its page and their connection stay. The exchange asks
    // the page for a new image, and shared images are proved again on the new device.
    int        recoveries = 0;
    const auto recover    = [&] {
        if (++recoveries > 3)
            throw std::runtime_error("the device is lost again and again");
        presenter.reset();
        engine.reset();  // its swapchain, before the window is given to another
        if (const auto why = openEngine(); !why.empty())
            throw std::runtime_error("the device was lost, and no other can be opened: " + why);
        view->exchange.replaceFactory(engine->textures());
        engine->compose(view->exchange);
        present();
    };
    loop.turn = [&] {
        window.events(*view->container);
        if (window.closed)
            throw std::runtime_error("the window was closed before the end of the run");
        if (engine->deviceLost())
            recover();
        if (const auto now = window.geometry(); now.bounds != geometry.bounds || now.scale != geometry.scale) {
            geometry = now;
            view->container->hostGeometry(geometry);
        }
    };
    loop.run(500ms);  // the first paints of a page follow one another

    int        status = 0;
    double     pace   = 0;  // frames a second while the page answers: that of the desktop, far below 60 in a locked session
    const auto fail   = [&](const std::string& why) {
        std::cerr << why << '\n';
        status = 1;
    };
    const auto presented = [&] {
        return engine->composedFrames();
    };
    {
        const auto copiesBefore = view->exchange.statistics().copies, framesBefore = presented();
        loop.run(std::chrono::milliseconds(static_cast<int>(options.seconds * 1000)));
        const auto copies = view->exchange.statistics().copies - copiesBefore, frames = presented() - framesBefore;
        pace = static_cast<double>(frames) / options.seconds;
        std::printf("%llu frames composed and presented, %llu images of the interface copied\n",
                    static_cast<unsigned long long>(frames),
                    static_cast<unsigned long long>(copies));
        if (frames == 0)
            fail("nothing was composed: " + engine->failure());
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
                const auto last = engine->capture();
                const auto x    = static_cast<std::uint32_t>(last.popup.x) + last.popup.size.width / 2;
                const auto y    = static_cast<std::uint32_t>(last.popup.y) + last.popup.size.height / 2;
                if (last.popup.size.width == 0 || last.composed.empty() || x >= last.width || y >= last.height)
                    return false;
                const auto at = std::size_t{y} * last.width + x;
                return last.composed[at] != last.scene[at];  // the centre of the list is opaque
            },
            5s);
        window.postKey(VK_ESCAPE);
        const bool gone = loop.until(
            [&] {
                return engine->capture().popup.size.width == 0;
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
        const auto before = engine->capture().width;
        if (!loop.until(
                [&] {
                    const auto last = engine->capture();
                    return last.width < before && graphics::UiSize{last.width, last.height} == wanted() && last.interfaceSize == wanted();
                },
                5s))
            fail("the frames did not follow the window's new size");
        else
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
        if (!back || connections != 1)
            fail(back ? "the page was not kept" : "the frames did not come back after the device was lost");
        else
            std::printf("the device was lost: another one composes the same page\n");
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
        if (!blocking || static_cast<double>(during) < pace * 0.7 / 2)
            fail("the presentation stopped with the page's JavaScript");
    }

    // An interface lost on the way leaves the scene alone on screen.
    if (!explained && !view->container->failure().empty())
        fail("the interface was lost during the run: " + view->container->failure());
    if (!engine->failure().empty())
        fail("a frame failed: " + engine->failure());
    if (!presenter->stop())
        fail("the engine did not finish its frames");
    loop.turn          = {};
    const auto capture = engine->capture();
    if (!checkCapture(capture, geometry.scale))
        status = 1;
    else
        std::printf("the last image, %u x %u, is the scene under the interface\n", capture.width, capture.height);
    if (!options.capture.empty() && !writePpm(options.capture, capture))
        fail("the capture cannot be written");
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
            else if (argument == "--lose-device")
                options.loseDevice = true;
            else if (argument == "--seconds")
                options.seconds = std::stod(value());
            else if (argument == "--capture")
                options.capture = value();
            else {
                std::cerr << "usage: " << argv[0]
                          << " [--cpu | --no-acceleration] [--fallback] [--block] [--animated] [--resize] [--popup] [--lose-device] [--kill-gpu-process] "
                             "[--seconds s] [--capture file.ppm]\n";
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
