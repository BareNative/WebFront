// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: What a windowless view gives to compose: premultiplied colours at several scales, drop-down lists, sizes and losses.
// Thread: ui-loop | Alloc: unrestricted
// LLM: requires WEBFRONT_EMBED_CEF and a display; images painted in memory (no GPU), or shared with the argument "shared" (macOS); one program runs every step
// in order

#include "OffscreenFixture.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>

namespace {
using namespace std::chrono_literals;
namespace graphics = webfront::graphics;
using namespace offscreentest;

using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

/// The reference page, in CSS pixels. Its background is transparent: what is not painted must stay (0, 0, 0, 0).
constexpr const char* pageHtml = R"html(<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>reference</title>
<style>
html,body{margin:0;width:100%;height:100%;overflow:hidden;background:transparent}
div{position:absolute;width:40px;height:40px;top:8px}
#opaque{left:8px;background:#10c080}
#grey{left:56px;background:#808080}
#half{left:104px;background:rgba(255,0,0,0.5)}
#shadow{left:160px;background:#fff;box-shadow:0 0 12px rgba(0,0,0,0.8)}
p{position:absolute;left:8px;top:64px;margin:0;font:24px sans-serif;color:rgba(255,255,255,0.9)}
select{position:absolute;left:8px;top:110px;width:140px;height:28px}
</style></head>
<body><div id="opaque"></div><div id="grey"></div><div id="half"></div><div id="shadow"></div><p>Semi-transparent text</p>
<select id="list"><option>one</option><option>two</option><option>three</option></select>
<script src="WebFront.js"></script><script>
window.reference = { choice() { webFront.cppFunction("ref.choice")(document.getElementById("list").value); } };
webFront.ready.then(() => webFront.cppFunction("ref.ready")());
</script></body></html>)html";

struct Colour {
    int  red, green, blue, alpha;
    bool closeTo(const Colour& other, int tolerance) const {
        return std::abs(red - other.red) <= tolerance && std::abs(green - other.green) <= tolerance && std::abs(blue - other.blue) <= tolerance
               && std::abs(alpha - other.alpha) <= tolerance;
    }
};
std::string text(const Colour& c) {
    return std::to_string(c.red) + "," + std::to_string(c.green) + "," + std::to_string(c.blue) + "," + std::to_string(c.alpha);
}
Colour pixel(const Pixels& texture, std::uint32_t x, std::uint32_t y) {
    const auto* at = texture.bytes.data() + (std::size_t{y} * texture.size.width + x) * 4;  // B, G, R, A
    return {at[2], at[1], at[0], at[3]};
}

