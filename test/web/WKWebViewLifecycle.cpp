// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-19
//
// WebFront — tests/web
// Role: Lifecycle cases of the WKWebView frontend: repeated show, main thread rules and failure diagnostics.
// Thread: ui-loop | Alloc: unrestricted
// LLM: macOS only; each case expects a precise diagnostic

#include "../driver/TestFrontend.hpp"
#include "../driver/TestPort.hpp"
#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <libproc.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

void checkWKWebViewHeader();

namespace {
using namespace webfront::frontend::detail::wkwebview;
using Frontend = webfront::testdriver::TestFrontend<webfront::frontend::WKWebViewFrontend>;
using App      = webfront::WebFrontWithFrontend<Frontend>;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <typename Function>
void expectFailure(Function function, std::string_view diagnostic) {
    try {
        function();
    } catch (const std::exception& error) {
        require(std::string_view(error.what()).contains(diagnostic), error.what());
        return;
    }
    throw std::runtime_error("Expected WKWebView failure");
}

void repeatedShow() {
    for (int iteration = 0; iteration != 2; ++iteration) {
        for (auto page : {"no-bridge.html", "no-bridge.html?early-close", "rejected-ready.html", "encoded path %23.html?x=1#example"}) {
            App app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
            app.show(page);
        }
        App app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        expectFailure(
            [&] {
                app.show("missing-wkwebview-page.html");
            },
            "HTTP 404");
    }
    App app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("no-bridge.html");
}

void mainThread() {
    // initialize() also has to reject a worker after successful main-thread initialization.
    Frontend::initialize();
    auto worker = std::async(std::launch::async, [] {
        expectFailure(
            [] {
                Frontend::initialize();
            },
            "main thread");
        expectFailure(
            [] {
                Frontend::open("0", "index.html");
            },
            "main thread");
    });
    worker.get();
}

void nativeClose(bool quit) {
    Object     pool(send(type("NSAutoreleasePool"), "new"));
    const auto app              = send(type("NSApplication"), "sharedApplication");
    const auto previousMenu     = send(app, "mainMenu");
    const auto previousDelegate = send(app, "delegate");
    {
        Session session("http://127.0.0.1:0/", {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
        session.create();
        require(static_cast<bool>(send<BOOL>(session.window, "isVisible")) == webfront::testdriver::visibleWindows, "Window visibility option was ignored");
        // Exercise the real native entry points before any WebKit/bridge callback.
        if (quit)
            send<void>(app, "terminate:", static_cast<id>(nullptr));
        else
            send<void>(session.window, "close");
        require(session.closed, "Native close/Quit did not close the session");
        session.run();
    }
    const auto restoredMenu = send(app, "mainMenu");
    // AppKit materializes an empty NSMenu when restoring a previously nil mainMenu.
    require(send(app, "delegate") == previousDelegate && (restoredMenu == previousMenu || (!previousMenu && send<long>(restoredMenu, "numberOfItems") == 0)),
            "Session did not restore the application delegate/menu");
    // The process is still alive and a new AppKit run is possible.
    App next(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    next.show("no-bridge.html");
}

struct TestSocket {
    explicit TestSocket(int descriptor) : descriptor(descriptor) { }
    TestSocket(const TestSocket&)            = delete;
    TestSocket& operator=(const TestSocket&) = delete;
    ~TestSocket() {
        ::close(descriptor);
    }
    int descriptor;
};

struct Listener {
    Listener() : socket(::socket(AF_INET, SOCK_STREAM, 0)) {
        require(socket.descriptor >= 0, "Cannot create HTTP listener");
        sockaddr_in address{};
        address.sin_family      = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        require(bind(socket.descriptor, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && listen(socket.descriptor, 4) == 0,
                "Cannot bind HTTP listener");
        socklen_t size = sizeof(address);
        require(getsockname(socket.descriptor, reinterpret_cast<sockaddr*>(&address), &size) == 0, "Cannot find HTTP port");
        port = std::to_string(ntohs(address.sin_port));
    }
    TestSocket  socket;
    std::string port;
};

void startupTimeout() {
    // No accept/response: navigation stalls without relying on public networking.
    Listener                             listener;
    webfront::frontend::WKWebViewOptions options{.startupTimeout = std::chrono::milliseconds(200),
                                                 .visible        = webfront::testdriver::visibleWindows,
                                                 .discreet       = webfront::testdriver::discreetWindows()};
    expectFailure(
        [&] {
            Frontend::open("127.0.0.1", listener.port, "index.html", options);
        },
        "timed out");
    expectFailure(
        [] {
            Frontend::open("127.0.0.1", "0", "index.html", webfront::frontend::WKWebViewOptions{.startupTimeout = std::chrono::milliseconds(0)});
        },
        "positive");
}

std::string redirectResponse(std::string_view request, const std::string& port) {
    if (request.starts_with("GET /redirect "))
        return "HTTP/1.1 302 Found\r\nLocation: http://localhost:" + port + "/finish\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    const std::string body = request.starts_with("GET /quiet ") ? "<p>A page that stays open</p>" : "<script>window.close()</script>";
    return "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

void sendResponse(int client, std::string_view response) {
    std::size_t offset = 0;
    while (offset < response.size()) {
        const auto sent = ::send(client, response.data() + offset, response.size() - offset, 0);
        if (sent <= 0)
            return;
        offset += static_cast<std::size_t>(sent);
    }
}

void serveRedirectClient(int client, const std::string& port) {
    int noSignal = 1;
    setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal));
    const timeval receiveTimeout{1, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &receiveTimeout, sizeof(receiveTimeout));
    char       request[4096];
    const auto count = recv(client, request, sizeof(request), 0);
    if (count > 0)
        sendResponse(client, redirectResponse(std::string_view(request, static_cast<std::size_t>(count)), port));
}

void serveRedirects(const Listener& listener, std::stop_token stop) {
    while (!stop.stop_requested()) {
        pollfd ready{listener.socket.descriptor, POLLIN, 0};
        if (poll(&ready, 1, 50) <= 0)
            continue;
        TestSocket connection(accept(listener.socket.descriptor, nullptr, nullptr));
        if (connection.descriptor < 0)
            return;
        serveRedirectClient(connection.descriptor, listener.port);
    }
}

void redirectPolicy() {
    Listener     listener;
    std::jthread server([&](std::stop_token stop) {
        serveRedirects(listener, stop);
    });
    expectFailure(
        [&] {
            Frontend::open("127.0.0.1", listener.port, "redirect");
        },
        "contentPolicy");
    webfront::ContentPolicy allowed;
    allowed.navigationAllowedOrigins = {"http://localhost:" + listener.port};
    Frontend::open("127.0.0.1", listener.port, "redirect", allowed);
}

void settings() {
    Object pool(send(type("NSAutoreleasePool"), "new"));
    for (const bool enabled : {false, true}) {
        Session session(webfront::testdriver::unservedPage,
                        {
                            .contentPolicy = {.devToolsEnabled = enabled, .contextMenusEnabled = enabled},
                            .visible       = webfront::testdriver::visibleWindows,
                            .discreet      = webfront::testdriver::discreetWindows()
        });
        session.create();
        require(static_cast<bool>(send<BOOL>(session.window, "isVisible")) == webfront::testdriver::visibleWindows, "Window visibility option was ignored");
        require(static_cast<bool>(send<BOOL>(session.view, "isInspectable")) == enabled, "Inspector policy was ignored");
        require(!send<BOOL>(send(send(session.view, "configuration"), "websiteDataStore"), "isPersistent"), "Website data was persistent");
        Object menu(send(type("NSMenu"), "new"));
        session.addMenuItem(menu.get(), {"Copy", "copy:", "c"});
        send<void>(session.view, "willOpenMenu:withEvent:", menu.get(), static_cast<id>(nullptr));
        require((send<long>(menu.get(), "numberOfItems") != 0) == enabled, "Context-menu policy was ignored");
        require(send<long>(send(session.app, "mainMenu"), "numberOfItems") >= 2, "Missing application/Edit menus");
        require(utf8(send(send(send(session.app, "mainMenu"), "itemAtIndex:", 1L), "title")) == "Edit", "Edit menu has no visible title");
    }
}
// A translucent background colour makes the window non-opaque, so what is behind it shows through; an opaque one does not.
void translucentBackground() {
    Object pool(send(type("NSAutoreleasePool"), "new"));
    for (const auto& [colour, translucent] : {
             std::pair<const char*, bool>{"#12345680",  true},
             {  "#123456", false},
             {"#123456ff", false}
    }) {
        Session session(
            webfront::testdriver::unservedPage,
            {.window = {.background = colour}, .visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
        session.create();
        require(static_cast<bool>(send<BOOL>(session.window, "isOpaque")) != translucent,
                translucent ? "A translucent background left the window opaque" : "An opaque background made the window translucent");
        const auto converted = send(send(session.window, "backgroundColor"), "colorUsingColorSpace:", send(type("NSColorSpace"), "sRGBColorSpace"));
        require(converted != nullptr, "The window has no colour in the sRGB space");
        const auto alpha = send<double>(converted, "alphaComponent");
        require(translucent ? (alpha > 0.49 && alpha < 0.51) : alpha == 1.0, "The window's colour does not carry the requested alpha");
    }
}

void hiddenScheduling() {
    Object     pool(send(type("NSAutoreleasePool"), "new"));
    Object     configuration(send(type("WKWebViewConfiguration"), "new"));
    const auto preferences = send(configuration.get(), "preferences");
    Session    session("http://127.0.0.1:0/", {.visible = false});
    // Check the runtime capability: a test binary built on macOS 14 can also run on macOS 13.3.
    if (!send<BOOL>(preferences, "respondsToSelector:", sel_registerName("setInactiveSchedulingPolicy:"))) {
        expectFailure(
            [&] {
                session.create();
            },
            "hidden sessions require macOS 14 or later");
        return;
    }
    session.create();
    require(!send<BOOL>(session.window, "isVisible"), "An explicitly hidden window was shown");
    require(send<long>(send(send(session.view, "configuration"), "preferences"), "inactiveSchedulingPolicy") == 2L,
            "Hidden web content would suspend before asynchronous work finishes");
    session.close();
    session.run();
}

// The page of a hidden window keeps the priority of a visible one. WebKit puts the process of a page that is not visible at the
// background priority of macOS, 4, where a busy machine leaves it without a processor for tens of seconds (#1295).
void hiddenPriority() {
    Object pool(send(type("NSAutoreleasePool"), "new"));
    Object configuration(send(type("WKWebViewConfiguration"), "new"));
    if (!send<BOOL>(send(configuration.get(), "preferences"), "respondsToSelector:", sel_registerName("setInactiveSchedulingPolicy:")))
        return;  // hidden sessions require macOS 14 (see hidden-scheduling)
    Listener     listener;
    std::jthread server([&](std::stop_token stop) {
        serveRedirects(listener, stop);
    });
    Session      session("http://127.0.0.1:" + listener.port + "/quiet", {.visible = false});
    session.create();
    session.start();
    std::map<int, int> lowest;  // by document: the lowest priority seen
    // The loop of the session is the one of an application, so the measure is taken from another thread.
    std::jthread observer([&] {
        const auto onMain = [](auto work) {
            __block decltype(work()) result{};
            dispatch_sync(dispatch_get_main_queue(), ^{ result = work(); });
            return result;
        };
        // The second document too: what keeps the priority must follow the page.
        for (int document = 1; document <= 2; ++document) {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (!onMain([&] {
                return session.loaded || session.closed;
            }) && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const auto process = onMain([&] {
                return session.closed || !session.loaded ? pid_t{} : send<pid_t>(session.view, "_webProcessIdentifier");
            });
            if (process == 0)
                break;
            // WebKit lowers the priority a fraction of a second after the load.
            for (int sample = 0; sample < 75; ++sample) {
                proc_taskinfo info{};
                if (::proc_pidinfo(process, PROC_PIDTASKINFO, 0, &info, sizeof info) == sizeof info)
                    lowest[document] = std::min(lowest.contains(document) ? lowest[document] : 1000, static_cast<int>(info.pti_priority));
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            onMain([&] {
                session.loaded = false;
                send(session.view, "reload");
                return true;
            });
        }
        onMain([&] {
            session.close();
            return true;
        });
    });
    session.run();
    observer.join();
    require(lowest.size() == 2, "The hidden page did not load twice, or its priority is unknown");
    std::cout << "Lowest priority of the hidden page: " << lowest[1] << ", then " << lowest[2] << " in its second document\n";
    require(lowest[1] > 4 && lowest[2] > 4, "The hidden page runs at the background priority");
}

// A secondary window of a hidden application stays hidden, also when its page is opened again (which brings a visible
// window to the front).
void hiddenSecondary() {
    Object pool(send(type("NSAutoreleasePool"), "new"));
    Object configuration(send(type("WKWebViewConfiguration"), "new"));
    if (!send<BOOL>(send(configuration.get(), "preferences"), "respondsToSelector:", sel_registerName("setInactiveSchedulingPolicy:")))
        return;  // hidden sessions require macOS 14 (see hidden-scheduling)
    Session primary("http://127.0.0.1:0/", {.visible = false});
    primary.create();
    auto& windows   = Windows::instance();
    windows.primary = &primary;
    struct Clear {
        Windows& windows;
        ~Clear() {
            windows.clear();
        }
    } clear{windows};
    openSecondary("127.0.0.1", "0", "editor.html", {});
    const auto found = windows.secondary.find("editor.html");
    require(found != windows.secondary.end(), "The secondary window was not opened");
    require(!found->second->options.visible, "The secondary window does not follow the hidden first window");
    require(!send<BOOL>(found->second->window, "isVisible"), "The secondary window of a hidden application was shown");
    openSecondary("127.0.0.1", "0", "editor.html", {});
    require(windows.secondary.size() == 1, "Opening the same page again opened another window");
    require(!send<BOOL>(found->second->window, "isVisible"), "Opening the same page again showed a hidden window");
}

// A secondary window of a visible application is never suspended while inactive: closing it hides it before its view is
// released, and an occluded window is inactive all along. Suspended, its page would not end when the view is released and
// its connection would outlive the window (the closed inspector window of the developer journey stayed connected, #681).
void secondaryScheduling() {
    Object pool(send(type("NSAutoreleasePool"), "new"));
    Object configuration(send(type("WKWebViewConfiguration"), "new"));
    if (!send<BOOL>(send(configuration.get(), "preferences"), "respondsToSelector:", sel_registerName("setInactiveSchedulingPolicy:")))
        return;  // macOS 13 has no policy but the default one
    Session primary("http://127.0.0.1:0/", {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
    primary.create();
    auto& windows   = Windows::instance();
    windows.primary = &primary;
    struct Clear {
        Windows& windows;
        ~Clear() {
            windows.clear();
        }
    } clear{windows};
    openSecondary("127.0.0.1", "0", "inspector.html", {});
    const auto found = windows.secondary.find("inspector.html");
    require(found != windows.secondary.end(), "The secondary window was not opened");
    require(send<long>(send(send(found->second->view, "configuration"), "preferences"), "inactiveSchedulingPolicy") == 2L,
            "An inactive secondary window would suspend, and its closed page keep its connection");
}

// A satellite is a child window of the first one, above it, until it closes; another secondary window is no one's child.
void satelliteWindow() {
    Object  pool(send(type("NSAutoreleasePool"), "new"));
    Session primary("http://127.0.0.1:0/", {.visible = true, .discreet = webfront::testdriver::discreetWindows()});
    primary.create();
    auto& windows   = Windows::instance();
    windows.primary = &primary;
    struct Clear {
        Windows& windows;
        ~Clear() {
            windows.clear();
        }
    } clear{windows};
    webfront::frontend::WKWebViewOptions satellite;
    satellite.window.satellite = true;
    openSecondary("127.0.0.1", "0", "probe.html", satellite);
    openSecondary("127.0.0.1", "0", "plain.html", {});
    const auto probe = windows.secondary.find("probe.html");
    const auto plain = windows.secondary.find("plain.html");
    require(probe != windows.secondary.end() && plain != windows.secondary.end(), "The secondary windows were not opened");
    const auto children = [&] {
        const auto list = send(primary.window, "childWindows");
        return list ? send<unsigned long>(list, "count") : 0UL;
    };
    require(send(probe->second->window, "parentWindow") == primary.window, "The satellite is not a child of the first window");
    require(send(plain->second->window, "parentWindow") == nullptr, "A secondary window that is no satellite became a child window");
    require(children() == 1, "The first window does not have its one satellite");
    // Opening it again brings it forward and leaves it where it is.
    openSecondary("127.0.0.1", "0", "probe.html", satellite);
    require(children() == 1 && windows.secondary.size() == 2, "Opening the satellite again opened another window");
    const id closing = probe->second->window;
    send<void>(closing, "retain");
    require(closeSecondary("probe.html"), "The satellite was not closed");
    const bool left = send(closing, "parentWindow") == nullptr;
    send<void>(closing, "release");
    require(left && children() == 0, "A closed satellite is still a child of the first window");
}

void missingResponse() {
    Object  pool(send(type("NSAutoreleasePool"), "new"));
    Session session("http://127.0.0.1:0/", {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
    session.create();
    send<void>(session.delegate, "webView:didFinishNavigation:", session.view, static_cast<id>(nullptr));
    require(session.closed && !session.loaded, "An internal error document was treated as a successful HTTP load");
    expectFailure(
        [&] {
            session.run();
        },
        "without an HTTP response");
}

void committedNavigation() {
    Object  pool(send(type("NSAutoreleasePool"), "new"));
    Session session(webfront::testdriver::unservedPage, {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
    session.create();
    bool notified               = false;
    session.navigationCancelled = [&] {
        notified = true;
    };
    // The document is interactive at commit, while a slow subresource may delay didFinish.
    send<void>(session.delegate, "webView:didCommitNavigation:", session.view, static_cast<id>(nullptr));
    session.rejectNavigation("initial navigation was denied by contentPolicy");
    send<void>(session.delegate, "webView:didFailNavigation:withError:", session.view, static_cast<id>(nullptr), static_cast<id>(nullptr));
    require(notified && !session.loaded && !session.closed && !session.failure, "A denied later navigation closed the committed document");
    Session initial(webfront::testdriver::unservedPage, {.visible = false});
    initial.rejectNavigation("initial navigation was denied by contentPolicy");
    require(initial.closed && initial.failure, "A denied initial navigation was not reported");
}

// A web content process that ends fails the session with WebKit's reason (#706): an engine crash says it is one, not a
// failure of the page. WebKit calls the private delegate method with the reason; the public one, without, remains.
void contentProcessTermination() {
    Object                                               pool(send(type("NSAutoreleasePool"), "new"));
    const std::vector<std::pair<long, std::string_view>> reasons{
        {0,                                     "web content process terminated: it exceeded its memory limit"},
        {1,                                        "web content process terminated: it exceeded its CPU limit"},
        {2,                                "web content process terminated: at the request of the application"},
        {3, "web content process terminated: it crashed, a fault of the WebKit engine rather than of the page"},
        {9,                                                         "web content process terminated: reason 9"}
    };
    for (const auto& [reason, diagnostic] : reasons) {
        Session session("http://127.0.0.1:0/", {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
        session.create();
        require(send<BOOL>(session.delegate, "respondsToSelector:", sel_registerName("_webView:webContentProcessDidTerminateWithReason:")),
                "The delegate does not receive WebKit's termination reason");
        send<void>(session.delegate, "_webView:webContentProcessDidTerminateWithReason:", session.view, reason);
        require(session.closed, "A terminated web content process did not end the session");
        expectFailure(
            [&] {
                session.run();
            },
            diagnostic);
    }
    Session session("http://127.0.0.1:0/", {.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()});
    session.create();
    send<void>(session.delegate, "webViewWebContentProcessDidTerminate:", session.view);
    require(session.closed, "A terminated web content process without a reason did not end the session");
    expectFailure(
        [&] {
            session.run();
        },
        "web content process terminated");
}

void agentApplication() {
    Object     pool(send(type("NSAutoreleasePool"), "new"));
    const auto bundle = send(type("NSBundle"), "mainBundle");
    require(utf8(send(bundle, "bundleIdentifier")) == "org.webfront.tests.wkwebview-lifecycle", "Missing test application identity");
    Object key(text("LSUIElement"));
    require(send<BOOL>(send(bundle, "objectForInfoDictionaryKey:", key.get()), "boolValue"), "Test bundle is not an agent");
    const auto app            = send(type("NSApplication"), "sharedApplication");
    const auto previousPolicy = send<long>(app, "activationPolicy");
    {
        Session session("http://127.0.0.1:0/");
        session.create();
        require(send<long>(app, "activationPolicy") == 1L, "Agent session enabled a Dock icon");
        require(send<BOOL>(session.window, "isVisible"), "Agent session did not create a visible window");
    }
    require(send<long>(app, "activationPolicy") == previousPolicy, "Session did not restore the host activation policy");
}

std::string readFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

/// Opens a page with the file-service test injections of WKWebViewOptions, which a scenario fills in before show().
struct ScenarioFrontend : Frontend {
    static inline std::function<void(webfront::frontend::WKWebViewOptions&)> configure;
    static inline std::function<void(Session&)>                              started;

    static void open(std::string_view port, std::string_view page) {
        initialize();
        Object                               pool(send(type("NSAutoreleasePool"), "new"));
        webfront::frontend::WKWebViewOptions options{.visible = webfront::testdriver::visibleWindows, .discreet = webfront::testdriver::discreetWindows()};
        if (configure)
            configure(options);
        Session session(webfront::frontend::detail::applicationUrl("127.0.0.1", port, page), options);
        session.create();
        session.start();
        if (started)
            started(session);
        session.run();
    }
};
using ScenarioApp = webfront::WebFrontWithFrontend<ScenarioFrontend>;

/// Ends the AppKit loop from a native callback, as the Quit menu item does.
void quitApplication() {
    send<void>(send(type("NSApplication"), "sharedApplication"), "terminate:", static_cast<id>(nullptr));
}

void resetScenario() {
    ScenarioFrontend::configure = nullptr;
    ScenarioFrontend::started   = nullptr;
}

void download() {
    const auto folder = std::filesystem::temp_directory_path() / ("webfront-wk-download-" + std::to_string(getpid()));
    std::filesystem::remove_all(folder);
    std::string destination;
    bool        done            = false;
    ScenarioFrontend::configure = [&](webfront::frontend::WKWebViewOptions& options) {
        options.downloadDirectory = folder;  // Created by the frontend when the download starts.
        options.downloadFinished  = [&](const std::string& path) {
            destination = path;
            done        = true;
            quitApplication();
        };
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show("file-services.html?download");
    resetScenario();
    require(done, "The download did not finish");
    // The suggested name "../webfront-download.txt" must never leave the download folder. WebKit already neutralizes the
    // separators before the frontend sees the name (it arrives as "_webfront-download.txt"), so the folder is what is checked.
    const std::filesystem::path saved(destination);
    require(saved.parent_path() == folder && saved.filename().string().ends_with("webfront-download.txt"),
            ("Unexpected download destination: " + destination).c_str());
    require(readFile(destination) == "downloaded by WebFront", "The downloaded file has the wrong content");
    std::filesystem::remove_all(folder);
}

void chooseFile(bool cancel, const char* page = "file-services.html?choose", const char* click = "document.getElementById('picker').click()") {
    const auto fixture = std::filesystem::temp_directory_path() / ("webfront-wk-chooser-" + std::to_string(getpid()) + ".txt");
    std::ofstream(fixture) << "chosen by the test";
    bool               asked = false;
    static std::string finalTitle;
    finalTitle.clear();
    ScenarioFrontend::configure = [&](webfront::frontend::WKWebViewOptions& options) {
        options.chooseFiles = [&]() -> std::vector<std::string> {
            asked = true;
            return cancel ? std::vector<std::string>{} : std::vector<std::string>{fixture.string()};
        };
    };
    static std::string clickScript;
    clickScript               = std::string("document.title === 'ready' && !window.clicked && (window.clicked = true, ") + click + ")";
    ScenarioFrontend::started = [](Session& session) {
        // A chooser needs a user gesture, and evaluateJavaScript counts as one. The page reports through its title.
        Session* live = &session;
        auto     tick = ^(id timer) {
            const auto title = utf8(send(live->view, "title"));
            if (title.starts_with("picked:") || title == "cancelled") {
                finalTitle = title;
                send<void>(timer, "invalidate");
                quitApplication();
                return;
            }
            Object script(text(clickScript));
            send<void>(live->view, "evaluateJavaScript:completionHandler:", script.get(), static_cast<id>(nullptr));
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    app.show(page);
    resetScenario();
    std::filesystem::remove(fixture);
    require(asked, "The file chooser was not requested");
    const std::string expected = cancel ? "cancelled" : "picked:chosen by the test";
    require(finalTitle == expected, ("Unexpected page state after the chooser: " + finalTitle).c_str());
}
void chooseOne() {
    chooseFile(false);
}
void chooseCancel() {
    chooseFile(true);
}
/// A frame created by the page without an address inherits its origin: its chooser is the application's own.
void chooseInBlankFrame() {
    chooseFile(false, "file-services.html?blank", "document.querySelector('iframe').contentDocument.getElementById('picker').click()");
}
void chooseInSrcdocFrame() {
    chooseFile(false, "file-services.html?srcdoc", "document.querySelector('iframe').contentDocument.getElementById('picker').click()");
}

/// Closing the window while a system panel is open: the panel answers "cancel" and its late answer touches nothing.
void closeWithPanel(const char* page, const char* click) {
    Object             pool(send(type("NSAutoreleasePool"), "new"));
    static bool        sawPanel;
    static std::string script;
    sawPanel                    = false;
    script                      = click;
    ScenarioFrontend::configure = [](webfront::frontend::WKWebViewOptions& options) {
        options.visible = true;  // No injection: the real NSSavePanel / NSOpenPanel opens as a sheet of a visible window.
    };
    ScenarioFrontend::started = [](Session& session) {
        Session* live  = &session;
        auto     ticks = std::make_shared<int>(0);
        auto     tick  = ^(id timer) {
            const auto sheets = send(live->window, "sheets");
            if (send<unsigned long>(sheets, "count") > 0) {
                sawPanel = true;
                if (++*ticks > 3) {  // Let the sheet settle, then close the window under it.
                    send<void>(timer, "invalidate");
                    send<void>(live->window, "close");
                }
                return;
            }
            if (!script.empty()) {
                Object code(text("document.title === 'ready' && !window.clicked && (window.clicked = true, " + script + ")"));
                send<void>(live->view, "evaluateJavaScript:completionHandler:", code.get(), static_cast<id>(nullptr));
            }
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show(page);
    }
    resetScenario();
    // A late answer from AppKit after the session ended must find nothing to touch.
    send<void>(send(type("NSRunLoop"), "currentRunLoop"), "runUntilDate:", send(type("NSDate"), "dateWithTimeIntervalSinceNow:", 0.5));
    require(sawPanel, "The system panel did not open");
}
void closeWithOpenPanel() {
    closeWithPanel("file-services.html?choose", "document.getElementById('picker').click()");
}
void closeWithSavePanel() {
    closeWithPanel("file-services.html?download", "");
}

/// A file dialog asked by C++ opens the system panel as a sheet; a window closed under it answers once that nothing was chosen.
void closeWithFileDialog(webfront::frontend::FileDialog dialog) {
    Object                                  pool(send(type("NSAutoreleasePool"), "new"));
    static bool                             sawPanel;
    static int                              answers;
    static std::size_t                      chosen;
    static webfront::frontend::FileDialog   asked;
    static webfront::frontend::WindowStatus shown;
    sawPanel                    = false;
    answers                     = 0;
    chosen                      = 0;
    asked                       = std::move(dialog);
    shown                       = {};
    ScenarioFrontend::configure = [](webfront::frontend::WKWebViewOptions& options) {
        options.visible = true;  // No injection: the real panel opens as a sheet of a visible window.
    };
    ScenarioFrontend::started = [](Session& session) {
        Session* live = &session;
        shown         = live->control->showFileDialog(asked, [](std::vector<std::filesystem::path> paths) {
            ++answers;
            chosen = paths.size();
        });
        auto ticks    = std::make_shared<int>(0);
        auto tick     = ^(id timer) {
            if (send<unsigned long>(send(live->window, "sheets"), "count") > 0)
                sawPanel = true;
            if (++*ticks > (sawPanel ? 8 : 100)) {  // Let the sheet settle, then close the window under it.
                send<void>(timer, "invalidate");
                send<void>(live->window, "close");
            }
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show("file-services.html");
    }
    resetScenario();
    // A late answer from AppKit after the session ended must find nothing to touch.
    send<void>(send(type("NSRunLoop"), "currentRunLoop"), "runUntilDate:", send(type("NSDate"), "dateWithTimeIntervalSinceNow:", 0.5));
    require(shown.has_value(), "The file dialog was refused");
    require(sawPanel, "The system panel did not open");
    require(answers == 1, "The file dialog did not answer exactly once");
    require(chosen == 0, "A file dialog closed with its window chose a file");
}
void closeWithOpenFileDialog() {
    closeWithFileDialog({
        .kind      = webfront::frontend::FileDialog::Kind::openMany,
        .title     = "Load firmware",
        .filters   = {{"Firmware", {"hex", "elf"}}, {"Unknown kind", {"wfunknownkind"}}},
        .directory = std::filesystem::temp_directory_path()
    });
}
void closeWithSaveFileDialog() {
    closeWithFileDialog({.kind          = webfront::frontend::FileDialog::Kind::save,
                         .title         = "Save the trace",
                         .filters       = {{"Trace", {"vcd"}}},
                         .directory     = std::filesystem::temp_directory_path(),
                         .suggestedName = "trace.vcd"});
}
void closeWithFolderDialog() {
    closeWithFileDialog({.kind = webfront::frontend::FileDialog::Kind::folder});
}

/// alert, confirm and prompt reach the injection point and their answers reach the page (issue #452).
void scriptDialogs() {
    Object                   pool(send(type("NSAutoreleasePool"), "new"));
    std::vector<std::string> seen;
    static std::string       finalTitle;
    finalTitle.clear();
    ScenarioFrontend::configure = [&](webfront::frontend::WKWebViewOptions& options) {
        options.answerScriptDialog = [&](const webfront::frontend::ScriptDialog& dialog) {
            using Kind = webfront::frontend::ScriptDialog::Kind;
            seen.push_back(std::to_string(static_cast<int>(dialog.kind)) + ":" + dialog.message + ":" + dialog.defaultText);
            if (dialog.kind == Kind::prompt)
                return dialog.message == "name?" ? webfront::frontend::ScriptDialogAnswer{true, "typed"} : webfront::frontend::ScriptDialogAnswer{};
            return webfront::frontend::ScriptDialogAnswer{true, {}};
        };
    };
    ScenarioFrontend::started = [](Session& session) {
        Session* live = &session;
        auto     tick = ^(id timer) {
            const auto title = utf8(send(live->view, "title"));
            if (title.starts_with("answers:")) {
                finalTitle = title;
                send<void>(timer, "invalidate");
                quitApplication();
            }
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show("script-dialogs.html");
    }
    resetScenario();
    require(finalTitle == "answers:true|typed|null", ("Unexpected answers from the script dialogs: " + finalTitle).c_str());
    const std::vector<std::string> expected{"0:hello:", "1:sure?:", "2:name?:default", "2:cancelled?:x"};
    require(seen == expected, "The injection did not see the expected dialogs");
}

/// A sandboxed iframe without allow-same-origin loads the application's own URL but has an opaque origin: its dialogs are
/// dismissed, never shown as the application's (issue #452). The parent's own confirm still reaches the injection.
void sandboxedScriptDialog() {
    Object                   pool(send(type("NSAutoreleasePool"), "new"));
    std::vector<std::string> seen;
    static std::string       finalTitle;
    finalTitle.clear();
    ScenarioFrontend::configure = [&](webfront::frontend::WKWebViewOptions& options) {
        options.answerScriptDialog = [&](const webfront::frontend::ScriptDialog& dialog) {
            seen.push_back(std::to_string(static_cast<int>(dialog.kind)) + ":" + dialog.message + ":" + dialog.defaultText);
            return webfront::frontend::ScriptDialogAnswer{true, {}};
        };
    };
    ScenarioFrontend::started = [](Session& session) {
        Session* live = &session;
        auto     tick = ^(id timer) {
            const auto title = utf8(send(live->view, "title"));
            if (title.starts_with("sandboxed:")) {
                finalTitle = title;
                send<void>(timer, "invalidate");
                quitApplication();
            }
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show("script-dialogs.html?sandbox");
    }
    resetScenario();
    require(finalTitle == "sandboxed:false|true", ("The sandboxed frame's confirm was not dismissed: " + finalTitle).c_str());
    const std::vector<std::string> expected{"1:parent?:"};
    require(seen == expected, "The injection saw a dialog from the opaque-origin frame");
}

/// Closing the window while the NSAlert sheet is open: the sheet answers "dismissed" and the page is not left waiting.
void closeWithScriptDialog() {
    closeWithPanel("script-dialogs.html?hold", "");
}

/// The save panel's "Replace" choice: the page's bytes land beside the old file and replace it only on success.
void replacedDownload() {
    Object     pool(send(type("NSAutoreleasePool"), "new"));
    const auto folder = std::filesystem::temp_directory_path() / ("webfront-wk-replace-" + std::to_string(getpid()));
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const auto               target = folder / "report.txt";
    std::filesystem::path    temporary;
    std::vector<std::string> finished;
    Session                  session("http://127.0.0.1:0/", {.visible = false, .downloadFinished = [&](const std::string& path) {
                                                finished.push_back(path);
                                                             }});
    const auto               start = [&](std::uintptr_t key, std::string_view oldContent, std::string_view downloaded) {
        std::ofstream(target) << oldContent;
        auto staging = std::make_unique<webfront::frontend::detail::DownloadStaging>(folder);
        temporary    = staging->path();
        if (!downloaded.empty())
            std::ofstream(temporary) << downloaded;
        session.downloadDestinations[reinterpret_cast<id>(key)] = {std::move(staging), target, false, true};
    };
    start(1, "old", "new");
    session.downloadEnded(reinterpret_cast<id>(std::uintptr_t{1}), true);
    require(readFile(target) == "new" && !std::filesystem::exists(temporary), "A completed download did not replace the old file");
    require(finished == std::vector<std::string>{target.string()}, "The finished download was not reported at the chosen path");

    start(2, "old", "partial");
    session.downloadEnded(reinterpret_cast<id>(std::uintptr_t{2}), false);
    require(readFile(target) == "old" && !std::filesystem::exists(temporary), "A failed download damaged the old file or left its part behind");

    start(3, "old", "");  // The engine reported success but the part is gone: the replacement fails, the old file stays.
    session.downloadEnded(reinterpret_cast<id>(std::uintptr_t{3}), true);
    require(readFile(target) == "old" && finished.size() == 1, "A failed replacement was reported as a finished download");

    // A failed ordinary download removes its private fragment and releases its destination.
    const auto ordinary = session.reservations.reserve(folder, "ordinary.txt");
    auto       staging  = std::make_unique<webfront::frontend::detail::DownloadStaging>(folder);
    std::ofstream(staging->path()) << "partial";
    const auto key                    = reinterpret_cast<id>(std::uintptr_t{4});
    session.downloadDestinations[key] = {std::move(staging), ordinary, true, false};
    session.downloadEnded(key, false);
    require(!std::filesystem::exists(ordinary), "A failed ordinary download left an incomplete file");
    require(session.reservations.empty() && finished.size() == 1, "A failed download kept its reservation or reported success");

    staging                           = std::make_unique<webfront::frontend::detail::DownloadStaging>(folder);
    session.downloadDestinations[key] = {std::move(staging), ordinary, false, false};
    std::ofstream(ordinary) << "created by another process";
    session.downloadEnded(key, false);
    require(readFile(ordinary) == "created by another process", "A failed download removed an unrelated file");
    std::filesystem::remove(ordinary);

    // Successful ordinary downloads must keep their bytes and report the destination exactly once.
    staging = std::make_unique<webfront::frontend::detail::DownloadStaging>(folder);
    std::ofstream(staging->path()) << "complete";
    session.downloadDestinations[key] = {std::move(staging), ordinary, false, false};
    session.downloadEnded(key, true);
    require(readFile(ordinary) == "complete", "A completed ordinary download was removed");
    require(finished == std::vector<std::string>{target.string(), ordinary.string()}, "An ordinary download was not reported");
    require(session.downloadDestinations.empty(), "A download outlived its end");
    std::filesystem::remove_all(folder);
}

/// A discreet window is on screen and drawn for its page, which finds itself visible and focused, but the person at the machine
/// sees nothing of it, nor of its dialogs, and keeps the keyboard, the mouse and the front.
void discreetWindow() {
    Object             pool(send(type("NSAutoreleasePool"), "new"));
    static std::string page, wrong;
    static bool        sawPanel;
    page.clear();
    wrong.clear();
    sawPanel                    = false;
    ScenarioFrontend::configure = [](webfront::frontend::WKWebViewOptions& options) {
        options.visible  = true;
        options.discreet = true;
    };
    ScenarioFrontend::started = [](Session& session) {
        Session* live  = &session;
        auto     ticks = std::make_shared<int>(0);
        auto     tick  = ^(id timer) {
            const auto unseen = [](id window) {
                return send<double>(window, "alphaValue") < 0.02 && send<BOOL>(window, "ignoresMouseEvents");
            };
            if (!unseen(live->window) || !send<BOOL>(live->window, "isVisible"))
                wrong = "The window shows, takes the mouse or is not on screen";
            if (send<long>(live->window, "level") <= 101L)  // the level of the pop-up menus, and of some full screen videos
                wrong = "Another window can cover the window, which would stop its drawing";
            if (send<BOOL>(live->app, "isActive") || send<long>(live->app, "activationPolicy") != 2L)
                wrong = "The application took the front or a Dock tile";
            const auto sheets = send(live->window, "sheets");
            if (send<unsigned long>(sheets, "count") > 0) {
                sawPanel = true;
                if (!unseen(send(sheets, "objectAtIndex:", 0UL)))
                    wrong = "The dialog shows or takes the mouse";
            }
            // 100 ticks of 0.1 s: the first launch of the web content process can be slow.
            if (++*ticks > 100 || !wrong.empty() || sawPanel) {
                send<void>(timer, "invalidate");
                send<void>(live->window, "close");
                return;
            }
            if (page == "visible,true,drawn") {
                static_cast<void>(live->control->showFileDialog({}, [](std::vector<std::filesystem::path>) { }));
                return;
            }
            // Frames are only counted where the engine draws the page.
            Object code(text("if (!window.frames_) { window.frames_ = 1; const f = () => { ++window.frames_; requestAnimationFrame(f); }; f(); }"
                             "document.title = [document.visibilityState, document.hasFocus(), window.frames_ > 10 ? 'drawn' : 'still'].join()"));
            send<void>(live->view, "evaluateJavaScript:completionHandler:", code.get(), static_cast<id>(nullptr));
            page = utf8(send(live->view, "title"));
        };
        send(type("NSTimer"), "scheduledTimerWithTimeInterval:repeats:block:", 0.1, static_cast<BOOL>(true), tick);
    };
    {
        ScenarioApp app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        app.show("first-frame.html");
    }
    resetScenario();
    require(wrong.empty(), wrong.c_str());
    require(page == "visible,true,drawn", ("The page of a discreet window is suspended or has no focus: " + page).c_str());
    require(sawPanel, "The file dialog did not open");
}

void nativeEarlyClose() {
    nativeClose(false);
}
void quit() {
    nativeClose(true);
}
void navigationDiagnostic() {
    expectFailure(
        [] {
            Frontend::open("0", "index.html");
        },
        "initial navigation failed");
}

// The window is nearly transparent until the initial document has loaded; without that signal the delay shows it.
void loadRevealPresentation(bool delayOnly) {
    Object                                                                     pool(send(type("NSAutoreleasePool"), "new"));
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] {
            server.stop();
        });
        server.run();
    });
    Session session("http://127.0.0.1:" + server.port() + "/first-frame.html", {.window = {.background = "#123456"}, .visible = true});
    session.revealOnLoad = !delayOnly;
    session.presentDelay = delayOnly ? 1.0 : 60.0;  // the load, not the delay, must show the window
    session.create();
    require(send<double>(session.window, "alphaValue") < 0.5, "The window was not nearly transparent before the load");
    {
        Object key(text("drawsBackground"));
        require(!send<BOOL>(send(session.view, "valueForKey:", key.get()), "boolValue"), "The view still paints its own background");
    }
    double shownAlpha                = 0;
    session.presentation.windowShown = [&] {
        shownAlpha = send<double>(session.window, "alphaValue");
        session.close();
    };
    session.start();
    session.run();
    require(shownAlpha == 1.0, "The window was not made opaque");
    require(session.presentation.byFrame != delayOnly,
            delayOnly ? "The load revealed the window although it was disabled" : "The window waited for the delay instead of the document load");
    // The displayed pixels are not read: cacheDisplayInRect renders neither the window's fill nor the web content (it reads black),
    // and capturing the screen needs a permission the CI does not have. The state that produces them is checked instead: the
    // window's colour, and the view no longer painting its own background (above).
    const auto color = send(send(session.window, "backgroundColor"), "colorUsingColorSpace:", send(type("NSColorSpace"), "sRGBColorSpace"));
    require(color != nullptr, "The window has no colour in the sRGB space");
    const auto near = [](double value, double expected) {
        return value > expected - 0.01 && value < expected + 0.01;
    };
    require(near(send<double>(color, "redComponent"), 0x12 / 255.0) && near(send<double>(color, "greenComponent"), 0x34 / 255.0)
                && near(send<double>(color, "blueComponent"), 0x56 / 255.0),
            "The window does not have the configured background colour");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        checkWKWebViewHeader();
        const std::map<std::string_view, void (*)()> cases{
            {              "repeated-show",repeatedShow                                           },
            {                "main-thread",                mainThread},
            {               "native-close",          nativeEarlyClose},
            {                       "quit",                      quit},
            {            "startup-timeout",            startupTimeout},
            {            "redirect-policy",            redirectPolicy},
            {                   "settings",                  settings},
            {          "hidden-scheduling",          hiddenScheduling},
            {            "hidden-priority",            hiddenPriority},
            {           "hidden-secondary",           hiddenSecondary},
            {       "secondary-scheduling",       secondaryScheduling},
            {           "satellite-window",           satelliteWindow},
            {            "discreet-window",            discreetWindow},
            {     "translucent-background",     translucentBackground},
            {      "navigation-diagnostic",      navigationDiagnostic},
            {           "missing-response",           missingResponse},
            {       "committed-navigation",       committedNavigation},
            {          "agent-application",          agentApplication},
            {"content-process-termination", contentProcessTermination},
            {                   "download",                  download},
            {                "choose-file",                 chooseOne},
            {              "cancel-choose",              chooseCancel},
            {          "replaced-download",          replacedDownload},
            {            "choose-in-blank",        chooseInBlankFrame},
            {           "choose-in-srcdoc",       chooseInSrcdocFrame},
            {      "close-with-open-panel",        closeWithOpenPanel},
            {      "close-with-save-panel",        closeWithSavePanel},
            {"close-with-open-file-dialog",   closeWithOpenFileDialog},
            {"close-with-save-file-dialog",   closeWithSaveFileDialog},
            {   "close-with-folder-dialog",     closeWithFolderDialog},
            {             "script-dialogs",             scriptDialogs},
            {   "close-with-script-dialog",     closeWithScriptDialog},
            {    "sandboxed-script-dialog",     sandboxedScriptDialog},
            {                "load-reveal",
             [] {
             loadRevealPresentation(false);
             }                                                       },
            {            "present-timeout",             [] {
             loadRevealPresentation(true);
             }            }
        };
        cases.at(argc == 2 ? argv[1] : "")();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
