// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — tests/web
// Role: The routes, the host loop and the DOM reads of the Jasmine specs.
// Thread: ui-loop | Alloc: unrestricted
// LLM: a part of the class of JasmineFixture.hpp, apart to bound the memory of the compiler

#include "JasmineFixture.hpp"

namespace jasmine_fixture {

void BrowserIntegrationTest::registerHostLoop(TestWF& app) {
    boing::install(app, hostLoop, {});  // pixels whatever the machine: HostLoopVideoTest.cpp covers the video path
    app.cppFunction("hostLoopTest.mount", [](TestWF::UI ui) {
        ui.addScript(boing::page);
    });
    app.cppFunction("hostLoopTest.ended", [this] {
        return state.hostLoopEnded.load();
    });
    hostLoopThread = jthread([this] {
        hostLoop.run();
        state.hostLoopEnded = true;
    });
}

Task BrowserIntegrationTest::readDocument(TestWF::UI ui) {
    documentCancelled[ui.id()] = false;
    DocumentReadNotice notice{documentCancelled[ui.id()]};
    try {
        // Keep initializer-list temporaries out of the co_await expression (GCC coroutine ICE).
        std::vector<dom::ReadRequest> requests;
        requests.push_back({documentTexts.at(ui.id()), dom::Read::text});
        requests.push_back({documentInputs.at(ui.id()), dom::Read::value});
        auto sender = ui.document().read(std::move(requests));
        auto values = co_await std::move(sender);
        ui.jsFunction("documentReadResult")(values.at(0) + "|" + values.at(1));
        state.domDocumentObserved = true;
        notice.pending            = false;
    } catch (...) {
        notice.pending = false;
        throw;
    }
}

Task BrowserIntegrationTest::awaitDocument(TestWF::UI ui) {
    awaitCancelled[ui.id()] = false;
    DocumentReadNotice notice{awaitCancelled[ui.id()]};
    try {
        const auto              input = documentInputs.at(ui.id());
        const dom::EventOptions prevent{.preventDefault = true, .stopPropagation = false};
        for (int step = 0; step < 2; ++step) {
            auto sender = input.next("keydown", prevent);
            auto key    = co_await std::move(sender);
            ui.jsFunction("documentAwaitResult")(key);
        }
        state.domAwaitObserved = true;
        auto cancelled         = input.next("keydown", prevent);
        co_await std::move(cancelled);
        ui.jsFunction("documentAwaitResult")("resumed after cancellation");
        notice.pending = false;
    } catch (...) {
        notice.pending = false;
        throw;
    }
}

void BrowserIntegrationTest::registerMediaRoute(TestWF& app) {
    mediaFile = filesystem::temp_directory_path() / ("webfront-range-" + to_string(random_device{}()) + ".webm");
    filesystem::copy_file(WEBFRONT_TEST_MEDIA_FILE, mediaFile);
    mediaRoute = app.addRoute("/webfront/services/test-media/", [this](const http::RouteRequest& request) {
        {
            lock_guard lock(mediaMutex);
            mediaRanges.push_back(request.request.getHeaderValue("Range").value_or("-"));
        }
        fs::File file{ifstream(mediaFile, ios::binary)};
        file.setEntityTag("\"test-media-1\"");  // the content is written once, so its version never changes
        auto reply = http::fileReply(request.request, std::move(file), "video/webm");
        reply.headers.emplace_back("Cache-Control", "no-store");
        return reply;
    });
    webFront->cppFunction("mediaRanges", [this]() {
        lock_guard lock(mediaMutex);
        string     joined;
        for (const auto& range : mediaRanges)
            joined += range + "\n";
        return joined;
    });
}

void BrowserIntegrationTest::registerReadRoute(TestWF& app) {
    readRoute = app.addReadRoute("/webfront/services/test-read/", [](const http::RouteRequest&, const ReadGrant& grant) {
        const string_view marker = "try { window.top.__readExecuted = true; parent.__readExecuted = true; } catch (e) {} "
                                   "fetch('/webfront/services/test-read/executed').catch(() => {});";
        string            type, body;
        if (grant.rest == "hello.txt") {
            type = "text/plain";
            body = "hello";
        } else if (grant.rest == "evil.html") {
            type = "text/html";
            body = "<script>" + string(marker) + "</script>";
        } else if (grant.rest == "evil.svg") {
            type = "image/svg+xml";
            body = "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'><script>" + string(marker)
                   + "</script><rect width='4' height='4' fill='red'/></svg>";
        } else if (grant.rest == "legacy.js") {
            type = "text/javascript1.5";
            body = string(marker);
        } else if (grant.rest == "legacy-ecma.js") {
            type = "application/x-ecmascript";
            body = string(marker);
        } else {
            http::RouteReply reply;
            reply.status        = http::Response::notFound;
            reply.contentLength = 0;
            return reply;
        }
        http::RouteReply reply;
        reply.headers.emplace_back("Content-Type", type);
        reply.contentLength = body.size();
        reply.body          = [body = std::move(body), position = size_t{0}](span<char> out) mutable {
            const auto count = min(out.size(), body.size() - position);
            copy_n(body.data() + position, count, out.data());
            position += count;
            return count;
        };
        return reply;
    });
    webFront->cppFunction("readUrl", [this](TestWF::UI ui, string name) {
        return ui.grantRead(readRoute, name);
    });
}

}  // namespace jasmine_fixture
