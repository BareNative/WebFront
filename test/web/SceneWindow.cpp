// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: The common scene window on the real toolkit of each system: opened, used, refused and closed by the same source (ADR-034, #1192).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes panel, overlay, refused, conformance; no system test here: a difference between platforms belongs to SceneWindow.hpp; exit 77 without the web
// engine or, on macOS, a Metal device

#include "../driver/TestFrontend.hpp"
#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/frontend/SceneWindow.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

namespace gfx   = webfront::graphics;
namespace scene = webfront::scene;
using App       = webfront::WebFrontWithFrontend<webfront::frontend::ServerOnlyFrontend>;
using namespace std::chrono_literals;

struct Skip {
    std::string why;
};

void require(bool condition, const std::string& what) {
    if (!condition)
        throw std::runtime_error(what);
}

template <typename Turn, typename Done>
bool until(Turn&& turn, Done&& done, std::chrono::milliseconds within = 10s) {
    for (const auto limit = std::chrono::steady_clock::now() + within; !done();) {
        if (std::chrono::steady_clock::now() >= limit)
            return false;
        turn();
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

/// The options only one adapter has, for the sessions of the tests: a discreet window on a machine someone uses, and one that counts
/// as visible where no window is seen.
template <typename NativeOptions>
void forTests(NativeOptions& options) {
    if constexpr (requires { options.discreet; })
        options.discreet = webfront::testdriver::discreetWindows();
}
/// Whether this session shows the window. One that is never seen is made to count as visible, where the adapter has that setting.
template <typename NativeWindow>
bool seen(NativeWindow& window) {
    if constexpr (requires { window.ignoreOcclusion(true); }) {
        if (!until(
                [&] {
                    window.pump();
                },
                [&] {
                    return !window.environment().occluded;
                },
                2s)) {
            window.ignoreOcclusion(true);
            return false;
        }
    }
    return true;
}

bool overlayRequired() {
#if defined(_MSC_VER)
    return false;  // only the Linux cases ask for it
#else
    const char* value = std::getenv("WEBFRONT_TEST_OVERLAY");
    return value && std::string_view(value) == "require";
#endif
}

bool sameColour(std::uint32_t found, std::uint32_t wanted) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 24)
            return false;  // a window server may convert to the colours of the display
    return true;
}

/// An application that serves one red page, whose view proves to be the window's.
struct Served {
    std::atomic<int> embedded{0};
    App              app{webfront::WebFrontConfig{.port = "0"}};

    Served() {
        app.onUIStarted([this](App::UI ui) {
            if (ui.isEmbeddedView())
                ++embedded;
            ui.addScript("document.body.innerHTML = ''; document.documentElement.style.background = document.body.style.background = '#e01010';"
                         "document.title = 'served';");
        });
        app.start();
    }
    [[nodiscard]] scene::Options options() {
        scene::Options result;
        result.title      = "WebFront caf\xC3\xA9";
        result.width      = 900;
        result.height     = 520;
        result.panelWidth = 300;
        result.background = 0x204060;
        result.darkTheme  = true;
        result.url        = "http://127.0.0.1:" + std::string(app.port()) + "/";
        result.proofs     = app.viewProofs();
        // No engine here: where the window shows images, no import can be proved.
        result.cpuCopyFallback = true;
        result.adapt           = [](scene::adapter::Options& native) {
            forTests(native);
        };
        return result;
    }
};

/// Opens, or skips on a machine that lacks what every window of its system needs.
scene::Window openOrSkip(scene::Options options) {
    auto opened = scene::Window::open(std::move(options));
    if (!opened) {
        const auto& why = opened.error();
        for (const std::string_view missing : {"Metal device", "WebView2 runtime"})
            if (why.reason.find(missing) != std::string::npos)
                throw Skip{why.reason};
        throw std::runtime_error("the window was not opened, step " + std::string(toString(why.step)) + ": " + why.reason);
    }
    return std::move(*opened);
}

