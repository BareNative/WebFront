// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: Composes the interface of a windowless view over the frames of the Metal scene engine, in the same image.
// Thread: worker-safe | Alloc: unrestricted
// LLM: given to MetalSceneEngine::drawOver(); a frame of the exchange is held until the GPU is done with the image that shows it

#pragma once

#include "InterfaceCapture.hpp"
#include "MetalInterfaceTexture.hpp"
#include "MetalScene.hpp"
#include <webfront/components/graphics/UiTexture.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace nativerender {

class MetalInterfaceOverlay {
    struct State {
        id                                                   device{nullptr};
        id                                                   pipeline{nullptr};
        std::mutex                                           mutex{};
        std::optional<webfront::graphics::UiTextureExchange> exchange{};  ///< Under `mutex`.
        ComposedCapture                                      latest{};    ///< Under `mutex`.
        std::atomic<bool>                                    captures{false};

        State()                        = default;
        State(const State&)            = delete;
        State& operator=(const State&) = delete;
        ~State() {
            metal::send<void>(pipeline, "release");
            metal::send<void>(device, "release");
        }
    };
    /// What one image uses, destroyed once the GPU is done with it: the frame then goes back to the exchange.
    struct Use {
        std::shared_ptr<State>      state;
        webfront::graphics::UiFrame frame;
        ComposedCapture             capture{};
        id                          scene{nullptr}, composed{nullptr};  ///< Copies the CPU reads, when captures are kept.

        Use(std::shared_ptr<State> owner, webfront::graphics::UiFrame shown) : state(std::move(owner)), frame(std::move(shown)) { }
        Use(const Use&)            = delete;
        Use& operator=(const Use&) = delete;
        ~Use() {
            if (scene && composed) {
                const auto count = static_cast<std::size_t>(capture.width) * capture.height;
                for (const auto& [from, to] : {
                         std::pair{   scene,    &capture.scene},
                         std::pair{composed, &capture.composed}
                }) {
                    const auto* pixels = metal::send<const std::uint32_t*>(from, "contents");
                    to->assign(pixels, pixels + count);
                }
                const std::scoped_lock lock{state->mutex};
                state->latest = std::move(capture);
            }
            metal::send<void>(scene, "release");
            metal::send<void>(composed, "release");
        }
        /// A copy of the image as it is now, for the CPU.
        [[nodiscard]] id keep(id commands, id buffer) const {
            const auto bytes = static_cast<unsigned long>(capture.width) * capture.height * 4UL;
            const auto copy  = metal::send(state->device, "newBufferWithLength:options:", bytes, 0UL);
            const auto blit  = metal::send(commands, "blitCommandEncoder");
            if (copy)
                metal::send<void, id, unsigned long, id, unsigned long, unsigned long>(blit,
                                                                                       "copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:",
                                                                                       buffer,
                                                                                       0UL,
                                                                                       copy,
                                                                                       0UL,
                                                                                       bytes);
            metal::send<void>(blit, "endEncoding");
            return copy;
        }
    };

    std::shared_ptr<State> state{std::make_shared<State>()};

public:
    /// Makes the pipeline on the engine's `id<MTLDevice>`. Why it cannot, empty when it can. Once, before anything else.
    [[nodiscard]] std::string prepare(id device) {
        const metal::Pool scope;
        state->device = metal::send(device, "retain");
        std::string why;
        state->pipeline = metal::makeInterfacePipeline(device, why);
        return why;
    }
    /// The interface of the next frames; empty for the scene alone. Any thread.
    void compose(std::optional<webfront::graphics::UiTextureExchange> exchange) {
        const std::scoped_lock lock{state->mutex};
        state->exchange = std::move(exchange);
    }
    /// Whether the composed images are read back: for the checks, never while measuring.
    void keepCaptures(bool keep) {
        state->captures = keep;
    }
    /// The latest composed image the GPU finished.
    [[nodiscard]] ComposedCapture capture() const {
        const std::scoped_lock lock{state->mutex};
        return state->latest;
    }

    /// For MetalSceneEngine::drawOver(). Nothing is drawn, and the scene is alone, while the interface has no image to show.
    [[nodiscard]] std::shared_ptr<void> operator()(id commands, id buffer, int width, int height) const {
        std::optional<webfront::graphics::UiTextureExchange> exchange;
        {
            const std::scoped_lock lock{state->mutex};
            exchange = state->exchange;
        }
        if (!exchange)
            return nullptr;
        auto frame = exchange->acquire();
        if (!frame || frame->validity() == webfront::graphics::UiValidity::stale || !frame->page())
            return nullptr;
        auto use            = std::make_shared<Use>(state, std::move(*frame));
        use->capture.width  = static_cast<std::uint32_t>(width);
        use->capture.height = static_cast<std::uint32_t>(height);
        const bool keep     = state->captures;
        if (keep)
            use->scene = use->keep(commands, buffer);
        const auto draw = [&](webfront::graphics::UiTexture& texture, std::int32_t left, std::int32_t top) {
            metal::drawInterface(commands, state->pipeline, buffer, width, height, static_cast<MetalInterfaceTexture&>(texture).sampled(), left, top);
        };
        draw(*use->frame.page(), 0, 0);
        use->capture.interfaceSize = use->frame.size();
        // The place first: a list that closes in between leaves no texture, and one that is drawn is where it was shown.
        const auto place = use->frame.popupRect();
        if (auto* popup = use->frame.popup()) {
            draw(*popup, place.x, place.y);
            use->capture.popup = place;
        }
        if (keep)
            use->composed = use->keep(commands, buffer);
        return use;
    }
};

}  // namespace nativerender
