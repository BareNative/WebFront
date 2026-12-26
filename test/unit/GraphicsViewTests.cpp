// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — tests/unit
// Role: Two hosted views with their own proofs: reconnection, replacement and surface loss grant and remove the right rights.
// Thread: worker-safe | Alloc: unrestricted
// LLM: security tests of ADR-031 view access; the connections are real loopback ones

// Which view may reach a graphics session (#910, ADR-031): only one that presented the proof of its current view.

#include <webfront/components/graphics/Session.hpp>
#include <webfront/components/graphics/TestHost.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/networking/TCPNetworkingStdnet.hpp>
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace webfront::bdd;
using namespace webfront::graphics;
using namespace webfront::graphics::testing;
using namespace std::chrono_literals;

namespace {
using HostStdnet = webfront::networking::TCPStdnet;

/// The control of a window that does nothing.
struct BareWindow final : webfront::frontend::WindowControl {
    webfront::frontend::WindowFeatures features() override {
        return {};
    }
    std::expected<webfront::frontend::WindowPlacement, webfront::frontend::WindowFailure> placement() override {
        return webfront::frontend::WindowPlacement{.width = 10, .height = 10};
    }
};

AttachOptions proven(std::shared_ptr<webfront::ViewProofs> proofs, std::string url = "app://scene") {
    return {
        .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = std::move(url),
        .proofs       = std::move(proofs),
        .listener     = {}
    };
}

/// A frontend that has second windows of its own, one of which `control` stands for.
struct OwnWindows : webfront::frontend::ServerOnlyFrontend {
    static webfront::frontend::SecondaryWindowControls& controls() {
        static webfront::frontend::SecondaryWindowControls shown{webfront::frontend::UIExecutor{}};
        return shown;
    }
    static webfront::frontend::WindowControlRef windowControl(std::string_view page) {
        return controls().control(page);
    }
};
using SceneApp = webfront::BasicWF<HostStdnet, webfront::fs::DefaultFS, webfront::http::DefaultBuffersPolicy, OwnWindows>;

/// A page whose bridge presented `proof` and `pageId` in its handshake, as WebFront.js does in a hosted view.
class ProvenPage {
    HostStdnet::IoContext context;
    HostStdnet::Socket    socket{context};

public:
    ProvenPage(std::string_view port, const std::string& proof, const std::string& pageId) {
        socket.connect(HostStdnet::Resolve("127.0.0.1", port));
        const std::string upgrade = "GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        socket.send(HostStdnet::ConstBuffer(upgrade.data(), upgrade.size()));
        std::string received;
        while (received.find("\r\n\r\n") == std::string::npos) {
            std::array<char, 1024> buffer{};
            const auto             size = socket.receive(HostStdnet::Buffer(buffer));
            require(size != 0);
            received.append(buffer.data(), size);
        }
        require(received.starts_with("HTTP/1.1 101"));
        // A masked binary frame with a zero mask: the handshake, the browser's byte order, the proof and the page.
        std::string payload{static_cast<char>(webfront::msg::Command::handshake), static_cast<char>(webfront::msg::JSEndian::little)};
        payload += proof + pageId;
        std::string frame{static_cast<char>(0x82), static_cast<char>(0x80 | payload.size()), 0, 0, 0, 0};
        frame += payload;
        socket.send(HostStdnet::ConstBuffer(frame.data(), frame.size()));
    }
};

bool refusedRead(const SceneApp::UI& ui, const webfront::ReadRoute& route) {
    try {
        static_cast<void>(ui.grantRead(route, "file"));
        return false;
    } catch (const webfront::ReadRefused&) {
        return true;
    }
}

/// Runs the application's server and records the browsers that connected and left.
class Served {
    std::mutex                mutex;
    std::condition_variable   changed;
    std::vector<SceneApp::UI> started;
    std::size_t               closed{0};
    std::thread               thread;

public:
    SceneApp app{webfront::WebFrontConfig{.port = "0"}};

    Served() {
        app.onUIStarted([this](SceneApp::UI ui) {
            std::lock_guard lock(mutex);
            started.push_back(ui);
            changed.notify_all();
        });
        closing = app.subscribeUIClosed([this](SceneApp::UI) {
            std::lock_guard lock(mutex);
            ++closed;
            changed.notify_all();
        });
        thread  = std::thread([this] {
            app.run();
        });
    }
    Served(const Served&)            = delete;
    Served& operator=(const Served&) = delete;
    Served(Served&&)                 = delete;
    Served& operator=(Served&&)      = delete;
    ~Served() {
        app.stop();
        thread.join();
        app.shutdown();
    }

