// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/unit
// Role: The page of the Android WebView frontend over a simulated host: origin rules, message order, hand-off between threads, shutdown.
// Thread: ui-loop | Alloc: unrestricted
// LLM: the host is a double of HostPort, its interface thread a queue the test runs; the WebView itself runs on the emulator
// (test/mobile/RunAndroidDirectView.sh)

#include <webfront/frontend/Frontend.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#if !defined(_WIN32)

    #include <webfront/frontend/AndroidSession.hpp>

    #include <atomic>
    #include <chrono>
    #include <cstddef>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <stdexcept>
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
using frontend::detail::android::engineOrigin;
using frontend::detail::android::HostPort;
using frontend::detail::android::NavigationDecision;
using frontend::detail::android::Session;
using frontend::ViewOptions;

/// The Java side as a test sees it: its interface thread is a queue, and every call the session makes is recorded.
class HostDouble : public HostPort {
public:
    void runOnInterface(std::function<void()> work) override {
        std::scoped_lock lock{guard};
        queue.push_back(std::move(work));
    }
    void load(const std::string& url) override {
        loaded.push_back(url);
    }
    void answer(std::uint64_t handle, const std::string& text) override {
        answers.emplace_back(handle, text);
    }
    void answerBinary(std::uint64_t handle, const std::string& frame) override {
        binaryAnswers.emplace_back(handle, frame);
    }
    void openExternally(const std::string& url) override {
        external.push_back(url);
    }
    void destroy() override {
        ++destroyed;
    }

    /// Runs what was handed to the interface thread, until nothing is left.
    void run() {
        for (;;) {
            std::vector<std::function<void()>> ready;
            {
                std::scoped_lock lock{guard};
                ready.swap(queue);
            }
            if (ready.empty())
                return;
            for (auto& work : ready)
                work();
        }
    }

    std::mutex                                         guard;
    std::vector<std::function<void()>>                 queue;
    std::vector<std::string>                           loaded, external;
    std::vector<std::pair<std::uint64_t, std::string>> answers, binaryAnswers;
    int                                                destroyed = 0;
};

/// The application as the bridge reaches it, with no server behind its connections.
struct ApplicationDouble {
    struct Opened {
        DirectAccess::Send       send;
        std::function<void()>    stopped;
        std::vector<std::string> received;
        int                      closed = 0;
    };
    std::vector<std::shared_ptr<Opened>> connections;

