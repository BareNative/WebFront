// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — components/graphics
// Role: Toolkit-neutral input events, their coordinates on the surface and the bounded queue the engine reads (ADR-031).
// Thread: thread-safe | Alloc: heap-init
// LLM: ADR-031 section 10; no SDK and no toolkit; a stream that was opened always gets its end

#pragma once

#include "Geometry.hpp"
#include "Host.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace webfront::graphics {

/// @brief A position in the logical units of the container, with the origin of Geometry::bounds.
struct Point {
    double x{0};
    double y{0};

    bool operator==(const Point&) const = default;
};

enum class PointerType : std::uint8_t { mouse, touch, pen };

enum class PointerPhase : std::uint8_t {
    began,      ///< A finger or a tip touches, or the first button goes down: a contact starts.
    moved,      ///< The contact moves, or its buttons or pressure change.
    ended,      ///< The last button or the finger goes up.
    cancelled,  ///< The system takes the contact back.
    hover,      ///< A pointer moves without a contact.
    left,       ///< That pointer left the view.
};

/// @brief Identifies a contact while it lasts, never 0; an adapter may reuse it afterwards. A pointer that only hovers has 0.
using ContactId = std::uint64_t;

/// @brief The bits of the keys held with an input, in the `modifiers` of an event.
namespace modifier {
inline constexpr std::uint8_t shift   = 1U << 0;
inline constexpr std::uint8_t control = 1U << 1;
inline constexpr std::uint8_t alt     = 1U << 2;  ///< Option on macOS.
inline constexpr std::uint8_t meta    = 1U << 3;  ///< Command on macOS, the Windows or Super key elsewhere.
}  // namespace modifier

/// @brief What an adapter translates a toolkit's pointer event into.
struct PointerEvent {
    ContactId                contact{0};
    PointerType              type{PointerType::mouse};
    PointerPhase             phase{PointerPhase::moved};
    Point                    position{};
    std::uint32_t            buttons{0};     ///< Buttons down, bit 0 the primary one.
    std::optional<double>    pressure{};     ///< 0 to 1, when the device reports it.
    std::chrono::nanoseconds time{0};        ///< Of the host's monotonic clock, at reception.
    Generation               generation{0};  ///< The surface the adapter saw, 0 for the current one.
    std::uint8_t             modifiers{0};   ///< Keys held when the event happened, bits of `modifier`.
};

/// @brief The phase of a scroll or of a gesture of a touchpad; `none` for a wheel that has no such thing.
enum class GesturePhase : std::uint8_t { none, began, changed, ended, cancelled };

struct WheelEvent {
    Point                    position{};
    double                   deltaX{0};  ///< Logical units, positive to the right.
    double                   deltaY{0};  ///< Logical units, positive downwards.
    GesturePhase             phase{GesturePhase::none};
    std::chrono::nanoseconds time{0};
    Generation               generation{0};
    std::uint8_t             modifiers{0};  ///< Keys held, bits of `modifier`.
};

enum class GestureKind : std::uint8_t { magnify, rotate };

/// @brief A gesture the system recognised, such as a pinch on a touchpad.
struct GestureEvent {
    GestureKind              kind{GestureKind::magnify};
    GesturePhase             phase{GesturePhase::began};
    Point                    position{};
    double                   delta{0};  ///< Since the previous event: a magnification (0.1 is 10 % more) or radians clockwise.
    std::chrono::nanoseconds time{0};
    Generation               generation{0};
    std::uint8_t             modifiers{0};  ///< Keys held, bits of `modifier`.
};

/// @brief Where an event is on the surface.
struct ScenePoint {
    double x{0};       ///< Logical units from the top left of the surface, as displayed.
    double y{0};
    double pixelX{0};  ///< Pixels of the surface in its natural orientation: the rotation of the display is taken out.
    double pixelY{0};
};

/// Converts a position of the container to the surface described by `geometry`. A display turned clockwise by a quarter
/// shows at (x, y) what the natural orientation holds at (y, width - x), `width` being the displayed width in pixels.
[[nodiscard]] inline ScenePoint scenePoint(const Geometry& geometry, Point position) noexcept {
    const auto   area = geometry.pixels();
    const double x    = position.x - geometry.bounds.x;
    const double y    = position.y - geometry.bounds.y;
    const double px   = position.x * geometry.scale - area.x;
    const double py   = position.y * geometry.scale - area.y;
    ScenePoint   result{.x = x, .y = y, .pixelX = px, .pixelY = py};
    switch (geometry.rotation) {
        case Rotation::none:
            break;
        case Rotation::quarter:
            result.pixelX = py;
            result.pixelY = area.width - px;
            break;
        case Rotation::half:
            result.pixelX = area.width - px;
            result.pixelY = area.height - py;
            break;
        case Rotation::threeQuarters:
            result.pixelX = area.height - py;
            result.pixelY = px;
            break;
    }
    return result;
}

struct ScenePointer {
    PointerEvent event{};
    ScenePoint   at{};
};
struct SceneWheel {
    WheelEvent event{};
    ScenePoint at{};
};
struct SceneGesture {
    GestureEvent event{};
    ScenePoint   at{};
};
/// @brief One input of the scene, as the engine reads it.
using SceneInput = std::variant<ScenePointer, SceneWheel, SceneGesture>;

