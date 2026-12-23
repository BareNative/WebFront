// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: The bridge of a direct view over string messages: its operations, its records, its bytes and its closures.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the application side is a double of DirectAccess::openBridge; the interface thread is a queue the test runs

#include <webfront/frontend/DirectBridge.hpp>
#include <webfront/testing/Bdd.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;

namespace {
using namespace webfront;
using frontend::detail::DirectBridge;

/// The application as the bridge reaches it: each connection it opened, what it received, and how to send to its page.
struct ApplicationDouble {
    struct Opened {
        DirectAccess::Send       send;
        std::function<void()>    stopped;
        std::vector<std::string> received;
        int                      closed = 0;
    };
    std::vector<std::shared_ptr<Opened>> connections;
    bool                                 gone = false;

    std::shared_ptr<const DirectAccess> access() {
        return std::make_shared<const DirectAccess>(
            DirectAccess{.connect = {}, .host = "app", .openBridge = [this](DirectAccess::Send send, std::function<void()> stopped) {
                             if (gone)
                                 throw std::runtime_error("the application is gone");
                             auto opened     = std::make_shared<Opened>();
                             opened->send    = std::move(send);
                             opened->stopped = std::move(stopped);
                             connections.push_back(opened);
                             return DirectAccess::Bridge{.receive =
                                                             [opened](std::vector<std::byte> message) {
                                                                 opened->received.emplace_back(reinterpret_cast<const char*>(message.data()), message.size());
                                                             },
                                                         .closed =
                                                             [opened] {
                                                                 ++opened->closed;
                                                             }};
                         }});
    }
};

struct InterfaceThread {
    std::vector<std::function<void()>> queue;
    auto                               post() {
        return [this](std::function<void()> work) {
            queue.push_back(std::move(work));
        };
    }
    void run() {
        while (!queue.empty()) {
            auto ready = std::move(queue);
            queue.clear();
            for (auto& work : ready)
                work();
        }
    }
};

/// Posts `message` and returns its answer, or nothing while the page waits for it.
std::optional<std::string> post(DirectBridge& bridge, std::string_view message) {
    auto answer = std::make_shared<std::optional<std::string>>();
    bridge.posted(message, [answer](std::string text) {
        *answer = std::move(text);
    });
    return *answer;
}

/// The frame of the binary channel: an operation, the number of the connection on four bytes (least significant first) and a payload.
std::string frame(char operation, std::uint32_t number, std::string_view payload = {}) {
    std::string out(1, operation);
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<char>((number >> shift) & 0xFF));
    out.append(payload);
    return out;
}

std::optional<std::string> postBinary(DirectBridge& bridge, std::string_view message) {
    auto answer = std::make_shared<std::optional<std::string>>();
    bridge.postedBinary(message, [answer](std::string bytes) {
        *answer = std::move(bytes);
    });
    return *answer;
}

std::vector<std::byte> bytes(std::string_view text) {
    const auto* first = reinterpret_cast<const std::byte*>(text.data());
    return {first, first + text.size()};
}
}  // namespace

const Scenario directBridgeBytes{"The bytes of a bridge message cross a string channel unchanged", {"direct"}, [] {
                                     then("every byte value is one character, and back", [] {
                                         std::vector<std::byte> all(256);
                                         for (std::size_t value = 0; value < all.size(); ++value)
                                             all[value] = static_cast<std::byte>(value);
                                         std::string text;
                                         DirectBridge::appendText(text, all);
                                         requireEqual(text.size(), std::size_t{128 + 2 * 128});
                                         const auto back = DirectBridge::bytesOf(text);
                                         require(back.has_value());
                                         require(*back == all);
                                     });
                                     then("a string that holds another character, or is not UTF-8, is refused", [] {
                                         require(!DirectBridge::bytesOf("\xC4\x80").has_value());      // U+0100
                                         require(!DirectBridge::bytesOf("\xE2\x98\x83").has_value());  // U+2603
                                         require(!DirectBridge::bytesOf("\xC3").has_value());          // truncated
                                         require(!DirectBridge::bytesOf("\xC3\x41").has_value());      // no continuation
                                         require(!DirectBridge::bytesOf("\x80").has_value());          // a lone continuation
                                         require(DirectBridge::bytesOf("").has_value());
                                     });
                                 }};

