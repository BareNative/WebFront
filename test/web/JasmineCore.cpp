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
#if !WEBFRONT_TARGET_MOBILE
    config.allowPtyPages = true;
#endif
}

void BrowserIntegrationTest::configure(TestWF& app) {
    log::info("Starting automated Jasmine browser integration test");
    webFront = &app;
#if !WEBFRONT_TARGET_ANDROID  // no socket without android.permission.INTERNET; its specs need a WebSocket, which a direct view never opens
    rejectedWebSocket.emplace();
#endif
    registerCallbacks();
#if !WEBFRONT_TARGET_MOBILE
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
#endif
    registerBitsetCallbacks();
    registerListCallbacks();
    registerWatchCallbacks();
    lifeReactSubscription = demo::installLifeReact(app);
    registerHostLoop(app);
    registerMediaRoute(app);
    registerReadRoute(app);
    registerSpaces(app);
    streamRoute = addStreamRoute(app);
}

void BrowserIntegrationTest::registerSpaces(TestWF& app) {
    app.spaces("/s/", [this, &app](std::string_view segment) -> std::optional<http::RouteReply> {
        if (segment != "alpha" && segment != "beta")
            return http::textReply(http::Response::notFound, "Unknown session\n");
        auto space = std::make_unique<TestWF::Space>(app, "/s/", segment);
        space->cppFunction("spaceName", [name = std::string(segment)] { return name; });
        // The path of the page's bridge within its space (#672): "/sub/" for a page of /s/alpha/sub/.
        space->cppFunction("bridgePath", [](TestWF::UI ui) { return ui.path(); });
        auto lightFunctions = webfront::bridgeFunctions(*space);  // of a unit that includes only Bridge.hpp (#1358)
        if (!registerLightSpace(lightFunctions, "light-" + std::string(segment)))
            throw std::logic_error("a function of the light unit was already registered in this space");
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

int BrowserIntegrationTest::finishDirect(bool passed) {
    joinHostLoop();
    joinBitsetFutureChecks();
    if (!passed)
        return 1;
    if (!(state.specsFinished && state.browserReady && browserCallsObserved() && cppCallsObserved())) {
        log::error("The specs passed but C++ did not observe every call they make over the direct view");
        return 1;
    }
    return 0;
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
