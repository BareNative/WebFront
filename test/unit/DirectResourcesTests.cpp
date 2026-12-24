// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/unit
// Role: The resources of a direct view: the direct origin in the content policy, a server that does not listen, the exchange.
// Thread: bridge-io | Alloc: unrestricted
// LLM: real network provider and real socket pairs; nothing here opens a window (WebKitGTKDirectView does)

#include <webfront/ContentPolicy.hpp>
#include <webfront/frontend/Url.hpp>
#include <webfront/networking/NetworkingMock.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#if !defined(_WIN32)

    #include <webfront/frontend/DirectResources.hpp>
    #include <webfront/http/InternalExchange.hpp>

    #include <array>
    #include <atomic>
    #include <chrono>
    #include <cstddef>
    #include <cstdint>
    #include <cstring>
    #include <filesystem>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <span>
    #include <stdexcept>
    #include <string>
    #include <string_view>
    #include <thread>
    #include <utility>
    #include <vector>

    #include <arpa/inet.h>
    #include <netinet/in.h>
    #include <sys/socket.h>
    #include <unistd.h>

using namespace webfront::bdd;
using namespace std::chrono_literals;

namespace {
using namespace webfront;
using DirectStdnet = networking::TCPStdnet;
using DirectOnly   = BasicWF<DirectStdnet, fs::DefaultFS>;

/// The line of `compressedFile` below, four times, stored as gzip.
constexpr std::string_view compressedText = "stored compressed, served as text to a view that does not negotiate\n";

/// A provider whose only file, `stored.txt`, is kept compressed, as an application's embedded assets may be.
struct CompressedFS {
    CompressedFS(std::filesystem::path /*docRoot*/) { }
    static std::optional<fs::File> open(std::filesystem::path file) {
        static constexpr std::array<std::uint64_t, 11> data{0x1f8b080000000000,
                                                            0x02ffddccb10d8030,
                                                            0x1003c09e293c004b,
                                                            0xbd780b529047b115,
                                                            0x181fe6a0bde2e41a,
                                                            0x4c6c755e83127385,
                                                            0x38e64721988fe142,
                                                            0x6036def011461685,
                                                            0x5e46e75e6e612efa,
                                                            0xd1f1020fe27cc010,
                                                            0x0100000000000000};
        if (file.relative_path().string() != "stored.txt")
            return {};
        return fs::File{data, 83, "gzip"};
    }
};

using DirectGzip = BasicWF<DirectStdnet, fs::Multi<CompressedFS, fs::DefaultFS>>;

/// A frontend that says it can show a direct view and shows nothing.
struct DirectAwareFrontend {
    [[maybe_unused]] static constexpr frontend::Action action{frontend::Action::keepServerRunning};
    static constexpr bool                              directViews = true;
    static void                                        initialize() { }
    static void                                        open(std::string_view, std::string_view) { }
};

/// An application running on a thread of its own until the end of the scenario.
template <typename App>
struct Running {
    App&        app;
    std::thread server;
    explicit Running(App& application)
        : app(application), server([&application] {
              application.run();
          }) { }
    ~Running() {
        app.stop();
        server.join();
        app.shutdown();
    }
};

http::InternalResponse ask(const auto& app, http::InternalRequest request) {
    const auto direct = app.directViewAccess();
    request.host      = direct->host;
    return http::exchange(direct->connect(), request);
}

/// One end of a socket pair answered by `server`, which receives the request the exchange wrote.
template <typename Server>
http::InternalResponse exchangeWith(Server server, http::InternalRequest request = {}) {
    int ends[2];
    require(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
    std::thread peer([end = ends[0], &server] {
        std::string received;
        char        buffer[4096];
        while (received.find("\r\n\r\n") == std::string::npos) {
            const auto count = ::recv(end, buffer, sizeof buffer, 0);
            if (count <= 0)
                break;
            received.append(buffer, static_cast<std::size_t>(count));
        }
        const std::string answer = server(received);
        static_cast<void>(::send(end, answer.data(), answer.size(), MSG_NOSIGNAL));
        ::close(end);
    });
    struct Joined {
        std::thread& thread;
        ~Joined() {
            thread.join();
        }
    } joined{peer};
    return http::exchange(ends[1], request);
}

bool listensOn(std::string_view port) {
    const int   client = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port   = htons(static_cast<std::uint16_t>(std::stoi(std::string(port))));
    ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    const bool connected = ::connect(client, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    ::close(client);
    return connected;
}
}  // namespace

const Scenario directOrigin{"The direct origin is the application's only for a policy bound to it", {"direct"}, [] {
                                using webfront::detail::BoundContentPolicy;
                                using webfront::detail::contentOrigin;
                                using webfront::detail::directContentOrigin;

                                then("it is recognized exactly, and never as a web address", [] {
                                    require(directContentOrigin("webfront://app").has_value());
                                    require(directContentOrigin("webfront://app/").has_value());
                                    require(directContentOrigin("WebFront://APP/index.html?x#y").has_value());
                                    require(!directContentOrigin("webfront://app/", true).has_value());
                                    require(directContentOrigin("webfront://app", true).has_value());
                                    require(!directContentOrigin("webfront://application/").has_value());
                                    require(!directContentOrigin("webfront://app:80/").has_value());
                                    require(!directContentOrigin("webfront://app.example/").has_value());
                                    require(!directContentOrigin("webfront://user@app/").has_value());
                                    require(!directContentOrigin("webfront://app/a b").has_value());
                                    require(!directContentOrigin("http://app/").has_value());
                                    require(!contentOrigin("webfront://app/index.html").has_value());
                                });
                                given("the policy of a direct view", [] {
                                    const BoundContentPolicy policy("webfront://app/");
                                    then("its own pages are admitted and the web is not", [&] {
                                        requireEqual(policy.origin(), std::string("webfront://app"));
                                        require(policy.servesDirectViews());
                                        require(policy.isApplicationOrigin("webfront://app/index.html"));
                                        require(policy.allowsNavigation("webfront://app/page.html?x=1"));
                                        require(policy.allowsNavigation("blob:webfront://app/0b0f"));
                                        require(policy.allowsBridge(std::string_view("webfront://app")));
                                        require(!policy.allowsNavigation("http://127.0.0.1:9002/"));
                                        require(!policy.allowsBridge(std::string_view("http://127.0.0.1:9002")));
                                        require(!policy.allowsNavigation("webfront://other/"));
                                    });
                                    then("a popup of that scheme is never handed to the system", [&] {
                                        int launched = 0;
                                        policy.handlePopup("webfront://app/secret.html", true, [&](const std::string&) {
                                            ++launched;
                                        });
                                        requireEqual(launched, 0);
                                    });
                                });
                                given("the policy of a page served over HTTP", [] {
                                    const BoundContentPolicy policy("http://127.0.0.1:9002/", ContentPolicy{.allowAnyNavigation = true});
                                    then("the direct origin is nobody's, even when every web navigation is allowed", [&] {
                                        require(!policy.servesDirectViews());
                                        require(!policy.isApplicationOrigin("webfront://app/index.html"));
                                        require(!policy.allowsNavigation("webfront://app/index.html"));
                                        require(!policy.allowsBridge(std::string_view("webfront://app")));
                                    });
                                });
                                then("the URL of a page follows the origin of the launch", [] {
                                    requireEqual(frontend::detail::applicationUrl("127.0.0.1", "", "a b.html?x=1", webfront::detail::directOrigin),
                                                 std::string("webfront://app/a%20b.html?x=1"));
                                    requireEqual(frontend::detail::applicationUrl("127.0.0.1", "9002", "index.html", "http://127.0.0.1:9002"),
                                                 std::string("http://127.0.0.1:9002/index.html"));
                                });
                            }};

const Scenario directServer{"An application that does not listen answers its direct view as it answers a browser", {"direct"}, [] {
                                DirectOnly app{
                                    WebFrontConfig{.directView = true, .listen = false}
                                };
                                const auto echo = app.addRoute(
                                    "/echo/",
                                    [](const http::RouteRequest& request) {
                                        http::RouteReply reply;
                                        reply.headers.emplace_back("Content-Type", "application/octet-stream");
                                        reply.contentLength = request.body.size();
                                        reply.body          = [body = std::string(request.body), sent = false](std::span<char> out) mutable -> std::size_t {
                                            if (std::exchange(sent, true))
                                                return 0;
                                            std::memcpy(out.data(), body.data(), body.size());
                                            return body.size();
                                        };
                                        return reply;
                                    },
                                    http::RouteOptions{.postBodyLimit = 1024});
                                // Without a declared length the body ends with the connection: the exchange reads it to its end.
                                const auto                unbounded = app.addRoute("/unbounded/", [](const http::RouteRequest&) {
                                    http::RouteReply reply;
                                    reply.body = [sent = false](std::span<char> out) mutable -> std::size_t {
                                        if (std::exchange(sent, true))
                                            return 0;
                                        std::memcpy(out.data(), "to the end", 10);
                                        return 10;
                                    };
                                    return reply;
                                });
                                const Running<DirectOnly> running{app};

                                then("it has no port, no listener, and the direct origin", [&] {
                                    require(app.port().empty());
                                    require(!app.listens());
                                    require(app.hasDirectView());
                                    requireEqual(app.viewOrigin(), std::string("webfront://app"));
                                    requireEqual(app.directViewAccess()->host, std::string("app"));
                                });
                                when("its view asks for the embedded bridge script", [&] {
                                    const auto whole = ask(app, {.target = "/WebFront.js"});
                                    then("it gets the file a browser gets, with its type", [&] {
                                        requireEqual(whole.status, 200);
                                        require(whole.body.find("class WebFrontBridge") != std::string::npos);
                                        requireEqual(std::string(whole.header("content-type").value_or("")), std::string("application/javascript"));
                                    });
                                    then("a range of it is partial content", [&] {
                                        const auto part = ask(app, {.target = "/WebFront.js", .headers = {{"Range", "bytes=4-13"}}});
                                        requireEqual(part.status, 206);
                                        requireEqual(part.body, whole.body.substr(4, 10));
                                        requireEqual(std::string(part.header("Content-Range").value_or("")), "bytes 4-13/" + std::to_string(whole.body.size()));
                                    });
                                    then("HEAD announces its length and carries no body", [&] {
                                        const auto head = ask(app, {.method = "HEAD", .target = "/WebFront.js"});
                                        requireEqual(head.status, 200);
                                        require(head.body.empty());
                                        requireEqual(std::string(head.header("Content-Length").value_or("")), std::to_string(whole.body.size()));
                                    });
                                });
                                then("the page of the application carries the content security policy, whose origin is the direct one", [&] {
                                    const auto page = ask(app, {.target = "/"});
                                    requireEqual(page.status, 200);
                                    const auto policy = page.header("Content-Security-Policy");
                                    require(policy.has_value());
                                    require(policy->find("default-src 'self'") != std::string_view::npos);
                                });
                                then("a file that does not exist is not found", [&] {
                                    requireEqual(ask(app, {.target = "/no-such-file.txt"}).status, 404);
                                });
                                then("a route receives the body of a request and answers with its own", [&] {
                                    const std::string bytes{"\x01\x02\x00\xfa", 4};
                                    const auto        reply = ask(app, {.method = "POST", .target = "/echo/?x=1", .body = bytes});
                                    requireEqual(reply.status, 200);
                                    require(reply.body == bytes);
                                });
                                then("a body without a declared length is read to the end of the connection", [&] {
                                    const auto reply = ask(app, {.target = "/unbounded/"});
                                    requireEqual(reply.status, 200);
                                    requireEqual(reply.body, std::string("to the end"));
                                });
                                then("many views may ask at once", [&] {
                                    std::vector<std::thread> views;
                                    std::atomic<int>         answered{0};
                                    for (int index = 0; index < 8; ++index)
                                        views.emplace_back([&] {
                                            for (int repeat = 0; repeat < 10; ++repeat)
                                                if (ask(app, {.target = "/WebFront.js"}).status == 200)
                                                    ++answered;
                                        });
                                    for (auto& view : views)
                                        view.join();
                                    requireEqual(answered.load(), 80);
                                });
                            }};

const Scenario directCompressed{"A direct view, which negotiates no coding, gets a compressed asset decoded", {"direct"}, [] {
                                    DirectGzip app{
                                        WebFrontConfig{.directView = true, .listen = false}
                                    };
                                    const Running<DirectGzip> running{app};
                                    std::string               expected;
                                    for (int line = 0; line < 4; ++line)
                                        expected += compressedText;

                                    then("without Accept-Encoding, as the adapters ask, the text arrives and no coding is announced", [&] {
                                        const auto reply = ask(app, {.target = "/stored.txt"});
                                        requireEqual(reply.status, 200);
                                        requireEqual(reply.body, expected);
                                        require(!reply.header("Content-Encoding").has_value());
                                        requireEqual(std::string(reply.header("Vary").value_or("")), std::string("Accept-Encoding"));
                                    });
                                    then("a request that accepts gzip gets the stored bytes, which shows the asset is compressed", [&] {
                                        const auto reply = ask(app, {.target = "/stored.txt", .headers = {{"Accept-Encoding", "gzip"}}});
                                        requireEqual(reply.status, 200);
                                        requireEqual(std::string(reply.header("Content-Encoding").value_or("")), std::string("gzip"));
                                        require(reply.body.starts_with("\x1f\x8b"));
                                    });
                                }};

const Scenario directConfiguration{"A direct view is configured explicitly, and refused where it cannot be shown", {"direct"}, [] {
                                       then("an application that neither listens nor has a direct view is refused", [] {
                                           requireThrows<std::invalid_argument>([] {
                                               DirectOnly app{WebFrontConfig{.listen = false}};
                                           });
                                       });
                                       then("a network provider that cannot connect inside the process refuses a direct view", [] {
                                           using MockApp = BasicWF<networking::NetworkingMock, fs::DefaultFS>;
                                           require(!http::Server<networking::NetworkingMock, fs::DefaultFS>::internalConnections);
                                           requireThrows<std::invalid_argument>([] {
                                               MockApp app{
                                                   WebFrontConfig{.port = "0", .directView = true}
                                               };
                                           });
                                       });
                                       given("an application that listens and has a direct view", [] {
                                           DirectOnly app{
                                               WebFrontConfig{.port = "0", .directView = true}
                                           };
                                           then("browsers still reach it, and its view asks by the internal connection", [&] {
                                               const Running<DirectOnly> running{app};
                                               require(app.listens());
                                               require(listensOn(app.port()));
                                               requireEqual(app.viewOrigin(), std::string("webfront://app"));
                                               requireEqual(app.directViewAccess()->host, "127.0.0.1:" + std::string(app.port()));
                                               requireEqual(ask(app, {.target = "/WebFront.js"}).status, 200);
                                           });
                                           then("the system browser cannot show it", [&] {
                                               require(!frontend::supportsDirectViews<frontend::DefaultBrowserFrontend>);
                                               requireThrows<std::logic_error>([&] {
                                                   app.show();
                                               });
                                           });
                                       });
                                       then("a frontend says whether it can show a direct view", [] {
                                           require(frontend::supportsDirectViews<DirectAwareFrontend>);
                                           require(frontend::supportsDirectViews<frontend::WebKitGTKFrontend>);
                                           require(!frontend::supportsDirectViews<frontend::CEFFrontend>);
                                       });
                                       then("an application without a direct view has no way in for one", [] {
                                           DirectOnly app{WebFrontConfig{.port = "0"}};
                                           require(!app.hasDirectView());
                                           require(app.directViewAccess() == nullptr);
                                       });
                                       then("an access kept beyond the application refuses instead of reaching it", [] {
                                           std::shared_ptr<const DirectAccess> kept;
                                           {
                                               DirectOnly app{
                                                   WebFrontConfig{.directView = true, .listen = false}
                                               };
                                               kept = app.directViewAccess();
                                           }
                                           requireThrows<std::runtime_error>([&] {
                                               static_cast<void>(kept->connect());
                                           });
                                       });
                                       then("after shutdown no internal connection is made", [] {
                                           DirectOnly app{
                                               WebFrontConfig{.directView = true, .listen = false}
                                           };
                                           const auto direct = app.directViewAccess();
                                           app.shutdown();
                                           requireThrows<std::runtime_error>([&] {
                                               static_cast<void>(direct->connect());
                                           });
                                       });
                                   }};

const Scenario internalExchange{
    "An internal exchange reads one whole answer, whatever its framing, and refuses what is malformed",
    {"direct"},
    [] {
        then("the request names its target, its host and its length, and asks to close", [] {
            std::string seen;
            const auto  reply = exchangeWith(
                [&](const std::string& request) {
                    seen = request;
                    return std::string("HTTP/1.1 204 No Content\r\n\r\n");
            },
                {.method = "POST", .target = "/a?b=1", .host = "app", .headers = {{"X-Test", "1"}, {"Host", "evil"}, {"Connection", "keep-alive"}}});
            requireEqual(reply.status, 204);
            require(seen.starts_with("POST /a?b=1 HTTP/1.1\r\nHost: app\r\nConnection: close\r\n"));
            require(seen.find("X-Test: 1\r\n") != std::string::npos);
            require(seen.find("evil") == std::string::npos);
            require(seen.find("keep-alive") == std::string::npos);
            require(seen.find("Content-Length: 0\r\n") != std::string::npos);
        });
        then("an interim answer is skipped", [] {
            const auto reply = exchangeWith([](const std::string&) {
                return std::string("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\nX-Kind: final\r\n\r\nok");
            });
            requireEqual(reply.status, 200);
            requireEqual(reply.body, std::string("ok"));
            requireEqual(std::string(reply.header("x-kind").value_or("")), std::string("final"));
        });
        then("bytes beyond the announced length are not part of the body", [] {
            const auto reply = exchangeWith([](const std::string&) {
                return std::string("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabcdef");
            });
            requireEqual(reply.body, std::string("abc"));
        });
        then("a connection closed before the answer is complete is an error", [] {
            requireThrows<std::runtime_error>([] {
                static_cast<void>(exchangeWith([](const std::string&) {
                    return std::string("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort");
                }));
            });
            requireThrows<std::runtime_error>([] {
                static_cast<void>(exchangeWith([](const std::string&) {
                    return std::string("HTTP/1.1 200 OK\r\nContent-Le");
                }));
            });
            requireThrows<std::runtime_error>([] {
                static_cast<void>(exchangeWith([](const std::string&) {
                    return std::string("garbage\r\n\r\n");
                }));
            });
        });
        then("a body longer than the bound is refused", [] {
            int ends[2];
            require(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
            const std::string answer = "HTTP/1.1 200 OK\r\nContent-Length: 64\r\n\r\n" + std::string(64, 'x');
            static_cast<void>(::send(ends[0], answer.data(), answer.size(), MSG_NOSIGNAL));

            requireThrows<std::length_error>([&] {
                static_cast<void>(http::exchange(ends[1], {}, 16));
            });
            ::close(ends[0]);  // the answering end stays open while the request is written
        });
        then("a body framed by the end of the connection is bounded too", [] {
            for (const std::size_t size : {std::size_t{17}, std::size_t{4096}}) {
                int ends[2];
                require(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
                const std::string answer = "HTTP/1.1 200 OK\r\n\r\n" + std::string(size, 'x');
                static_cast<void>(::send(ends[0], answer.data(), answer.size(), MSG_NOSIGNAL));
                ::shutdown(ends[0], SHUT_WR);  // the end of the body; the request can still be written to this end
                requireThrows<std::length_error>([&] {
                    static_cast<void>(http::exchange(ends[1], {}, 16));
                });
                ::close(ends[0]);
            }
            int ends[2];
            require(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
            const std::string answer = "HTTP/1.1 200 OK\r\n\r\n" + std::string(16, 'x');
            static_cast<void>(::send(ends[0], answer.data(), answer.size(), MSG_NOSIGNAL));
            ::shutdown(ends[0], SHUT_WR);
            requireEqual(http::exchange(ends[1], {}, 16).body.size(), std::size_t{16});
            ::close(ends[0]);
        });
        then("a request that could carry another one is never written", [] {
            for (const auto& request : {
                     http::InternalRequest{.target = "/a\r\nX: 1"},
                     http::InternalRequest{.target = "relative"},
                     http::InternalRequest{.target = "/a b"},
                     http::InternalRequest{.target = "/", .host = "app\r\nX: 1"},
                     http::InternalRequest{.target = "/", .headers = {{"X\r\nY", "1"}}},
                     http::InternalRequest{.target = "/", .headers = {{"X", "1\r\nY: 2"}}},
                     http::InternalRequest{.method = "GET /x HTTP/1.1\r\n", .target = "/"}
            }) {
                int ends[2];
                require(::socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
                requireThrows<std::invalid_argument>([&] {
                    static_cast<void>(http::exchange(ends[1], request));
                });
                // Nothing was written before the refusal: the other end reads the end of the stream.
                char byte{};
                requireEqual(::recv(ends[0], &byte, 1, 0), ssize_t{0});
                ::close(ends[0]);
            }
        });
    }};

const Scenario directResources{"The resources of a direct view are asked off the interface thread and answered on it", {"direct"}, [] {
                                   using frontend::detail::DirectResources;

                                   then("the target of a request is its path and query on the direct origin only", [] {
                                       requireEqual(DirectResources::targetOf("webfront://app/index.html").value_or("?"), std::string("/index.html"));
                                       requireEqual(DirectResources::targetOf("webfront://app").value_or("?"), std::string("/"));
                                       requireEqual(DirectResources::targetOf("WEBFRONT://APP/a?b=1#c").value_or("?"), std::string("/a?b=1"));
                                       requireEqual(DirectResources::targetOf("webfront://app?b=1").value_or("?"), std::string("/?b=1"));
                                       require(!DirectResources::targetOf("webfront://application/").has_value());
                                       require(!DirectResources::targetOf("webfront://other/x").has_value());
                                       require(!DirectResources::targetOf("http://app/x").has_value());
                                   });

                                   given("an application and the queue of an interface thread", [] {
                                       DirectOnly app{
                                           WebFrontConfig{.directView = true, .listen = false}
                                       };
                                       std::mutex                         guard;
                                       std::vector<std::function<void()>> interfaceQueue;
                                       const auto                         toInterface = [&](std::function<void()> work) {
                                           std::scoped_lock lock{guard};
                                           interfaceQueue.push_back(std::move(work));
                                       };
                                       const auto queued = [&] {
                                           std::scoped_lock lock{guard};
                                           return interfaceQueue.size();
                                       };
                                       const auto runInterface = [&] {
                                           std::vector<std::function<void()>> ready;
                                           {
                                               std::scoped_lock lock{guard};
                                               ready.swap(interfaceQueue);
                                           }
                                           for (auto& work : ready)
                                               work();
                                       };
                                       const auto waitQueued = [&](std::size_t count) {
                                           for (int i = 0; i < 500 && queued() < count; ++i)
                                               std::this_thread::sleep_for(10ms);
                                       };

                                       when("the application runs", [&] {
                                           const Running<DirectOnly> running{app};
                                           DirectResources           resources(app.directViewAccess(), toInterface);
                                           const auto                caller = std::this_thread::get_id();
                                           std::optional<int>        status;
                                           std::thread::id           answeredOn;
                                           resources.ask({.target = "/WebFront.js"}, [&](std::optional<http::InternalResponse> response) {
                                               status     = response ? response->status : -1;
                                               answeredOn = std::this_thread::get_id();
                                           });
                                           then("the answer waits for the interface thread, where it is given", [&] {
                                               waitQueued(1);
                                               require(!status.has_value());
                                               runInterface();
                                               requireEqual(status.value_or(0), 200);
                                               require(answeredOn == caller);
                                           });
                                       });
                                       when("the application has shut down", [&] {
                                           const auto direct = app.directViewAccess();
                                           app.shutdown();
                                           DirectResources    resources(direct, toInterface);
                                           std::optional<int> status;
                                           resources.ask({.target = "/WebFront.js"}, [&](std::optional<http::InternalResponse> response) {
                                               status = response ? response->status : -1;
                                           });
                                           then("the request gets no answer, on the interface thread still", [&] {
                                               waitQueued(1);
                                               runInterface();
                                               requireEqual(status.value_or(0), -1);
                                           });
                                       });
                                       when("it is closed", [&] {
                                           const Running<DirectOnly> running{app};
                                           DirectResources           resources(app.directViewAccess(), toInterface);
                                           resources.close();
                                           std::optional<int> status;
                                           resources.ask({.target = "/WebFront.js"}, [&](std::optional<http::InternalResponse> response) {
                                               status = response ? response->status : -1;
                                           });
                                           then("a request is refused at once, and closing again is harmless", [&] {
                                               requireEqual(status.value_or(0), -1);
                                               resources.close();
                                           });
                                       });
                                       when("a route never answers and the window closes", [&] {
                                           std::atomic<bool>         entered{false};
                                           std::atomic<bool>         release{false};
                                           const auto                slow = app.addRoute("/slow/", [&](const http::RouteRequest&) {
                                               entered = true;
                                               for (int i = 0; i < 3000 && !release; ++i)
                                                   std::this_thread::sleep_for(10ms);
                                               return http::RouteReply{};
                                           });
                                           const Running<DirectOnly> running{app};
                                           DirectResources           resources(app.directViewAccess(), toInterface);
                                           std::optional<int>        status;
                                           resources.ask({.target = "/slow/x"}, [&](std::optional<http::InternalResponse> response) {
                                               status = response ? response->status : -1;
                                           });
                                           for (int i = 0; i < 500 && !entered; ++i)
                                               std::this_thread::sleep_for(10ms);
                                           require(entered.load());
                                           const auto started = std::chrono::steady_clock::now();
                                           resources.close();
                                           const auto waited = std::chrono::steady_clock::now() - started;
                                           release           = true;
                                           then("closing cuts the exchange instead of waiting for the route", [&] {
                                               require(waited < 5s);
                                               runInterface();
                                               requireEqual(status.value_or(0), -1);
                                           });
                                       });
                                       then("it needs the access of the application and the interface thread", [&] {
                                           requireThrows<std::invalid_argument>([&] {
                                               DirectResources resources(nullptr, toInterface);
                                           });
                                           requireThrows<std::invalid_argument>([&] {
                                               DirectResources resources(app.directViewAccess(), {});
                                           });
                                       });
                                   });
                               }};

#endif  // !defined(_WIN32)
