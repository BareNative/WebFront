// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: A real CEF view without a window, in a loop of the test: images, bridge, geometry, replacement, refusals and close.
// Thread: ui-loop | Alloc: unrestricted
// LLM: requires WEBFRONT_EMBED_CEF and a display; one CEF per process, so one program runs every step in order; "shared" takes shared images (macOS, Windows),
// "elsewhere" those of another adapter (Windows), "x11" checks their refusal (Linux)

#include "../driver/TestPort.hpp"
#include "OffscreenFixture.hpp"
#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>


namespace {
using namespace std::chrono_literals;
namespace graphics = webfront::graphics;
using namespace offscreentest;

// The test serves the page and mounts its own view: the application's frontend is never opened.
using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

constexpr std::uint32_t red = 0xff0000, blue = 0x0000ff, green = 0x00ff00;

/// The colour (RGB) at the centre of the last image, and its size.
struct Seen {
    std::uint32_t    colour{0xffffffff};
    graphics::UiSize size{};
    std::uint64_t    number{0};
};
Seen look(graphics::UiTextureExchange& exchange) {
    const auto  frame   = exchange.acquire();
    const auto* texture = frame ? static_cast<const Pixels*>(frame->page()) : nullptr;
    if (!texture || texture->bytes.empty())
        return {};
    const auto  offset = (std::size_t{texture->size.height / 2} * texture->size.width + texture->size.width / 2) * 4;
    const auto* pixel  = texture->bytes.data() + offset;  // B, G, R, A
    return {(std::uint32_t{pixel[2]} << 16) | (std::uint32_t{pixel[1]} << 8) | pixel[0], frame->size(), frame->id().number};
}

constexpr const char* pageHtml = R"html(<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>off-screen</title>
<style>html,body{margin:0;width:100%;height:100%;background:#ff0000}</style></head>
<body><script src="WebFront.js"></script><script>
window.offscreen = {
    paint(colour) { document.body.style.background = colour; },
    ask() { webFront.cppFunction("off.answer")(String(confirm("sure?"))); },
    leave() { location.href = "http://example.invalid/"; },
    metrics() { webFront.cppFunction("off.metrics")(`${innerWidth}x${innerHeight}@${Math.round(devicePixelRatio * 100) / 100}`); },
    block() { setTimeout(() => { for (;;) {} }, 0); webFront.cppFunction("off.blocking")(); }
};
webFront.ready.then(() => webFront.cppFunction("off.ready")());
</script></body></html>)html";

int run(bool shared) {
    // A folder of this run only: the profile is written to, and two builds may run the test at once.
    struct Folder {
        std::filesystem::path path = std::filesystem::temp_directory_path() / ("webfront-cef-offscreen-" + std::to_string(::getpid()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    const auto root = folder.path / "page";
    std::filesystem::create_directories(root);
    std::ofstream(root / "index.html") << pageHtml;

    App                    app(webfront::WebFrontConfig{.port = "0", .documentRoot = root});
    const auto             proofs = app.viewProofs();
    std::mutex             mutex;
    std::optional<App::UI> browser;
    std::uint64_t          provenView = 0;
    int                    ready      = 0;
    std::string            answer;
    std::string            metrics;
    std::atomic<bool>      blocking{false};
    Loop                   loop;
    app.cppFunction("off.ready", [&](App::UI ui) {
        std::lock_guard lock(mutex);
        browser    = ui;
        provenView = ui.isEmbeddedView() ? ui.viewId() : 0;
        ++ready;
        loop.wake();
    });
    app.cppFunction("off.answer", [&](std::string value) {
        std::lock_guard lock(mutex);
        answer = std::move(value);
        loop.wake();
    });
    app.cppFunction("off.metrics", [&](std::string value) {
        std::lock_guard lock(mutex);
        metrics = std::move(value);
        loop.wake();
    });
    app.cppFunction("off.blocking", [&] {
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
                                                          .accelerated = shared});
    const auto        composition = shared ? graphics::Composition::uiTexture : graphics::Composition::uiTextureUpload;
    const std::string origin      = "http://127.0.0.1:" + std::string(app.port());
    const auto        count       = [&] {
        std::lock_guard lock(mutex);
        return ready;
    };
    const auto call = [&](const char* name) {
        std::optional<App::UI> target;
        {
            std::lock_guard lock(mutex);
            target = browser;
        }
        require(target.has_value(), "no page to call");
        target->jsFunction(name)();
    };
    const auto paint = [&](const char* colour) {
        std::optional<App::UI> target;
        {
            std::lock_guard lock(mutex);
            target = browser;
        }
        target->jsFunction("offscreen.paint")(std::string(colour));
    };

    graphics::UiTextureExchange exchange{textures(shared), {.composition = composition}};
    auto container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin + "/", {}});
    const graphics::Request wanted{
        .preferred = {composition, graphics::Presentation::nativeTarget, graphics::InputRouting::page}
    };

    // A view that was not asked for, or cannot be had, is refused with its reason.
    {
        const auto overlay = graphics::Session::attach(
            loop.runtime->executor(),
            container,
            {.capabilities = {.preferred = {graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::page}},
             .url          = origin + "/index.html",
             .proofs       = proofs});
        require(!overlay && overlay.error().error == graphics::AttachError::capabilities && !overlay.error().message.empty(), "an overlay was not refused");
        if (!shared) {
            graphics::UiTextureExchange accelerated{std::make_shared<PixelFactory>()};
            auto                        other = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime,
                                                                                                    accelerated,
                                                                                                    webfront::detail::BoundContentPolicy{origin + "/", {}});
            const auto refused = graphics::Session::attach(loop.runtime->executor(), other, {.capabilities = wanted, .url = origin + "/index.html"});
            require(!refused && refused.error().message.find("without acceleration") != std::string::npos,
                    "the refusal does not give its reason: " + (refused ? std::string{} : refused.error().message));
        }
        graphics::UiTextureExchange beside{std::make_shared<PixelFactory>(), {.composition = graphics::Composition::adjacentViewport}};
        auto adjacent = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, beside, webfront::detail::BoundContentPolicy{origin + "/", {}});
        require(adjacent->offer().configurations.empty(), "a composition a windowless view cannot give was offered");
        const auto foreign = graphics::Session::attach(loop.runtime->executor(), container, {.capabilities = wanted, .url = "http://example.invalid/"});
        require(!foreign && foreign.error().error == graphics::AttachError::hostFailure, "a URL outside the policy was mounted");
    }

