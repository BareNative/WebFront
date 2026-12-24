// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: The bridge over a channel that is not a WebSocket: the transport alone, a link over it, and an application.
// Thread: bridge-io | Alloc: unrestricted
// LLM: the channel is a test double; its post queue is run by the test, so every hand-off to the bridge is explicit

#include <webfront/networking/NetworkingMock.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>
#include <webfront/weblink/ChannelTransport.hpp>
#include <webfront/weblink/WebLink.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace webfront::bdd;
using namespace std::chrono_literals;

namespace {
using namespace webfront;
using Mock          = networking::NetworkingMock;
using MockTransport = weblink::ChannelTransport<Mock>;
using Bytes         = std::vector<std::byte>;
using Stdnet        = networking::TCPStdnet;
using DirectApp     = BasicWF<Stdnet, fs::DefaultFS>;

Bytes bytesOf(std::string_view text) {
    const auto* first = reinterpret_cast<const std::byte*>(text.data());
    return {first, first + text.size()};
}

std::string textOf(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

weblink::Transport<Mock>::SharedFrame frameOf(std::string_view text) {
    const auto bytes = bytesOf(text);
    return websocket::Frame<Mock>(std::span<const std::byte>(bytes)).share();
}

/// The two ends a web view adapter would hold: the work it posted to the bridge, and the messages it was asked to send.
struct ChannelDouble {
    std::deque<std::function<void()>>   posted;
    std::vector<Bytes>                  sent;
    std::vector<weblink::Channel::Done> done;  // one per message handed to the view, answered by the test
    int                                 stopped    = 0;
    bool                                refusePost = false;

    weblink::Channel channel(std::size_t maxMessageSize = 1024) {
        return {.post =
                    [this](std::function<void()> work) {
                        if (refusePost)
                            return false;
                        posted.push_back(std::move(work));
                        return true;
                    },
                .send =
                    [this](Bytes message, weblink::Channel::Done answer) {
                        sent.push_back(std::move(message));
                        done.push_back(std::move(answer));
                    },
                .stopped =
                    [this] {
                        ++stopped;
                    },
                .maxMessageSize = maxMessageSize};
    }

    /// Runs what was posted to the bridge, including what that work posts in turn.
    void run() {
        while (!posted.empty()) {
            auto work = std::move(posted.front());
            posted.pop_front();
            work();
        }
    }
};

/// What the bridge was told by its transport.
struct Heard {
    std::vector<std::string>         messages;
    std::vector<weblink::CloseEvent> closures;
    std::vector<std::error_code>     writeErrors;
    int                              written = 0;

    void listenTo(MockTransport& transport) {
        transport.onMessage([this](std::span<const std::byte> message) {
            messages.push_back(textOf(message));
        });
        transport.onClose([this](weblink::CloseEvent event) {
            closures.push_back(std::move(event));
        });
        transport.onWriteError([this](std::error_code error) {
            writeErrors.push_back(error);
        });
        transport.onWritten([this] {
            ++written;
        });
    }
};

Bytes handshakeMessage() {
    msg::Handshake message;
    return {reinterpret_cast<const std::byte*>(message.header().data()), reinterpret_cast<const std::byte*>(message.header().data()) + message.header().size()};
}

template <typename Net, typename... Arguments>
Bytes callMessage(msg::CallId callId, const std::string& name, const Arguments&... arguments) {
    msg::FunctionCall<>   message;
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(message.header().data()), message.header().size())};
    message.encodeParameter(name, frame);
    (message.encodeParameter(arguments, frame), ...);
    message.setCallId(callId);
    frame.freeze();
    Bytes payload;
    frame.visitPayload([&payload](std::span<const std::byte> buffer) {
        payload.insert(payload.end(), buffer.begin(), buffer.end());
    });
    return payload;
}

