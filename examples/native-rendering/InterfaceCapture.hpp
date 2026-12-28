// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — examples
// Role: The pixels of a frame composed of a scene and an interface, and what they must be for the page of InterfacePage.hpp.
// Thread: worker-safe | Alloc: unrestricted
// LLM: shared by the engines that compose a windowless view, Vulkan and Metal; no graphics SDK here

#pragma once

#include <webfront/components/graphics/UiTexture.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace nativerender {

/// The pixels of a composed frame and of its scene alone, B, G, R, A, to check the composition.
struct ComposedCapture {
    std::uint32_t              width{0};
    std::uint32_t              height{0};
    std::vector<std::uint32_t> composed;
    std::vector<std::uint32_t> scene;
    webfront::graphics::UiSize interfaceSize{};
    webfront::graphics::UiRect popup{};  ///< Where a drop-down list was composed; empty without one.
};

/// Compares the last composed frame with what source-over of a premultiplied interface must give at three places of the page of
/// InterfacePage.hpp, painted at `scale` pixels per CSS pixel.
[[nodiscard]] inline bool checkCapture(const ComposedCapture& capture, double scale = 1) {
    if (capture.composed.empty() || capture.width < 200 * scale || capture.height < 200 * scale) {
        std::cerr << "no composed frame was captured\n";
        return false;
    }
    const auto at = [&](const std::vector<std::uint32_t>& pixels, std::uint32_t x, std::uint32_t y) {
        return pixels[std::size_t{y} * capture.width + x];
    };
    const auto closeTo = [](std::uint32_t a, std::uint32_t b) {
        for (int shift = 0; shift < 24; shift += 8)
            if (std::abs(static_cast<int>((a >> shift) & 0xff) - static_cast<int>((b >> shift) & 0xff)) > 3)
                return false;
        return true;
    };
    const auto pixel = [&](double css) {
        return static_cast<std::uint32_t>(css * scale);
    };
    const auto left = pixel(32), solid = pixel(32), veil = pixel(120);
    bool       good  = true;
    const auto check = [&](bool value, const char* what, std::uint32_t got) {
        if (!value) {
            std::fprintf(stderr, "capture: %s (got %08x)\n", what, got);
            good = false;
        }
    };
    // B, G, R, A in memory: 0xAARRGGBB as a little-endian word.
    check(closeTo(at(capture.composed, left, solid), 0xff10c080), "the opaque block of the page does not cover the scene", at(capture.composed, left, solid));
    const auto under = at(capture.scene, left, veil);
    const auto half  = 0xff000000U | (((under & 0xfefefe) >> 1) + 0x808080);
    check(closeTo(at(capture.composed, left, veil), half), "the half-transparent block is not mixed with the scene", at(capture.composed, left, veil));
    const auto x = capture.width - 40, y = capture.height - 40;
    check(closeTo(at(capture.composed, x, y), at(capture.scene, x, y)), "the scene does not show through the transparent page", at(capture.composed, x, y));
    return good;
}

[[nodiscard]] inline bool writePpm(const std::string& path, const ComposedCapture& capture) {
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << capture.width << ' ' << capture.height << "\n255\n";
    for (const auto pixel : capture.composed) {
        const char colour[3]{static_cast<char>(pixel >> 16), static_cast<char>(pixel >> 8), static_cast<char>(pixel)};
        file.write(colour, 3);
    }
    return static_cast<bool>(file);
}

}  // namespace nativerender
