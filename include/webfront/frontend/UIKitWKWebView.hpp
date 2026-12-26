// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — frontend
// Role: The iOS and iPadOS frontend: a WKWebView in a UIKit view controller, loaded through its scheme, bridged without a socket.
// Thread: ui-loop | Alloc: unrestricted
// LLM: optional (WEBFRONT_EMBED_UIKIT); the system owns the main loop, open() returns once the view is attached, never runs or closes a loop

#pragma once

#include "../ApplicationOrigin.hpp"
#include "../ContentPolicy.hpp"
#include "../Platform.hpp"
#include "../tooling/Logger.hpp"
#include "../ViewAssociation.hpp"
#include "Action.hpp"
#include "DirectBridge.hpp"
#include "DirectResources.hpp"
#include "EmbeddedFrontend.hpp"
#include "NativeWindow.hpp"
#include "ScriptDialogs.hpp"
#include "UIExecutor.hpp"
#include "Url.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS && !defined(_WIN32)
    #include "ObjCRuntime.hpp"

    #include <Block.h>
    #include <CoreGraphics/CGGeometry.h>
    #include <dispatch/dispatch.h>
    #include <objc/message.h>
    #include <objc/runtime.h>
    #include <pthread.h>

namespace webfront::frontend::detail::uikit {

using objc::addMethod;
using objc::Object;
using objc::send;
using objc::text;
using objc::type;
using objc::utf8;

struct Session;

/// The view controller of the host application that holds the page (UIKitWKWebViewFrontend::attachTo).
inline id       container = nullptr;
inline Session* current   = nullptr;

inline Session* sessionOf(id object) noexcept {
    void* pointer = nullptr;
    object_getInstanceVariable(object, "webfrontSession", &pointer);
    return static_cast<Session*>(pointer);
}

template <typename Configure>
Class registerClass(const char* name, Configure configure, const char* base = "NSObject") {
    if (auto existing = objc_lookUpClass(name))
        return existing;
    auto created = objc_allocateClassPair(reinterpret_cast<Class>(type(base)), name, 0);
    if (!created)
        throw std::runtime_error(std::string("UIKit: cannot register ") + name);
    class_addIvar(created, "webfrontSession", sizeof(void*), static_cast<std::uint8_t>(alignof(void*) == 8 ? 3 : 2), "^v");
    try {
        configure(created);
    } catch (...) {
        objc_disposeClassPair(created);
        throw;
    }
    objc_registerClassPair(created);
    return created;
}

/// Runs `work` on the main queue, from any thread.
inline void onMainQueue(std::function<void()> work) {
    dispatch_async_f(
        dispatch_get_main_queue(),
        new std::function<void()>(std::move(work)),
        +[](void* context) {
            std::unique_ptr<std::function<void()>> job(static_cast<std::function<void()>*>(context));
            (*job)();
        });
}

/// The tasks of the scheme the engine has not stopped, shared with the answers still in flight: an answer for a task that was
/// stopped (or whose session ended) is dropped, never given to the engine, which forbids it after stopURLSchemeTask.
struct TaskBook {
    std::set<id> live;
};

/// The origin the engine reports for a frame ("webfront://app"; an opaque origin is empty).
inline std::string originOf(id frame) {
    const auto origin   = send(frame, "securityOrigin");
    const auto protocol = utf8(send(origin, "protocol"));
    const auto host     = utf8(send(origin, "host"));
    if (protocol.empty() || host.empty())
        return {};
    const auto port = send<long>(origin, "port");
    return protocol + "://" + host + (port > 0 ? ":" + std::to_string(port) : "");
}

struct Session {
    ViewOptions                          options;
    webfront::detail::BoundContentPolicy policy;
    std::string                          url;
    std::shared_ptr<DirectResources>     resources;
    std::shared_ptr<DirectBridge>        bridge;
    std::shared_ptr<TaskBook>            tasks         = std::make_shared<TaskBook>();
    id                                   webView       = nullptr;
    id                                   controller    = nullptr;
    id                                   schemeHandler = nullptr, messageHandler = nullptr, navigationDelegate = nullptr;
    id                                   parent = nullptr;     // what receives the web view; the view of the controller when null
    std::string                          channelName;
    bool                                 transparent = false;  // over a native scene, which shows through (UIKitSurface.hpp)
    bool                                 closed      = false;

    Session(std::string address, ViewOptions given) : options(std::move(given)), policy(address, options.contentPolicy), url(std::move(address)) { }
    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;

