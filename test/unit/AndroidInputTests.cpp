// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-25
//
// WebFront — tests/unit
// Role: The split of the MotionEvents of an Android activity between a native scene and the page over it.
// Thread: ui-loop | Alloc: unrestricted
// LLM: no JNI and no device: each step is a MotionEvent as WebFrontScene.java describes it, each answer what it would give the WebView

#include <webfront/frontend/AndroidInput.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::frontend::androidsurface;

namespace {

/// A phone of 360 by 800 logical units, whose page keeps clear of a status bar of 40, with a panel of 100 at the top of the page.
struct Phone {
    std::shared_ptr<SceneInputQueue> queue = std::make_shared<SceneInputQueue>(64);
    InputRouter                      router{queue};
    std::vector<ContactId>           takenBack{};
    RoutedInput                      input{.router = &router, .synchronize = [this] {
                          return std::exchange(takenBack, {});
                                           }};
    MotionSplit                      split{};
    std::vector<MotionPointer>       down{};  ///< What touches the screen, as every MotionEvent carries it.

    static constexpr Point panel{50, 60}, panelAgain{200, 100}, scene{100, 400}, sceneAgain{200, 500};

    Phone() {
        router.view(1);
        router.surface(1,
                       {
                           .bounds = {0,  0, 360, 800},
                           .scale  = 3,
                           .page   = LogicalRect{0, 40, 360, 760}
        });
        require(router.publish({.view           = router.viewId(),
                                .generation     = router.generation(),
                                .epoch          = router.epoch(),
                                .document       = 7,
                                .sequence       = 1,
                                .viewportWidth  = 360,
                                .viewportHeight = 760,
                                .regions        = {{0, 0, 360, 100, RegionKind::page}}})
                == RegionsVerdict::accepted);
    }

    PagePart touch(int id, Point at, PointerType type = PointerType::touch) {
        down.push_back({.id = id, .type = type, .at = at, .pressure = 0.5});
        return split.motion(input, {.action = down.size() == 1 ? MotionAction::down : MotionAction::pointerDown, .index = down.size() - 1, .pointers = down});
    }
    PagePart move() {
        return split.motion(input, {.action = MotionAction::move, .pointers = down});
    }
    PagePart lift(int id, bool withdrawn = false) {
        std::size_t index = 0;
        while (down.at(index).id != id)
            ++index;
        const auto part = split.motion(
            input,
            {.action = down.size() == 1 ? MotionAction::up : MotionAction::pointerUp, .index = index, .pointers = down, .withdrawn = withdrawn});
        down.erase(down.begin() + static_cast<std::ptrdiff_t>(index));
        return part;
    }
    PagePart alone(MotionAction action, Point at, PointerType type = PointerType::mouse, int buttons = 0) {
        return split.motion(input, {.action = action, .pointers = {{.id = 0, .type = type, .at = at}}, .buttons = buttons});
    }
    /// The contacts the scene received since the last call.
    std::vector<ScenePointer> received() {
        std::vector<ScenePointer> result;
        for (const auto& each : queue->drain())
            if (const auto* pointer = std::get_if<ScenePointer>(&each))
                result.push_back(*pointer);
        return result;
    }
};

PagePart part(MotionAction action, std::uint32_t pointers, int changed = 0) {
    return {.action = action, .pointers = pointers, .changed = changed};
}

}  // namespace

