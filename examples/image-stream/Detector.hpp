// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — examples
// Role: Stands for a model: finds the bar and the red corner in an image of the image stream example.
// Thread: thread-safe | Alloc: unrestricted
// LLM: example; replace detect() with an inference engine, its results keep the same form

#pragma once

#include "ImageStreamHost.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace vision {

inline constexpr int width  = imagestream::width;
inline constexpr int height = imagestream::height;

enum class Label : std::uint8_t { bar, corner };

inline std::vector<std::string> labels() {
    return {"bar", "corner"};
}

/// A box in pixels of the image, its label, and the part of the box that looks like the object, from 0 to 1.
struct Detection {
    int   x = 0, y = 0, width = 0, height = 0;
    float score = 0;
    Label label = Label::bar;

    bool operator==(const Detection&) const = default;
};

/// One pass over the pixels: the box around those of each colour. No network and no weights to install: the example is about
/// what the page receives.
inline std::vector<Detection> detect(const std::vector<std::uint8_t>& rgba) {
    struct Found {
        int         left = std::numeric_limits<int>::max(), top = std::numeric_limits<int>::max(), right = -1, bottom = -1;
        std::size_t pixels = 0;
    };
    std::array<Found, 2> found;
    if (rgba.size() < static_cast<std::size_t>(width) * height * 4)
        return {};
    std::size_t at = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x, at += 4) {
            const auto r = rgba[at], g = rgba[at + 1], b = rgba[at + 2];
            const bool white = r > 230 && g > 230 && b > 230;
            const bool red   = r > 230 && g < 25 && b < 25;
            if (!white && !red)
                continue;
            auto& object  = found[static_cast<std::size_t>(white ? Label::bar : Label::corner)];
            object.left   = std::min(object.left, x);
            object.top    = std::min(object.top, y);
            object.right  = std::max(object.right, x);
            object.bottom = std::max(object.bottom, y);
            ++object.pixels;
        }
    std::vector<Detection> detections;
    for (std::size_t index = 0; index < found.size(); ++index) {
        const auto& object = found[index];
        if (object.pixels == 0)
            continue;
        const int wide = object.right - object.left + 1, tall = object.bottom - object.top + 1;
        detections.push_back({object.left,
                              object.top,
                              wide,
                              tall,
                              static_cast<float>(object.pixels) / (static_cast<float>(wide) * static_cast<float>(tall)),
                              static_cast<Label>(index)});
    }
    return detections;
}

/// Six numbers for each detection: x, y, width, height, score, index of the label. The page receives a Float32Array.
inline constexpr std::size_t valuesPerDetection = 6;

inline std::vector<float> pack(const std::vector<Detection>& detections) {
    std::vector<float> values;
    values.reserve(detections.size() * valuesPerDetection);
    for (const auto& one : detections)
        for (const float value : {static_cast<float>(one.x),
                                  static_cast<float>(one.y),
                                  static_cast<float>(one.width),
                                  static_cast<float>(one.height),
                                  one.score,
                                  static_cast<float>(one.label)})
            values.push_back(value);
    return values;
}

}  // namespace vision
