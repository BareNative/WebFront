// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — frontend
// Role: The inputs of a windowless CEF view: a view without a window receives nothing that its host does not give it.
// Thread: ui-loop | Alloc: unrestricted
// LLM: requires WEBFRONT_EMBED_CEF; positions are logical units of the container, CEF's are the painted pixels; a cancelled
// contact must release far from where it was pressed, or the page sees a click

#pragma once

#include "../components/graphics/Input.hpp"

#ifdef WEBFRONT_EMBED_CEF
    #include "CEF.hpp"

    #include <algorithm>
    #include <array>
    #include <cctype>
    #include <chrono>
    #include <cmath>
    #include <cstdint>
    #include <map>
    #include <string>

namespace webfront::cef {

/// @brief The keys held with an input.
struct KeyModifiers {
    bool shift{false};
    bool control{false};
    bool alt{false};
    bool meta{false};
    bool altGraph{false};  ///< AltGr is held: the character is text, even where it is reported as Control and Alt.
};

/// @brief A key going down or up, as the host's toolkit reports it.
struct KeyInput {
    bool         down{true};
    int          code{0};        ///< The Windows virtual key code, which the DOM's `key` and `code` come from.
    int          nativeCode{0};  ///< The system's own code of the key; 0 when unknown: macOS, which knows no other, is given that of `code`.
    char32_t     character{0};   ///< What the key types, 0 for none: given with the press.
    KeyModifiers modifiers{};
};

/// @brief The shape the page asks of the pointer; the host's window shows it.
enum class CursorShape : std::uint8_t {
    arrow,
    hand,
    text,
    wait,
    crosshair,
    move,
    resize,
    forbidden,
    hidden,
    other,
};

namespace detail {

    #ifdef __APPLE__
/// CEF makes an NSEvent of a key on macOS, where `key` and `code` come from the key's own code and its character, not from the
/// Windows code: those of `code` on an ANSI keyboard. The character is the one AppKit gives to a key that types none.
struct MacKey {
    int      code{0x7f};  ///< No key has this one.
    char16_t character{0};
};
[[nodiscard]] constexpr MacKey macKey(int code) noexcept {
    constexpr std::array<int, 26> letters{0, 11, 8, 2, 14, 3, 5, 4, 34, 38, 40, 37, 46, 45, 31, 35, 12, 15, 1, 17, 32, 9, 13, 7, 16, 6};
    constexpr std::array<int, 10> digits{29, 18, 19, 20, 21, 23, 22, 26, 28, 25};
    constexpr std::array<int, 12> functions{122, 120, 99, 118, 96, 97, 98, 100, 101, 109, 103, 111};
    if (code >= 'A' && code <= 'Z')
        return {letters[static_cast<std::size_t>(code - 'A')]};
    if (code >= '0' && code <= '9')
        return {digits[static_cast<std::size_t>(code - '0')]};
    if (code >= 0x70 && code <= 0x7b)
        return {functions[static_cast<std::size_t>(code - 0x70)], static_cast<char16_t>(0xf704 + code - 0x70)};
    switch (code) {
        case 0x08:
            return {51, 0x7f};     // backspace
        case 0x09:
            return {48, 0x09};     // tab
        case 0x0d:
            return {36, 0x0d};     // enter
        case 0x10:
            return {56};           // shift
        case 0x11:
            return {59};           // control
        case 0x12:
            return {58};           // alt
        case 0x1b:
            return {53, 0x1b};     // escape
        case 0x20:
            return {49, 0x20};     // space
        case 0x21:
            return {116, 0xf72c};  // page up
        case 0x22:
            return {121, 0xf72d};  // page down
        case 0x23:
            return {119, 0xf72b};  // end
        case 0x24:
            return {115, 0xf729};  // home
        case 0x25:
            return {123, 0xf702};  // left
        case 0x26:
            return {126, 0xf700};  // up
        case 0x27:
            return {124, 0xf703};  // right
        case 0x28:
            return {125, 0xf701};  // down
        case 0x2e:
            return {117, 0xf728};  // delete
        case 0x5b:
            return {55};           // command
        case 0xba:
            return {41};           // ;
        case 0xbb:
            return {24};           // =
        case 0xbc:
            return {43};           // ,
        case 0xbd:
            return {27};           // -
        case 0xbe:
            return {47};           // .
        case 0xbf:
            return {44};           // /
        case 0xc0:
            return {50};           // `
        case 0xdb:
            return {33};           // [
        case 0xdc:
            return {42};           // backslash
        case 0xdd:
            return {30};           // ]
        case 0xde:
            return {39};           // '
        default:
            return {};
    }
}
    #endif

/// What a view was told of its inputs, and what it holds: buttons, contacts, a drag of the page's own.
class OffscreenInput {
public:
    static constexpr int away = -10'000;  ///< Where a cancelled contact is released: on no element.

