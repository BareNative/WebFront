// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — components/video
// Role: What every video encoder of WebFront offers: RGBA images in, one H.264 packet each out.
// Thread: worker-safe | Alloc: unrestricted
// LLM: public API of an optional component; one encoder is one stream for one viewer, whose packets all reach it in order

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace webfront::video {

/** @brief One access unit of an H.264 stream in Annex B form. A keyframe is an IDR picture preceded by its SPS and PPS:
 * decoding starts there. Any other packet needs all those since the last keyframe, so a packet that was encoded is never
 * dropped. */
struct Packet {
    std::vector<std::uint8_t> bytes;
    bool                      keyframe = false;
};

/// This machine cannot encode that way: no driver or library, a driver too old, no GPU with a video encoder, or no
/// session left. A failure of an encoder that is there is another std::runtime_error.
class Unavailable : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/** @brief An encoder of images of one size. Use it from one thread at a time. */
class Encoder {
public:
    Encoder()                          = default;
    Encoder(const Encoder&)            = delete;
    Encoder& operator=(const Encoder&) = delete;
    virtual ~Encoder()                 = default;

    /// What encodes, such as "NVENC".
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;

    /// Encodes the next image, width * height * 4 bytes, R, G, B, A. The first packet is a keyframe. Throws on failure.
    [[nodiscard]] virtual Packet encode(std::span<const std::uint8_t> rgba) = 0;
};

/// Makes the encoder of one viewer, for images of the given size. Throws Unavailable when this machine cannot.
using EncoderFactory = std::function<std::unique_ptr<Encoder>(int width, int height)>;

namespace detail {
/// H.264 here is 4:2:0: both sides are positive and even. The bound is beyond any H.264 level, and keeps the byte counts
/// of an image within an int.
inline int evenSize(int size) {
    if (size <= 0 || size > 16384 || size % 2 != 0)
        throw std::invalid_argument("video encoder: the image width and height must be even, from 2 to 16384");
    return size;
}
}  // namespace detail

}  // namespace webfront::video
