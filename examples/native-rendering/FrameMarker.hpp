// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — examples
// Role: The marker a measured frame carries so that a capture of the screen can say which frame it is (#932).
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

}  // namespace nativerender
