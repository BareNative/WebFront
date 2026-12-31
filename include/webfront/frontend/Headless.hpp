// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-31
//
// WebFront — frontend
// Role: The frontend of an application without a screen: it says where the page is served and waits until it is asked to end.
// Thread: thread-safe | Alloc: unrestricted
// LLM: opens nothing; one session per process; the address printed is the one listened on, never a guess of the machine's name

#pragma once

#include "../ContentPolicy.hpp"
#include "../ViewAssociation.hpp"
#include "Action.hpp"
#include "Url.hpp"
#include "Window.hpp"

#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

namespace webfront::frontend {

/**
 * @brief Serves without opening anything: a device without a screen, a service, a kiosk whose browser is started apart.
 *
 * open(), hence show(), prints the address of the page on std::cerr and blocks until requestClose(), from any thread. The
 * server keeps running after it returns, until stop() or destruction, as with the system browser. start() prints the
 * address and returns. As the second frontend of NativeOrBrowserFrontendFor, it serves where no window can open.
 *
 * It changes nothing to who may connect: WebFrontConfig listens on the loopback only by default, and the address printed for
 * a wildcard bind is the loopback one, the only origin the bridge admits then (docs/CONTENT_POLICY.md).
 */
struct HeadlessFrontend {
    static constexpr Action action{Action::keepServerRunning};
    static constexpr bool   requiresMainThread = false;
    /// What NativeOrBrowserFrontendFor says, before the reason, when it falls back to this frontend.
    static constexpr std::string_view fallbackNotice = "serving without a window";

    /// No view of the application here: a browser that connects is never one (ADR-020).
    static constexpr bool providesViewProof() noexcept {
        return false;
    }

    static void initialize() { }

    static void open(std::string_view port, std::string_view file) {
        open("127.0.0.1", port, file);
    }
    static void open(std::string_view address, std::string_view port, std::string_view file) {
        serve(detail::applicationUrl(address, port, file));
    }
    static void
    open(std::string_view address, std::string_view port, std::string_view file, const ContentPolicy&, const WindowOptions&, const ViewLaunch& launch) {
        serve(detail::applicationUrl(address, port, file, launch.origin));
    }

    static void launch(std::string_view address, std::string_view port, std::string_view file) {
        announce(detail::applicationUrl(address, port, file));
    }
    static void launchHttps(std::string_view address, std::string_view port, std::string_view file) {
        announce(detail::applicationUrl(address, port, file, webfront::detail::applicationOrigin(address, port, true)));
    }

    /// Ends the wait of a running open(), from any thread; false, and nothing remembered, when none runs.
    static bool requestClose() {
        auto&                  current = session();
        const std::scoped_lock lock{current.mutex};
        if (!current.serving)
            return false;
        current.closing = true;
        current.changed.notify_all();
        return true;
    }

private:
    struct Session {
        std::mutex              mutex;
        std::condition_variable changed;
        bool                    serving = false;
        bool                    closing = false;
    };
    static Session& session() {
        static Session instance;
        return instance;
    }

    static void announce(const std::string& url) {
        std::cerr << "WebFront: serving " + url + "\n" << std::flush;
    }

    static void serve(const std::string& url) {
        auto&            current = session();
        std::unique_lock lock{current.mutex};
        if (current.serving)
            throw std::logic_error("HeadlessFrontend: an application is already served through this frontend");
        announce(url);  // under the lock: the session is on only once this can no longer throw
        current.serving = true;
        current.changed.wait(lock, [&] {
            return current.closing;
        });
        current.serving = false;
        current.closing = false;
    }
};

}  // namespace webfront::frontend
