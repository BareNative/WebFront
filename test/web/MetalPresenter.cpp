// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: The Metal presenter, driven by a small engine of its own: into a layer without a window, then into the common scene window (ADR-034, #1192).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes layer, window, window-buffer; macOS only; the engine lends its queue and never presents; exit 77 without a Metal device

#include "PresenterWindow.hpp"
#include <webfront/components/graphics/MetalPresenter.hpp>
#include <webfront/components/graphics/TestHost.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace gfx = webfront::graphics;
using namespace std::chrono_literals;
using namespace presentertest;
using webfront::frontend::detail::objc::send;
using webfront::frontend::detail::objc::type;

/// An engine that knows nothing of windows: its device, its queue, and frames made of four quarters.
class Engine {
    struct Region {  // MTLRegion
        std::array<unsigned long, 3> origin, size;
    };
    std::map<std::pair<std::uint32_t, std::uint32_t>, id> textures, buffers;

    static std::vector<std::uint32_t> pixels(std::uint32_t width, std::uint32_t height, std::uint32_t row) {
        std::vector<std::uint32_t> result(std::size_t{row} * height, 0xFFFF00FFU);
        for (std::uint32_t y = 0; y < height; ++y)
            for (std::uint32_t x = 0; x < width; ++x)
                result[std::size_t{y} * row + x] = 0xFF000000U | quarters[(y * 2 / height) * 2 + x * 2 / width];
        return result;
    }

public:
    id device{webfront::frontend::cocoasurface::detail::systemMetalDevice()};
    id queue{nullptr};

    Engine() {
        if (!device)
            throw Skip{"no Metal device on this machine"};
        queue = send(device, "newCommandQueue");
    }
    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;
    ~Engine() {
        for (const auto* made : {&textures, &buffers})
            for (const auto& [size, object] : *made)
                send<void>(object, "release");
        send<void>(queue, "release");
        send<void>(device, "release");
    }
    /// Never written again: the frames in flight may share it.
    [[nodiscard]] gfx::MetalTexture texture(std::uint32_t width, std::uint32_t height, unsigned long format = 80) {
        auto& made = textures[{width, height}];
        if (!made) {
            const auto descriptor = send<id, unsigned long, unsigned long, unsigned long, BOOL>(type("MTLTextureDescriptor"),
                                                                                                "texture2DDescriptorWithPixelFormat:width:height:mipmapped:",
                                                                                                format,
                                                                                                width,
                                                                                                height,
                                                                                                false);
            made                  = send(device, "newTextureWithDescriptor:", descriptor);
            const auto from       = pixels(width, height, width);
            send<void, Region, unsigned long, const void*, unsigned long>(made,
                                                                          "replaceRegion:mipmapLevel:withBytes:bytesPerRow:",
                                                                          Region{
                                                                              {    0,      0, 0},
                                                                              {width, height, 1}
            },
                                                                          0UL,
                                                                          from.data(),
                                                                          width * 4UL);
        }
        return {.texture = made};
    }
    [[nodiscard]] gfx::MetalBuffer buffer(std::uint32_t width, std::uint32_t height) {
        auto& made = buffers[{width, height}];
        if (!made) {
            const auto from = pixels(width, height, width + 16);
            made = send<id, const void*, unsigned long, unsigned long>(device, "newBufferWithBytes:length:options:", from.data(), from.size() * 4, 0UL);
        }
        return {.buffer = made, .width = width, .height = height, .rowLength = width + 16};
    }
};

gfx::MetalPresenter presenterOf(Engine& engine, gfx::MetalPresenter::Options options = {}) {
    auto made = gfx::MetalPresenter::create(engine.queue, options);
    require(made.has_value(), made ? "" : "no presenter: " + made.error());
    return std::move(*made);
}

