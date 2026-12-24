// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: The composited content of a scene window, the scene and the page as the user sees them, read back to memory.
// Thread: worker-safe | Alloc: unrestricted
// LLM: a value, the same for the three desktop adapters (their `renderContent()`); no toolkit header

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace webfront::graphics {

/// @brief The content of a window, without its frame: rows from the top with no padding, four bytes a pixel (B, G, R, A).
struct WindowCapture {
    int                       width{0}, height{0};  ///< In pixels.
    double                    scale{1};             ///< Pixels for a logical unit.
    std::vector<std::uint8_t> pixels{};

    /// The pixel at a position in logical units, from the top left, as B, G, R, A of a little-endian word: 0xAARRGGBB. A position
    /// outside the content gives the nearest pixel, and an empty capture 0.
    [[nodiscard]] std::uint32_t at(double x, double y) const {
        std::uint32_t value{};
        if (width < 1 || height < 1)
            return value;
        const auto column = std::clamp(static_cast<int>(x * scale), 0, width - 1), row = std::clamp(static_cast<int>(y * scale), 0, height - 1);
        std::memcpy(&value, pixels.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + static_cast<std::size_t>(column)) * 4, 4);
        return value;
    }
};

}  // namespace webfront::graphics
