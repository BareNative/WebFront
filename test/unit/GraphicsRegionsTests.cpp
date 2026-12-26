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
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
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

using PublishStyled =
    std::function<void(PageDouble, double, double, double, double, double, double, double, bool, std::vector<double>, std::vector<std::string>)>;

void publishStyled(Stage& stage, const PageDouble& caller, std::vector<double> values, std::vector<std::string> tags, double version = 2) {
    const auto [told, epoch] = caller.told->back();
    const auto bounds        = stage.session->surface().snapshot().geometry.value_or(Geometry{}).bounds;
    try {
        std::any_cast<PublishStyled>(stage.app.functions.at("graphics.regions.publishStyled"))(caller,
                                                                                               version,
                                                                                               7,
                                                                                               ++stage.sequence,
                                                                                               told,
                                                                                               epoch,
                                                                                               bounds.width,
                                                                                               bounds.height,
                                                                                               false,
                                                                                               std::move(values),
                                                                                               std::move(tags));
    } catch (...) {
        stage.loop.runUntilIdle();
        throw;
    }
    stage.loop.runUntilIdle();
}

// A panel sliding in from the left, a button without appearance, and a panel closing that takes no contact any more.
const std::vector<double>      panels{0,  0,  80, 50, 0, 1, -20, 0,  100, 50, 12, 0.5,  //
                                      90, 0,  10, 10, 0, 0, 0,   0,  0,   0,  0,  0,    //
                                      0,  60, 80, 50, 2, 1, 0,   60, 80,  50, 8,  0.25};
const std::vector<std::string> panelTags{"glass", "", "shade"};

const Scenario heard{"The application hears the regions in force and their appearance", {"graphics"}, [] {
                         Stage      stage;
                         const auto page = stage.page();
                         stage.attach(page);
                         std::vector<std::optional<RegionSet>> calls;
                         Geometry                              measured{};
                         stage.channel->onRegions([&](const RegionSet* regions, const Geometry& geometry) {
                             calls.push_back(regions ? std::optional{*regions} : std::nullopt);
                             measured = geometry;
                         });
                         given("a page that published nothing", [&] {
                             then("nothing is heard, not even that there is none", [&] {
                                 static_cast<void>(stage.channel->synchronize());
                                 require(calls.empty());
                             });
                         });
                         when("it publishes panels with their appearance", [&] {
                             publishStyled(stage, page, panels, panelTags);
                             then("each accepted publication is heard once, with the geometry it was measured for", [&] {
                                 static_cast<void>(stage.channel->synchronize());
                                 require(calls.size() == 1 && calls[0].has_value());
                                 const auto& regions = calls[0]->regions;
                                 require(regions.size() == 3);
                                 require(regions[0].appearance
                                         == RegionAppearance{.x = -20, .y = 0, .width = 100, .height = 50, .radius = 12, .opacity = 0.5, .tag = "glass"});
                                 require(!regions[1].appearance);
                                 require(regions[2].kind == RegionKind::visual && regions[2].appearance->tag == "shade");
                                 require(measured == *stage.session->surface().snapshot().geometry);
                                 publishStyled(stage, page, panels, panelTags);
                                 require(calls.size() == 2);
                             });
                             then("inputs follow the regions, and go through one that is only drawn", [&] {
                                 require(stage.at(50, 25) == Recipient::page);
                                 require(stage.at(50, 80) == Recipient::scene);
                             });
                             then("a stale publication is not heard", [&] {
                                 const auto earlier = page.told->back();
                                 std::any_cast<Publish>(stage.app.functions.at(
                                     "graphics.regions.publish"))(page, 1, 7, 1, earlier.first, earlier.second, 400, 300, false, std::vector<double>{});
                                 stage.loop.runUntilIdle();
                                 require(calls.size() == 1);
                             });
                             then("a refused one is heard as the loss of the regions, once", [&] {
                                 auto values = panels;
                                 values[11]  = 1.5;  // an opacity
                                 require(rejected([&] {
                                     publishStyled(stage, page, values, panelTags);
                                 }));
                                 require(calls.size() == 2 && !calls[1]);
                                 require(rejected([&] {
                                     publishStyled(stage, page, {1, 2, 3}, {});
                                 }));
                                 require(calls.size() == 2);
                                 publishStyled(stage, page, panels, panelTags);
                                 require(calls.size() == 3 && calls[2]);
                             });
                             then("a page that closed or was replaced loses them", [&] {
                                 stage.attach(stage.page());
                                 require(calls.size() == 2 && !calls[1]);
                             });
                             then("a lost surface loses them, and a new size alone does not", [&] {
                                 auto geometry          = *stage.session->surface().snapshot().geometry;
                                 geometry.bounds.width += 10;
                                 require(stage.container->reshape(stage.generation, geometry));
                                 stage.loop.runUntilIdle();
                                 static_cast<void>(stage.channel->synchronize());
                                 require(calls.size() == 1);
                                 require(stage.container->loseSurface(stage.generation));
                                 stage.loop.runUntilIdle();
                                 static_cast<void>(stage.channel->synchronize());
                                 static_cast<void>(stage.channel->synchronize());
                                 require(calls.size() == 2 && !calls[1]);
                             });
                             then("a listener set later hears them at once, and the previous one nothing more", [&] {
                                 int later = 0;
                                 stage.channel->onRegions([&](const RegionSet* regions, const Geometry&) {
                                     later += regions ? 1 : 100;
                                 });
                                 require(later == 1);
                                 publishStyled(stage, page, panels, panelTags);
                                 require(later == 2 && calls.size() == 1);
                                 stage.channel->onRegions({});
                                 publishStyled(stage, page, panels, panelTags);
                                 require(later == 2);
                             });
                             then("one set after a resize, before the page published again, hears those that stand, as they were measured", [&] {
                                 const auto before      = measured;
                                 auto       geometry    = before;
                                 geometry.bounds.width += 10;
                                 require(stage.container->reshape(stage.generation, geometry));
                                 stage.loop.runUntilIdle();
                                 static_cast<void>(stage.channel->synchronize());
                                 int later = 0;
                                 stage.channel->onRegions([&](const RegionSet* regions, const Geometry& known) {
                                     require(regions && regions->regions.size() == 3 && known == before);
                                     ++later;
                                 });
                                 require(later == 1);
                             });
                             then("one set once they are lost hears nothing", [&] {
                                 require(stage.container->loseSurface(stage.generation));
                                 stage.loop.runUntilIdle();
                                 static_cast<void>(stage.channel->synchronize());
                                 int later = 0;
                                 stage.channel->onRegions([&](const RegionSet*, const Geometry&) {
                                     ++later;
                                 });
                                 static_cast<void>(stage.channel->synchronize());
                                 require(later == 0);
                             });
                             then("a listener told of the loss may end the channel, whatever brought it", [&] {
                                 stage.channel->onRegions([&](const RegionSet* regions, const Geometry&) {
                                     if (!regions)
                                         stage.channel.reset();
                                 });
                                 require(stage.channel != nullptr);
                                 when("a publication arrives once the surface is lost", [&] {
                                     require(stage.container->loseSurface(stage.generation));
                                     require(rejected([&] {  // a lost surface has no size
                                         publishStyled(stage, page, panels, panelTags);
                                     }));
                                     require(!stage.channel);
                                 });
                                 when("another page takes the place", [&] {
                                     stage.attach(stage.page());
                                     require(!stage.channel);
                                 });
                             });
                             then("a listener may end the channel", [&] {
                                 stage.channel->onRegions([&](const RegionSet*, const Geometry&) {
                                     stage.channel.reset();
                                 });
                                 require(!stage.channel);
                                 stage.loop.runUntilIdle();
                             });
                         });
                         when("a page tags nothing", [&] {
                             stage.publish(page);
                             then("its version 1 publication is heard without appearance", [&] {
                                 require(calls.size() == 1 && calls[0]->version == regionsVersion && !calls[0]->regions[0].appearance);
                             });
                         });
                     }};