/// No window: what the presenter takes, refuses and gives back.
int layer() {
    Engine                 engine;
    const auto             target = send(send(type("CAMetalLayer"), "alloc"), "init");  // no device: the presenter gives it the engine's
    gfx::testing::TestLoop loop;
    const auto             container = gfx::testing::TestContainer::make();
    auto                   attached  = gfx::Session::attach(loop.executor(), container, {});
    require(attached.has_value(), "the session was not attached");
    const auto announce = [&](gfx::SurfaceKind kind) {
        auto surface      = container->makeSurface();
        surface.kind      = kind;
        surface.handle    = target;
        const auto events = container->events();
        require(events != nullptr, "nothing watches the container");
        const auto generation = events->surfaceAvailable(std::move(surface));
        require(generation.has_value(), "the surface was refused");
        return *generation;
    };
    auto       generation = announce(gfx::SurfaceKind::cocoaLayer);
    const auto surface    = attached->surface();
    const auto borrow     = [&] {
        auto lease = surface.borrow();
        require(lease.has_value(), "the surface could not be borrowed");
        return std::move(*lease);
    };
    const auto idle = [&] {
        loop.runUntilIdle();
    };
    {
        auto             presenter = presenterOf(engine, {.framesInFlight = 1});
        std::atomic<int> chained{0};
        // Each frame is presented by the end of the previous one: textures, buffers, and a size that changes.
        std::function<void()> next = [&] {
            const int  frame = ++chained;
            const auto width = frame < 3 ? 64U : 48U;
            if (frame < 6
                && !(frame % 2 == 0 ? presenter.present(borrow(), engine.buffer(width, 40), next)
                                    : presenter.present(borrow(), engine.texture(width, 40), next)))
                chained = -100;
        };
        const auto first = presenter.present(borrow(), engine.texture(64, 40), next);
        if (!first && first.error().transient) {
            std::cout << "NOT VERIFIED: this session gives no drawable to a layer without a window: " << first.error().reason << '\n';
            require(presenter.statistics().dropped == 1, "the drop is not counted");
        } else {
            require(first.has_value(), first ? "" : "the first frame was refused: " + first.error().reason);
            require(until(idle,
                          [&] {
                              return chained == 6;
                          }),
                    "the end of a frame cannot present the next one: " + presenter.lastFailure());
            require(presenter.statistics().presented == 6 && presenter.statistics().failed == 0, "the frames are not counted as they went");
            const auto size = send<CGSize>(target, "drawableSize");
            require(size.width == 48 && size.height == 40 && send(target, "device") == engine.device, "the layer does not follow the engine");
        }
        const auto failed = presenter.statistics().failed;
        const auto red    = presenter.present(borrow(), engine.texture(8, 8, 70), {});  // MTLPixelFormatRGBA8Unorm
        require(!red && !red.error().transient && !presenter.present(borrow(), gfx::MetalTexture{}, {}) && !presenter.present(borrow(), gfx::MetalBuffer{}, {}),
                "a frame that cannot be shown was taken");
        require(presenter.statistics().failed == failed + 3, "the failures are not counted");

        auto stale = borrow();
        require(container->loseSurface(generation), "the surface was not lost");
        const auto late = presenter.present(std::move(stale), engine.texture(64, 40), {});
        require(!late && late.error().transient, "a revoked surface was drawn into");
        generation    = announce(gfx::SurfaceKind::win32Window);
        const auto no = presenter.present(borrow(), engine.texture(64, 40), {});
        require(!no && !no.error().transient, "a surface of another system was drawn into");
        require(container->loseSurface(generation), "the surface was not lost");
        generation = announce(gfx::SurfaceKind::cocoaLayer);
        presenter.stop();
        const auto stopped = presenter.present(borrow(), engine.texture(64, 40), {});
        require(!stopped && stopped.error().transient, "a stopped presenter presents");
    }
    require(container->loseSurface(generation), "the surface was not lost");
    require(until(idle,
                  [&] {
                      return container->resources().surfaces == 0;
                  }),
            "a lease did not come back");
    require(!gfx::MetalPresenter::create(nullptr), "a presenter was made of nothing");
    send<void>(target, "release");
    return 0;
}

/// What the window asks of the engine and of its presenter.
template <bool fromBuffer>
class Stage {
    Engine              engine{};
    gfx::MetalPresenter presenter{presenterOf(engine)};

public:
    [[nodiscard]] gfx::ImportProbe probe() const {
        return {};
    }
    void                                                 presentAs(gfx::Presentation) { }
    [[nodiscard]] std::expected<void, gfx::NotPresented> present(gfx::Lease lease, std::uint32_t width, std::uint32_t height, std::function<void()> done) {
        if constexpr (fromBuffer)
            return presenter.present(std::move(lease), engine.buffer(width, height), std::move(done));
        else
            return presenter.present(std::move(lease), engine.texture(width, height), std::move(done));
    }
    [[nodiscard]] gfx::MetalPresenter& shown() {
        return presenter;
    }
};

}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    try {
        if (mode == "layer")
            return layer();
        if (mode == "window")
            return presentInWindow<Stage<false>>(false);
        if (mode == "window-buffer")
            return presentInWindow<Stage<true>>(false);
        std::cerr << "usage: metal_presenter <layer|window|window-buffer>\n";
        return 2;
    } catch (const Skip& skip) {
        std::cout << "skipped: " << skip.why << '\n';
        return 77;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
}