    void create(id host) {
        if (!options.launch.direct)
            throw std::logic_error("UIKitWKWebViewFrontend: iOS pages come from the application's own scheme; set WebFrontConfig::directView "
                                   "(the HTTP path needs a listening socket, which this frontend does not give a page by default)");
        const auto toMain = [](std::function<void()> work) {
            onMainQueue(std::move(work));
        };
        resources = std::make_shared<DirectResources>(options.launch.direct, toMain);
        if (options.launch.direct->openBridge)
            bridge = DirectBridge::create(options.launch.direct, toMain);

        id configuration   = send(type("WKWebViewConfiguration"), "new");
        schemeHandler      = send(reinterpret_cast<id>(schemeHandlerClass()), "new");
        messageHandler     = send(reinterpret_cast<id>(messageHandlerClass()), "new");
        navigationDelegate = send(reinterpret_cast<id>(navigationDelegateClass()), "new");
        for (id handler : {schemeHandler, messageHandler, navigationDelegate})
            object_setInstanceVariable(handler, "webfrontSession", this);
        // An iPhone otherwise plays a <video> only in full screen, and refuses the play() of a page: NotAllowedError, even muted and playsinline.
        send<void>(configuration, "setAllowsInlineMediaPlayback:", static_cast<BOOL>(true));

        {
            Object scheme(text(webfront::detail::directScheme));
            send<void>(configuration, "setURLSchemeHandler:forURLScheme:", schemeHandler, scheme.get());
        }
        id manager = send(configuration, "userContentController");
        if (bridge) {
            // WebKit lists no handlers for a page to read: the name is the proof that the script gave it, and only the main
            // document of the direct origin is given the script.
            channelName = "wf" + webfront::detail::newViewSecret().substr(0, 32);
            Object name(text(channelName));
            send<void>(manager, "addScriptMessageHandlerWithReply:contentWorld:name:", messageHandler, send(type("WKContentWorld"), "pageWorld"), name.get());
            addScript(manager, DirectBridge::channelScript(channelName, webfront::detail::directOrigin));
        }
        addScript(manager, webfront::detail::viewSecretScript(options.launch.secret, options.launch.origin));

        if (!parent)
            parent = send(host, "view");
        const CGRect bounds = send<CGRect>(parent, "bounds");
        webView             = send(send(type("WKWebView"), "alloc"), "initWithFrame:configuration:", bounds, configuration);
        send<void>(configuration, "release");
        send<void>(webView, "setNavigationDelegate:", navigationDelegate);
        send<void>(webView, "setUIDelegate:", navigationDelegate);  // one object answers both protocols
        send<void>(webView, "setAllowsBackForwardNavigationGestures:", static_cast<BOOL>(true));
        if (send<BOOL>(webView, "respondsToSelector:", sel_registerName("setInspectable:")))
            send<void>(webView, "setInspectable:", static_cast<BOOL>(options.contentPolicy.devToolsEnabled));
        send<void>(webView, "setAutoresizingMask:", static_cast<unsigned long>(2 | 16));  // flexible width and height
        if (transparent) {
            const id clear = send(type("UIColor"), "clearColor"), scroller = send(webView, "scrollView");
            send<void>(webView, "setOpaque:", static_cast<BOOL>(false));
            for (id each : {webView, scroller})
                send<void>(each, "setBackgroundColor:", clear);
            // A point of the page is the same point of the scene: no inset, and no page that slides off it. env(safe-area-inset-*) tells the bars.
            send<void>(scroller, "setContentInsetAdjustmentBehavior:", 2L);  // UIScrollViewContentInsetAdjustmentNever
            send<void>(scroller, "setBounces:", static_cast<BOOL>(false));
        }
        controller = host;
        send<void>(parent, "addSubview:", webView);
    }

    static void addScript(id manager, const std::string& source) {
        if (source.empty())
            return;
        Object code(text(source));
        id     script = send(send(type("WKUserScript"), "alloc"), "initWithSource:injectionTime:forMainFrameOnly:", code.get(), 0L, static_cast<BOOL>(true));
        send<void>(manager, "addUserScript:", script);
        send<void>(script, "release");
    }

    void load() {
        Object address(text(url));
        id     request = send(type("NSURLRequest"), "requestWithURL:", send(type("NSURL"), "URLWithString:", address.get()));
        send<void>(webView, "loadRequest:", request);
    }

    /// Ends the session: nothing the page or the application sends reaches the other side any more. Idempotent.
    void close() noexcept {
        if (std::exchange(closed, true))
            return;
        tasks->live.clear();
        dismissDialogs();
        if (bridge)
            bridge->close();
        if (resources)
            resources->close();
        if (webView) {
            send<void>(webView, "setNavigationDelegate:", static_cast<id>(nullptr));
            send<void>(webView, "setUIDelegate:", static_cast<id>(nullptr));
            send<void>(webView, "stopLoading");
            send<void>(webView, "removeFromSuperview");
            if (!channelName.empty()) {
                Object name(text(channelName));
                send<void>(send(send(webView, "configuration"), "userContentController"),
                           "removeScriptMessageHandlerForName:contentWorld:",
                           name.get(),
                           send(type("WKContentWorld"), "pageWorld"));
            }
            send<void>(send(send(webView, "configuration"), "userContentController"), "removeAllUserScripts");
            send<void>(webView, "release");
            webView = nullptr;
        }
        for (id* handler : {&schemeHandler, &messageHandler, &navigationDelegate}) {
            if (*handler) {
                object_setInstanceVariable(*handler, "webfrontSession", nullptr);
                send<void>(*handler, "release");
                *handler = nullptr;
            }
        }
    }

