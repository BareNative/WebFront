// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2023-05-12
//
// WebFront — tests/web
// Role: The C++ callbacks of the Jasmine browser integration specs (webtest): bridge types, errors, lists and limits.
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test; the process status is that of wf test, or 1 if a call was not observed

// The browser integration test: the specs of test/web/suite run under `wf test` in the developer environment of an
// application that registers the C++ callbacks they call. Usage is that of webfront-wf (test/driver/WfDriver.hpp), e.g.
//   webtest --project <copy of test/web/suite, after wf install> --registry-dir <registry> -- test --timeout 120
// The status is that of `wf test`, and 1 when the specs passed but C++ did not observe every call they make.

#include "JasmineFixture.hpp"

using jasmine_fixture::BrowserIntegrationTest;

int main(int argc, char** argv) {
    log::setLogLevel(log::Warn);
    const auto consoleSink = log::addSinks(log::clogSink);

#ifdef WEBFRONT_TEST_TLS_FIXTURE
    // CEF reads its switches from the process command line. Pass only wf options to the driver.
    vector<char*> driverArgs{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const string_view option(argv[i]);
        if (!option.starts_with("--ignore-certificate-errors-spki-list=") && !option.starts_with("--user-data-dir=") && option != "--disable-frame-rate-limit")
            driverArgs.push_back(argv[i]);
    }
    argc = static_cast<int>(driverArgs.size());
    argv = driverArgs.data();
#endif
    BrowserIntegrationTest test;
    const int              result = webfront::testdriver::main<WEBFRONT_TEST_FRONTEND>(argc, argv, "webtest", test);
    log::removeSinks(consoleSink);
    return result;
}
