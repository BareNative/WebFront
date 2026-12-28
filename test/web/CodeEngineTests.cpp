// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: code_engine_tests: one program for the cases that run agent scripts in a real view, one command per CTest case (#976).
// Thread: ui-loop | Alloc: unrestricted
// LLM: compiled as one unit with the case files, which instantiate the same application (CMakeLists.txt); keep one process per case

#include "../driver/BrowserStall.hpp"
#include "../driver/TerminationReport.hpp"  // an exception that ends the program is named on standard error, not left as 0xC0000409 (#1067)
#include <webfront/WebFront.hpp>

#include <iostream>
#include <string_view>

int runCodeSandbox(int argc, char** argv);  // CodeSandboxTest.cpp: argv[1] may be --hidden
int runCodeModeReplay();                    // CodeModeReplay.cpp
int runWebProcessLoss();                    // WebProcessLossTest.cpp

int main(int argc, char** argv) {
    if (const auto dumped = webfront::testdriver::dumpRequested(argc, argv))
        return *dumped;
#ifdef WEBFRONT_EMBED_CEF
    // CEF starts this program again for its subprocesses, with its own arguments: they leave here.
    webfront::detail::ensureFrontendInitialized<WEBFRONT_TEST_FRONTEND>();
#endif
    const std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "sandbox") {
        const webfront::testdriver::StallWatch watch{std::chrono::seconds(165)};  // CTest ends the case at 180 s, and says nothing (#1115)
        return runCodeSandbox(argc - 1, argv + 1);
    }
    if (command == "replay")
        return runCodeModeReplay();
    if (command == "process-loss")
        return runWebProcessLoss();
    std::cerr << "usage: code_engine_tests sandbox [--hidden]|replay|process-loss\n";
    return 2;
}
