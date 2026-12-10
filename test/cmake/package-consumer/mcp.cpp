// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-10
//
// WebFront — test/cmake
// Role: A consumer of the installed package serving one tool and its MCP Apps view (CheckInstalledPackage, packages CI).
// Thread: ui-loop | Alloc: unrestricted
// LLM: run at the end of its own build; it must exit by itself

#include <webfront/mcp/Application.hpp>

#include <string>

int main() {
    webfront::WebFront app{{.port = "0"}};
    app.mcpTool("ping",
                [](const webfront::mcp::Call&) {
                    return std::string{"pong"};
                },
                {.model = true, .app = true, .readOnly = true, .view = "ping", .description = "Answer pong"});
    // Fails, with the exception, when the view the tool names is not registered or cannot be served.
    const auto service = webfront::mcp::serve(app, {.name = "consumer"});
    return service->url().empty() ? 1 : 0;
}