    std::shared_ptr<const DirectAccess> access() {
        return std::make_shared<const DirectAccess>(DirectAccess{
            .connect = []() -> int {
                throw std::runtime_error("no server behind this double");
            },
            .host = "app",
            .openBridge =
                [this](DirectAccess::Send send, std::function<void()> stopped) {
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

std::vector<std::byte> bytesOf(std::string_view text) {
    std::vector<std::byte> bytes;
    for (const char c : text)
        bytes.push_back(static_cast<std::byte>(c));
    return bytes;
}

ViewOptions optionsFor(std::shared_ptr<const DirectAccess> access) {
    ViewOptions options;
    options.launch.secret = std::string(64, 'a');
    options.launch.origin = std::string(detail::directOrigin);
    options.launch.direct = std::move(access);
    return options;
}

std::string pageUrl(std::string_view page = "index.html") {
    return std::string(engineOrigin) + "/" + std::string(page);
}

const std::string main_ = std::string(engineOrigin);
}  // namespace

const Scenario androidSessionOrigin{"The page of the Android view gets the bridge from its main frame and its origin only", {"android"}, [] {
                                        given("a session over a simulated host and an application", [] {
                                            ApplicationDouble application;
                                            auto              host = std::make_shared<HostDouble>();
                                            Session           session(host, pageUrl(), optionsFor(application.access()));

                                            when("the main frame of the application's origin opens a connection", [&] {
                                                session.message(1, true, main_, "1|o1");
                                                host->run();
                                                then("the application has a connection and the request is answered empty with its own number", [&] {
                                                    requireEqual(application.connections.size(), std::size_t{1});
                                                    requireEqual(host->answers.size(), std::size_t{1});
                                                    requireEqual(host->answers.front().first, std::uint64_t{1});
                                                    requireEqual(host->answers.front().second, std::string("1|"));
                                                });
                                            });
                                            when("a frame that is not the main frame posts", [&] {
                                                session.message(2, false, main_, "7|o1");
                                                then("the request is refused under its number and no connection exists", [&] {
                                                    requireEqual(host->answers.size(), std::size_t{1});
                                                    requireEqual(host->answers.front().second.substr(0, 3), std::string("7!T"));
                                                    requireEqual(application.connections.size(), std::size_t{0});
                                                });
                                            });
                                            when("a document of another origin posts", [&] {
                                                session.message(3, true, "https://example.org", "8|o1");
                                                session.message(4, true, "", "9|o1");
                                                then("both requests are refused", [&] {
                                                    requireEqual(host->answers.size(), std::size_t{2});
                                                    requireEqual(host->answers[0].second.substr(0, 2), std::string("8!"));
                                                    requireEqual(host->answers[1].second.substr(0, 2), std::string("9!"));
                                                    requireEqual(application.connections.size(), std::size_t{0});
                                                });
                                            });
                                            when("a message has no number or a number that is not one", [&] {
                                                session.message(5, true, main_, "o1");
                                                session.message(6, true, main_, "x|o1");
                                                then("it is refused, the second under no number the page could settle", [&] {
                                                    requireEqual(host->answers.size(), std::size_t{2});
                                                    require(host->answers[0].second.starts_with("0!"));
                                                    require(host->answers[1].second.starts_with("x!") || host->answers[1].second.starts_with("0!"));
                                                    requireEqual(application.connections.size(), std::size_t{0});
                                                });
                                            });
                                        });
                                    }};

const Scenario androidSessionScript{"The script of the first document is bound to the origin and to a port name only the page is given", {"android"}, [] {
                                        given("two sessions of one application", [] {
                                            ApplicationDouble application;
                                            auto              host = std::make_shared<HostDouble>();
                                            Session           first(host, pageUrl(), optionsFor(application.access()));
                                            Session           second(host, pageUrl(), optionsFor(application.access()));
                                            then("the script names the port and the engine's origin, and the proof of the view", [&] {
                                                const auto script = first.documentStartScript();
                                                require(script.find(first.portName()) != std::string::npos);
                                                require(script.find(std::string(engineOrigin)) != std::string::npos);
                                                require(script.find("__webfrontChannel") != std::string::npos);
                                                require(script.find("__webfrontView") != std::string::npos);
                                                require(script.find("@") == std::string::npos);
                                            });
                                            then("each session has a port name of its own", [&] {
                                                requireEqual(first.portName().size(), std::size_t{34});
                                                require(first.portName() != second.portName());
                                            });
                                            then("the first page is on the engine's origin", [&] {
                                                requireEqual(first.address(), std::string(engineOrigin) + "/index.html");
                                            });
                                        });
                                    }};

const Scenario androidSessionNavigation{"A navigation stays in the view only when it is the application's", {"android"}, [] {
                                            given("a session over a simulated host", [] {
                                                ApplicationDouble application;
                                                auto              host = std::make_shared<HostDouble>();
                                                Session           session(host, pageUrl(), optionsFor(application.access()));
                                                then("the application's pages and the frames inside them stay", [&] {
                                                    check(session.navigation(pageUrl("other.html"), true) == NavigationDecision::allow);
                                                    check(session.navigation("https://example.org/frame", false) == NavigationDecision::allow);
                                                });
                                                then("what is not the application's goes to the system and not into the view", [&] {
                                                    check(session.navigation("https://example.org/", true) == NavigationDecision::block);
                                                    check(session.navigation("mailto:someone@example.org", true) == NavigationDecision::block);
                                                    check(session.navigation("javascript:alert(1)", true) == NavigationDecision::block);
                                                    requireEqual(host->external.size(), std::size_t{2});
                                                    requireEqual(host->external.front(), std::string("https://example.org/"));
                                                });
                                            });
                                        }};

const Scenario androidSessionDialogs{"A script dialog is shown only for the application's own frames, or answered by the application's handler",
                                     {"android"},
                                     [] {
                                         given("a session over a simulated host", [] {
                                             ApplicationDouble application;
                                             auto              host    = std::make_shared<HostDouble>();
                                             auto              options = optionsFor(application.access());
                                             Session           plain(host, pageUrl(), options);
                                             options.answerScriptDialog = [](const frontend::ScriptDialog& dialog) {
                                                 return frontend::ScriptDialogAnswer{dialog.kind == frontend::ScriptDialog::Kind::prompt, "typed"};
                                             };
                                             Session                      answering(host, pageUrl(), options);
                                             const frontend::ScriptDialog prompt{frontend::ScriptDialog::Kind::prompt, "name?", "dflt"};
                                             then("the page of the application gets a box", [&] {
                                                 check(plain.dialog(prompt, pageUrl()).show);
                                                 check(plain.isApplicationFrame(pageUrl("other.html")));
                                             });
                                             then("a frame of another origin gets no box and a dismissed answer", [&] {
                                                 const auto decision = plain.dialog(prompt, "https://example.org/frame");
                                                 check(!decision.show);
                                                 check(!decision.answer.accepted);
                                                 check(!plain.isApplicationFrame("https://example.org/frame"));
                                                 check(!plain.isApplicationFrame(""));
                                             });
                                             then("the application's handler answers in place of the box", [&] {
                                                 const auto decision = answering.dialog(prompt, pageUrl());
                                                 check(!decision.show);
                                                 check(decision.answer.accepted);
                                                 checkEqual(decision.answer.text, std::string("typed"));
                                             });
                                             then("a closed session shows nothing and grants nothing", [&] {
                                                 plain.close();
                                                 check(!plain.dialog(prompt, pageUrl()).show);
                                                 check(!plain.isApplicationFrame(pageUrl()));
                                             });
                                         });
                                     }};

const Scenario androidSessionBinary{"A message that comes as bytes is judged as a string one and answered as bytes", {"android"}, [] {
                                        given("a session over a simulated host", [] {
                                            ApplicationDouble application;
                                            auto              host = std::make_shared<HostDouble>();
                                            Session           session(host, pageUrl(), optionsFor(application.access()));
                                            const auto        serial = std::string("\x05\0\0\0", 4);
                                            const auto        open   = serial + std::string("o\x01\0\0\0", 5);
                                            then("the main frame of the application's origin opens a connection and is answered with its serial", [&] {
                                                session.messageBinary(1, true, engineOrigin, open);
                                                host->run();
                                                requireEqual(application.connections.size(), std::size_t{1});
                                                requireEqual(host->binaryAnswers.size(), std::size_t{1});
                                                requireEqual(host->binaryAnswers[0].second, serial + "|");
                                                check(host->answers.empty());
                                            });
                                            then("another frame, another origin or a closed session is refused with a reason", [&] {
                                                session.messageBinary(2, false, engineOrigin, open);
                                                session.messageBinary(3, true, "https://example.org", open);
                                                requireEqual(host->binaryAnswers.size(), std::size_t{2});
                                                for (const auto& [handle, frame] : host->binaryAnswers) {
                                                    check(frame.starts_with(serial + "!"));
                                                    check(frame.size() > 5);
                                                }
                                                requireEqual(application.connections.size(), std::size_t{0});
                                                session.close();
                                                session.messageBinary(4, true, engineOrigin, open);
                                                check(host->binaryAnswers.back().second.starts_with(serial + "!"));
                                            });
                                            then("a frame too short to hold a request is refused", [&] {
                                                session.messageBinary(5, true, engineOrigin, std::string_view("\x07\0", 2));
                                                requireEqual(host->binaryAnswers.size(), std::size_t{1});
                                                check(host->binaryAnswers[0].second.find('!') == 4);
                                            });
                                            then("the two scripts are bound to the same port and the origin of the engine", [&] {
                                                const auto text   = session.documentStartScript();
                                                const auto binary = session.binaryDocumentStartScript();
                                                check(text.find(session.portName()) != std::string::npos);
                                                check(binary.find(session.portName()) != std::string::npos);
                                                check(binary.find("setUint32") != std::string::npos);
                                                check(text.find("setUint32") == std::string::npos);
                                            });
                                        });
                                    }};

const Scenario androidSessionResources{"The resources of the engine's origin come from the application's server and from nowhere else", {"android"}, [] {
                                           given("an application that does not listen and its session", [] {
                                               BasicWF<networking::TCPStdnet, fs::DefaultFS> app{
                                                   WebFrontConfig{.directView = true, .listen = false}
                                               };
                                               auto                       host = std::make_shared<HostDouble>();
                                               std::optional<std::string> seenOrigin, seenEncoding;
                                               const auto                 route = app.addRoute("/origin/", [&](const http::RouteRequest& request) {
                                                   seenOrigin   = request.request.getHeaderValue("Origin");
                                                   seenEncoding = request.request.getHeaderValue("Accept-Encoding");
                                                   http::RouteReply reply;
                                                   reply.headers.emplace_back("Content-Type", "text/plain");
                                                   reply.contentLength = 2;
                                                   reply.body          = [sent = false](std::span<char> out) mutable -> std::size_t {
                                                       if (std::exchange(sent, true))
                                                           return 0;
                                                       out[0] = 'o';
                                                       out[1] = 'k';
                                                       return 2;
                                                   };
                                                   return reply;
                                               });
                                               std::thread                server([&app] {
                                                   app.run();
                                               });
                                               struct Stopped {
                                                   decltype(app)& application;
                                                   std::thread&   thread;
                                                   ~Stopped() {
                                                       application.stop();
                                                       thread.join();
                                                       application.shutdown();
                                                   }
                                               } stopped{app, server};
                                               Session session(host, pageUrl(), optionsFor(app.directViewAccess()));

                                               when("the engine asks for the core script", [&] {
                                                   const auto resource = session.resource("GET", pageUrl("WebFront.js"), {});
                                                   then("the server answers it, without the framing of its internal connection", [&] {
                                                       require(resource.has_value());
                                                       requireEqual(resource->status, 200);
                                                       require(!resource->body.empty());
                                                       for (const auto& [name, value] : resource->headers)
                                                           require(!http::InternalResponse::sameField(name, "Connection")
                                                                   && !http::InternalResponse::sameField(name, "Transfer-Encoding"));
                                                   });
                                               });
                                               when("the engine asks for the head of a resource, then for the resource", [&] {
                                                   const auto lengthOf = [](const auto& resource) -> std::string {
                                                       for (const auto& [name, value] : resource->headers)
                                                           if (http::InternalResponse::sameField(name, "Content-Length"))
                                                               return value;
                                                       return "none";
                                                   };
                                                   const auto head  = session.resource("HEAD", pageUrl("WebFront.js"), {});
                                                   const auto whole = session.resource("GET", pageUrl("WebFront.js"), {});
                                                   then("the host gets the length that no body tells, and only that one", [&] {
                                                       require(head.has_value() && whole.has_value());
                                                       check(head->body.empty());
                                                       checkEqual(lengthOf(head), std::to_string(whole->body.size()));
                                                       checkEqual(lengthOf(whole), std::string("none"));
                                                   });
                                               });
                                               when("the request carries the engine's origin", [&] {
                                                   const auto resource = session.resource("GET",
                                                                                          pageUrl("origin/"),
                                                                                          {
                                                                                              {"Origin", std::string(engineOrigin)}
                                                   });
                                                   then("the application sees its own origin", [&] {
                                                       require(resource.has_value());
                                                       requireEqual(resource->status, 200);
                                                       requireEqual(seenOrigin.value_or(""), std::string(detail::directOrigin));
                                                   });
                                               });
                                               when("the engine says it accepts an encoding it would not decode", [&] {
                                                   const auto resource = session.resource("GET",
                                                                                          pageUrl("origin/"),
                                                                                          {
                                                                                              {"Accept-Encoding", "gzip, deflate, br"}
                                                   });
                                                   then("the server is not told, so that it answers the bytes as they are", [&] {
                                                       require(resource.has_value());
                                                       requireEqual(resource->status, 200);
                                                       require(!seenEncoding.has_value());
                                                   });
                                               });
                                               when("the engine asks for a resource of another origin", [&] {
                                                   then("nothing is answered for it", [&] {
                                                       check(!session.resource("GET", "https://example.org/WebFront.js", {}).has_value());
                                                       check(!session.resource("GET", std::string(engineOrigin) + ".example.org/x", {}).has_value());
                                                   });
                                               });
                                               when("the session is closed", [&] {
                                                   session.close();
                                                   session.close();
                                                   then("the host is told once and the engine is told that nothing answers any more", [&] {
                                                       requireEqual(host->destroyed, 1);
                                                       const auto late = session.resource("GET", pageUrl("WebFront.js"), {});
                                                       require(late.has_value());
                                                       requireEqual(late->status, 503);
                                                   });
                                               });
                                           });
                                       }};

const Scenario androidSessionOrder{"The messages of the page are handled in order and the sends of any thread reach the page in order", {"android"}, [] {
                                       given("a session with one connection and a request of the page that waits", [] {
                                           ApplicationDouble application;
                                           auto              host = std::make_shared<HostDouble>();
                                           Session           session(host, pageUrl(), optionsFor(application.access()));
                                           session.message(1, true, main_, "1|o1");
                                           session.message(2, true, main_, "2|p");
                                           host->run();
                                           host->answers.clear();
                                           require(application.connections.size() == 1);

                                           when("the application sends from other threads while the page keeps asking", [&] {
                                               auto&                    opened = *application.connections.front();
                                               std::atomic<int>         completed{0};
                                               std::vector<std::thread> senders;
                                               for (int sender = 0; sender < 4; ++sender)
                                                   senders.emplace_back([&, sender] {
                                                       for (int index = 0; index < 25; ++index)
                                                           opened.send(bytesOf("s" + std::to_string(sender) + "-" + std::to_string(index)),
                                                                       [&](std::error_code error) {
                                                                           if (!error)
                                                                               ++completed;
                                                                       });
                                                   });
                                               for (auto& sender : senders)
                                                   sender.join();
                                               // One request is pending at a time, and each answer takes every record there is: the page asks again at once.
                                               std::uint64_t handle = 10;
                                               for (int rounds = 0; rounds < 200 && completed.load() < 100; ++rounds) {
                                                   host->run();
                                                   session.message(handle, true, main_, std::to_string(handle) + "|p");
                                                   ++handle;
                                               }
                                               host->run();
                                               then("every message reached the page once and each sender's messages are in the order they were sent", [&] {
                                                   std::string records;
                                                   for (const auto& [id, text] : host->answers)
                                                       if (const auto bar = text.find('|'); bar != std::string::npos)
                                                           records += text.substr(bar + 1);
                                                   requireEqual(completed.load(), 100);
                                                   for (int sender = 0; sender < 4; ++sender) {
                                                       std::size_t at = 0;
                                                       for (int index = 0; index < 25; ++index) {
                                                           const auto found = records.find("s" + std::to_string(sender) + "-" + std::to_string(index), at);
                                                           require(found != std::string::npos);
                                                           at = found;
                                                       }
                                                   }
                                               });
                                           });
                                           when("the page sends several messages in a row", [&] {
                                               session.message(20, true, main_, "3|m1:first");
                                               session.message(21, true, main_, "4|m1:second");
                                               session.message(22, true, main_, "5|m1:third");
                                               then("the application received them in that order and each request was answered in its turn", [&] {
                                                   const auto& received = application.connections.front()->received;
                                                   requireEqual(received.size(), std::size_t{3});
                                                   requireEqual(received[0], std::string("first"));
                                                   requireEqual(received[1], std::string("second"));
                                                   requireEqual(received[2], std::string("third"));
                                               });
                                           });
                                       });
                                   }};

const Scenario androidSessionShutdown{
    "A session that closes during a send fails what is left without losing the application",
    {"android"},
    [] {
        given("a session with one connection and an application that keeps sending", [] {
            ApplicationDouble application;
            auto              host    = std::make_shared<HostDouble>();
            auto              session = std::make_unique<Session>(host, pageUrl(), optionsFor(application.access()));
            session->message(1, true, main_, "1|o1");
            host->run();
            auto&             opened = *application.connections.front();
            std::atomic<int>  succeeded{0}, failed{0}, finished{0};
            std::atomic<bool> go{false};
            std::thread       sender([&] {
                while (!go.load())
                    std::this_thread::yield();
                for (int index = 0; index < 500; ++index)
                    opened.send(bytesOf("x"), [&](std::error_code error) {
                        ++(error ? failed : succeeded);
                        ++finished;
                    });
            });
            when("the session closes on the interface thread while the sends go on", [&] {
                go = true;
                host->run();
                session->close();
                sender.join();
                host->run();
                then("each send finished exactly once, the host was destroyed once and the application's connection was closed", [&] {
                    requireEqual(finished.load(), 500);
                    requireEqual(succeeded.load() + failed.load(), 500);
                    requireEqual(host->destroyed, 1);
                    requireEqual(application.connections.front()->closed, 1);
                });
                then("a send after the end fails at once", [&] {
                    std::optional<std::error_code> outcome;
                    opened.send(bytesOf("late"), [&](std::error_code error) {
                        outcome = error;
                    });
                    host->run();
                    require(outcome.has_value());
                    require(static_cast<bool>(*outcome));
                });
            });
        });
    }};

const Scenario androidSessionDocument{"A new document or a lost render process closes the connections of the former one", {"android"}, [] {
                                          given("a session with a connection", [] {
                                              ApplicationDouble application;
                                              auto              host    = std::make_shared<HostDouble>();
                                              ViewOptions       options = optionsFor(application.access());
                                              int               asked   = 0;
                                              options.webProcessLost    = [&](std::string_view) {
                                                  ++asked;
                                                  return frontend::WebProcessRecovery::reload;
                                              };
                                              Session session(host, pageUrl(), std::move(options));
                                              session.message(1, true, main_, "1|o1");
                                              host->run();
                                              when("the document is replaced", [&] {
                                                  session.documentGone();
                                                  then("the application's connection closed and the page may open another", [&] {
                                                      requireEqual(application.connections.front()->closed, 1);
                                                      requireEqual(session.connectionCount(), std::size_t{0});
                                                      session.message(2, true, main_, "2|o1");
                                                      host->run();
                                                      requireEqual(application.connections.size(), std::size_t{2});
                                                  });
                                              });
                                              when("the render process is lost", [&] {
                                                  const bool reload = session.processLost("the render process ended");
                                                  then("the handler decides and the connections are lost", [&] {
                                                      check(reload);
                                                      requireEqual(asked, 1);
                                                      requireEqual(application.connections.front()->closed, 1);
                                                  });
                                              });
                                          });
                                      }};

const Scenario androidSessionNeedsDirectView{"An Android session refuses an application that listens for its page", {"android"}, [] {
                                                 given("a launch without a direct access", [] {
                                                     auto        host = std::make_shared<HostDouble>();
                                                     ViewOptions options;
                                                     then("the session says what to configure", [&] {
                                                         std::string what;
                                                         try {
                                                             Session session(host, pageUrl(), options);
                                                         } catch (const std::logic_error& error) {
                                                             what = error.what();
                                                         }
                                                         check(what.find("directView") != std::string::npos);
                                                     });
                                                 });
                                             }};

#endif  // !defined(_WIN32)