    // ---- WKURLSchemeHandler ---------------------------------------------------------------------------------------------

    void startTask(id task) {
        const auto fail = [task](const char* reason) {
            Object domain(text("webfront-direct"));
            Object description(text(reason));
            Object key(text("NSLocalizedDescriptionKey"));
            id     info  = send(type("NSDictionary"), "dictionaryWithObject:forKey:", description.get(), key.get());
            id     error = send(type("NSError"), "errorWithDomain:code:userInfo:", domain.get(), 1L, info);
            send<void>(task, "didFailWithError:", error);
        };
        id         request = send(task, "request");
        const auto target  = DirectResources::targetOf(utf8(send(send(request, "URL"), "absoluteString")));
        if (!target || closed)
            return fail("Not a resource of this application");
        http::InternalRequest asked;
        if (const auto method = utf8(send(request, "HTTPMethod")); !method.empty())
            asked.method = method;
        asked.target = *target;
        asked.host   = resources->host();
        if (id fields = send(request, "allHTTPHeaderFields")) {
            id keys = send(fields, "allKeys");
            for (unsigned long index = 0, count = send<unsigned long>(keys, "count"); index < count; ++index) {
                id key = send(keys, "objectAtIndex:", index);
                asked.headers.emplace_back(utf8(key), utf8(send(fields, "objectForKey:", key)));
            }
        }
        constexpr std::size_t limit = 64 * 1024 * 1024;
        if (id body = send(request, "HTTPBody")) {
            const auto size = send<unsigned long>(body, "length");
            if (size > limit)
                return fail("Request body too large");
            asked.body.assign(send<const char*>(body, "bytes"), size);
        } else if (id stream = send(request, "HTTPBodyStream")) {
            send<void>(stream, "open");
            char buffer[16384];
            for (;;) {
                const auto count = send<long>(stream, "read:maxLength:", buffer, sizeof buffer);
                if (count <= 0)
                    break;
                asked.body.append(buffer, static_cast<std::size_t>(count));
                if (asked.body.size() > limit) {
                    send<void>(stream, "close");
                    return fail("Request body too large");
                }
            }
            send<void>(stream, "close");
        }
        send<void>(task, "retain");
        tasks->live.insert(task);
        resources->ask(std::move(asked), [book = tasks, task, fail](std::optional<http::InternalResponse> response) {
            Object     pool(send(type("NSAutoreleasePool"), "new"));
            const bool alive = book->live.erase(task) == 1;  // false: the engine stopped the task, or the session ended
            if (alive) {
                if (response)
                    finish(task, *response);
                else
                    fail("The application did not answer");
            }
            send<void>(task, "release");
        });
    }

    static void finish(id task, const http::InternalResponse& response) {
        id fields = send(type("NSMutableDictionary"), "dictionary");
        // A HEAD answer has no body and tells the length the GET would have: that one is the server's, kept as it is.
        const bool head = utf8(send(send(task, "request"), "HTTPMethod")) == "HEAD";
        for (const auto& [name, value] : response.headers) {
            // The framing of the internal connection is not the engine's business; the length is set below.
            if ((!head && http::InternalResponse::sameField(name, "Content-Length")) || http::InternalResponse::sameField(name, "Connection")
                || http::InternalResponse::sameField(name, "Keep-Alive") || http::InternalResponse::sameField(name, "Transfer-Encoding"))
                continue;
            Object field(text(name)), content(text(value));
            send<void>(fields, "setObject:forKey:", content.get(), field.get());
        }
        if (!head) {
            Object field(text("Content-Length")), content(text(std::to_string(response.body.size())));
            send<void>(fields, "setObject:forKey:", content.get(), field.get());
        }
        Object version(text("HTTP/1.1"));
        id     http = send(send(type("NSHTTPURLResponse"), "alloc"),
                           "initWithURL:statusCode:HTTPVersion:headerFields:",
                           send(send(task, "request"), "URL"),
                           static_cast<long>(response.status),
                           version.get(),
                           fields);
        send<void>(task, "didReceiveResponse:", http);
        send<void>(http, "release");
        send<void>(task, "didReceiveData:", send(type("NSData"), "dataWithBytes:length:", response.body.data(), response.body.size()));
        send<void>(task, "didFinish");
    }