template <typename Net>
Bytes returnMessage(msg::CallId callId, const std::string& value) {
    msg::FunctionReturn<> message;
    message.setCallId(callId);
    websocket::Frame<Net> frame{std::span(reinterpret_cast<const std::byte*>(message.header().data()), message.header().size())};
    message.encodeParameter(value, frame);
    frame.freeze();
    Bytes payload;
    frame.visitPayload([&payload](std::span<const std::byte> buffer) {
        payload.insert(payload.end(), buffer.begin(), buffer.end());
    });
    return payload;
}

msg::Command commandOf(const Bytes& message) {
    return static_cast<msg::Command>(message.at(0));
}

msg::CallId callIdOf(const Bytes& message) {
    msg::CallId id{};
    std::memcpy(&id, message.data() + offsetof(msg::FunctionCallHeader<msg::Command::callFunction>, callId), sizeof(id));
    return id;
}

bool contains(const Bytes& message, std::string_view text) {
    return textOf(message).find(text) != std::string::npos;
}

void channelWaitUntil(auto condition) {
    for (int i = 0; i < 500 && !condition(); ++i)
        std::this_thread::sleep_for(10ms);
}

/// The view of an application as its adapter sees it: what the bridge asked to send, taken at once, from any thread.
struct ViewDouble {
    std::mutex         mutex;
    std::vector<Bytes> sent;
    std::atomic<int>   stopped{0};

    auto send() {
        return [this](Bytes message, weblink::Channel::Done done) {
            {
                std::scoped_lock lock{mutex};
                sent.push_back(std::move(message));
            }
            done({});
        };
    }
    std::size_t count() {
        std::scoped_lock lock{mutex};
        return sent.size();
    }
    /// The first message sent that satisfies `match`, once there is one.
    template <typename Match>
    std::optional<Bytes> find(Match match) {
        for (int i = 0; i < 500; ++i) {
            {
                std::scoped_lock lock{mutex};
                for (const auto& message : sent)
                    if (match(message))
                        return message;
            }
            std::this_thread::sleep_for(10ms);
        }
        return std::nullopt;
    }
};
}  // namespace

const Scenario channelDelivers{"A channel transport hands the messages of the page to the bridge, in order and never from the caller", {"transport"}, [] {
                                   ChannelDouble view;
                                   Heard         heard;
                                   const auto    transport = MockTransport::create(view.channel());
                                   heard.listenTo(*transport);

                                   given("messages received before the transport starts", [&] {
                                       transport->receive(bytesOf("first"));
                                       transport->receive(bytesOf("second"));
                                       view.run();
                                       then("nothing is delivered yet", [&] {
                                           require(heard.messages.empty());
                                       });
                                       when("it starts", [&] {
                                           transport->start();
                                           then("the delivery waits for the context of the bridge", [&] {
                                               require(heard.messages.empty());
                                               view.run();
                                               requireEqual(heard.messages.size(), std::size_t{2});
                                               requireEqual(heard.messages[0], std::string("first"));
                                               requireEqual(heard.messages[1], std::string("second"));
                                           });
                                       });
                                   });

                                   given("a started transport", [&] {
                                       transport->start();
                                       when("the view receives a message on its own thread", [&] {
                                           transport->receive(bytesOf("from the page"));
                                           then("no handler of the bridge runs inside that call", [&] {
                                               require(heard.messages.empty());
                                               requireEqual(view.posted.size(), std::size_t{1});
                                           });
                                           then("several messages share one hand-off and keep their order", [&] {
                                               transport->receive(bytesOf("next"));
                                               requireEqual(view.posted.size(), std::size_t{1});
                                               view.run();
                                               requireEqual(heard.messages.size(), std::size_t{2});
                                               requireEqual(heard.messages[1], std::string("next"));
                                           });
                                       });
                                       when("a message exceeds the size the buffers policy allows", [&] {
                                           transport->receive(Bytes(2048));
                                           view.run();
                                           then("the transport closes as a WebSocket does, without delivering it", [&] {
                                               require(heard.messages.empty());
                                               requireEqual(heard.closures.size(), std::size_t{1});
                                               requireEqual(heard.closures[0].status, static_cast<std::uint16_t>(std::errc::message_size));
                                               requireEqual(view.stopped, 1);
                                           });
                                       });
                                       when("the application shuts down and refuses the hand-off", [&] {
                                           view.refusePost = true;
                                           transport->receive(bytesOf("late"));
                                           transport->closed();
                                           then("nothing is delivered and nobody is told", [&] {
                                               require(heard.messages.empty());
                                               require(heard.closures.empty());
                                               requireEqual(view.stopped, 1);
                                           });
                                       });
                                   });
                               }};