int run(bool shared) {
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-cef-rendering-" + std::to_string(::getpid()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto root = folder.path / "page";
    std::filesystem::create_directories(root);
    std::ofstream(root / "index.html") << pageHtml;

    App                    app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
    std::mutex             mutex;
    std::optional<App::UI> browser;
    int                    ready = 0;
    std::string            choice;
    Loop                   loop;
    app.cppFunction("ref.ready", [&](App::UI ui) {
        std::lock_guard lock(mutex);
        browser = ui;
        ++ready;
        loop.wake();
    });
    app.cppFunction("ref.choice", [&](std::string value) {
        std::lock_guard lock(mutex);
        choice = std::move(value);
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
                                                          .accelerated = shared});
    const auto                  composition = shared ? graphics::Composition::uiTexture : graphics::Composition::uiTextureUpload;
    const std::string           origin      = "http://127.0.0.1:" + std::string(app.port());
    graphics::UiTextureExchange exchange{textures(shared), {.composition = composition}};
    auto       container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin + "/", {}});
    const auto attach    = [&] {
        auto session = graphics::Session::attach(
            loop.runtime->executor(),
            container,
            {.capabilities = {.preferred = {composition, graphics::Presentation::nativeTarget, graphics::InputRouting::page}},
             .url          = origin + "/index.html",
             .proofs       = app.viewProofs()});
        require(session.has_value(), session ? "" : session.error().message);
        return std::move(*session);
    };
    int        window  = 0;
    const auto surface = [&](double scale, double width = 240, double height = 300) {
        const graphics::Geometry geometry{
            .bounds = {0, 0, width, height},
            .scale  = scale
        };
        require(container->hostSurface({.handle = &window, .geometry = geometry}).has_value(), "the surface was refused");
    };
    const auto pixelsOf = [&](double value) {
        return static_cast<std::uint32_t>(std::lround(value));
    };

    /// The last image of the page once it has the wanted size and shows the reference.
    const auto painted = [&](double scale, double width = 240, double height = 300) {
        return loop.until(
            [&] {
                const auto  frame   = exchange.acquire();
                const auto* texture = frame ? static_cast<const Pixels*>(frame->page()) : nullptr;
                return texture && frame->size() == graphics::UiSize{pixelsOf(width * scale), pixelsOf(height * scale)}
                       && pixel(*texture, pixelsOf(28 * scale), pixelsOf(28 * scale)).closeTo({0x10, 0xc0, 0x80, 255}, 2);
            },
            20s);
    };

    auto session = attach();
    if (shared) {
        surface(1.0);
        require(loop.until([&] {
            return container->sharedImagesProof() != graphics::UiProofState::pending;
        }),
                "the proof of the shared images did not end");
        require(container->sharedImagesProof() == graphics::UiProofState::confirmed, "the shared images were refused: " + container->sharedImagesRefusal());
    }
    // Premultiplied sRGB as the page paints it, with no second conversion, at several scales.
    for (const double scale : {1.0, 1.25, 2.0}) {
        surface(scale);
        require(painted(scale), "no image at scale " + std::to_string(scale) + ": " + container->failure());
        static_cast<void>(loop.until(
            [] {
                return false;
            },
            300ms));
        const auto  frame   = exchange.acquire();
        const auto& texture = *static_cast<const Pixels*>(frame->page());
        const auto  expect  = [&](double x, double y, Colour wanted, const char* what) {
            const auto got = pixel(texture, pixelsOf(x * scale), pixelsOf(y * scale));
            require(got.closeTo(wanted, 2), std::string(what) + " at scale " + std::to_string(scale) + ": " + text(got) + ", wanted " + text(wanted));
        };
        expect(28, 28, {0x10, 0xc0, 0x80, 255}, "the opaque block");
        expect(76, 28, {128, 128, 128, 255}, "the grey block");  // 0x80 stays 0x80: no colour space conversion
        expect(124, 28, {128, 0, 0, 128}, "the half-transparent block, premultiplied");
        expect(230, 190, {0, 0, 0, 0}, "the transparent background");
        const auto shadow = pixel(texture, pixelsOf(155 * scale), pixelsOf(28 * scale));
        require(shadow.alpha > 0 && shadow.alpha < 255 && shadow.red == 0, "the shadow is not a partial black: " + text(shadow));
        // Edges of the text and of the shadow included: premultiplied means no channel above the alpha.
        std::size_t partial = 0;
        for (std::uint32_t y = 0; y < texture.size.height; ++y)
            for (std::uint32_t x = 0; x < texture.size.width; ++x) {
                const auto c = pixel(texture, x, y);
                require(std::max({c.red, c.green, c.blue}) <= c.alpha, "not premultiplied: " + text(c));
                partial += y >= pixelsOf(64 * scale) && y < pixelsOf(96 * scale) && c.alpha > 0 && c.alpha < 220;
            }
        require(partial > 20, "the text has no soft edge");
    }

    // A drop-down list is an image of its own, placed above the page in the view's pixels.
    for (const double scale : {1.0, 2.0}) {
        surface(scale);
        require(painted(scale), "no image before the list at scale " + std::to_string(scale));
        static_cast<void>(loop.until(
            [] {
                return false;
            },
            300ms));
        const auto pointer = [&](graphics::PointerPhase phase, std::uint32_t buttons) {
            container->pointer({
                .contact  = 1,
                .type     = graphics::PointerType::mouse,
                .phase    = phase,
                .position = {60, 124},
                .buttons  = buttons,
                .time     = std::chrono::steady_clock::now().time_since_epoch()
            });
        };
        container->focus(true);
        pointer(graphics::PointerPhase::began, 1);
        pointer(graphics::PointerPhase::ended, 0);
        graphics::UiRect area{};
        require(loop.until([&] {
            const auto frame = exchange.acquire();
            if (!frame || !frame->popup())
                return false;
            area = frame->popupRect();
            return true;
        }),
                "no drop-down list was composed at scale " + std::to_string(scale) + ": " + container->failure());
        {
            const auto  frame = exchange.acquire();
            const auto& list  = *static_cast<const Pixels*>(frame->popup());
            require(list.size == area.size, "the list's image has not the size of its place");
            require(pixel(list, list.size.width / 2, list.size.height / 2).alpha == 255, "the list is not opaque");
            const auto within = [&](double got, double wanted, const char* what) {
                require(std::abs(got - wanted * scale) <= 6 * scale,
                        std::string("the list's ") + what + " is " + std::to_string(got) + " at scale " + std::to_string(scale));
            };
            within(area.x, 8, "left");
            within(area.y, 138, "top");  // under the control
            within(area.size.width, 140, "width");
        }
        // The engine loses its device with the list open: the list is painted again, not only the page.
        const auto copied = exchange.statistics().copies;
        exchange.replaceFactory(textures(shared));
        require(loop.until([&] {
            const auto frame = exchange.acquire();
            return exchange.statistics().copies > copied && frame && frame->page() && frame->popup();
        }),
                "the open list did not come back after the device was replaced");
        const auto key = [&](int code) {
            container->key({.down = true, .code = code});
            container->key({.down = false, .code = code});
            static_cast<void>(loop.until(
                [] {
                    return false;
                },
                150ms));
        };
        key(0x28);  // down
        key(0x0d);  // enter
        require(loop.until([&] {
            const auto frame = exchange.acquire();
            return frame && !frame->popup();
        }),
                "the list did not disappear");
        std::optional<App::UI> target;
        {
            std::lock_guard lock(mutex);
            target = browser;
            choice.clear();
        }
        target->jsFunction("reference.choice")();
        require(loop.until([&] {
            std::lock_guard lock(mutex);
            return !choice.empty();
        }),
                "the page did not answer");
        std::lock_guard lock(mutex);
        require(choice == (scale == 1.0 ? "two" : "three"), "the choice is " + choice);
    }

    // Many sizes in a row: an image of an old size is never shown for a new one, and old textures are given back.
    for (int turn = 0; turn < 30; ++turn) {
        surface(1.0, 240 + (turn % 5) * 40, 200 + (turn % 3) * 30);
        static_cast<void>(loop.until(
            [] {
                return false;
            },
            20ms));
        if (const auto frame = exchange.acquire(); frame && frame->validity() != graphics::UiValidity::stale) {
            const auto* texture = static_cast<const Pixels*>(frame->page());
            require(texture && texture->size == frame->size(), "an image does not have the size it is offered at");
        }
        const auto counted = exchange.statistics();
        require(counted.created - counted.destroyed <= 8, "textures pile up: " + std::to_string(counted.created - counted.destroyed));
    }
    surface(1.0);
    require(painted(1.0), "no image after the resizes");

    // The engine lost its device: a new factory, and the view is asked to paint again.
    const auto before = exchange.statistics().copies;
    exchange.replaceFactory(textures(shared));
    require(loop.until([&] {
        return exchange.statistics().copies > before;
    }),
            "nothing was painted for the new device");
    require(painted(1.0), "no image after the device was replaced");

    // CEF's GPU process dies: CEF starts another one and paints go on, or the view says why they do not.
    const auto killed = killProcesses("gpu-process");
    std::cout << "GPU processes killed: " << killed << '\n';
    // A case that did not run is reported as skipped (CTest's SKIP_RETURN_CODE), not passed: below, once the rest has run.
    const bool gpuKillSkipped = killed == 0;
    if (killed > 0) {
        static_cast<void>(loop.until(
            [] {
                return false;
            },
            2s));
        surface(1.0, 280, 220);
        require(painted(1.0, 280, 220) || !container->failure().empty(), "no image after the GPU process died, and no reason given");
        std::cout << "after the GPU process died: " << (container->failure().empty() ? "painting went on" : container->failure()) << '\n';
    }

    // Closing at each step: before any surface, before the first image, with a list open, with a new size not yet painted.
    require(session.detach().has_value(), "the session did not detach");
    const auto closed = [&] {
        return loop.until(
            [&] {
                return loop.runtime->state()->browsers == 0;
            },
            10s);
    };
    require(closed(), "a view did not close");
    for (int step = 0; step < 3; ++step) {
        auto again = attach();
        if (step > 0)
            surface(1.0);
        if (step == 2) {
            require(painted(1.0), "no image of the view attached again: " + container->failure());
            container->focus(true);
            container->pointer({
                .contact  = 1,
                .type     = graphics::PointerType::mouse,
                .phase    = graphics::PointerPhase::began,
                .position = {60, 124},
                .buttons  = 1
            });
            container->pointer({
                .contact  = 1,
                .type     = graphics::PointerType::mouse,
                .phase    = graphics::PointerPhase::ended,
                .position = {60, 124}
            });
            require(loop.until([&] {
                const auto frame = exchange.acquire();
                return frame && frame->popup();
            }),
                    "no list to close over");
            surface(1.0, 300, 240);
        }
        require(again.detach().has_value(), "the session did not detach");
        require(!exchange.acquire().has_value(), "an image of a closed view is still offered");
        require(closed(), "a view did not close at step " + std::to_string(step));
    }
    require(exchange.awaitIdle(1s), "a texture is still in use");
    // The runtime goes with a view still open.
    auto last = attach();
    surface(1.0);
    require(painted(1.0), "no image of the last view");
    loop.runtime.reset();
    require(!exchange.acquire().has_value(), "an image outlives the runtime");
    if (gpuKillSkipped) {
        std::cout << "SKIPPED: the loss of CEF's GPU process was not exercised, this run had no GPU process to stop\n";
        return 77;
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        webfront::cef::initialize();
        return run(argc > 1 && std::string_view(argv[1]) == "shared");
    } catch (const webfront::cef::CEFSubprocessExit& exit) {
        return exit.exit_code();
    } catch (const std::exception& error) {
        std::cerr << "CEF off-screen rendering: " << error.what() << '\n';
        return 1;
    }
}
