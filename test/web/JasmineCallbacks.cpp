// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The main callbacks of the Jasmine specs and the coroutines they answer with.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a part of the class of JasmineFixture.hpp, apart to bound the memory of the compiler

#include "JasmineFixture.hpp"

namespace jasmine_fixture {

ResultTask<string> BrowserIntegrationTest::heldEcho(TestWF* app, string value, atomic<bool>* holding) {
    for (int waits = 0; waits < 3000 && holding->load(); ++waits)
        co_await app->resumeAfter(chrono::milliseconds(10));
    co_return "held:" + value;
}

ResultTask<string> BrowserIntegrationTest::abandonable(TestWF* app, atomic<int>* ended) {
    struct Ended {
        atomic<int>& count;
        ~Ended() {
            ++count;
        }
    } onEnd{*ended};
    for (int waits = 0; waits < 3000; ++waits)
        co_await app->resumeAfter(chrono::milliseconds(10));
    co_return "never abandoned";
}

ResultTask<string> BrowserIntegrationTest::unansweredByBrowser(TestWF::UI ui) {
    string code = "answered";
    try {
        static_cast<void>(co_await ui.jsFunctionSender<int>("neverAnswers").timeout(chrono::milliseconds(50))());
    } catch (const BridgeError& error) {
        code = error.code();
    }
    co_return code;
}

Stream<uint32_t> BrowserIntegrationTest::countingStream(uint32_t count, string failure) {
    return {[count, failure](StreamWriter<uint32_t> out) -> ResultTask<void> {
        for (uint32_t value = 0; value < count; ++value)
            co_await out.write(value);
        if (!failure.empty())
            throw BridgeError("stream:failed", failure);
    }};
}

Stream<uint32_t> BrowserIntegrationTest::endlessStream(TestWF* app, atomic<int>* ended) {
    return {[app, ended](StreamWriter<uint32_t> out) -> ResultTask<void> {
        struct Ended {
            atomic<int>& count;
            ~Ended() {
                ++count;
            }
        } onEnd{*ended};
        for (uint32_t value = 0; value < 3000; ++value) {
            co_await out.write(value);
            co_await app->resumeAfter(chrono::milliseconds(10));
        }
    }};
}

ResultTask<string> BrowserIntegrationTest::deferredEcho(TestWF* app, string value, int delayMs) {
    co_await app->resumeAfter(chrono::milliseconds(delayMs));
    co_return "deferred:" + value;
}

ResultTask<string> BrowserIntegrationTest::deferredFailure(TestWF* app, string reason) {
    co_await app->resumeAfter(chrono::milliseconds(20));
    if (!reason.empty())  // always: a value-returning coroutine needs a co_return and no unreachable code (MSVC)
        throw BridgeError("late:failure", reason);
    co_return reason;
}

void BrowserIntegrationTest::registerCallbacks() {
    closedDomSubscription = webFront->subscribeUIClosed([this](TestWF::UI ui) {
        try {
            static_cast<void>(ui.document());
            closedDocumentRejected[ui.id()] = false;
        } catch (const ConnectionError&) {
            closedDocumentRejected[ui.id()] = true;
        }
    });
    webFront->cppFunction("domClosedDocumentRejected", [this](uint32_t id) {
        return closedDocumentRejected[static_cast<WebLinkId>(id)];
    });
    webFront->cppFunction("reactBurst", [this](TestWF::UI ui) {
        auto [it, inserted] = reactStores.try_emplace(ui.id(), ui, "counter");
        for (std::uint32_t i = 0; i < 1000; ++i)
            it->second.set({i, "été 🌍"});
        return static_cast<std::uint32_t>(ui.id());
    });
    webFront->cppFunction("reactStoreValid", [this](std::uint32_t id) {
        return reactStores.at(static_cast<WebLinkId>(id)).valid();
    });
    webFront->cppFunction("reactPanel", [this](TestWF::UI ui) {
        auto doc   = ui.document();
        auto label = doc.text("C++ island");
        doc.island("panel").append(label);
        doc.flush();
        documentTexts[ui.id()] = label;
        return static_cast<std::uint32_t>(ui.id());
    });
    webFront->cppFunction("domDocumentOffThread", [](TestWF::UI ui) {
        bool               rejected = false;
        std::exception_ptr failure;
        std::thread        caller([&] {
            try {
                static_cast<void>(ui.document());
            } catch (const std::logic_error&) {
                rejected = true;
            } catch (...) {
                failure = std::current_exception();
            }
        });
        caller.join();
        if (failure)
            std::rethrow_exception(failure);
        return rejected;
    });
    webFront->cppFunction("domDocumentBuild", [this](TestWF::UI ui) {
        auto doc   = ui.document();
        auto root  = doc.island();
        auto text  = doc.text("C++ été 🌍");
        auto input = doc.element("input");
        input.property("value", "initial");
        input.listen("input",
                     [text](std::string value) {
                         text.setText(std::move(value));
                     },
                     {true, true});
        root.append(text);
        root.append(input);
        documentTexts[ui.id()]  = text;
        documentInputs[ui.id()] = input;
        return static_cast<uint32_t>(ui.id());
    });
    // A section of controls in an island (docs/ACCESSIBILITY.md): a named button and a live region, or a button left
    // without a name, which the accessibility check must find. Each call replaces the previous section.
    webFront->cppFunction("accessibilityIsland", [this](TestWF::UI ui, bool named) {
        auto doc = ui.document();
        if (const auto previous = accessibilitySections.find(ui.id()); previous != accessibilitySections.end()) {
            previous->second.remove();
            accessibilitySections.erase(previous);
        }
        auto section = doc.element("section");
        section.attribute("aria-label", "Simulation");
        auto button = doc.element("button");
        if (named)
            button.attribute("aria-label", "Start the simulation");
        section.append(button);
        auto status = doc.element("p");
        status.attribute("role", "status");
        status.append(doc.text("Stopped"));
        section.append(status);
        doc.island().append(section);
        doc.flush();
        accessibilitySections.emplace(ui.id(), section);
    });
    webFront->cppFunction("formsBuild", [this](TestWF::UI ui) {
        auto doc    = ui.document();
        auto root   = doc.island();
        auto object = std::make_shared<forms_fixture::Settings>();
        auto form   = forms::form(doc, root, object, forms_fixture::settingsDescription());
        auto table  = forms::inspector(doc, root, object, forms_fixture::settingsDescription());
        formsFixtures.erase(ui.id());
        formsFixtures.emplace(ui.id(), FormsFixture{object, form, table});
    });
    // The members that the browser's events wrote, as the description formats them.
    webFront->cppFunction("formsState", [this](TestWF::UI ui) {
        const auto& object = *formsFixtures.at(ui.id()).object;
        string      result;
        for (const auto& field : forms_fixture::settingsDescription().fields)
            result += (result.empty() ? "" : ";") + field.name + "=" + field.read(object);
        return result;
    });
    // C++ changes the object, then refreshes the form and the inspector.
    webFront->cppFunction("formsChange", [this](TestWF::UI ui) {
        auto& fixture           = formsFixtures.at(ui.id());
        fixture.object->speed   = 9;
        fixture.object->density = 0.5;
        fixture.object->wrap    = true;
        fixture.object->pattern = forms_fixture::Pattern::pulsar;
        fixture.object->title   = "From C++";
        fixture.form.refresh();
        fixture.inspector.refresh();
        state.formsObserved = true;
    });
    webFront->cppFunction("domDocumentRead", [this](TestWF::UI ui) {
        documentReads.insert_or_assign(ui.id(), ui.spawn(readDocument(ui)));
    });
    webFront->cppFunction("domDocumentCancelRead", [this](TestWF::UI ui) {
        documentReads.at(ui.id()).requestStop();
    });
    webFront->cppFunction("domDocumentCancelled", [this](TestWF::UI ui) {
        return documentCancelled[ui.id()];
    });
    webFront->cppFunction("domDocumentAwait", [this](TestWF::UI ui) {
        documentAwaits.insert_or_assign(ui.id(), ui.spawn(awaitDocument(ui)));
    });
    webFront->cppFunction("domDocumentCancelAwait", [this](TestWF::UI ui) {
        // The first flush sends the subscription alone, so the unsubscription of the stop travels in a later batch:
        // the browser applies both, in order, before this call resolves.
        ui.document().flush();
        documentAwaits.at(ui.id()).requestStop();
        ui.document().flush();
    });
    webFront->cppFunction("domDocumentAwaitCancelled", [this](TestWF::UI ui) {
        return awaitCancelled[ui.id()];
    });
    webFront->cppFunction("domDocumentNodeValid", [this](uint32_t id) {
        return documentTexts.at(static_cast<WebLinkId>(id)).valid();
    });
    webFront->cppFunction("sendDomBatch", [this](TestWF::UI ui, const vector<uint8_t>& bytes) {
        // A dormant document wrapper must not intercept the low-level event/rejection callbacks below.
        static_cast<void>(ui.document());
        const auto [id, operations] = msg::DomBatch::decode(std::as_bytes(std::span(bytes)));
        msg::DomBatch batch(id);
        for (const auto& operation : operations)
            batch.add(operation);
        ui.sendDomBatch(batch);
        state.domBatchSent = true;
    });
    webFront->cppFunction("wfDom.rejected", [this](uint32_t id, const string& reason) {
        domRejections[id]          = reason;
        state.domRejectionObserved = true;
    });
    webFront->cppFunction("domBatchRejection", [this](uint32_t id) {
        const auto found = domRejections.find(id);
        return found == domRejections.end() ? string{} : found->second;
    });

    webFront->cppFunction("wfDom.event", [this](uint32_t node, uint32_t event, const string& value) {
        using Event = tuple<uint32_t, uint32_t, string_view>;
        static constexpr array<Event, 5> expected{
            Event{10, 4,  "hello"},
            Event{11, 5,   "true"},
            Event{11, 5,  "false"},
            Event{10, 6, "Escape"},
            Event{10, 7,       ""}
        };
        size_t index = 0;
        while (index < expected.size() && expected[index] != Event{node, event, value})
            ++index;
        ++domEventCounts.at(index);  // Last slot counts all unexpected identities or values.
    });
    webFront->cppFunction("domEventCounts", [this] {
        if (domEventCounts == array<uint32_t, 6>{1, 1, 1, 1, 1, 0})
            state.domEventsObserved = true;
        return domEventCounts;
    });

    webFront->cppFunction("cancelBrowserSender", [this] {
        if (cancelledTask)
            cancelledTask->requestStop();
    });
    webFront->cppFunction("senderCancellationObserved", [this] {
        return state.senderCancellationObserved.load();
    });
    webFront->cppFunction("plusPageUrl", [this] {
        const auto origin = webfront::detail::applicationOrigin("127.0.0.1", webFront->port(), networking::secureTransport<TestNet>);
        return frontend::detail::applicationUrl("127.0.0.1", webFront->port(), "a+b.html", origin);
    });
    webFront->cppFunction<string>("rejectedWebSocketUrl", [this] {
        return rejectedWebSocket->url();
    });
    uiSubscription = webFront->subscribeUIStarted([this](TestWF::UI) {
        state.subscriberNotified = true;
    });
    // From another thread, which the callback joins: a broadcast does not wait for the server thread (#401).
    webFront->cppFunction("broadcastFromThread", [this](const string& token) {
        auto        onState = webFront->broadcast("webfrontTests.receiveBroadcast", {.maxPendingWrites = 1});
        std::thread caller([&] {
            onState(token, 401);
        });
        caller.join();
    });
    webFront->cppFunction("callBackCaller", [](TestWF::UI caller, const string& token) {
        caller.jsFunction("webfrontTests.receiveFromCaller")(token);
        return "cpp-result:" + token;
    });
    // Calls a JavaScript function of the page that asks: the state of the bridge tells it (#684).
    webFront->cppFunction("callBridgeStateSpecs", [](TestWF::UI caller, const string& token) {
        caller.jsFunction("bridgeStateSpecs.called")(token);
        return "called:" + token;
    });
    webFront->cppFunction("browserReady", [this](TestWF::UI ui) {
        // Raw origin probes create extra sessions; bind calls to the document reporting ready.
        connectedUI = ui;
        browserReady();
    });
    webFront->cppFunction("recordFromJs", [this](const string& token) {
        state.jsToCppObserved = token == jsToCppToken;
    });
    webFront->cppFunction("recordExtendedFrameFromJs", [this](const string& value) {
        state.jsExtendedFrameObserved = value == string(126, 'x');
    });
    webFront->cppFunction("specsFinished", [this] {
        specsFinished();
    });
    webFront->cppFunction<string, string>("returnFromCpp", [](const string& value) {
        return "cpp-result:" + value;
    });
    webFront->cppFunction<void>("throwFromCpp", [] {
        throw runtime_error("C++ callback failed");
    });
    webFront->cppFunction<void>("throwCodedFromCpp", [] {
        throw BridgeError("denied", "the user said no");
    });
    webFront->cppFunction<string, size_t>("longStringFromCpp", [](size_t size) {
        return string(size, 'x');
    });
    webFront->cppFunction<string, string>("echoString", [](const string& value) {
        return value;
    });
    webFront->cppFunction("integerInCpp", [](int value) {
        return value;
    });
    webFront->cppFunction<size_t, string>("lengthInCpp", [](const string& value) {
        return value.size();
    });
    // Ten typed arrays as ten top-level parameters, the signature deduced from the lambda.
    webFront->cppFunction("recordArraysFromJs",
                          [this](const vector<uint8_t>&  u8,
                                 const vector<int8_t>&   i8,
                                 const vector<uint16_t>& u16,
                                 const vector<int16_t>&  i16,
                                 const vector<uint32_t>& u32,
                                 const vector<int32_t>&  i32,
                                 const vector<uint64_t>& u64,
                                 const vector<int64_t>&  i64,
                                 const vector<float>&    floats,
                                 const vector<double>&   doubles) {
                              recordArraysFromJs(u8, i8, u16, i16, u32, i32, u64, i64, floats, doubles);
                          });
    webFront->cppFunction("recordTupleFromJs", [this](const tuple<int, string>& value) {
        state.jsTupleObserved = value == tuple<int, string>{42, "tuple"};
    });
}

}  // namespace jasmine_fixture
