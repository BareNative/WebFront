// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-09
//
// WebFront — examples
// Role: One measure in the window, in the conversation of an MCP client and in its view (docs/APPLICATION_MCP.md).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the token is never printed; the path of the private client configuration is

#include "../PortOption.hpp"
#include "Bench.hpp"
#include <MeasureUI.hpp>
#include <webfront/mcp/Application.hpp>

#include <iostream>

using App = webfront::BasicWF<webfront::NetProvider, webfront::fs::DocumentRootFirstFSWith<measure_example::MeasureUI>>;

// LCOV_EXCL_START - interactive example; its functions and the document of its view are verified by McpMeasureRecipe; the script of its page is not run by a
// test.
int main(int argc, char** argv) {
    if (!webfront::demo::applyPortOption(argc, argv))
        return 1;
    measure_example::Bench bench;
    App                    app;
    measure_example::declare(app, bench);
    const auto service = webfront::mcp::serve(app, {.name = "measure", .instructions = "A simulated bench: measure a pin, from 0 to 15."});
    std::cout << "MCP of the application: " << service->url() << "\nClient configuration (private, holds the token): " << service->configuration().string()
              << std::endl;
    app.show();
}
// LCOV_EXCL_STOP
