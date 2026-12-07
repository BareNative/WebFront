// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// WebFront — examples
// Role: What the image stream expects of a video encoder: RGBA images in, one H.264 packet each out.
// Thread: worker-safe | Alloc: unrestricted
// LLM: example; one encoder is one stream for one viewer, and every packet must reach it in order

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace imagestream {

/// One access unit of an H.264 stream in Annex B form. A keyframe is an IDR picture preceded by its SPS and PPS: decoding
/// starts there. Any other packet needs all those since the last keyframe, so a packet that was encoded is never dropped.
struct VideoPacket {
    std::vector<std::uint8_t> bytes;
    bool                      keyframe = false;
};

class VideoEncoder {
public:
    VideoEncoder()                               = default;
    VideoEncoder(const VideoEncoder&)            = delete;
    VideoEncoder& operator=(const VideoEncoder&) = delete;
    virtual ~VideoEncoder()                      = default;

    /// Encodes the next image, width * height * 4 bytes, R, G, B, A. The first packet is a keyframe. Throws on failure.
    [[nodiscard]] virtual VideoPacket encode(std::span<const std::uint8_t> rgba) = 0;
};

/// Makes the encoder of one viewer, for images of the given size. Throws when this machine cannot.
using VideoEncoders = std::function<std::unique_ptr<VideoEncoder>(int width, int height)>;

}  // namespace imagestream
