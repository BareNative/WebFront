// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — components/graphics
// Role: The second windows that a desktop scene window opens for the pages of its application, without a scene.
// Thread: ui-loop | Alloc: unrestricted
// LLM: no toolkit here; the adapter gives the window, WindowRegistry.hpp the rules shared with the frontends, the proof is the view's own

// The page of a scene window may open another page of its application (`openSatellite()` of the window service). The scene
// window holds these windows: they run on its interface loop and end with it. Each is a window of the same adapter in its
// `Layout::page`: a web view alone, mounted without a session since there is no surface to lend, with a proof of its own.
//
// `Window` is the adapter's. It befriends this class, which uses:
//  - `static std::shared_ptr<Window> besideFirst(Window& first, const WindowOptions&)`: the window, hidden, with a page layout;
//  - `mountView()`, `hostedWindow()`, `show()`, `close()`, and `present()`, which brings the window to the front;
//  - `frontend::WindowControl* controlOf()`: its control, until it has closed;
//  - `std::function<void()> closing`: called once when the window closes, while its view and its control still live;
//  - `static bool inModalLoop()`: a menu or a dialog of the toolkit runs its own loop: no window may be destroyed under it;
//  - `void settleLater()`, on the first window, when that may be: calls `settle()` a little later, from its loop.

#pragma once

#include "../../frontend/HostedWindow.hpp"
#include "../../frontend/WindowControl.hpp"
#include "../../frontend/WindowRegistry.hpp"
#include "../../ViewAssociation.hpp"
#include "Host.hpp"
#include "InterfaceWork.hpp"
#include "Session.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace webfront::graphics {

/// @brief `WindowOptions::background` as the adapters take it (0xRRGGBB); nothing for an empty or invalid colour.
[[nodiscard]] inline std::optional<std::uint32_t> backgroundOf(const WindowOptions& options) {
    const auto colour = frontend::detail::parseBackground(options.background);
    if (!colour)
        return std::nullopt;
    std::uint32_t result = 0;
    for (std::size_t channel = 0; channel < 3; ++channel)
        result = (result << 8) | static_cast<std::uint32_t>(std::lround((*colour)[channel] * 255.0F));
    return result;
}

template <typename Window>
class PageWindows {
    /// One second window. Its end is the window's own: `finish()` runs from the callback of its closing.
    struct Page {
        frontend::HostedPage         wanted;
        std::shared_ptr<Window>      window;
        std::unique_ptr<MountedView> view;  // before the window goes
        ViewId                       viewId{0};
        frontend::WindowControl*     published{nullptr};
        // What WindowRegistry asks of a session.
        bool                  closed{false};
        std::exception_ptr    failure;
        std::function<void()> closedHook;

        Page()                       = default;
        Page(const Page&)            = delete;
        Page& operator=(const Page&) = delete;
        ~Page() {
            finish();
            if (window)
                window->closing = nullptr;
        }
        void finish() noexcept {
            if (std::exchange(closed, true))
                return;
            if (published) {
                try {
                    if (!wanted.options.rememberAs.empty())
                        if (const auto placement = published->restorablePlacement())
                            frontend::savePlacement(wanted.options, *placement);
                } catch (...) {
                    // The window closes all the same.
                }
                wanted.windows->retract(wanted.page, *std::exchange(published, nullptr));
            }
            if (viewId != 0)
                wanted.proofs->revoke(viewId);
            view.reset();
            if (closedHook) {
                const auto told = std::exchange(closedHook, nullptr);
                try {
                    told();
                } catch (...) {
                    // Nobody to tell: the page is over.
                }
            }
        }
    };

    struct Hooks {
        static constexpr std::string_view name = "WebFront scene window";
        frontend::UIExecutor              loop{};
        std::shared_ptr<bool>             alive{std::make_shared<bool>(true)};
        std::function<void()>             settle{};

        template <typename Registry>
        void scheduleReap(Registry&) {
            detail::postToInterface(loop, loop.session(), [this, life = std::weak_ptr<bool>{alive}] {
                if (!life.expired())
                    settle();
            });
        }
        void cancelReap() noexcept { }  // a late one finds nothing to destroy
        void present(Page& page) {
            page.window->present();
        }
        bool close(Page& page) {
            page.window->close();
            page.finish();  // a window that was never on screen may ignore a request to close
            return true;
        }
    };

