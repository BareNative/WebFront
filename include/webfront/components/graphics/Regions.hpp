// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: The interactive regions a page publishes: their frame, order, version and bounds (ADR-031).
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 10.4; plain values and checks, no server: InputRouter decides what a publication changes

#pragma once

#include "Host.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace webfront::graphics {

inline constexpr std::uint32_t regionsVersion    = 1;
inline constexpr std::size_t   maxRegions        = 256;
inline constexpr double        maxRegionPosition = 1e7;  ///< In CSS pixels.

enum class RegionKind : std::uint8_t {
    page,   ///< Contacts that start here are the page's.
    scene,  ///< A hole of the page over something of its own: they are the scene's.
};

/// @brief A rectangle of the page's visual viewport, in CSS pixels, its origin at the top left.
struct Region {
    double     x{0};
    double     y{0};
    double     width{0};
    double     height{0};
    RegionKind kind{RegionKind::page};

    bool operator==(const Region&) const = default;
};

/// @brief A complete description of what belongs to the page: it replaces the previous one.
struct RegionSet {
    std::uint32_t       version{regionsVersion};
    ViewId              view{0};        ///< From the proof of the publishing connection, never from the page.
    Generation          generation{0};  ///< The surface the page measured for.
    std::uint64_t       epoch{0};       ///< The geometry it measured for, as the host numbers it.
    std::uint64_t       document{0};    ///< Drawn by each loaded document: a new one starts its sequence again.
    std::uint64_t       sequence{0};    ///< Increasing within a document.
    double              viewportWidth{0};
    double              viewportHeight{0};
    bool                modal{false};  ///< The whole view is the page's.
    std::vector<Region> regions{};     ///< From the bottom to the top.
};

/// @brief What became of a publication.
enum class RegionsVerdict : std::uint8_t {
    accepted,
    foreignView,         ///< Not the mounted view: ignored.
    staleEpoch,          ///< Another generation or geometry: ignored.
    staleSequence,       ///< Older than the accepted one: ignored.
    unsupportedVersion,  ///< Refused, and the previous regions are dropped.
    outOfBounds,         ///< Too many, not finite or out of range: refused, and the previous regions are dropped.
};

[[nodiscard]] constexpr std::string_view toString(RegionsVerdict verdict) noexcept {
    switch (verdict) {
        case RegionsVerdict::accepted:
            return "accepted";
        case RegionsVerdict::foreignView:
            return "the publication is not of the mounted view";
        case RegionsVerdict::staleEpoch:
            return "the publication is of another surface or geometry";
        case RegionsVerdict::staleSequence:
            return "the publication is older than the accepted one";
        case RegionsVerdict::unsupportedVersion:
            return "the version of the publication is not supported";
        case RegionsVerdict::outOfBounds:
            return "the publication is out of bounds";
    }
    return "unknown verdict";
}

/// Whether the values of a publication are within the bounds of the contract.
[[nodiscard]] inline bool withinBounds(const RegionSet& set) noexcept {
    const auto position = [](double value) {
        return std::isfinite(value) && std::fabs(value) <= maxRegionPosition;
    };
    const auto size = [&](double value) {
        return position(value) && value >= 0;
    };
    if (set.regions.size() > maxRegions || !size(set.viewportWidth) || !size(set.viewportHeight) || set.viewportWidth <= 0 || set.viewportHeight <= 0)
        return false;
    for (const auto& region : set.regions)
        if (!position(region.x) || !position(region.y) || !size(region.width) || !size(region.height)
            || (region.kind != RegionKind::page && region.kind != RegionKind::scene))
            return false;
    return true;
}

}  // namespace webfront::graphics