    /// The next events go to `host`, its view painted `ratio` pixels per logical unit from `origin`.
    void target(CefRefPtr<CefBrowserHost> browser, graphics::Point origin_, double ratio) {
        host   = std::move(browser);
        origin = origin_;
        scale  = ratio;
    }

    void pointer(const graphics::PointerEvent& event, const KeyModifiers& keys) {
        if (!host)
            return;
        if (event.type == graphics::PointerType::mouse)
            mouse(event, keys);
        else
            contact(event, keys);
    }
    /// The pointer is gone from the page: over the scene, or out of the window.
    void leave() {
        if (host)
            host->SendMouseMoveEvent(last, true);
    }
    void wheel(const graphics::WheelEvent& event, const KeyModifiers& keys) {
        if (!host)
            return;
        // CEF counts a positive delta upwards and to the left.
        host->SendMouseWheelEvent(at(event.position, flags(keys) | flags(event.modifiers) | buttonFlags()),
                                  static_cast<int>(std::lround(-event.deltaX * scale)),
                                  static_cast<int>(std::lround(-event.deltaY * scale)));
    }
    void key(const KeyInput& input) {
        if (!host)
            return;
        CefKeyEvent event;
        event.windows_key_code = input.code;
        event.native_key_code  = input.nativeCode;
        event.modifiers        = flags(input.modifiers);
        event.is_system_key    = false;
        const bool single      = input.character <= 0xffff;
        const auto character   = single ? static_cast<char16_t>(input.character) : char16_t{0};
        event.character = event.unmodified_character = character;
    #ifdef __APPLE__
        const auto mac = macKey(input.code);
        if (input.nativeCode == 0)
            event.native_key_code = mac.code;
        if (input.character == 0)
            event.character = event.unmodified_character = mac.character;
    #endif
        event.type = input.down ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
        host->SendKeyEvent(event);
        // A key that types sends its character apart; with a command key it types nothing.
        if (!input.down || input.character == 0 || input.modifiers.meta || (input.modifiers.control && !input.modifiers.altGraph))
            return;
        if (input.modifiers.altGraph)  // text, however the system reports the key: not a shortcut
            event.modifiers = flags({.shift = input.modifiers.shift});
        // Above U+FFFF a character is two UTF-16 units, each sent in its turn.
        const auto                    above = static_cast<std::uint32_t>(input.character) - 0x10000U;
        const std::array<char16_t, 2> units{single ? character : static_cast<char16_t>(0xd800U + (above >> 10U)),
                                            single ? char16_t{0} : static_cast<char16_t>(0xdc00U + (above & 0x3ffU))};
        for (const auto unit : units) {
            if (unit == 0)
                continue;
            event.type      = KEYEVENT_CHAR;
            event.character = event.unmodified_character = unit;
            event.windows_key_code                       = unit;
            host->SendKeyEvent(event);
        }
    }

    /// The router took this contact back from the page: only it is cancelled, the others go on.
    void cancel(graphics::ContactId contactId) {
        if (!host)
            return;
        if (const auto found = touches.find(contactId); found != touches.end()) {
            touch(found->second.id, CEF_TET_CANCELLED, found->second.at, 0, found->second.type);
            touches.erase(found);
        }
    }
    /// The same for a contact the router knows by its identifier only: a finger's, else the mouse's.
    void takeBack(graphics::ContactId contactId) {
        if (touches.contains(contactId))
            cancel(contactId);
        else if (contactId == mouseContact)
            cancelMouse();
    }
    /// The system takes back what is held: the page sees no click.
    void cancel() {
        if (!host)
            return;
        for (const auto& [contactId, held_] : std::exchange(touches, {}))
            touch(held_.id, CEF_TET_CANCELLED, held_.at, 0, held_.type);
        cancelMouse();
    }

private:
    void cancelMouse() {
        if (dragData) {
            host->DragTargetDragLeave();
            endDrag(DRAG_OPERATION_NONE);
        }
        if (held != 0) {
            CefMouseEvent outside = last;
            outside.x = outside.y = away;
            host->SendMouseMoveEvent(outside, false);
            for (const auto& [bit, button] : buttons)
                if (held & bit) {
                    held &= ~bit;
                    host->SendMouseClickEvent(outside, button, true, 1);
                }
            host->SendCaptureLostEvent();
        }
        clicks = 0;
    }

public:
    /// The view is gone: nothing is held any more.
    void forget() {
        host     = nullptr;
        dragData = nullptr;
        held     = 0;
        clicks   = 0;
        touches.clear();
    }

