// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: What the desktop adapters share to route their toolkit's events: the application's router and the mouse as one contact.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031 section 10; portable, no toolkit header; touch and pen keep the identifiers of their system

#pragma once

#include "Geometry.hpp"
#include "Routing.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace webfront::graphics {

/// @brief The router an adapter gives its events to, on the interface thread. The application keeps it, and what keeps it up to
/// date (`synchronize`, such as `RegionChannel::synchronize`), alive for as long as the window routes to it.
struct RoutedInput {
    InputRouter*                            router{nullptr};
    std::function<std::vector<ContactId>()> synchronize{};  ///< Before each event; may be empty.

    [[nodiscard]] explicit operator bool() const noexcept {
        return router != nullptr;
    }
    /// The contacts of the page the router took back since the last event.
    std::vector<ContactId> update() const {
        return synchronize ? synchronize() : std::vector<ContactId>{};
    }
};

/// @brief Where a host shows the candidates of its input method: device pixels of its window, below the text being composed.
struct CandidateSpot {
    std::int32_t x{0};
    std::int32_t y{0};

    bool operator==(const CandidateSpot&) const = default;
};

/// @brief The spot for candidates from the caret `OffscreenContainer::caret()` gives (logical units of the window) at `scale`
/// device pixels per unit: the left edge of the caret and its bottom, rounded to the nearest pixel. A scale that is not positive
/// is 1.
[[nodiscard]] inline CandidateSpot candidateSpot(const LogicalRect& caret, double scale) noexcept {
    const double factor = scale > 0 ? scale : 1;
    return {static_cast<std::int32_t>(std::lround(caret.x * factor)), static_cast<std::int32_t>(std::lround((caret.y + caret.height) * factor))};
}

/// @brief The mouse as the router reads it: one contact, begun by the first button down and ended by the last one up.
class MouseStream {
public:
    static constexpr ContactId contact = 1;

    [[nodiscard]] PointerEvent down(std::uint32_t button, Point position, std::chrono::nanoseconds time, std::uint8_t keys = 0) noexcept {
        const auto phase = held == 0 ? PointerPhase::began : PointerPhase::moved;
        held            |= button;
        return event(phase, position, time, keys);
    }
    [[nodiscard]] PointerEvent move(Point position, std::chrono::nanoseconds time, std::uint8_t keys = 0) const noexcept {
        return event(held == 0 ? PointerPhase::hover : PointerPhase::moved, position, time, keys);
    }
    /// Empty for a button that was not seen going down: its release is nobody's.
    [[nodiscard]] std::optional<PointerEvent> up(std::uint32_t button, Point position, std::chrono::nanoseconds time, std::uint8_t keys = 0) noexcept {
        if ((held & button) == 0)
            return std::nullopt;
        held &= ~button;
        return event(held == 0 ? PointerPhase::ended : PointerPhase::moved, position, time, keys);
    }
    /// The system takes the capture back; empty when nothing was down.
    [[nodiscard]] std::optional<PointerEvent> cancel(Point position, std::chrono::nanoseconds time, std::uint8_t keys = 0) noexcept {
        if (held == 0)
            return std::nullopt;
        held = 0;
        return event(PointerPhase::cancelled, position, time, keys);
    }
    [[nodiscard]] PointerEvent leave(Point position, std::chrono::nanoseconds time, std::uint8_t keys = 0) const noexcept {
        return event(PointerPhase::left, position, time, keys);
    }
    [[nodiscard]] std::uint32_t buttons() const noexcept {
        return held;
    }

private:
    [[nodiscard]] PointerEvent event(PointerPhase phase, Point position, std::chrono::nanoseconds time, std::uint8_t keys) const noexcept {
        return {.contact = contact, .type = PointerType::mouse, .phase = phase, .position = position, .buttons = held, .time = time, .modifiers = keys};
    }

    std::uint32_t held{0};
};

}  // namespace webfront::graphics
