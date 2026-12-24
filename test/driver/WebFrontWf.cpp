// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-23
//
// WebFront — tests/driver
// Role: Entry point of webfront-wf, the non-interactive wf driver of the tests and of the projects that embed their interface.
// Thread: ui-loop | Alloc: unrestricted
// LLM: behavior lives in WfDriver.hpp; built by test/web, or alone by cmake/WebFrontEmbedProject.cmake

// webfront-wf: runs one wf command of the browser developer environment, or several in turn, without interaction and exits
// with the status of the last one it ran.
//
//   webfront-wf --project <dir> [--environment <archive> --integrity <sha512-...>] [--registry-dir <dir>]
//               [--manifest-dir <dir>]
//               [--report <file>] [--inputs <file>] [--output-dir <dir>] [--timeout <seconds>] [--] <wf command> [arguments...]
//               [--then <wf command> [arguments...]]...
//
// The environment defaults to the provisioned bootstrap archive (cmake/WebFrontBootstrap.cmake); the project is the
// directory wf reads and writes. For a build (cmake/WebFrontEmbedProject.cmake), --inputs writes the paths of the project the
// commands read, one per line, and --output-dir receives the files they generate instead of the project, whose cache
// (.webfront/) stays where it is. Exit status: the command's own status; 64 usage; 70 bootstrap failure (archive missing,
// wrong integrity, incompatible protocol or API); 71 time limit of the driver; 72 the browser closed without a result; 73 the
// window did not close when asked.

#include "WfDriver.hpp"

#ifndef WEBFRONT_DRIVER_FRONTEND
    #error "WEBFRONT_DRIVER_FRONTEND must name the browser frontend"
#endif

int main(int argc, char** argv) {
    return webfront::testdriver::main<WEBFRONT_DRIVER_FRONTEND>(argc, argv, "webfront-wf");
}
