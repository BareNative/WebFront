// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: The geometry of a surface: logical units, pixels, rounding, rotation, safe area, visibility and refresh rate.
// Thread: thread-safe | Alloc: zero-hot-path
// LLM: ADR-031 section 8; edges are rounded one by one, so that adjacent rectangles neither overlap nor leave a gap

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace webfront::graphics {

/// @brief A rectangle in logical units (CSS pixels, points, dp), its origin at the top left of the container.
struct LogicalRect {
    double x{0};
    double y{0};
    double width{0};
    double height{0};

    bool operator==(const LogicalRect&) const = default;
};

/// @brief A rectangle in device pixels, same origin.
struct PixelRect {
    std::int32_t x{0};
    std::int32_t y{0};
    std::int32_t width{0};
    std::int32_t height{0};

    bool operator==(const PixelRect&) const = default;
};

/// @brief Margins, in logical units, that the system or a notch may cover.
struct Insets {
    double top{0};
    double left{0};
    double bottom{0};
    double right{0};

    bool operator==(const Insets&) const = default;
};

/// @brief How the display is turned from its natural orientation, clockwise.
enum class Rotation : std::uint8_t { none, quarter, half, threeQuarters };

/// @brief Everything a host knows about where and how the surface is shown.
struct Geometry {
    LogicalRect bounds{};
    double      scale{1};  ///< Device pixels per logical unit, possibly fractional.
    Rotation    rotation{Rotation::none};
    Insets      safeArea{};
    bool        visible{true};  ///< False when the surface is occluded, minimized or off screen.
    /// The refresh rate of the display showing the surface; unknown when empty. It never imposes a frame rate.
    std::optional<double> refreshHz{};
    /// Where the page over the surface is, in the units and the origin of `bounds`. Empty when it covers the surface; a page that
    /// keeps clear of the system bars or of the keyboard does not.
    std::optional<LogicalRect> page{};

    bool operator==(const Geometry&) const = default;

    [[nodiscard]] LogicalRect pageArea() const noexcept {
        return page.value_or(bounds);
    }

    /// The pixels covered. Each edge is rounded to the nearest pixel on its own, then the size is their difference.
    /// Empty for values that are not valid().
    [[nodiscard]] PixelRect pixels() const noexcept {
        if (!valid())
            return {};
        const auto edge = [this](double logical) {
            return static_cast<std::int32_t>(std::floor(logical * scale + 0.5));
        };
        const auto left = edge(bounds.x);
        const auto top  = edge(bounds.y);
        return {.x = left, .y = top, .width = edge(bounds.x + bounds.width) - left, .height = edge(bounds.y + bounds.height) - top};
    }

    /// Whether a frame presented now would be seen: visible and at least one pixel in each direction.
    [[nodiscard]] bool presentable() const noexcept {
        const auto area = pixels();
        return visible && area.width > 0 && area.height > 0;
    }

    /// Whether the values make sense: finite, sizes and margins not negative, scale and refresh rate positive, and pixel
    /// coordinates that fit their type.
    [[nodiscard]] bool valid() const noexcept {
        const auto finite = [](double value) {
            return std::isfinite(value);
        };
        const auto size = [&](double value) {
            return finite(value) && value >= 0;
        };
        constexpr double limit = 1e9;  // in pixels, far beyond any display and within std::int32_t
        const auto       fits  = [this](double logical) {
            const double pixel = logical * scale;
            return pixel >= -limit && pixel <= limit;
        };
        return finite(bounds.x) && finite(bounds.y) && size(bounds.width) && size(bounds.height) && finite(scale) && scale > 0 && size(safeArea.top)
               && size(safeArea.left) && size(safeArea.bottom) && size(safeArea.right) && (!refreshHz || (finite(*refreshHz) && *refreshHz > 0))
               && fits(bounds.x) && fits(bounds.y) && fits(bounds.x + bounds.width) && fits(bounds.y + bounds.height)
               && (!page || (finite(page->x) && finite(page->y) && size(page->width) && size(page->height)));
    }
};

}  // namespace webfront::graphics
