// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/unit
// Role: The document and the policy of the sandbox of an agent's script, and the install of the relay of a view (ADR-032, #948).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the Worker itself runs in a real browser (test/web/CodeSandboxTest.cpp)

#include <webfront/mcp/CodeView.hpp>
#include <webfront/testing/Bdd.hpp>

#include <stdexcept>
#include <string>

using namespace webfront::bdd;
namespace code = webfront::mcp::code;

namespace {
bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}
}  // namespace

const Scenario codeSandboxDocument{"The sandbox document has a policy of its own that allows its script and Workers from blobs, and nothing else", [] {
                                       const auto document = code::scripts::sandboxDocument("abc123", true);
                                       const auto policy   = code::scripts::sandboxPolicy("abc123");
                                       then("the script carries the nonce the policy allows", [&] {
                                           check(contains(document, "<script nonce=\"abc123\">"));
                                           check(contains(policy, "script-src 'nonce-abc123'"));
                                           // The Worker compiles the script it receives as data, which needs unsafe-eval; nothing inline is ever allowed.
                                           check(!contains(policy, "unsafe-inline"));
                                           check(contains(policy, "'nonce-abc123' 'unsafe-eval'"));
                                       });
                                       then("no network, storage, frame, image or style is allowed, and the document stays sandboxed", [&] {
                                           check(contains(policy, "default-src 'none'"));
                                           check(contains(policy, "connect-src 'none'"));
                                           check(contains(policy, "worker-src blob:"));
                                           check(contains(policy, "frame-src 'none'") && contains(policy, "img-src 'none'")
                                                 && contains(policy, "style-src 'none'"));
                                           check(contains(policy, "sandbox allow-scripts"));
                                           check(!contains(policy, "allow-same-origin"));
                                       });
                                       then("hardening is a switch of the document, on by default", [&] {
                                           check(contains(document, "const harden = true;"));
                                           check(contains(code::scripts::sandboxDocument("n", false), "const harden = false;"));
                                           check(contains(code::scripts::sandboxDocument("n", false), "const maxMessages = 40000;"));
                                           check(contains(code::scripts::sandboxDocument("n", false, 500), "const maxMessages = 500;"));
                                       });
                                       then("the sandbox never touches the bridge, the storage or the document of the page", [&] {
                                           for (const std::string_view forbidden :
                                                {"webFront", "cppFunction", "localStorage", "sessionStorage", "document.cookie", "parent.document", "top."})
                                               check(!contains(document, forbidden));
                                       });
                                       then("the page of the view relays three functions and nothing else of the bridge", [&] {
                                           const std::string runner(code::scripts::runner);
                                           for (const std::string_view name : {"webfront.code.call", "webfront.code.log", "webfront.code.done"})
                                               check(contains(runner, name));
                                           check(!contains(runner, "allow-same-origin"));
                                           check(contains(runner, "event.source === state.frame.contentWindow"));
                                           check(contains(runner, "sandbox\", \"allow-scripts\""));
                                       });
                                   }};

const Scenario codeRelayInstall{"A relay serves the scripts of one application once", [] {
                                    webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                    const auto         relay = code::ViewRelay<webfront::WebFront>::install(app);
                                    then("it has no run at first and a second relay is refused", [&] {
                                        requireEqual(relay->running(), std::size_t{0});
                                        requireThrows<std::logic_error>([&] {
                                            static_cast<void>(code::ViewRelay<webfront::WebFront>::install(app));
                                        });
                                    });
                                }};

const Scenario codeRelayConflicts{"A relay that cannot take every name it needs is refused, and the route it took is released", [] {
                                      webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
                                      app.cppFunction("webfront.code.log", [](std::string) { });
                                      then("the installation throws, and takes nothing that would keep a corrected application from installing", [&] {
                                          requireThrows<std::logic_error>([&] {
                                              static_cast<void>(code::ViewRelay<webfront::WebFront>::install(app));
                                          });
                                          check(!app.hasCppFunction("webfront.code.call"));
                                          check(!app.hasCppFunction("webfront.code.done"));
                                      });
                                  }};
