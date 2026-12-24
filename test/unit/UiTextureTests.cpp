// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/unit
// Role: The interface texture of a windowless view with a simulated producer: identity, invalidation, bounds, late callbacks and stop.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 11; every texture is destroyed once; interleavings are forced by semaphores, never by a delay

#include <webfront/components/graphics/TestInterface.hpp>
#include <webfront/testing/Bdd.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <semaphore>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {
constexpr UiSize small{4, 3};
constexpr UiSize large{8, 6};

struct Scene {
    std::shared_ptr<TestUiFactory>   factory = std::make_shared<TestUiFactory>();
    std::optional<UiTextureExchange> exchange;
    int                              repaints = 0;

    explicit Scene(UiExchangeOptions options = {}) {
        exchange.emplace(factory, options);
    }
    TestInterfaceProducer view(ViewId id = 1, UiSize size = small) {
        TestInterfaceProducer producer{*exchange, id, size};
        exchange->onRepaintNeeded(producer.view(), [this] {
            ++repaints;
        });
        return producer;
    }
    [[nodiscard]] const UiTextureLog& log() const {
        return *factory->log;
    }
};

/// A producer thread stopped in the middle of its copy until the test lets it finish.
class BlockedPaint {
    std::binary_semaphore             entered{0};
    std::binary_semaphore             finish{0};
    std::thread                       thread;
    std::shared_ptr<UiTextureControl> control;
    bool                              blocked{false};

public:
    std::optional<std::expected<UiImageId, UiPublishFailure>> result;

    BlockedPaint(Scene& scene, TestInterfaceProducer& producer, std::uint32_t mark) : control(scene.factory->control) {
        scene.factory->control->duringCopy = [this] {
            if (!std::exchange(blocked, true)) {  // only this paint: the callable stays while any thread may run it
                entered.release();
                finish.acquire();
            }
        };
        thread = std::thread([this, &producer, mark] {
            result = producer.paint(mark);
        });
        entered.acquire();
    }
    BlockedPaint(const BlockedPaint&)            = delete;
    BlockedPaint& operator=(const BlockedPaint&) = delete;
    BlockedPaint(BlockedPaint&&)                 = delete;
    BlockedPaint& operator=(BlockedPaint&&)      = delete;
    void          complete() {
        if (thread.joinable()) {
            finish.release();
            thread.join();
            control->duringCopy = {};
        }
    }
    ~BlockedPaint() {
        complete();
    }
};

const Scenario stillInterface{
    "an interface that does not move costs no copy",
    {"graphics", "texture"},
    [] {
        given("one painted page", [&] {
            Scene scene;
            auto  view = scene.view();
            when("the engine composes many frames", [&] {
                require(view.paint(7).has_value());
                std::uint32_t              wrong = 0;
                std::vector<std::uint64_t> numbers;
                for (int i = 0; i < 100; ++i) {
                    auto frame = scene.exchange->acquire();
                    require(frame.has_value());
                    wrong += shown(*frame) != 7;
                    numbers.push_back(frame->id().number);
                }
                then("they show the same image, with one copy and one texture", [&] {
                    checkEqual(wrong, 0U);
                    checkEqual(numbers.front(), numbers.back());
                    checkEqual(scene.log().copies.load(), 1);
                    checkEqual(scene.log().created.load(), 1);
                    checkEqual(scene.exchange->statistics().copies, 1U);
                });
            });
        });
        given("a view that has not painted", [&] {
            Scene scene;
            auto  view = scene.view();
            then("there is nothing to compose, without any wait", [&] {
                check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
            });
        });
      }
};

