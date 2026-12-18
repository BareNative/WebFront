// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/web
// Role: A real WebKitGTK window loads its page and resources through the scheme of the direct origin, without HTTP (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: modes direct (no listener), listening (beside the HTTP listener) and bridge (the bridge over the view's channel)

#include <webfront/system/NativeFS.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using TestFS = webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>;
using App    = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, webfront::frontend::WebKitGTKFrontend>;

struct Report {
    std::mutex  guard;
    std::string text;
    bool        received   = false;
    bool        byRoute    = false;
    int         httpStatus = 0;  // what the HTTP listener answered meanwhile, in the mode that has one
};

/// The status of `GET target` asked from this process over the loopback, or 0 when nothing answers.
int httpStatusOf(std::string_view port, std::string_view target) {
    const int   client = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port   = htons(static_cast<std::uint16_t>(std::stoi(std::string(port))));
    ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    int status = 0;
    if (::connect(client, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0) {
        const auto request = "GET " + std::string(target) + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::string(port) + "\r\nConnection: close\r\n\r\n";
        if (::send(client, request.data(), request.size(), 0) == static_cast<ssize_t>(request.size())) {
            char       head[16]{};
            const auto count = ::recv(client, head, sizeof head - 1, MSG_WAITALL);
            if (count >= 12)
                status = std::atoi(head + 9);
        }
    }
    ::close(client);
    return status;
}

/// What the page reported, or nothing when it did not report within the delay.
std::string run(bool listen, const char* page = "direct-view.html", bool direct = true, int seconds = 30) {
    Report report;
    App    app(webfront::WebFrontConfig{.port = "0", .documentRoot = std::filesystem::current_path(), .directView = direct, .listen = listen});
    // What the page of the bridge mode calls through the channel of its view.
    app.cppFunction("twice", [](int value) {
        return 2 * value;
    });
    app.cppFunction("echoBytes", [](std::vector<std::uint8_t> bytes) {
        return bytes;
    });
    app.cppFunction("echoText", [](std::string text) {
        return text;
    });
    app.cppFunction("isEmbedded", [](App::UI ui) {
        return ui.isEmbeddedView();
    });
    app.cppFunction("poke", [](App::UI ui) {
        ui.jsFunction("cppSaid")(std::string{"from C++"});
    });
    app.cppFunction("report", [&](std::string text) {
        {
            std::scoped_lock lock{report.guard};
            report.text     = std::move(text);
            report.received = true;
        }
        app.requestClose();
    });
    // A route answers a POST with its body: what a page sends in a request reaches the application by the scheme too.
    const auto echo = app.addRoute(
        "/echo/",
        [](const webfront::http::RouteRequest& request) {
            webfront::http::RouteReply reply;
            reply.headers.emplace_back("Content-Type", "application/octet-stream");
            reply.contentLength = request.body.size();
            reply.body          = [body = std::string(request.body), sent = false](std::span<char> out) mutable -> std::size_t {
                if (std::exchange(sent, true))
                    return 0;
                std::memcpy(out.data(), body.data(), body.size());
                return body.size();
            };
            return reply;
        },
        webfront::http::RouteOptions{.postBodyLimit = 1024});
    const auto reported = app.addRoute("/report/", [&](const webfront::http::RouteRequest& request) {
        // A browser still reaches an application whose view is direct, when it listens. A route handler runs on a worker
        // thread of the server, not on its context, which is free to answer this request meanwhile.
        const int status = listen ? httpStatusOf(app.port(), "/WebFront.js") : 0;
        {
            std::scoped_lock lock{report.guard};
            report.text       = webfront::uri::decode(request.query, false);
            report.received   = true;
            report.byRoute    = true;
            report.httpStatus = status;
        }
        app.requestClose();
        return webfront::http::RouteReply{};
    });
    // A page that never reports must not hold the test for ever.
    std::atomic<bool> finished{false};
    std::thread       deadline([&] {
        for (int tick = 0; tick < seconds * 10 && !finished; ++tick)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!finished)
            app.requestClose();
    });
    if (!listen && !app.port().empty())
        throw std::runtime_error("an application that does not listen reports a port");
    if (!listen) {
        // Nothing listens where the default port would be: the page can only have come by the scheme.
        const int   probe = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port   = htons(9002);
        ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
        const bool reachable = ::connect(probe, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
        ::close(probe);
        if (reachable)
            std::cerr << "note: another program listens on 127.0.0.1:9002; it is not this application\n";
    }
    app.show(page);
    finished = true;
    deadline.join();
    std::scoped_lock lock{report.guard};
    // The listener is asked beside a direct view only when the page reported by its route (mode listening).
    if (report.received && listen && report.byRoute && report.httpStatus != 200)
        throw std::runtime_error("the HTTP listener answered " + std::to_string(report.httpStatus) + " beside the direct view");
    return report.received ? report.text : std::string{};
}

bool expect(const std::string& report, std::string_view piece) {
    if ((";" + report + ";").find(";" + std::string(piece) + ";") != std::string::npos)
        return true;
    std::cerr << "missing '" << piece << "' in the report: " << report << '\n';
    return false;
}

}  // namespace

int main(int argumentCount, char** arguments) {
    const std::string mode = argumentCount > 1 ? arguments[1] : "";
    // Manual measures, in no CTest case: the same echoes over the channel of a direct view and over the WebSocket.
    if (mode == "measure-direct" || mode == "measure-html") {
        try {
            const auto report = run(true, "direct-measure.html", mode == "measure-direct", 600);
            std::cout << report << '\n';
            return report.empty() || report.find("error=") != std::string::npos ? 1 : 0;
        } catch (const std::exception& error) {
            std::cerr << "measure failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (mode != "direct" && mode != "listening" && mode != "bridge") {
        std::cerr << "usage: webkitgtk_direct_view direct|listening|bridge|measure-direct|measure-html\n";
        return 2;
    }
    try {
        const auto report = mode == "bridge" ? run(false, "direct-bridge.html") : run(mode == "listening");
        if (report.empty()) {
            std::cerr << "the page did not report\n";
            return 1;
        }
        if (mode == "bridge") {
            bool passed = true;
            for (const auto* piece : {"taken=true",
                                      "state=connected",
                                      "websocket=false",
                                      "twice=42",
                                      "bytes=70000:true",
                                      "text=h\u00e9llo \u2603",
                                      "missing=webfront.notFound",
                                      "embedded=true",
                                      "poked=from C++",
                                      "second=8",
                                      "secondState=closed",
                                      "firstAfter=10"})
                passed = expect(report, piece) && passed;
            if (report.find("error=") != std::string::npos) {
                std::cerr << "the page reported an error: " << report << '\n';
                passed = false;
            }
            std::cout << (passed ? "passed: " : "failed: ") << report << '\n';
            return passed ? 0 : 1;
        }
        bool passed = true;
        passed      = expect(report, "origin=webfront://app") && passed;
        passed      = expect(report, "secure=true") && passed;
        passed      = expect(report, "module=true") && passed;
        passed      = expect(report, "whole=200:true") && passed;
        passed      = expect(report, "missing=404") && passed;
        passed      = expect(report, "route=200:1,2,3,250") && passed;
        if (report.find(";range=206:10:") == std::string::npos) {
            std::cerr << "no partial content in the report: " << report << '\n';
            passed = false;
        }
        if (report.find("error=") != std::string::npos) {
            std::cerr << "the page reported an error: " << report << '\n';
            passed = false;
        }
        std::cout << (passed ? "passed: " : "failed: ") << report << '\n';
        return passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "direct view test failed: " << error.what() << '\n';
        return 1;
    }
}