    [[nodiscard]] SceneApp::UI ui(std::size_t index) {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 10s, [&] {
            return started.size() > index;
        }));
        return started[index];
    }
    void awaitClosed(std::size_t count) {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 10s, [&] {
            return closed >= count;
        }));
    }

private:
    webfront::UISubscription closing;
};

const std::string samePage = "0123456789abcdef0123456789abcdef";

/// What a connection that presented the proof `secret` would hold, while it stays open.
webfront::ViewGrant grantOf(const webfront::ViewProofs& proofs, const std::string& secret) {
    const auto match = proofs.match(secret);
    return {match.view, match.proof, std::make_shared<std::atomic<bool>>(true)};
}
}  // namespace

const Scenario viewProofRegistry{"A view's proof is its own and ends when revoked", {"graphics"}, [] {
                                     webfront::ViewProofs proofs;
                                     proofs.serveFrom("http://127.0.0.1:9002");
                                     const auto first  = proofs.issue(1);
                                     const auto second = proofs.issue(2);

                                     then("each secret names its view", [&] {
                                         require(first.secret != second.secret);
                                         require(first.origin == "http://127.0.0.1:9002");
                                         require(proofs.match(first.secret).view == 1);
                                         require(proofs.match(second.secret).view == 2);
                                         require(proofs.match("").view == 0);
                                         require(proofs.match(first.secret.substr(1)).view == 0);
                                         require(!webfront::viewLaunchScript(first).empty());
                                     });
                                     then("a revoked or replaced proof names nothing", [&] {
                                         proofs.revoke(1);
                                         require(proofs.match(first.secret).view == 0);
                                         require(!proofs.active(1));
                                         const auto old     = proofs.match(second.secret);
                                         const auto renewed = proofs.issue(2);
                                         require(proofs.match(second.secret).view == 0);
                                         require(proofs.match(renewed.secret).view == 2);
                                         require(!proofs.active(2, old.proof));
                                         require(proofs.active(2, proofs.match(renewed.secret).proof));
                                     });
                                 }};

const Scenario sessionViews{"A session answers only its current view and drops the work of a replaced one", {"graphics"}, [] {
                                TestLoop   loop;
                                const auto proofs = std::make_shared<webfront::ViewProofs>();
                                const auto first  = TestContainer::make();
                                const auto second = TestContainer::make();
                                auto       one    = Session::attach(loop.executor(), first, proven(proofs));
                                auto       two    = Session::attach(loop.executor(), second, proven(proofs));
                                require(one.has_value() && two.has_value());
                                const auto viewOne = one->view();
                                const auto holdOne = grantOf(*proofs, first->requests.front().launch.secret);
                                const auto holdTwo = grantOf(*proofs, second->requests.front().launch.secret);

                                given("two views", [&] {
                                    then("each has its own proof and reaches only its session", [&] {
                                        require(first->requests.front().launch.secret != second->requests.front().launch.secret);
                                        require(proofs->match(first->requests.front().launch.secret).view == viewOne);
                                        require(one->access(holdOne).has_value());
                                        require(one->access(holdTwo).error() == ViewAccessError::foreignView);
                                        require(one->access({}).error() == ViewAccessError::notAView);
                                    });
                                    then("a surface lost and recreated leaves the view and its proof", [&] {
                                        const auto generation = first->present();
                                        require(generation.has_value());
                                        require(first->loseSurface(*generation));
                                        require(first->present().has_value());
                                        require(one->view() == viewOne);
                                        require(one->access(holdOne).has_value());
                                        require(proofs->active(viewOne));
                                    });
                                    then("a proof revoked or renewed by the host refuses its holders", [&] {
                                        proofs->revoke(viewOne);
                                        require(one->access(holdOne).error() == ViewAccessError::replacedView);
                                        const auto renewed = proofs->issue(viewOne);
                                        require(one->access(holdOne).error() == ViewAccessError::replacedView);
                                        require(one->access(grantOf(*proofs, renewed.secret)).has_value());
                                    });
                                    then("work deferred for a connection that then closes is dropped", [&] {
                                        const auto open = std::make_shared<std::atomic<bool>>(true);
                                        auto       hold = holdOne;
                                        hold.open       = open;
                                        bool ran        = false;
                                        require(one->defer(hold,
                                                           [&] {
                                                               ran = true;
                                                           })
                                                    .has_value());
                                        *open = false;
                                        loop.runUntilIdle();
                                        require(!ran);
                                        require(one->access(hold).error() == ViewAccessError::notAView);
                                    });
                                    then("deferred work of the current view runs on the interface thread", [&] {
                                        std::thread::id ran;
                                        std::thread([&] {
                                            require(one->defer(holdOne,
                                                               [&] {
                                                                   ran = std::this_thread::get_id();
                                                               })
                                                        .has_value());
                                        }).join();
                                        loop.runUntilIdle();
                                        require(ran == std::this_thread::get_id());
                                    });
                                });
                                given("work deferred, then the view replaced", [&] {
                                    bool ran = false;
                                    require(one->defer(holdOne,
                                                       [&] {
                                                           ran = true;
                                                       })
                                                .has_value());
                                    require(one->remount(first).has_value());
                                    loop.runUntilIdle();
                                    then("it is dropped, the old view is refused and the other session is untouched", [&] {
                                        require(!ran);
                                        require(one->view() != viewOne);
                                        require(one->access(holdOne).error() == ViewAccessError::replacedView);
                                        require(one->defer(holdOne, [] { }).error() == ViewAccessError::replacedView);
                                        require(!proofs->active(viewOne));
                                        require(one->access(grantOf(*proofs, first->requests.back().launch.secret)).has_value());
                                        require(two->access(holdTwo).has_value());
                                    });
                                });
                                given("a container lost, then a detach", [&] {
                                    const auto receiver = first->events();
                                    require(receiver != nullptr);
                                    require(receiver->containerLost().has_value());
                                    then("the view is revoked, and after the detach every view is refused", [&] {
                                        require(!proofs->active(viewOne));
                                        require(one->access(holdOne).error() == ViewAccessError::replacedView);
                                        require(one->detach().has_value());
                                        require(one->access(holdOne).error() == ViewAccessError::detached);
                                        require(two->access(holdTwo).has_value());
                                    });
                                });
                                given("a mount that fails", [&] {
                                    const auto broken  = TestContainer::make();
                                    broken->failWatch  = true;
                                    const auto refused = Session::attach(loop.executor(), broken, proven(proofs));
                                    then("its proof is revoked", [&] {
                                        require(!refused.has_value());
                                        require(proofs->match(broken->requests.front().launch.secret).view == 0);
                                    });
                                });
                            }};