const Scenario fastProducer{
    "a producer faster than the engine replaces the pending image",
    {"graphics", "texture"},
    [] {
        given("an engine that holds two frames", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto first = scene.exchange->acquire();
            require(view.paint(2).has_value());
            auto second = scene.exchange->acquire();
            require(first.has_value());
            require(second.has_value());
            when("twenty images are painted meanwhile", [&] {
                for (std::uint32_t mark = 3; mark < 23; ++mark)
                    require(view.paint(mark).has_value());
                then("the borrowed images are untouched", [&] {
                    checkEqual(shown(*first), 1U);
                    checkEqual(shown(*second), 2U);
                });
                then("at most framesInFlight + 2 textures exist", [&] {
                    check(scene.log().alive() <= 4);
                });
                then("the images never composed are counted", [&] {
                    checkEqual(scene.exchange->statistics().abandoned, 19U);
                });
                then("one more frame is refused until one is given back", [&] {
                    check(scene.exchange->acquire().error() == UiAcquireError::tooManyInFlight);
                    first->release();
                    auto last = scene.exchange->acquire();
                    require(last.has_value());
                    checkEqual(shown(*last), 22U);
                });
            });
        });                   }
};

const Scenario blockedProducer{
    "the engine never waits for a slow or blocked producer",
    {"graphics", "texture", "threads"},
    [] {
        given("a copy that does not end", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            BlockedPaint blocked{scene, view, 2};
            when("the engine composes", [&] {
                auto frame = scene.exchange->acquire();
                then("it gets the last complete image at once", [&] {
                    require(frame.has_value());
                    checkEqual(shown(*frame), 1U);
                });
                then("another publication meanwhile is refused", [&] {
                    check(view.paint(3).error().error == UiPublishError::busy);
                });
                blocked.complete();
                then("the finished copy is the next one composed", [&] {
                    require(blocked.result.has_value());
                    require(blocked.result->has_value());
                    frame->release();
                    checkEqual(shown(*scene.exchange->acquire()), 2U);
                });
            });
        });
      }
};

const Scenario lateCallbacks{
    "late callbacks of a replaced view or an old size are refused without a copy",
    {"graphics", "texture"},
    [] {
        given("a view replaced by another", [&] {
            Scene      scene;
            auto       view = scene.view();
            const auto old  = view;
            require(view.paint(1).has_value());
            when("the old view paints after its replacement", [&] {
                view.replace(2);
                auto       stale  = old;
                const auto result = stale.paint(9);
                then("it is refused and nothing is copied", [&] {
                    require(!result.has_value());
                    check(result.error().error == UiPublishError::staleView);
                    checkEqual(scene.log().copies.load(), 1);
                });
                then("nothing of the old view is composed", [&] {
                    check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
                });
            });
        });
        given("a view that was resized", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto held = scene.exchange->acquire();
            when("a paint of the old size arrives", [&] {
                view.resize(large);
                const auto late = view.paint(2, small);
                then("it is refused", [&] {
                    require(!late.has_value());
                    check(late.error().error == UiPublishError::wrongSize);
                });
                then("the held frame may be composed unscaled until the new size is painted", [&] {
                    require(held.has_value());
                    check(held->validity() == UiValidity::resized);
                    check(held->size() == small);
                    check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
                });
                then("the new size is then composed", [&] {
                    require(view.paint(3).has_value());
                    auto frame = scene.exchange->acquire();
                    require(frame.has_value());
                    check(frame->size() == large);
                    check(frame->validity() == UiValidity::current);
                    check(held->validity() == UiValidity::stale);  // the old image has nothing left to stand in for
                    frame->release();
                    view.resize(small);
                    check(held->validity() == UiValidity::stale);
                });
            });
        });
      }
};

const Scenario replacementWhileBorrowed{
    "a view replaced while its image is composed",
    {"graphics", "texture"},
    [] {
        given("a frame held by the engine", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto held = scene.exchange->acquire();
            require(held.has_value());
            when("the view is replaced", [&] {
                view.replace(2);
                then("the frame is stale, and its texture stays until it is given back", [&] {
                    check(held->validity() == UiValidity::stale);
                    checkEqual(shown(*held), 1U);
                    checkEqual(scene.log().destroyed.load(), 0);
                    held->release();
                    checkEqual(scene.log().destroyed.load(), 1);
                });
                then("the new view composes its own images", [&] {
                    require(view.paint(2).has_value());
                    auto frame = scene.exchange->acquire();
                    require(frame.has_value());
                    checkEqual(frame->id().view, ViewId{2});
                    checkEqual(shown(*frame), 2U);
                });
            });
        });                   }
};