    // ---- WKScriptMessageHandlerWithReply --------------------------------------------------------------------------------

    /// A message of the page: answered now or, for a request that waits, when the application has something for the page.
    void receive(id message, void (^reply)(id, id)) {
        const auto refuse = [](void (^answer)(id, id), const char* why) {
            Object reason(text(why));
            answer(nullptr, reason.get());
        };
        // The content world is no check of origin: only the main frame of the direct origin is the application's page.
        id frame = send(message, "frameInfo");
        if (closed || !bridge || !send<BOOL>(frame, "isMainFrame") || originOf(frame) != webfront::detail::directOrigin)
            return refuse(reply, "The bridge is not offered to this frame");
        id body = send(message, "body");
        if (!send<BOOL>(body, "isKindOfClass:", type("NSString")))
            return refuse(reply, "The bridge carries strings");
        // The block is copied, answered once, released: a request that waits outlives this call.
        struct Held {
            void (^block)(id, id);
            explicit Held(void (^given)(id, id)) : block(Block_copy(given)) { }
            Held(const Held&)            = delete;
            Held& operator=(const Held&) = delete;
            ~Held() {
                Block_release(block);
            }
        };
        auto held     = std::make_shared<Held>(reply);
        auto answered = std::make_shared<bool>(false);
        // The message holds NUL characters (a byte of the bridge is one character): UTF8String would stop at the first.
        id         encoded = send(body, "dataUsingEncoding:", 4UL);
        const auto bytes   = encoded ? std::string(send<const char*>(encoded, "bytes"), send<unsigned long>(encoded, "length")) : std::string{};
        bridge->posted(bytes, [held, answered](std::string value) {
            if (std::exchange(*answered, true))
                return;
            Object pool(send(type("NSAutoreleasePool"), "new"));
            Object string(text(value));
            held->block(string.get(), nullptr);
        });
    }

    // ---- WKNavigationDelegate -------------------------------------------------------------------------------------------

    void navigationAction(id action, void (^decision)(long)) noexcept {
        long allowed = 0;  // WKNavigationActionPolicyCancel
        try {
            id         frame       = send(action, "targetFrame");
            id         destination = send(send(action, "request"), "URL");
            const auto address     = utf8(send(destination, "absoluteString"));
            if (frame && !send<BOOL>(frame, "isMainFrame"))
                allowed = 1;  // a frame inside the page: its content is judged by its origin when it posts
            else if (frame && policy.allowsNavigation(address))
                allowed = 1;
            else if (const auto scheme = utf8(send(destination, "scheme")); scheme == "http" || scheme == "https" || scheme == "mailto" || scheme == "tel")
                openExternally(destination);  // what is not the application's goes to the system, never into its window
        } catch (...) { }
        decision(allowed);
    }

    // ---- WKUIDelegate: alert, confirm and prompt --------------------------------------------------------------------------

    /// `answer` runs exactly once: with a dismissed answer when the frame is not the application's, when the window cannot show a box, or
    /// when the session closes. A box is a UIAlertController presented by the view controller of the scene.
    using DialogAnswer = std::shared_ptr<std::function<void(ScriptDialogAnswer)>>;
    struct PendingDialog {
        id           alert;
        DialogAnswer answer;
    };
    std::vector<PendingDialog> dialogs;  // the boxes on screen, answered dismissed if the session closes first

    /// Answers once: the box's action, the closing session and a refused presentation all reach here, and the first one wins.
    static void settle(const DialogAnswer& answer, ScriptDialogAnswer reply) noexcept {
        if (answer && *answer)
            try {
                std::exchange(*answer, nullptr)(std::move(reply));
            } catch (...) { }
    }

    void forgetDialog(id alert) noexcept {
        std::erase_if(dialogs, [alert](const PendingDialog& pending) {
            return pending.alert == alert;
        });
    }

