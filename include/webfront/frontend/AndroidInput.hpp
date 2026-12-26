// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — frontend
// Role: Splits the touches, pens and mice of an Android activity between a native scene and the page over it, one contact at a time.
// Thread: ui-loop | Alloc: unrestricted
// LLM: ADR-031 section 10 on Android, with no JNI: WebFrontScene.java describes each MotionEvent and builds the one of the page from the PagePart returned

// A MotionEvent carries every finger that touches the window, and its action is about one of them. Once some fingers are the
// scene's, the page must see a gesture of its own: the first of its fingers is an ACTION_DOWN even when another one touches
// the scene already, and the last one an ACTION_UP even when that one stays. This is what the split of a view group does
// between its children; here the router decides, from the regions of the page.

#pragma once

#include "../components/graphics/NativeInput.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace webfront::frontend::androidsurface {

/// @brief The actions of `android.view.MotionEvent`, without the index of the pointer, with their numbers.
enum class MotionAction : std::uint8_t {
    down          = 0,
    up            = 1,
    move          = 2,
    cancel        = 3,
    pointerDown   = 5,
    pointerUp     = 6,
    hoverMove     = 7,
    scroll        = 8,
    hoverEnter    = 9,
    hoverExit     = 10,
    buttonPress   = 11,
    buttonRelease = 12,
};

struct MotionPointer {
    int                   id{0};  ///< Of the MotionEvent, 0 to 31, while the finger stays down.
    graphics::PointerType type{graphics::PointerType::touch};
    graphics::Point       at{};   ///< Logical units of the scene.
    std::optional<double> pressure{};
};

/// @brief A MotionEvent as the split reads it.
struct Motion {
    MotionAction               action{MotionAction::cancel};
    std::size_t                index{0};          ///< Of the pointer the action is about.
    std::vector<MotionPointer> pointers{};
    int                        buttons{0};        ///< `getButtonState()`.
    int                        meta{0};           ///< `getMetaState()`.
    bool                       withdrawn{false};  ///< The system takes this finger back, as a palm (`FLAG_CANCELED`).
    double                     scrollX{0};        ///< Steps of a wheel, positive to the right.
    double                     scrollY{0};        ///< Steps of a wheel, positive away from the user.
};

/// @brief What the page receives of a MotionEvent.
struct PagePart {
    bool                        cancel{false};  ///< First: the gesture the page has is cancelled.
    bool                        leave{false};   ///< Then: the pointer that hovers over the page leaves it.
    std::optional<MotionAction> action{};       ///< Then this one, or nothing.
    std::uint32_t               pointers{0};    ///< Its pointers, one bit for each identifier.
    int                         changed{0};     ///< The identifier of the pointer it is about.

    bool operator==(const PagePart&) const = default;

    /// The whole of it in one number, for JNI: `pointers`, then four bits of action (15: none), five of `changed`, `cancel` and `leave`.
    [[nodiscard]] std::int64_t packed() const noexcept {
        const auto what = action ? static_cast<std::uint64_t>(*action) : 15U;
        return static_cast<std::int64_t>(std::uint64_t{pointers} | (what << 32U) | (static_cast<std::uint64_t>(changed & 31) << 36U)
                                         | (std::uint64_t{cancel ? 1U : 0U} << 41U) | (std::uint64_t{leave ? 1U : 0U} << 42U));
    }
};

/// @brief Gives each contact of the activity to the router, and tells what is left for the page. One for a scene, on the main thread.
class MotionSplit {
public:
    static constexpr double wheelStep = 48;  ///< Logical units for a step of a wheel, as on the desktop.