const Scenario popups{
    "a popup is composed above the page while it is shown",
    {"graphics",  "texture"},
    [] {
        given("a page and no popup", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            then("a popup image is refused", [&] {
                check(view.paintPopup(5, {2, 2}).error().error == UiPublishError::noPopup);
            });
            when("a popup is shown and painted", [&] {
                view.showPopup({
                    1,
                    1,
                    {            2,            2}});
                require(view.paintPopup(5, {2, 2}).has_value());
                auto frame = scene.exchange->acquire();
                then("the frame carries it at its place", [&] {
                    require(frame.has_value());
                    checkEqual(shownPopup(*frame), 5U);
                    check(frame->popupRect()
                          == UiRect{
                              1,
                              1,
                              {            2, 2}});
 });
 then("once hidden, the next frame has none and its texture is freed", [&] {
 view.hidePopup();
 frame->release();
 auto next = scene.exchange->acquire();
 require(next.has_value());
 check(next->popup() == nullptr);
 checkEqual(scene.log().alive(), 1);
 });
 });
 });                     }
};

const Scenario popupResized{
    "A popup that changes size forgets its image, one that only moves keeps it",
    {"graphics", "texture", "threads"},
    [] {
        given("a shown popup", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            view.showPopup({
                0,
                0,
                {2, 2}});
            require(view.paintPopup(5, {2, 2}).has_value());
            then("moved, it keeps its image", [&] {
                view.showPopup({
                    1,
                    1,
                    {2, 2}});
                checkEqual(shownPopup(*scene.exchange->acquire()), 5U);
            });
            then("a held frame stops showing the popup once it closed", [&] {
                auto held = scene.exchange->acquire();
                require(held->popup() != nullptr);
                view.hidePopup();
                check(held->popup() == nullptr);
                check(held->popupRect().size.empty());
                check(held->page() != nullptr);
            });
            then("a late paint of the old size is refused", [&] {
                view.showPopup({
                    1,
                    1,
                    {2, 3}});
                auto late = view.paintPopup(7, {2, 2});
                require(!late.has_value());
                check(late.error().error == UiPublishError::wrongSize);
            });
            then("a held frame drops its popup when the view is resized", [&] {
                auto held = scene.exchange->acquire();
                require(held->popup() != nullptr);
                view.resize({8, 8});
                check(held->validity() == UiValidity::resized);
                check(held->popup() == nullptr);
            });
            then("resized, the old image is not composed at the new rectangle", [&] {
                view.showPopup({
                    1,
                    1,
                    {2, 3}});
                check(scene.exchange->acquire()->popup() == nullptr);
                require(view.paintPopup(6, {2, 3}).has_value());
                checkEqual(shownPopup(*scene.exchange->acquire()), 6U);
            });
        });
      }
};

const Scenario teardownRaces{
    "Ending a view waits for its repaint request, and idle waits for the textures",
    {"graphics", "texture",  "threads"},
    [] {
        given("a repaint request running on another thread", [&] {
            Scene                 scene;
            auto                  view = scene.view();
            std::binary_semaphore entered{0};
            std::binary_semaphore finish{0};
            std::atomic<bool>     ended{false};
            scene.exchange->onRepaintNeeded(view.view(), [&] {
                entered.release();
                finish.acquire();
            });
            std::thread engine([&] {
                scene.exchange->replaceFactory(scene.factory);
            });
            entered.acquire();
            std::thread host([&] {
                view.end();
                ended = true;
            });
            then("the view does not end before the request returns", [&] {
                std::this_thread::sleep_for(std::chrono::milliseconds{20});
                check(!ended.load());
                finish.release();
                engine.join();
                host.join();
                check(ended.load());
            });
        });
        given("a moved popup held by the engine", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            view.showPopup({
                0,
                0,
                {            2,            2}});
            require(view.paintPopup(5, {2, 2}).has_value());
            auto held = scene.exchange->acquire();
            view.showPopup({
                1,
                1,
                {            2,            2}});
            then("the frame draws it where it is now", [&] {
                check(held->popupRect()
                      == UiRect{
                          1,
                          1,
                          {            2, 2}});
 });
 });                               }
};

