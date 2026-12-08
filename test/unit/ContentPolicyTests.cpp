// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-18
//
// WebFront — tests/unit
// Role: The content policy: origins, popups, deployment headers and warnings.
// Thread: worker-safe | Alloc: heap-init
// LLM: pins the defaults of docs/CONTENT_POLICY.md

#include "Mocks.hpp"
#include <webfront/ContentPolicy.hpp>
#include <webfront/http/HTTPServer.hpp>
#include <webfront/networking/NetworkingMock.hpp>
#include <webfront/system/IndexFS.hpp>
#include <webfront/testing/Bdd.hpp>
#include <webfront/tooling/Logger.hpp>

#include <array>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace webfront::bdd;

using namespace webfront;

namespace {
constexpr std::array invalidBridgeOrigins{"null",
                                          "",
                                          "http://localhost:9002",
                                          "https://127.0.0.1:9002",
                                          "http://127.0.0.1:9003",
                                          "http://127.0.0.1:9002.evil",
                                          "http://127.0.0.1:9002@evil",
                                          "http://127.0.0.1:9002/",
                                          "http://127.0.0.1:9002 http://evil",
                                          "http://127.0.0.1:9002, http://evil",
                                          "http://127.0.0.1:65536",
                                          "http://[::1",
                                          "http://[]",
                                          "http://[::g]",
                                          "http://[abcd]",
                                          "http://[::1]suffix",
                                          "http://[::1]:",
                                          "http://",
                                          "http://:9002",
                                          "http://localhost:",
                                          "http://localhost:123456",
                                          "http://localhost:wrong"};

struct WarningCapture {
    using Sink = decltype(log::addSinks(std::function<void(std::string_view)>{}));
    std::vector<std::string> messages;
    bool                     wasEnabled = log::is(log::Warn);
    Sink                     sink       = log::addSinks([this](std::string_view text) {
        messages.emplace_back(text);
    });
    WarningCapture() {
        log::set(log::Warn, true);
    }
    WarningCapture(const WarningCapture&)            = delete;
    WarningCapture& operator=(const WarningCapture&) = delete;
    WarningCapture(WarningCapture&&)                 = delete;
    WarningCapture& operator=(WarningCapture&&)      = delete;
    ~WarningCapture() {
        log::removeSinks(sink);
        log::set(log::Warn, wasEnabled);
    }
};
}  // namespace

