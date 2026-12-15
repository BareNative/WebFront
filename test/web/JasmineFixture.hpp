// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The fixture of webtest: the state, the pages and the class whose members are the C++ callbacks of the Jasmine specs.
// Thread: ui-loop | Alloc: unrestricted
// LLM: members declared here, defined by the Jasmine*.cpp units of webtest so that no unit needs the memory of the whole

#pragma once

#include <webfront/components/forms/Form.hpp>
#include <webfront/PtyPage.hpp>
#include <webfront/system/FileSystem.hpp>
#include <webfront/tooling/Logger.hpp>
#include <webfront/WebFront.hpp>

#ifdef WEBFRONT_TEST_TLS_FIXTURE
    #include <webfront/tls/Server.hpp>
#endif

#include "../../examples/host-loop/HostLoopUI.hpp"
#include "../../examples/life/react/LifeReact.hpp"
#include "../driver/WfDriver.hpp"
#include "../unit/BridgeLightPage.hpp"
#include "../unit/BridgeStructsFixture.hpp"
#include "../unit/FormsSettings.hpp"
#include "McpViewFixture.hpp"
#include "RejectedWebSocketServer.hpp"
#include "RestartableServer.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <variant>
#include <vector>

using namespace std;
using namespace webfront;

namespace jasmine_fixture {

constexpr string_view cppToJsToken{"cpp-to-js-token"};
constexpr string_view jsToCppToken{"js-to-cpp-token"};

/// A string wrapped in `Levels` one-field tuples: the deepest list element the bridge accepts has 32 of them.
template <int Levels>
struct Nested {
    using type = tuple<typename Nested<Levels - 1>::type>;
};
template <>
struct Nested<0> {
    using type = string;
};

struct TestState {
    atomic<bool> browserReady{false};
    atomic<bool> domDocumentObserved{false};
    atomic<bool> domAwaitObserved{false};
    atomic<bool> domBatchSent{false};
    atomic<bool> domRejectionObserved{false};
    atomic<bool> domEventsObserved{false};
    atomic<bool> formsObserved{false};
    atomic<bool> jsToCppObserved{false};
    atomic<bool> jsExtendedFrameObserved{false};
    atomic<bool> jsArraysObserved{false};
    atomic<bool> jsTupleObserved{false};
    atomic<bool> cppResultObserved{false};
    atomic<bool> senderResultsObserved{false};
    atomic<bool> senderCancellationObserved{false};
    atomic<bool> specsFinished{false};
    atomic<bool> hostLoopEnded{false};
    atomic<bool> hostLoopStoppedByPage{false};
    atomic<bool> subscriberNotified{false};
};

// The pages the specs fetch or embed (origin probes, a path containing a plus), served from the project directory.
class TestPages {
public:
    explicit TestPages(const filesystem::path& project) : root(project / "pages") { }

    optional<fs::File> open(filesystem::path file) const {
        if (file.relative_path() == "embedded-fallback.html")
            return fs::IndexFS::open("index.html");
        if (file.relative_path().parent_path() == "nested-fallback")
            return fs::IndexFS::open(file.filename());
        try {
            const auto path = developer::projectPath(root, file.relative_path().generic_string());
            ifstream   stream(path, ios::binary);
            if (stream && filesystem::is_regular_file(path))
                return fs::File{std::move(stream)};
        } catch (const exception&) { }
        return {};
    }

private:
    filesystem::path root;
};

// CMake chooses an embedded frontend; the same specs run under CEF/Xvfb, WebKitGTK, WebView2 and WKWebView.
#ifndef WEBFRONT_TEST_FRONTEND
    #define WEBFRONT_TEST_FRONTEND webfront::frontend::CEFFrontend
#endif
#ifdef WEBFRONT_TEST_TLS_FIXTURE
using TestNet = webfront::tls::Server;
#else
using TestNet = NetProvider;
#endif
using TestWF = DeveloperAppWithNetwork<TestNet, testdriver::DriverFrontend<WEBFRONT_TEST_FRONTEND>, testdriver::DriverFS, TestPages>;

class BrowserIntegrationTest {
public:
    using Pages       = TestPages;
    using Application = TestWF;

    ~BrowserIntegrationTest() {
        joinHostLoop();
        joinBitsetFutureChecks();
        error_code ignored;
        if (!mediaFile.empty())
            filesystem::remove(mediaFile, ignored);
    }

    void configureApplication(WebFrontConfig& config);

    /// Registers the callbacks of the specs before the page opens; the rejecting WebSocket server starts after the CEF
    /// subprocesses have dispatched (driver main), in the browser process.
    void configure(TestWF& app);

    /// The spaces of spaces-specs.mjs (#671): a page loaded under /s/<name>/ reaches the function of its own space only, and
    /// reads the path its bridge connected from (#672).
    void registerSpaces(TestWF& app);

