// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/unit
// Role: The opening of a scene window on a fake platform: the order of the steps, each refusal, each fallback, nothing left behind (ADR-034).
// Thread: worker-safe | Alloc: unrestricted
// LLM: no toolkit; the real platforms run test/web/SceneWindow.cpp

#include <webfront/components/graphics/SceneOpening.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::scene;
namespace gfx     = webfront::graphics;
namespace testing = webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {

/// A platform that answers what the test says and writes down what it is asked.
struct FakePlatform {
    testing::TestLoop                       loop;
    std::shared_ptr<testing::TestContainer> window;
    std::vector<std::string>                asked;
    std::size_t                             windows{0};  ///< Made and not discarded.
    bool                                    userClosed{false};

    std::string                                  refuseWindow, refusePresentation, refuseOverlay;
    gfx::Presentation                            presents{gfx::Presentation::nativeTarget};
    int                                          turnsBeforeDrawn{0};
    bool                                         serveLoop{true};
    std::function<void(testing::TestContainer&)> prepare{};
    std::function<void()>                        duringOverlay{};

    std::expected<void, std::string> make(Layout layout) {
        asked.push_back(layout == Layout::panel ? "panel" : "overlay");
        if (!refuseWindow.empty())
            return std::unexpected(refuseWindow);
        window          = testing::TestContainer::make();
        window->offered = gfx::Offer::combining({gfx::Composition::adjacentViewport, gfx::Composition::overlay},
                                                {gfx::Presentation::nativeTarget, gfx::Presentation::imageImport, gfx::Presentation::cpuImageCopy},
                                                {gfx::InputRouting::toolkit, gfx::InputRouting::page, gfx::InputRouting::regions});
        if (prepare)
            prepare(*window);
        ++windows;
        return {};
    }
    bool drawn() {
        return turnsBeforeDrawn <= 0;
    }
    std::expected<gfx::Presentation, std::string> presentation() {
        asked.emplace_back("presentation");
        if (!refusePresentation.empty())
            return std::unexpected(refusePresentation);
        return presents;
    }
    std::expected<void, std::string> qualifyOverlay() {
        asked.emplace_back("proof");
        if (duringOverlay)
            duringOverlay();
        if (!refuseOverlay.empty())
            return std::unexpected(refuseOverlay);
        return {};
    }
    void releaseSurface() {
        asked.emplace_back("surface");
    }
    std::shared_ptr<gfx::SurfaceContainer> container() {
        return window;
    }
    webfront::frontend::UIExecutor executor() {
        return loop.executor();
    }
    void pumpFor(std::chrono::milliseconds) {
        --turnsBeforeDrawn;
        if (serveLoop)
            loop.runUntilIdle();
    }
    bool closed() {
        return userClosed || !window;
    }
    void discard() {
        if (!window)
            return;
        asked.emplace_back("discard");
        window.reset();
        --windows;
    }
};

using Steps = std::vector<std::string>;

gfx::AttachOptions page() {
    gfx::AttachOptions options;
    options.url = "http://127.0.0.1:9002/";
    return options;
}

const Scenario opening{
    "A scene window is opened in one call",
    {"graphics", "scene"},
    [] {
        given("a platform that provides everything", [] {
            FakePlatform platform;
            platform.turnsBeforeDrawn = 3;
            when("a panel is asked for", [&] {
                const auto opened = openScene(platform, {}, page());
                then("the window is drawn, its presentation chosen, then its surface announced to the session", [&] {
                    require(opened.has_value());
                    check(platform.asked == Steps{"panel", "presentation", "surface"});
                    check(platform.turnsBeforeDrawn <= 0);
                    check(opened->layout == Layout::panel);
                    check(opened->refused.empty());
                    check(opened->session.selection().configuration
                          == gfx::Configuration{gfx::Composition::adjacentViewport, gfx::Presentation::nativeTarget, gfx::InputRouting::toolkit});
                    requireEqual(platform.window->requests.size(), std::size_t{1});
                    checkEqual(platform.window->requests.front().url, std::string{"http://127.0.0.1:9002/"});
                });
            });
        });
        given("a platform that imports images and proves its overlay", [] {
            FakePlatform platform;
            platform.presents = gfx::Presentation::imageImport;
            when("an overlay with regions is asked for", [&] {
                const auto opened = openScene(platform, {.layout = Layout::overlay, .overlayInput = gfx::InputRouting::regions}, page());
                then("the proof comes after the presentation and before the surface", [&] {
                    require(opened.has_value());
                    check(platform.asked == Steps{"overlay", "presentation", "proof", "surface"});
                    check(opened->session.selection().configuration
                          == gfx::Configuration{gfx::Composition::overlay, gfx::Presentation::imageImport, gfx::InputRouting::regions});
                });
            });
        });
      }
};

const Scenario fallbacks{
    "A fallback is taken only when the application allowed it, and is reported",
    {"graphics", "scene"},
    [] {
        given("a platform that refuses the overlay", [] {
            FakePlatform platform;
            platform.refuseOverlay = "the page stays opaque";
            when("no fallback is allowed", [&] {
                const auto opened = openScene(platform, {.layout = Layout::overlay, .cpuCopyFallback = true}, page());
                then("the opening fails with the step and the reason, and no window is left", [&] {
                    require(!opened);
                    check(opened.error().step == Step::overlay);
                    checkEqual(opened.error().reason, std::string{"the page stays opaque"});
                    check(platform.asked == Steps{"overlay", "presentation", "proof", "discard"});
                    checkEqual(platform.windows, std::size_t{0});
                });
            });
        });
        given("the same platform", [] {
            FakePlatform platform;
            platform.refuseOverlay = "the page stays opaque";
            when("the panel is allowed", [&] {
                const auto opened = openScene(platform, {.layout = Layout::overlay, .panelFallback = true}, page());
                then("the window is made again as a panel, its presentation chosen again", [&] {
                    require(opened.has_value());
                    check(platform.asked == Steps{"overlay", "presentation", "proof", "discard", "panel", "presentation", "surface"});
                    checkEqual(platform.windows, std::size_t{1});
                    check(opened->layout == Layout::panel);
                    check(opened->session.selection().configuration.input == gfx::InputRouting::toolkit);
                    requireEqual(opened->refused.size(), std::size_t{1});
                    check(opened->refused.front().step == Step::overlay);
                    checkEqual(opened->refused.front().reason, std::string{"the page stays opaque"});
                });
            });
        });
        given("a platform on which no import is proved", [] {
            FakePlatform platform;
            platform.refusePresentation = "no common format";
            when("the copy by the CPU is not allowed", [&] {
                const auto opened = openScene(platform, {.panelFallback = true}, page());
                then("the opening fails at the presentation", [&] {
                    require(!opened);
                    check(opened.error().step == Step::presentation);
                    checkEqual(opened.error().reason, std::string{"no common format"});
                    checkEqual(platform.windows, std::size_t{0});
                });
            });
        });
        given("a platform that refuses the import and the overlay", [] {
            FakePlatform platform;
            platform.refusePresentation = "no common format";
            platform.refuseOverlay      = "the page stays opaque";
            when("both fallbacks are allowed", [&] {
                const auto opened = openScene(platform, {.layout = Layout::overlay, .panelFallback = true, .cpuCopyFallback = true}, page());
                then("the panel copies its images, and each refusal is reported once", [&] {
                    require(opened.has_value());
                    check(opened->session.selection().configuration
                          == gfx::Configuration{gfx::Composition::adjacentViewport, gfx::Presentation::cpuImageCopy, gfx::InputRouting::toolkit});
                    requireEqual(opened->refused.size(), std::size_t{2});
                    check(opened->refused[0].step == Step::presentation);
                    check(opened->refused[1].step == Step::overlay);
                });
            });
        });
      }
};

const Scenario failures{
    "An opening that fails leaves no window",
    {"graphics", "scene"},
    [] {
        const auto failsWith = [](FakePlatform& platform, const OpeningPlan& plan, Step step, const std::string& reason) {
            const auto opened = openScene(platform, plan, page());
            require(!opened);
            check(opened.error().step == step);
            check(opened.error().reason.find(reason) != std::string::npos);
            checkEqual(platform.windows, std::size_t{0});
        };
        given("a machine without the web engine", [&] {
            FakePlatform platform;
            platform.refuseWindow = "WebKitGTK 6 is missing";
            then("the reason is the one of the adapter", [&] {
                failsWith(platform, {.panelFallback = true, .cpuCopyFallback = true}, Step::window, "WebKitGTK 6 is missing");
            });
        });
        given("a window that never draws", [&] {
            FakePlatform platform;
            platform.turnsBeforeDrawn = 1'000'000'000;
            then("the wait is bounded", [&] {
                failsWith(platform, {.within = 20ms}, Step::window, "not drawn in time");
            });
        });
        given("a loop that never runs the attachment", [&] {
            FakePlatform platform;
            platform.serveLoop = false;
            then("the wait is bounded", [&] {
                failsWith(platform, {.within = 20ms}, Step::attachment, "not attached in time");
            });
        });
        given("a window that cannot mount the page", [&] {
            FakePlatform platform;
            platform.prepare = [](testing::TestContainer& window) {
                window.failMount = true;
            };
            then("the reason is the one of the session", [&] {
                failsWith(platform, {}, Step::attachment, "refuses to mount a view");
            });
        });
        given("a user who closes the window during the proof", [&] {
            FakePlatform platform;
            platform.refuseOverlay = "nothing was read";
            platform.duringOverlay = [&] {
                platform.userClosed = true;
            };
            then("no other window is opened in its place", [&] {
                failsWith(platform, {.layout = Layout::overlay, .panelFallback = true}, Step::overlay, "closed while it opened");
                check(platform.asked == Steps{"overlay", "presentation", "proof", "discard"});
            });
        });
        given("an overlay whose inputs would go to the toolkit", [&] {
            FakePlatform platform;
            then("nothing is opened", [&] {
                failsWith(platform, {.layout = Layout::overlay, .overlayInput = gfx::InputRouting::toolkit}, Step::overlay, "not the toolkit");
                check(platform.asked.empty());
            });
        });
      }
};

}  // namespace
