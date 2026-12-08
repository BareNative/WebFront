// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — tests/unit
// Role: Must not compile when a REJECT_ macro is defined: a shared declaration that takes an injected context or is no tool signature.
// Thread: bridge-io | Alloc: unrestricted
// LLM: compiled by the McpExposeRejects CTest cases only

#include <webfront/WebFront.hpp>

void declare(webfront::WebFront& app) {
    const webfront::mcp::expose exposed{.model = true, .description = "A tool"};
#if defined(REJECT_UI)
    app.cppFunction("tool", [](webfront::UI) { }, webfront::callers::anyone, exposed);
#elif defined(REJECT_CALL)
    app.cppFunction("tool", [](const webfront::mcp::Call&) { }, webfront::callers::anyone, exposed);
#elif defined(REJECT_POSITIONAL)
    app.cppFunction("tool", [](int, int) { }, webfront::callers::anyone, exposed);
#elif defined(REJECT_UI_TOOL)
    app.mcpTool("tool", [](webfront::UI) { }, exposed);
#else
    app.cppFunction(
        "tool",
        [] {
            return 1;
        },
        webfront::callers::anyone,
        exposed);
    app.mcpTool(
        "other",
        [](const webfront::mcp::Call& call) {
            return call.tool;
        },
        exposed);
#endif
}
