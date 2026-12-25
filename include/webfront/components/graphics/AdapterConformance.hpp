// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — components/graphics
// Role: The fixture every adapter of ADR-031 passes: deferred creation, refusal, loss, closing during a borrow, isolation.
// Thread: ui-loop | Alloc: unrestricted
// LLM: no test framework: returns the failures as text, so a unit test, a window test or a project outside the tree runs it

// The conformance of an adapter (#923). The adapter provides an `AdapterDriver` over its toolkit (a loop turned by the
// driver, a window it can make, lose, resize and close) and `adapterConformance()` runs the scenarios that every adapter
// owes the contract, returning what it found wrong, empty when the adapter conforms:
//
// @code
// auto failures = webfront::graphics::adapterConformance([](AdapterKind kind) { return std::make_unique<MyDriver>(kind); });
// @endcode
//
// The driver of the test host (`test/unit/GraphicsDesktopTests.cpp`) runs it without a GPU; the GTK 4 adapter (#930) runs it in a
// real window. Everything is called on the interface thread, which is the calling thread: `pump()` is the only way the loop turns.

#pragma once

#include "../../frontend/UIExecutor.hpp"
#include "Desktop.hpp"
#include "Routing.hpp"
#include "Session.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace webfront::graphics {

/// @brief What a driver is asked to be.
enum class AdapterKind : std::uint8_t {
    full,        ///< A window with a surface the toolkit can make.
    noGraphics,  ///< A window of a toolkit that cannot present natively: offers nothing, with the reason.
};

/// @brief What the toolkit still holds for a driver's window.
struct AdapterResources {
    std::size_t views{0};           ///< Mounted web views not destroyed.
    std::size_t surfaces{0};        ///< Announced and not released.
    std::size_t released{0};        ///< Releases made.
    std::size_t releasedTwice{0};   ///< Always 0.
    std::size_t releasedAbroad{0};  ///< Releases off the interface thread: always 0.
    std::size_t nestedLoops{0};     ///< Loops started inside an operation of the session: always 0.
};

/// @brief An adapter's window and loop as the fixture drives them. The adapter implements it for its toolkit.
class AdapterDriver {
public:
    AdapterDriver()                                = default;
    AdapterDriver(const AdapterDriver&)            = delete;
    AdapterDriver& operator=(const AdapterDriver&) = delete;
    AdapterDriver(AdapterDriver&&)                 = delete;
    AdapterDriver& operator=(AdapterDriver&&)      = delete;
    virtual ~AdapterDriver()                       = default;

    /// What the fixture asks of the adapter: the configuration its window offers (a native target by default).
    [[nodiscard]] virtual Request request() const {
        return {
            .preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit},
            .fallbacks = {}
        };
    }
    /// The window's container, the one `attachDesktop()` is given.
    [[nodiscard]] virtual std::shared_ptr<SurfaceContainer> container() = 0;
    /// Whether the system takes the surface back when its callback returns, as Android does: `loseTarget()` and `closeWindow()` then
    /// return only once the borrows are back, and the fixture returns them from an engine's thread meanwhile.
    [[nodiscard]] virtual bool waitsForBorrows() const {
        return false;
    }
    /// The interface loop the window runs in.
    [[nodiscard]] virtual frontend::UIExecutor loop() = 0;
    /// Turns the loop until nothing is pending, without waiting for an event that has not happened.
    virtual void pump() = 0;
    /// The toolkit starts making a surface and completes it only at `completeSurface()`.
    virtual void deferSurface()    = 0;
    virtual void completeSurface() = 0;
    /// The toolkit could not make the surface.
    virtual void refuseSurface(std::string why) = 0;
    /// The surface was destroyed under the window.
    virtual void loseTarget()                  = 0;
    virtual void resize(int width, int height) = 0;
    /// The user closes the window.
    virtual void closeWindow() = 0;
    /// The loop ends, after the window closed.
    virtual void                           endLoop()   = 0;
    [[nodiscard]] virtual AdapterResources resources() = 0;
};

using AdapterFactory = std::function<std::unique_ptr<AdapterDriver>(AdapterKind)>;

