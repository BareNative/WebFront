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
#include <webfront/networking/TCPNetworkingStdnet.hpp>
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <array>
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
using HostApp    = webfront::BasicWF<HostStdnet, webfront::fs::DefaultFS>;

AttachOptions proven(std::shared_ptr<webfront::ViewProofs> proofs, std::string url = "app://scene") {
    return {
        .capabilities = {.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit}, .fallbacks = {}},
        .url          = std::move(url),
        .proofs       = std::move(proofs),
        .listener     = {}
    };
}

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

/// Runs the application's server and records the browsers that connected and left.
class Served {
    std::mutex               mutex;
    std::condition_variable  changed;
    std::vector<HostApp::UI> started;
    std::size_t              closed{0};
    std::thread              thread;

public:
    HostApp app{webfront::WebFrontConfig{.port = "0"}};

    Served() {
        app.onUIStarted([this](HostApp::UI ui) {
            std::lock_guard lock(mutex);
            started.push_back(ui);
            changed.notify_all();
        });
        closing = app.subscribeUIClosed([this](HostApp::UI) {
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

    [[nodiscard]] HostApp::UI ui(std::size_t index) {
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
}  // namespace

const Scenario viewProofRegistry{"A view's proof is its own and ends when revoked", {"graphics"}, [] {
                                     webfront::ViewProofs proofs;
                                     proofs.serveFrom("http://127.0.0.1:9002");
                                     const auto first  = proofs.issue(1);
                                     const auto second = proofs.issue(2);

                                     then("each secret names its view", [&] {
                                         require(first.secret != second.secret);
                                         require(first.origin == "http://127.0.0.1:9002");
                                         require(proofs.match(first.secret) == 1);
                                         require(proofs.match(second.secret) == 2);
                                         require(proofs.match("") == 0);
                                         require(proofs.match(first.secret.substr(1)) == 0);
                                         require(!webfront::viewLaunchScript(first).empty());
                                     });
                                     then("a revoked or replaced proof names nothing", [&] {
                                         proofs.revoke(1);
                                         require(proofs.match(first.secret) == 0);
                                         require(!proofs.active(1));
                                         const auto renewed = proofs.issue(2);
                                         require(proofs.match(second.secret) == 0);
                                         require(proofs.match(renewed.secret) == 2);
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
                                const auto viewTwo = two->view();

                                given("two views", [&] {
                                    then("each has its own proof and reaches only its session", [&] {
                                        require(first->requests.front().launch.secret != second->requests.front().launch.secret);
                                        require(proofs->match(first->requests.front().launch.secret) == viewOne);
                                        require(one->access(viewOne).has_value());
                                        require(one->access(viewTwo).error() == ViewAccessError::foreignView);
                                        require(one->access(0).error() == ViewAccessError::notAView);
                                    });
                                    then("a surface lost and recreated leaves the view and its proof", [&] {
                                        const auto generation = first->present();
                                        require(generation.has_value());
                                        require(first->loseSurface(*generation));
                                        require(first->present().has_value());
                                        require(one->view() == viewOne);
                                        require(one->access(viewOne).has_value());
                                        require(proofs->active(viewOne));
                                    });
                                    then("deferred work of the current view runs on the interface thread", [&] {
                                        std::thread::id ran;
                                        std::thread([&] {
                                            require(one->defer(viewOne,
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
                                    require(one->defer(viewOne,
                                                       [&] {
                                                           ran = true;
                                                       })
                                                .has_value());
                                    require(one->remount(first).has_value());
                                    loop.runUntilIdle();
                                    then("it is dropped, the old view is refused and the other session is untouched", [&] {
                                        require(!ran);
                                        require(one->view() != viewOne);
                                        require(one->access(viewOne).error() == ViewAccessError::replacedView);
                                        require(one->defer(viewOne, [] { }).error() == ViewAccessError::replacedView);
                                        require(!proofs->active(viewOne));
                                        require(one->access(one->view()).has_value());
                                        require(two->access(viewTwo).has_value());
                                    });
                                });
                                given("a container lost, then a detach", [&] {
                                    const auto receiver = first->events();
                                    require(receiver != nullptr);
                                    require(receiver->containerLost().has_value());
                                    then("the view is revoked, and after the detach every view is refused", [&] {
                                        require(!proofs->active(viewOne));
                                        require(one->access(viewOne).error() == ViewAccessError::replacedView);
                                        require(one->detach().has_value());
                                        require(one->access(viewOne).error() == ViewAccessError::detached);
                                        require(two->access(viewTwo).has_value());
                                    });
                                });
                                given("a mount that fails", [&] {
                                    const auto broken  = TestContainer::make();
                                    broken->failWatch  = true;
                                    const auto refused = Session::attach(loop.executor(), broken, proven(proofs));
                                    then("its proof is revoked", [&] {
                                        require(!refused.has_value());
                                        require(proofs->match(broken->requests.front().launch.secret) == 0);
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
                                           require(one->accessFor(uiOne).has_value());
                                           require(two->accessFor(uiOne).error() == ViewAccessError::foreignView);
                                           require(two->accessFor(uiTwo).has_value());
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
                                           ProvenPage late{served.app.port(), secretOne, samePage};
                                           const auto ui = served.ui(2);
                                           require(!ui.isEmbeddedView());
                                           require(one->accessFor(ui).error() == ViewAccessError::notAView);
                                           require(two->accessFor(uiTwo).has_value());
                                       });
                                   }};