const Scenario channelWrites{"A channel transport sends one message at a time and keeps the bounds of the write queue", {"transport"}, [] {
                                 ChannelDouble view;
                                 Heard         heard;
                                 const auto    transport = MockTransport::create(view.channel());
                                 heard.listenTo(*transport);
                                 transport->start();

                                 given("two frames written while the view has taken none", [&] {
                                     transport->write(frameOf("one"));
                                     transport->write(frameOf("two"));
                                     view.run();
                                     then("the view holds the first only, without a WebSocket header", [&] {
                                         requireEqual(view.sent.size(), std::size_t{1});
                                         requireEqual(textOf(view.sent[0]), std::string("one"));
                                         requireEqual(transport->pendingWrites(), std::size_t{2});
                                         requireEqual(heard.written, 0);
                                     });
                                     when("the view answers from its own thread", [&] {
                                         view.done[0]({});
                                         then("the bridge learns it on its context, and the next frame leaves", [&] {
                                             requireEqual(heard.written, 0);
                                             view.run();
                                             requireEqual(heard.written, 1);
                                             requireEqual(view.sent.size(), std::size_t{2});
                                             requireEqual(textOf(view.sent[1]), std::string("two"));
                                             requireEqual(transport->pendingWrites(), std::size_t{1});
                                         });
                                         then("a second answer for the same message counts for nothing", [&] {
                                             view.done[0]({});
                                             view.run();
                                             requireEqual(heard.written, 1);
                                             requireEqual(transport->pendingWrites(), std::size_t{1});
                                         });
                                     });
                                     when("a droppable frame is tried beyond its bound", [&] {
                                         then("it is refused, and accepted below the bound", [&] {
                                             require(!transport->tryWrite(frameOf("log"), 2));
                                             require(transport->tryWrite(frameOf("log"), 3));
                                             requireEqual(transport->pendingWrites(), std::size_t{3});
                                         });
                                     });
                                     when("the view fails to take a message", [&] {
                                         view.done[0](std::make_error_code(std::errc::broken_pipe));
                                         view.run();
                                         then("the write error comes first, then the closure, and the queue is dropped", [&] {
                                             requireEqual(heard.writeErrors.size(), std::size_t{1});
                                             requireEqual(heard.closures.size(), std::size_t{1});
                                             requireEqual(heard.closures[0].status, static_cast<std::uint16_t>(std::errc::broken_pipe));
                                             requireEqual(transport->pendingWrites(), std::size_t{0});
                                             requireEqual(heard.written, 1);
                                             requireEqual(view.stopped, 1);
                                         });
                                         then("later writes are dropped", [&] {
                                             transport->write(frameOf("after"));
                                             view.run();
                                             requireEqual(view.sent.size(), std::size_t{1});
                                         });
                                     });
                                 });

                                 given("frames of one key written faster than the view takes them", [&] {
                                     transport->writeLatest(frameOf("state 1"), "state", 1);
                                     view.run();
                                     transport->writeLatest(frameOf("state 2"), "state", 1);
                                     transport->writeLatest(frameOf("state 3"), "state", 1);
                                     transport->write(frameOf("other"));
                                     then("only one frame of the key is queued, the others wait or are replaced", [&] {
                                         requireEqual(transport->pendingWrites(), std::size_t{2});
                                     });
                                     when("the view takes them", [&] {
                                         for (std::size_t taken = 0; taken < view.done.size(); ++taken) {
                                             view.done[taken]({});
                                             view.run();
                                         }
                                         then("the intermediate frame is skipped and the latest is sent", [&] {
                                             requireEqual(view.sent.size(), std::size_t{3});
                                             requireEqual(textOf(view.sent[0]), std::string("state 1"));
                                             requireEqual(textOf(view.sent[1]), std::string("other"));
                                             requireEqual(textOf(view.sent[2]), std::string("state 3"));
                                             requireEqual(transport->pendingWrites(), std::size_t{0});
                                         });
                                     });
                                     when("the frame held back is released", [&] {
                                         transport->releaseLatest("state");
                                         then("it is queued beyond the limit of its key", [&] {
                                             requireEqual(transport->pendingWrites(), std::size_t{3});
                                         });
                                     });
                                 });
                             }};