    void runScriptDialog(ScriptDialog dialog, id frame, std::function<void(ScriptDialogAnswer)> answer) noexcept {
        const auto shared = std::make_shared<std::function<void(ScriptDialogAnswer)>>(std::move(answer));
        try {
            if (closed || !policy.isApplicationOrigin(utf8(send(send(send(frame, "request"), "URL"), "absoluteString"))))
                return settle(shared, {});
            if (options.answerScriptDialog)
                return settle(shared, options.answerScriptDialog(dialog));
            // No window on screen, or a controller already presented: a box could not be shown, and the page would wait for ever.
            if (!controller || !send(send(controller, "view"), "window") || send(controller, "presentedViewController"))
                return settle(shared, {});
            Object message(text(dialog.message));
            id     alert     = send(type("UIAlertController"), "alertControllerWithTitle:message:preferredStyle:", static_cast<id>(nullptr), message.get(), 1L);
            auto   fieldText = std::make_shared<std::function<std::string()>>([] {
                return std::string{};
            });
            if (dialog.kind == ScriptDialog::Kind::prompt) {
                const std::string initial = dialog.defaultText;
                send<void>(alert, "addTextFieldWithConfigurationHandler:", ^(id field) {
                    Object value(text(initial));
                    send<void>(field, "setText:", value.get());
                });
                *fieldText = [alert] {
                    return utf8(send(send(send(alert, "textFields"), "firstObject"), "text"));
                };
            }
            const auto add = [&](const char* title, long style, bool accepts) {
                Object label(text(title));
                id     action = send(type("UIAlertAction"), "actionWithTitle:style:handler:", label.get(), style, ^(id) {
                    ScriptDialogAnswer reply;
                    reply.accepted = accepts;
                    if (accepts && dialog.kind == ScriptDialog::Kind::prompt)
                        reply.text = (*fieldText)();
                    forgetDialog(alert);  // the session outlives its boxes: close() dismisses and answers them first
                    settle(shared, std::move(reply));
                });
                send<void>(alert, "addAction:", action);
            };
            add("OK", 0L, true);
            if (dialog.kind != ScriptDialog::Kind::alert)
                add("Cancel", 1L, false);
            dialogs.push_back({alert, shared});
            send<void>(controller, "presentViewController:animated:completion:", alert, static_cast<BOOL>(true), static_cast<id>(nullptr));
            if (send(controller, "presentedViewController") != alert) {  // UIKit refused it: no action will ever run
                forgetDialog(alert);
                settle(shared, {});
            }
        } catch (...) {
            settle(shared, {});
        }
    }

    /// Closing the session answers the boxes still on screen as dismissed and removes them.
    void dismissDialogs() noexcept {
        auto pending = std::move(dialogs);
        dialogs.clear();
        for (auto& dialog : pending) {
            try {
                send<void>(dialog.alert, "dismissViewControllerAnimated:completion:", static_cast<BOOL>(false), static_cast<id>(nullptr));
            } catch (...) { }
            settle(dialog.answer, {});
        }
    }

    // ---- what the page cannot show ------------------------------------------------------------------------------------------

    /// WebKit starts no WKDownload for a response of an application scheme, so a main-frame response that asks to be saved
    /// (`Content-Disposition: attachment`) or that the engine cannot show is cancelled and said: the page saves with `fetch` and a Blob.
    static long responsePolicy(id navigationResponse) noexcept {
        try {
            if (!send<BOOL>(navigationResponse, "isForMainFrame"))
                return 1;
            bool     attachment = false;
            const id response   = send(navigationResponse, "response");
            if (send<BOOL>(response, "isKindOfClass:", type("NSHTTPURLResponse"))) {
                Object field(text("Content-Disposition"));
                if (id value = send(send(response, "allHeaderFields"), "objectForKey:", field.get())) {
                    auto disposition = utf8(value);
                    for (auto& character : disposition)
                        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
                    attachment = disposition.starts_with("attachment");
                }
            }
            if (!attachment && send<BOOL>(navigationResponse, "canShowMIMEType"))
                return 1;
            log::warn("UIKitWKWebViewFrontend: a navigation to a download was refused; fetch it and save a Blob from the page");
            return 0;
        } catch (...) {
            return 0;
        }
    }

    static void openExternally(id destination) {
        id application = send(type("UIApplication"), "sharedApplication");
        send<void>(application, "openURL:options:completionHandler:", destination, send(type("NSDictionary"), "dictionary"), static_cast<id>(nullptr));
    }

    void processTerminated() noexcept {
        if (bridge)
            bridge->documentGone();
        tasks->live.clear();
        if (detail::reloadsAfterWebProcessLoss(options.webProcessLost, "the web content process ended"))
            send<void>(webView, "reload");
    }

    // ---- the classes ----------------------------------------------------------------------------------------------------

    static Class schemeHandlerClass() {
        return registerClass("WebFrontUIKitSchemeHandler", [](Class cls) {
            class_addProtocol(cls, objc_getProtocol("WKURLSchemeHandler"));
            addMethod(
                cls,
                "webView:startURLSchemeTask:",
                +[](id self, SEL, id, id task) {
                    if (auto* s = sessionOf(self))
                        s->startTask(task);
                },
                "v@:@@");
            addMethod(
                cls,
                "webView:stopURLSchemeTask:",
                +[](id self, SEL, id, id task) {
                    if (auto* s = sessionOf(self))
                        s->tasks->live.erase(task);
                },
                "v@:@@");
        });
    }