    /// The page starts a drag of its own: it is followed with the pointer, inside the view only.
    void startDrag(CefRefPtr<CefDragData> data, cef_drag_operations_mask_t operations) {
        if (!host)
            return;
        dragData   = data;
        allowed    = operations;
        dragEffect = DRAG_OPERATION_NONE;
        dragData->ResetFileContents();  // nothing leaves the page as a file
        host->DragTargetDragEnter(dragData, last, allowed);
    }
    void dragCursor(cef_drag_operations_mask_t operation) {
        dragEffect = operation;
    }
    [[nodiscard]] bool dragging() const noexcept {
        return dragData != nullptr;
    }

private:
    struct Contact {
        int                id;
        cef_pointer_type_t type;
        CefMouseEvent      at;  ///< Where it was last: its cancellation happens there.
    };
    static constexpr std::pair<std::uint32_t, cef_mouse_button_type_t> buttons[]{
        {1U,   MBT_LEFT},
        {2U,  MBT_RIGHT},
        {4U, MBT_MIDDLE}
    };

    [[nodiscard]] static std::uint32_t flag(bool set, cef_event_flags_t value) noexcept {
        return set ? static_cast<std::uint32_t>(value) : 0U;
    }
    [[nodiscard]] static std::uint32_t flags(const KeyModifiers& keys) noexcept {
        return flag(keys.shift, EVENTFLAG_SHIFT_DOWN) | flag(keys.control, EVENTFLAG_CONTROL_DOWN) | flag(keys.alt, EVENTFLAG_ALT_DOWN)
               | flag(keys.meta, EVENTFLAG_COMMAND_DOWN);
    }
    /// The keys an event of a scene's adapter carries, added to those the host says apart.
    [[nodiscard]] static std::uint32_t flags(std::uint8_t held) noexcept {
        return flag((held & graphics::modifier::shift) != 0, EVENTFLAG_SHIFT_DOWN) | flag((held & graphics::modifier::control) != 0, EVENTFLAG_CONTROL_DOWN)
               | flag((held & graphics::modifier::alt) != 0, EVENTFLAG_ALT_DOWN) | flag((held & graphics::modifier::meta) != 0, EVENTFLAG_COMMAND_DOWN);
    }
    [[nodiscard]] std::uint32_t buttonFlags() const noexcept {
        return flag((held & 1U) != 0, EVENTFLAG_LEFT_MOUSE_BUTTON) | flag((held & 2U) != 0, EVENTFLAG_RIGHT_MOUSE_BUTTON)
               | flag((held & 4U) != 0, EVENTFLAG_MIDDLE_MOUSE_BUTTON);
    }
    [[nodiscard]] CefMouseEvent at(graphics::Point position, std::uint32_t modifiers) const {
        CefMouseEvent event;
        event.x         = static_cast<int>(std::lround((position.x - origin.x) * scale));
        event.y         = static_cast<int>(std::lround((position.y - origin.y) * scale));
        event.modifiers = modifiers;
        return event;
    }

    void mouse(const graphics::PointerEvent& event, const KeyModifiers& keys) {
        using enum graphics::PointerPhase;
        if (event.phase == cancelled)
            return cancelMouse();
        // Gone over the edge with a button down, the press goes on: its release or its cancellation ends it.
        if (event.phase == left) {
            last = at(event.position, flags(keys) | flags(event.modifiers) | buttonFlags());
            return host->SendMouseMoveEvent(last, true);
        }
        mouseContact               = event.contact;
        const std::uint32_t before = held;
        const std::uint32_t now    = event.phase == hover || event.phase == ended ? 0U : event.buttons & 7U;
        held                       = now;
        last                       = at(event.position, flags(keys) | flags(event.modifiers) | buttonFlags());
        if (now == before) {
            if (dragData)
                return host->DragTargetDragOver(last, allowed);
            return host->SendMouseMoveEvent(last, false);
        }
        for (const auto& [bit, button] : buttons) {
            if (((before ^ now) & bit) == 0)
                continue;
            const bool up = (before & bit) != 0;
            if (up && dragData && button == MBT_LEFT) {
                host->DragTargetDragOver(last, allowed);
                host->DragTargetDrop(last);
                endDrag(dragEffect);
                continue;
            }
            if (!up) {
                // Presses at the same place in quick succession count up: a double click selects a word.
                const bool again = button == pressed && event.time - pressedAt < std::chrono::milliseconds{500} && std::abs(last.x - pressedX) <= 4
                                   && std::abs(last.y - pressedY) <= 4;
                clicks           = again ? clicks % 3 + 1 : 1;
                pressed          = button;
                pressedAt        = event.time;
                pressedX         = last.x;
                pressedY         = last.y;
            }
            host->SendMouseClickEvent(last, button, up, std::max(1, clicks));
        }
    }

