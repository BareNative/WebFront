// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/mobile
// Role: An iOS application whose page runs the shared Jasmine specs of test/web over a direct view, against the same C++ callbacks (#1131).
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the simulator (RunUIKitJasmine.sh, which puts the built pages in the bundle); the counterpart of `webtest --direct`

#include "../../web/DirectSuite.hpp"
#include "../../web/JasmineFixture.hpp"
#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <unistd.h>

namespace {

using jasmine_fixture::BrowserIntegrationTest;
using jasmine_fixture::TestWF;

// They live as long as the process, which ends by itself once the verdict is written.
std::unique_ptr<BrowserIntegrationTest>      test;
std::unique_ptr<webfront::test::DirectSuite> suite;
std::unique_ptr<TestWF>                      application;
std::jthread                                 conclusion;

/// Writes the report then, last and in a second file, the status that the script waits for.
void finish(int status, const std::string& error = {}) {
    const char*                 set = std::getenv("WEBFRONT_TEST_OUT");
    const std::filesystem::path output(set ? set : "/tmp");
    if (!error.empty())
        std::ofstream(output / "uikit-jasmine.txt") << error << '\n';
    std::ofstream(output / "uikit-jasmine.status") << status << '\n';
    _exit(0);
}

void conclude() {
    const char* set    = std::getenv("WEBFRONT_TEST_OUT");
    bool        passed = false;
    {
        std::ofstream report(std::filesystem::path(set ? set : "/tmp") / "uikit-jasmine.txt");
        passed = suite->conclude(report);
        if (passed && test->finishDirect(passed) != 0) {
            report << "The specs passed but C++ did not observe every call they make\n";
            passed = false;
        }
    }
    finish(passed ? 0 : 1);
}

void start(void* viewController) {
    namespace objc    = webfront::frontend::detail::objc;
    const auto bundle = std::filesystem::path(objc::utf8(objc::send(objc::send(objc::type("NSBundle"), "mainBundle"), "resourcePath")));

    webfront::log::setLogLevel(webfront::log::Warn);
    [[maybe_unused]] static const auto console = webfront::log::addSinks(webfront::log::clogSink);

    test        = std::make_unique<BrowserIntegrationTest>();
    suite       = std::make_unique<webfront::test::DirectSuite>(std::chrono::seconds(WEBFRONT_TEST_SECONDS));
    auto config = webfront::test::directOnly();
    test->configureApplication(config);
    config.documentRoot = bundle / "suite";
    application         = std::make_unique<TestWF>(std::move(config));
    suite->configure(*application);
    test->configure(*application);
    webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
    application->show(webfront::test::DirectSuite::page);  // the system owns the loop: it returns
    conclusion = std::jthread([](std::stop_token stop) {
        if (suite->wait(stop))
            conclude();
    });
}

}  // namespace

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        try {
            start(viewController);
        } catch (const std::exception& error) {
            finish(1, error.what());
        }
    });
}
