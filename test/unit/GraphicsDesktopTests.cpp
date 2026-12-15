// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The desktop path of ADR-031 on the test host: the view load plan, the container events and the adapter conformance fixture.
// Thread: worker-safe | Alloc: unrestricted
// LLM: no toolkit, no GPU; the driver below is the model of an adapter that the real ones (#930 and following) replace

#include <webfront/components/graphics/AdapterConformance.hpp>
#include <webfront/components/graphics/Desktop.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/testing/Bdd.hpp>

#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;

namespace {

/// What a toolkit's window does, as the adapters will: it derives from DesktopContainer and reports its life.
class FakeWindow final : public DesktopContainer {
public:
    explicit FakeWindow(AdapterKind wanted, std::shared_ptr<AdapterResources> shared) : kind(wanted), counts(std::move(shared)) { }

    Offer offer() override {
        if (kind == AdapterKind::noGraphics)
            return Offer::none("this toolkit has no native presentation");
        return Offer::combining({Composition::adjacentViewport}, {Presentation::nativeTarget}, {InputRouting::toolkit});
    }
    std::unique_ptr<MountedView> mountView(const ViewRequest& request) override {
        if (request.url.empty())
            throw std::runtime_error("no URL");
        return std::make_unique<View>(counts);
    }

    NativeSurface makeSurface() {
        ++counts->surfaces;
        auto       done = std::make_shared<bool>(false);
        auto       held = counts;
        const auto at   = std::this_thread::get_id();
        auto       box  = std::make_shared<int>(0);
        return {
            .kind   = SurfaceKind::test,
            .handle = box.get(),
            .release =
                [held, done, at, box] {
                    if (std::exchange(*done, true)) {
                        ++held->releasedTwice;
                        return;
                    }
                    if (std::this_thread::get_id() != at)
                        ++held->releasedAbroad;
                    --held->surfaces;
                    ++held->released;
                                       },
            .ticket   = 0,
            .geometry = {.bounds    = {.x = 0, .y = 0, .width = 800, .height = 600},
                                       .scale     = 1,
                                       .rotation  = Rotation::none,
                                       .safeArea  = {},
                                       .visible   = true,
                                       .refreshHz = 60}
        };
    }

    std::optional<CreationTicket> pending;

private:
    class View final : public MountedView {
        std::shared_ptr<AdapterResources> counts;

    public:
        explicit View(std::shared_ptr<AdapterResources> value) : counts(std::move(value)) {
            ++counts->views;
        }
        ~View() override {
            --counts->views;
        }
    };
    AdapterKind                       kind;
    std::shared_ptr<AdapterResources> counts;
};

class FakeDriver final : public AdapterDriver {
public:
    explicit FakeDriver(AdapterKind kind) : window(std::make_shared<FakeWindow>(kind, counts)) { }

    std::shared_ptr<SurfaceContainer> container() override {
        return window;
    }
    webfront::frontend::UIExecutor loop() override {
        return testLoop.executor();
    }
    void pump() override {
        testLoop.runUntilIdle();
    }
    void deferSurface() override {
        window->pending = window->windowSurfaceRequested();
    }
    void completeSurface() override {
        if (window->pending)
            window->windowSurface(window->makeSurface(), std::exchange(window->pending, std::nullopt).value());
    }
    void refuseSurface(std::string why) override {
        if (window->pending)
            window->windowSurfaceFailed(std::move(why), std::exchange(window->pending, std::nullopt).value());
    }
    void loseTarget() override {
        window->windowSurfaceLost("the target was destroyed");
    }
    void resize(int width, int height) override {
        window->windowResized({
            .bounds    = {.x = 0, .y = 0, .width = static_cast<double>(width), .height = static_cast<double>(height)},
            .scale     = 1,
            .rotation  = Rotation::none,
            .safeArea  = {},
            .visible   = true,
            .refreshHz = 60
        });
    }
    void closeWindow() override {
        window->windowClosed();
    }
    void endLoop() override {
        testLoop.close();
    }
    AdapterResources resources() override {
        return *counts;
    }

private:
    TestLoop                          testLoop;
    std::shared_ptr<AdapterResources> counts = std::make_shared<AdapterResources>();
    std::shared_ptr<FakeWindow>       window;
};

webfront::detail::BoundContentPolicy policyFor(const std::string& origin = "http://127.0.0.1:9002/") {
    return webfront::detail::BoundContentPolicy(origin);
}
}  // namespace

