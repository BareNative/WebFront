// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The Metal engine of the common stage: it ray traces the Boing Ball in buffers of its own and gives them to the library's presenter.
// Thread: worker-safe | Alloc: unrestricted
// LLM: no layer nor drawable here: MetalPresenter has them (ADR-034); the interface of VulkanSceneEngine, so the stage is the same source

// The engine that presents by itself is MetalEngine.hpp.

#pragma once

#include "Engine.hpp"
#include "GlassPanel.hpp"
#include "MetalScene.hpp"
#include "SceneControls.hpp"
#include <webfront/components/graphics/ImageSink.hpp>
#include <webfront/components/graphics/MetalPresenter.hpp>

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nativerender {

class MetalSceneEngine final : public Engine {
public:
    MetalSceneEngine() = default;
    ~MetalSceneEngine() override {
        interrupt();
        presenter.reset();  // waits for its frames: nothing reads the buffers any more
        for (auto& slot : slots)
            for (const auto each : {slot.buffer, slot.copy, slot.commands})
                metal::send<void>(each, "release");
        metal::send<void>(glassPipeline, "release");
        metal::send<void>(pipeline, "release");
        metal::send<void>(queue, "release");
        metal::send<void>(device, "release");
    }

    /// Makes the queue, the pipeline and the presenter. Why this machine cannot, empty when it can. Once, before anything else.
    [[nodiscard]] std::string prepare() {
        const metal::Pool scope;
        device = metal::systemDevice();
        if (!device)
            return "there is no Metal device on this machine";
        queue = metal::send(device, "newCommandQueue");
        std::string reason;
        pipeline      = metal::makeScenePipeline(device, reason);
        glassPipeline = pipeline ? metal::makeGlassPipeline(device, reason) : nullptr;
        if (!glassPipeline)
            return reason;
        auto made = webfront::graphics::MetalPresenter::create(queue);
        if (!made)
            return made.error();
        presenter.emplace(std::move(*made));
        return {};
    }
    [[nodiscard]] std::string deviceName() const {
        const metal::Pool scope;
        const auto        text = metal::send<const char*>(metal::send(device, "name"), "UTF8String");
        return text ? text : "";
    }
    /// A window of macOS or a view of iOS is a native target: there is nothing to prove nor to choose.
    [[nodiscard]] webfront::graphics::ImportProbe importProbe() const {
        return {};
    }
    void presentAs(webfront::graphics::Presentation) { }

    /// Draws over the image of a frame, B, G, R, A in `buffer`, with commands of the frame's own. What it returns is kept until the GPU
    /// is done with the frame, then destroyed on any thread.
    using Overlay = std::function<std::shared_ptr<void>(id commands, id buffer, int width, int height)>;
    /// What the next frames are drawn under; empty for the scene alone. Any thread; called on that of the frames.
    void drawOver(Overlay draw) {
        const std::scoped_lock lock{mutex};
        overlay = std::move(draw);
    }
    /// The `id<MTLDevice>` of the engine, once prepared.
    [[nodiscard]] id nativeDevice() const noexcept {
        return device;
    }

    /// The panels of the page under which the next frames have frosted glass. Any thread.
    void setGlass(std::vector<GlassPanel> panels) {
        const std::scoped_lock lock{mutex};
        glass = std::move(panels);
    }
    [[nodiscard]] std::vector<GlassPanel> glassUnder() const {
        const std::scoped_lock lock{mutex};
        return glass;
    }

    void submitTo(const Frame& frame, webfront::graphics::Lease lease, std::function<void()> done) override {
        const auto index = freeSlot();
        if (!index)
            return done();
        auto&                 slot  = slots[*index];
        const auto            width = static_cast<std::uint32_t>(frame.ball.width), height = static_cast<std::uint32_t>(frame.ball.height);
        std::shared_ptr<void> held;
        if (width == 0 || height == 0 || !record(slot, frame, false, &held)) {
            fail("the frame could not be drawn");
            giveBack(*index);
            return done();
        }
        // The same queue as the presenter's, which copies the buffer after this command.
        const auto shown = presenter->present(std::move(lease),
                                              webfront::graphics::MetalBuffer{.buffer = slot.buffer, .width = width, .height = height},
                                              [this, index = *index, scene = frame.ball, held, done]() mutable {
                                                  held.reset();
                                                  {
                                                      const std::scoped_lock lock{mutex};
                                                      latest = scene;
                                                  }
                                                  giveBack(index);
                                                  done();
                                              });
        if (!shown) {  // its reason stays in the presenter
            if (held)  // drawn all the same: what the overlay lent is still read
                metal::send<void>(slot.commands, "waitUntilCompleted");
            giveBack(*index);
            done();
        }
    }
    void interrupt() noexcept override {
        {
            const std::scoped_lock lock{mutex};
            interrupted = true;
        }
        changed.notify_all();
        if (presenter)
            presenter->stop();
    }

    /// The pixels of `frame` (B, G, R, A in memory order) as the shader draws them, to compare them with the reference.
    [[nodiscard]] std::expected<std::vector<std::uint32_t>, std::string> renderToMemory(const Frame& frame) {
        const auto index = freeSlot();
        if (!index)
            return std::unexpected("the engine is stopped");
        auto&                      slot = slots[*index];
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(frame.ball.width) * static_cast<std::size_t>(frame.ball.height));
        const bool                 read = record(slot, frame, true);
        if (read)
            std::memcpy(pixels.data(), metal::send<void*>(slot.buffer, "contents"), pixels.size() * sizeof(std::uint32_t));
        giveBack(*index);
        if (!read)
            return std::unexpected("the frame could not be drawn");
        return pixels;
    }

    [[nodiscard]] webfront::graphics::PresenterStatistics statistics() const {
        return presenter->statistics();
    }
    /// Frames that were neither shown nor dropped for a reason of the window.
    [[nodiscard]] std::uint64_t failedFrames() const {
        const std::scoped_lock lock{mutex};
        return presenter->statistics().failed + failures;
    }
    [[nodiscard]] std::string lastFailure() const {
        const std::scoped_lock lock{mutex};
        return why.empty() ? presenter->lastFailure() : why;
    }
    /// The scene of the latest frame that was shown.
    [[nodiscard]] std::optional<boing::Scene> presentedScene() const {
        const std::scoped_lock lock{mutex};
        return latest;
    }

private:
    struct Slot {
        id          buffer{nullptr};
        id          copy{nullptr};  ///< Of the image, for the glass: only once a panel needs it.
        std::size_t bytes{0};
        bool        readable{false};
        bool        busy{false};        ///< Under `mutex`: lent to the presenter.
        id          commands{nullptr};  ///< Of the latest image.
    };

    /// A slot nobody uses, waited for; nothing once the engine is interrupted.
    [[nodiscard]] std::optional<std::size_t> freeSlot() {
        std::unique_lock           lock{mutex};
        std::optional<std::size_t> found;
        changed.wait(lock, [&] {
            for (std::size_t index = 0; index < slots.size() && !found; ++index)
                if (!slots[index].busy)
                    found = index;
            return interrupted || found.has_value();
        });
        if (interrupted)
            return std::nullopt;
        slots[*found].busy = true;
        return found;
    }
    void giveBack(std::size_t index) {
        {
            const std::scoped_lock lock{mutex};
            slots[index].busy = false;
        }
        changed.notify_all();
    }
    void fail(std::string reason) {
        const std::scoped_lock lock{mutex};
        ++failures;
        why = std::move(reason);
    }

    /// Commits the drawing of `frame` in the buffer of the slot, and waits for it when it is to be read. A buffer that is replaced stays
    /// alive in the command buffers that use it.
    [[nodiscard]] bool record(Slot& slot, const Frame& frame, bool readable, std::shared_ptr<void>* held = nullptr) {
        const metal::Pool scope;
        const auto        bytes = static_cast<std::size_t>(frame.ball.width) * static_cast<std::size_t>(frame.ball.height) * 4;
        if (!slot.buffer || slot.bytes != bytes || slot.readable != readable) {
            metal::send<void>(std::exchange(slot.buffer, nullptr), "release");
            metal::send<void>(std::exchange(slot.copy, nullptr), "release");
            // MTLResourceStorageModeShared, or Private: the CPU never sees the pixels of a frame that is shown.
            slot.buffer   = metal::send(device, "newBufferWithLength:options:", static_cast<unsigned long>(bytes), readable ? 0UL : 2UL << 4);
            slot.bytes    = bytes;
            slot.readable = readable;
        }
        const auto panels = glassPasses(glassUnder(), static_cast<std::uint32_t>(frame.ball.width), static_cast<std::uint32_t>(frame.ball.height));
        if (!panels.empty() && !slot.copy) {
            slot.copy = metal::send(device, "newBufferWithLength:options:", static_cast<unsigned long>(bytes), 2UL << 4);
            if (!slot.copy)
                return false;
        }
        const auto commands = slot.buffer ? metal::send(queue, "commandBuffer") : nullptr;
        if (!commands)
            return false;
        metal::drawScene(commands, pipeline, slot.buffer, frame, frame.ball.width, frame.ball.height);
        metal::drawGlass(commands, glassPipeline, slot.buffer, slot.copy, panels);
        if (held) {
            Overlay draw;
            {
                const std::scoped_lock lock{mutex};
                draw = overlay;
            }
            if (draw)
                *held = draw(commands, slot.buffer, frame.ball.width, frame.ball.height);
        }
        metal::send<void>(std::exchange(slot.commands, metal::send(commands, "retain")), "release");
        metal::send<void>(commands, "commit");
        if (!readable)
            return true;
        metal::send<void>(commands, "waitUntilCompleted");
        return metal::send<unsigned long>(commands, "status") == 4UL;  // MTLCommandBufferStatusCompleted
    }

    id                  device{nullptr};
    id                  queue{nullptr};
    id                  pipeline{nullptr};
    id                  glassPipeline{nullptr};
    std::array<Slot, 3> slots{};

    mutable std::mutex          mutex{};
    std::condition_variable     changed{};
    bool                        interrupted{false};
    std::uint64_t               failures{0};
    std::string                 why{};
    std::optional<boing::Scene> latest{};
    std::vector<GlassPanel>     glass{};
    Overlay                     overlay{};

    std::optional<webfront::graphics::MetalPresenter> presenter{};
};

}  // namespace nativerender