    static Class messageHandlerClass() {
        return registerClass("WebFrontUIKitMessageHandler", [](Class cls) {
            class_addProtocol(cls, objc_getProtocol("WKScriptMessageHandlerWithReply"));
            addMethod(
                cls,
                "userContentController:didReceiveScriptMessage:replyHandler:",
                +[](id self, SEL, id, id message, void (^reply)(id, id)) {
                    try {
                        if (auto* s = sessionOf(self))
                            return s->receive(message, reply);
                    } catch (...) { }
                    Object why(text("The bridge is closed"));
                    reply(nullptr, why.get());
                },
                "v@:@@@?");
        });
    }

    static Class navigationDelegateClass() {
        return registerClass("WebFrontUIKitNavigationDelegate", [](Class cls) {
            class_addProtocol(cls, objc_getProtocol("WKNavigationDelegate"));
            class_addProtocol(cls, objc_getProtocol("WKUIDelegate"));
            // JavaScript dialogs: without these WebKit answers nothing and the page's call does not return.
            addMethod(
                cls,
                "webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:",
                +[](id self, SEL, id, id message, id frame, void (^completion)()) {
                    auto handler = Block_copy(completion);
                    auto done    = [handler](ScriptDialogAnswer) {
                        handler();
                        Block_release(handler);
                    };
                    if (auto* s = sessionOf(self))
                        s->runScriptDialog({ScriptDialog::Kind::alert, utf8(message), {}}, frame, done);
                    else
                        done({});
                },
                "v@:@@@@?");
            addMethod(
                cls,
                "webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:",
                +[](id self, SEL, id, id message, id frame, void (^completion)(BOOL)) {
                    auto handler = Block_copy(completion);
                    auto done    = [handler](ScriptDialogAnswer reply) {
                        handler(static_cast<BOOL>(reply.accepted));
                        Block_release(handler);
                    };
                    if (auto* s = sessionOf(self))
                        s->runScriptDialog({ScriptDialog::Kind::confirm, utf8(message), {}}, frame, done);
                    else
                        done({});
                },
                "v@:@@@@?");
            addMethod(
                cls,
                "webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:",
                +[](id self, SEL, id, id message, id defaultText, id frame, void (^completion)(id)) {
                    auto handler = Block_copy(completion);
                    auto done    = [handler](ScriptDialogAnswer reply) {
                        Object value(reply.accepted ? text(reply.text) : nullptr);
                        handler(value.get());  // nil is the prompt's null
                        Block_release(handler);
                    };
                    if (auto* s = sessionOf(self))
                        s->runScriptDialog({ScriptDialog::Kind::prompt, utf8(message), defaultText ? utf8(defaultText) : std::string{}}, frame, done);
                    else
                        done({});
                },
                "v@:@@@@@?");
            addMethod(
                cls,
                "webView:decidePolicyForNavigationResponse:decisionHandler:",
                +[](id, SEL, id, id navigationResponse, void (^decision)(long)) {
                    decision(responsePolicy(navigationResponse));
                },
                "v@:@@@?");
            addMethod(
                cls,
                "webView:decidePolicyForNavigationAction:decisionHandler:",
                +[](id self, SEL, id, id action, void (^decision)(long)) {
                    if (auto* s = sessionOf(self))
                        s->navigationAction(action, decision);
                    else
                        decision(0);
                },
                "v@:@@@?");
            for (const char* selector : {"webView:didFailNavigation:withError:", "webView:didFailProvisionalNavigation:withError:"})
                addMethod(
                    cls,
                    selector,
                    +[](id, SEL, id, id, id error) {
                        log::warn("UIKitWKWebViewFrontend: the page did not load: " + utf8(send(error, "localizedDescription")));
                    },
                    "v@:@@@");
            addMethod(
                cls,
                "webViewWebContentProcessDidTerminate:",
                +[](id self, SEL, id) {
                    if (auto* s = sessionOf(self))
                        s->processTerminated();
                },
                "v@:@");
        });
    }
};

inline void requireMainThread() {
    if (!pthread_main_np())
        throw std::runtime_error("UIKitWKWebViewFrontend: call show() on the main thread");
}

inline void initialize() {
    requireMainThread();
    struct Version {
        long major, minor, patch;
    };
    Object pool(send(type("NSAutoreleasePool"), "new"));
    if (!send<BOOL>(send(type("NSProcessInfo"), "processInfo"), "isOperatingSystemAtLeastVersion:", Version{16, 4, 0}))
        throw std::runtime_error("UIKitWKWebViewFrontend: iOS or iPadOS 16.4 or newer is required");
}

/// The scenes' sessions live until the application closes them (or the process ends): open() returns once the first view is attached.
/// A scene is one view and, for the bridge, one `UI`; what the first one was opened with serves the others.
inline std::vector<std::unique_ptr<Session>> live;
inline ViewOptions                           defaults;
inline std::function<void(int)>              lifecycleObserver;                      // a Lifecycle, told on the main thread
inline bool                                  lifecycleObserving = false;
inline constexpr unsigned long               noBackgroundTask   = ~0UL;              // UIBackgroundTaskInvalid
inline unsigned long                         backgroundTask     = noBackgroundTask;  // a UIBackgroundTaskIdentifier
inline std::string                           openedAddress, openedPort;
inline ViewOptions                           openedOptions;

/// Registers once the observers of the application's notifications; `tell` receives a `Lifecycle` as an int, on the main thread.
inline void observeSystem(std::function<void(int)> tell) {
    static std::function<void(int)> told;
    told = std::move(tell);
    if (std::exchange(lifecycleObserving, true))
        return;
    const auto center = send(type("NSNotificationCenter"), "defaultCenter");
    const auto watch  = [center](const char* name, void (^handle)(id)) {
        Object notification(text(name));
        send(center,
             "addObserverForName:object:queue:usingBlock:",
             notification.get(),
             static_cast<id>(nullptr),
             send(type("NSOperationQueue"), "mainQueue"),
             handle);
    };
    const auto application = [] {
        return send(type("UIApplication"), "sharedApplication");
    };
    watch("UIApplicationDidEnterBackgroundNotification", ^(id) {
        if (backgroundTask == noBackgroundTask) {
            Object name(text("WebFront"));
            backgroundTask = send<unsigned long>(application(), "beginBackgroundTaskWithName:expirationHandler:", name.get(), ^{
                send<void>(application(), "endBackgroundTask:", backgroundTask);
                backgroundTask = noBackgroundTask;
            });
        }
        told(static_cast<int>(0));
    });
    watch("UIApplicationWillEnterForegroundNotification", ^(id) {
        if (backgroundTask != noBackgroundTask) {
            send<void>(application(), "endBackgroundTask:", backgroundTask);
            backgroundTask = noBackgroundTask;
        }
        told(1);
    });
    watch("UIApplicationDidReceiveMemoryWarningNotification", ^(id) { told(2); });
    watch("UIApplicationWillTerminateNotification", ^(id) { told(3); });
}

inline Session* sceneOf(id controller) {
    for (auto& session : live)
        if (session->controller == controller)
            return session.get();
    return nullptr;
}

}  // namespace webfront::frontend::detail::uikit
#endif