const Scenario channelCloses{"A channel transport reports a closure once, and never after it was stopped", {"transport"}, [] {
                                 ChannelDouble view;
                                 Heard         heard;
                                 const auto    transport = MockTransport::create(view.channel());
                                 heard.listenTo(*transport);
                                 transport->start();

                                 when("the view goes away twice", [&] {
                                     transport->closed({.status = 0, .reason = "view closed"});
                                     transport->closed();
                                     view.run();
                                     then("the bridge is told once, on its context, and the adapter is told to stop", [&] {
                                         requireEqual(heard.closures.size(), std::size_t{1});
                                         requireEqual(heard.closures[0].reason, std::string("view closed"));
                                         requireEqual(view.stopped, 1);
                                     });
                                     then("nothing is delivered or sent afterwards", [&] {
                                         transport->receive(bytesOf("late"));
                                         transport->write(frameOf("late"));
                                         view.run();
                                         require(heard.messages.empty());
                                         require(view.sent.empty());
                                     });
                                 });
                                 when("the bridge stops it while a frame waits", [&] {
                                     transport->write(frameOf("pending"));
                                     view.run();
                                     transport->stop();
                                     view.run();
                                     then("no closure is reported, the queue is dropped and those waiting for it are woken", [&] {
                                         require(heard.closures.empty());
                                         requireEqual(transport->pendingWrites(), std::size_t{0});
                                         requireEqual(heard.written, 1);
                                         requireEqual(view.stopped, 1);
                                     });
                                     then("a closure of the view that arrives afterwards is not reported", [&] {
                                         transport->closed();
                                         view.run();
                                         require(heard.closures.empty());
                                         requireEqual(view.stopped, 1);
                                     });
                                     then("the answer of the view for the dropped frame is ignored", [&] {
                                         view.done[0]({});
                                         view.run();
                                         requireEqual(heard.written, 1);
                                     });
                                 });
                                 then("a channel without its functions is refused", [&] {
                                     requireThrows<std::invalid_argument>([] {
                                         static_cast<void>(MockTransport::create({}));
                                     });
                                 });
                             }};

const Scenario channelClosesEarly{"A channel transport that closed before it started tells the bridge when it starts", {"transport"}, [] {
                                      ChannelDouble view;
                                      Heard         heard;
                                      const auto    transport = MockTransport::create(view.channel());

                                      given("a view that went away before a link listened", [&] {
                                          transport->closed({.status = 0, .reason = "closed before attach"});
                                          view.run();
                                          heard.listenTo(*transport);
                                          then("nothing is reported yet and the adapter is told to stop", [&] {
                                              require(heard.closures.empty());
                                              requireEqual(view.stopped, 1);
                                          });
                                          when("the transport starts", [&] {
                                              transport->start();
                                              view.run();
                                              then("the closure is reported once, on the context of the bridge", [&] {
                                                  requireEqual(heard.closures.size(), std::size_t{1});
                                                  requireEqual(heard.closures[0].reason, std::string("closed before attach"));
                                                  transport->closed();
                                                  view.run();
                                                  requireEqual(heard.closures.size(), std::size_t{1});
                                              });
                                          });
                                          when("the bridge stops it instead", [&] {
                                              transport->stop();
                                              transport->start();
                                              view.run();
                                              then("no closure is reported", [&] {
                                                  require(heard.closures.empty());
                                              });
                                          });
                                      });
                                  }};