    Window&                                       first;
    std::weak_ptr<frontend::HostedWindow>         firstHosted;
    Page                                          primary;  // stands for the first window: `closed` refuses new ones
    frontend::detail::WindowRegistry<Page, Hooks> registry;

    static void place(Page& page, const std::optional<frontend::WindowPlacement>& saved) {
        auto& control = *page.published;
        if (!saved)
            return;
        static_cast<void>(control.resize(saved->width, saved->height));
        const auto areas = control.screenAreas();
        if (areas && frontend::reachable(*saved, *areas))
            static_cast<void>(control.move(*saved->x, *saved->y));
    }

public:
    PageWindows(Window& window, const std::shared_ptr<frontend::HostedWindow>& hosted) : first(window), firstHosted(hosted) {
        registry.primary      = &primary;
        registry.hooks.loop   = hosted->uiExecutor();
        registry.hooks.settle = [this] {
            settle();
        };
    }
    PageWindows(const PageWindows&)            = delete;
    PageWindows& operator=(const PageWindows&) = delete;
    ~PageWindows() {
        closeAll();
        registry.hooks.alive.reset();
        registry.clear();
    }

    /// Destroys the windows that closed, or later when a menu runs its own loop: the window that shows it may be one of them.
    void settle() {
        if (!Window::inModalLoop())
            registry.reap();
        else
            first.settleLater();
    }
    void open(frontend::HostedPage wanted) {
        const auto name = wanted.page;
        registry.open(
            name,
            [&](Page&) {
                auto page             = std::make_shared<Page>();
                page->wanted          = std::move(wanted);
                page->wanted.options  = frontend::detail::resolveWindow(std::move(page->wanted.options));
                const auto& asked     = page->wanted;
                page->window          = Window::besideFirst(first, asked.options);
                page->window->closing = [shown = std::weak_ptr<Page>{page}] {
                    if (const auto target = shown.lock())
                        target->finish();
                };
                const auto hosted = page->window->hostedWindow();
                hosted->showsPage(asked.page);
                // A page of a second window opens and closes the windows of the first.
                hosted->opensPages(
                    [beside = firstHosted](frontend::HostedPage next) {
                        const auto target = beside.lock();
                        if (!target)
                            throw std::logic_error("webfront: the first window has closed");
                        target->openPage(std::move(next));
                    },
                    [beside = firstHosted](const std::string& shown) {
                        const auto target = beside.lock();
                        return target && target->closePage(shown);
                    });
                page->viewId = detail::SessionState::nextViewId();
                ViewRequest request{.view = page->viewId, .url = asked.url, .configuration = {}, .launch = asked.proofs->issue(page->viewId)};
                asked.proofs->hostedBy(page->viewId, hosted);
                page->view = page->window->mountView(request);
                if (!page->view)
                    throw std::runtime_error("the window mounted no view");
                page->published = page->window->controlOf();
                asked.windows->publish(asked.page, *page->published, hosted->uiExecutor(), firstHosted.lock());
                return page;
            },
            [&](Page& page, Page&) {
                const auto& options = page.wanted.options;
                const auto  saved   = frontend::loadPlacement(options);
                const auto  state   = frontend::restoredOptions(options, saved);
                auto&       control = *page.published;
                static_cast<void>(control.setMinimumSize(options.minimumWidth, options.minimumHeight));
                place(page, saved);
                page.window->show();
                if (page.closed)
                    return;
                place(page, saved);  // a toolkit that places no window before it is shown
                if (options.alwaysOnTop)
                    static_cast<void>(control.setAlwaysOnTop(true));
                if (state.fullscreen)
                    static_cast<void>(control.setFullscreen(true));
                else if (state.maximized)
                    static_cast<void>(control.setMaximized(true));
            });
    }
    /// False when no window shows `page`.
    bool close(const std::string& page) {
        return registry.close(page);
    }
    /// The first window is closing: the others close with it, and no other opens.
    void closeAll() noexcept {
        primary.closed = true;
        try {
            while (!registry.secondary.empty())
                static_cast<void>(registry.close(std::string(registry.secondary.begin()->first)));
        } catch (...) {
            // The destructor ends those that remain.
        }
    }
};

}  // namespace webfront::graphics