    /// The status of `wf test` (the specs), unless the specs passed and C++ did not observe every call they make.
    int finish(int status);

private:
    TestWF*                           webFront{};
    atomic<bool>                      echoHeld{false};  // heldEcho answers once releaseHeldEcho cleared it
    atomic<int>                       abandonedCalls{0};
    optional<RejectedWebSocketServer> rejectedWebSocket;
    webfront::test::RestartableServer restartable;
    optional<TaskHandle>              cancelledTask;
    TestState                         state;
    mcp_view_fixture::Fixture<TestWF> mcpViews;
    // The spaces of spaces-specs.mjs, created by the resolver on the server context; destroyed after the application.
    std::map<std::string, std::unique_ptr<TestWF::Space>, std::less<>> spaces;
    // Accessed only by callbacks on the server context. finish() runs after WfDriver joins app.shutdown().
    std::map<std::uint32_t, std::string> domRejections;
    std::array<std::uint32_t, 6>         domEventCounts{};
    std::map<WebLinkId, dom::Node>       documentTexts, documentInputs, accessibilitySections;
    std::map<WebLinkId, TaskHandle>      documentReads;
    // What inspector-specs.mjs watches (#682). The handles are declared last: destroyed before what their sources read.
    struct WatchedFixture {
        vector<string> rows;
        string         text;
        inspect::Watch rowsWatch, textWatch;
    } watched;
    // The forms of #383 built for each browser, with the object their events write.
    struct FormsFixture {
        std::shared_ptr<forms_fixture::Settings>  object;
        forms::Form<forms_fixture::Settings>      form;
        forms::Inspector<forms_fixture::Settings> inspector;
    };
    std::map<WebLinkId, FormsFixture>                                                     formsFixtures;
    std::map<WebLinkId, bool>                                                             documentCancelled;
    std::map<WebLinkId, TaskHandle>                                                       documentAwaits;
    std::map<WebLinkId, bool>                                                             awaitCancelled;
    optional<dom::Document<TestWF::UI>>                                                   shutdownDocument;
    dom::Node                                                                             shutdownNode;
    optional<TestWF::UI>                                                                  connectedUI;
    UISubscription                                                                        uiSubscription;
    UISubscription                                                                        lifeReactSubscription;
    http::RouteTable::Registration                                                        streamRoute, mediaRoute;
    ReadRoute                                                                             readRoute;
    filesystem::path                                                                      mediaFile;
    mutex                                                                                 mediaMutex;
    vector<string>                                                                        mediaRanges;
    std::map<WebLinkId, react::Store<TestWF::UI, std::tuple<std::uint32_t, std::string>>> reactStores;
    UISubscription                                                                        closedDomSubscription;
    std::map<WebLinkId, bool>                                                             closedDocumentRejected;
    future<string>                                                                        cppResult;
    jthread                                                                               bitsetFutureThread;
    static constexpr chrono::seconds                                                      cppResultWaitTimeout{10};

    // The host of examples/host-loop, with its loop on a thread of this program as the example runs it beside a native
    // window. The page of the example is added on request of its specs, which also stop the loop from its button.
    boing::Host hostLoop{
        {boing::Engine::cpu, false, false, 0},
        2
    };
    jthread hostLoopThread;

    void registerHostLoop(TestWF& app);

    /// No call of the loop into WebFront may still run when the application shuts down.
    void joinHostLoop() {
        hostLoop.stop();
        if (hostLoopThread.joinable())
            hostLoopThread.join();
    }

    void joinBitsetFutureChecks() {
        if (bitsetFutureThread.joinable())
            bitsetFutureThread.join();
    }

    const array<uint8_t, 2>  cppU8{0, 255};
    const array<int8_t, 2>   cppI8{-128, 127};
    const array<uint16_t, 2> cppU16{0, 65535};
    const array<int16_t, 2>  cppI16{-32768, 32767};
    const array<uint32_t, 2> cppU32{0, 0xffffffffu};
    const array<int32_t, 2>  cppI32{numeric_limits<int32_t>::min(), numeric_limits<int32_t>::max()};
    const array<uint64_t, 2> cppU64{0, numeric_limits<uint64_t>::max()};
    const array<int64_t, 2>  cppI64{numeric_limits<int64_t>::min(), numeric_limits<int64_t>::max()};
    const array<float, 2>    cppFloat{-1.5F, 42.25F};
    const array<double, 2>   cppDouble{-1.5, 42.25};

    static void expectBitsetReady(future<bitset<9>>& value, string_view context) {
        if (value.wait_for(cppResultWaitTimeout) != future_status::ready)
            throw logic_error(string(context) + " timed out");
    }

    static void expectBitset(future<bitset<9>>& value, const bitset<9>& expected) {
        expectBitsetReady(value, "Bitset future");
        if (value.get() != expected)
            throw logic_error("Bitset future returned incorrect bits");
    }

    static void expectRejected(future<bitset<9>>& value, int kind);

    using BitsetFutures = array<future<bitset<9>>, 4>;

    void startBitsetFutureChecks(TestWF::UI ui);

    void checkBitsetFutures(TestWF::UI ui, BitsetFutures values);

    Task reportBitsetFutureChecks(TestWF::UI ui, bool passed);

    Task checkBitsetResults(TestWF::UI ui);

    Task checkSenderResults(TestWF::UI ui);

