// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The set-up, the end and the verdict of the Jasmine specs.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a part of the class of JasmineFixture.hpp, apart to bound the memory of the compiler

#include "JasmineFixture.hpp"

namespace jasmine_fixture {

void BrowserIntegrationTest::configureApplication(WebFrontConfig& config) {
    config.contentPolicy.allowMissingOrigin = false;
    config.allowPtyPages                    = true;
#ifdef WEBFRONT_TEST_TLS_FIXTURE
    const filesystem::path fixture(WEBFRONT_TEST_TLS_FIXTURE);
    config.tlsCredentials      = make_shared<tls::Credentials>(fixture / "cert.pem", fixture / "key.pem");
    config.remoteFileTransport = RemoteFileTransport::httpsByDeployment;
#endif
}

void BrowserIntegrationTest::configure(TestWF& app) {
    log::info("Starting automated Jasmine browser integration test");
    webFront = &app;
    app.cppFunction("expectedProtocol", [] {
        return networking::secureTransport<TestNet> ? "https:"s : "http:"s;
    });
    rejectedWebSocket.emplace();
    registerCallbacks();
    registerPtyPage(app,
                    {
#ifdef _WIN32
                        .argv = {"cmd.exe", "/d", "/q"},
#else
                        .argv = {"sh", "-i"},
#endif
                        .directory   = {},
                        .environment = {{"WF_PTY_MARKER", "WEBFRONT_PTY_OK"}},
                        .size        = {}
    });
    registerBitsetCallbacks();
    registerListCallbacks();
    registerWatchCallbacks();
    lifeReactSubscription = demo::installLifeReact(app);
    registerHostLoop(app);
    registerMediaRoute(app);
    registerReadRoute(app);
    registerSpaces(app);
    streamRoute = app.addRoute("/webfront/services/test-stream/", [](const http::RouteRequest& request) {
        if (request.query.find("fail=1") != std::string_view::npos)
            throw std::runtime_error("route failure requested by the spec");
        std::uint64_t size = 0;
        if (const auto at = request.query.find("size="); at != std::string_view::npos)
            size = std::stoull(std::string(request.query.substr(at + 5)));
        http::RouteReply reply;
        reply.headers.emplace_back("Content-Type", "application/octet-stream");
        reply.headers.emplace_back("Cache-Control", "no-store");
        reply.contentLength = size;
        reply.body          = [size, produced = std::uint64_t{0}](std::span<char> out) mutable {
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(out.size(), size - produced));
            for (std::size_t index = 0; index < count; ++index)
                out[index] = static_cast<char>((((produced + index) * 7) + 3) % 251);
            produced += count;
            return count;
        };
        return reply;
    });
}

void BrowserIntegrationTest::registerSpaces(TestWF& app) {
    app.spaces("/s/", [this, &app](std::string_view segment) -> std::optional<http::RouteReply> {
        if (segment != "alpha" && segment != "beta")
            return http::textReply(http::Response::notFound, "Unknown session\n");
        auto space = std::make_unique<TestWF::Space>(app, "/s/", segment);
        space->cppFunction("spaceName", [name = std::string(segment)] {
            return name;
        });
        // The path of the page's bridge within its space (#672): "/sub/" for a page of /s/alpha/sub/.
        space->cppFunction("bridgePath", [](TestWF::UI ui) {
            return ui.path();
        });
        spaces.emplace(segment, std::move(space));
        return std::nullopt;
    });
}

int BrowserIntegrationTest::finish(int status) {
    joinHostLoop();
    joinBitsetFutureChecks();
    if (status != 0) {
        log::error("wf test did not pass (status {})", status);
        return status;
    }
    if (!shutdownDocument || shutdownDocument->valid() || shutdownNode.valid()) {
        log::error("DOM handles remained valid after application shutdown");
        return 1;
    }
    for (auto& [id, store] : reactStores) {
        if (store.valid())
            return 1;
        try {
            store.set({0, "after shutdown"});
            return 1;
        } catch (const std::runtime_error&) { }
    }
    try {
        shutdownDocument->text("after shutdown");
        return 1;
    } catch (const std::runtime_error&) { }
    return result();
}

void BrowserIntegrationTest::browserReady() {
    state.browserReady = true;
    webFront->spawn(checkSenderResults(requireUI()));
    startBitsetFutureChecks(requireUI());
    webFront->spawn(checkBitsetResults(requireUI()));
    webFront->spawn(checkLists(requireUI()));
    webFront->spawn(checkContainers(requireUI()));
    webFront->spawn(checkErrorCodes(requireUI()));
    cancelledTask = requireUI().spawn(awaitCancelledSender(requireUI()));
    requireUI().jsFunction("webfrontTests.receiveFromCpp")(cppToJsToken);
    requireUI().jsFunction("webfrontTests.receiveArraysFromCpp")(cppU8, cppI8, cppU16, cppI16, cppU32, cppI32, cppU64, cppI64, cppFloat, cppDouble);
    cppResult = requireUI().template jsFunction<string>("webfrontTests.returnToCpp")("from-cpp");
}

bool BrowserIntegrationTest::cppResultMatches() {
    if (!cppResult.valid())
        return false;
    try {
        if (cppResult.wait_for(cppResultWaitTimeout) != future_status::ready) {
            log::error("C++ result call timed out after {} seconds", cppResultWaitTimeout.count());
            return false;
        }
        return cppResult.get() == "js-result:from-cpp";
    } catch (const exception& error) {
        log::error("C++ result call failed: {}", error.what());
        return false;
    }
}

void BrowserIntegrationTest::specsFinished() {
    state.hostLoopStoppedByPage = state.hostLoopEnded.load();
    joinHostLoop();
    shutdownDocument.emplace(connectedUI->document());
    shutdownNode            = shutdownDocument->text("pending at shutdown");
    state.cppResultObserved = cppResultMatches();
    state.specsFinished     = true;
}

TestWF::UI& BrowserIntegrationTest::requireUI() {
    if (!connectedUI)
        throw runtime_error("Browser callback received without a connected UI");
    return *connectedUI;
}

int BrowserIntegrationTest::result() const {
    if (!state.specsFinished) {
        log::error("The specs did not report the end of the run");
        return 1;
    }
    if (!(state.domDocumentObserved && state.domAwaitObserved && state.domBatchSent && state.domRejectionObserved && state.domEventsObserved
          && state.formsObserved && state.browserReady && state.subscriberNotified && state.hostLoopStoppedByPage && browserCallsObserved()
          && cppCallsObserved() && rejectedWebSocket->rejectedRequests() >= 2)) {
        log::error("The specs passed but one of the bridge-direction checks failed");
        return 1;
    }

    log::info("Automated Jasmine browser integration test passed");
    return 0;
}

}  // namespace jasmine_fixture