const Scenario directBridgeConnections{
    "A direct bridge turns the messages of a page into the connections of the application",
    {"direct"},
    [] {
        ApplicationDouble application;
        InterfaceThread   interface;
        const auto        bridge = DirectBridge::create(application.access(), interface.post());

        given("a page that opened a connection", [&] {
            requireEqual(post(*bridge, "o1").value_or("?"), std::string{});
            requireEqual(application.connections.size(), std::size_t{1});
            auto& first = *application.connections[0];

            then("its messages reach the application as bytes", [&] {
                requireEqual(post(*bridge, std::string("m1:a\0b\xC3\xBF", 8)).value_or("?"), std::string{});
                requireEqual(first.received.size(), std::size_t{1});
                require(first.received[0] == std::string("a\0b\xFF", 4));
            });
            then("a malformed message is answered and dropped", [&] {
                for (const char* message : {"m", "m:x", "mx:1", "m1", "m2:x", "z1:x", "m1:\xE2\x98\x83", "o", "c"})
                    requireEqual(post(*bridge, message).value_or("?"), std::string{});
                require(first.received.empty());
                requireEqual(bridge->connectionCount(), std::size_t{1});
            });
            when("the page waits and the application sends from its own thread", [&] {
                auto answer = std::make_shared<std::optional<std::string>>();
                bridge->posted("p", [answer](std::string text) {
                    *answer = std::move(text);
                });
                std::vector<std::error_code> done;
                first.send(bytes(std::string("hi\xFF", 3)), [&](std::error_code error) {
                    done.push_back(error);
                });
                then("nothing happens before the interface thread runs", [&] {
                    require(!answer->has_value());
                    require(done.empty());
                });
                then("the request is answered with the record, and the message is taken", [&] {
                    interface.run();
                    requireEqual(answer->value_or("?"), std::string("m1:3:hi\xC3\xBF"));
                    requireEqual(done.size(), std::size_t{1});
                    require(!done[0]);
                });
            });
            when("the application sends while the page does not wait", [&] {
                int taken = 0;
                first.send(bytes("one"), [&](std::error_code error) {
                    taken += error ? 100 : 1;
                });
                first.send(bytes("two"), [&](std::error_code error) {
                    taken += error ? 100 : 1;
                });
                interface.run();
                then("the writes are not taken until the page asks: it holds the application back", [&] {
                    requireEqual(taken, 0);
                });
                then("the next request gets every record at once, in order, and takes them", [&] {
                    requireEqual(post(*bridge, "p").value_or("?"), std::string("m1:3:onem1:3:two"));
                    requireEqual(taken, 2);
                });
                then("a document that goes away fails them instead", [&] {
                    bridge->documentGone();
                    requireEqual(taken, 200);
                });
            });
            when("the page closes the connection", [&] {
                requireEqual(post(*bridge, "c1").value_or("?"), std::string{});
                then("the application is told once, and a late message of it is refused", [&] {
                    requireEqual(first.closed, 1);
                    requireEqual(bridge->connectionCount(), std::size_t{0});
                    std::error_code outcome;
                    first.send(bytes("late"), [&](std::error_code error) {
                        outcome = error;
                    });
                    first.stopped();
                    interface.run();
                    require(outcome == std::errc::not_connected);
                    require(!post(*bridge, "p").has_value());  // nothing to tell the page: it closed it itself
                });
            });
            when("the application closes the connection", [&] {
                first.stopped();
                interface.run();
                then("the page learns it by its next request, and the application is not told back", [&] {
                    requireEqual(post(*bridge, "p").value_or("?"), std::string("x1:"));
                    requireEqual(first.closed, 0);
                    requireEqual(bridge->connectionCount(), std::size_t{0});
                });
            });
            when("a second bridge of the page opens", [&] {
                static_cast<void>(post(*bridge, "o2"));
                static_cast<void>(post(*bridge, "o2"));  // opened once
                then("it is another connection, with its own messages", [&] {
                    requireEqual(application.connections.size(), std::size_t{2});
                    static_cast<void>(post(*bridge, "m2:second"));
                    require(first.received.empty());
                    requireEqual(application.connections[1]->received.at(0), std::string("second"));
                });
            });
            when("another document takes the view while a request waits", [&] {
                auto answer = std::make_shared<std::optional<std::string>>();
                bridge->posted("p", [answer](std::string text) {
                    *answer = std::move(text);
                });
                bridge->documentGone();
                then("the connection is closed for the application and the request released", [&] {
                    requireEqual(first.closed, 1);
                    requireEqual(answer->value_or("?"), std::string{});
                    requireEqual(bridge->connectionCount(), std::size_t{0});
                });
                then("what the former document left on the way does not reach the connection that took its number", [&] {
                    // Sent and stopped before the replacement was known to the application: both are still queued for the interface thread.
                    std::error_code outcome;
                    first.send(bytes("stale"), [&](std::error_code error) {
                        outcome = error;
                    });
                    first.stopped();
                    static_cast<void>(post(*bridge, "o1"));
                    interface.run();
                    require(outcome == std::errc::not_connected);
                    requireEqual(bridge->connectionCount(), std::size_t{1});
                    requireEqual(application.connections.at(1)->closed, 0);
                    require(!post(*bridge, "p").has_value());  // neither the stale message nor a closure was recorded for the page
                });
                then("the next document opens its own", [&] {
                    static_cast<void>(post(*bridge, "o1"));
                    requireEqual(application.connections.size(), std::size_t{2});
                });
            });
            when("the view goes away", [&] {
                bridge->close();
                bridge->close();
                then("the application is told once and nothing is accepted any more", [&] {
                    requireEqual(first.closed, 1);
                    requireEqual(post(*bridge, "o3").value_or("?"), std::string{});
                    requireEqual(application.connections.size(), std::size_t{1});
                    requireEqual(post(*bridge, "p").value_or("?"), std::string{});
                });
            });
        });
        when("the application is gone when a page opens a connection", [&] {
            application.gone = true;
            auto answer      = std::make_shared<std::optional<std::string>>();
            bridge->posted("p", [answer](std::string text) {
                *answer = std::move(text);
            });
            static_cast<void>(post(*bridge, "o7"));
            then("the page is told that the connection closed", [&] {
                requireEqual(answer->value_or("?"), std::string("x7:"));
                requireEqual(bridge->connectionCount(), std::size_t{0});
            });
        });
        then("a bridge needs the access of the application and the interface thread", [&] {
            requireThrows<std::invalid_argument>([&] {
                static_cast<void>(DirectBridge::create(nullptr, interface.post()));
            });
            requireThrows<std::invalid_argument>([&] {
                static_cast<void>(DirectBridge::create(application.access(), {}));
            });
            requireThrows<std::invalid_argument>([&] {
                static_cast<void>(DirectBridge::create(std::make_shared<const DirectAccess>(), interface.post()));
            });
        });
    }};