    // A first page that cannot be loaded is reported, and nothing is offered for it.
    {
        const std::string nowhere = webfront::testdriver::unservedPage;
        auto unreachable = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{nowhere, {}});
        auto failing     = graphics::Session::attach(loop.runtime->executor(), unreachable, {.capabilities = wanted, .url = nowhere});
        require(failing.has_value(), "the unreachable view was not mounted");
        require(loop.until([&] {
            return !unreachable->failure().empty();
        }),
                "the failed load was not reported");
        static_cast<void>(loop.until(
            [] {
                return false;
            },
            300ms));  // the engine's error page is painted meanwhile
        require(!exchange.acquire().has_value(), "an image of a view that failed is offered");
        require(failing->detach().has_value(), "the failed view did not detach");
        require(loop.until([&] {
            return loop.runtime->state()->browsers == 0;
        }),
                "the failed view did not close");
    }

    auto session = graphics::Session::attach(loop.runtime->executor(), container, {.capabilities = wanted, .url = origin + "/index.html", .proofs = proofs});
    require(session.has_value(), session ? "" : session.error().message);
    int                windowSurface = 0;
    graphics::Geometry geometry{
        .bounds = {0, 0, 320, 200}
    };
    require(container->hostSurface({.handle = &windowSurface, .geometry = geometry}).has_value(), "the surface was refused");

    require(loop.until(
                [&] {
                    return count() == 1 && look(exchange).colour == red;
                },
                30s),
            "no image of the page: " + container->failure());
    require(look(exchange).size == graphics::UiSize{320, 200}, "not the size of the surface");
    require(!container->hostSurface({.handle = nullptr, .geometry = {.bounds = {0, 0, 640, 400}}}).has_value(), "a surface without a handle was taken");
    require(!loop.until(
                [&] {
                    return look(exchange).size != graphics::UiSize{320, 200};
                },
                500ms),
            "a refused surface changed the view");
    {
        std::lock_guard lock(mutex);
        require(provenView != 0, "the page did not prove its view");
    }
    paint("#0000ff");
    require(loop.until([&] {
        return look(exchange).colour == blue;
    }),
            "the call from C++ did not repaint");

    const auto still = look(exchange).number;
    require(!loop.until(
                [&] {
                    return look(exchange).number != still;
                },
                300ms),
            "a still page was painted again");

    geometry.bounds = {0, 0, 400, 300};
    geometry.scale  = 2;
    container->hostGeometry(geometry);
    require(loop.until([&] {
        return look(exchange).size == graphics::UiSize{800, 600} && look(exchange).colour == blue;
    }),
            "no image at the new size");
    call("offscreen.metrics");
    require(loop.until([&] {
        std::lock_guard lock(mutex);
        return !metrics.empty();
    }),
            "the page did not answer its metrics");
    {
        std::lock_guard lock(mutex);
        require(metrics == "400x300@2", "the page does not see the logical size and the scale: " + metrics);
    }

    // An invalid geometry changes nothing of the view; an empty surface offers no image.
    auto invalid  = geometry;
    invalid.scale = std::numeric_limits<double>::quiet_NaN();
    container->hostGeometry(invalid);
    paint("#00ff00");
    require(loop.until([&] {
        return look(exchange).colour == green && look(exchange).size == graphics::UiSize{800, 600};
    }),
            "an invalid geometry changed the view");
    auto empty          = geometry;
    empty.bounds.width  = 0;
    empty.bounds.height = 0;
    container->hostGeometry(empty);
    require(!loop.until(
                [&] {
                    return look(exchange).size == graphics::UiSize{1, 1};
                },
                500ms),
            "an empty surface was given an image");
    container->hostGeometry(geometry);
    paint("#0000ff");
    require(loop.until([&] {
        return look(exchange).colour == blue && look(exchange).size == graphics::UiSize{800, 600};
    }),
            "nothing painted once the surface is back");

    geometry.visible = false;
    container->hostGeometry(geometry);
    static_cast<void>(loop.until(
        [] {
            return false;
        },
        300ms));
    const auto hidden = look(exchange).number;
    paint("#00ff00");
    require(!loop.until(
                [&] {
                    return look(exchange).number != hidden;
                },
                500ms),
            "a hidden view was painted");
    geometry.visible = true;
    container->hostGeometry(geometry);
    require(loop.until([&] {
        return look(exchange).colour == green;
    }),
            "nothing painted once visible again");

    // A dialog with no window is dismissed, and the page goes on; a navigation outside the policy is refused.
    call("offscreen.ask");
    require(loop.until([&] {
        std::lock_guard lock(mutex);
        return answer == "false";
    }),
            "confirm() was not dismissed");
    call("offscreen.leave");
    static_cast<void>(loop.until(
        [] {
            return false;
        },
        500ms));
    paint("#0000ff");
    require(loop.until([&] {
        return look(exchange).colour == blue;
    }),
            "the page left its origin");

    // A new view replaces the first: the frame held from it is stale, and the new page is proven.
    std::uint64_t first;
    {
        std::lock_guard lock(mutex);
        first = provenView;
    }
    auto held = exchange.acquire();
    require(held.has_value(), "no frame to hold");
    require(session->remount(container).has_value(), "the view was not replaced");
    require(held->validity() == graphics::UiValidity::stale, "an image of the replaced view is still offered");
    held->release();
    require(container->hostSurface({.handle = &windowSurface, .geometry = geometry}).has_value(), "the surface was refused after the replacement");
    require(loop.until(
                [&] {
                    return count() == 2 && look(exchange).colour == red;
                },
                30s),
            "no image of the new view");
    {
        std::lock_guard lock(mutex);
        require(provenView != 0 && provenView != first, "the new view has no proof of its own");
    }

    // A render process that dies takes its image with it.
    require(killProcesses("renderer") > 0, "no render process was found");
    require(loop.until([&] {
        return !container->failure().empty();
    }),
            "the death of the render process was not reported");
    require(!exchange.acquire().has_value(), "an image of a dead page is still offered");
    // Every render process was killed, the one that Chromium keeps in reserve included: the new view may be given that one before its
    // death is known, and then says so as the first did. The answer of an application is the same each time: mount the view again.
    const auto remount = [&] {
        require(session->remount(container).has_value(), "the view was not remounted");
        require(container->hostSurface({.handle = &windowSurface, .geometry = geometry}).has_value(), "the surface was refused after the crash");
    };
    remount();
    int        again = 0;
    const bool shown = loop.until(
        [&] {
            if (!container->failure().empty() && again < 3) {
                ++again;
                remount();
            }
            return count() >= 3 && look(exchange).colour == red;
        },
        30s);
    require(shown, "no image of the remounted view, mounted again " + std::to_string(again) + " times: " + container->failure());

    // Closing does not wait for a page whose script never returns.
    call("offscreen.block");
    require(loop.until([&] {
        return blocking.load();
    }),
            "the page did not start blocking");
    require(session->detach().has_value(), "the session did not detach");
    require(!exchange.acquire().has_value(), "an image of the closed view is still offered");
    require(loop.until(
                [&] {
                    return loop.runtime->state()->browsers == 0;
                },
                10s),
            "the blocked view did not close");
    require(exchange.awaitIdle(1s), "a texture is still in use");
    loop.runtime.reset();
    return 0;
}
}  // namespace