const Scenario linkOverChannel{"A WebLink over a channel transport keeps the contracts of the bridge", {"transport"}, [] {
                                   ChannelDouble             view;
                                   std::vector<WebLinkEvent> events;
                                   std::vector<std::string>  called;
                                   const auto                transport = MockTransport::create(view.channel());
                                   WebLink<Mock>             link{transport, 5, [&](WebLinkEvent event) {
                                                          if (event.code == WebLinkEvent::Code::cppFunctionCalled)
                                                              called.push_back(event.text);
                                                          events.push_back(std::move(event));
                                                                  }};

                                   given("the handshake of the page", [&] {
                                       transport->receive(handshakeMessage());
                                       view.run();
                                       then("the page is linked and acknowledged through the channel", [&] {
                                           requireEqual(events.size(), std::size_t{1});
                                           require(events[0].code == WebLinkEvent::Code::linked);
                                           requireEqual(view.sent.size(), std::size_t{1});
                                           require(commandOf(view.sent[0]) == msg::Command::ack);
                                       });
                                       when("the page calls a C++ function", [&] {
                                           transport->receive(callMessage<Mock>(9, "compute"));
                                           view.run();
                                           then("the call reaches the application with its identifier", [&] {
                                               requireEqual(called.size(), std::size_t{1});
                                               requireEqual(called[0], std::string("compute"));
                                               requireEqual(events.back().callId, msg::CallId{9});
                                           });
                                           then("its failure is returned through the channel", [&] {
                                               view.done[0]({});
                                               link.sendError(9, "refused");
                                               view.run();
                                               requireEqual(view.sent.size(), std::size_t{2});
                                               require(commandOf(view.sent[1]) == msg::Command::functionReturn);
                                               requireEqual(callIdOf(view.sent[1]), msg::CallId{9});
                                               require(contains(view.sent[1], "refused"));
                                           });
                                       });
                                       when("C++ awaits a result of the page", [&] {
                                           auto [callId, result] = link.expectResult<std::string>();
                                           then("the answer of the page settles it", [&] {
                                               transport->receive(returnMessage<Mock>(callId, "done"));
                                               view.run();
                                               requireEqual(result.get(), std::string("done"));
                                           });
                                           then("the closure of the view fails it as a disconnection, and is reported once", [&] {
                                               transport->closed();
                                               view.run();
                                               try {
                                                   static_cast<void>(result.get());
                                                   fail("The result of a closed view did not throw");
                                               } catch (const BridgeError& error) {
                                                   requireEqual(std::string(error.code()), std::string(bridge_code::disconnected));
                                               }
                                               require(events.back().code == WebLinkEvent::Code::closed);
                                           });
                                       });
                                   });
                               }};

