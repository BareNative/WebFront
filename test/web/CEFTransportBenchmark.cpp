// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/web
// Role: Transport benchmark of the CEF frontend through the messages between its browser and renderer processes.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Linux only (one executable for every process); benchmark, plus its contracts in CTest

// ADR-017 (#1105): measures the HTML bridge (WebSocket to the embedded server) against CEF's own channel, in the same window and
// with the same echo calls (transport-benchmark.html, TransportBenchmark.hpp). The direct channel is registered here: a V8
// function in the renderer that answers a Promise, and a CefProcessMessage in each direction, carrying a string or the bytes of
// an ArrayBuffer (CefBinaryValue). It fails on a wrong echo, never on a timing.
//   cef_transport_benchmark [<report.json>]    (working directory: test/web, needs a display)

#include "TransportBenchmark.hpp"
#include <webfront/frontend/CEF.hpp>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cef_process_message.h"
#include "cef_v8.h"
#include "cef_values.h"

namespace {
using transport_benchmark::Clock;
using Message = CefRefPtr<CefProcessMessage>;

/// Every message is (identifier, value): the value is a string, or bytes.
Message valueMessage(const char* name, int id, const CefString& text) {
    Message message = CefProcessMessage::Create(name);
    message->GetArgumentList()->SetInt(0, id);
    message->GetArgumentList()->SetString(1, text);
    return message;
}
Message valueMessage(const char* name, int id, CefRefPtr<CefBinaryValue> bytes) {
    Message message = CefProcessMessage::Create(name);
    message->GetArgumentList()->SetInt(0, id);
    message->GetArgumentList()->SetBinary(1, bytes);
    return message;
}
Message valueMessage(const char* name, int id, CefRefPtr<CefListValue> from) {
    return from->GetType(1) == VTYPE_BINARY ? valueMessage(name, id, from->GetBinary(1)) : valueMessage(name, id, from->GetString(1));
}

/// The calls of the page that wait for the browser process. Renderer's main thread only.
struct PageCalls {
    struct Waiting {
        CefRefPtr<CefV8Context> context;
        CefRefPtr<CefV8Value>   promise;
    };
    std::map<int, Waiting> waiting;
    int                    next = 0;
};

/// `wfcef(name, value)` in the page: sends `value` to the browser process and answers a Promise.
class CallHandler : public CefV8Handler {
public:
    explicit CallHandler(PageCalls& table) : calls(table) { }
    bool Execute(const CefString&, CefRefPtr<CefV8Value>, const CefV8ValueList& arguments, CefRefPtr<CefV8Value>& result, CefString& failure) override {
        if (arguments.size() != 2 || !arguments[0]->IsString() || !(arguments[1]->IsString() || arguments[1]->IsArrayBuffer())) {
            failure = "wfcef takes a name, and a string or an ArrayBuffer";
            return true;
        }
        const auto id      = ++calls.next;
        const auto name    = arguments[0]->GetStringValue().ToString();
        const auto context = CefV8Context::GetCurrentContext();
        result             = CefV8Value::CreatePromise();
        calls.waiting[id]  = {context, result};
        const auto message = arguments[1]->IsString()
                                 ? valueMessage(name.c_str(), id, arguments[1]->GetStringValue())
                                 : valueMessage(name.c_str(),
                                                id,
                                                CefBinaryValue::Create(arguments[1]->GetArrayBufferData(), arguments[1]->GetArrayBufferByteLength()));
        context->GetFrame()->SendProcessMessage(PID_BROWSER, message);
        return true;
    }

private:
    PageCalls& calls;
    IMPLEMENT_REFCOUNTING(CallHandler);
};

/// The renderer's half: WebFront's own application of the process, plus the channel.
class RenderChannel : public webfront::cef::ViewSecretRenderApp {
public:
    void OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) override {
        ViewSecretRenderApp::OnContextCreated(browser, frame, context);
        if (frame->IsMain())
            context->GetGlobal()->SetValue("wfcef", CefV8Value::CreateFunction("wfcef", new CallHandler(calls)), V8_PROPERTY_ATTRIBUTE_NONE);
    }
    void OnContextReleased(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefV8Context> context) override {
        std::erase_if(calls.waiting, [&](const auto& call) {
            return call.second.context->IsSame(context);
        });
    }
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefProcessId, Message message) override {
        const auto name = message->GetName().ToString();
        const auto list = message->GetArgumentList();
        if (name == "reply") {
            const auto call = calls.waiting.extract(list->GetInt(0));
            if (!call.empty() && call.mapped().context->Enter()) {
                call.mapped().promise->ResolvePromise(value(list));
                call.mapped().context->Exit();
            }
            return true;
        }
        if (name != "echo")
            return false;
        // A call of C++: benchmark.echo(value), whose result goes back, or nothing when it threw.
        const auto context = frame->GetV8Context();
        Message    answer  = valueMessage("echoed", 0, CefString());
        if (context->Enter()) {
            const auto page = context->GetGlobal()->GetValue("benchmark");
            const auto echo = page && page->IsObject() ? page->GetValue("echo") : nullptr;
            const auto got  = echo && echo->IsFunction() ? echo->ExecuteFunction(page, {value(list)}) : nullptr;
            if (got && got->IsString())
                answer = valueMessage("echoed", 1, got->GetStringValue());
            else if (got && got->IsArrayBuffer())
                answer = valueMessage("echoed", 1, CefBinaryValue::Create(got->GetArrayBufferData(), got->GetArrayBufferByteLength()));
            context->Exit();
        }
        frame->SendProcessMessage(PID_BROWSER, answer);
        return true;
    }