const Scenario connectionsAndViews{"Only a connection that presents the proof of the current view reaches the session", {"graphics"}, [] {
                                       TestLoop   loop;
                                       Served     served;
                                       const auto proofs = served.app.viewProofs();
                                       const auto first  = TestContainer::make();
                                       const auto second = TestContainer::make();
                                       auto       one    = Session::attach(loop.executor(), first, proven(proofs));
                                       auto       two    = Session::attach(loop.executor(), second, proven(proofs));
                                       require(one.has_value() && two.has_value());
                                       const auto secretOne = first->requests.front().launch.secret;
                                       const auto files     = served.app.addReadRoute("/webfront/services/graphics-test/",
                                                                                      [](const webfront::http::RouteRequest&, const webfront::ReadGrant&) {
                                                                                      return webfront::http::RouteReply{};
                                                                                      });
                                       require(first->requests.front().launch.origin == "http://127.0.0.1:" + std::string(served.app.port()));

                                       std::optional<ProvenPage> pageOne;
                                       pageOne.emplace(served.app.port(), secretOne, samePage);
                                       const auto uiOne = served.ui(0);
                                       ProvenPage pageTwo{served.app.port(), second->requests.front().launch.secret, samePage};
                                       const auto uiTwo = served.ui(1);

                                       then("each connection is its view, an embedded one without the frontend's window", [&] {
                                           require(uiOne.viewId() == one->view());
                                           require(uiOne.isEmbeddedView());
                                           require(uiOne.isLocalClient());
                                           require(!uiOne.nativeWindow().has_value());
                                           require(!refusedRead(uiOne, files));
                                           require(one->accessFor(uiOne).has_value());
                                           require(two->accessFor(uiOne).error() == ViewAccessError::foreignView);
                                           require(two->accessFor(uiTwo).has_value());
                                       });
                                       then("a page controls the window its container says it is in, and opens others beside it", [&] {
                                           using webfront::frontend::WindowFailure;
                                           BareWindow                                  window, panel;
                                           std::vector<webfront::frontend::HostedPage> asked;
                                           const auto hosted = std::make_shared<webfront::frontend::HostedWindow>(loop.executor());
                                           require(!uiOne.canShowSecondaryWindow());
                                           require(!uiOne.uiExecutor().available());
                                           require(uiOne.windowControl().get().error() == WindowFailure::unsupported);
                                           requireThrows<std::logic_error>([&] {
                                               uiOne.openSecondaryWindow("panel.html");
                                           });
                                           hosted->publish(window);
                                           hosted->opensPages(
                                               [&](webfront::frontend::HostedPage page) {
                                                   page.windows->publish(page.page, panel, hosted->uiExecutor(), hosted);
                                                   asked.push_back(std::move(page));
                                               },
                                               [&](const std::string& page) {
                                                   if (!asked.back().windows->holderOf(page))
                                                       return false;
                                                   asked.back().windows->retract(page, panel);
                                                   return true;
                                               });
                                           proofs->hostedBy(one->view(), hosted);
                                           require(uiOne.windowControl().get() == &window && uiTwo.windowControl().get().error() == WindowFailure::unsupported);
                                           require(uiOne.canShowSecondaryWindow() && !uiTwo.canShowSecondaryWindow());
                                           require(uiOne.uiExecutor().onUIThread() && !uiTwo.uiExecutor().available());
                                           require(!uiOne.windowPage());

                                           std::vector<std::string> closed;
                                           const auto               watching = served.app.subscribeWindowClosed([&](const std::string& page) {
                                               closed.push_back(page);
                                           });
                                           uiOne.openSecondaryWindow("panel \xC3\xA9.html?id=1", {.title = "Panel"});
                                           requireEqual(asked.size(), std::size_t{1});
                                           requireEqual(asked.front().url, "http://127.0.0.1:" + std::string(served.app.port()) + "/panel%20%C3%A9.html?id=1");
                                           require(asked.front().options.title == "Panel" && asked.front().proofs == proofs);
                                           require(served.app.windowControl("panel \xC3\xA9.html?id=1").get() == &panel);
                                           // Whatever the name, the page is one of the application's origin.
                                           uiOne.openSecondaryWindow("//elsewhere.example/");
                                           requireEqual(asked.back().url, "http://127.0.0.1:" + std::string(served.app.port()) + "///elsewhere.example/");
                                           // The application names no browser: its first hosted window. It may ask from any thread, the loop running.
                                           std::atomic<bool> opened{false};
                                           std::thread       asking{[&] {
                                               served.app.openSecondaryWindow("other.html");
                                               opened = true;
                                           }};
                                           while (!opened) {
                                               loop.turn();
                                               std::this_thread::yield();
                                           }
                                           asking.join();
                                           requireEqual(asked.back().page, std::string("other.html"));
                                           require(served.app.requestClose("other.html") && !served.app.requestClose("other.html"));
                                           requireEqual(closed, std::vector<std::string>{"other.html"});
                                           // A window of the frontend shows that page after the hosted one: it is the one to answer.
                                           require(served.app.windowControl("other.html").get().error() == WindowFailure::closed);
                                           BareWindow own;
                                           OwnWindows::controls().publish("other.html", own, hosted->uiExecutor());
                                           require(served.app.windowControl("other.html").get() == &own);
                                           OwnWindows::controls().retract("other.html", own);

                                           // The view goes: its page keeps no hand on the window.
                                           require(one->remount(first).has_value());
                                           require(uiOne.windowControl().get().error() == WindowFailure::unsupported);
                                           requireThrows<std::logic_error>([&] {
                                               served.app.openSecondaryWindow("late.html");
                                           });
                                       });
                                       then("the same page identifier and a loopback address alone grant nothing", [&] {
                                           ProvenPage stranger{served.app.port(), "", samePage};
                                           const auto ui = served.ui(2);
                                           require(ui.pageId() == uiOne.pageId());
                                           require(ui.viewId() == 0);
                                           require(!ui.isEmbeddedView());
                                           require(one->accessFor(ui).error() == ViewAccessError::notAView);
                                       });
                                       then("a lost link gives its connection no right and a reconnection with the proof recovers them", [&] {
                                           pageOne.reset();
                                           served.awaitClosed(1);
                                           require(uiOne.viewId() == 0);
                                           require(one->accessFor(uiOne).error() == ViewAccessError::notAView);
                                           ProvenPage again{served.app.port(), secretOne, samePage};
                                           require(one->accessFor(served.ui(2)).has_value());
                                       });
                                       then("a replaced view keeps nothing, even with the same page identifier", [&] {
                                           require(one->remount(first).has_value());
                                           require(!uiOne.isEmbeddedView());
                                           require(!uiOne.isLocalClient());
                                           require(one->accessFor(uiOne).error() == ViewAccessError::replacedView);
                                           require(refusedRead(uiOne, files));
                                           require(!refusedRead(uiTwo, files));
                                           ProvenPage late{served.app.port(), secretOne, samePage};
                                           const auto ui = served.ui(2);
                                           require(!ui.isEmbeddedView());
                                           require(one->accessFor(ui).error() == ViewAccessError::notAView);
                                           require(two->accessFor(uiTwo).has_value());
                                       });
                                   }};
