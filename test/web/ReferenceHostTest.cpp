// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// WebFront — tests/web
// Role: The recipe of the measure example on the reference host of the MCP Apps SDK, in a real engine (ADR-030).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the relay adds the token for this test alone; it is never written, and never part of a URL or a page

#include "../../examples/mcp-measure/Bench.hpp"
#include "../driver/TestFrontend.hpp"
#include "../unit/McpHttpHarness.hpp"
#include <webfront/mcp/Application.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifndef WEBFRONT_TEST_FRONTEND
    #error "WEBFRONT_TEST_FRONTEND names the browser test frontend"
#endif

namespace {

namespace http      = webfront::http;
namespace transport = webfront::mcp::transport;

http::RouteReply reply(std::string body, std::string_view type, http::Response::StatusCode status = http::Response::ok) {
    http::RouteReply answer;
    answer.status  = status;
    answer.headers = {
        { "Content-Type", std::string(type)},
        {"Cache-Control",        "no-store"}
    };
    answer.contentLength = body.size();
    answer.body          = [text = std::make_shared<std::string>(std::move(body)), sent = std::size_t{}](std::span<char> buffer) mutable {
        const auto count = std::min(buffer.size(), text->size() - sent);
        std::copy_n(text->data() + sent, count, buffer.data());
        sent += count;
        return count;
    };
    return answer;
}

/// A file of `directory`, named by what follows the prefix of the route: names alone, never a path.
http::RouteReply file(const std::filesystem::path& directory, std::string_view name) {
    const auto    type = name.ends_with(".js") ? "text/javascript" : name.ends_with(".css") ? "text/css" : "text/html";
    std::ifstream input{directory / name, std::ios::binary};
    if (name.empty() || name.find_first_of("/\\") != std::string_view::npos || name.starts_with(".") || !input)
        return reply("Not found", "text/plain", http::Response::notFound);
    std::ostringstream content;
    content << input.rdbuf();  // GCC 13 warns of a null dereference in an istreambuf_iterator
    return reply(std::move(content).str(), type);
}

/// The Content-Security-Policy that serve.ts of the reference host sends for a view that declares no domain.
constexpr auto sandboxPolicy =
    "default-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline' 'unsafe-eval' blob: data:; "
    "style-src 'self' 'unsafe-inline' blob: data:; img-src 'self' data: blob:; font-src 'self' data: blob:; "
    "media-src 'self' data: blob:; connect-src 'self'; worker-src 'self' blob:; frame-src 'none'; object-src 'none'; base-uri 'none'";

/// Forwards one request of the host to the application's MCP with the token that a web page cannot hold. The browser's
/// `Origin` and `Sec-Fetch-*`, which the listener refuses, are not forwarded.
http::RouteReply relay(const http::RouteRequest& request, unsigned short port, const std::string& token) {
    if (request.request.method != http::Request::Method::Post)
        return reply("The relay takes POST", "text/plain", http::Response::methodNotAllowed);
    std::string forwarded = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nAuthorization: Bearer " + token
                            + "\r\nContent-Length: " + std::to_string(request.body.size()) + "\r\n";
    for (const std::string_view name : {"Accept", "Content-Type", "Mcp-Session-Id", "MCP-Protocol-Version"})
        if (const auto value = request.request.getHeaderValue(name))
            forwarded += std::string(name) + ": " + *value + "\r\n";
    forwarded        += "\r\n";
    forwarded        += request.body;
    const auto answer = webfront::test::mcp::roundTrip(port, forwarded);
    auto       result = reply(answer.body,
                              answer.header("Content-Type").empty() ? "application/json" : answer.header("Content-Type"),
                              static_cast<http::Response::StatusCode>(answer.status));
    if (const auto session = answer.header("Mcp-Session-Id"); !session.empty())
        result.headers.emplace_back("Mcp-Session-Id", session);
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        WEBFRONT_TEST_FRONTEND::initialize();  // CEF: a child process runs and ends here
        // The browser's own switches follow the directory.
        if (argc < 3) {
            std::cerr << "Usage: " << argv[0] << " <project prepared and built> <directory of driver.js> [browser switches]\n";
            return 2;
        }
        const std::filesystem::path project{argv[1]};
        const std::filesystem::path scripts{argv[2]};
        const auto                  build = project / ".webfront/developer/build";
        for (const auto& needed : {build / "host/app.js", build / "sandbox/app.js", project / "pages/host.html"})
            if (!std::filesystem::exists(needed)) {
                std::cerr << "Missing " << needed << ": prepare the project and run wf build first\n";
                return 2;
            }

        measure_example::Bench bench;
        std::atomic<bool>      passed{false};
        {
            webfront::BasicWFWithFrontend<webfront::NetProvider,
                                          webfront::fs::Multi<webfront::fs::IndexFS>,
                                          webfront::testdriver::TestFrontend<WEBFRONT_TEST_FRONTEND>>
                app;
            measure_example::declare(app, bench);
            app.cppFunction(
                "report",
                [](const std::string& line) {
                    std::cout << line << std::endl;
                },
                webfront::callers::anyone);  // prints what the test page observed
            app.cppFunction(
                "finished",
                [&](bool held, const std::string& message) {
                    if (!held)
                        std::cerr << message << std::endl;
                    passed = held;
                    app.requestClose();
                },
                webfront::callers::anyone);  // ends the test
            const auto service = webfront::mcp::serve(app, {.name = "measure"});
            const auto url     = service->url();
            const auto port    = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
            const auto token   = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");

            std::vector<http::RouteTable::Registration> routes;
            routes.push_back(app.addRoute("/host/", [&](const http::RouteRequest& request) {
                const auto name = request.path.substr(std::string_view{"/host/"}.size());
                return name == "index.html" ? file(project / "pages", "host.html") : file(build / "host", name);
            }));
            routes.push_back(app.addRoute("/sandbox/", [&](const http::RouteRequest& request) {
                const auto name = request.path.substr(std::string_view{"/sandbox/"}.size());
                if (name != "index.html")
                    return file(build / "sandbox", name);
                // The view of the example declares no domain: another policy would not be the reference host's.
                if (request.query.find("https%3A") != std::string_view::npos || request.query.find("wss%3A") != std::string_view::npos)
                    return reply("This recipe serves no external domain", "text/plain", http::Response::internalServerError);
                auto answer = file(project / "pages", "sandbox.html");
                answer.headers.emplace_back("Content-Security-Policy", sandboxPolicy);
                return answer;
            }));
            routes.push_back(app.addRoute("/test/", [&](const http::RouteRequest& request) {
                return file(scripts, request.path.substr(std::string_view{"/test/"}.size()));
            }));
            // The page names the relay by its own origin, which the listener of the pages gives it.
            routes.push_back(app.addRoute("/api/", [](const http::RouteRequest& request) {
                const auto host = request.request.getHeaderValue("Host").value_or("");
                return reply("[\"http://" + host + "/relay/mcp\"]", "application/json");
            }));
            routes.push_back(app.addRoute(
                "/relay/",
                [&](const http::RouteRequest& request) {
                    return relay(request, port, token);
                },
                http::RouteOptions{.postBodyLimit = 64 * 1024}));
            app.show("host/index.html");
        }
        // The same simulation in the application: the call of the conversation, then the button of the view.
        const auto measures = bench.last().volts;
        if (measures != std::vector<double>{0.601, 0.602}) {
            std::cerr << "The bench holds " << measures.size() << " measures\n";
            return 1;
        }
        return passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
