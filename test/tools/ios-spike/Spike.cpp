// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/tools
// Role: Prototype of the iOS frontend (#1091): a WKWebView without a local server, and the same page over the loopback server, measured.
// Thread: ui-loop | Alloc: unrestricted
// LLM: spike, not an API; Objective-C runtime and Blocks from C++ like frontend/WKWebView.hpp, never built by the default build

// One application, two modes chosen by the environment variable SPIKE_MODE:
//   direct    the page and its resources come from a WKURLSchemeHandler (webfront://app/), the calls from script messages with
//             reply; the process listens on no socket;
//   loopback  WebFront's own HTTP/WebSocket server on 127.0.0.1 and the page's webFront.cppFunction calls (ATS: NSAllowsLocalNetworking).
// The page (spike.html) reports its measures to the native handler "report", which writes report.json in SPIKE_OUT. The native
// to JavaScript direction (evaluateJavaScript) is measured here and written in native-to-js.json.

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <Block.h>
#include <CoreGraphics/CGGeometry.h>
#include <mach/mach.h>
#include <objc/message.h>
#include <objc/runtime.h>

extern "C" int UIApplicationMain(int, char**, id, id);

namespace {

using Clock             = std::chrono::steady_clock;
const auto processStart = Clock::now();

template <typename Result = id, typename... Args>
Result send(id object, const char* selector, Args... args) {
    return reinterpret_cast<Result (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}
id type(const char* name) {
    return reinterpret_cast<id>(objc_getClass(name));
}
id text(std::string_view value) {
    return send(send(type("NSString"), "alloc"), "initWithBytes:length:encoding:", value.data(), value.size(), 4UL);
}
std::string utf8(id value) {
    const auto bytes = value ? send<const char*>(value, "UTF8String") : nullptr;
    return bytes ? bytes : "";
}
id data(const void* bytes, std::size_t size) {
    return send(type("NSData"), "dataWithBytes:length:", bytes, size);
}
template <typename Function>
void method(Class cls, const char* selector, Function function, const char* signature) {
    class_addMethod(cls, sel_registerName(selector), reinterpret_cast<IMP>(function), signature);
}

std::string environment(const char* name, std::string fallback) {
    const char* value = std::getenv(name);
    return value ? value : std::move(fallback);
}
std::string bundleResources() {
    return utf8(send(send(type("NSBundle"), "mainBundle"), "resourcePath"));
}

id          webView        = nullptr;
id          rootController = nullptr;
id          window         = nullptr;
std::string outDirectory;
std::string mode;
double      firstRequestMs = -1;

double sinceStart() {
    return std::chrono::duration<double, std::milli>(Clock::now() - processStart).count();
}

std::string residentMemory() {
    task_vm_info_data_t    info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return "-1";
    return std::to_string(info.phys_footprint);
}

void trace(const std::string& line) {
    std::ofstream(outDirectory + "/trace.log", std::ios::app) << sinceStart() << " ms " << line << '\n';
}

void writeFile(const std::string& name, const std::string& content) {
    std::ofstream(outDirectory + "/" + name, std::ios::binary) << content;
}

std::vector<unsigned char> pattern(std::size_t size) {
    std::vector<unsigned char> bytes(size);
    for (std::size_t index = 0; index < size; ++index)
        bytes[index] = static_cast<unsigned char>((index * 31 + 7) & 255);
    return bytes;
}

constexpr unsigned char gzipText[] = {31, 139, 8,   0,   0,   0,   0,   0,   0,   255, 11, 79,  77,  114, 43,  202, 207, 43,  81,  72,  175, 202, 44,
                                      80, 40,  207, 44,  201, 200, 47,  45,  81,  200, 75, 77,  207, 47,  201, 76,  44,  201, 204, 207, 211, 83,  8,
                                      31, 85,  50,  170, 100, 84,  201, 168, 146, 81,  37, 212, 83,  2,   0,   220, 168, 195, 193, 120, 5,   0,   0};

// ---- the scheme handler -------------------------------------------------------------------------------------------------

void respond(id                                               task,
             id                                               url,
             long                                             status,
             const std::string&                               mime,
             const std::vector<unsigned char>&                body,
             std::vector<std::pair<std::string, std::string>> headers = {}) {
    id   fields = send(type("NSMutableDictionary"), "new");
    auto put    = [&](const std::string& name, const std::string& value) {
        send<void>(fields, "setObject:forKey:", text(value), text(name));
    };
    put("Content-Type", mime);
    put("Content-Length", std::to_string(body.size()));
    put("Access-Control-Allow-Origin", "*");
    for (const auto& [name, value] : headers)
        put(name, value);
    id response = send(send(type("NSHTTPURLResponse"), "alloc"), "initWithURL:statusCode:HTTPVersion:headerFields:", url, status, text("HTTP/1.1"), fields);
    send<void>(task, "didReceiveResponse:", response);
    send<void>(task, "didReceiveData:", data(body.data(), body.size()));
    send<void>(task, "didFinish");
}

std::vector<unsigned char> fileBytes(const std::string& name) {
    std::ifstream file(bundleResources() + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::vector<unsigned char> requestBody(id request, std::string& source) {
    if (id body = send(request, "HTTPBody")) {
        source            = "HTTPBody";
        const auto  size  = send<std::size_t>(body, "length");
        const auto* bytes = send<const unsigned char*>(body, "bytes");
        return {bytes, bytes + size};
    }
    std::vector<unsigned char> collected;
    if (id stream = send(request, "HTTPBodyStream")) {
        source = "HTTPBodyStream";
        send<void>(stream, "open");
        unsigned char buffer[16384];
        for (;;) {
            const auto got = send<long>(stream, "read:maxLength:", buffer, sizeof buffer);
            if (got <= 0)
                break;
            collected.insert(collected.end(), buffer, buffer + got);
        }
        send<void>(stream, "close");
    } else
        source = "none";
    return collected;
}

void startTask(id, SEL, id, id task) {
    if (firstRequestMs < 0)
        firstRequestMs = sinceStart();
    id         request = send(task, "request");
    id         url     = send(request, "URL");
    const auto path    = utf8(send(url, "path"));
    const auto query   = utf8(send(url, "query"));
    const auto method  = utf8(send(request, "HTTPMethod"));
    trace(method + " " + path);
    if (path == "/spike.html")
        return respond(task, url, 200, "text/html; charset=utf-8", fileBytes("spike.html"));
    if (path == "/module.js")
        return respond(task, url, 200, "text/javascript", fileBytes("module.js"));
    if (path == "/gzip.txt")
        return respond(task,
                       url,
                       200,
                       "text/plain",
                       {
                           std::begin(gzipText),
                           std::end(gzipText)
        },
                       {{"Content-Encoding", "gzip"}});
    if (path == "/echo" && method == "POST") {
        std::string source;
        auto        body = requestBody(request, source);
        return respond(task,
                       url,
                       200,
                       "application/octet-stream",
                       body,
                       {
                           {"X-Body-Source",                      source},
                           {"X-Body-Length", std::to_string(body.size())}
        });
    }
    if (path == "/down") {
        const auto size = static_cast<std::size_t>(std::strtoul(query.substr(query.find('=') + 1).c_str(), nullptr, 10));
        return respond(task, url, 200, "application/octet-stream", pattern(size));
    }
    if (path == "/blob.bin") {
        const auto    all   = pattern(4096);
        const auto    range = utf8(send(request, "valueForHTTPHeaderField:", text("Range")));
        unsigned long first = 0, last = all.size() - 1;
        if (std::sscanf(range.c_str(), "bytes=%lu-%lu", &first, &last) == 2 && first <= last && last < all.size()) {
            std::vector<unsigned char> part(all.begin() + static_cast<long>(first), all.begin() + static_cast<long>(last) + 1);
            return respond(task,
                           url,
                           206,
                           "application/octet-stream",
                           part,
                           {
                               {"Content-Range", "bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" + std::to_string(all.size())}
            });
        }
        return respond(task,
                       url,
                       200,
                       "application/octet-stream",
                       all,
                       {
                           {"Accept-Ranges", "bytes"}
        });
    }
    respond(task, url, 404, "text/plain", {'n', 'o', 't', ' ', 'f', 'o', 'u', 'n', 'd'});
}
void stopTask(id, SEL, id, id) { }

// ---- the message handler, with reply ------------------------------------------------------------------------------------

struct Native {
    int               size = 0, index = 0, remaining = 0;
    std::string       expected;
    Clock::time_point begun;
    std::string       json;
};
Native    native;
const int sizesToJs[] = {16, 1024, 32768, 262144, 1048576};

void measureNext();
void completedEvaluation(id value, id) {
    if (utf8(value) != native.expected) {
        native.json += "\"error\":true,";
    }
    if (--native.remaining > 0) {
        native.begun = native.begun;  // one clock for the whole series
        send<void>(webView, "evaluateJavaScript:completionHandler:", text("spikeEcho(\"" + native.expected + "\")"), ^(id nextValue, id nextError) {
            completedEvaluation(nextValue, nextError);
        });
        return;
    }
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - native.begun).count();
    native.json += "\"" + std::to_string(native.size) + "\":{\"evaluateJavaScript_ms_per_call\":" + std::to_string(elapsed / (native.size <= 1024 ? 100 : 20))
                   + "},";
    ++native.index;
    measureNext();
}
void measureNext() {
    if (native.index == static_cast<int>(sizeof sizesToJs / sizeof *sizesToJs)) {
        writeFile("native-to-js.json", "{" + native.json + "\"mode\":\"" + mode + "\"}");
        std::fflush(stdout);
        std::exit(0);
    }
    native.size      = sizesToJs[native.index];
    native.remaining = native.size <= 1024 ? 100 : 20;
    native.expected  = std::string(static_cast<std::size_t>(native.size), 'x');
    native.begun     = Clock::now();
    send<void>(webView, "evaluateJavaScript:completionHandler:", text("spikeEcho(\"" + native.expected + "\")"), ^(id value, id error) {
        completedEvaluation(value, error);
    });
}

using Reply = void (^)(id, id);
void received(id, SEL, id, id message, Reply reply) {
    const auto name = utf8(send(message, "name"));
    id         body = send(message, "body");
    if (name != "echo")
        trace("message " + name);
    if (name == "echo") {
        reply(body, nullptr);
    } else if (name == "report") {
        auto       json  = utf8(body);
        const auto head  = json.rfind('}');
        const auto extra = ",\"native\":{\"mode\":\"" + mode + "\",\"firstResourceRequest_ms\":" + std::to_string(firstRequestMs)
                           + ",\"reportedAt_ms\":" + std::to_string(sinceStart()) + ",\"physFootprint_bytes\":" + residentMemory() + "}";
        if (head != std::string::npos)
            json.insert(head, extra);
        writeFile("report.json", json);
        reply(nullptr, nullptr);
        measureNext();
    } else {
        reply(nullptr, nullptr);
    }
}

// ---- the application ----------------------------------------------------------------------------------------------------

struct SpikeFrontend {
    static constexpr webfront::frontend::Action action{webfront::frontend::Action::keepServerRunning};
    static constexpr bool                       requiresMainThread = false;
    static void                                 initialize() { }
    static void                                 launch(std::string_view, std::string_view, std::string_view) { }
    static void                                 open(std::string_view, std::string_view) { }
    static void                                 open(std::string_view, std::string_view, std::string_view) { }
};
using LoopbackApp =
    webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>, SpikeFrontend>;
std::unique_ptr<LoopbackApp> loopback;

BOOL launched(id, SEL, id, id) {
    outDirectory              = environment("SPIKE_OUT", "/tmp");
    mode                      = environment("SPIKE_MODE", "direct");
    id          configuration = send(type("WKWebViewConfiguration"), "new");
    std::string address;
    if (mode == "direct") {
        Class handlerClass = objc_allocateClassPair(reinterpret_cast<Class>(type("NSObject")), "SpikeSchemeHandler", 0);
        class_addProtocol(handlerClass, objc_getProtocol("WKURLSchemeHandler"));
        method(handlerClass, "webView:startURLSchemeTask:", startTask, "v@:@@");
        method(handlerClass, "webView:stopURLSchemeTask:", stopTask, "v@:@@");
        objc_registerClassPair(handlerClass);
        send<void>(configuration, "setURLSchemeHandler:forURLScheme:", send(reinterpret_cast<id>(handlerClass), "new"), text("webfront"));
        address = "webfront://app/spike.html";
    } else {
        loopback = std::make_unique<LoopbackApp>(webfront::WebFrontConfig{.documentRoot = bundleResources()});
        loopback->cppFunction<std::vector<std::uint8_t>, std::vector<std::uint8_t>>("echoBytes", [](const std::vector<std::uint8_t>& bytes) {
            return bytes;
        });
        loopback->cppFunction<std::string, std::string>("echoString", [](const std::string& value) {
            return value;
        });
        loopback->start("spike.html");
        address = "http://127.0.0.1:" + std::string(loopback->port()) + "/spike.html";
    }
    Class handlerClass = objc_allocateClassPair(reinterpret_cast<Class>(type("NSObject")), "SpikeMessageHandler", 0);
    class_addProtocol(handlerClass, objc_getProtocol("WKScriptMessageHandlerWithReply"));
    method(handlerClass, "userContentController:didReceiveScriptMessage:replyHandler:", received, "v@:@@@?");
    objc_registerClassPair(handlerClass);
    id handler = send(reinterpret_cast<id>(handlerClass), "new");
    id manager = send(configuration, "userContentController");
    for (const char* name : {"echo", "report"})
        send<void>(manager, "addScriptMessageHandlerWithReply:contentWorld:name:", handler, send(type("WKContentWorld"), "pageWorld"), text(name));
    const CGRect bounds = send<CGRect>(send(type("UIScreen"), "mainScreen"), "bounds");
    webView             = send(send(type("WKWebView"), "alloc"), "initWithFrame:configuration:", bounds, configuration);
    if (send<BOOL>(webView, "respondsToSelector:", sel_registerName("setInspectable:")))
        send<void>(webView, "setInspectable:", static_cast<BOOL>(true));
    id controller = send(type("UIViewController"), "new");
    send<void>(controller, "setView:", webView);
    rootController = controller;
    send<void>(webView, "loadRequest:", send(type("NSURLRequest"), "requestWithURL:", send(type("NSURL"), "URLWithString:", text(address))));
    return true;
}

// Since the SDK of iOS 26 an application must adopt the scene lifecycle: without a scene manifest and a scene delegate UIKit
// stops the process when the first scene connects. The window belongs to the scene, so it is made here.
void sceneConnected(id, SEL, id scene, id, id) {
    window = send(send(type("UIWindow"), "alloc"), "initWithWindowScene:", scene);
    send<void>(window, "setRootViewController:", rootController);
    send<void>(window, "makeKeyAndVisible");
}

}  // namespace

int main(int argc, char** argv) {
    Class delegateClass = objc_allocateClassPair(reinterpret_cast<Class>(type("NSObject")), "SpikeDelegate", 0);
    class_addProtocol(delegateClass, objc_getProtocol("UIApplicationDelegate"));
    method(delegateClass, "application:didFinishLaunchingWithOptions:", launched, "B@:@@");
    objc_registerClassPair(delegateClass);
    Class sceneClass = objc_allocateClassPair(reinterpret_cast<Class>(type("NSObject")), "SpikeSceneDelegate", 0);
    class_addProtocol(sceneClass, objc_getProtocol("UIWindowSceneDelegate"));
    method(sceneClass, "scene:willConnectToSession:options:", sceneConnected, "v@:@@@");
    objc_registerClassPair(sceneClass);
    return UIApplicationMain(argc, argv, nullptr, text("SpikeDelegate"));
}
