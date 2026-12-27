// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: The marker a measured frame carries so that a capture of the screen can say which frame it is, and where to read it (#932).
// Thread: thread-safe | Alloc: zero-hot-path
// LLM: black and white cells, one bit each; the sequence in the low 24 bits, its check in the high 8

#pragma once

#include <cstdint>
#include <optional>

namespace nativerender {

inline constexpr std::uint32_t frameMarkerBits   = 32;
inline constexpr std::uint32_t frameMarkerCell   = 4;  ///< Pixels of a bit, across.
inline constexpr std::uint32_t frameMarkerWidth  = frameMarkerBits * frameMarkerCell;
inline constexpr std::uint32_t frameMarkerHeight = 4;

/// The bits drawn for `sequence` (its low 24 bits): bit 0 is the leftmost cell, set is white.
[[nodiscard]] constexpr std::uint32_t frameMarker(std::uint64_t sequence) noexcept {
    const auto value = static_cast<std::uint32_t>(sequence & 0xFFFFFFU);
    const auto check = (value ^ (value >> 8) ^ (value >> 16) ^ 0xA5U) & 0xFFU;
    return value | (check << 24);
}

/// The sequence a marker spells; empty when the bits are not a marker (something else is on the screen there).
[[nodiscard]] constexpr std::optional<std::uint32_t> readFrameMarker(std::uint32_t bits) noexcept {
    const auto value = bits & 0xFFFFFFU;
    if (frameMarker(value) != bits)
        return std::nullopt;
    return value;
}

/// How far Windows turns the image of a monitor to show the desktop on it, clockwise.
enum class Turn : std::uint8_t { none, quarter, half, threeQuarters };

struct ImagePoint {
    std::uint32_t x{0};
    std::uint32_t y{0};
    friend bool   operator==(const ImagePoint&, const ImagePoint&) = default;
};

/// @brief Where the pixel (x, y) of a desktop of `width` x `height` pixels is in the image its duplication gives. That image is
/// the one of the monitor before it is turned: for a quarter turn or three, its width is the height of the desktop.
[[nodiscard]] constexpr ImagePoint inDuplicatedImage(ImagePoint desktop, std::uint32_t width, std::uint32_t height, Turn turn) noexcept {
    switch (turn) {
        case Turn::quarter:
            return {desktop.y, width - 1 - desktop.x};
        case Turn::half:
            return {width - 1 - desktop.x, height - 1 - desktop.y};
        case Turn::threeQuarters:
            return {height - 1 - desktop.y, desktop.x};
        case Turn::none:
            break;
    }
    return desktop;
}

}  // namespace nativerender