namespace webfront::frontend {

/// What the system did to the application, told to `UIKitWKWebViewFrontend::observeLifecycle()` on the main thread.
enum class Lifecycle : int {
    background,     ///< No scene is on screen any more: the system may suspend the process soon (a background task is held meanwhile).
    foreground,     ///< The application returns to the screen: its views and connections are those it left.
    memoryWarning,  ///< The system asks for memory: release what the application can compute again.
    terminating,    ///< The system ends the process: the views have been closed, their connections failed as lost ones.
};

/**
 * @brief The iOS and iPadOS frontend (ADR-017, ADR-033): the page of the application in a WKWebView that a UIKit view
 * controller of the host holds, without any listening socket.
 *
 * The system owns the main loop: `show()` attaches the view and returns (the server stays up until the application stops it),
 * and `requestClose()` removes the view. Give the view controller with attachTo() before `show()`, on the main thread, from a
 * scene's `scene:willConnectToSession:options:` or later. The application needs `WebFrontConfig::directView`; its pages and
 * bridge go through the engine's own scheme and message channel (`webfront://app`, one message handler only the main document
 * of that origin is given).
 */
struct UIKitWKWebViewFrontend : EmbeddedFrontend<UIKitWKWebViewFrontend> {
    static constexpr Action           action             = Action::keepServerRunning;
    static constexpr bool             requiresMainThread = true;
    static constexpr bool             secondaryWindows   = false;
    static constexpr bool             directViews        = true;
    static constexpr std::string_view name               = "UIKitWKWebViewFrontend";
    static constexpr std::string_view enable             = "Configure for iOS with -DWEBFRONT_EMBED_UIKIT=ON";
    using Host                                           = UIKitWKWebViewFrontend;
    using Options                                        = ViewOptions;
#if defined(WEBFRONT_EMBED_UIKIT) && WEBFRONT_TARGET_IOS && !defined(_WIN32)
    static constexpr bool compiled = true;

    /// Gives the view controller whose view receives the page (an `UIViewController*`, from the main thread). The controller
    /// must outlive the session; closing the session removes the page and keeps the controller.
    static void attachTo(void* viewController) {
        detail::uikit::requireMainThread();
        detail::uikit::container = static_cast<id>(viewController);
    }

    /// The options of the views opened without any (for instance `webProcessLost`); set before `show()`.
    static void setDefaultOptions(const Options& options) {
        detail::uikit::defaults = options;
    }
    static Options defaultOptions() {
        return detail::uikit::defaults;
    }