const Scenario bounds{"The appearance of a region has bounds, and needs its version", {"graphics"}, [] {
                          Stage      stage;
                          const auto page = stage.page();
                          stage.attach(page);
                          const auto refused = [&](std::vector<double> values, std::vector<std::string> given, double version = 2) {
                              return rejected([&] {
                                  publishStyled(stage, page, std::move(values), std::move(given), version);
                              });
                          };
                          then("what is not finite, negative, too long or of another count is refused", [&] {
                              const auto with = [&](std::size_t index, double value) {
                                  auto values   = panels;
                                  values[index] = value;
                                  return values;
                              };
                              check(refused(with(6, std::numeric_limits<double>::infinity()), panelTags));
                              check(refused(with(8, -1), panelTags));
                              check(refused(with(10, -1), panelTags));
                              check(refused(with(11, -0.1), panelTags));
                              check(refused(with(5, 2), panelTags));
                              check(refused(with(17, 0.5), panelTags));
                              check(refused(panels, {"glass"}));
                              check(refused(panels, {"glass", "", std::string(maxRegionTag + 1, 'x')}));
                              check(!refused(panels, {"glass", "", std::string(maxRegionTag, 'x')}));
                          });
                          then("a region that is only drawn needs an appearance", [&] {
                              auto values = panels;
                              values[29]  = 0;
                              check(refused(values, panelTags));
                          });
                          then("version 1 has neither, and a later version is not supported", [&] {
                              check(refused({0, 0, 10, 10, 0}, {"glass"}, 1));
                              check(refused({0, 0, 10, 10, 2}, {}, 1));
                              check(refused({}, {}, 3));
                              RegionSet set{.version = 1, .viewportWidth = 10, .viewportHeight = 10, .regions = {{.appearance = RegionAppearance{}}}};
                              check(!withinBounds(set));
                              set.version = 2;
                              check(withinBounds(set));
                          });
                      }};

const Scenario converted{"A rectangle of the page is converted to the pixels of the surface", {"graphics"}, [] {
                             // A page zoomed by two in a view of 400 x 300 logical units, on a display at 1.5.
                             const RegionSet set{.viewportWidth = 200, .viewportHeight = 150};
                             Geometry        geometry{
                                 .bounds = {10, 20, 400, 300},
                                 .scale  = 1.5
                             };
                             then("the zoom, the scale and the position of the view are taken into account", [&] {
                                 check(sceneRect(set, geometry, 10, 20, 50, 30) == SceneRect{30, 60, 150, 90});
                                 check(scenePixelsPerCssPixel(set, geometry) == 3);
                             });
                             then("a turned display gives the rectangle in its natural orientation", [&] {
                                 geometry.rotation = Rotation::quarter;
                                 check(sceneRect(set, geometry, 10, 20, 50, 30) == SceneRect{60, 420, 90, 150});
                             });
                             then("a page that keeps clear of the system bars has its own origin and size", [&] {
                                 geometry.page = LogicalRect{10, 60, 200, 150};
                                 check(sceneRect(set, geometry, 10, 20, 50, 30) == SceneRect{15, 90, 75, 45});
                                 check(scenePixelsPerCssPixel(set, geometry) == 1.5);
                             });
                             then("a set without a viewport gives an empty one", [&] {
                                 check(sceneRect({}, geometry, 1, 2, 3, 4) == SceneRect{});
                                 check(scenePixelsPerCssPixel({}, geometry) == 0);
                             });
                         }};

}  // namespace
