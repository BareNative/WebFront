// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2027-01-01
//
// WebFront — tests/unit
// Role: The pairing of the browsers of an exposed application: its addresses, its cookie, its refusals and its revocations (ADR-035).
// Thread: bridge-io | Alloc: unrestricted
// LLM: real servers, on the loopback only; the browser's side is the lifecycle case `pairing` (test/web/pairing.html)

#include <webfront/components/pairing/Pairing.hpp>
#include <webfront/frontend/Headless.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/WebFront.hpp>

#include <chrono>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

using namespace webfront;
using namespace webfront::bdd;

namespace {
using PairingNet = networking::TCPStdnet;
using PairingApp = WebFrontWithFrontend<frontend::HeadlessFrontend>;

/// One connection to the application, kept open until destruction.
struct PairingCall {
    explicit PairingCall(const std::string& port) : socket(context) {
        socket.connect(PairingNet::Resolve("127.0.0.1", port));
    }
    /// The head of the answer, and its body when `whole` (the connection then closes).
    std::string send(std::string_view request, bool whole = false) {
        std::error_code error;
        for (std::size_t sent = 0; sent < request.size() && !error;)
            sent += socket.write_some(::stdnet::buffer(request.data() + sent, request.size() - sent), error);
        std::string answer;
        while (!error && (whole || !answer.contains("\r\n\r\n")))
            if (!receive(answer, error))
                break;
        return answer;
    }
    /// True once the server closed the connection.
    bool closes() {
        std::error_code error;
        std::string     ignored;
        while (!error && receive(ignored, error)) { }
        return true;
    }

private:
    bool receive(std::string& answer, std::error_code& error) {
        char       buffer[2048];
        const auto count = socket.read_some(::stdnet::buffer(buffer, sizeof buffer), error);
        answer.append(buffer, count);
        return count != 0;
    }
    PairingNet::IoContext context;
    PairingNet::Socket    socket;
};

int pairingStatus(std::string_view answer) {
    return answer.starts_with("HTTP/1.1 ") && answer.size() >= 12 ? std::stoi(std::string(answer.substr(9, 3))) : 0;
}

struct PairedApp {
    std::chrono::steady_clock::time_point instant{};
    std::shared_ptr<Pairing>              pairing;
    PairingApp                            app;
    std::string                           port;
    std::thread                           thread;

    explicit PairedApp(PairingOptions options = {})
        : pairing(std::make_shared<Pairing>(options, [this] { return instant; })), app(config(pairing)), port(app.port()), thread([this] { app.run(); }) { }
    ~PairedApp() {
        app.stop();
        thread.join();
    }

    static WebFrontConfig config(std::shared_ptr<ClientGate> gate) {
        WebFrontConfig result{.port = "0"};
        result.exposure = NetworkExposure{.publicOrigins = {"https://panel.example"},
                                          .clients       = ClientAdmission::pairing,
                                          .transport     = RemoteFileTransport::httpsByDeployment,
                                          .pairing       = std::move(gate)};
        return result;
    }

    std::string get(std::string_view target, std::string_view cookie = {}, std::string_view method = "GET") {
        return PairingCall(port).send(std::string(method) + " " + std::string(target) + " HTTP/1.1\r\nHost: panel.example\r\nConnection: close\r\n"
                                          + (cookie.empty() ? "" : "Cookie: other=1; " + std::string(cookie) + "\r\n") + "\r\n",
                                      true);
    }
    static std::string upgrade(std::string_view cookie) {
        return "GET / HTTP/1.1\r\nHost: panel.example\r\nOrigin: https://panel.example\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
               + (cookie.empty() ? "" : "Cookie: " + std::string(cookie) + "\r\n") + "\r\n";
    }
    std::string exchange(std::string_view secret, std::string_view origin = "https://panel.example", std::string_view cookie = {}) {
        return PairingCall(port).send("POST /webfront/pair/ HTTP/1.1\r\nHost: panel.example\r\nContent-Length: 0\r\nConnection: close\r\n"
                                          + (origin.empty() ? "" : "Origin: " + std::string(origin) + "\r\n")
                                          + (cookie.empty() ? "" : "Cookie: " + std::string(cookie) + "\r\n") + "X-WebFront-Pairing: " + std::string(secret)
                                          + "\r\n\r\n",
                                      true);
    }
    std::string secret() {
        const auto entrance = pairing->entrance("index.html");
        return entrance.substr(entrance.find('#') + 1, 64);
    }
    static std::string cookieOf(std::string_view answer) {
        constexpr std::string_view name  = "Set-Cookie: ";
        const auto                 start = answer.find(name);
        return start == std::string_view::npos ? std::string{} : std::string(answer.substr(start + name.size(), answer.find(';', start) - start - name.size()));
    }
    std::string pair() {
        return cookieOf(exchange(secret()));
    }
};
}  // namespace

