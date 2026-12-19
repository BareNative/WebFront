// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — components/graphics
// Role: The proof of shared images (ADR-031, section 11.6): a test image the page paints, imported by the engine and read back, checked colour by colour.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional component, no graphics SDK nor browser type; the proof runs apart from the interface's view and never waits for it

// `Composition::uiTexture` is provisional on a machine nobody qualified (NVIDIA, Intel, two GPUs) until a test image went
// through the engine. The adapter paints it in a small view opened at the same time as the interface's, so the start of the
// interface does not wait; the application asks `UiTextureExchange::proofState()` and takes the fallback it listed when the
// proof is refused:
// @code
// auto proof = graphics::proveSharedImage(exchange, image);    // adapter, during the test view's paint
// if (!proof) {}                                               // refused: proofState() is `refused`, proofCause() says why
// @endcode

#pragma once

#include "UiTexture.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <optional>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace webfront::graphics {

/// The test image is painted at this size, in pixels: four flat quadrants.
inline constexpr UiSize uiProofSize{64, 64};

/// What each channel may differ by between the expected colour and the colour read back. The engine converts nothing, but
/// the browser's compositor may round (the tolerance of the real-browser test, docs/INTERFACE_TEXTURE.md).
inline constexpr int uiProofTolerance = 2;

/// @brief An opaque colour, as the page paints it in sRGB.
struct UiProofColour {
    std::uint8_t red{0};
    std::uint8_t green{0};
    std::uint8_t blue{0};
};

/// The quadrants of the test image, in reading order: top left, top right, bottom left, bottom right. Distinct on every
/// channel, so a swap of red and blue, or an alpha taken for a colour, shows.
inline constexpr std::array<UiProofColour, 4> uiProofColours{
    {
     {220, 40, 30},
     {30, 200, 60},
     {40, 60, 230},
     {240, 220, 40},
     }
};

/// The page the test view loads: one `data:` URL, with no script and no network.
[[nodiscard]] inline std::string uiProofUrl() {
    const auto colour = [](const UiProofColour& value) {
        return std::format("rgb({},{},{})", value.red, value.green, value.blue);
    };
    // No `#` and no `%`, the only characters a data URL would need to escape.
    return std::format("data:text/html,<!doctype html><meta charset=utf-8><body style=\"margin:0;width:64px;height:64px;overflow:hidden;display:grid;"
                       "grid-template:32px 32px/32px 32px\"><i style=\"background:{}\"></i><i style=\"background:{}\"></i>"
                       "<i style=\"background:{}\"></i><i style=\"background:{}\"></i>",
                       colour(uiProofColours[0]),
                       colour(uiProofColours[1]),
                       colour(uiProofColours[2]),
                       colour(uiProofColours[3]));
}

/// Checks the pixels read back from the engine's texture: the centre of each quadrant, and its alpha. The quadrants are
/// compared apart from their edges, which the compositor may filter.
[[nodiscard]] inline std::expected<void, std::string> checkUiProofPixels(const UiPixels& pixels, int tolerance = uiProofTolerance) {
    if (pixels.size != uiProofSize)
        return std::unexpected(std::format("the test image came back at {} x {} instead of {} x {}",
                                           pixels.size.width,
                                           pixels.size.height,
                                           uiProofSize.width,
                                           uiProofSize.height));
    if (pixels.stride < std::size_t{uiProofSize.width} * 4
        || pixels.bytes.size() < pixels.stride * (uiProofSize.height - 1) + std::size_t{uiProofSize.width} * 4)
        return std::unexpected(std::string("the test image was read back with too few bytes"));
    constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 4> centres{
        {{16, 16}, {48, 16}, {16, 48}, {48, 48}}
    };
    static constexpr std::array<std::string_view, 4> names{"top left", "top right", "bottom left", "bottom right"};
    for (std::size_t quadrant = 0; quadrant < centres.size(); ++quadrant) {
        const auto* at       = pixels.bytes.data() + centres[quadrant].second * pixels.stride + centres[quadrant].first * 4;
        const bool  bgra     = pixels.format == UiPixelFormat::bgra8;
        const int   got[3]   = {at[bgra ? 2 : 0], at[1], at[bgra ? 0 : 2]};
        const auto& expected = uiProofColours[quadrant];
        const int   want[3]  = {expected.red, expected.green, expected.blue};
        for (int channel = 0; channel < 3; ++channel)
            if (std::abs(got[channel] - want[channel]) > tolerance)
                return std::unexpected(std::format("the {} quadrant of the test image is ({}, {}, {}) instead of ({}, {}, {})",
                                                   names[quadrant],
                                                   got[0],
                                                   got[1],
                                                   got[2],
                                                   want[0],
                                                   want[1],
                                                   want[2]));
        if (at[3] < 255 - tolerance)
            return std::unexpected(std::format("the {} quadrant of the test image is not opaque (alpha {})", names[quadrant], at[3]));
    }
    return {};
}

/// Imports `source`, the image the browser lent for the test view, into a texture of the engine, reads it back and checks its
/// colours; the exchange's proof becomes `confirmed` or `refused` with the cause, which is also returned. The texture is
/// destroyed here, before returning, and nothing of `source` is kept. Never call it under a lock of the engine.
///
/// A browser may paint its blank document before the page it was given: with `lastChance` false, wrong colours are returned
/// without settling the proof (it stays `pending`) so that the caller asks for another paint; every other failure settles at
/// once. The proof of a device that was replaced meanwhile settles nothing.
inline std::expected<void, std::string> proveSharedImage(UiTextureExchange&           exchange,
                                                        const UiSource&              source,
                                                        bool                         lastChance = true,
                                                        std::optional<std::uint64_t> forEpoch   = std::nullopt) {
    const auto epoch  = forEpoch.value_or(exchange.proofEpoch());
    const auto refuse = [&](std::string cause) -> std::expected<void, std::string> {
        exchange.setProof(UiProofState::refused, cause, epoch);
        return std::unexpected(std::move(cause));
    };
    if (exchange.proofEpoch() != epoch)
        return std::unexpected(std::string("the engine's device was replaced: the test image proves nothing of the new one"));
    if (std::holds_alternative<CpuImage>(source))
        return refuse("the test image was painted in memory, not shared");
    if (sizeOf(source) != uiProofSize)
        return refuse(std::format("the browser lent the test image at {} x {}", sizeOf(source).width, sizeOf(source).height));
    auto texture = exchange.scratchTexture(uiProofSize);
    if (!texture)
        return refuse("the engine cannot create the test texture: " + texture.error());
    try {
        if (auto copied = (*texture)->copy(source); !copied)
            return refuse("the engine cannot import the test image: " + copied.error());
        auto read = (*texture)->read();
        if (!read)
            return refuse("the test image cannot be read back: " + read.error());
        if (auto checked = checkUiProofPixels(*read); !checked)
            return lastChance ? refuse(std::move(checked.error())) : std::unexpected(std::move(checked.error()));
    } catch (const std::exception& error) {
        return refuse(std::string("the engine threw on the test image: ") + error.what());
    } catch (...) {
        return refuse("the engine threw on the test image");
    }
    exchange.setProof(UiProofState::confirmed, {}, epoch);
    return {};
}

}  // namespace webfront::graphics