const Scenario contentPolicyCompares{
    "Content policy compares complete HTTP origins",
    [] {
        const detail::BoundContentPolicy policy{"http://127.0.0.1:9002/index.html"};
        given("the default policy", [&] {
            then("same-origin URLs and native clients are allowed", [&] {
                require(policy.allowsBridge("http://127.0.0.1:9002"));
                require(policy.allowsBridge(std::nullopt));
                require(policy.allowsNavigation("http://127.0.0.1:9002/next?x=1#fragment"));
            });
            then("a Blob of the application's origin (a generated download) is allowed, one of another origin is not", [&] {
                require(policy.allowsNavigation("blob:http://127.0.0.1:9002/0b1f2c3d-4e5f-4a6b-8c7d-9e0f1a2b3c4d"));
                require(policy.allowsNavigation("BLOB:http://127.0.0.1:9002/id"));
                for (const auto* url :
                     {"blob:https://example.com/id", "blob:null/id", "blob:", "blob:http://127.0.0.1:9002@evil/id", "blob:blob:http://127.0.0.1:9002/id"}) {
                    auto scope = info(url);
                    require(!policy.allowsNavigation(url));
                }
            });
            then("other origins and ambiguous syntax fail closed", [&] {
                for (const auto* origin : invalidBridgeOrigins) {
                    auto scope = info(origin);
                    require(!policy.allowsBridge(origin));
                }
                for (const auto* url : {"https://example.com/",
                                        "http://127.0.0.1:9002@evil/",
                                        "javascript:alert(1)",
                                        "data:text/html,hi",
                                        "file:///tmp/index.html",
                                        "about:blank",
                                        "http://127.0.0.1:9002\\@evil/"}) {
                    auto scope = info(url);
                    require(!policy.allowsNavigation(url));
                }
            });
        });
        given("explicit allow-lists and mandatory Origin", [&] {
            const ContentPolicy              options{.bridgeAllowedOrigins     = {"HTTPS://UI.EXAMPLE:443"},
                                                     .navigationAllowedOrigins = {"https://docs.example"},
                                                     .allowMissingOrigin       = false};
            const detail::BoundContentPolicy configured{"http://127.0.0.1:9002", options};
            require(configured.allowsBridge("https://ui.example"));
            require(!configured.allowsBridge(std::nullopt));
            require(!configured.allowsBridge("https://docs.example"));
            require(configured.allowsNavigation("https://docs.example/help"));
            require(!configured.allowsNavigation("https://ui.example/"));
            requireThrows<std::invalid_argument>([&] {
                (detail::BoundContentPolicy{"http://127.0.0.1:9002", {.bridgeAllowedOrigins = {"*"}}});
            });
            requireThrows<std::invalid_argument>([&] {
                (detail::BoundContentPolicy{"http://127.0.0.1:9002", {.navigationAllowedOrigins = {"https://example.com/path"}}});
            });
        });
        given("the explicit permissive HTTP(S) development options", [&] {
            const detail::BoundContentPolicy configured{
                "http://localhost:80",
                {.allowAnyBridgeOrigin = true, .allowAnyNavigation = true}
            };
            require(configured.allowsBridge("https://other.example"));
            require(configured.allowsNavigation("http://other.example/path"));
            require(!configured.allowsBridge("null"));
            require(!configured.allowsNavigation("javascript:alert(1)"));
        });
        given("default ports, case and bracketed IPv6", [&] {
            require(detail::BoundContentPolicy{"http://LOCALHOST:80"}.allowsBridge("http://localhost"));
            require(detail::BoundContentPolicy{"https://[::1]:443"}.allowsBridge("https://[::1]"));
            require(!(detail::BoundContentPolicy{"http://[::1]:9002"}.allowsBridge("http://[::1]:9003")));
        });
    }};

const Scenario contentPolicyIPv6{"Content policy writes an IPv6 address as the browser does, however it was spelt (#831)", [] {
                                     then("each spelling has the serialization of the URL standard", [] {
                                         for (const auto& [written, expected] : {
                                                  std::pair{                        "0:0:0:0:0:0:0:1",                "::1"},
                                                  std::pair{"0000:0000:0000:0000:0000:0000:0000:0001",                "::1"},
                                                  std::pair{                                    "::1",                "::1"},
                                                  std::pair{                        "0:0:0:0:0:0:0:0",                 "::"},
                                                  std::pair{                  "2001:0DB8:0:0:1:0:0:1",  "2001:db8::1:0:0:1"}, // the first of two runs of the same length
                                                  std::pair{                        "1:0:0:2:0:0:0:3",         "1:0:0:2::3"}, // the longest run
                                                  std::pair{                        "1:0:2:3:4:5:6:7",    "1:0:2:3:4:5:6:7"}, // a single zero stays
                                                  std::pair{                        "1:2:3:4:5:6:7::",    "1:2:3:4:5:6:7:0"},
                                                  std::pair{                     "fe80:0:0:0:0:0:0:0",             "fe80::"},
                                                  std::pair{                       "::ffff:127.0.0.1",      "::ffff:7f00:1"},
                                                  std::pair{                "1:2:3:4:5:6:255.255.0.1", "1:2:3:4:5:6:ffff:1"}
                                         }) {
                                             const auto origin = detail::contentOrigin(std::string("http://[") + written + "]:9002/page");
                                             require(origin.has_value());
                                             checkEqual(*origin, std::string("http://[") + expected + "]:9002");
                                         }
                                     });
                                     then("what is no IPv6 address is no origin", [] {
                                         for (const auto* host : {"[:]",
                                                                  "[:::1]",
                                                                  "[1::2::3]",
                                                                  "[1:2:3]",
                                                                  "[1:2:3:4:5:6:7:8:9]",
                                                                  "[1:2:3:4:5:6:7::8]",
                                                                  "[12345::]",
                                                                  "[1:]",
                                                                  "[::1.2.3]",
                                                                  "[::1.2.3.256]",
                                                                  "[::01.2.3.4]",
                                                                  "[1.2.3.4::]"}) {
                                             auto scope = info(host);
                                             check(!detail::contentOrigin(std::string("http://") + host, true).has_value());
                                         }
                                     });
                                     given("an application bound to an expanded loopback address", [] {
                                         const detail::BoundContentPolicy policy{"http://[0:0:0:0:0:0:0:1]:9002/"};
                                         then("the page the engine names is the application's own", [&] {
                                             require(policy.allowsNavigation("http://[::1]:9002/index.html"));
                                             require(policy.isApplicationOrigin("http://[::1]:9002/index.html"));
                                             require(policy.allowsBridge("http://[::1]:9002"));
                                             require(!policy.allowsBridge("http://[::2]:9002"));
                                             require(!policy.allowsNavigation("http://[::1]:9003/"));
                                         });
                                     });
                                     given("allowed origins written another way than the browser writes them", [] {
                                         const detail::BoundContentPolicy policy{
                                             "http://127.0.0.1:9002",
                                             {.bridgeAllowedOrigins     = {"http://[2001:db8:0:0:0:0:0:1]"},
                                               .navigationAllowedOrigins = {"https://[0::0001]:8443"}}
                                         };
                                         then("they admit what the browser sends", [&] {
                                             require(policy.allowsBridge("http://[2001:db8::1]"));
                                             require(policy.allowsNavigation("https://[::1]:8443/help"));
                                         });
                                     });
                                 }};