    /// A finger or a pen is given as a touch only: the page makes its own click of a tap, and none is added.
    void contact(const graphics::PointerEvent& event, const KeyModifiers& keys) {
        using enum graphics::PointerPhase;
        const auto type     = event.type == graphics::PointerType::pen ? CEF_POINTER_TYPE_PEN : CEF_POINTER_TYPE_TOUCH;
        const auto where    = at(event.position, flags(keys) | flags(event.modifiers));
        const auto pressure = static_cast<float>(event.pressure.value_or(0));
        if (event.phase == began) {
            cancel(event.contact);  // an identifier used again while still down: its old contact ends first
            touch(identifier(event.contact, type), CEF_TET_PRESSED, where, pressure, type);
            touches[event.contact].at = where;
        } else if (const auto found = touches.find(event.contact); found != touches.end()) {
            found->second.at = where;
            const auto id    = found->second.id;
            const auto phase = event.phase == moved ? CEF_TET_MOVED : event.phase == ended ? CEF_TET_RELEASED : CEF_TET_CANCELLED;
            if (phase != CEF_TET_MOVED)
                touches.erase(found);
            touch(id, phase, where, pressure, type);
        }
    }
    /// The browser's number for a contact of the host, whose own is wider: the smallest one no active contact has.
    [[nodiscard]] int identifier(graphics::ContactId contactId, cef_pointer_type_t type) {
        int id = 0;
        while (std::ranges::any_of(touches, [id](const auto& each) {
            return each.second.id == id;
        }))
            ++id;
        touches.emplace(contactId, Contact{id, type, {}});
        return id;
    }
    void touch(int id, cef_touch_event_type_t phase, const CefMouseEvent& where, float pressure, cef_pointer_type_t type) {
        CefTouchEvent event;
        event.id           = id;
        event.x            = static_cast<float>(where.x);
        event.y            = static_cast<float>(where.y);
        event.pressure     = pressure;
        event.type         = phase;
        event.modifiers    = where.modifiers;
        event.pointer_type = type;
        host->SendTouchEvent(event);
    }

    void endDrag(cef_drag_operations_mask_t operation) {
        dragData = nullptr;
        host->DragSourceEndedAt(last.x, last.y, static_cast<CefBrowserHost::DragOperationsMask>(operation));
        host->DragSourceSystemDragEnded();
    }

    CefRefPtr<CefBrowserHost>              host;
    graphics::Point                        origin{};
    double                                 scale{1};
    CefMouseEvent                          last{};
    graphics::ContactId                    mouseContact{graphics::MouseStream::contact};
    std::uint32_t                          held{0};
    std::map<graphics::ContactId, Contact> touches;
    CefRefPtr<CefDragData>                 dragData;
    CefBrowserHost::DragOperationsMask     allowed{};
    cef_drag_operations_mask_t             dragEffect{DRAG_OPERATION_NONE};
    cef_mouse_button_type_t                pressed{MBT_LEFT};
    std::chrono::nanoseconds               pressedAt{0};
    int                                    pressedX{0}, pressedY{0}, clicks{0};
};

[[nodiscard]] inline CursorShape cursorShape(cef_cursor_type_t type) noexcept {
    switch (type) {
        case CT_POINTER:
            return CursorShape::arrow;
        case CT_HAND:
            return CursorShape::hand;
        case CT_IBEAM:
        case CT_VERTICALTEXT:
            return CursorShape::text;
        case CT_WAIT:
        case CT_PROGRESS:
            return CursorShape::wait;
        case CT_CROSS:
            return CursorShape::crosshair;
        case CT_MOVE:
        case CT_GRAB:
        case CT_GRABBING:
            return CursorShape::move;
        case CT_EASTWESTRESIZE:
        case CT_NORTHSOUTHRESIZE:
        case CT_NORTHEASTSOUTHWESTRESIZE:
        case CT_NORTHWESTSOUTHEASTRESIZE:
        case CT_EASTRESIZE:
        case CT_NORTHRESIZE:
        case CT_WESTRESIZE:
        case CT_SOUTHRESIZE:
        case CT_COLUMNRESIZE:
        case CT_ROWRESIZE:
            return CursorShape::resize;
        case CT_NOTALLOWED:
        case CT_NODROP:
            return CursorShape::forbidden;
        case CT_NONE:
            return CursorShape::hidden;
        default:
            return CursorShape::other;
    }
}

}  // namespace detail
}  // namespace webfront::cef

#endif  // WEBFRONT_EMBED_CEF