/// The services of an open window, whatever its layout: the page is the application's, the engine borrows, the window closes last.
void use(scene::Window& window, Served& served) {
    const bool shown = seen(window.native());
    const auto turn  = [&] {
        window.pump();
    };
    require(until(turn,
                  [&] {
                      return served.embedded == 1 && window.evaluate("document.title", 1s) == "served";
                  }),
            "the page of the application was not loaded in the view of the window");
    require(until(turn,
                  [&] {
                      return window.surface().snapshot().presentable();
                  }),
            "the surface never became presentable");
    const auto dark = window.evaluate("String(matchMedia('(prefers-color-scheme: dark)').matches)");
    require(dark == "true", "the page does not see the dark theme: " + dark.value_or("no answer"));
    window.setTitle("renamed");

    // No engine has drawn: the background where the scene will be, and the page.
    const auto  geometry = *window.surface().snapshot().geometry;
    const bool  panel    = window.layout() == scene::Layout::panel;
    std::string found;
    const bool  captured = until(turn, [&] {
        const auto drawn = window.renderContent(1s);
        if (!drawn) {
            found = drawn.error();
            return false;
        }
        const auto left = drawn->at(40, 40), right = drawn->at(drawn->width / drawn->scale - 40, 40);
        found = "left " + std::to_string(left) + ", right " + std::to_string(right) + " in " + std::to_string(drawn->width) + "x"
                + std::to_string(drawn->height);
        return sameColour(left, panel ? 0x204060 : 0xE01010) && sameColour(right, 0xE01010);
    });
    if (!captured && (!shown || webfront::testdriver::discreetWindows()))
        std::cout << "NOT VERIFIED: this session shows no window to capture: " << found << '\n';
    else
        require(captured, "the captured content is not that of the window: " + found);
    std::cout << "scene of " << geometry.bounds.width << "x" << geometry.bounds.height << " at scale " << geometry.scale << ", " << found << '\n';

    // An engine on its own thread holds the surface while the window closes.
    std::atomic<bool> borrowed{false}, stop{false};
    std::thread       engine{[&, surface = window.surface()] {
        const scene::EngineThread scope;
        const auto                lease = surface.borrow();
        borrowed                        = lease.has_value();
        while (!stop)
            std::this_thread::sleep_for(1ms);
    }};
    const bool        lent  = until(turn, [&] {
        return borrowed.load();
    });
    const bool        early = window.shutdown(50ms);
    stop                    = true;
    engine.join();
    require(lent, "the engine could not borrow the surface");
    require(!early, "the window says it has its surface back while an engine holds it");
    require(window.closed(), "the window did not close");
    require(window.shutdown(5s), "the surface did not come back");
    window.setTitle("gone");
    window.setFullscreen(true);
    require(!window.isFullscreen() && !window.renderContent(50ms), "a closed window still answers as an open one");
}

int panel() {
    Served served;
    auto   options = served.options();
    options.adapt  = [](scene::adapter::Options& native) {
        forTests(native);
        native.layout = scene::adapter::Layout::overlay;  // never proved: the layout asked for stays, as the capture shows
    };
    auto window = openOrSkip(std::move(options));
    require(window.layout() == scene::Layout::panel && window.configuration().composition == gfx::Composition::adjacentViewport,
            "the default layout is not the panel");
    // Only a window that shows images had to fall back, and says so.
    const bool copies = window.configuration().presentation == gfx::Presentation::cpuImageCopy;
    require(copies == (window.refused().size() == 1), "a refusal is missing, or one was not expected");
    for (const auto& refused : window.refused())
        std::cout << toString(refused.step) << ": " << refused.reason << '\n';
    use(window, served);
    return 0;
}

/// The overlay where this machine proves it, else the panel the application allowed, with the reason: never one for the other.
int overlay() {
    Served served;
    auto   options        = served.options();
    options.layout        = scene::Layout::overlay;
    options.panelFallback = true;
    auto       window     = openOrSkip(std::move(options));
    const bool over       = window.layout() == scene::Layout::overlay;
    bool       said       = false;
    for (const auto& refused : window.refused()) {
        std::cout << toString(refused.step) << ": " << refused.reason << '\n';
        said = said || refused.step == scene::Step::overlay;
    }
    require(over != said, "the refusal of the overlay and the layout obtained do not agree");
    require(over || !overlayRequired(), "this display proves the overlay, and the window fell back to the panel");
    require(window.configuration().composition == (over ? gfx::Composition::overlay : gfx::Composition::adjacentViewport)
                && window.configuration().input == (over ? gfx::InputRouting::page : gfx::InputRouting::toolkit),
            "the session has not the configuration of the layout");
    use(window, served);
    return 0;
}