namespace detail {

class Findings {
    std::vector<std::string> list;
    std::string              scenario;

public:
    void begin(std::string name) {
        scenario = std::move(name);
    }
    void expect(bool condition, std::string_view what) {
        if (!condition)
            list.push_back(scenario + ": " + std::string(what));
    }
    [[nodiscard]] std::vector<std::string> take() {
        return std::move(list);
    }
};

/// Turns the loop until `done` holds; false when it does not hold after a bounded number of turns.
inline bool pumpUntil(AdapterDriver& driver, const std::function<bool()>& done, int turns = 200) {
    for (int turn = 0; turn < turns; ++turn) {
        driver.pump();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

/// Runs `loss`, which waits for `lease`, while an engine's thread sees the surface revoked and only then returns the borrow. What it saw.
inline bool returnedDuring(Lease& lease, const std::function<void()>& loss) {
    bool        revoked = false;
    std::thread engine([&] {
        for (int turn = 0; turn < 2000 && !revoked; ++turn) {
            revoked = !lease.current();
            if (!revoked)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        lease.release();
    });
    loss();
    engine.join();
    return revoked;
}

inline AttachOptions conformanceOptions(const AdapterDriver& driver) {
    return {.capabilities = driver.request(), .url = "http://127.0.0.1:9002/", .proofs = {}, .listener = {}};
}

/// Attaches as an application would, from the interface thread, and checks that nothing waited for the loop.
inline std::optional<Session> attachAndCheck(AdapterDriver& driver, Findings& findings, bool expectSuccess = true, std::string* refusal = nullptr) {
    auto       future = attachDesktop(driver.loop(), driver.container(), conformanceOptions(driver));
    const bool ready  = future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    findings.expect(!ready, "attachDesktop() returned a result before the loop turned: it must not run the attachment itself");
    if (!pumpUntil(driver, [&] {
            return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        })) {
        findings.expect(false, "the attachment never completed");
        return std::nullopt;
    }
    auto outcome = future.get();
    if (!outcome) {
        findings.expect(!expectSuccess, "the attachment failed: " + outcome.error().message);
        if (refusal) {
            // A refusal of the offer is a refusal of the capabilities, with the reason the container gave, not another failure.
            findings.expect(outcome.error().error == AttachError::capabilities,
                            "the attachment failed for another reason than the capabilities: " + outcome.error().message);
            *refusal = outcome.error().message;
        }
        return std::nullopt;
    }
    findings.expect(expectSuccess, "the attachment succeeded where a refusal was expected");
    findings.expect(driver.resources().nestedLoops == 0, "the attachment started a loop inside the interface thread");
    return std::move(*outcome);
}

inline void makeSurface(AdapterDriver& driver, Session& session, Findings& findings) {
    driver.deferSurface();
    driver.pump();
    findings.expect(!session.surface().snapshot().presentable(), "a surface still being created was presentable");
    driver.completeSurface();
    findings.expect(pumpUntil(driver,
                              [&] {
                                  return session.surface().snapshot().presentable();
                              }),
                    "the surface never became presentable");
}

}  // namespace detail

/// @brief Runs the scenarios on drivers made by `make`; the failures found, empty when the adapter conforms.
[[nodiscard]] inline std::vector<std::string> adapterConformance(const AdapterFactory& make) {
    detail::Findings findings;

    findings.begin("deferred creation");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            findings.expect(session->surface().snapshot().state == SurfaceState::none, "a session without a surface said otherwise");
            findings.expect(!session->surface().borrow().has_value(), "a borrow was lent before any surface");
            detail::makeSurface(*driver, *session, findings);
            auto lease = session->surface().borrow();
            findings.expect(lease.has_value() && lease->current() && lease->native() != nullptr, "no borrow of the created surface");
            findings.expect(driver->resources().views == 1, "the session has not mounted exactly one view");
        }
    }

    findings.begin("refusal and recovery");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            driver->deferSurface();
            driver->refuseSurface("no GPU for this test");
            driver->pump();
            const auto state = session->surface().snapshot();
            findings.expect(state.state == SurfaceState::none, "a refused surface is available");
            findings.expect(state.diagnostic.find("no GPU for this test") != std::string::npos, "the refusal was not published");
            findings.expect(driver->resources().surfaces == 0, "a refused surface is held");
            detail::makeSurface(*driver, *session, findings);
        }
    }

    findings.begin("explicit refusal of the offer");
    {
        auto        driver = make(AdapterKind::noGraphics);
        std::string why;
        auto        session = detail::attachAndCheck(*driver, findings, false, &why);
        findings.expect(!session.has_value(), "a toolkit with nothing to offer attached");
        const auto reason = driver->container()->offer().unavailable;
        findings.expect(!reason.empty() && why.find(reason) != std::string::npos,
                        "the refusal does not carry the reason the container gave for offering nothing");
        findings.expect(driver->resources().views == 0, "a refused attachment left a view");
    }

    findings.begin("loss of the target");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            detail::makeSurface(*driver, *session, findings);
            auto lease = session->surface().borrow();
            findings.expect(lease.has_value(), "a presentable surface could not be borrowed, so the loss of the target was not exercised");
            if (lease) {
                const auto generation = lease->generation();
                if (driver->waitsForBorrows()) {
                    const bool revoked = detail::returnedDuring(*lease, [&] {
                        driver->loseTarget();
                        findings.expect(driver->resources().surfaces == 0, "the system took back a surface that was still held");
                    });
                    findings.expect(revoked, "a lost surface stayed current");
                    findings.expect(!session->surface().borrow().has_value(), "a lost surface was lent again");
                } else {
                    driver->loseTarget();
                    driver->pump();
                    findings.expect(!lease->current(), "a lost surface stayed current");
                    findings.expect(!session->surface().borrow().has_value(), "a lost surface was lent again");
                    findings.expect(driver->resources().surfaces == 1, "the surface was released under a borrow");
                    lease->release();
                }
                driver->pump();
                findings.expect(driver->resources().surfaces == 0 && driver->resources().released == 1,
                                "the lost surface was not released once, after the borrow");
                detail::makeSurface(*driver, *session, findings);
                auto again = session->surface().borrow();
                findings.expect(again.has_value() && again->generation() > generation, "the new surface is not a later generation");
            }
        }
    }

    findings.begin("resize");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            detail::makeSurface(*driver, *session, findings);
            const auto before = session->surface().snapshot();
            driver->resize(640, 360);
            // A toolkit may deliver the new size at a later turn than the first one: wait for what the session is told.
            detail::pumpUntil(*driver, [&] {
                const auto now = session->surface().snapshot();
                return now.geometry && now.geometry->bounds.width == 640 && now.geometry->bounds.height == 360;
            });
            const auto after = session->surface().snapshot();
            findings.expect(after.revision > before.revision, "a resize published no new revision");
            // The size that was asked for is in the toolkit's logical units; the pixels are that times the display's scale, which is
            // not the fixture's to know (a fractional scale gives 960 pixels for 640 units).
            findings.expect(after.geometry && after.geometry->bounds.width == 640 && after.geometry->bounds.height == 360,
                            "the published geometry is not the resized one");
            findings.expect(after.generation == before.generation, "a resize replaced the surface");
        }
    }

    findings.begin("routing over the published geometry");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            detail::makeSurface(*driver, *session, findings);
            auto        queue = std::make_shared<SceneInputQueue>();
            InputRouter router{queue};
            const auto  follow = [&] {
                const auto shown = session->surface().snapshot();
                if (shown.presentable() && shown.geometry)
                    router.surface(shown.generation, *shown.geometry);
                return shown;
            };
            const auto first = follow();
            router.view(session->view());
            findings.expect(first.geometry && first.geometry->bounds.width > 0, "a presentable surface has no size to route over");
            if (first.geometry) {
                const auto  bounds = first.geometry->bounds;
                const Point middle{bounds.x + bounds.width / 2, bounds.y + bounds.height / 2};
                findings.expect(router.recipientAt(middle) == Recipient::page, "without regions the page did not keep the input");
                RegionSet nothing{.view           = session->view(),
                                  .generation     = first.generation,
                                  .epoch          = router.epoch(),
                                  .document       = 1,
                                  .sequence       = 1,
                                  .viewportWidth  = bounds.width,
                                  .viewportHeight = bounds.height};
                findings.expect(router.publish(nothing) == RegionsVerdict::accepted, "regions of the current surface were refused");
                findings.expect(router.pointer({.contact = 1, .phase = PointerPhase::began, .position = middle}).to == Recipient::scene,
                                "a contact outside every region of the page did not reach the scene");
                const auto begun  = queue->drain();
                const auto pixels = first.geometry->pixels();
                const auto at     = begun.empty() ? nullptr : std::get_if<ScenePointer>(&begun.front());
                // A scene turned a quarter has its width along the surface's height.
                const bool turned = first.geometry->rotation == Rotation::quarter || first.geometry->rotation == Rotation::threeQuarters;
                const auto across = turned ? pixels.height : pixels.width, down = turned ? pixels.width : pixels.height;
                findings.expect(at != nullptr && at->at.pixelX > 0 && at->at.pixelY > 0 && at->at.pixelX < across && at->at.pixelY < down,
                                "the middle of the surface was not mapped inside its pixels");

                driver->resize(640, 360);
                detail::pumpUntil(*driver, [&] {
                    const auto now = session->surface().snapshot();
                    return now.geometry && now.geometry->bounds.width == 640;
                });
                follow();
                findings.expect(router.regionsState() == RegionsState::stale, "regions measured before a resize stayed valid");

                driver->loseTarget();
                driver->pump();
                static_cast<void>(router.release(ReleaseCause::surfaceLost));
                const auto ended     = queue->drain();
                const bool cancelled = std::ranges::any_of(ended, [](const SceneInput& input) {
                    const auto* pointer = std::get_if<ScenePointer>(&input);
                    return pointer && pointer->event.phase == PointerPhase::cancelled;
                });
                findings.expect(cancelled, "a contact of the scene was not cancelled when its surface was lost");
                findings.expect(!session->surface().snapshot().presentable(), "a lost surface was still presentable");
            }
        }
    }

    findings.begin("closing during a borrow");
    {
        auto driver  = make(AdapterKind::full);
        auto session = detail::attachAndCheck(*driver, findings);
        if (session) {
            detail::makeSurface(*driver, *session, findings);
            auto       lease = session->surface().borrow();
            const bool waits = driver->waitsForBorrows();
            if (waits && lease)
                findings.expect(detail::returnedDuring(*lease,
                                                       [&] {
                                                           driver->closeWindow();
                                                           findings.expect(driver->resources().surfaces == 0,
                                                                           "the system took back a surface that was still held");
                                                       }),
                                "a borrow of a closed window stayed current");
            else
                driver->closeWindow();
            driver->pump();
            findings.expect(!session->attached(), "the session survived the closing of its window");
            findings.expect(driver->resources().views == 0, "the view outlived the window");
            findings.expect(lease.has_value(), "a presentable surface could not be borrowed");
            if (lease && !waits) {
                findings.expect(!lease->current(), "a borrow of a closed window stayed current");
                findings.expect(driver->resources().surfaces == 1, "the surface was released under a borrow");
                // The engine returns its lease from its own thread: the release still runs on the interface thread, once.
                std::thread engine([&lease] {
                    lease->release();
                });
                engine.join();
                findings.expect(driver->resources().releasedAbroad == 0, "the surface was released on the thread that returned the lease");
            }
            driver->pump();
            findings.expect(driver->resources().surfaces == 0 && driver->resources().released == 1, "the surface was not released once after the borrow");
            driver->endLoop();
            const auto after = driver->resources();
            findings.expect(after.releasedTwice == 0, "a surface was released twice");
            findings.expect(after.releasedAbroad == 0, "a surface was released off the interface thread");
        }
    }

    findings.begin("isolation of two windows");
    {
        auto first  = make(AdapterKind::full);
        auto second = make(AdapterKind::full);
        auto one    = detail::attachAndCheck(*first, findings);
        auto two    = detail::attachAndCheck(*second, findings);
        if (one && two) {
            detail::makeSurface(*first, *one, findings);
            detail::makeSurface(*second, *two, findings);
            findings.expect(one->view() != two->view(), "two windows share a view");
            first->closeWindow();
            first->pump();
            findings.expect(!one->attached() && two->attached(), "closing one window detached the other");
            findings.expect(two->surface().snapshot().presentable() && second->resources().surfaces == 1, "closing one window disturbed the other surface");
        }
    }

    return findings.take();
}

}  // namespace webfront::graphics
