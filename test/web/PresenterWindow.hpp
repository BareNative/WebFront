// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: The common scene window shown by a presenter of the library: what the tests of the Vulkan and Metal presenters share (ADR-034, #1192).
// Thread: ui-loop | Alloc: unrestricted
// LLM: a Stage has shown() (the presenter), probe(), presentAs() and present(lease, width, height, done), which draws the four quarters

#pragma once

#include "../driver/TestFrontend.hpp"
#include <webfront/components/graphics/NotPresented.hpp>
#include <webfront/frontend/SceneWindow.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace presentertest {

namespace gfx   = webfront::graphics;
namespace scene = webfront::scene;
using App       = webfront::WebFrontWithFrontend<webfront::frontend::ServerOnlyFrontend>;
using namespace std::chrono_literals;

struct Skip {
    std::string why;
};

inline void require(bool condition, const std::string& what) {
    if (!condition)
        throw std::runtime_error(what);
}

template <typename Turn, typename Done>
bool until(Turn&& turn, Done&& done, std::chrono::milliseconds within = 10s) {
    for (const auto limit = std::chrono::steady_clock::now() + within; !done();) {
        if (std::chrono::steady_clock::now() >= limit)
            return false;
        turn();
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

/// 0xRRGGBB of the four quarters of a frame: a copy that turns, crops or swaps anything shows.
inline constexpr std::array<std::uint32_t, 4> quarters{0xE02020, 0x20C040, 0x2040E0, 0xE0C020};

inline bool sameColour(std::uint32_t found, std::uint32_t wanted) {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 24)
            return false;
    return true;
}

/// The window of the system, with the images imported where that is proved, or copied when `copy`.
template <typename Stage>
int presentInWindow(bool copy) {
    Stage            stage;
    auto&            presenter = stage.shown();
    std::atomic<int> embedded{0};
    App              app{webfront::WebFrontConfig{.port = "0"}};
    app.onUIStarted([&](App::UI ui) {
        if (ui.isEmbeddedView())
            ++embedded;
        ui.addScript("document.body.innerHTML = ''; document.documentElement.style.background = document.body.style.background = '#101010';");
    });
    app.start();

    scene::Options options;
    options.width           = 900;
    options.height          = 520;
    options.panelWidth      = 300;
    options.url             = "http://127.0.0.1:" + std::string(app.port()) + "/";
    options.proofs          = app.viewProofs();
    options.cpuCopyFallback = true;
    if (!copy)
        options.importProbe = stage.probe();
    auto opened = scene::Window::open(std::move(options));
    if (!opened) {
        for (const std::string_view missing : {"Metal device", "WebView2 runtime"})
            if (opened.error().reason.find(missing) != std::string::npos)
                throw Skip{opened.error().reason};
        throw std::runtime_error("the window was not opened, step " + std::string(toString(opened.error().step)) + ": " + opened.error().reason);
    }
    auto& view = *opened;
    for (const auto& refused : view.refused())
        std::cout << toString(refused.step) << ": " << refused.reason << '\n';
    stage.presentAs(view.configuration().presentation);
    std::cout << "presentation " << toString(view.configuration().presentation) << '\n';

    // The loop of an engine: it borrows, draws at the size of the surface and gives its image.
    std::atomic<bool>          stop{false};
    std::atomic<std::uint64_t> given{0}, back{0};
    std::string                broken;
    std::thread                loop{[&, surface = view.surface()] {
        const scene::EngineThread scope;
        try {
            for (std::uint64_t seen = 0; !stop;) {
                auto lease = surface.borrow();
                if (!lease) {
                    seen = surface.wait(seen, 20ms).revision;
                    continue;
                }
                const auto pixels = surface.snapshot().geometry.value_or(gfx::Geometry{}).pixels();
                if (pixels.width <= 0 || pixels.height <= 0)
                    continue;
                const auto shown = stage.present(std::move(*lease), static_cast<std::uint32_t>(pixels.width), static_cast<std::uint32_t>(pixels.height), [&] {
                    ++back;
                });
                if (shown)
                    ++given;
                else if (!shown.error().transient)
                    throw std::runtime_error("a frame failed: " + shown.error().reason);
                std::this_thread::sleep_for(4ms);
            }
        } catch (const std::exception& error) {
            broken = error.what();
            stop   = true;
        }
    }};
    const auto                 turn = [&] {
        view.pump();
    };
    std::string found;
    const auto  drawn = [&] {
        const auto content  = view.renderContent(1s);
        const auto geometry = view.surface().snapshot().geometry;
        if (!content || !geometry) {
            found = content ? "no geometry" : content.error();
            return false;
        }
        const int  width = static_cast<int>(geometry->bounds.width), height = static_cast<int>(geometry->bounds.height);
        const auto at = [&](int x, int y) {
            return content->at(x, y);
        };
        const std::array read{at(width / 4, height / 4), at(width * 3 / 4, height / 4), at(width / 4, height * 3 / 4), at(width * 3 / 4, height * 3 / 4)};
        found     = std::to_string(width) + "x" + std::to_string(height);
        bool same = true;
        for (std::size_t quarter = 0; quarter < read.size(); ++quarter) {
            found += " " + std::to_string(read[quarter] & 0xFFFFFF);
            same   = same && sameColour(read[quarter], quarters[quarter]);
        }
        return same;
    };
    std::exception_ptr failure;
    try {
        require(until(turn, drawn), "the frame of the engine is not in the window: " + found + "; " + presenter.lastFailure() + broken);
        std::cout << "frame of " << found << '\n';
        const auto before = view.surface().snapshot().geometry->bounds;
        view.native().resize(static_cast<int>(before.width) - 140, static_cast<int>(before.height) - 90);
        require(until(turn,
                      [&] {
                          const auto now = view.surface().snapshot().geometry;
                          return now && now->bounds.width < before.width && now->bounds.height < before.height;
                      }),
                "the window was not resized");
        require(until(turn, drawn), "the frame of the engine is not in the window once resized: " + found + "; " + presenter.lastFailure() + broken);
        std::cout << "then of " << found << '\n';

        // The surface goes and another comes, with frames in flight.
        const auto lost = view.surface().snapshot().generation;
        view.native().dropTarget("the target was destroyed");
        require(until(turn,
                      [&] {
                          const auto now = view.surface().snapshot();
                          return now.generation > lost && now.presentable();
                      }),
                "the surface did not come back");
        const auto shown = presenter.statistics().presented;
        require(until(turn,
                      [&] {
                          return presenter.statistics().presented > shown + 3;
                      }),
                "the presenter did not follow the new surface: " + presenter.lastFailure() + broken);
        require(until(turn, drawn), "the frame of the engine is not in the new surface: " + found + "; " + presenter.lastFailure() + broken);

        // The window closes under an engine that draws. The presenter gives back by itself what it kept between two frames.
        view.close();
        stop = true;
        presenter.stop();
        loop.join();
        require(view.shutdown(5s), "the surface did not come back from the presenter");
        require(until(turn,
                      [&] {
                          return back == given;
                      }),
                "an image did not come back to the engine");
        require(broken.empty(), broken);
    } catch (...) {
        failure = std::current_exception();
    }
    stop = true;
    presenter.stop();
    if (loop.joinable())
        loop.join();
    const auto counts = presenter.statistics();
    std::cout << counts.presented << " presented, " << counts.dropped << " dropped, " << counts.failed << " failed, " << counts.surfaces << " swapchains\n";
    if (failure)
        std::rethrow_exception(failure);
    require(counts.failed == 0 && counts.presented > 0, "a frame failed: " + presenter.lastFailure());
    return 0;
}

}  // namespace presentertest