private:
    PageCalls calls;

    // In an entered context.
    static CefRefPtr<CefV8Value> value(const CefRefPtr<CefListValue>& list) {
        if (list->GetType(1) != VTYPE_BINARY)
            return CefV8Value::CreateString(list->GetString(1));
        const auto bytes = list->GetBinary(1);
        return CefV8Value::CreateArrayBufferWithCopy(const_cast<void*>(bytes->GetRawData()), bytes->GetSize());
    }
};

/// The browser process' half: echoes, and the runs of calls from C++ to the page, each issued by the answer of the previous one.
class ChannelClient : public webfront::cef::SimpleCEFClient {
    std::string       payload;
    bool              binary    = false;
    int               run       = 0;  // the call of the page that asked for the run in progress; 0: none
    int               remaining = 0;
    Clock::time_point start;

    void sendNext(CefRefPtr<CefFrame> frame) const {
        frame->SendProcessMessage(PID_RENDERER,
                                  binary ? valueMessage("echo", 0, CefBinaryValue::Create(payload.data(), payload.size()))
                                         : valueMessage("echo", 0, CefString(payload)));
    }
    void finish(CefRefPtr<CefFrame> frame, long long nanoseconds) {
        frame->SendProcessMessage(PID_RENDERER, valueMessage("reply", std::exchange(run, 0), CefString(std::to_string(nanoseconds))));
    }
    [[nodiscard]] bool echoed(const CefRefPtr<CefListValue>& list) const {
        if (list->GetInt(0) != 1 || (list->GetType(1) == VTYPE_BINARY) != binary)
            return false;
        if (!binary)
            return list->GetString(1).ToString() == payload;
        const auto bytes = list->GetBinary(1);
        return std::string_view(static_cast<const char*>(bytes->GetRawData()), bytes->GetSize()) == payload;
    }

public:
    ChannelClient() : SimpleCEFClient(webfront::detail::BoundContentPolicy{}) { }  // openWindow gives it the policy

    bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefProcessId, Message message) override {
        const auto name = message->GetName().ToString();
        const auto list = message->GetArgumentList();
        const auto id   = list->GetInt(0);
        if (name == "wfecho" || name == "wfbytes") {
            frame->SendProcessMessage(PID_RENDERER, valueMessage("reply", id, list));
        } else if (name == "wfrun" || name == "wfbytesrun") {
            int size = 0, count = 0;
            if (run || std::sscanf(list->GetString(1).ToString().c_str(), "%d %d", &size, &count) != 2 || size < 0 || count <= 0) {
                frame->SendProcessMessage(PID_RENDERER, valueMessage("reply", id, CefString("-1")));
                return true;
            }
            payload.assign(static_cast<std::size_t>(size), 'x');
            binary    = name == "wfbytesrun";
            run       = id;
            remaining = count;
            start     = Clock::now();
            sendNext(frame);
        } else if (name == "echoed" && run) {
            if (!echoed(list))
                finish(frame, -1);
            else if (--remaining == 0)
                finish(frame, std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
            else
                sendNext(frame);
        } else {
            return false;
        }
        return true;
    }
};

struct BenchmarkFrontend {
    static constexpr auto action             = webfront::frontend::Action::closeServerAfterOpen;
    static constexpr bool requiresMainThread = true;
    static void           initialize() { }  // main() already ran the other processes of CEF
    static void           open(std::string_view port, std::string_view page) {
        open("127.0.0.1", port, page, {});
    }
    static void open(std::string_view address, std::string_view port, std::string_view page, const webfront::ContentPolicy& policy) {
        webfront::cef::detail::openWindow(webfront::frontend::detail::applicationUrl(address, port, page),
                                          webfront::detail::BoundContentPolicy{webfront::detail::applicationOrigin(address, port), policy},
                                          new ChannelClient);
    }
};
}  // namespace

int main(int argc, char** argv) {
    CefRefPtr<CefApp> renderer(new RenderChannel);
    if (const auto status = CefExecuteProcess(CefMainArgs(argc, argv), renderer, nullptr); status >= 0)
        return status;
#ifdef WEBFRONT_TRANSPORT_CONTRACTS_ONLY
    return transport_benchmark::run<BenchmarkFrontend>(1, argv, "", "transport-contracts.html");
#else
    return transport_benchmark::run<BenchmarkFrontend>(argc, argv, "usage: cef_transport_benchmark [<report.json>]");
#endif
}
