// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — examples
// Role: The frosted glass that an engine draws under a panel of the page: where, from the regions the page publishes, and how it looks.
// Thread: worker-safe | Alloc: unrestricted
// LLM: the reference of GlassPanel.comp and of its Metal port, change the three together

#pragma once

// A page over the scene cannot blur it: `backdrop-filter` sees the page only. The page says where its panel is, with its radius and
// its opacity, by the regions it already publishes for the inputs (`data-webfront-region-tag`), and the engine draws the glass.

#include <webfront/components/graphics/Routing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nativerender {

/// @brief A panel in the pixels of the image.
struct GlassPanel {
    float x{0}, y{0}, width{0}, height{0};
    float radius{0};   ///< Of its corners.
    float opacity{1};  ///< 0 to 1: how much of the glass replaces the scene.
    float blur{0};     ///< Radius of the disc whose mean each pixel shows.

    bool operator==(const GlassPanel&) const = default;
};

inline constexpr float  glassLight = 0.82F;  ///< What goes through the glass.
inline constexpr double glassBlur  = 14;     ///< Radius of the blur, in CSS pixels.

/// The panels tagged `glass` in what the page published; none when `regions` is null.
[[nodiscard]] inline std::vector<GlassPanel> glassPanels(const webfront::graphics::RegionSet* regions, const webfront::graphics::Geometry& geometry) {
    std::vector<GlassPanel> panels;
    if (!regions)
        return panels;
    const double scale = webfront::graphics::scenePixelsPerCssPixel(*regions, geometry);
    for (const auto& region : regions->regions)
        if (const auto& look = region.appearance; look && look->tag == "glass" && look->opacity > 0) {
            const auto box = webfront::graphics::sceneRect(*regions, geometry, look->x, look->y, look->width, look->height);
            panels.push_back({.x       = static_cast<float>(box.x),
                              .y       = static_cast<float>(box.y),
                              .width   = static_cast<float>(box.width),
                              .height  = static_cast<float>(box.height),
                              .radius  = static_cast<float>(look->radius * scale),
                              .opacity = static_cast<float>(look->opacity),
                              .blur    = static_cast<float>(glassBlur * scale)});
        }
    return panels;
}

/// @brief The constants of the shader for one panel, and the groups of 8 x 8 pixels to run; none when it is out of the image.
struct GlassPass {
    struct Constants {
        std::array<float, 4>         box;
        std::array<float, 4>         look;
        std::array<std::uint32_t, 4> size;
    } constants{};
    std::uint32_t across{0}, down{0};
};
[[nodiscard]] inline GlassPass glassPass(const GlassPanel& panel, std::uint32_t width, std::uint32_t height) {
    const auto within = [](float value, std::uint32_t most) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0F, static_cast<float>(most)));
    };
    const auto left = within(std::floor(panel.x), width), top = within(std::floor(panel.y), height);
    const auto right = within(std::ceil(panel.x + panel.width), width), bottom = within(std::ceil(panel.y + panel.height), height);
    GlassPass  pass;
    pass.constants = {
        {     panel.x,       panel.y, panel.width, panel.height},
        {panel.radius, panel.opacity,  panel.blur,   glassLight},
        {       width,        height,        left,          top}
    };
    if (right > left && bottom > top) {
        pass.across = (right - left + 7) / 8;
        pass.down   = (bottom - top + 7) / 8;
    }
    return pass;
}

/// What the shader runs for these panels: nothing for one out of the image.
[[nodiscard]] inline std::vector<GlassPass> glassPasses(const std::vector<GlassPanel>& panels, std::uint32_t width, std::uint32_t height) {
    std::vector<GlassPass> passes;
    for (const auto& panel : panels)
        if (const auto pass = glassPass(panel, width, height); pass.across > 0)
            passes.push_back(pass);
    return passes;
}

/// The computation of the shader, for the tests: `image` with `panel` drawn over it, reading `source`, the image before any panel.
inline void drawGlass(std::vector<std::uint32_t>& image, const std::vector<std::uint32_t>& source, int width, int height, const GlassPanel& panel) {
    constexpr int   samples = 48;
    constexpr float turn    = 2.39996323F;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float centreX = static_cast<float>(x) + 0.5F, centreY = static_cast<float>(y) + 0.5F;
            const float outsideX = std::fabs(centreX - panel.x - panel.width / 2) - panel.width / 2 + panel.radius;
            const float outsideY = std::fabs(centreY - panel.y - panel.height / 2) - panel.height / 2 + panel.radius;
            const float away     = std::hypot(std::max(outsideX, 0.0F), std::max(outsideY, 0.0F)) + std::min(std::max(outsideX, outsideY), 0.0F) - panel.radius;
            const float shown    = std::clamp(0.5F - away, 0.0F, 1.0F) * panel.opacity;
            if (shown <= 0)
                continue;
            std::array<float, 3> sum{};
            for (int i = 0; i < samples; ++i) {
                const float reach = panel.blur * std::sqrt((static_cast<float>(i) + 0.5F) / static_cast<float>(samples));
                const float angle = static_cast<float>(i) * turn;
                const int   fromX = std::clamp(static_cast<int>(std::floor(centreX + reach * std::cos(angle))), 0, width - 1);
                const int   fromY = std::clamp(static_cast<int>(std::floor(centreY + reach * std::sin(angle))), 0, height - 1);
                const auto  pixel = source[static_cast<std::size_t>(fromY) * static_cast<std::size_t>(width) + static_cast<std::size_t>(fromX)];
                for (std::size_t channel = 0; channel < 3; ++channel)
                    sum[channel] += static_cast<float>((pixel >> (8 * channel)) & 0xFFU);
            }
            auto&         pixel = image[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
            std::uint32_t drawn = pixel & 0xFF000000U;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float before = static_cast<float>((pixel >> (8 * channel)) & 0xFFU), glass = sum[channel] / static_cast<float>(samples) * glassLight;
                drawn |= static_cast<std::uint32_t>(std::lround(before + (glass - before) * shown)) << (8 * channel);
            }
            pixel = drawn;
        }
}

}  // namespace nativerender
