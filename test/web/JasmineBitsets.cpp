// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The callbacks of the Jasmine specs for bitsets, senders and watches.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a part of the class of JasmineFixture.hpp, apart to bound the memory of the compiler

#include "JasmineFixture.hpp"

namespace jasmine_fixture {

void BrowserIntegrationTest::expectRejected(future<bitset<9>>& value, int kind) {
    const auto context = "Malformed bitset future for case " + to_string(kind);
    expectBitsetReady(value, context);
    try {
        static_cast<void>(value.get());
    } catch (const runtime_error&) {
        return;
    }
    throw logic_error(context + " succeeded");
}

void BrowserIntegrationTest::startBitsetFutureChecks(TestWF::UI ui) {
    // Resolve links and dispatch on the server context, alongside connection insertion.
    BitsetFutures values;
    values.front() = ui.jsFunction<bitset<9>>("webfrontTests.bitsetEcho")(bitset<9>{0x181}, true);
    for (size_t kind = 0; kind < values.size() - 1; ++kind)
        values[kind + 1] = ui.jsFunction<bitset<9>>("webfrontTests.bitsetBad")(kind, true);
    bitsetFutureThread = jthread([this, ui, values = std::move(values)]() mutable {
        checkBitsetFutures(ui, std::move(values));
    });
}

void BrowserIntegrationTest::checkBitsetFutures(TestWF::UI ui, BitsetFutures values) {
    bool passed = false;
    try {
        // Wait off the server context so it remains free to deliver any response order.
        expectBitset(values.front(), bitset<9>{0x181});
        for (size_t kind = 0; kind < values.size() - 1; ++kind)
            expectRejected(values[kind + 1], static_cast<int>(kind));
        passed = true;
    } catch (const exception& error) {
        log::error("Bitset future checks failed: {}", error.what());
    }
    webFront->spawn(reportBitsetFutureChecks(ui, passed));
}

Task BrowserIntegrationTest::reportBitsetFutureChecks(TestWF::UI ui, bool passed) {
    try {
        ui.jsFunction("webfrontTests.bitsetFutureChecksFinished")(passed);
    } catch (const exception& error) {
        log::error("Cannot report bitset future checks: {}", error.what());
    }
    co_return;
}

Task BrowserIntegrationTest::checkBitsetResults(TestWF::UI ui) {
    bool passed = false;
    try {
        const auto result = co_await ui.jsFunctionSender<bitset<9>>("webfrontTests.bitsetEcho")(bitset<9>{0x181});
        if (result != bitset<9>{0x181})
            throw logic_error("Bitset sender returned incorrect bits");
        for (int kind = 0; kind < 3; ++kind) {
            bool rejected = false;
            try {
                co_await ui.jsFunctionSender<bitset<9>>("webfrontTests.bitsetBad")(kind);
            } catch (const runtime_error&) {
                rejected = true;
            }
            if (!rejected)
                throw logic_error("Malformed bitset sender succeeded for case " + to_string(kind));
        }
        passed = true;
    } catch (const exception& error) {
        log::error("Bitset sender checks failed: {}", error.what());
    }
    ui.jsFunction("webfrontTests.bitsetChecksFinished")(passed);
}

Task BrowserIntegrationTest::checkSenderResults(TestWF::UI ui) {
    const auto value = co_await ui.jsFunctionSender<string>("webfrontTests.senderValue")("from-sender");
    co_await ui.jsFunctionSender("webfrontTests.senderVoid")();
    bool exceptionObserved = false;
    try {
        co_await ui.jsFunctionSender<string>("webfrontTests.senderThrows")();
    } catch (const runtime_error& error) {
        exceptionObserved = string_view(error.what()) == "sender browser failure";
    }
    state.senderResultsObserved = value == "sender:from-sender" && exceptionObserved;
    ui.jsFunction("webfrontTests.senderChecksFinished")(state.senderResultsObserved.load());
}

Task BrowserIntegrationTest::awaitCancelledSender(TestWF::UI ui) {
    CancellationNotice notice{ui, state.senderCancellationObserved};
    try {
        co_await ui.jsFunctionSender<string>("webfrontTests.senderSlow")();
        notice.cancelled = false;
    } catch (...) {
        notice.cancelled = false;
        throw;
    }
    throw runtime_error("Cancelled browser sender resumed with a result");
}

void BrowserIntegrationTest::registerWatchCallbacks() {
    webFront->cppFunction("watchFixture.declare", [this] {
        watched.rows.clear();
        for (int index = 0; index < 500; ++index)
            watched.rows.push_back("row " + to_string(index));
        watched.text.clear();
        while (watched.text.size() < 100'000)
            watched.text += "h\xC3\xA9llo \xE2\x82\xAC ";  // characters of 1, 2 and 3 bytes
        watched.rowsWatch = webFront->watch("suite.rows", [this](inspect::Visit<vector<string>> visit) {
            visit(watched.rows);
        });
        watched.textWatch = webFront->watch("suite.text", [this](inspect::Visit<const string> visit) {
            visit(watched.text);
        });
        return tuple{static_cast<double>(watched.rowsWatch.id()), static_cast<double>(watched.textWatch.id())};
    });
    webFront->cppFunction("watchFixture.changeAll", [this](const string& prefix) {
        for (size_t index = 0; index < watched.rows.size(); ++index)
            watched.rows[index] = prefix + ' ' + to_string(index);
    });
    webFront->cppFunction("watchFixture.row", [this](double index) {
        return watched.rows.at(static_cast<size_t>(index));
    });
    webFront->cppFunction("watchFixture.remove", [this] {
        watched.rowsWatch.reset();
        watched.textWatch.reset();
    });
}

void BrowserIntegrationTest::registerBitsetCallbacks() {
    mcpViews.declare(*webFront);
    webFront->cppFunction("bitsetEcho", [](const bitset<9>& value) {
        return value;
    });
    webFront->cppFunction("bitsetEmpty", [](bitset<0> value) {
        return value;
    });
    webFront->cppFunction("bitsetGrid", [](const bitset<1024>& value) {
        return value;
    });
    webFront->cppFunction("bitsetTuple", [](tuple<bitset<9>, int> value) {
        return value;
    });
}

}  // namespace jasmine_fixture
