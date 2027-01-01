// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — tests/unit
// Role: The declaration of an application reached from another machine, and what its server then refuses (ADR-035).
// Thread: bridge-io | Alloc: unrestricted
// LLM: real servers, on the loopback only: a test never listens on the network of the machine that runs it

#include <webfront/DeveloperApp.hpp>
#include <webfront/frontend/Headless.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

using namespace webfront;
using namespace webfront::bdd;

namespace {
using Net = networking::TCPStdnet;
using App = WebFrontWithFrontend<frontend::HeadlessFrontend>;

NetworkExposure panel() {
    return {.publicOrigins = {"https://panel.example"}, .clients = ClientAdmission::byDeployment, .transport = RemoteFileTransport::httpsByDeployment};
}

/// The status of the answer to one request, whose connection is then closed.
int statusOf(const std::string& port, std::string_view headers, std::string_view target = "/index.html") {
    Net::IoContext context;
    Net::Socket    socket(context);
    socket.connect(Net::Resolve("127.0.0.1", port));
    const std::string request = "GET " + std::string(target) + " HTTP/1.1\r\nConnection: close\r\n" + std::string(headers) + "\r\n";
    std::error_code   error;
    for (std::size_t sent = 0; sent < request.size() && !error;)
        sent += socket.write_some(::stdnet::buffer(request.data() + sent, request.size() - sent), error);
    std::string answer;
    while (!error && answer.size() < 12) {
        char buffer[512];
        answer.append(buffer, socket.read_some(::stdnet::buffer(buffer, sizeof buffer), error));
    }
    return answer.starts_with("HTTP/1.1 ") && answer.size() >= 12 ? std::stoi(answer.substr(9, 3)) : 0;
}

int upgradeStatus(const std::string& port, std::string_view headers) {
    return statusOf(port,
                    "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                        + std::string(headers),
                    "/");
}

struct Served {
    explicit Served(WebFrontConfig config) : app(std::move(config)), port(app.port()), thread([this] { app.run(); }) { }
    ~Served() {
        app.stop();
        thread.join();
    }
    App         app;
    std::string port;
    std::thread thread;
};

WebFrontConfig exposed(NetworkExposure exposure, std::string address = "0.0.0.0") {
    WebFrontConfig config{.address = std::move(address), .port = "8080"};
    config.exposure = std::move(exposure);
    return config;
}

void refused(WebFrontConfig config, std::string_view named, bool secure = false) {
    requireThrows<std::invalid_argument>([&] { (void)detail::checkedExposure(std::move(config), secure); }, contains(std::string(named)));
}
}  // namespace

const Scenario listenerNeedsDeclaration{
    "A listener beyond the loopback needs a declaration (ADR-035)",
    [] {
        then("it is refused without one, and the message says what to declare", [] {
            for (const auto* address : {"0.0.0.0", "::", "192.0.2.1", "device.example", ""})
                refused(WebFrontConfig{.address = address}, "WebFrontConfig::exposure");
            requireThrows<std::invalid_argument>(
                [] {
                    App{
                        WebFrontConfig{.address = "0.0.0.0", .port = "0"}
                    };
                },
                contains("WebFrontConfig::exposure"));
        });
        then("the loopback needs none, and keeps its policy", [] {
            for (const auto* address : {"127.0.0.1", "127.0.0.2", "::1", "localhost"})
                require(detail::checkedExposure(WebFrontConfig{.address = address}, false).contentPolicy.allowMissingOrigin);
        });
        then("an application that does not listen needs none",
             [] { requireNothrow([] { (void)detail::checkedExposure(WebFrontConfig{.address = "0.0.0.0", .directView = true, .listen = false}, false); }); });
    }};

const Scenario declarationIsComplete{"A declaration is complete and agrees with the configuration (ADR-035)", [] {
                                         then("a complete one is applied to the content policy", [] {
                                             auto exposure = panel();
                                             exposure.publicOrigins.emplace_back("HTTPS://Other.example:443");
                                             const auto config = detail::checkedExposure(exposed(exposure), false);
                                             require(!config.contentPolicy.allowMissingOrigin);
                                             requireEqual(config.contentPolicy.bridgeAllowedOrigins,
                                                          std::vector<std::string>{"https://panel.example", "https://other.example"});
                                         });
                                         then("what is missing is named", [] {
                                             auto origins = panel(), clients = panel(), transport = panel();
                                             origins.publicOrigins.clear();
                                             clients.clients     = ClientAdmission::undeclared;
                                             transport.transport = RemoteFileTransport::refused;
                                             refused(exposed(origins), "publicOrigins");
                                             refused(exposed(clients), "exposure.clients");
                                             refused(exposed(transport), "exposure.transport");
                                             requireNothrow([&] { (void)detail::checkedExposure(exposed(transport), true); });  // the integrated TLS
                                         });
                                         then("a malformed or contradictory declaration is refused", [] {
                                             auto path = panel(), plain = panel(), attested = panel();
                                             path.publicOrigins  = {"https://panel.example/app"};
                                             plain.publicOrigins = {"http://panel.example"};
                                             attested.transport  = RemoteFileTransport::loopbackAttested;
                                             refused(exposed(path), "invalid public origin");
                                             refused(exposed(plain), "not: http://panel.example");
                                             refused(exposed(attested), "loopbackAttested");
                                             plain.transport = RemoteFileTransport::plaintextAccepted;
                                             requireNothrow([&] { (void)detail::checkedExposure(exposed(plain), false); });
                                             refused(exposed(plain), "not: http://panel.example", true);
                                         });
                                         then("what trusts the local machine is refused beside it, on the loopback too", [] {
                                             const auto with = [](auto&& change) {
                                                 auto config = exposed(panel(), "127.0.0.1");
                                                 change(config);
                                                 return config;
                                             };
                                             requireNothrow([&] { (void)detail::checkedExposure(with([](auto&) { }), false); });
                                             refused(with([](auto& config) { config.trustLoopbackClients = true; }), "trustLoopbackClients");
                                             refused(with([](auto& config) { config.allowPtyPages = true; }), "allowPtyPages");
                                             refused(with([](auto& config) { config.contentPolicy.allowAnyBridgeOrigin = true; }), "allowAnyBridgeOrigin");
                                             refused(with([](auto& config) { config.listen = false; }), "listen = false");
                                             refused(with([](auto& config) { config.remoteFileTransport = RemoteFileTransport::plaintextAccepted; }),
                                                     "two different transports");
                                         });
                                         then("the developer environment is refused", [] {
                                             auto config = exposed(panel(), "127.0.0.1");
                                             config.port = "0";
                                             BasicDeveloperApp<frontend::HeadlessFrontend> app{std::filesystem::temp_directory_path(), config};
                                             requireThrows<std::logic_error>([&] { app.bootstrap("developer"); }, contains("WebFrontConfig::exposure"));
                                         });
                                     }};