    struct CancellationNotice {
        TestWF::UI    ui;
        atomic<bool>& observed;
        bool          cancelled{true};
        ~CancellationNotice() {
            if (!cancelled)
                return;
            observed = true;
            ui.jsFunction("webfrontTests.senderWasCancelled")();
        }
    };

    Task awaitCancelledSender(TestWF::UI ui);

    using Record = tuple<string, double, bool, vector<uint8_t>>;

    /// Answers once `holding` is false; after thirty seconds at most, so that a failed spec does not keep the call for ever.
    static ResultTask<string> heldEcho(TestWF* app, string value, atomic<bool>* holding);
    /// Never answers by itself (thirty seconds at most): `ended` counts the tasks destroyed, so that a spec sees that
    /// abandoning the call stopped it.
    static ResultTask<string> abandonable(TestWF* app, atomic<int>* ended);
    /// The code `co_await` fails with when the page's function never answers within the delay of the call.
    static ResultTask<string> unansweredByBrowser(TestWF::UI ui);
    /// The numbers from 0 to `count` - 1, then a failure when `failure` is not empty.
    static Stream<uint32_t> countingStream(uint32_t count, string failure);
    /// Numbers without end (thirty seconds at most): `ended` counts the producers destroyed.
    static Stream<uint32_t>   endlessStream(TestWF* app, atomic<int>* ended);
    static ResultTask<string> deferredEcho(TestWF* app, string value, int delayMs);
    static ResultTask<string> deferredFailure(TestWF* app, string reason);

    /// The watches that inspector-specs.mjs reads (#682). They are declared by a call of the specs, once bootstrap has
    /// enabled the inspectors; their objects are touched by the server thread only, as the callbacks are.
    void registerWatchCallbacks();

    void registerListCallbacks();

    using Series = map<string, vector<optional<double>>>;
    using Choice = variant<monostate, double, string>;

    /// The containers of the standard library in both directions (#757): each callback gives back what it received.
    void registerContainerCallbacks();

    /// C++ -> JavaScript: a map of lists of optional numbers and a set as arguments and as results of the browser's callback.
    Task checkContainers(TestWF::UI ui);

    /// "<code>|<message>" of the BridgeError that the browser function `name` raises, called with `argument` if any, or
    /// "resolved". Literals, not strings: no temporary may live in a co_await expression (GCC coroutine ICE).
    static ResultTask<string> rejectionOf(TestWF::UI ui, const char* name, const char* argument = nullptr);

    /// C++ -> JavaScript: the code of a rejection of the browser reaches C++, and an application cannot forge a reserved one.
    Task checkErrorCodes(TestWF::UI ui);

    /// C++ -> JavaScript: a list of strings and a list of records as arguments and as the result of the browser's callback.
    Task checkLists(TestWF::UI ui);

    void registerBitsetCallbacks();

    struct DocumentReadNotice {
        bool& cancelled;
        bool  pending{true};
        ~DocumentReadNotice() {
            if (pending)
                cancelled = true;
        }
    };
    Task readDocument(TestWF::UI ui);

    // Each awaited keydown completes one wait; the third ends only by cancellation, which must remove its listener.
    Task awaitDocument(TestWF::UI ui);

    /// A 20 second video without audio, served by ranges (#455); playback needs no runner audio device.
    void registerMediaRoute(TestWF& app);

    /// Read grants bound to the browser client (#469): hostile active content is served by a bound route.
    void registerReadRoute(TestWF& app);

    void registerCallbacks();

    /// The JS side echoes back the very arrays browserReady() sent it, so the cpp* members double as the
    /// expected values and there is a single place to edit when the fixtures change.
    template <typename T, size_t N>
    static bool matches(const vector<T>& actual, const array<T, N>& expected) {
        return equal(actual.begin(), actual.end(), expected.begin(), expected.end());
    }

    /// Compares two same-arity tuples of references element-wise.
    template <typename Actual, typename Expected>
    static bool matchesAll(const Actual& actual, const Expected& expected) {
        static_assert(tuple_size_v<Actual> == tuple_size_v<Expected>, "Echoed arrays and fixtures must correspond");
        return [&]<size_t... I>(index_sequence<I...>) {
            return (matches(get<I>(actual), get<I>(expected)) && ...);
        }(make_index_sequence<tuple_size_v<Actual>>{});
    }

    /// Arity follows the bridge signature under test: ten typed arrays as ten top-level parameters.
    template <typename... Arrays>
    void recordArraysFromJs(const Arrays&... arrays) {
        state.jsArraysObserved = matchesAll(tie(arrays...), tie(cppU8, cppI8, cppU16, cppI16, cppU32, cppI32, cppU64, cppI64, cppFloat, cppDouble));
    }

    void browserReady();

    bool cppResultMatches();

    /// The last spec: everything the specs sent over this connection has been handled.
    void specsFinished();

    bool cppCallsObserved() const {
        return state.cppResultObserved && state.senderResultsObserved && state.senderCancellationObserved;
    }

    bool browserCallsObserved() const {
        return state.jsToCppObserved && state.jsExtendedFrameObserved && state.jsArraysObserved && state.jsTupleObserved;
    }

    TestWF::UI& requireUI();

    int result() const;
};

}  // namespace jasmine_fixture
