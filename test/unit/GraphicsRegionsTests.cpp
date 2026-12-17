// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/unit
// Role: Publications of regions that are invalid, stale, too large or of another view; surface loss, reload and view change.
// Thread: worker-safe | Alloc: unrestricted
// LLM: ADR-031 section 10.4; a double of the application records what the page is told; the page is js/regions

#include <webfront/components/graphics/RegionChannel.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <any>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;

namespace {

using Announcements = std::vector<std::pair<double, double>>;

/// What a connection of a page is to the channel.
struct PageDouble {
    webfront::ViewGrant            grant{};
    std::shared_ptr<Announcements> told = std::make_shared<Announcements>();

    [[nodiscard]] webfront::ViewGrant viewGrant() const {
        return grant;
    }
    [[nodiscard]] auto jsFunction(const char* name) const {
        const std::string function{name};
        return [function, record = told](double generation, double epoch) {
            require(function == "webfrontRegions.epoch");
            record->emplace_back(generation, epoch);
        };
    }
};

struct AppDouble {
    using UI = PageDouble;
    std::map<std::string, std::any> functions;

    template <typename Function>
    void cppFunction(const std::string& name, Function&& function) {
        functions[name] = std::function{std::forward<Function>(function)};
    }
};

using Attach  = std::function<void(PageDouble)>;
using Publish = std::function<void(PageDouble, double, double, double, double, double, double, double, bool, std::vector<double>)>;

struct Stage {
    TestLoop                                  loop;
    std::shared_ptr<TestContainer>            container = TestContainer::make();
    std::shared_ptr<webfront::ViewProofs>     proofs    = std::make_shared<webfront::ViewProofs>();
    std::shared_ptr<Session>                  session;
    std::shared_ptr<SceneInputQueue>          queue = std::make_shared<SceneInputQueue>();
    InputRouter                               router{queue};
    AppDouble                                 app;
    std::unique_ptr<RegionChannel<AppDouble>> channel;
    Generation                                generation{0};
    double                                    sequence{0};