const Scenario androidGestures{
    "The fingers of one gesture are split between the scene and the page",
    {"graphics"},
    [] {
        Phone phone;
        given("a finger on the scene, then one on a panel of the page", [&] {
            require(phone.touch(0, Phone::scene) == PagePart{});
            const auto second = phone.touch(1, Phone::panel);
            then("the page sees a gesture that begins with its own finger", [&] {
                check(second == part(MotionAction::down, 0b10, 1));
                check(phone.move() == part(MotionAction::move, 0b10));
            });
            then("it ends in the page when that finger leaves, whatever the other one does", [&] {
                check(phone.lift(1) == part(MotionAction::up, 0b10, 1));
                check(phone.move() == PagePart{});
                check(phone.lift(0) == PagePart{});
            });
            then("the scene receives its own finger only, in its pixels", [&] {
                static_cast<void>(phone.move());
                static_cast<void>(phone.lift(0));
                const auto seen = phone.received();
                requireEqual(seen.size(), std::size_t{3});
                check(seen[0].event.phase == PointerPhase::began && seen[1].event.phase == PointerPhase::moved && seen[2].event.phase == PointerPhase::ended);
                for (const auto& each : seen)
                    check(each.event.contact == 1 && each.event.type == PointerType::touch && each.at.pixelX == 300 && each.at.pixelY == 1200);
                check(seen[0].event.buttons == 1 && seen[2].event.buttons == 0 && seen[0].event.pressure == 0.5);
            });
        });
        given("two fingers on the panel and one on the scene", [&] {
            check(phone.touch(3, Phone::panel) == part(MotionAction::down, 0b1000, 3));
            check(phone.touch(0, Phone::scene) == PagePart{});
            check(phone.touch(5, Phone::panelAgain) == part(MotionAction::pointerDown, 0b101000, 5));
            then("the page has both, then the one that stays", [&] {
                check(phone.lift(3) == part(MotionAction::pointerUp, 0b101000, 3));
                check(phone.move() == part(MotionAction::move, 0b100000));
                check(phone.lift(5) == part(MotionAction::up, 0b100000, 5));
            });
            then("a finger that leaves its side stays with whoever got it", [&] {
                phone.down[0].at = Phone::sceneAgain;
                phone.down[1].at = Phone::panel;
                check(phone.move() == part(MotionAction::move, 0b101000));
                check(phone.lift(0) == PagePart{});
            });
            then("the system's cancellation reaches both sides once", [&] {
                static_cast<void>(phone.received());
                check(phone.split.motion(phone.input, {.action = MotionAction::cancel, .pointers = phone.down}) == PagePart{.cancel = true});
                const auto seen = phone.received();
                check(seen.size() == 1 && seen[0].event.phase == PointerPhase::cancelled);
            });
            then("a palm the system withdraws is cancelled, not a tap", [&] {
                static_cast<void>(phone.received());
                check(phone.lift(0, true) == PagePart{});
                const auto seen = phone.received();
                check(seen.size() == 1 && seen[0].event.phase == PointerPhase::cancelled);
                check(phone.lift(3) == part(MotionAction::pointerUp, 0b101000, 3));
                check(phone.lift(5, true) == PagePart{.cancel = true});
            });
        });
        given("a finger beside the page, on the status bar it keeps clear of", [&] {
            check(phone.touch(0, {180, 20}) == PagePart{});
            then("it is the scene's", [&] {
                requireEqual(phone.received().size(), std::size_t{1});
            });
        });
    }};

const Scenario androidWithdrawn{"The page loses the gesture that the router takes back", {"graphics"}, [] {
                                    Phone phone;
                                    static_cast<void>(phone.touch(0, Phone::panel));
                                    static_cast<void>(phone.touch(1, Phone::scene));
                                    given("contacts the router took back since the last event", [&] {
                                        phone.takenBack = phone.router.release(ReleaseCause::focusLost);
                                        requireEqual(phone.takenBack.size(), std::size_t{1});
                                        then("the page's gesture is cancelled once, and the rest of it is nobody's", [&] {
                                            check(phone.move() == PagePart{.cancel = true});
                                            check(phone.move() == PagePart{});
                                            check(phone.lift(0) == PagePart{});
                                            check(phone.lift(1) == PagePart{});
                                        });
                                    });
                                    given("another router, or none", [&] {
                                        phone.split.withdraw();
                                        phone.input = {};
                                        then("the page is told with the next event", [&] {
                                            check(phone.move() == PagePart{.cancel = true});
                                            check(phone.lift(1) == PagePart{});
                                        });
                                    });
                                }};