const Scenario directBridgeScenes{"Two scenes of one application are two independent bridges, one connection and one UI each", {"direct"}, [] {
                                      ApplicationDouble application;
                                      InterfaceThread   interface;
                                      const auto        access = application.access();
                                      const auto        first  = DirectBridge::create(access, interface.post());
                                      const auto        second = DirectBridge::create(access, interface.post());
                                      given("a connection opened by each scene", [&] {
                                          static_cast<void>(post(*first, "o1"));
                                          static_cast<void>(post(*second, "o1"));
                                          requireEqual(application.connections.size(), std::size_t{2});
                                          then("their messages arrive in order, each on its own connection", [&] {
                                              static_cast<void>(post(*first, "m1:a1"));
                                              static_cast<void>(post(*second, "m1:b1"));
                                              static_cast<void>(post(*first, "m1:a2"));
                                              requireEqual(application.connections[0]->received.size(), std::size_t{2});
                                              requireEqual(application.connections[0]->received[0], std::string("a1"));
                                              requireEqual(application.connections[0]->received[1], std::string("a2"));
                                              requireEqual(application.connections[1]->received.size(), std::size_t{1});
                                          });
                                          when("one scene disconnects", [&] {
                                              first->close();
                                              then("only its connection is closed, and the other one still sends and receives", [&] {
                                                  requireEqual(application.connections[0]->closed, 1);
                                                  requireEqual(application.connections[1]->closed, 0);
                                                  static_cast<void>(post(*second, "m1:still"));
                                                  requireEqual(application.connections[1]->received.at(0), std::string("still"));
                                              });
                                          });
                                          when("the application stops sending to a scene while it closes", [&] {
                                              auto sendFirst = application.connections[0]->send;
                                              first->close();
                                              then("a late send fails without reaching the other scene", [&] {
                                                  std::error_code outcome;
                                                  std::thread     late([&] {
                                                      sendFirst(bytes("late"), [&](std::error_code code) {
                                                          outcome = code;
                                                      });
                                                  });
                                                  late.join();
                                                  interface.run();
                                                  check(static_cast<bool>(outcome));  // the closed scene refuses it
                                                  requireEqual(application.connections[1]->closed, 0);
                                              });
                                          });
                                      });
                                  }};