const Scenario viewLoadPlan{"The view of a desktop window loads its URL with its proof", {"graphics"}, [] {
                                ViewRequest request;
                                request.view          = 7;
                                request.url           = "http://127.0.0.1:9002/scene.html";
                                request.launch.secret = std::string(64, 'a');
                                request.launch.origin = "http://127.0.0.1:9002";
                                given("a view request of the application's origin with a launch secret", [&] {
                                    then("the plan keeps the URL and has the script of the proof", [&] {
                                        const auto plan = planViewLoad(request, policyFor());
                                        require(plan.has_value());
                                        checkEqual(plan->url, request.url);
                                        check(plan->startScript.find(std::string(64, 'a')) != std::string::npos);
                                    });
                                    then("a request with no secret has no script", [&] {
                                        auto bare          = request;
                                        bare.launch.secret = "";
                                        const auto plan    = planViewLoad(bare, policyFor());
                                        require(plan.has_value());
                                        check(plan->startScript.empty());
                                    });
                                    then("a URL of another origin is refused with a reason", [&] {
                                        auto other      = request;
                                        other.url       = "http://example.org/";
                                        const auto plan = planViewLoad(other, policyFor());
                                        require(!plan.has_value());
                                        check(!plan.error().empty());
                                    });
                                    then("an empty URL is refused", [&] {
                                        auto empty = request;
                                        empty.url  = "";
                                        check(!planViewLoad(empty, policyFor()).has_value());
                                    });
                                });
                            }};

const Scenario desktopAdapterFixture{"The conformance fixture of the desktop adapters passes on the test host", {"graphics"}, [] {
                                         given("a window of the test host that derives from DesktopContainer", [] {
                                             then("the fixture finds nothing wrong", [] {
                                                 const auto  failures = adapterConformance([](AdapterKind kind) {
                                                     return std::make_unique<FakeDriver>(kind);
                                                 });
                                                 std::string joined;
                                                 for (const auto& failure : failures)
                                                     joined += failure + "\n";
                                                 checkEqual(joined, std::string{});
                                             });
                                         });
                                     }};

const Scenario desktopAttachWithoutLoop{"Attaching to a loop that does not run is refused without blocking", {"graphics"}, [] {
                                            given("a loop that ended", [] {
                                                auto testLoop = std::make_unique<TestLoop>();
                                                auto executor = testLoop->executor();
                                                testLoop->close();
                                                then("the future already holds noInterfaceLoop", [&] {
                                                    auto future = attachDesktop(
                                                        executor,
                                                        std::make_shared<FakeWindow>(AdapterKind::full, std::make_shared<AdapterResources>()),
                                                        {});
                                                    require(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
                                                    const auto outcome = future.get();
                                                    require(!outcome.has_value());
                                                    check(outcome.error().error == AttachError::noInterfaceLoop);
                                                });
                                            });
                                        }};

const Scenario desktopReportsWithoutSession{"A window reports its life to a session that is not there", {"graphics"}, [] {
                                                given("a window nobody watches", [] {
                                                    auto counts = std::make_shared<AdapterResources>();
                                                    auto window = std::make_shared<FakeWindow>(AdapterKind::full, counts);
                                                    then("a surface it announces is released at once and gets no generation", [&] {
                                                        const auto generation = window->windowSurface(window->makeSurface());
                                                        check(!generation.has_value());
                                                        checkEqual(counts->surfaces, std::size_t{0});
                                                        checkEqual(counts->released, std::size_t{1});
                                                    });
                                                    then("every other report is ignored", [&] {
                                                        window->windowResized({});
                                                        window->windowSurfaceLost("nothing");
                                                        window->windowClosed();
                                                        check(!window->windowSurfaceRequested().has_value());
                                                    });
                                                });
                                            }};
