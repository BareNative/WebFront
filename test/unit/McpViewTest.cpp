// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: A view built by webfront_mcp_view is one document with everything it names, served as a ui:// resource.
// Thread: bridge-io | Alloc: unrestricted
// LLM: the fixture is test/fixtures/mcp-view; nothing here lists the view, its unit registered it

#include "McpHttpHarness.hpp"
#include <webfront/mcp/Application.hpp>

#include <cstdio>
#include <string>

using namespace webfront::test::mcp;

int main() {
    const auto fail = [](const char* message) {
        std::fprintf(stderr, "%s\n", message);
        return 1;
    };
    const auto& views = webfront::mcp::detail::registeredViews();
    if (views.size() != 1 || views.front().name != "measure")
        return fail("the view did not register");
    const auto& html     = views.front().html;
    const auto  contains = [&](std::string_view part) {
        return html.find(part) != std::string::npos;
    };
    if (contains("assets/") || contains("src=\"assets") || contains("<link rel=\"stylesheet\""))
        return fail("the view still names a file");
    if (!contains("<style>body { background: url(\"data:image/svg+xml;base64,PHN2Zy") || !contains("<img src=\"data:image/svg+xml;base64,"))
        return fail("the style sheet or the images are not in the document");
    if (!contains("view ready; é") || !contains("\"<\\/script>\""))
        return fail("the script is not in the document as written");
    if (views.front().resourceDomains != std::vector<std::string>{"https://cdn.example.com"} || !views.front().connectDomains.empty())
        return fail("the declared domains are not those of the build");

    webfront::WebFront app{webfront::WebFrontConfig{.port = "0"}};
    const auto         service = webfront::mcp::serve(app, {.name = "bench"});
    const auto         url     = service->url();
    const auto         port    = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
    const auto         token   = service->clientEnvironment().at("WEBFRONT_MCP_TOKEN");
    const auto         session =
        "Mcp-Session-Id: "
        + openSession(
            port,
            token,
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{"extensions":{"io.modelcontextprotocol/ui":{"mimeTypes":["text/html;profile=mcp-app"]}}},"clientInfo":{"name":"viewer","version":"1"}}})")
        + "\r\n";
    const auto read = roundTrip(port,
                                post(port, token, R"({"jsonrpc":"2.0","id":2,"method":"resources/read","params":{"uri":"ui://bench/measure"}})", session));
    if (read.status != 200 || read.body.find("text/html;profile=mcp-app") == std::string::npos
        || read.body.find("\"resourceDomains\":[\"https://cdn.example.com\"]") == std::string::npos)
        return fail("the view is not served as a resource");
    return 0;
}