const Scenario directBridgeBinary{"A direct bridge also carries its messages as bytes, with no conversion to characters", {"direct"}, [] {
                                      ApplicationDouble application;
                                      InterfaceThread   interface;
                                      const auto        bridge = DirectBridge::create(application.access(), interface.post());

                                      given("a page that opened a connection with a binary frame", [&] {
                                          requireEqual(postBinary(*bridge, frame('o', 7)).value_or("?"), std::string{});
                                          requireEqual(application.connections.size(), std::size_t{1});
                                          auto& first = *application.connections[0];

                                          then("its messages reach the application as the bytes they are", [&] {
                                              const std::string every("\x00\x01\x7F\x80\xFF\xC3\xBF", 7);
                                              requireEqual(postBinary(*bridge, frame('m', 7, every)).value_or("?"), std::string{});
                                              requireEqual(first.received.size(), std::size_t{1});
                                              require(first.received[0] == every);
                                          });
                                          then("a record is rendered as its operation, the number, the length and the bytes", [&] {
                                              std::optional<std::string> taken;
                                              bridge->postedBinary(frame('p', 0), [&](std::string records) {
                                                  taken = std::move(records);
                                              });
                                              first.send(bytes(std::string_view("hi", 2)), [](std::error_code) { });
                                              interface.run();
                                              require(taken.has_value());
                                              require(*taken == std::string("m\x07\0\0\0\x02\0\0\0hi", 11));
                                          });
                                          then("a connection the application closes is told as x and its number", [&] {
                                              std::optional<std::string> taken;
                                              bridge->postedBinary(frame('p', 0), [&](std::string records) {
                                                  taken = std::move(records);
                                              });
                                              first.stopped();
                                              interface.run();
                                              require(taken.has_value());
                                              require(*taken == std::string("x\x07\0\0\0", 5));
                                          });
                                          then("a frame too short to name its connection is answered empty and changes nothing", [&] {
                                              requireEqual(postBinary(*bridge, std::string("m\x07", 2)).value_or("?"), std::string{});
                                              requireEqual(first.received.size(), std::size_t{0});
                                          });
                                          then("a close from the page closes the application's side", [&] {
                                              requireEqual(postBinary(*bridge, frame('c', 7)).value_or("?"), std::string{});
                                              requireEqual(first.closed, 1);
                                          });
                                      });
                                  }};

const Scenario directBridgeBinaryScript{"The binary channel script names its port and its origin and posts ArrayBuffers", {"direct"}, [] {
                                            const auto script = DirectBridge::channelScriptOverBinaryPort("wf0123abcd", "https://example.test");
                                            then("it is bound to the port and the origin it was given", [&] {
                                                require(script.find("window[\"wf0123abcd\"]") != std::string::npos);
                                                require(script.find("location.origin !== \"https://example.test\"") != std::string::npos);
                                                require(script.find("@HANDLER@") == std::string::npos);
                                                require(script.find("@ORIGIN@") == std::string::npos);
                                                require(script.find("ArrayBuffer") != std::string::npos);
                                                require(script.find("__webfrontChannel") != std::string::npos);
                                            });
                                            then("a value that could leave its string is refused", [] {
                                                requireThrows<std::invalid_argument>([] {
                                                    static_cast<void>(DirectBridge::channelScriptOverBinaryPort("a\"b", "https://example.test"));
                                                });
                                            });
                                        }};

const Scenario directBridgeScript{"The channel script names its handler and its origin, and nothing else from outside", {"direct"}, [] {
                                      const auto script = DirectBridge::channelScript("wf0123abcd", "webfront://app");
                                      then("it is bound to the handler and the origin it was given", [&] {
                                          require(script.find("messageHandlers[\"wf0123abcd\"]") != std::string::npos);
                                          require(script.find("location.origin !== \"webfront://app\"") != std::string::npos);
                                          require(script.find("window.top !== window") != std::string::npos);
                                          require(script.find("@HANDLER@") == std::string::npos);
                                          require(script.find("@ORIGIN@") == std::string::npos);
                                          require(script.find("__webfrontChannel") != std::string::npos);
                                      });
                                      then("a value that could leave its string is refused", [] {
                                          for (const auto* name : {"", "a\"b", "a\\b", "a\nb", "</script>"})
                                              requireThrows<std::invalid_argument>([name] {
                                                  static_cast<void>(DirectBridge::channelScript(name, "webfront://app"));
                                              });
                                          requireThrows<std::invalid_argument>([] {
                                              static_cast<void>(DirectBridge::channelScript("wf", "webfront://app\";alert(1)//"));
                                          });
                                      });
                                  }};