    /**
     * @brief Tells `observer` about the system's lifecycle events, on the main thread, until the process ends; replaces the former observer.
     *
     * Suspension needs no reconnection of the bridge (it crosses no socket): the pages and their connections are those the application left.
     * What the system may do while suspended is end the web content process, told by `ViewOptions::webProcessLost`, and the process itself
     * (`terminating`). `background` holds a background task (the system gives a few seconds) that ends at `foreground` or at its expiry, so
     * that the observer can stop and join what the application owns (`app.shutdown()` or its own tasks) before the suspension.
     */
    static void observeLifecycle(std::function<void(Lifecycle)> observer) {
        detail::uikit::requireMainThread();
        detail::uikit::lifecycleObserver = [observer = std::move(observer)](int event) {
            if (observer)
                observer(static_cast<Lifecycle>(event));
        };
        detail::uikit::observeSystem([](int event) {
            if (event == static_cast<int>(Lifecycle::terminating))
                closeNative({});
            if (detail::uikit::lifecycleObserver)
                detail::uikit::lifecycleObserver(event);
        });
    }

    static void initializeNative() {
        detail::uikit::initialize();
    }
    static void openNative(std::string_view address, std::string_view port, std::string_view file, const Options& options) {
        using namespace detail::uikit;
        initialize();
        if (!container)
            throw std::logic_error("UIKitWKWebViewFrontend: call attachTo(viewController) before show()");
        if (!live.empty())
            throw std::logic_error("UIKitWKWebViewFrontend: a session is already open; further scenes use openScene()");
        Object pool(send(type("NSAutoreleasePool"), "new"));
        auto   session = std::make_unique<Session>(detail::applicationUrl(address, port, file, options.launch.origin), options);
        session->create(container);
        auto& host = uiExecutorHostOf<UIKitWKWebViewFrontend>();
        host.attach([&host] {
            onMainQueue([&host] {
                host.drain();
            });
        });
        try {
            nativeWindowHostOf<UIKitWKWebViewFrontend>().publish({.kind = NativeWindowKind::uikit, .pointer = session->webView, .portalParent = { }});
            session->load();
        } catch (...) {
            nativeWindowHostOf<UIKitWKWebViewFrontend>().retract();
            host.close();
            session->close();
            throw;
        }
        openedAddress = std::string(address);
        openedPort    = std::string(port);
        openedOptions = options;
        live.push_back(std::move(session));
    }
    static void closeNative(const NativeWindowHandle&) {
        using namespace detail::uikit;
        if (live.empty())
            return;
        nativeWindowHostOf<UIKitWKWebViewFrontend>().retract();
        uiExecutorHostOf<UIKitWKWebViewFrontend>().close();
        for (auto& session : live)
            session->close();
        live.clear();
    }

    /// Shows `page` in the view controller of another scene (an `UIViewController*`, from the main thread, while the first page is
    /// open): one more view, and one more `UI` for the application, independent of the others (iPad windows). The controller must
    /// outlive the scene; call closeScene() when its scene disconnects.
    static void openScene(void* viewController, std::string_view page) {
        using namespace detail::uikit;
        requireMainThread();
        const auto host = static_cast<id>(viewController);
        if (live.empty())
            throw std::logic_error("UIKitWKWebViewFrontend: show() the first page before opening another scene");
        if (!host || sceneOf(host))
            throw std::logic_error("UIKitWKWebViewFrontend: this view controller already shows a page, or is null");
        Object pool(send(type("NSAutoreleasePool"), "new"));
        auto   session = std::make_unique<Session>(detail::applicationUrl(openedAddress, openedPort, page, openedOptions.launch.origin), openedOptions);
        session->create(host);
        try {
            session->load();
        } catch (...) {
            session->close();
            throw;
        }
        live.push_back(std::move(session));
    }

    /// Removes the page of a scene that disconnected: its connection closes as a lost one (ADR-004). Does nothing for an unknown controller.
    static void closeScene(void* viewController) {
        using namespace detail::uikit;
        requireMainThread();
        const auto host = static_cast<id>(viewController);
        for (auto it = live.begin(); it != live.end(); ++it) {
            if ((*it)->controller != host)
                continue;
            if (live.size() == 1) {  // the last scene: the frontend is closed as by closeNative()
                closeNative({});
                return;
            }
            const bool published = it == live.begin();                   // the native window is the first scene's: the next one takes it over
            if (published)
                nativeWindowHostOf<UIKitWKWebViewFrontend>().retract();  // before its view goes away
            (*it)->close();
            live.erase(it);
            if (published)
                nativeWindowHostOf<UIKitWKWebViewFrontend>().publish({.kind = NativeWindowKind::uikit, .pointer = live.front()->webView, .portalParent = { }});
            return;
        }
    }
#else
    static constexpr bool compiled = false;
#endif
};

}  // namespace webfront::frontend