const Scenario pairingDeclaration{"An admission by pairing comes with its pairing (ADR-035)", [] {
                                      then("one without the other is refused at construction", [] {
                                          requireThrows<std::invalid_argument>([] { PairingApp{PairedApp::config(nullptr)}; },
                                                                               contains("exposure.pairing is empty"));
                                          auto config              = PairedApp::config(std::make_shared<Pairing>());
                                          config.exposure->clients = ClientAdmission::anyone;
                                          requireThrows<std::invalid_argument>([&] { PairingApp{config}; }, contains("is not ClientAdmission::pairing"));
                                      });
                                      then("a pairing serves one application", [] {
                                          const auto pairing = std::make_shared<Pairing>();
                                          requireThrows<std::logic_error>([&] { (void)pairing->addresses(); });
                                          PairingApp first{PairedApp::config(pairing)};
                                          requireThrows<std::logic_error>([&] { PairingApp{PairedApp::config(pairing)}; }, contains("one application"));
                                      });
                                      then("limits that would admit forever, or nobody, are refused", [] {
                                          requireThrows<std::invalid_argument>([] { Pairing{{.secretLifetime = std::chrono::seconds{0}}}; });
                                          requireThrows<std::invalid_argument>([] { Pairing{{.secretLifetime = std::chrono::hours{25}}}; });
                                          requireThrows<std::invalid_argument>([] { Pairing{{.maxAttempts = 0}}; });
                                      });
                                  }};

const Scenario pairingAddress{"The address of a pairing keeps its secret in the fragment (ADR-035)", [] {
                                  PairedApp served;
                                  then("its page follows, escaped once", [&] {
                                      const auto address = served.pairing->addresses("my page+.html?x=1#top").front();
                                      require(address.starts_with("https://panel.example/webfront/pair/#"));
                                      requireEqual(address.substr(address.find('#') + 65), std::string("/my%20page%2B.html?x=1#top"));
                                      requireEqual(frontend::detail::encodePageReference(address.substr(22)), address.substr(22));
                                  });
                                  then("the frontend announces such an address", [&] {
                                      struct Capture {
                                          std::ostringstream text;
                                          std::streambuf*    former = std::cerr.rdbuf(text.rdbuf());
                                          ~Capture() {
                                              std::cerr.rdbuf(former);
                                          }
                                      };
                                      std::string printed;
                                      {
                                          PairingApp started{PairedApp::config(std::make_shared<Pairing>())};
                                          Capture    capture;
                                          started.start("panel.html");
                                          started.stop();
                                          printed = capture.text.str();
                                      }
                                      require(printed.contains("serving https://panel.example/webfront/pair/#"));
                                      require(printed.contains("/panel.html\n"));
                                  });
                              }};

const Scenario pairingExchange{"Nothing is served to a browser that is not paired (ADR-035)", [] {
                                   PairedApp served;
                                   then("pages, scripts, unknown paths, other methods and the bridge are refused alike", [&] {
                                       for (const auto* target :
                                            {"/", "/index.html", "/WebFront.js", "/nothing", "/webfront/services/bind/x", "/webfront/pair/x"})
                                           checkEqual(pairingStatus(served.get(target)), 403);
                                       checkEqual(pairingStatus(served.get("/webfront/pair/", {}, "PUT")), 403);
                                       checkEqual(pairingStatus(PairingCall(served.port).send(PairedApp::upgrade({}))), 403);
                                       checkEqual(pairingStatus(PairingCall(served.port).send(PairedApp::upgrade("wf-paired-" + served.port + "=x.y"))), 403);
                                   });
                                   then("the pairing page alone is served, without caching nor framing", [&] {
                                       const auto answer = served.get("/webfront/pair/?a");
                                       checkEqual(pairingStatus(answer), 200);
                                       check(answer.contains("frame-ancestors 'none'"));
                                       check(answer.contains("Cache-Control: no-store"));
                                   });
                                   then("a secret gives one cookie, which opens the pages and the bridge", [&] {
                                       const auto secret = served.secret();
                                       const auto answer = served.exchange(secret);
                                       requireEqual(pairingStatus(answer), 200);
                                       for (const auto* attribute : {"; Path=/", "; HttpOnly", "; SameSite=Strict", "; Secure"})
                                           check(answer.contains(attribute));
                                       const auto cookie = PairedApp::cookieOf(answer);
                                       checkEqual(pairingStatus(served.get("/index.html", cookie)), 200);
                                       checkEqual(pairingStatus(served.get("/nothing", cookie)), 404);
                                       checkEqual(pairingStatus(PairingCall(served.port).send(PairedApp::upgrade(cookie))), 101);
                                       checkEqual(pairingStatus(served.exchange(secret)), 403);
                                       checkEqual(pairingStatus(served.get("/index.html", cookie.substr(0, cookie.size() - 1) + "x")), 403);
                                   });
                                   then("a page in HTTP gets a cookie that its browser accepts", [&] {
                                       const auto answer = served.exchange(served.secret(), "http://127.0.0.1:" + served.port);
                                       check(!PairedApp::cookieOf(answer).empty());
                                       check(!answer.contains("; Secure"));
                                   });
                                   then("a browser already paired keeps its cookie, and uses the address up", [&] {
                                       const auto cookie = served.pair();
                                       const auto secret = served.secret();
                                       const auto answer = served.exchange(secret, "https://panel.example", cookie);
                                       checkEqual(pairingStatus(answer), 200);
                                       check(PairedApp::cookieOf(answer).empty());
                                       checkEqual(pairingStatus(served.exchange(secret)), 403);
                                   });
                               }};

