// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The callbacks of the Jasmine specs for lists, containers and error codes.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a part of the class of JasmineFixture.hpp, apart to bound the memory of the compiler

#include "JasmineFixture.hpp"

namespace jasmine_fixture {

void BrowserIntegrationTest::registerListCallbacks() {
    auto lightFunctions = webfront::bridgeFunctions(*webFront);
    if (!registerLightPage(lightFunctions))
        throw std::logic_error("a function of the light unit was already registered");
    webFront->cppFunction("deepEcho", [](const vector<Nested<32>::type>& value) {
        return value;
    });
    webFront->cppFunction("abandonable", [this] {
        return abandonable(webFront, &abandonedCalls);
    });
    webFront->cppFunction("abandonedCalls", [this] {
        return abandonedCalls.load();
    });
    webFront->cppFunction("unansweredByBrowser", [](TestWF::UI ui) {
        return unansweredByBrowser(ui);
    });
    webFront->cppFunction("countingStream", [](uint32_t count, const string& failure) {
        return countingStream(count, failure);
    });
    webFront->cppFunction("endlessStream", [this] {
        return endlessStream(webFront, &abandonedCalls);
    });
    webFront->cppFunction("publishingStream", [](uint32_t count) {
        return Stream<uint32_t>{[count](StreamWriter<uint32_t> out) -> ResultTask<void> {
            for (uint32_t value = 0; value < count; ++value)
                co_await out.publish(value);
        }};
    });
    webFront->cppFunction("restartableStart", [this](const string& port, const string& origin) {
        return restartable.start(port, origin);
    });
    webFront->cppFunction("restartableStartUnframed", [this](const string& origin) {
        return restartable.start("0", origin, false);
    });
    webFront->cppFunction("restartableStop", [this] {
        restartable.stop();
    });
    webFront->cppFunction("deferredEcho", [this](string value, int delayMs) {
        return deferredEcho(webFront, std::move(value), delayMs);
    });
    // A call that stays pending until the spec releases it: the state of the bridge shows it meanwhile (#684).
    webFront->cppFunction("heldEcho", [this](string value) {
        echoHeld = true;
        return heldEcho(webFront, std::move(value), &echoHeld);
    });
    webFront->cppFunction("releaseHeldEcho", [this] {
        echoHeld = false;
    });
    webFront->cppFunction("deferredFailure", [this]() {
        return deferredFailure(webFront, "rejected after a delay");
    });

    webFront->cppFunction("listEcho", [](const vector<string>& value) {
        return value;
    });
    webFront->cppFunction("recordsEcho", [](const vector<Record>& value) {
        return value;
    });
    webFront->cppFunction("listFromCpp", [](size_t count) {
        vector<string> entries;
        entries.reserve(count);
        for (size_t index = 0; index < count; ++index)
            entries.push_back("entry-" + to_string(index));
        return entries;
    });
    webFront->cppFunction("pageFromCpp", []() {
        return tuple<vector<string>, string>{
            {"a", "b"},
            "cursor"
        };
    });
    webFront->cppFunction("heterogeneousList", [](const vector<string>&) { });
    registerContainerCallbacks();
}

void BrowserIntegrationTest::registerContainerCallbacks() {
    webFront->cppFunction("seriesEcho", [](const Series& value) {
        return value;
    });
    webFront->cppFunction("tableEcho", [](const vector<vector<string>>& value) {
        return value;
    });
    webFront->cppFunction("setEcho", [](const set<string>& value) {
        return value;
    });
    webFront->cppFunction("dequeEcho", [](const deque<int32_t>& value) {
        return value;
    });
    webFront->cppFunction("flagsEcho", [](const vector<bool>& value) {
        return value;
    });
    webFront->cppFunction("multimapEcho", [](const multimap<int, string>& value) {
        return value;
    });
    webFront->cppFunction("optionalEcho", [](const optional<string>& value) {
        return value;
    });
    webFront->cppFunction("choiceEcho", [](const Choice& value) {
        return value;
    });
    webFront->cppFunction("expectedFromCpp", [](bool succeed) {
        return succeed ? expected<vector<int32_t>, string>{vector<int32_t>{1, 2, 3}} : expected<vector<int32_t>, string>{unexpect, "refused"};
    });
    // A named structure (#756): the tuple of its fields, checked against its bounds when it comes from the page.
    webFront->cppFunction("settingsEcho", [](const bridge_fixture::Settings& value) {
        return value;
    });
    webFront->cppFunction("pointsFromCpp", [] {
        return vector<bridge_fixture::Point>{
            {1,  2},
            {3, -4}
        };
    });
    webFront->cppFunction("priorityFromCpp", [] {
        priority_queue<int32_t> queue;
        for (const int32_t value : {2, 9, 4})
            queue.push(value);
        return queue;
    });
}

Task BrowserIntegrationTest::checkContainers(TestWF::UI ui) {
    bool passed = false;
    try {
        const Series series{
            {"a", {1.5, nullopt}},
            {"b",             {}}
        };
        const set<string> names{"x", "y"};
        const auto        echoedSeries      = co_await ui.jsFunctionSender<Series>("webfrontTests.seriesEcho")(series);
        const auto        echoedNames       = co_await ui.jsFunctionSender<set<string>>("webfrontTests.setEcho")(names);
        const auto        absent            = co_await ui.jsFunctionSender<optional<string>>("webfrontTests.nullValue")();
        bool              duplicateRejected = false;
        try {
            co_await ui.jsFunctionSender<set<string>>("webfrontTests.duplicateKeys")();
        } catch (const runtime_error&) {
            duplicateRejected = true;
        }
        passed = echoedSeries == series && echoedNames == names && !absent.has_value() && duplicateRejected;
    } catch (const exception& error) {
        log::error("Container checks failed: {}", error.what());
    }
    ui.jsFunction("webfrontTests.containerChecksFinished")(passed);
}

ResultTask<string> BrowserIntegrationTest::rejectionOf(TestWF::UI ui, const char* name, const char* argument) {
    try {
        if (argument)
            co_await ui.jsFunctionSender<string>(name)(argument);
        else
            co_await ui.jsFunctionSender<string>(name)();
    } catch (const BridgeError& error) {
        co_return error.code() + "|" + error.what();
    }
    co_return "resolved";
}

Task BrowserIntegrationTest::checkErrorCodes(TestWF::UI ui) {
    bool passed = false;
    try {
        const auto codeIs = [](const string& rejection, string_view code) {
            return rejection.starts_with(string(code) + "|");
        };
        const auto application = co_await rejectionOf(ui, "webfrontTests.rejectWithCode", "quota:exceeded");
        const auto reserved    = co_await rejectionOf(ui, "webfrontTests.rejectWithCode", "webfront.cancelled");
        const auto missing     = co_await rejectionOf(ui, "webfrontTests.noSuchFunction");
        const auto longOne     = co_await rejectionOf(ui, "webfrontTests.rejectLong");
        const auto plain       = co_await rejectionOf(ui, "webfrontTests.senderThrows");
        // The 80000-byte message is cut to 65534 bytes, before the character that straddles 65535.
        passed = application == "quota:exceeded|failure quota:exceeded" && codeIs(reserved, bridge_code::generic) && codeIs(missing, bridge_code::notFound)
                 && codeIs(plain, bridge_code::generic) && codeIs(longOne, "long") && longOne.size() == string_view("long|").size() + 65534;
    } catch (const exception& error) {
        log::error("Error code checks failed: {}", error.what());
    }
    ui.jsFunction("webfrontTests.errorChecksFinished")(passed);
}

Task BrowserIntegrationTest::checkLists(TestWF::UI ui) {
    bool passed = false;
    try {
        const vector<string> names{"alpha", "", string(70000, 'z'), "\xe2\x82\xac"};
        const auto           echoed = co_await ui.jsFunctionSender<vector<string>>("webfrontTests.listEcho")(names);
        const vector<Record> records{
            {"a.txt", 12.5,  true, {1, 2, 3}},
            {    "b",    0, false,        {}}
        };
        const auto echoedRecords         = co_await ui.jsFunctionSender<vector<Record>>("webfrontTests.recordsEcho")(records);
        const auto none                  = co_await ui.jsFunctionSender<vector<string>>("webfrontTests.listEcho")(vector<string>{});
        bool       heterogeneousRejected = false;
        try {
            co_await ui.jsFunctionSender<vector<string>>("webfrontTests.heterogeneousList")();
        } catch (const runtime_error&) {
            heterogeneousRejected = true;
        }
        passed = echoed == names && echoedRecords == records && none.empty() && heterogeneousRejected;
    } catch (const exception& error) {
        log::error("List checks failed: {}", error.what());
    }
    ui.jsFunction("webfrontTests.listChecksFinished")(passed);
}

}  // namespace jasmine_fixture
