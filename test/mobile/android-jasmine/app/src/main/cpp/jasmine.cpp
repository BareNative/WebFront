// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — tests/mobile
// Role: An Android application whose page runs the shared Jasmine specs of test/web over a direct view, against the same C++ callbacks (#1079).
// Thread: ui-loop | Alloc: unrestricted
// LLM: runs on the emulator (RunAndroidJasmine.sh); the counterpart of UIKitJasmine.cpp and of `webtest --direct`

#include "DirectSuite.hpp"
#include "JasmineFixture.hpp"
#include <webfront/frontend/AndroidWebView.hpp>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <jni.h>

namespace {

using jasmine_fixture::BrowserIntegrationTest;
using jasmine_fixture::TestWF;

// They live as long as the process, which the script ends once it has read the verdict.
std::unique_ptr<BrowserIntegrationTest>      test;
std::unique_ptr<webfront::test::DirectSuite> suite;
std::unique_ptr<TestWF>                      application;
std::jthread                                 conclusion;
std::filesystem::path                        files;

/// Writes the report then, last and in a second file, the status that the script waits for.
void finish(int status, const std::string& error = {}) {
    if (!error.empty())
        std::ofstream(files / "jasmine.txt") << error << '\n';
    std::ofstream(files / "jasmine.partial") << status << '\n';
    std::filesystem::rename(files / "jasmine.partial", files / "jasmine.status");
}

void conclude() {
    bool passed = false;
    {
        std::ofstream report(files / "jasmine.txt");
        passed = suite->conclude(report);
        if (passed && test->finishDirect(passed) != 0) {
            report << "The specs passed but C++ did not observe every call they make\n";
            passed = false;
        }
    }
    finish(passed ? 0 : 1);
}

void start(JNIEnv* env, jobject view) {
    setenv("TMPDIR", files.c_str(), 1);  // an application has no /tmp
    test        = std::make_unique<BrowserIntegrationTest>();
    suite       = std::make_unique<webfront::test::DirectSuite>(std::chrono::seconds(WEBFRONT_TEST_SECONDS));
    auto config = webfront::test::directOnly();
    test->configureApplication(config);
    config.documentRoot = files / "suite";
    application         = std::make_unique<TestWF>(std::move(config));
    suite->configure(*application);
    test->configure(*application);
    webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);
    application->show(webfront::test::DirectSuite::page);  // the system owns the loop: it returns
    conclusion = std::jthread([](std::stop_token stop) {
        if (suite->wait(stop))
            conclude();
    });
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_org_webfront_jasmine_JasmineActivity_headersVersion(JNIEnv* env, jclass) {
    return env->NewStringUTF(std::string(webfront::version).c_str());
}

JNIEXPORT void JNICALL Java_org_webfront_jasmine_JasmineActivity_start(JNIEnv* env, jclass, jobject view, jstring directory) {
    const char* text = env->GetStringUTFChars(directory, nullptr);
    files            = std::filesystem::canonical(text);  // the pages are refused under a root that is not its own real path (DeveloperPaths.hpp)
    env->ReleaseStringUTFChars(directory, text);
    try {
        start(env, view);
    } catch (const std::exception& error) {
        finish(1, error.what());
    }
}

}  // extern "C"
