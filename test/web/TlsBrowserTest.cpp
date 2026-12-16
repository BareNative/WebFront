// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-16
//
// WebFront — tests/web
// Role: webtest_tls: the browser specs whose result depends on the transport, served over HTTPS and WSS (ADR-024).
// Thread: ui-loop | Alloc: unrestricted
// LLM: real-browser test; the specs are suite/specs/tls-specs.mjs, keep a callback here for each call they make

// The specs that do not depend on the transport run once, in webtest. Usage is that of webfront-wf (test/driver/WfDriver.hpp),
// with --manifest-dir tls so that `wf test` runs tls-specs.mjs on a copy of test/web/suite after `wf install`.

#include "../driver/WfDriver.hpp"
#include "RouteFixtures.hpp"

#include <webfront/tls/Server.hpp>
#include <webfront/tooling/Logger.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef WEBFRONT_TEST_FRONTEND
    #define WEBFRONT_TEST_FRONTEND webfront::frontend::CEFFrontend
#endif

using namespace std;
using namespace webfront;

namespace {

using TlsApp = DeveloperAppWithNetwork<tls::Server, testdriver::DriverFrontend<WEBFRONT_TEST_FRONTEND>, testdriver::DriverFS,
                                       jasmine_fixture::TestPages>;

class TlsBrowserTest {
public:
    using Pages       = jasmine_fixture::TestPages;
    using Application = TlsApp;

    void configureApplication(WebFrontConfig& config) {
        const filesystem::path fixture(WEBFRONT_TEST_TLS_FIXTURE);
        config.contentPolicy.allowMissingOrigin = false;
        config.tlsCredentials                   = make_shared<tls::Credentials>(fixture / "cert.pem", fixture / "key.pem");
        config.remoteFileTransport              = RemoteFileTransport::httpsByDeployment;
    }

    void configure(TlsApp& app) {
        webFront    = &app;
        streamRoute = jasmine_fixture::addStreamRoute(app);
        readRoute   = jasmine_fixture::addReadFixtureRoute(app);
        app.cppFunction("readUrl", [this](TlsApp::UI ui, const string& name) {
            return ui.grantRead(readRoute, name);
        });
        app.cppFunction<string, string>("returnFromCpp", [](const string& value) {
            return "cpp-result:" + value;
        });
        app.cppFunction<string, string>("echoString", [](const string& value) {
            return value;
        });
        app.cppFunction<string, size_t>("longStringFromCpp", [](size_t size) {
            return string(size, 'x');
        });
        app.cppFunction("bytesEcho", [](const vector<uint8_t>& bytes) {
            return bytes;
        });
        // Two frames written back to back, then one from a thread that is not the server's: the TLS write queue.
        app.cppFunction("callBackCaller", [](TlsApp::UI caller, const string& token) {
            caller.jsFunction("tlsTests.receiveFromCaller")(token);
            return "cpp-result:" + token;
        });
        app.cppFunction("broadcastFromThread", [this](const string& token) {
            auto   onState = webFront->broadcast("tlsTests.receiveBroadcast", {.maxPendingWrites = 1});
            thread caller([&] {
                onState(token);
            });
            caller.join();
        });
        app.cppFunction("browserReady", [this](TlsApp::UI ui) {
            cppResult = ui.jsFunction<string>("tlsTests.returnToCpp")("from-cpp");
        });
        app.cppFunction("specsFinished", [this] {
            cppResultObserved = cppResultMatches();
            specsFinished     = true;
        });
    }

    int finish(int status) {
        if (status != 0) {
            log::error("wf test did not pass (status {})", status);
            return status;
        }
        if (!specsFinished || !cppResultObserved) {
            log::error("The HTTPS specs did not report their end, or C++ did not receive the result of the page");
            return 1;
        }
        return 0;
    }

private:
    bool cppResultMatches() {
        if (!cppResult.valid() || cppResult.wait_for(chrono::seconds{10}) != future_status::ready)
            return false;
        try {
            return cppResult.get() == "js-result:from-cpp";
        } catch (const exception& error) {
            log::error("C++ result call failed: {}", error.what());
            return false;
        }
    }

    TlsApp*                        webFront{};
    atomic<bool>                   specsFinished{false};
    atomic<bool>                   cppResultObserved{false};
    future<string>                 cppResult;
    http::RouteTable::Registration streamRoute;
    ReadRoute                      readRoute;
};

}  // namespace

int main(int argc, char** argv) {
    log::setLogLevel(log::Warn);
    const auto consoleSink = log::addSinks(log::clogSink);
    // CEF reads its switches from the process command line. Pass only wf options to the driver.
    vector<char*> driverArgs{argv[0]};
    for (int i = 1; i < argc; ++i) {
        const string_view option(argv[i]);
        if (!option.starts_with("--ignore-certificate-errors-spki-list=") && !option.starts_with("--user-data-dir=") && option != "--disable-frame-rate-limit")
            driverArgs.push_back(argv[i]);
    }
    TlsBrowserTest test;
    const int      result = testdriver::main<WEBFRONT_TEST_FRONTEND>(static_cast<int>(driverArgs.size()), driverArgs.data(), "webtest_tls", test);
    log::removeSinks(consoleSink);
    return result;
}
