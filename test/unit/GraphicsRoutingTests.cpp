// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/unit
// Role: Input routing on simulated events: coordinates, ownership of contacts, release causes, regions and the bounded queue.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 10; no toolkit, no GPU, no server; the sequence test counts one end for each beginning

#include <webfront/components/graphics/NativeInput.hpp>
#include <webfront/components/graphics/Routing.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;

namespace {

/// A view of 800 by 600 logical units at (10, 20), scale 1.5; a button of the page at the top left of the view.
struct Stage {
    std::shared_ptr<SceneInputQueue> queue = std::make_shared<SceneInputQueue>(64);
    InputRouter                      router{queue};
    Geometry                         geometry{
        .bounds = {10, 20, 800, 600},
        .scale  = 1.5
    };
    std::uint64_t sequence{0};

    Stage() {
        router.view(1);
        router.surface(1, geometry);
    }
    RegionSet regions(std::vector<Region> list, bool modal = false) {
        return {.view           = router.viewId(),
                .generation     = router.generation(),
                .epoch          = router.epoch(),
                .document       = 7,
                .sequence       = ++sequence,
                .viewportWidth  = 800,
                .viewportHeight = 600,
                .modal          = modal,
                .regions        = std::move(list)};
    }
    /// Publishes the button: 100 by 50 CSS pixels at the top left.
    void publishButton() {
        require(router.publish(regions({
                    {0, 0, 100, 50, RegionKind::page}
        }))
                == RegionsVerdict::accepted);
    }
    /// A position of the view, as the toolkit reports it in the container.
    static PointerEvent event(PointerPhase phase, double x, double y, ContactId contact = 1) {
        return {
            .contact  = contact,
            .type     = PointerType::touch,
            .phase    = phase,
            .position = {x + 10, y + 20},
            .buttons  = 1
        };
    }
    Recipient at(PointerPhase phase, double x, double y, ContactId contact = 1) {
        return router.pointer(event(phase, x, y, contact)).to;
    }
    std::vector<ScenePointer> pointers() {
        std::vector<ScenePointer> result;
        for (const auto& input : queue->drain())
            if (const auto* pointer = std::get_if<ScenePointer>(&input))
                result.push_back(*pointer);
        return result;
    }
};

bool close(double left, double right) {
    return std::fabs(left - right) < 1e-9;
}

const Scenario coordinates{"Given a surface with a fractional scale, When positions are converted", {"graphics"}, [] {
                               given("the origin of the container, the scale and each rotation", [] {
                                   Geometry geometry{
                                       .bounds = {10, 20, 800, 600},
                                       .scale  = 1.25
                                   };
                                   const auto upright = scenePoint(geometry, {110, 120});
                                   then("logical units start at the surface and pixels follow the scale", [=] {
                                       require(close(upright.x, 100) && close(upright.y, 100));
                                       // pixels() rounds the left edge 12.5 to 13, and pixel coordinates start there.
                                       require(close(upright.pixelX, 110 * 1.25 - 13) && close(upright.pixelY, 120 * 1.25 - 25));
                                   });
                                   geometry = {
                                       .bounds = {0, 0, 200, 100},
                                       .scale  = 2
                                   };
                                   const Point position{30, 10};  // 60, 20 in displayed pixels, of 400 by 200
                                   const auto  pixel = [&](Rotation rotation) {
                                       geometry.rotation = rotation;
                                       const auto at     = scenePoint(geometry, position);
                                       return std::pair{at.pixelX, at.pixelY};
                                   };
                                   const auto quarter = pixel(Rotation::quarter);
                                   const auto half    = pixel(Rotation::half);
                                   const auto three   = pixel(Rotation::threeQuarters);
                                   then("the rotation is taken out of the pixels", [=] {
                                       require(quarter == std::pair{20.0, 340.0});
                                       require(half == std::pair{340.0, 180.0});
                                       require(three == std::pair{180.0, 60.0});
                                   });
                               });
                           }};

const Scenario ownership{"Given published regions, When contacts move across the two zones", {"graphics"}, [] {
                             given("a button of the page and the rest to the scene", [] {
                                 Stage stage;
                                 stage.publishButton();
                                 when("a gesture starts in the scene and ends on the button", [&] {
                                     const auto first  = stage.at(PointerPhase::began, 400, 300);
                                     const auto moved  = stage.at(PointerPhase::moved, 50, 25);
                                     const auto last   = stage.at(PointerPhase::ended, 50, 25);
                                     const auto inputs = stage.pointers();
                                     then("the page receives nothing and the scene one beginning and one end", [=] {
                                         require(first == Recipient::scene && moved == Recipient::scene && last == Recipient::scene);
                                         require(inputs.size() == 3);
                                         require(inputs.front().event.phase == PointerPhase::began && inputs.back().event.phase == PointerPhase::ended);
                                     });
                                 });
                                 when("a gesture starts on the button and ends in the scene", [&] {
                                     const auto first  = stage.at(PointerPhase::began, 50, 25);
                                     const auto last   = stage.at(PointerPhase::ended, 400, 300);
                                     const auto inputs = stage.pointers();
                                     then("the scene receives nothing", [=] {
                                         require(first == Recipient::page && last == Recipient::page && inputs.empty());
                                     });
                                 });
                                 when("two contacts start in different zones and the regions change meanwhile", [&] {
                                     const auto finger = stage.at(PointerPhase::began, 400, 300, 2);
                                     const auto thumb  = stage.at(PointerPhase::began, 50, 25, 3);
                                     require(stage.router.publish(stage.regions({
                                                 {0, 0, 800, 600, RegionKind::page}
                                     }))
                                             == RegionsVerdict::accepted);
                                     const auto fingerEnd = stage.at(PointerPhase::ended, 400, 300, 2);
                                     const auto thumbEnd  = stage.at(PointerPhase::ended, 400, 300, 3);
                                     then("each keeps its owner", [=] {
                                         require(finger == Recipient::scene && fingerEnd == Recipient::scene);
                                         require(thumb == Recipient::page && thumbEnd == Recipient::page);
                                     });
                                 });
                                 when("a contact ends twice or moves after a cancellation", [&] {
                                     stage.publishButton();
                                     stage.at(PointerPhase::began, 400, 300);
                                     stage.at(PointerPhase::cancelled, 400, 300);
                                     const auto moved = stage.at(PointerPhase::moved, 400, 300);
                                     const auto ended = stage.at(PointerPhase::ended, 400, 300);
                                     then("what follows is ignored", [=] {
                                         require(moved == Recipient::none && ended == Recipient::none);
                                     });
                                 });
                             });
                         }};

const Scenario safeFallback{
    "Given no usable regions, When a contact starts",
    {"graphics"},
    [] {
        given("a router with a view and a surface", [] {
            Stage stage;
            then("before the first publication the page receives everything", [&] {
                require(stage.at(PointerPhase::began, 400, 300) == Recipient::page);
                require(stage.router.regionsState() == RegionsState::absent && !stage.router.diagnostic().empty());
            });
            when("the page published then the surface was resized", [&] {
                stage.publishButton();
                const auto early            = stage.regions({});
                stage.geometry.bounds.width = 700;
                stage.router.surface(1, stage.geometry);
                const auto state = stage.router.regionsState();
                const auto late  = stage.router.publish(early);
                then("the regions are stale until republished, and an old publication changes nothing", [&, state, late] {
                    require(state == RegionsState::stale && late == RegionsVerdict::staleEpoch);
                    require(stage.router.recipientAt({410, 320}) == Recipient::page);
                    require(stage.router.publish(stage.regions({})) == RegionsVerdict::accepted);
                    require(stage.router.recipientAt({410, 320}) == Recipient::scene);
                });
            });
            when("a publication is out of bounds, foreign or older", [&] {
                stage.publishButton();
                auto older                = stage.regions({});
                older.sequence            = 0;
                auto foreign              = stage.regions({});
                foreign.view              = 2;
                const auto oldVerdict     = stage.router.publish(older);
                const auto foreignVerdict = stage.router.publish(foreign);
                const auto kept           = stage.router.regionsState();
                auto       infinite       = stage.regions({
                    {0, 0, std::numeric_limits<double>::infinity(), 10, RegionKind::page}
                });
                const auto tooLarge       = stage.regions(std::vector<Region>(maxRegions + 1));
                const auto first          = stage.router.publish(infinite);
                const auto dropped        = stage.router.regionsState();
                const auto second         = stage.router.publish(tooLarge);
                then("the old and foreign ones are ignored, the invalid one drops the regions", [=] {
                    require(oldVerdict == RegionsVerdict::staleSequence && foreignVerdict == RegionsVerdict::foreignView);
                    require(kept == RegionsState::valid);
                    require(first == RegionsVerdict::outOfBounds && dropped == RegionsState::refused && second == RegionsVerdict::outOfBounds);
                });
            });
            when("a late publication follows a refusal or another document", [&] {
                auto       first    = stage.regions({
                    {0, 0, 100, 50, RegionKind::page}
                });
                auto       invalid  = stage.regions(std::vector<Region>(maxRegions + 1));
                const auto refused  = stage.router.publish(invalid);
                const auto late     = stage.router.publish(first);
                const auto after    = stage.router.regionsState();
                auto       reloaded = stage.regions({});
                reloaded.document   = 8;
                reloaded.sequence   = 1;
                const auto taken    = stage.router.publish(reloaded);
                auto       previous = stage.regions({
                    {0, 0, 800, 600, RegionKind::page}
                });  // the first document, a higher sequence
                const auto ignored  = stage.router.publish(previous);
                then("neither brings regions back", [&] {
                    require(refused == RegionsVerdict::outOfBounds && late == RegionsVerdict::staleSequence && after == RegionsState::refused);
                    require(taken == RegionsVerdict::accepted && ignored == RegionsVerdict::staleSequence);
                    require(stage.router.recipientAt({410, 320}) == Recipient::scene);
                });
            });
            when("a new document publishes its first sequence, holes and a modal", [&] {
                stage.publishButton();
                auto next          = stage.regions({
                    {  0,   0, 800, 600,  RegionKind::page},
                    {200, 200, 100, 100, RegionKind::scene}
                });
                next.document      = 8;
                next.sequence      = 1;
                const auto verdict = stage.router.publish(next);
                const auto hole    = stage.router.recipientAt({10 + 250, 20 + 250});
                const auto panel   = stage.router.recipientAt({10 + 400, 20 + 400});
                auto       modal   = next;
                modal.sequence     = 2;
                modal.modal        = true;
                require(stage.router.publish(modal) == RegionsVerdict::accepted);
                const auto covered = stage.router.recipientAt({10 + 250, 20 + 250});
                then("the highest region wins, and a modal takes the whole view", [=] {
                    require(verdict == RegionsVerdict::accepted && hole == Recipient::scene && panel == Recipient::page && covered == Recipient::page);
                });
            });
            when("the page is zoomed", [&] {
                stage.publishButton();
                auto zoomed           = stage.regions({
                    {0, 0, 100, 50, RegionKind::page}
                });
                zoomed.viewportWidth  = 400;  // zoom 200 %: a CSS pixel is two logical units
                zoomed.viewportHeight = 300;
                require(stage.router.publish(zoomed) == RegionsVerdict::accepted);
                then("the region covers twice as much of the view", [&] {
                    require(stage.router.recipientAt({10 + 150, 20 + 80}) == Recipient::page);
                    require(stage.router.recipientAt({10 + 210, 20 + 80}) == Recipient::scene);
                });
            });
        });
    }};

/// Contacts of both sides, a hover, a scroll and a pinch in progress.
void busy(Stage& stage) {
    stage.publishButton();
    require(stage.at(PointerPhase::began, 400, 300, 1) == Recipient::scene);
    require(stage.at(PointerPhase::began, 50, 25, 2) == Recipient::page);
    require(stage.router
                .wheel({
                    .position = {410, 320},
                    .deltaY   = 4,
                    .phase    = GesturePhase::began
    })
                .to
            == Recipient::scene);
    require(stage.router
                .gesture({
                    .phase    = GesturePhase::began,
                    .position = {410, 320}
    })
                .to
            == Recipient::scene);
}

std::map<PointerPhase, int> phases(const std::vector<SceneInput>& inputs) {
    std::map<PointerPhase, int> count;
    for (const auto& input : inputs)
        if (const auto* pointer = std::get_if<ScenePointer>(&input))
            ++count[pointer->event.phase];
    return count;
}

const Scenario releases{"Given contacts of both sides, When each release cause happens", {"graphics"}, [] {
                            given("every cause of the table", [] {
                                struct Row {
                                    ReleaseCause cause;
                                    bool         scene;
                                    bool         page;
                                };
                                for (const auto& row : {
                                         Row{   ReleaseCause::focusLost,  true,  true},
                                         Row{   ReleaseCause::suspended,  true,  true},
                                         Row{ ReleaseCause::surfaceLost,  true, false},
                                         Row{ReleaseCause::viewReplaced, false,  true},
                                         Row{ReleaseCause::disconnected, false,  true},
                                         Row{    ReleaseCause::detached,  true,  true}
                                }) {
                                    Stage stage;
                                    busy(stage);
                                    static_cast<void>(stage.queue->drain());
                                    const auto cancelled = stage.router.release(row.cause);
                                    const auto inputs    = stage.queue->drain();
                                    const auto sceneEnd  = stage.at(PointerPhase::ended, 400, 300, 1);
                                    const auto pageEnd   = stage.at(PointerPhase::ended, 50, 25, 2);
                                    then("cause ", static_cast<int>(row.cause), [=] {
                                        // The contact, the scroll and the pinch each get one cancellation, once.
                                        require(inputs.size() == (row.scene ? 3U : 0U));
                                        require(phases(inputs)[PointerPhase::cancelled] == (row.scene ? 1 : 0));
                                        require(cancelled == (row.page ? std::vector<ContactId>{2} : std::vector<ContactId>{}));
                                        require(sceneEnd == (row.scene ? Recipient::none : Recipient::scene));
                                        require(pageEnd == (row.page ? Recipient::none : Recipient::page));
                                    });
                                }
                            });
                            given("a replaced view and an old generation", [] {
                                Stage stage;
                                busy(stage);
                                const auto cancelled = stage.router.view(2);
                                stage.router.surface(2, stage.geometry);
                                auto late          = Stage::event(PointerPhase::began, 400, 300, 9);
                                late.generation    = 1;
                                const auto ignored = stage.router.pointer(late).to;
                                then("the page's contacts are cancelled, the regions dropped, the late event ignored", [&, cancelled, ignored] {
                                    require(cancelled == std::vector<ContactId>{2});
                                    require(stage.router.regionsState() == RegionsState::absent);
                                    require(ignored == Recipient::none);
                                });
                            });
                            given("an identifier reused without an end", [] {
                                Stage stage;
                                stage.publishButton();
                                stage.at(PointerPhase::began, 400, 300);
                                const auto second = stage.router.pointer(Stage::event(PointerPhase::began, 50, 25));
                                const auto inputs = stage.pointers();
                                then("the old contact is cancelled before the new one starts", [=] {
                                    require(second.to == Recipient::page && inputs.size() == 2);
                                    require(inputs.back().event.phase == PointerPhase::cancelled);
                                });
                            });
                        }};

const Scenario hoverWheelAndGestures{"Given published regions, When a pointer hovers, scrolls and pinches", {"graphics"}, [] {
                                         given("a button of the page", [] {
                                             Stage stage;
                                             stage.publishButton();
                                             const auto hover = [&](double x, double y) {
                                                 return stage.router.pointer(Stage::event(PointerPhase::hover, x, y, 0));
                                             };
                                             const auto onPage  = hover(50, 25);
                                             const auto toScene = hover(400, 300);
                                             const auto back    = hover(50, 25);
                                             const auto inputs  = stage.pointers();
                                             then("the recipient left behind is told", [=] {
                                                 require(onPage.to == Recipient::page && !onPage.leavePage);
                                                 require(toScene.to == Recipient::scene && toScene.leavePage);
                                                 require(back.to == Recipient::page && !back.leavePage);
                                                 require(inputs.size() == 2 && inputs.back().event.phase == PointerPhase::left);
                                             });
                                             when("a scroll starts on the page and goes on over the scene", [&] {
                                                 const auto wheel = [&](GesturePhase phase, double x, double y) {
                                                     return stage.router
                                                         .wheel({
                                                             .position = {x + 10, y + 20},
                                                             .deltaY   = 1,
                                                             .phase    = phase
                                                     })
                                                         .to;
                                                 };
                                                 const auto began   = wheel(GesturePhase::began, 50, 25);
                                                 const auto changed = wheel(GesturePhase::changed, 400, 300);
                                                 const auto ended   = wheel(GesturePhase::ended, 400, 300);
                                                 const auto plain   = wheel(GesturePhase::none, 400, 300);
                                                 then("it stays with the page, and a step without phase follows the pointer", [=] {
                                                     require(began == Recipient::page && changed == Recipient::page && ended == Recipient::page
                                                             && plain == Recipient::scene);
                                                 });
                                             });
                                         });
                                         given("a scroll over the scene that was refused or taken back", [] {
                                             auto        queue = std::make_shared<SceneInputQueue>(1);  // no room for both ends of a stream
                                             InputRouter router{queue};
                                             router.view(1);
                                             router.surface(1,
                                                            {
                                                                .bounds = {0, 0, 800, 600}
                                             });
                                             require(router.publish({.view           = 1,
                                                                     .generation     = 1,
                                                                     .epoch          = router.epoch(),
                                                                     .sequence       = 1,
                                                                     .viewportWidth  = 800,
                                                                     .viewportHeight = 600,
                                                                     .regions        = {{0, 0, 100, 100, RegionKind::page}}})
                                                     == RegionsVerdict::accepted);
                                             const auto wheel = [&](GesturePhase phase, double x) {
                                                 return router
                                                     .wheel({
                                                         .position = {x, 50},
                                                         .deltaY   = 1,
                                                         .phase    = phase
                                                 })
                                                     .to;
                                             };
                                             const auto refused = wheel(GesturePhase::began, 400);
                                             const auto onPage  = wheel(GesturePhase::changed, 50);
                                             const auto end     = wheel(GesturePhase::ended, 50);
                                             const auto own     = wheel(GesturePhase::began, 50);
                                             router.release(ReleaseCause::focusLost);
                                             const auto taken = wheel(GesturePhase::changed, 50);
                                             const auto step  = wheel(GesturePhase::none, 50);
                                             then("what is left of it reaches nobody, and a plain step still follows the pointer", [&] {
                                                 require(refused == Recipient::none && onPage == Recipient::none && end == Recipient::none);
                                                 require(own == Recipient::page && taken == Recipient::none && step == Recipient::page);
                                             });
                                         });
                                         given("a surface that is gone", [] {
                                             Stage stage;
                                             stage.publishButton();
                                             stage.router.release(ReleaseCause::surfaceLost);
                                             then("the page still receives, and nothing is queued for the scene", [&] {
                                                 require(stage.at(PointerPhase::began, 400, 300) == Recipient::page);
                                                 require(stage.queue->drain().empty());
                                             });
                                         });
                                     }};

const Scenario boundedQueue{
    "Given an engine that reads nothing, When inputs pile up",
    {"graphics"},
    [] {
        given("a queue of eight", [] {
            auto        queue = std::make_shared<SceneInputQueue>(8);
            InputRouter router{queue};
            router.view(1);
            router.surface(1,
                           {
                               .bounds = {0, 0, 800, 600}
            });
            require(router.publish({.view = 1, .generation = 1, .epoch = router.epoch(), .sequence = 1, .viewportWidth = 800, .viewportHeight = 600})
                    == RegionsVerdict::accepted);
            const auto send = [&](PointerPhase phase, ContactId contact, double x) {
                return router
                    .pointer({
                        .contact  = contact,
                        .type     = PointerType::touch,
                        .phase    = phase,
                        .position = {x, 5},
                        .buttons  = 1
                })
                    .to;
            };
            std::vector<ContactId> taken;
            for (ContactId contact = 1; contact <= 10; ++contact)
                if (send(PointerPhase::began, contact, 1) == Recipient::scene)
                    taken.push_back(contact);
            for (int step = 0; step < 100; ++step)
                for (const auto contact : taken)
                    send(PointerPhase::moved, contact, step);
            for (const auto contact : taken)
                send(PointerPhase::ended, contact, 500);
            const auto inputs  = queue->drain();
            const auto dropped = queue->dropped();
            then("what was accepted has its beginning, its latest position and its end within the bound", [=] {
                require(!taken.empty() && taken.size() < 10);
                require(inputs.size() <= 8 && dropped > 0);
                std::map<ContactId, std::vector<ScenePointer>> byContact;
                for (const auto& input : inputs)
                    byContact[std::get<ScenePointer>(input).event.contact].push_back(std::get<ScenePointer>(input));
                require(byContact.size() == taken.size());
                for (const auto& [contact, list] : byContact) {
                    require(list.front().event.phase == PointerPhase::began && list.back().event.phase == PointerPhase::ended);
                    require(list.back().at.x == 500);
                }
            });
        });
        given("moves between two other inputs and wheel steps", [] {
            int         wakes = 0;
            auto        queue = std::make_shared<SceneInputQueue>(64, [&wakes] {
                ++wakes;
            });
            InputRouter router{queue};
            router.view(1);
            router.surface(1,
                           {
                               .bounds = {0, 0, 800, 600}
            });
            require(router.publish({.view = 1, .generation = 1, .epoch = router.epoch(), .sequence = 1, .viewportWidth = 800, .viewportHeight = 600})
                    == RegionsVerdict::accepted);
            for (int step = 0; step < 5; ++step)
                router.wheel({
                    .position = {5, 5},
                    .deltaY   = 2
                });
            const auto inputs = queue->drain();
            const auto woken  = wakes;
            then("the steps are one input with their sum, and the engine is woken once", [=] {
                require(inputs.size() == 1 && std::get<SceneWheel>(inputs.front()).event.deltaY == 10);
                require(woken == 1);
            });
        });
    }};

const Scenario randomSequences{"Given random contacts and releases, When the engine reads while they happen", {"graphics"}, [] {
                                   given("many sequences", [] {
                                       std::mt19937 random{42};
                                       const auto   draw = [&](int below) {
                                           return static_cast<int>(random() % static_cast<unsigned>(below));
                                       };
                                       bool   exact = true;
                                       size_t total = 0;
                                       for (int run = 0; run < 200; ++run) {
                                           auto        queue = std::make_shared<SceneInputQueue>(static_cast<std::size_t>(4 + draw(12)));
                                           InputRouter router{queue};
                                           router.view(1);
                                           router.surface(1,
                                                          {
                                                              .bounds = {0, 0, 800, 600}
                                           });
                                           std::map<ContactId, int> open;  // as the engine sees them
                                           const auto               read = [&] {
                                               for (const auto& input : queue->drain()) {
                                                   const auto& event = std::get<ScenePointer>(input).event;
                                                   if (event.phase == PointerPhase::began) {
                                                       exact = exact && open[event.contact]++ == 0;
                                                       ++total;
                                                   } else if (event.phase == PointerPhase::ended || event.phase == PointerPhase::cancelled)
                                                       exact = exact && open[event.contact]-- == 1;
                                                   else
                                                       exact = exact && open[event.contact] == 1;
                                               }
                                           };
                                           std::uint64_t sequence = 0;
                                           for (int step = 0; step < 200; ++step) {
                                               const int choice = draw(20);
                                               if (choice == 0)
                                                   router.release(static_cast<ReleaseCause>(draw(6)));
                                               else if (choice == 1) {
                                                   router.view(1);
                                                   router.surface(static_cast<Generation>(1 + draw(3)),
                                                                  {
                                                                      .bounds = {0, 0, 800, 600}
                                                   });
                                               } else if (choice == 2)
                                                   router.publish({.view           = 1,
                                                                   .generation     = router.generation(),
                                                                   .epoch          = router.epoch(),
                                                                   .sequence       = ++sequence,
                                                                   .viewportWidth  = 800,
                                                                   .viewportHeight = 600,
                                                                   .regions        = {{0, 0, 400, 600, RegionKind::page}}});
                                               else if (choice == 3)
                                                   read();
                                               else
                                                   router.pointer({
                                                       .contact  = static_cast<ContactId>(1 + draw(5)),
                                                       .type     = PointerType::touch,
                                                       .phase    = static_cast<PointerPhase>(draw(4)),
                                                       .position = {static_cast<double>(draw(800)), static_cast<double>(draw(600))}
                                                   });
                                           }
                                           router.release(ReleaseCause::detached);
                                           read();
                                           for (const auto& [contact, count] : open)
                                               exact = exact && count == 0;
                                       }
                                       then("each beginning gets exactly one end or cancellation", [=] {
                                           require(exact);
                                           require(total > 100);
                                       });
                                   });
                               }};

const Scenario mouseStream{"The mouse is one contact from its first button down to its last one up", {"graphics"}, [] {
                               MouseStream mouse;
                               then("moving without a button hovers, and a release of nothing is nobody's", [&] {
                                   require(mouse.move({1, 2}, {}).phase == PointerPhase::hover);
                                   require(!mouse.up(1, {}, {}).has_value());
                                   require(!mouse.cancel({}, {}).has_value());
                               });
                               then("a second button neither begins nor ends the contact", [&] {
                                   require(mouse.down(1, {}, {}).phase == PointerPhase::began);
                                   require(mouse.down(2, {}, {}).phase == PointerPhase::moved);
                                   require(mouse.move({}, {}).phase == PointerPhase::moved && mouse.buttons() == 3);
                                   require(mouse.up(1, {}, {})->phase == PointerPhase::moved);
                                   require(mouse.up(2, {}, {})->phase == PointerPhase::ended);
                                   require(mouse.buttons() == 0);
                               });
                               then("a capture taken back cancels what was down", [&] {
                                   static_cast<void>(mouse.down(1, {}, {}));
                                   require(mouse.cancel({}, {})->phase == PointerPhase::cancelled);
                                   require(mouse.buttons() == 0 && mouse.leave({}, {}).phase == PointerPhase::left);
                               });
                           }};

const Scenario heldKeys{"The keys held with an input reach the scene with it", {"graphics"}, [] {
                            given("a scene beside a button of the page", [] {
                                Stage stage;
                                stage.publishButton();
                                MouseStream mouse;
                                const auto  keys = static_cast<std::uint8_t>(modifier::shift | modifier::control);
                                stage.router.pointer(mouse.down(1, {400, 300}, {}, keys));
                                stage.router.pointer(mouse.move({410, 300}, {}, keys));
                                stage.router.pointer(mouse.move({420, 300}, {}, modifier::control));
                                stage.router.pointer(mouse.move({430, 300}, {}, modifier::control));
                                stage.router.pointer(*mouse.up(1, {430, 300}, {}, modifier::alt));
                                stage.router.wheel({
                                    .position  = {400, 300},
                                    .deltaY    = 1,
                                    .modifiers = modifier::control
                                });
                                stage.router.wheel({
                                    .position  = {400, 300},
                                    .deltaY    = 2,
                                    .modifiers = modifier::control
                                });
                                stage.router.wheel({
                                    .position = {400, 300},
                                    .deltaY   = 4
                                });
                                stage.router.gesture({
                                    .phase     = GesturePhase::began,
                                    .position  = {400, 300},
                                    .modifiers = modifier::meta
                                });
                                const auto inputs = stage.queue->drain();
                                then("each says its own, and a change of them is not merged away", [&] {
                                    std::vector<std::pair<int, double>> pointers;
                                    std::vector<std::pair<int, double>> wheels;
                                    std::vector<int>                    gestures;
                                    for (const auto& input : inputs) {
                                        if (const auto* pointer = std::get_if<ScenePointer>(&input))
                                            pointers.emplace_back(pointer->event.modifiers, pointer->event.position.x);
                                        else if (const auto* wheel = std::get_if<SceneWheel>(&input))
                                            wheels.emplace_back(wheel->event.modifiers, wheel->event.deltaY);
                                        else
                                            gestures.push_back(std::get<SceneGesture>(input).event.modifiers);
                                    }
                                    const int both = modifier::shift | modifier::control;
                                    require(pointers
                                            == std::vector<std::pair<int, double>>{
                                                {             both, 400},
                                                {             both, 410},
                                                {modifier::control, 430},
                                                {    modifier::alt, 430}
                                    });
                                    require(wheels
                                            == std::vector<std::pair<int, double>>{
                                                {modifier::control, 3},
                                                {                0, 4}
                                    });
                                    require(gestures == std::vector<int>{modifier::meta});
                                });
                            });
                            given("a full queue with a step of a wheel under Control", [] {
                                SceneInputQueue queue{1};
                                queue.post(SceneWheel{
                                    .event = {.deltaY = 1, .modifiers = modifier::control},
                                    .at    = {}
                                });
                                queue.post(SceneWheel{.event = {.deltaY = 5}, .at = {}});
                                const auto inputs = queue.drain();
                                then("a step under other keys is given up and counted, not added to it", [&] {
                                    require(inputs.size() == 1 && std::get<SceneWheel>(inputs.front()).event.deltaY == 1);
                                    require(queue.dropped() == 1);
                                });
                            });
                        }};

}  // namespace