const Scenario uncheckedHost{"A server told to check no name answers them all, as the deprecated constructor asks (ADR-035)", [] {
                                 http::Server<Net, fs::DefaultFS> server{"127.0.0.1",
                                                                         "0",
                                                                         std::filesystem::path{},
                                                                         ContentPolicy{},
                                                                         {},
                                                                         {},
                                                                         http::ServerAccess{.hosts = http::HostCheck::none}};
                                 std::thread                      thread([&] { server.run(); });
                                 const int                        status = statusOf(server.port(), "Host: 192.168.1.20:8080\r\n");
                                 server.stop();
                                 thread.join();
                                 server.drain();
                                 checkEqual(status, 200);
                             }};

const Scenario hostOfTheRequests{"A server answers its own names only, so that DNS rebinding reads nothing (ADR-035)", [] {
                                     given("an application on the loopback that declares nothing", [] {
                                         Served served{
                                             WebFrontConfig{.port = "0", .contentPolicy = {.bridgeAllowedOrigins = {"http://app.localhost:7000"}}}
                                         };
                                         then("the loopback names are answered, on the port of a forward too", [&] {
                                             for (const auto* host : {"127.0.0.1", "localhost", "LOCALHOST:8080", "[::1]:9002", "127.0.0.1:1"})
                                                 checkEqual(statusOf(served.port, "Host: " + std::string(host) + "\r\n"), 200);
                                         });
                                         then("so is a name the policy lists, and a client that sends none", [&] {
                                             checkEqual(statusOf(served.port, "Host: app.localhost:7000\r\n"), 200);
                                             checkEqual(statusOf(served.port, ""), 200);
                                         });
                                         then("any other name is refused, for a file and for the bridge", [&] {
                                             for (const auto* host : {"evil.example",
                                                                      "localhost.evil.example",
                                                                      "127.0.0.1.evil.example",
                                                                      "app.localhost",
                                                                      "192.168.1.20:9321",
                                                                      "x@127.0.0.1",
                                                                      "127.0.0.1/",
                                                                      ""})
                                                 checkEqual(statusOf(served.port, "Host: " + std::string(host) + "\r\n"), 421);
                                             checkEqual(statusOf(served.port, "Host: localhost\r\nHost: evil.example\r\n"), 421);
                                             checkEqual(upgradeStatus(served.port, "Host: 192.168.1.20:9321\r\n"), 421);
                                         });
                                         then("a native client without an Origin still opens the bridge",
                                              [&] { checkEqual(upgradeStatus(served.port, "Host: 127.0.0.1\r\n"), 101); });
                                     });
                                     given("an application behind a proxy that declares its public origin", [] {
                                         auto config = exposed(panel(), "127.0.0.1");
                                         config.port = "0";
                                         Served served{std::move(config)};
                                         require(served.app.isExposed());
                                         then("its public name is answered, and its pages open the bridge", [&] {
                                             checkEqual(statusOf(served.port, "Host: panel.example\r\n"), 200);
                                             checkEqual(upgradeStatus(served.port, "Host: panel.example\r\nOrigin: https://panel.example\r\n"), 101);
                                         });
                                         then("the window or the browser it opens on its own machine keeps the local address", [&] {
                                             const auto own = "127.0.0.1:" + served.port;
                                             checkEqual(upgradeStatus(served.port, "Host: " + own + "\r\nOrigin: http://" + own + "\r\n"), 101);
                                         });
                                         then("another name, or none, is refused", [&] {
                                             checkEqual(statusOf(served.port, "Host: evil.example\r\n"), 421);
                                             checkEqual(statusOf(served.port, ""), 421);
                                         });
                                         then("the bridge needs an Origin, and refuses another one", [&] {
                                             checkEqual(upgradeStatus(served.port, "Host: panel.example\r\n"), 403);
                                             checkEqual(upgradeStatus(served.port, "Host: panel.example\r\nOrigin: http://panel.example\r\n"), 403);
                                             checkEqual(upgradeStatus(served.port, "Host: panel.example\r\nOrigin: https://evil.example\r\n"), 403);
                                         });
                                     });
                                 }};
