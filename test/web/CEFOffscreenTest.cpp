// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: A real CEF view without a window, in a loop of the test: images, bridge, geometry, replacement, refusals and close.
// Thread: ui-loop | Alloc: unrestricted
// LLM: requires WEBFRONT_EMBED_CEF and a display; one CEF per process, so one program runs every step in order

#include <webfront/components/graphics/Session.hpp>
#include <webfront/frontend/CEFOffscreen.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace {
using namespace std::chrono_literals;
namespace graphics = webfront::graphics;

// The test serves the page and mounts its own view: the application's frontend is never opened.
using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::Multi<webfront::fs::NativeDebugFS, webfront::fs::IndexFS>>;

void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

/// The engine of the test: its textures are vectors of pixels.
struct Pixels final : graphics::UiTexture {
    graphics::UiSize          size{};
    std::vector<std::uint8_t> bytes;

    explicit Pixels(graphics::UiSize wanted) : size(wanted), bytes(std::size_t{wanted.width} * wanted.height * 4) { }
    std::expected<void, std::string> copy(const graphics::UiSource& source) override {
        const auto* image = std::get_if<graphics::CpuImage>(&source);
        if (!image || image->width != size.width || image->height != size.height)
            return std::unexpected("not an image of this texture's size");
        for (std::uint32_t row = 0; row < size.height; ++row)
            std::memcpy(bytes.data() + std::size_t{row} * size.width * 4, image->pixels + std::size_t{row} * image->stride, std::size_t{size.width} * 4);
        return {};
    }
};
struct PixelFactory final : graphics::UiTextureFactory {
    std::expected<std::unique_ptr<graphics::UiTexture>, std::string> create(graphics::UiSize size) override {
        return std::make_unique<Pixels>(size);
    }
};

constexpr std::uint32_t red = 0xff0000, blue = 0x0000ff, green = 0x00ff00;

struct Loop {
    std::mutex                                     mutex;
    std::condition_variable                        woken;
    bool                                           due{true};
    std::optional<webfront::cef::OffscreenRuntime> runtime;

    void wake() {
        {
            std::lock_guard lock(mutex);
            due = true;
        }
        woken.notify_all();
    }
    template <typename Predicate>
    bool until(Predicate done, std::chrono::milliseconds timeout = 10s) {
        const auto limit = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < limit) {
            const auto sleep = runtime->pump();
            if (done())
                return true;
            std::unique_lock lock(mutex);
            woken.wait_for(lock, sleep, [&] {
                return due;
            });
            due = false;
        }
        return done();
    }
};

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

/// The parent of a process, 0 when it is gone (Linux).
int parentOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/stat");
    std::string   line;
    std::getline(file, line);           // not istreambuf_iterator: GCC 13 reports a null dereference inside it
    const auto name = line.rfind(')');  // the command's name may hold anything
    return name == std::string::npos || name + 4 >= line.size() ? 0 : std::atoi(line.c_str() + name + 4);
}

std::string commandLineOf(int process) {
    std::ifstream file("/proc/" + std::to_string(process) + "/cmdline", std::ios::binary);
    std::string   line;
    std::getline(file, line);  // the arguments are separated by zero bytes, which it keeps
    return line;
}

/// SIGKILLs the render processes this program started (Linux). They are what CEF's zygotes forked, and may still show
/// the zygote's command line: CEF was given a copy of argv, so a forked process cannot rewrite what /proc shows.
int killRenderers() {
    const auto zygote = [](const std::string& line) {
        return line.find("--type=zygote") != std::string::npos;
    };
    std::vector<int> found;
    for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
        const auto name = entry.path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos)
            continue;
        const int process = std::stoi(name);
        const int parent  = parentOf(process);
        if (parent <= 1 || !(commandLineOf(process).find("--type=renderer") != std::string::npos || zygote(commandLineOf(process)))
            || !zygote(commandLineOf(parent)))
            continue;
        for (int ancestor = parent; ancestor > 1; ancestor = parentOf(ancestor))
            if (ancestor == ::getpid()) {
                found.push_back(process);
                break;
            }
    }
    int killed = 0;
    for (const int process : found)
        killed += ::kill(process, SIGKILL) == 0;
    return killed;
}

constexpr const char* page = R"html(<!DOCTYPE html>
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

int run() {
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
    std::ofstream(root / "index.html") << page;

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
                                                          .profile = folder.path / "profile"});
    const std::string origin = "http://127.0.0.1:" + std::string(app.port());
    const auto        count  = [&] {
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

    graphics::UiTextureExchange exchange{std::make_shared<PixelFactory>(), {.composition = graphics::Composition::uiTextureUpload}};
    auto container = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, exchange, webfront::detail::BoundContentPolicy{origin + "/", {}});
    const graphics::Request wanted{
        .preferred = {graphics::Composition::uiTextureUpload, graphics::Presentation::nativeTarget, graphics::InputRouting::page}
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
        graphics::UiTextureExchange accelerated{std::make_shared<PixelFactory>()};
        auto other = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, accelerated, webfront::detail::BoundContentPolicy{origin + "/", {}});
        const auto refused = graphics::Session::attach(loop.runtime->executor(), other, {.capabilities = wanted, .url = origin + "/index.html"});
        require(!refused && refused.error().message.find("without acceleration") != std::string::npos,
                "the refusal does not give its reason: " + (refused ? std::string{} : refused.error().message));
        graphics::UiTextureExchange beside{std::make_shared<PixelFactory>(), {.composition = graphics::Composition::adjacentViewport}};
        auto adjacent = std::make_shared<webfront::cef::OffscreenContainer>(*loop.runtime, beside, webfront::detail::BoundContentPolicy{origin + "/", {}});
        require(adjacent->offer().configurations.empty(), "a composition a windowless view cannot give was offered");
        const auto foreign = graphics::Session::attach(loop.runtime->executor(), container, {.capabilities = wanted, .url = "http://example.invalid/"});
        require(!foreign && foreign.error().error == graphics::AttachError::hostFailure, "a URL outside the policy was mounted");
    }

    // A first page that cannot be loaded is reported, and nothing is offered for it.
    {
        const std::string nowhere = "http://127.0.0.1:1/";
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
    require(killRenderers() > 0, "no render process was found");
    require(loop.until([&] {
        return !container->failure().empty();
    }),
            "the death of the render process was not reported");
    require(!exchange.acquire().has_value(), "an image of a dead page is still offered");
    require(session->remount(container).has_value(), "the view was not remounted");
    require(container->hostSurface({.handle = &windowSurface, .geometry = geometry}).has_value(), "the surface was refused after the crash");
    require(loop.until(
                [&] {
                    return count() == 3 && look(exchange).colour == red;
                },
                30s),
            "no image of the remounted view");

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

int main() {
    try {
        webfront::cef::initialize();
        return run();
    } catch (const webfront::cef::CEFSubprocessExit& exit) {
        return exit.exit_code();
    } catch (const std::exception& error) {
        std::cerr << "CEF off-screen: " << error.what() << '\n';
        return 1;
    }
}
