// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: One JPEG per image on the hardware of the machine, for where there is no video encoder.
// Thread: worker-safe | Alloc: unrestricted
// LLM: public API of an optional component; a JPEG stands alone, so one encoder serves every viewer and any size

#pragma once

#include "Encoder.hpp"

#include <cstddef>

namespace webfront::video {

/** @brief An encoder of independent JPEG images. Use it from one thread at a time. */
class JpegEncoder {
public:
    JpegEncoder()                              = default;
    JpegEncoder(const JpegEncoder&)            = delete;
    JpegEncoder& operator=(const JpegEncoder&) = delete;
    virtual ~JpegEncoder()                     = default;

    /// What encodes, such as "nvJPEG".
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// The JPEG of width * height pixels of 4 bytes, R, G, B, A; the alpha is left out. Throws on failure.
    [[nodiscard]] virtual std::vector<std::uint8_t> encode(std::span<const std::uint8_t> rgba, int width, int height) = 0;
};

/// Makes a JPEG encoder. Throws Unavailable when this machine cannot.
using JpegFactory = std::function<std::unique_ptr<JpegEncoder>()>;

namespace detail {
/// The number of pixels of an image that has the size it says.
inline std::size_t pixelsOf(std::span<const std::uint8_t> rgba, int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384)
        throw std::invalid_argument("JPEG encoder: the image width and height must be from 1 to 16384");
    const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (rgba.size() != pixels * 4)
        throw std::invalid_argument("JPEG encoder: the image does not have the size it is given with");
    return pixels;
}
}  // namespace detail

}  // namespace webfront::video