#ifdef __linux__
/// An accelerated runtime in a session without Wayland: the shared images are not offered, and why.
int withoutWayland() {
    ::unsetenv("WAYLAND_DISPLAY");
    const auto profile = std::filesystem::temp_directory_path() / ("webfront-cef-x11-" + std::to_string(::getpid()));
    struct Remove {
        std::filesystem::path path;
        ~Remove() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } remove{profile};
    webfront::cef::OffscreenRuntime runtime{
        {.wake = [] { }, .profile = profile, .accelerated = true}
    };
    graphics::UiTextureExchange exchange{std::make_shared<PixelFactory>(), {.composition = graphics::Composition::uiTexture}};
    const auto                  container = std::make_shared<webfront::cef::OffscreenContainer>(runtime, exchange, webfront::detail::BoundContentPolicy{});
    const auto                  offer     = container->offer();
    require(offer.configurations.empty(), "shared images are offered under X11");
    require(offer.unavailable.find("X11") != std::string::npos, "the refusal does not give its reason: " + offer.unavailable);
    return 0;
}
#endif

#ifdef _WIN32
/// An engine on another adapter than the browser's: the proof of shared images refuses them, with that cause, and no image is offered.
int elsewhere() {
    const auto profile = std::filesystem::temp_directory_path() / ("webfront-cef-elsewhere-" + std::to_string(::GetCurrentProcessId()));
    struct Remove {
        std::filesystem::path path;
        ~Remove() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } remove{profile};
    // Nothing answers there: the proof has a page of its own.
    const std::string origin = webfront::testdriver::unservedPage;
    Loop              loop;
    loop.runtime.emplace(webfront::cef::OffscreenSettings{.wake =
                                                              [&loop] {
                                                                  loop.wake();
                                                              },
                                                          .profile     = profile,
                                                          .accelerated = true});
    graphics::UiTextureExchange exchange{std::make_shared<nativerender::VulkanD3D11TextureFactory>(true), {.composition = graphics::Composition::uiTexture}};
    const auto container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin, {}});
    container->hostGeometry({
        .bounds = {0, 0, 64, 64}
    });
    const auto view = container->mountView({.url = origin + "index.html"});
    require(view != nullptr, "no view: " + container->failure());
    const bool refused = loop.until([&] {
        return container->sharedImagesProof() == graphics::UiProofState::refused;
    });
    require(refused, "the texture of another adapter was not refused: " + container->sharedImagesRefusal());
    require(container->sharedImagesRefusal().find("another GPU") != std::string::npos,
            "the refusal does not give its reason: " + container->sharedImagesRefusal());
    require(!exchange.acquire().has_value(), "an image is offered after the refusal");
    return 0;
}
#endif

int main(int argc, char** argv) {
    try {
        webfront::cef::initialize();
        const std::string_view mode = argc > 1 ? argv[1] : "";
#ifdef __linux__
        if (mode == "x11")
            return withoutWayland();
#endif
#ifdef _WIN32
        if (mode == "elsewhere")
            return elsewhere();
#endif
        return run(mode == "shared");
    } catch (const webfront::cef::CEFSubprocessExit& exit) {
        return exit.exit_code();
    } catch (const std::exception& error) {
        std::cerr << "CEF off-screen: " << error.what() << '\n';
        return 1;
    }
}
