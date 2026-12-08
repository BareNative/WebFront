// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — tests/unit
// Role: An application and a unit that includes only Bridge.hpp: registration, answers, calls to JavaScript.
// Thread: bridge-io | Alloc: unrestricted
// LLM: uses an injectable networking mock; the second unit is BridgeLightPage.cpp

#include "BridgeLightPage.hpp"
#include "InjectableNetworking.hpp"
#include <webfront/system/DefaultFS.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <future>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace webfront::bdd;
using namespace webfront;

namespace {

using LightSocket = webfront::testing::InjectableSocket;

struct LightNet : webfront::testing::InjectableNetworking {
    static inline bool accepted{};
    static auto        Accept(Acceptor&) {
        return networking::ex::then(networking::ex::just(), []() -> LightSocket {
            if (std::exchange(accepted, true))
                throw std::system_error(std::make_error_code(std::errc::operation_canceled));
            return LightSocket{};
        });
    }
};

using LightApp = BasicWF<LightNet, fs::DefaultFS>;

struct LightBrowser {
    struct Fresh {
        Fresh() {
            LightSocket::reset();
            LightNet::accepted = false;
        }
    } fresh;
    LightApp app{WebFrontConfig{.port = "0"}};

    void connect() {
        const std::string upgrade = "GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        LightSocket::receive(std::as_bytes(std::span(upgrade)));
        msg::Handshake handshake;
        LightSocket::receive(
            webfront::testing::clientFrame(std::span(reinterpret_cast<const std::byte*>(handshake.header().data()), handshake.header().size())));
    }
    template <typename Message, typename... Arguments>
    static void send(msg::CallId callId, const Arguments&... arguments) {
        Message message;
        message.setCallId(callId);
        websocket::Frame<LightNet> frame{std::span(reinterpret_cast<const std::byte*>(message.header().data()), message.header().size())};
        (message.encodeParameter(arguments, frame), ...);
        message.setParametersCount(static_cast<std::uint8_t>(sizeof...(arguments)));
        frame.freeze();
        LightSocket::receive(webfront::testing::clientFrame(webfront::testing::messagePayload(frame)));
    }
    template <typename... Arguments>
    static void call(const std::string& name, msg::CallId callId, const Arguments&... arguments) {
        send<msg::FunctionCall<>>(callId, name, arguments...);
    }
    ~LightBrowser() {
        app.shutdown();
        LightSocket::reset();
    }
};

}  // namespace

const Scenario lightRegistration{"A unit that includes only Bridge.hpp registers the application's functions", {"bridge-light"}, [] {
                                     LightBrowser browser;
                                     auto         functions = bridgeFunctions(browser.app);
                                     require(registerLightPage(functions));
                                     require(!registerLightPage(functions));
                                     require(!browser.app.cppFunction("light.add", [] { }));
                                     requireThrows([&] {
                                         functions.cppFunction("webfront.inspector.x", [] { });
                                     });
                                     if constexpr (inspect::introspection) {
                                         bool described = false;
                                         for (const auto& function : browser.app.registeredFunctions())
                                             described |= function.name == "light.add" && function.signature == "(a: number, b: number) => Promise<number>";
                                         require(described);
                                     }
                                 }};

const Scenario lightAnswers{"A function of the light unit answers with its value or its failure", {"bridge-light"}, [] {
                                LightBrowser browser;
                                auto         functions = bridgeFunctions(browser.app);
                                require(registerLightPage(functions));
                                browser.connect();
                                // The whole payload, number included: the encoder lends some buffers before it writes them.
                                const auto encoded = [](const auto& value) {
                                    msg::FunctionReturn<>      message;
                                    websocket::Frame<LightNet> frame{
                                        std::span(reinterpret_cast<const std::byte*>(message.header().data()), message.header().size())};
                                    message.encodeParameter(value, frame);
                                    frame.freeze();
                                    const auto payload = webfront::testing::messagePayload(frame);
                                    return std::string(reinterpret_cast<const char*>(payload.data()) + 12, payload.size() - 12);
                                };
                                LightBrowser::call("light.add", 2, 2.0, 40.0);
                                require(LightSocket::wrote(encoded(42)));
                                LightBrowser::call("light.doubles", 9, std::vector<double>{1.5, -2.0});
                                require(LightSocket::wrote(encoded(std::vector<double>{3.0, -4.0})));
                                LightBrowser::call("light.echo", 3, std::string("hello"));
                                require(LightSocket::wrote("echo:hello"));
                                LightBrowser::call("light.fail", 4, true);
                                require(LightSocket::wrote("light:refused"));
                                require(LightSocket::wrote("the light function refused"));
                                LightBrowser::call("light.echo", 5, 1.0);
                                require(LightSocket::wrote(std::string(bridge_code::malformed)));
                                LightBrowser::call("light.local", 6);
                                require(LightSocket::wrote(std::string(bridge_code::denied)));
                                require(!LightSocket::wrote("local only"));
                            }};

const Scenario lightCalls{"The light unit calls JavaScript and reads its answer", {"bridge-light"}, [] {
                              LightBrowser browser;
                              auto         functions = bridgeFunctions(browser.app);
                              require(registerLightPage(functions));
                              browser.connect();
                              LightBrowser::call("light.notify", 0, std::string("printed text"));
                              require(LightSocket::wrote("lightPrint"));
                              require(LightSocket::wrote("printed text"));
                              LightBrowser::call("light.ask", 0);
                              require(LightSocket::wrote("lightName"));
                              LightBrowser::call("light.answer", 7);
                              require(LightSocket::wrote("pending"));
                              when("the browser returns the result of the first typed call", [&] {
                                  LightBrowser::send<msg::FunctionReturn<>>(1, std::string("Ada"));
                                  LightBrowser::call("light.answer", 8);
                                  then("the future of the light unit holds it", [&] {
                                      require(LightSocket::wrote("answered:Ada"));
                                  });
                              });
                          }};

const Scenario lightGone{"A typed call of the light unit fails as disconnected when the browser leaves", {"bridge-light"}, [] {
                             LightBrowser            browser;
                             std::optional<BridgeUI> page;
                             browser.app.onUIStarted([&](LightApp::UI ui) {
                                 page.emplace(bridgeUI(ui));
                             });
                             browser.connect();
                             require(page.has_value());
                             auto pending = page->jsFunction<int>("never").timeout(std::chrono::milliseconds::zero())();
                             LightSocket::fail(std::make_error_code(std::errc::connection_reset));
                             const auto code = [](std::future<int>& result) {
                                 try {
                                     static_cast<void>(result.get());
                                 } catch (const BridgeError& error) {
                                     return error.code();
                                 }
                                 return std::string{};
                             };
                             require(code(pending) == bridge_code::disconnected);
                             auto after = page->jsFunction<int>("never")();
                             require(code(after) == bridge_code::disconnected);
                             page->jsFunction("dropped")(1);
                             require(!LightSocket::wrote("dropped"));
                         }};
