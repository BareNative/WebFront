// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — frontend
// Role: What a window that a host made lends to the application whose page it shows: its control, its loop and its second windows.
// Thread: thread-safe | Alloc: unrestricted
// LLM: no toolkit here; the adapter publishes and retracts on its interface thread, the application may hold a HostedWindow on any thread

// A view that a host mounts itself (ADR-031) is in no window of the application's frontend, so the frontend cannot answer
// for it. Its container says which window it is in with a `HostedWindow`, which `ViewProofs` keeps beside the proof of the
// view: `UI::windowControl()`, and through it the window service, then answer the page as in a window of the frontend.
//
// A `HostedWindow` holds no object of the toolkit: the server's thread may drop the last reference to it.

#pragma once

#include "UIExecutor.hpp"
#include "Window.hpp"
#include "WindowControl.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace webfront {
class ViewProofs;
}

namespace webfront::frontend {

class HostedPages;

/// @brief A page of the application to show in a window of its own beside a hosted one.
struct HostedPage {
    std::string                  page;     ///< As the application names it: it identifies the window.
    std::string                  url;      ///< Under the application's origin.
    WindowOptions                options;
    std::shared_ptr<ViewProofs>  proofs;   ///< Where the proof of its view is issued.
    std::shared_ptr<HostedPages> windows;  ///< Where its control is published.
};

/// @brief One window of a host, as the application of its page reaches it.
class HostedWindow {
public:
    using Open  = std::function<void(HostedPage)>;
    using Close = std::function<bool(const std::string&)>;

    explicit HostedWindow(UIExecutor executor) : loop(std::move(executor)), controls(loop) { }

    [[nodiscard]] const UIExecutor& uiExecutor() const noexcept {
        return loop;
    }
    [[nodiscard]] WindowControlRef control() const {
        return controls.control();
    }
    /// The page of a second window; none for a window the host made for a session.
    [[nodiscard]] const std::optional<std::string>& page() const noexcept {
        return named;
    }

    /// Interface thread of the window. Opens a second window or brings the one that shows this page to the front. Throws
    /// std::logic_error once the window has closed, and what the creation of the window throws.
    void openPage(HostedPage wanted) const {
        if (!loop.onUIThread() || !open)
            throw std::logic_error("webfront: the window is closed, or this is not its interface thread: no page can be opened beside it");
        const auto call = open;  // a copy: the window may close meanwhile
        call(std::move(wanted));
    }
    /// Interface thread of the window. False when no second window shows this page.
    bool closePage(const std::string& shown) const {
        if (!loop.onUIThread() || !close)
            return false;
        const auto call = close;
        return call(shown);
    }

    // The adapter's side, on the interface thread.
    void publish(WindowControl& control) {
        controls.publish(control);
    }
    /// This is the second window of `page`: said before the application is given this object (ViewProofs::hostedBy()).
    void showsPage(std::string page) {
        named = std::move(page);
    }
    void opensPages(Open opener, Close closer) {
        open  = std::move(opener);
        close = std::move(closer);
    }
    /// The window is closing: nothing here reaches it any more.
    void retract() noexcept {
        controls.retract();
        open  = nullptr;
        close = nullptr;
    }

private:
    const UIExecutor           loop;
    WindowControlHost          controls;
    std::optional<std::string> named;
    Open                       open;  // interface thread only, as `close`
    Close                      close;
};

/// @brief The second windows opened beside the hosted ones of an application, by the page they show. Thread-safe.
class HostedPages {
    struct Holder {
        const WindowControl*        control{nullptr};
        std::weak_ptr<HostedWindow> beside;
    };
    SecondaryWindowControls                    controls{UIExecutor{}};
    mutable std::mutex                         mutex;
    std::map<std::string, Holder, std::less<>> holders;

public:
    /// The window of `page` was made beside `first`, on the loop `executor`.
    void publish(const std::string& page, WindowControl& control, const UIExecutor& executor, const std::shared_ptr<HostedWindow>& first) {
        {
            std::lock_guard lock(mutex);
            holders.insert_or_assign(page, Holder{&control, first});
        }
        controls.publish(page, control, executor);
    }
    /// The window of `page` that had `control` is closing: the handlers of whenClosed() are told.
    void retract(const std::string& page, const WindowControl& control) noexcept {
        {
            std::lock_guard lock(mutex);
            if (const auto found = holders.find(page); found != holders.end() && found->second.control == &control)
                holders.erase(found);
        }
        controls.retract(page, control);
    }
    /// The window beside which `page` is shown now, null when none shows it.
    [[nodiscard]] std::shared_ptr<HostedWindow> holderOf(std::string_view page) const {
        std::lock_guard lock(mutex);
        const auto      found = holders.find(page);
        return found == holders.end() ? nullptr : found->second.beside.lock();
    }
    /// Whether a second window showed `page`, now or before.
    [[nodiscard]] bool knows(std::string_view page) const {
        return controls.knows(page);
    }
    [[nodiscard]] WindowControlRef control(std::string_view page) {
        return controls.control(page);
    }
    [[nodiscard]] WindowClosedSubscription whenClosed(std::function<void(const std::string&)> handler) {
        return controls.whenClosed(std::move(handler));
    }
    /// Tells the handler of a subscription made elsewhere too.
    void alsoTell(const WindowClosedSubscription& subscription) {
        controls.alsoTell(subscription);
    }
};

}  // namespace webfront::frontend