/// What cannot be opened says where and why, and the next window opens as if nothing had happened.
int refused() {
    Served     served;
    const auto failsAt = [&](scene::Options options, scene::Step step, std::string_view reason) {
        const auto opened = scene::Window::open(std::move(options));
        require(!opened, "a window that cannot be opened was");
        std::cout << toString(opened.error().step) << ": " << opened.error().reason << '\n';
        require(opened.error().step == step && opened.error().reason.find(reason) != std::string::npos, "the failure does not say its step and its reason");
    };
    openOrSkip(served.options()).close();
    auto refusing  = served.options();
    refusing.adapt = [](scene::adapter::Options&) {
        throw std::runtime_error("refused by the application");
    };
    failsAt(std::move(refusing), scene::Step::window, "refused by the application");
    auto nowhere = served.options();
    nowhere.url.clear();
    failsAt(std::move(nowhere), scene::Step::attachment, "");
    auto outside = served.options();
    outside.url  = "http://[::1";
    failsAt(std::move(outside), scene::Step::attachment, "");
    auto window = openOrSkip(served.options());
    require(window.shutdown(5s), "the window opened after the failures did not close");
    return 0;
}

/// The window as the façade makes it, driven by the fixture of the adapters.
class Driver final : public gfx::AdapterDriver {
public:
    explicit Driver(gfx::AdapterKind kind) : platform(optionsFor(kind)) {
        if (const auto made = platform.make(scene::Layout::panel); !made)
            throw std::runtime_error(made.error());
        until(
            [&] {
                pump();
            },
            [&] {
                return platform.drawn();
            });
        seen(*platform.window);
        // Where the window shows images, no engine proves an import here.
        presentation = platform.presentation().value_or(gfx::Presentation::cpuImageCopy);
    }
    [[nodiscard]] gfx::Request request() const override {
        return {
            .preferred = {gfx::Composition::adjacentViewport, presentation, gfx::InputRouting::toolkit},
            .fallbacks = {}
        };
    }
    std::shared_ptr<gfx::SurfaceContainer> container() override {
        return platform.container();
    }
    webfront::frontend::UIExecutor loop() override {
        return platform.executor();
    }
    void pump() override {
        platform.window->pump();
    }
    void deferSurface() override {
        platform.window->deferSurface();
    }
    void completeSurface() override {
        platform.window->completeSurface();
    }
    void refuseSurface(std::string why) override {
        platform.window->failPendingSurface(std::move(why));
    }
    void loseTarget() override {
        platform.window->dropTarget("the target was destroyed");
        platform.window->holdSurface(true);
    }
    void resize(int width, int height) override {
        platform.window->resize(width, height);
        until(
            [&] {
                pump();
            },
            [&] {
                const auto& now = platform.window->publishedGeometry();
                return now && static_cast<int>(now->bounds.width) == width && static_cast<int>(now->bounds.height) == height;
            },
            5s);
    }
    void closeWindow() override {
        platform.window->close();
    }
    void endLoop() override {
        platform.window->interfaceLoop().close();
    }
    gfx::AdapterResources resources() override {
        gfx::AdapterResources result;
        const auto&           counts = *platform.window->counters();
        result.views                 = counts.views.load();
        result.surfaces              = counts.surfaces.load();
        result.released              = counts.released.load();
        result.releasedTwice         = counts.releasedTwice.load();
        result.releasedAbroad        = counts.releasedAbroad.load();
        return result;
    }

private:
    static scene::Options optionsFor(gfx::AdapterKind kind) {
        scene::Options options;
        options.adapt = [kind](scene::adapter::Options& native) {
            forTests(native);
            if (kind == gfx::AdapterKind::noGraphics)
                refuse(native, "the test asks for a window that cannot present");
        };
        return options;
    }
    template <typename NativeOptions>
    static void refuse(NativeOptions& native, std::string why) {
        if constexpr (requires { native.refuseImages; })
            native.refuseImages = std::move(why);
        else
            native.refuseSurface = std::move(why);
    }

    scene::detail::AdapterWindow platform;
    gfx::Presentation            presentation{};
};

int conformance() {
    {
        Served served;
        openOrSkip(served.options()).close();
    }
    const auto failures = gfx::adapterConformance([](gfx::AdapterKind kind) {
        return std::make_unique<Driver>(kind);
    });
    for (const auto& failure : failures)
        std::cerr << failure << '\n';
    return failures.empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    try {
        if (mode == "panel")
            return panel();
        if (mode == "overlay")
            return overlay();
        if (mode == "refused")
            return refused();
        if (mode == "conformance")
            return conformance();
        std::cerr << "usage: scene_window panel|overlay|refused|conformance\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "Skipped: " << skip.why << '\n';
        return 77;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