const Scenario scaleOnly{
    "A change of scale alone invalidates the image",
    {"graphics", "texture"},
    [] {
        given("a held frame", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto held = scene.exchange->acquire();
            view.resize(held->size(), 2);
            then("it is resized until an image at the new scale", [&] {
                check(held->validity() == UiValidity::resized);
                require(view.paint(2).has_value());
                check(held->validity() == UiValidity::stale);
            });
        });                   }
};

const Scenario repaintPerView{
    "A replaced view's repaint request is forgotten, and a failure of the new one asks again",
    {"graphics", "texture"},
    [] {
        given("a copy that failed in the first view", [&] {
            Scene scene;
            auto  view                         = scene.view();
            scene.factory->control->failCopies = true;
            require(!view.paint(1).has_value());
            checkEqual(scene.repaints, 1);
            view.replace(2);
            then("the old adapter is no longer called", [&] {
                require(!view.paint(2).has_value());
                checkEqual(scene.repaints, 1);
            });
            then("the new one is asked at its first failure", [&] {
                int asked = 0;
                scene.exchange->onRepaintNeeded(view.view(), [&asked] {
                    ++asked;
                });
                scene.factory->control->failCopies = false;
                require(view.paint(3).has_value());
                scene.factory->control->failCopies = true;
                require(!view.paint(4).has_value());
                checkEqual(asked, 1);
                scene.exchange->replaceFactory(scene.factory);
                checkEqual(asked, 2);
            });
        });                   }
};

const Scenario cpuPath{
    "the CPU path is chosen by name, never a silent fallback",
    {"graphics", "texture"},
    [] {
        given("an exchange of shared textures", [&] {
            Scene      scene;
            auto       view     = scene.view();
            const auto pixel    = std::uint32_t{1};
            const auto inMemory = scene.exchange->publish(view.view(),
                                                          UiLayer::page,
                                                          CpuImage{small.width, small.height, 16, reinterpret_cast<const std::uint8_t*>(&pixel)});
            then("pixels in memory are refused", [&] {
                require(!inMemory.has_value());
                check(inMemory.error().error == UiPublishError::wrongSource);
                checkEqual(scene.log().created.load(), 0);
            });
        });
        given("an exchange of uploaded textures", [&] {
            Scene scene{
                {.composition = Composition::uiTextureUpload, .framesInFlight = 2}};
            auto view = scene.view();
            then("pixels in memory are taken", [&] {
                require(view.paint(4).has_value());
                checkEqual(shown(*scene.exchange->acquire()), 4U);
            });
            then("a shared image is refused", [&] {
                const auto shared = scene.exchange->publish(view.view(), UiLayer::page, UiSharedImage{nullptr, small, UiPixelFormat::bgra8});
                require(!shared.has_value());
                check(shared.error().error == UiPublishError::wrongSource);
            });
        });
      }
};