const Scenario contentPolicyControls{"Content policy controls popup delegation", [] {
                                         std::vector<std::string> opened;
                                         auto                     launch = [&](const std::string& url) {
                                             opened.push_back(url);
                                         };
                                         given("the default policy", [&] {
                                             detail::BoundContentPolicy{}.handlePopup("https://example.com/help", true, launch);
                                             require(opened.empty());
                                         });
                                         given("system browser popups are explicitly enabled", [&] {
                                             const detail::BoundContentPolicy policy{"http://127.0.0.1:9002", {.popups = PopupPolicy::systemBrowser}};
                                             policy.handlePopup("https://example.com/help", true, launch);
                                             policy.handlePopup("file:///etc/passwd", true, launch);
                                             policy.handlePopup("javascript:alert(1)", true, launch);
                                             require(opened == std::vector<std::string>{"https://example.com/help"});
                                             when("a script requests repeated popups without a user gesture", [&] {
                                                 opened.clear();
                                                 for (int count = 0; count < 100; ++count)
                                                     policy.handlePopup("https://example.com/help", false, launch);
                                                 then("no URL reaches the external launcher", [&] {
                                                     require(opened.empty());
                                                 });
                                             });
                                         });
                                     }};

const Scenario contentPolicyDeployment{
    "Content policy deployment headers are validated before the listener is bound (#674)",
    [] {
        const auto headersOf = [](const ContentPolicy& options) {
            std::vector<std::pair<std::string, std::string>> headers;
            detail::BoundContentPolicy{"http://127.0.0.1:9002", options}.forEachResponseHeader([&](std::string_view name, std::string_view value) {
                headers.emplace_back(name, value);
            });
            return headers;
        };
        given("the default policy", [&] {
            then("no header is added", [&] {
                require(headersOf({}).empty());
            });
        });
        given("a Referrer-Policy and nosniff", [&] {
            then("both headers are added", [&] {
                require(headersOf({
                            .referrerPolicy = "no-referrer",
                            .noSniff        = true
                })
                        == std::vector<std::pair<std::string, std::string>>{{"Referrer-Policy", "no-referrer"}, {"X-Content-Type-Options", "nosniff"}});
            });
        });
        given("a fallback list of Referrer-Policy tokens", [&] {
            then("it is accepted as written", [&] {
                requireEqual(headersOf({.referrerPolicy = "no-referrer, strict-origin-when-cross-origin"}).front().second,
                             std::string("no-referrer, strict-origin-when-cross-origin"));
            });
        });
        given("values that are not Referrer-Policy tokens", [&] {
            for (const auto* value : {"none", "No-Referrer", "no-referrer,", "no-referrer\r\nX-Evil: 1", "no-referrer;"}) {
                then("'", value, "' is refused", [&] {
                    requireThrows<std::invalid_argument>([&] {
                        (void)detail::BoundContentPolicy{"http://127.0.0.1:9002", {.referrerPolicy = value}};
                    });
                });
            }
        });
        given("a Cache-Control that would split a response", [&] {
            then("it is refused", [&] {
                requireThrows<std::invalid_argument>([&] {
                    (void)detail::BoundContentPolicy{"http://127.0.0.1:9002", {.htmlCacheControl = "no-cache\r\nX-Evil: 1"}};
                });
            });
        });
    }};