const Scenario androidPointers{
    "A mouse and a pen follow the regions of the page",
    {"graphics"},
    [] {
        Phone phone;
        given("a mouse that goes from the panel to the scene", [&] {
            check(phone.alone(MotionAction::hoverEnter, Phone::panel) == part(MotionAction::hoverEnter, 1));
            check(phone.alone(MotionAction::hoverMove, Phone::panelAgain) == part(MotionAction::hoverMove, 1));
            const auto over = phone.alone(MotionAction::hoverMove, Phone::scene);
            then("it leaves the page, and hovers over the scene", [&] {
                check(over == PagePart{.leave = true});
                const auto seen = phone.received();
                require(seen.size() == 1);
                check(seen[0].event.phase == PointerPhase::hover && seen[0].event.type == PointerType::mouse && seen[0].event.contact == 0);
            });
            then("it enters the page again when it comes back", [&] {
                check(phone.alone(MotionAction::hoverMove, Phone::panel) == part(MotionAction::hoverEnter, 1));
            });
        });
        given("a wheel", [&] {
            const auto turn = [&](Point at) {
                return phone.split.motion(phone.input,
                                          {.action = MotionAction::scroll, .pointers = {{.id = 0, .type = PointerType::mouse, .at = at}}, .scrollY = -1});
            };
            then("it scrolls what is under it, downwards when Android gives a negative step", [&] {
                check(turn(Phone::panel) == part(MotionAction::scroll, 1));
                check(turn(Phone::scene) == PagePart{});
                const auto inputs = phone.queue->drain();
                require(inputs.size() == 1);
                const auto* wheel = std::get_if<SceneWheel>(&inputs[0]);
                require(wheel != nullptr);
                check(wheel->event.deltaY == MotionSplit::wheelStep);
            });
        });
        given("the right button of a mouse, and the button of a pen", [&] {
            static_cast<void>(phone.alone(MotionAction::down, Phone::scene, PointerType::mouse, 0x2));
            check(phone.alone(MotionAction::buttonPress, Phone::scene, PointerType::mouse, 0x2) == PagePart{});
            static_cast<void>(phone.alone(MotionAction::up, Phone::scene));
            static_cast<void>(phone.alone(MotionAction::down, Phone::scene, PointerType::pen, 0x20));
            then("the scene knows which one is held", [&] {
                const auto seen = phone.received();
                require(seen.size() == 3);
                check(seen[0].event.buttons == 2);
                check(seen[2].event.buttons == 3 && seen[2].event.type == PointerType::pen);
            });
        });
        given("a drag of the scene with the left button, during which the right one is pressed then released", [&] {
            static_cast<void>(phone.alone(MotionAction::down, Phone::scene, PointerType::mouse, 0x1));
            static_cast<void>(phone.alone(MotionAction::buttonPress, Phone::scene, PointerType::mouse, 0x1));
            check(phone.alone(MotionAction::buttonPress, Phone::scene, PointerType::mouse, 0x3) == PagePart{});
            const auto both = phone.received();
            require(both.size() == 2);
            check(both[1].event.phase == PointerPhase::moved && both[1].event.buttons == 3);
            static_cast<void>(phone.alone(MotionAction::buttonRelease, Phone::scene, PointerType::mouse, 0x1));
            static_cast<void>(phone.alone(MotionAction::buttonRelease, Phone::scene, PointerType::mouse, 0));
            then("the scene learns each change, and the end from the contact", [&] {
                const auto seen = phone.received();
                require(seen.size() == 1);
                check(seen[0].event.phase == PointerPhase::moved && seen[0].event.buttons == 1);
            });
        });
        given("a click in the panel", [&] {
            check(phone.alone(MotionAction::down, Phone::panel, PointerType::mouse, 1) == part(MotionAction::down, 1));
            then("the page also gets the event of its button", [&] {
                check(phone.alone(MotionAction::buttonPress, Phone::panel, PointerType::mouse, 1) == part(MotionAction::buttonPress, 1));
            });
        });
    }};

const Scenario androidPacked{"The page's part of a MotionEvent crosses JNI in one number", {"graphics"}, [] {
                                 then("each field has its bits", [] {
                                     const auto bits = [](const PagePart& each) {
                                         return static_cast<std::uint64_t>(each.packed());
                                     };
                                     check(bits(PagePart{}) == std::uint64_t{15} << 32U);
                                     const auto all = bits(
                                         {.cancel = true, .leave = true, .action = MotionAction::pointerUp, .pointers = 0x8000'0001U, .changed = 31});
                                     check((all & 0xFFFF'FFFFU) == 0x8000'0001U);
                                     check((all >> 32U & 15U) == 6 && (all >> 36U & 31U) == 31 && (all >> 41U) == 3);
                                 });
                             }};
