// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — examples
// Role: An agent's script that loops over the tools of the application, and the window that shows each call it makes (docs/APPLICATION_MCP.md).
// Thread: ui-loop | Alloc: unrestricted
// LLM: the token is never printed; the path of the private client configuration is. `--direct` leaves the script tools out, for the baseline of
// docs/CODE_MODE_BASELINE.md

#include "../PortOption.hpp"
#include "Fixture.hpp"
#include <webfront/mcp/CodeTools.hpp>

#include <algorithm>
#include <iostream>
#include <memory>
#include <mutex>
#include <string_view>

using App =
    webfront::BasicWF<webfront::NetProvider, webfront::fs::DefaultFS, webfront::http::DefaultBuffersPolicy, webfront::frontend::NativeOrBrowserFrontend>;

// LCOV_EXCL_START - interactive example; the tools and the script are replayed by CodeModeReplay.
int main(int argc, char** argv) {
    if (!webfront::demo::applyPortOption(argc, argv))
        return 1;
    // Without the script tools: the same catalogue for a client that calls each tool itself (the baseline of a comparison).
    const bool      direct = std::any_of(argv + 1, argv + argc, [](const char* argument) {
        return std::string_view(argument) == "--direct";
    });
    App             app;
    mcp_code::Bench bench;
    bench.declare(app);
    std::shared_ptr<webfront::mcp::code::CodeTools<App>> code;
    if (!direct)
        code = webfront::mcp::code::CodeTools<App>::enable(app);
    // Each call a script makes is shown in the window as it happens, with the number of the script that made it.
    const auto service = webfront::mcp::serve(
        app,
        {.name         = "bench",
         .instructions = direct ? "A simulated bench."
                                : "A simulated bench. Call code_api for the declarations of its tools, then write one script with code_read or code_run "
                                  "instead of one call per measure.",
         .onCall =
             [&app](const webfront::mcp::CallReport& report) {
                 const auto line = (report.nested ? "script " + std::to_string(report.execution) + ": " : std::string{"direct: "}) + report.tool
                                   + (report.succeeded ? "" : " failed (" + report.code + ")");
                 app.forEachUI([&](App::UI ui) {
                     ui.addScript(
                         "(function () { let log = document.getElementById('calls'); if (!log) { log = document.createElement('pre'); log.id = 'calls'; "
                         "document.body.appendChild(log); } log.textContent += "
                         + webfront::json::quote(line + "\n") + "; })();");
                 });
             },
         .offerTool = code ? code->offer() : decltype(code->offer()){}});
    if (code)
        code->attach(*service);
    std::cout << "MCP of the application: " << service->url() << "\nClient configuration (private, holds the token): " << service->configuration().string()
              << "\nA script runs only in a window of this application: without one, code_run answers that nothing was executed." << std::endl;
    app.show();
}
// LCOV_EXCL_STOP