    /// `input` may be empty: nobody receives the rest of the gesture.
    [[nodiscard]] PagePart motion(const graphics::RoutedInput& input, const Motion& event) {
        PagePart part = std::exchange(owed, {});
        if (!input)
            return part;
        if (!input.update().empty())
            takeBack(part);
        switch (event.action) {
            case MotionAction::down:
            case MotionAction::pointerDown:
                begin(part, *input.router, event);
                break;
            case MotionAction::move:
                for (const auto& pointer : event.pointers)
                    static_cast<void>(input.router->pointer(contact(event, pointer, graphics::PointerPhase::moved)));
                give(part, MotionAction::move);
                break;
            case MotionAction::up:
            case MotionAction::pointerUp:
                end(part, *input.router, event);
                break;
            case MotionAction::cancel:
                for (const auto& pointer : event.pointers)
                    static_cast<void>(input.router->pointer(contact(event, pointer, graphics::PointerPhase::cancelled)));
                takeBack(part);
                break;
            case MotionAction::hoverEnter:
            case MotionAction::hoverMove:
                hover(part, *input.router, event);
                break;
            case MotionAction::hoverExit:
                if (const auto* pointer = about(event))
                    static_cast<void>(input.router->pointer(contact(event, *pointer, graphics::PointerPhase::left)));
                part.leave = std::exchange(hovering, false) || part.leave;
                break;
            case MotionAction::scroll:
                if (const auto* pointer = about(event); pointer && input.router->wheel(wheel(event, *pointer)).to == graphics::Recipient::page)
                    whole(part, event, *pointer);
                break;
            case MotionAction::buttonPress:
            case MotionAction::buttonRelease:  // the contact itself comes as down and up: this only says which button
                if (const auto* pointer = about(event); pointer && (held & bit(*pointer)) != 0)
                    whole(part, event, *pointer);
                else if (pointer && event.buttons != 0 && event.buttons != pressed)  // a second button during a drag of the scene
                    static_cast<void>(input.router->pointer(contact(event, *pointer, graphics::PointerPhase::moved)));
                pressed = event.buttons;
                break;
        }
        return part;
    }

    /// The router changed, and took every contact back: the page is told with the next event.
    void withdraw() noexcept {
        takeBack(owed);
        if (std::exchange(hovering, false))
            owed.leave = true;
    }

private:
    PagePart      owed{};           ///< Not yet told to the page.
    std::uint32_t held{0};          ///< The fingers of the page.
    int           pressed{0};       ///< The buttons the last contact or button event had.
    bool          hovering{false};  ///< A pointer without a contact is over the page.

    [[nodiscard]] static std::uint32_t bit(const MotionPointer& pointer) noexcept {
        return std::uint32_t{1} << static_cast<unsigned>(pointer.id & 31);
    }
    [[nodiscard]] static const MotionPointer* about(const Motion& event) noexcept {
        return event.index < event.pointers.size() ? &event.pointers[event.index] : nullptr;
    }
    [[nodiscard]] static std::uint8_t keys(int meta) noexcept {
        // KeyEvent.META_SHIFT_ON, META_CTRL_ON, META_ALT_ON and META_META_ON.
        return static_cast<std::uint8_t>(((meta & 0x1) ? graphics::modifier::shift : 0U) | ((meta & 0x1000) ? graphics::modifier::control : 0U)
                                         | ((meta & 0x2) ? graphics::modifier::alt : 0U) | ((meta & 0x10000) ? graphics::modifier::meta : 0U));
    }
    [[nodiscard]] static std::chrono::nanoseconds now() noexcept {
        return std::chrono::steady_clock::now().time_since_epoch();
    }
    [[nodiscard]] static graphics::PointerEvent contact(const Motion& event, const MotionPointer& pointer, graphics::PointerPhase phase) noexcept {
        using graphics::PointerPhase;
        const bool    touching = phase == PointerPhase::began || phase == PointerPhase::moved;
        std::uint32_t buttons  = static_cast<std::uint32_t>(event.buttons) & 31U;  // the bits of the mouse are already in the order of the contract
        if ((event.buttons & 0x20) != 0)                                           // BUTTON_STYLUS_PRIMARY and _SECONDARY
            buttons |= 2U;
        if ((event.buttons & 0x40) != 0)
            buttons |= 4U;
        // A finger or a tip that touches is the primary button, which Android does not count as one.
        if (touching && (pointer.type != graphics::PointerType::mouse || buttons == 0))
            buttons |= 1U;
        return {.contact   = phase == PointerPhase::hover || phase == PointerPhase::left ? 0 : static_cast<graphics::ContactId>(pointer.id) + 1,
                .type      = pointer.type,
                .phase     = phase,
                .position  = pointer.at,
                .buttons   = touching || phase == PointerPhase::hover ? buttons : 0U,
                .pressure  = pointer.pressure,
                .time      = now(),
                .modifiers = keys(event.meta)};
    }
    [[nodiscard]] static graphics::WheelEvent wheel(const Motion& event, const MotionPointer& pointer) noexcept {
        return {.position  = pointer.at,
                .deltaX    = event.scrollX * wheelStep,
                .deltaY    = -event.scrollY * wheelStep,
                .time      = now(),
                .modifiers = keys(event.meta)};
    }