const Scenario failures{
    "a failed copy keeps the last image and asks for one repaint",
    {"graphics", "texture"},
    [] {
        given("a page painted once", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            when("the engine cannot copy", [&] {
                scene.factory->control->failCopies = true;
                const auto first                   = view.paint(2);
                const auto second                  = view.paint(3);
                then("the failure is told, the last image stays", [&] {
                    require(!first.has_value());
                    require(!second.has_value());
                    check(first.error().error == UiPublishError::copy);
                    checkEqual(first.error().diagnostic, std::string("the test refuses to copy"));
                    checkEqual(shown(*scene.exchange->acquire()), 1U);
                });
                then("one repaint is asked, not one per failure", [&] {
                    checkEqual(scene.repaints, 1);
                });
            });
        });
        given("an engine that cannot create a texture", [&] {
            Scene scene;
            auto  view                            = scene.view();
            scene.factory->control->failCreations = true;
            const auto result                     = view.paint(1);
            then("the publication says why", [&] {
                require(!result.has_value());
                check(result.error().error == UiPublishError::factory);
                check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
            });
        });
      }
};

const Scenario deviceLoss{
    "the engine's device is replaced while a frame is held",
    {"graphics", "texture"},
    [] {
        given("a held frame and a new factory", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto held        = scene.exchange->acquire();
            auto replacement = std::make_shared<TestUiFactory>(scene.factory->log, scene.factory->control);
            scene.exchange->replaceFactory(replacement);
            then("nothing old is composed, and a repaint is asked", [&] {
                require(held.has_value());
                check(held->validity() == UiValidity::stale);
                check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
                checkEqual(scene.repaints, 1);
            });
            then("the old texture goes with the frame, once", [&] {
                held->release();
                held->release();
                checkEqual(scene.log().destroyed.load(), 1);
                checkEqual(scene.log().overlaps.load(), 0);
            });
        });                   }
};

const Scenario lossDuringPaint{
    "a paint that meets a lost device waits for the next one",
    {"graphics", "texture"},
    [] {
        given("a page painted once, then a lost device", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            scene.factory->control->failCopies = true;
            scene.factory->control->lost       = true;
            const auto painted                 = view.paint(2);
            then("the failure is the device's, not the image's, and nothing is asked of the browser meanwhile", [&] {
                require(!painted.has_value());
                check(painted.error().error == UiPublishError::deviceLost);
                check(painted.error().diagnostic.empty());
                check(scene.exchange->deviceLost());
                checkEqual(scene.repaints, 0);
            });
            when("the engine gives another device", [&] {
                scene.exchange->replaceFactory(std::make_shared<TestUiFactory>());
                then("the same view paints on it", [&] {
                    check(!scene.exchange->deviceLost());
                    checkEqual(scene.repaints, 1);
                    require(view.paint(3).has_value());
                    checkEqual(shown(*scene.exchange->acquire()), 3U);
                });
            });
        });                   }
};

const Scenario lastHandle{
    "The last handle may go away while a frame is held",
    {"graphics", "texture"},
    [] {
        given("the last handle going away with a frame held", [&] {
            auto                   log = std::make_shared<UiTextureLog>();
            std::optional<UiFrame> held;
            {
                UiTextureExchange     exchange{std::make_shared<TestUiFactory>(log)};
                TestInterfaceProducer view{exchange, 1, small};
                require(view.paint(1).has_value());
                require(view.paint(2).has_value());
                held.emplace(std::move(*exchange.acquire()));
            }
            then("the frame keeps its texture, and every texture is destroyed once at the end", [&] {
                checkEqual(shown(*held), 2U);
                held.reset();
                checkEqual(log->alive(), 0);
                checkEqual(log->overlaps.load(), 0);
            });
        });                   }
};

const Scenario stopping{
    "stopping during a copy and with frames held",
    {"graphics", "texture", "threads"},
    [] {
        given("a copy in progress and a frame held", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto         held = scene.exchange->acquire();
            BlockedPaint blocked{scene, view, 2};
            when("the exchange stops", [&] {
                scene.exchange->stop();
                then("nothing more is offered or taken", [&] {
                    check(scene.exchange->acquire().error() == UiAcquireError::stopped);
                    check(!scene.exchange->awaitIdle(0ms));
                });
                blocked.complete();
                held->release();
                then("the copy is discarded and everything is idle", [&] {
                    require(blocked.result.has_value());
                    check(!blocked.result->has_value());
                    check(scene.exchange->awaitIdle(1s));
                    checkEqual(scene.log().alive(), 0);
                    checkEqual(scene.log().overlaps.load(), 0);
                });
            });
        });
      }
};