    Stage() {
        proofs->serveFrom("http://127.0.0.1:9002");
        auto attached = Session::attach(
            loop.executor(),
            container,
            {
                .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
                .url          = "app://scene",
                .proofs       = proofs,
                .listener     = {}
        });
        require(attached.has_value());
        session = std::make_shared<Session>(std::move(*attached));
        channel = std::make_unique<RegionChannel<AppDouble>>(router, [this] {
            return session;
        });
        channel->install(app);
        const auto made = container->present();
        require(made.has_value());
        generation = *made;
        loop.runUntilIdle();
    }
    /// A connection of the current view, as its handshake would prove it.
    PageDouble page() {
        const auto match = proofs->match(container->requests.back().launch.secret);
        return {
            .grant = {match.view, match.proof, std::make_shared<std::atomic<bool>>(true)}
        };
    }
    void attach(const PageDouble& caller) {
        std::any_cast<Attach>(app.functions.at("graphics.regions.attach"))(caller);
        loop.runUntilIdle();
    }
    /// The publication of one button, for what the page was last told.
    void publish(const PageDouble& caller, std::vector<double> values = {0, 0, 100, 50, 0}, double document = 7, double version = 1) {
        const auto [told, epoch] = caller.told->empty() ? std::pair{0.0, 0.0} : caller.told->back();
        const auto bounds        = session->surface().snapshot().geometry.value_or(Geometry{}).bounds;
        try {
            std::any_cast<Publish>(app.functions.at(
                "graphics.regions.publish"))(caller, version, document, ++sequence, told, epoch, bounds.width, bounds.height, false, std::move(values));
        } catch (...) {
            loop.runUntilIdle();  // a refused publication still reaches the router
            throw;
        }
        loop.runUntilIdle();
    }
    /// Who gets a contact at this position of the view.
    Recipient at(double x, double y) {
        static_cast<void>(channel->synchronize());
        const auto bounds = session->surface().snapshot().geometry.value_or(Geometry{}).bounds;
        return router.recipientAt({bounds.x + x, bounds.y + y});
    }
};

template <typename Call>
bool rejected(Call&& call) {
    try {
        call();
        return false;
    } catch (const std::exception&) {
        return true;
    }
}

const Scenario publication{"The page of the view publishes its regions", {"graphics"}, [] {
                               Stage      stage;
                               const auto page = stage.page();
                               stage.attach(page);

                               given("an attached page", [&] {
                                   then("it was told the generation and the epoch, and receives everything until it publishes", [&] {
                                       require(page.told->size() == 1 && page.told->back().first == static_cast<double>(stage.generation));
                                       require(stage.at(300, 200) == Recipient::page);
                                   });
                               });
                               when("it publishes a button", [&] {
                                   stage.publish(page);
                                   then("the rest is the scene's", [&] {
                                       require(stage.at(50, 25) == Recipient::page);
                                       require(stage.at(300, 200) == Recipient::scene);
                                       require(stage.router.diagnostic().empty());
                                   });
                                   then("too many, malformed or infinite values are rejected and drop the regions", [&] {
                                       require(rejected([&] {
                                           stage.publish(page, std::vector<double>(5 * (maxRegions + 1), 1.0));
                                       }));
                                       require(stage.router.regionsState() == RegionsState::refused && stage.at(300, 200) == Recipient::page);
                                       require(rejected([&] {
                                           stage.publish(page, {1, 2, 3});
                                       }));
                                       require(rejected([&] {
                                           stage.publish(page, {0, 0, 10, 10, 2});
                                       }));
                                       require(rejected([&] {
                                           stage.publish(page, {0, 0, -1, 10, 0});
                                       }));
                                       require(rejected([&] {
                                           stage.publish(page, {0, 0, 100, 50, 0}, 7, 2);
                                       }));
                                       stage.publish(page);
                                       require(stage.at(300, 200) == Recipient::scene);
                                   });
                                   then("a lost surface keeps the view and asks regions of the new generation", [&] {
                                       const auto view = stage.session->view();
                                       require(stage.container->loseSurface(stage.generation));
                                       stage.loop.runUntilIdle();
                                       require(stage.router.recipientAt({0, 0}) != Recipient::scene);
                                       static_cast<void>(stage.channel->synchronize());
                                       const auto next = stage.container->present();
                                       require(next.has_value() && stage.session->view() == view);
                                       stage.loop.runUntilIdle();
                                       require(stage.at(300, 200) == Recipient::page);
                                       require(page.told->back().first == static_cast<double>(*next));
                                       stage.publish(page);
                                       require(stage.at(300, 200) == Recipient::scene);
                                   });
                                   then("a publication measured for an earlier geometry is ignored and the page told again", [&] {
                                       auto geometry          = *stage.session->surface().snapshot().geometry;
                                       geometry.bounds.width += 10;
                                       const auto earlier     = page.told->back();
                                       require(stage.container->reshape(stage.generation, geometry));
                                       stage.loop.runUntilIdle();
                                       std::any_cast<Publish>(stage.app.functions.at(
                                           "graphics.regions.publish"))(page, 1, 7, 99, earlier.first, earlier.second, 400, 300, false, std::vector<double>{});
                                       stage.loop.runUntilIdle();
                                       require(stage.at(300, 200) == Recipient::page);
                                       require(page.told->back().second > earlier.second);
                                   });
                                   then("a closed connection drops the regions, and the next page publishes its own", [&] {
                                       const_cast<std::atomic<bool>&>(*page.grant.open) = false;
                                       require(stage.at(300, 200) == Recipient::page);
                                       const auto reloaded = stage.page();
                                       stage.attach(reloaded);
                                       stage.sequence = 0;
                                       stage.publish(reloaded, {0, 0, 100, 50, 0}, 8);
                                       require(stage.at(300, 200) == Recipient::scene);
                                   });
                                   then("a publication that cannot be read drops what was accepted", [&] {
                                       require(rejected([&] {
                                           stage.publish(page, {1, 2, 3});
                                       }));
                                       require(stage.router.regionsState() == RegionsState::refused);
                                       require(stage.at(300, 200) == Recipient::page);
                                   });
                                   then("a contact cancelled while a page was attached is still handed to the host", [&] {
                                       const auto& bounds = stage.session->surface().snapshot().geometry.value_or(Geometry{}).bounds;
                                       const Point button{bounds.x + 50, bounds.y + 25};
                                       require(stage.router.pointer({.contact = 4, .phase = PointerPhase::began, .position = button}).to == Recipient::page);
                                       stage.attach(stage.page());  // another document of the view takes over
                                       require(stage.channel->synchronize() == std::vector<ContactId>{4});
                                       require(stage.channel->synchronize().empty());
                                   });
                                   then("a connection that another replaced publishes nothing more", [&] {
                                       const auto next = stage.page();
                                       stage.attach(next);
                                       stage.publish(page);
                                       require(stage.router.regionsState() != RegionsState::valid);
                                       stage.publish(next, {0, 0, 100, 50, 0}, 8);
                                       require(stage.at(300, 200) == Recipient::scene);
                                   });
                                   then("another view's page is refused", [&] {
                                       Stage      other;
                                       const auto stranger = other.page();
                                       require(rejected([&] {
                                           stage.attach(stranger);
                                       }));
                                       require(rejected([&] {
                                           stage.publish(stranger);
                                       }));
                                       require(rejected([&] {
                                           stage.publish(PageDouble{});
                                       }));
                                       require(stage.at(300, 200) == Recipient::scene);
                                   });
                                   then("a replaced view loses its regions and its right to publish, the surface stays for the new one", [&] {
                                       require(stage.session->remount(stage.container).has_value());
                                       stage.loop.runUntilIdle();
                                       static_cast<void>(stage.channel->synchronize());
                                       require(stage.router.regionsState() == RegionsState::absent);
                                       require(rejected([&] {
                                           stage.publish(page);
                                       }));
                                   });
                               });
                               when("the channel is gone", [&] {
                                   stage.channel.reset();
                                   then("what the page still sends changes nothing", [&] {
                                       stage.publish(page);
                                       require(stage.router.regionsState() == RegionsState::absent);
                                   });
                               });
                           }};

}  // namespace