const Scenario webSocketUpgrades{"WebSocket upgrades authorize Origin before returning 101", [] {
                                     using namespace webfront::http;
                                     using Net    = networking::NetworkingMock;
                                     auto upgrade = [](const std::string& headers, ContentPolicy policy = {}) {
                                         const std::string input = "GET / HTTP/1.1\r\nHost: attacker.example\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                                                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                                                   + headers + "\r\n";
                                         Request           request;
                                         require(request.parseSomeData(input.begin(), input.end()));
                                         RequestHandler<Net, MockFileSystem<>> handler{
                                             ".",
                                             detail::BoundContentPolicy{"http://127.0.0.1:9002/", std::move(policy)}
                                         };
                                         return handler.handleRequest(request);
                                     };
                                     then("the configured application origin and absent Origin are accepted independently of Host", [&] {
                                         require(upgrade("Origin: http://127.0.0.1:9002\r\n").statusCode == Response::switchingProtocols);
                                         require(upgrade("").statusCode == Response::switchingProtocols);
                                     });
                                     then("cross-origin, opaque, malformed and duplicate Origin receive a deterministic 403", [&] {
                                         for (const auto* headers : {"Origin: https://attacker.example\r\n",
                                                                     "Origin: null\r\n",
                                                                     "Origin: http://127.0.0.1:9002/path\r\n",
                                                                     "Origin: http://127.0.0.1:9002\r\norigin: https://attacker.example\r\n",
                                                                     "Origin: http://127.0.0.1:9002\r\nOrigin: http://127.0.0.1:9002\r\n"}) {
                                             const auto response = upgrade(headers);
                                             require(response.statusCode == Response::forbidden);
                                             require(!response.getHeaderValue("Sec-WebSocket-Accept"));
                                             require(!response.getHeaderValue("Upgrade"));
                                             require(response.content.contains("WebSocket Origin rejected by content policy"));
                                             require(response.content.contains("bridgeAllowedOrigins"));
                                             require(response.getHeaderValue("Content-Type") == "text/plain; charset=utf-8");
                                             require(response.getHeaderValue("Content-Length") == std::to_string(response.content.size()));
                                         }
                                     });
                                     then("the allow-list and native-client opt-out reach the handshake", [&] {
                                         require(upgrade("Origin: https://ui.example\r\n", {.bridgeAllowedOrigins = {"https://ui.example"}}).statusCode
                                                 == Response::switchingProtocols);
                                         require(upgrade("", {.allowMissingOrigin = false}).statusCode == Response::forbidden);
                                     });
                                     then("a refusal logs an actionable diagnostic for alternate hosts and wildcard binds", [&] {
                                         WarningCapture capture;
                                         require(upgrade("Origin: http://192.168.1.2:9002\r\n").statusCode == Response::forbidden);
                                         require(!capture.messages.empty());
                                         require(capture.messages.back().contains("bridgeAllowedOrigins"));
                                         require(capture.messages.back().contains("wildcard binds authorize loopback only"));
                                     });
                                 }};

