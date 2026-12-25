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
//   webtest --direct <copy of test/web/suite, after wf build and DirectSuitePages> <seconds>
// runs the same specs, against the same callbacks, in the main document of a direct view with no socket (ADR-017, #1105).

#include "DirectSuite.hpp"
#include "JasmineFixture.hpp"

using jasmine_fixture::BrowserIntegrationTest;

namespace {

int runDirect([[maybe_unused]] const char* project, [[maybe_unused]] const char* seconds) {
    if constexpr (webfront::frontend::supportsDirectViews<WEBFRONT_TEST_FRONTEND>) {
        BrowserIntegrationTest      test;
        webfront::test::DirectSuite suite{std::chrono::seconds(std::stoi(seconds))};
        auto                        config = webfront::test::directOnly();
        test.configureApplication(config);
        bool passed = false;
        {
            jasmine_fixture::TestWF app{std::filesystem::path(project), std::move(config)};
            suite.configure(app);
            test.configure(app);
            {
                const auto closer = suite.closeWhenDone(app);
                app.show(webfront::test::DirectSuite::page);
            }
            app.shutdown();
            passed = suite.conclude(std::cout);
        }
        return test.finishDirect(passed);
    } else {
        std::cerr << "This frontend has no direct view\n";
        return 77;
    }
}

}  // namespace

int main(int argc, char** argv) {
    log::setLogLevel(log::Warn);
    const auto consoleSink = log::addSinks(log::clogSink);

    if (argc == 4 && std::string_view(argv[1]) == "--direct") {
        int status = 1;
        try {
            status = runDirect(argv[2], argv[3]);
        } catch (const std::exception& error) {
            std::cerr << "webtest --direct: " << error.what() << '\n';
        }
        log::removeSinks(consoleSink);
        return status;
    }

    BrowserIntegrationTest test;
    const int              result = webfront::testdriver::main<WEBFRONT_TEST_FRONTEND>(argc, argv, "webtest", test);
    log::removeSinks(consoleSink);
    return result;
}