// Losses of the engine's device that need no GPU (#1076): the exchange must resume or report, never reach a freed texture.
const Scenario deviceLostMidCopy{
    "a device lost while an image is being copied resumes with the new device and reaches no freed texture",
    {"graphics", "texture", "threads"},
    [] {
        given("a copy in progress on the old device and a frame held", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto         held = scene.exchange->acquire();
            BlockedPaint blocked{scene, view, 2};
            when("the engine replaces its device meanwhile, and the copy of the old one then ends", [&] {
                auto replacement = std::make_shared<TestUiFactory>();
                scene.exchange->replaceFactory(replacement);
                blocked.complete();
                then("that copy is not offered: it belongs to the device that is gone", [&] {
                    require(blocked.result.has_value());
                    check(!blocked.result->has_value());
                    check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
                });
                held->release();
                then("the new device's first image is composed, and nothing of the old one is left alive", [&] {
                    require(view.paint(3).has_value());
                    auto frame = scene.exchange->acquire();
                    require(frame.has_value());
                    checkEqual(shown(*frame), 3U);
                    check(frame->validity() == UiValidity::current);
                    checkEqual(replacement->log->created.load(), 1);
                    frame->release();
                    checkEqual(scene.log().alive(), 0);
                    checkEqual(scene.log().overlaps.load(), 0);
                });
            });
        });
      }
};

const Scenario deviceLostForGood{
    "a device that cannot make textures reports why each time, and a later one recovers",
    {"graphics", "texture"},
    [] {
        given("a new device that refuses to create textures", [&] {
            Scene scene;
            auto  view = scene.view();
            require(view.paint(1).has_value());
            auto broken                    = std::make_shared<TestUiFactory>();
            broken->control->failCreations = true;
            scene.exchange->replaceFactory(broken);
            when("images are painted", [&] {
                const auto first  = view.paint(2);
                const auto second = view.paint(3);
                then("each says the engine could not create a texture, and nothing is composed", [&] {
                    require(!first.has_value());
                    require(!second.has_value());
                    check(first.error().error == UiPublishError::factory);
                    check(second.error().error == UiPublishError::factory);
                    check(!first.error().diagnostic.empty());
                    check(scene.exchange->acquire().error() == UiAcquireError::nothingYet);
                    check(broken->log->overlaps == 0);
                });
            });
            when("the device is then replaced by one that works", [&] {
                scene.exchange->replaceFactory(std::make_shared<TestUiFactory>());
                then("the next image is composed", [&] {
                    require(view.paint(4).has_value());
                    auto frame = scene.exchange->acquire();
                    require(frame.has_value());
                    checkEqual(shown(*frame), 4U);
                });
            });
        });
        given("a device lost many times in a row, with a frame held each time", [&] {
            Scene scene;
            auto  view = scene.view();
            auto  log  = std::make_shared<UiTextureLog>();
            for (std::uint32_t turn = 1; turn <= 20; ++turn) {
                require(view.paint(turn).has_value());
                auto held = scene.exchange->acquire();
                require(held.has_value());
                scene.exchange->replaceFactory(std::make_shared<TestUiFactory>(log));
                check(held->validity() == UiValidity::stale);
            }
            then("every texture of every device is destroyed once", [&] {
                scene.exchange->stop();
                check(scene.exchange->awaitIdle(1s));
                checkEqual(log->alive(), 0);
                checkEqual(log->overlaps.load(), 0);
                checkEqual(scene.log().alive(), 0);
                checkEqual(scene.log().overlaps.load(), 0);
            });
        });
      }
};
}  // namespace
