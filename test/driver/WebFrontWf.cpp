// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-23
//
// WebFront — tests/driver
// Role: Entry point of webfront-wf, the non-interactive wf driver used by the tests.
// Thread: ui-loop | Alloc: unrestricted
// LLM: test driver; behavior lives in WfDriver.hpp

// webfront-wf: runs one wf command of the browser developer environment, or several in turn, without interaction and exits
// with the status of the last one it ran.
//
//   webfront-wf --project <dir> [--environment <archive> --integrity <sha512-...>] [--registry-dir <dir>]
//               [--manifest-dir <dir>]
//               [--report <file>] [--timeout <seconds>] [--] <wf command> [arguments...] [--then <wf command> [arguments...]]...
//
// The environment defaults to the provisioned bootstrap archive (cmake/WebFrontBootstrap.cmake); the project is the
// directory wf reads and writes. Exit status: the command's own status; 64 usage; 70 bootstrap failure (archive missing,
// wrong integrity, incompatible protocol or API); 71 time limit of the driver; 72 the browser closed without a result; 73 the window did not close when asked.

#include "WfDriver.hpp"

#ifndef WEBFRONT_DRIVER_FRONTEND
    #error "WEBFRONT_DRIVER_FRONTEND must name the browser frontend"
#endif

int main(int argc, char** argv) {
    return webfront::testdriver::main<WEBFRONT_DRIVER_FRONTEND>(argc, argv, "webfront-wf");
}