const Scenario applicationOverChannel{"An application serves a page attached over a channel as it serves a browser", {"transport"}, [] {
                                          DirectApp                    app{WebFrontConfig{.port = "0"}};
                                          ViewDouble                   view;
                                          std::atomic<int>             started{0};
                                          std::atomic<int>             closed{0};
                                          std::atomic<bool>            embedded{true};
                                          std::atomic<bool>            onServerThread{false};
                                          std::atomic<std::thread::id> serverThread{};
                                          std::promise<std::string>    answer;
                                          app.onUIStarted([&](DirectApp::UI ui) {
                                              embedded       = ui.isEmbeddedView();
                                              onServerThread = std::this_thread::get_id() == serverThread.load();
                                              ui.jsFunction("greet")(std::string{"hello page"});
                                              ++started;
                                          });
                                          auto closedSubscription = app.subscribeUIClosed([&](DirectApp::UI) {
                                              ++closed;
                                          });
                                          app.cppFunction("echo", [](std::string text) {
                                              return "echo: " + text;
                                          });
                                          std::thread server([&] {
                                              serverThread = std::this_thread::get_id();
                                              app.run();
                                          });
                                          // A failed requirement leaves the scenario: the server thread is joined on every path.
                                          struct Joined {
                                              DirectApp&   application;
                                              std::thread& thread;
                                              ~Joined() {
                                                  application.stop();
                                                  if (thread.joinable())
                                                      thread.join();
                                              }
                                          } joined{app, server};
                                          const auto transport = app.makeChannelTransport(view.send(), [&] {
                                              ++view.stopped;
                                          });
                                          require(app.attachTransport(transport));
                                          transport->receive(handshakeMessage());
                                          channelWaitUntil([&] {
                                              return started == 1;
                                          });

                                          then("the page is started on the server thread, without the proof of an embedded view", [&] {
                                              requireEqual(started.load(), 1);
                                              require(onServerThread.load());
                                              require(!embedded.load());
                                          });
                                          then("C++ reaches the page through the channel", [&] {
                                              const auto greeting = view.find([](const Bytes& message) {
                                                  return commandOf(message) == msg::Command::callFunction && contains(message, "greet");
                                              });
                                              require(greeting.has_value());
                                              require(contains(*greeting, "hello page"));
                                          });
                                          when("the page calls a C++ function", [&] {
                                              transport->receive(callMessage<Stdnet>(21, "echo", std::string("direct")));
                                              then("the result returns through the channel with the identifier of the call", [&] {
                                                  const auto result = view.find([](const Bytes& message) {
                                                      return commandOf(message) == msg::Command::functionReturn;
                                                  });
                                                  require(result.has_value());
                                                  requireEqual(callIdOf(*result), msg::CallId{21});
                                                  require(contains(*result, "echo: direct"));
                                              });
                                          });
                                          when("the page calls a function that does not exist", [&] {
                                              transport->receive(callMessage<Stdnet>(22, "missing"));
                                              then("the call is rejected through the channel", [&] {
                                                  const auto result = view.find([](const Bytes& message) {
                                                      return commandOf(message) == msg::Command::functionReturn && callIdOf(message) == 22;
                                                  });
                                                  require(result.has_value());
                                                  require(contains(*result, "missing"));
                                              });
                                          });
                                          when("the view goes away", [&] {
                                              transport->closed();
                                              channelWaitUntil([&] {
                                                  return closed == 1;
                                              });
                                              then("the application is told once and the adapter is told to stop", [&] {
                                                  requireEqual(closed.load(), 1);
                                                  requireEqual(view.stopped.load(), 1);
                                              });
                                          });
                                          when("a second view goes away before its transport is attached", [&] {
                                              ViewDouble early;
                                              const auto gone = app.makeChannelTransport(early.send());
                                              gone->closed();
                                              require(app.attachTransport(gone));
                                              then("its connection is closed and released instead of waiting for a handshake", [&] {
                                                  // The closure of that connection is the only one: the first view is still attached.
                                                  channelWaitUntil([&] {
                                                      return closed == 1 && app.connectedBrowsers() == 1;
                                                  });
                                                  requireEqual(closed.load(), 1);
                                                  requireEqual(app.connectedBrowsers(), std::size_t{1});
                                              });
                                          });
                                          app.stop();
                                          server.join();
                                          app.shutdown();
                                          then("after shutdown a transport is refused and stopped", [&] {
                                              ViewDouble late;
                                              const auto refused = app.makeChannelTransport(late.send(), [&] {
                                                  ++late.stopped;
                                              });
                                              require(!app.attachTransport(refused));
                                              requireEqual(late.stopped.load(), 1);
                                          });
                                      }};