const Scenario framedBridges{"A framed page gets no bridge unless the policy lists its directory", [] {
                                 using namespace webfront::http;
                                 using Net          = networking::NetworkingMock;
                                 const auto upgrade = [](const std::string& target, ContentPolicy policy = {}, bool developer = false) {
                                     const std::string input = "GET " + target
                                                               + " HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                                                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
                                     Request           request;
                                     require(request.parseSomeData(input.begin(), input.end()));
                                     RequestHandler<Net, MockFileSystem<>> handler{
                                         ".",
                                         detail::BoundContentPolicy{"http://127.0.0.1:9002/", std::move(policy)}
                                     };
                                     if (developer)
                                         handler.serveDeveloperEnvironment();
                                     return handler.handleRequest(request).statusCode;
                                 };
                                 require(upgrade("/") == Response::switchingProtocols);
                                 require(upgrade("/?wf-frame=1") == Response::forbidden);
                                 require(upgrade("/?a=b&wf-frame=1") == Response::forbidden);
                                 require(upgrade("/widgets/?wf-frame=1", {.framedBridgePaths = {"/widgets/"}}) == Response::switchingProtocols);
                                 require(upgrade("/other/?wf-frame=1", {.framedBridgePaths = {"/widgets/"}}) == Response::forbidden);
                                 require(upgrade("/?wf-frame=1", {}, true) == Response::switchingProtocols);
                                 // Under a mount, the prefix is that of the address, not of the target made relative to it.
                                 const auto mounted = [](ContentPolicy policy) {
                                     Request request;
                                     request.method           = Request::Method::Get;
                                     request.uri              = "/?wf-frame=1";
                                     request.mountedFrom      = "/s/abc/?wf-frame=1";
                                     request.httpVersionMajor = request.httpVersionMinor = 1;
                                     request.headers                                     = {
                                         {          "Upgrade",                "websocket"},
                                         {       "Connection",                  "Upgrade"},
                                         {"Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ=="}
                                     };
                                     RequestHandler<Net, MockFileSystem<>> handler{
                                         ".",
                                         detail::BoundContentPolicy{"http://127.0.0.1:9002/", std::move(policy)}
                                     };
                                     return handler.handleRequest(request).statusCode;
                                 };
                                 require(mounted({.framedBridgePaths = {"/s/"}}) == Response::switchingProtocols);
                                 require(mounted({.framedBridgePaths = {"/widgets/"}}) == Response::forbidden);
                                 requireThrows<std::invalid_argument>([] {
                                     (void)detail::BoundContentPolicy{"http://127.0.0.1:9002/", {.framedBridgePaths = {"widgets"}}};
                                 });
                             }};

const Scenario embeddedSecurityPolicy{"Embedded HTML carries a Content-Security-Policy, which the application can replace or remove", [] {
                                          const auto policy = [](ContentPolicy options, const char* url = "http://127.0.0.1:9002/") {
                                              return detail::BoundContentPolicy{url, std::move(options)}.contentSecurityPolicy("127.0.0.1:9002");
                                          };
                                          const auto built = policy({});
                                          require(built.starts_with("default-src 'self'; connect-src 'self' ws://127.0.0.1:9002;"));
                                          require(policy({}, "https://127.0.0.1:9002/").contains("connect-src 'self' wss://127.0.0.1:9002;"));
                                          // The WebSocket named is the one of the host the browser asked, never the bind address; a strange Host names none.
                                          const detail::BoundContentPolicy bound{"http://127.0.0.1:9002/", {}};
                                          require(bound.contentSecurityPolicy("box.example:9002").contains("connect-src 'self' ws://box.example:9002;"));
                                          require(bound.contentSecurityPolicy("a; script-src *").contains("connect-src 'self';"));
                                          require(bound.contentSecurityPolicy("").contains("connect-src 'self';"));
                                          requireEqual(policy({.contentSecurityPolicy = "default-src *"}), std::string{"default-src *"});
                                          require(policy({.contentSecurityPolicy = ""}).empty());
                                          requireThrows<std::invalid_argument>([&] {
                                              (void)policy({.contentSecurityPolicy = "x\r\nY: 1"});
                                          });
                                          then("only the HTML of embedded assets receives it", [&] {
                                              using namespace webfront::http;
                                              using Net = networking::NetworkingMock;
                                              RequestHandler<Net, fs::IndexFS> handler{"."};
                                              const auto                       headerOf = [&](const char* target) {
                                                  const std::string input = "GET " + std::string(target)
                                                                            + " HTTP/1.1\r\nHost: localhost\r\nAccept-Encoding: gzip\r\n\r\n";
                                                  Request           request;
                                                  require(request.parseSomeData(input.begin(), input.end()));
                                                  return handler.handleRequest(request).getHeaderValue("Content-Security-Policy");
                                              };
                                              require(headerOf("/index.html").has_value());
                                              require(!headerOf("/WebFront.js").has_value());
                                          });
                                      }};