    /// The fingers the page still has, in an event of theirs.
    void give(PagePart& part, MotionAction action, int changed = 0) const noexcept {
        if (held == 0)
            return;
        part.action   = action;
        part.pointers = held;
        part.changed  = changed;
    }
    /// An event about a pointer that touches nothing of the page's, given as it is.
    static void whole(PagePart& part, const Motion& event, const MotionPointer& pointer) noexcept {
        part.action   = event.action;
        part.pointers = bit(pointer);
        part.changed  = pointer.id;
    }
    /// A MotionEvent cancels a whole gesture: the page loses its fingers together, as the router takes them back together.
    void takeBack(PagePart& part) noexcept {
        if (std::exchange(held, 0U) != 0)
            part.cancel = true;
    }

    void begin(PagePart& part, graphics::InputRouter& router, const Motion& event) {
        if (event.action == MotionAction::down)
            takeBack(part);  // a gesture whose end was never told
        const auto* pointer = about(event);
        if (!pointer)
            return;
        pressed          = event.buttons;
        const auto route = router.pointer(contact(event, *pointer, graphics::PointerPhase::began));
        if (route.cancelledInPage)
            takeBack(part);
        if (route.leavePage)
            part.leave = std::exchange(hovering, false);
        if (route.to != graphics::Recipient::page)
            return;
        const bool first = held == 0;
        held            |= bit(*pointer);
        give(part, first ? MotionAction::down : MotionAction::pointerDown, pointer->id);
    }
    void end(PagePart& part, graphics::InputRouter& router, const Motion& event) {
        const auto* pointer = about(event);
        if (!pointer)
            return;
        static_cast<void>(router.pointer(contact(event, *pointer, event.withdrawn ? graphics::PointerPhase::cancelled : graphics::PointerPhase::ended)));
        if ((held & bit(*pointer)) == 0)
            return;
        const bool last = held == bit(*pointer);
        // As the system does: the last finger withdrawn cancels the gesture, another one leaves it with the flag its event still carries.
        if (last && event.withdrawn) {
            takeBack(part);
            return;
        }
        give(part, last ? MotionAction::up : MotionAction::pointerUp, pointer->id);  // the event still has the finger that leaves
        held &= ~bit(*pointer);
    }
    void hover(PagePart& part, graphics::InputRouter& router, const Motion& event) {
        const auto* pointer = about(event);
        if (!pointer)
            return;
        const auto route = router.pointer(contact(event, *pointer, graphics::PointerPhase::hover));
        if (route.to == graphics::Recipient::page) {
            whole(part, event, *pointer);
            part.action = std::exchange(hovering, true) ? MotionAction::hoverMove : MotionAction::hoverEnter;
        } else if (std::exchange(hovering, false))
            part.leave = true;
    }
};

}  // namespace webfront::frontend::androidsurface