const Scenario pairingLimits{"An address of a pairing expires, and wrong secrets withdraw it (ADR-035)", [] {
                                 PairedApp served{
                                     {.secretLifetime = std::chrono::seconds{60}, .maxAttempts = 3}
                                 };
                                 const std::string wrong(64, '0');
                                 then("it works until its last second", [&] {
                                     const auto early = served.secret(), late = served.secret();
                                     served.instant += std::chrono::seconds{59};
                                     checkEqual(pairingStatus(served.exchange(early)), 200);
                                     served.instant += std::chrono::seconds{1};
                                     checkEqual(pairingStatus(served.exchange(late)), 403);
                                 });
                                 then("the last attempt allowed withdraws every address, and a new one starts over", [&] {
                                     const auto kept = served.secret();
                                     for (int attempt = 0; attempt < 2; ++attempt)
                                         checkEqual(pairingStatus(served.exchange(wrong)), 403);
                                     checkEqual(pairingStatus(served.exchange(kept)), 200);
                                     const auto lost = served.secret();
                                     for (int attempt = 0; attempt < 3; ++attempt)
                                         checkEqual(pairingStatus(served.exchange(wrong)), 403);
                                     checkEqual(pairingStatus(served.exchange(lost)), 403);
                                     checkEqual(pairingStatus(served.exchange(served.secret())), 200);
                                 });
                                 then("another site neither pairs nor uses the attempts up", [&] {
                                     const auto secret = served.secret();
                                     for (const auto* origin : {"https://evil.example", "null", "", "https://evil.example"})
                                         checkEqual(pairingStatus(served.exchange(secret, origin)), 403);
                                     checkEqual(pairingStatus(served.exchange(secret)), 200);
                                 });
                                 then("the oldest address leaves when too many wait, and all of them on request", [&] {
                                     const auto oldest = served.secret();
                                     const auto second = served.secret();
                                     for (std::size_t drawn = 1; drawn < Pairing::maxPending; ++drawn)
                                         (void)served.secret();
                                     checkEqual(pairingStatus(served.exchange(oldest)), 403);
                                     (void)second;
                                     const auto last = served.secret();
                                     served.pairing->withdraw();
                                     checkEqual(pairingStatus(served.exchange(last)), 403);
                                 });
                             }};

const Scenario pairingRevocation{"A revoked client is refused, and its pages are closed (ADR-035)", [] {
                                     PairedApp  served;
                                     const auto first = served.pair(), second = served.pair();
                                     requireEqual(served.pairing->clients().size(), std::size_t{2});
                                     const auto  equals = first.find('=');
                                     const auto  id     = first.substr(equals + 1, first.find('.') - equals - 1);
                                     PairingCall page(served.port), other(served.port);
                                     requireEqual(pairingStatus(page.send(PairedApp::upgrade(first))), 101);
                                     requireEqual(pairingStatus(other.send(PairedApp::upgrade(second))), 101);
                                     require(served.pairing->revoke(id));
                                     then("its connection closes, and it gets nothing more", [&] {
                                         check(page.closes());
                                         checkEqual(pairingStatus(served.get("/index.html", first)), 403);
                                         checkEqual(pairingStatus(PairingCall(served.port).send(PairedApp::upgrade(first))), 403);
                                         check(!served.pairing->revoke(id));
                                     });
                                     then("the other client stays until all are revoked", [&] {
                                         checkEqual(pairingStatus(served.get("/index.html", second)), 200);
                                         const auto waiting = served.secret();
                                         served.pairing->revokeAll();
                                         check(other.closes());
                                         checkEqual(pairingStatus(served.get("/index.html", second)), 403);
                                         checkEqual(pairingStatus(served.exchange(waiting)), 403);
                                     });
                                 }};

const Scenario pairingOutlives{"A pairing kept after its application revokes without it (ADR-035)", [] {
                                   std::shared_ptr<Pairing> pairing;
                                   {
                                       PairedApp served;
                                       pairing = served.pairing;
                                       (void)served.pair();
                                   }
                                   requireEqual(pairing->clients().size(), std::size_t{1});
                                   requireNothrow([&] { pairing->revokeAll(); });
                                   require(pairing->clients().empty());
                               }};