/// @brief The inputs of the scene, from the interface thread to the engine's, bounded and never blocking on the engine.
///
/// A contact, the hover, a scroll or a gesture is a stream: `open()` accepts it only if its end has a place, `update()`
/// merges with the update still waiting, and `close()` always succeeds. An engine that reads nothing therefore loses
/// intermediate positions, never a beginning, an end or a cancellation of what was accepted.
class SceneInputQueue {
public:
    /// `wake` runs on the thread that added an input when the queue was empty; it must return at once.
    explicit SceneInputQueue(std::size_t capacityValue = 256, std::function<void()> wakeEngine = {}) : capacity(capacityValue), wake(std::move(wakeEngine)) { }

    /// Starts a stream. False when there is no room for both ends of it: nothing of it must then be given to the queue.
    [[nodiscard]] bool open(SceneInput input) {
        bool first = false;
        {
            const std::scoped_lock lock{mutex};
            if (queued.size() + reserved + 2 > capacity) {
                ++lost;
                return false;
            }
            first = queued.empty();
            queued.push_back(std::move(input));
            ++reserved;
        }
        notify(first);
        return true;
    }
    /// A change within an open stream.
    void update(SceneInput input) {
        add(std::move(input));
    }
    /// Ends an open stream, in the place kept for it.
    void close(SceneInput input) {
        bool first = false;
        {
            const std::scoped_lock lock{mutex};
            first = queued.empty();
            queued.push_back(std::move(input));
            if (reserved != 0)
                --reserved;
        }
        notify(first);
    }
    /// An input that is no part of a stream, such as a step of a wheel.
    void post(SceneInput input) {
        add(std::move(input));
    }
    /// Takes everything waiting, in order. Any thread.
    [[nodiscard]] std::vector<SceneInput> drain() {
        const std::scoped_lock  lock{mutex};
        std::vector<SceneInput> taken;
        taken.swap(queued);
        return taken;
    }
    /// How many inputs were refused or given up because the queue was full.
    [[nodiscard]] std::size_t dropped() const {
        const std::scoped_lock lock{mutex};
        return lost;
    }

private:
    std::size_t             capacity;
    std::function<void()>   wake;
    mutable std::mutex      mutex;
    std::vector<SceneInput> queued;
    std::size_t             reserved{0};  ///< Ends still to come.
    std::size_t             lost{0};

    void notify(bool first) const {
        if (first && wake)
            wake();
    }

    static bool sameStream(const SceneInput& left, const SceneInput& right) {
        if (left.index() != right.index())
            return false;
        if (const auto* pointer = std::get_if<ScenePointer>(&left))
            return pointer->event.contact == std::get<ScenePointer>(right).event.contact;
        if (const auto* gesture = std::get_if<SceneGesture>(&left))
            return gesture->event.kind == std::get<SceneGesture>(right).event.kind;
        return true;
    }
    static bool isUpdate(const SceneInput& input) {
        if (const auto* pointer = std::get_if<ScenePointer>(&input))
            return pointer->event.phase == PointerPhase::moved || pointer->event.phase == PointerPhase::hover;
        const auto phase = std::holds_alternative<SceneWheel>(input) ? std::get<SceneWheel>(input).event.phase : std::get<SceneGesture>(input).event.phase;
        return phase == GesturePhase::none || phase == GesturePhase::changed;
    }
    /// Whether `next` can replace `waiting` without losing a change the engine must see.
    static bool mergeable(const SceneInput& waiting, const SceneInput& next) {
        if (const auto* pointer = std::get_if<ScenePointer>(&waiting))
            return pointer->event.buttons == std::get<ScenePointer>(next).event.buttons
                   && pointer->event.modifiers == std::get<ScenePointer>(next).event.modifiers;
        if (const auto* wheel = std::get_if<SceneWheel>(&waiting))
            return wheel->event.phase == std::get<SceneWheel>(next).event.phase && sameKeys(waiting, next);
        return sameKeys(waiting, next);
    }
    /// Whether the movements of two entries mean the same: those of a wheel or of a gesture add up only under the same keys, a
    /// pointer's latest position replaces the earlier one whatever the keys.
    static bool sameKeys(const SceneInput& waiting, const SceneInput& next) {
        if (const auto* wheel = std::get_if<SceneWheel>(&waiting))
            return wheel->event.modifiers == std::get<SceneWheel>(next).event.modifiers;
        if (const auto* gesture = std::get_if<SceneGesture>(&waiting))
            return gesture->event.modifiers == std::get<SceneGesture>(next).event.modifiers;
        return true;
    }
    /// The latest position, with the movement of both.
    static void merge(SceneInput& waiting, SceneInput next) {
        if (auto* wheel = std::get_if<SceneWheel>(&next)) {
            const auto& earlier  = std::get<SceneWheel>(waiting).event;
            wheel->event.deltaX += earlier.deltaX;
            wheel->event.deltaY += earlier.deltaY;
        } else if (auto* gesture = std::get_if<SceneGesture>(&next)) {
            gesture->event.delta += std::get<SceneGesture>(waiting).event.delta;
        }
        waiting = std::move(next);
    }

    void add(SceneInput input) {
        bool first = false;
        {
            const std::scoped_lock lock{mutex};
            const bool             full = queued.size() + reserved >= capacity;
            // Only the latest entry of the stream may absorb it: anything older would move it before what followed.
            for (auto entry = queued.rbegin(); entry != queued.rend(); ++entry) {
                if (!sameStream(*entry, input))
                    continue;
                if (isUpdate(*entry) && (mergeable(*entry, input) || (full && sameKeys(*entry, input)))) {
                    merge(*entry, std::move(input));
                    return;
                }
                break;
            }
            if (full) {
                ++lost;
                return;
            }
            first = queued.empty();
            queued.push_back(std::move(input));
        }
        notify(first);
    }
};

}  // namespace webfront::graphics
