// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of a CEF Views window: placement, state and context menu; no application menu nor tray.
// Thread: ui-loop | Alloc: unrestricted
// LLM: included by CEF.hpp only with WEBFRONT_EMBED_CEF; every call on CEF's UI thread, release() before CefShutdown

#pragma once

#include "WindowControl.hpp"
#include "X11Shortcuts.hpp"

#if defined(WEBFRONT_EMBED_CEF)

    #include "cef_menu_model.h"
    #include "cef_menu_model_delegate.h"
    #include "cef_task.h"
    #include "views/cef_display.h"
    #include "views/cef_window.h"

    #if defined(__linux__)
        #include "internal/cef_types_linux.h"
    #endif

    #include <string>
    #include <utility>
    #include <vector>

namespace webfront::cef {

using frontend::WindowPlacement;

/// A function run as a task of CEF's interface thread.
class FunctionTask : public CefTask {
public:
    explicit FunctionTask(std::function<void()> work) : function(std::move(work)) { }
    void Execute() override {
        if (function)
            function();
    }

private:
    std::function<void()> function;
    IMPLEMENT_REFCOUNTING(FunctionTask);
};

/// One context menu: its ids, what was chosen, and the answer it owes once.
class CefContextMenu : public CefMenuModelDelegate {
public:
    static constexpr int firstCommand = 28500;  // MENU_ID_USER_FIRST and beyond are the application's

    CefContextMenu(const Menu& menu, frontend::WindowControl::Closed whenClosed) : closed(std::move(whenClosed)) {
        model = CefMenuModel::CreateMenuModel(this);
        build(model, frontend::withInheritedState(menu));
    }

    CefRefPtr<CefMenuModel> nativeModel() const {
        return model;
    }
    /// Records the choice of `id`, false when the menu has no such enabled item.
    bool choose(std::string_view id) {
        if (!closed)
            return false;  // already answered: the menu is gone
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (ids[i] == id && enabled[i]) {
                choice = ids[i];
                return true;
            }
        return false;
    }
    /// Runs the handler, once.
    void answer() noexcept {
        if (const auto handler = std::exchange(closed, {})) {
            try {
                handler(choice);
            } catch (...) {
                try {
                    log::error("CEF: a menu handler failed");
                } catch (...) { }
            }
        }
        model = nullptr;  // the model holds its delegate
    }

    void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override {
        const auto index = static_cast<std::size_t>(command - firstCommand);
        if (command >= firstCommand && index < ids.size())
            choice = ids[index];
    }
    void MenuClosed(CefRefPtr<CefMenuModel>) override {
        // The command of the chosen item may be executed after the menu is told closed: answer from the next task.
        CefPostTask(TID_UI, new Answer(this));
    }

private:
    class Answer : public CefTask {
    public:
        explicit Answer(CefRefPtr<CefContextMenu> owner) : menu(std::move(owner)) { }
        void Execute() override {
            menu->answer();
        }

    private:
        CefRefPtr<CefContextMenu> menu;
        IMPLEMENT_REFCOUNTING(Answer);
    };

    void build(CefRefPtr<CefMenuModel> target, const Menu& menu) {
        for (const auto& item : menu) {
            if (item.separator) {
                target->AddSeparator();
                continue;
            }
            const int command = firstCommand + static_cast<int>(ids.size());
            if (!item.items.empty()) {
                // A submenu takes a command of its own, which no handler answers.
                ids.emplace_back();
                enabled.push_back(false);
                const auto child = target->AddSubMenu(command, item.label);
                build(child, item.items);
            } else {
                ids.push_back(item.id);
                enabled.push_back(item.enabled);
                if (item.checkable) {
                    target->AddCheckItem(command, item.label);
                    target->SetChecked(command, item.checked);
                } else
                    target->AddItem(command, item.label);
            }
            target->SetEnabled(command, item.enabled);
        }
    }

    CefRefPtr<CefMenuModel>         model;
    std::vector<std::string>        ids;
    std::vector<bool>               enabled;
    std::optional<std::string>      choice;
    frontend::WindowControl::Closed closed;
    IMPLEMENT_REFCOUNTING(CefContextMenu);
};

/**
 * @brief The window of the CEF frontend. Position and always-on-top are unsupported where Chromium does not use X11 on
 * Linux (Wayland). The Views toolkit offers neither an application menu bar of its own nor a notification icon.
 */
class CefWindowControl : public frontend::WindowControl {
public:
    explicit CefWindowControl(std::function<void(int, int)> onMinimumSize = {}) : minimumSizeChanged(std::move(onMinimumSize)) { }

    /// The window exists: from now on the control answers for it.
    void attach(CefRefPtr<CefWindow> created) {
        window = std::move(created);
        boundsChanged();
    }
    /// The view of the page, whose top left corner places the context menus.
    void setView(CefRefPtr<CefView> pageView) {
        view = std::move(pageView);
    }
    /// The window moved, was resized or changed state: keeps what another session restores.
    void boundsChanged() {
        if (!window)
            return;
        const auto now = current();
        if (now.minimized)
            return;  // a minimized window does not say that it was maximized: keep what was known
        remembered.maximized  = now.maximized;
        remembered.fullscreen = now.fullscreen;
        if (!now.maximized && !now.fullscreen && now.width > 0 && now.height > 0) {
            remembered.x      = now.x;
            remembered.y      = now.y;
            remembered.width  = now.width;
            remembered.height = now.height;
        }
    }
    /// The last placement worth restoring; known after the window is gone.
    [[nodiscard]] std::optional<WindowPlacement> lastPlacement() const {
        if (remembered.width <= 0)
            return std::nullopt;
        return remembered;
    }
    void release() noexcept {
    #if defined(__linux__)
        grabber.reset();
    #endif
        globals.clear();
        globalSelected = {};
        if (pending) {
            pending->answer();
            pending = nullptr;
        }
        window = nullptr;
        view   = nullptr;
    }

    static std::vector<frontend::ScreenArea> screens() {
        std::vector<CefRefPtr<CefDisplay>> displays;
        CefDisplay::GetAllDisplays(displays);
        std::vector<frontend::ScreenArea> areas;
        for (const auto& display : displays) {
            const auto area = display->GetWorkArea();
            areas.push_back({area.x, area.y, area.width, area.height});
        }
        return areas;
    }

    /// Whether the system lets a program place its windows.
    static bool positionable() {
    #if defined(__linux__)
        // cef_get_xdisplay() is also set on a Wayland desktop (XWayland), where Chromium cannot place its windows.
        const char* session = std::getenv("XDG_SESSION_TYPE");
        return cef_get_xdisplay() != nullptr && !frontend::waylandSession(session ? session : "");
    #else
        return true;
    #endif
    }

    [[nodiscard]] frontend::WindowFeatures features() override {
        const bool placed = positionable();
        return {.position    = placed,
                .size        = true,
                .maximize    = true,
                .fullscreen  = true,
                .minimize    = true,
                .alwaysOnTop = placed,
                .minimumSize = true,
                .menu        = false,
                .contextMenu = true,
                .tray        = false,
    #if defined(__linux__)
                .globalShortcuts = frontend::detail::x11::GlobalShortcuts::available()};
    #else
                .globalShortcuts = false};
    #endif
    }
    [[nodiscard]] std::expected<WindowPlacement, frontend::WindowFailure> placement() override {
        if (!window)
            return std::unexpected(frontend::WindowFailure::closed);
        return current();
    }
    [[nodiscard]] std::expected<WindowPlacement, frontend::WindowFailure> restorablePlacement() override {
        auto result = placement();
        if (result && (result->maximized || result->fullscreen || result->minimized) && remembered.width > 0) {
            result->x         = remembered.x;
            result->y         = remembered.y;
            result->width     = remembered.width;
            result->height    = remembered.height;
            result->minimized = false;
        }
        return result;
    }

    frontend::WindowStatus move(int x, int y) override {
        if (!window)
            return closed();
        if (!positionable())
            return unsupported();
        window->SetPosition(CefPoint(x, y));
        return {};
    }
    frontend::WindowStatus resize(int width, int height) override {
        if (width <= 0 || height <= 0)
            return std::unexpected(frontend::WindowFailure::invalid);
        if (!window)
            return closed();
        window->SetSize(CefSize(width, height));
        return {};
    }
    frontend::WindowStatus setMaximized(bool on) override {
        if (!window)
            return closed();
        if (on)
            window->Maximize();
        else if (window->IsMaximized())
            window->Restore();
        return {};
    }
    frontend::WindowStatus setFullscreen(bool on) override {
        if (!window)
            return closed();
        window->SetFullscreen(on);
        return {};
    }
    frontend::WindowStatus minimize() override {
        if (!window)
            return closed();
        window->Minimize();
        return {};
    }
    frontend::WindowStatus setAlwaysOnTop(bool on) override {
        if (!window)
            return closed();
        if (!positionable())
            return unsupported();
        window->SetAlwaysOnTop(on);
        return {};
    }
    frontend::WindowStatus setMinimumSize(int width, int height) override {
        if (width < 0 || height < 0)
            return std::unexpected(frontend::WindowFailure::invalid);
        if (!window)
            return closed();
        if (minimumSizeChanged)
            minimumSizeChanged(width, height);
        window->InvalidateLayout();
        return {};
    }
    frontend::WindowStatus setGlobalShortcuts(const std::vector<frontend::GlobalShortcut>& list, Selected selected) override {
        if (!frontend::validGlobalShortcuts(list))
            return std::unexpected(frontend::WindowFailure::invalid);
        if (!window)
            return closed();
    #if defined(__linux__)
        if (!frontend::detail::x11::GlobalShortcuts::available())
            return unsupported();
        if (!grabber)
            grabber = std::make_unique<frontend::detail::x11::GlobalShortcuts>(
                [](std::function<void()> work) {
                    CefPostTask(TID_UI, new FunctionTask(std::move(work)));
                },
                [this](std::size_t index) {
                    fireGlobal(index);
                });
        std::vector<frontend::Shortcut> keys;
        for (const auto& item : list)
            keys.push_back(*frontend::parseShortcut(item.shortcut));
        if (const auto status = grabber->set(keys); !status)
            return status;
        globals        = list;
        globalSelected = std::move(selected);
        return {};
    #else
        static_cast<void>(selected);
        return unsupported();
    #endif
    }

    frontend::WindowStatus activate(frontend::MenuSource source, std::string_view id) override {
        if (!window)
            return closed();
        if (source == frontend::MenuSource::global)
            return activateGlobal(id);
        if (source != frontend::MenuSource::context)
            return unsupported();
        if (!window)
            return closed();
        if (!pending || !pending->choose(id))
            return std::unexpected(frontend::WindowFailure::invalid);
        const auto menu = std::exchange(pending, nullptr);
        window->CancelMenu();
        CefPostTask(TID_UI, new Dismiss(menu));  // should the toolkit not tell a menu it never showed that it closed
        return {};
    }

protected:
    frontend::WindowStatus popUp(const Menu& menu, int x, int y, Closed done) override {
        if (!window || !view)
            return closed();
        CefPoint at(x, y);
        if (!view->ConvertPointToScreen(at))
            return std::unexpected(frontend::WindowFailure::failed);
        if (pending) {
            window->CancelMenu();
            pending->answer();
        }
        pending = new CefContextMenu(menu, std::move(done));
        window->ShowMenu(pending->nativeModel(), at, CEF_MENU_ANCHOR_TOPLEFT);
        return {};
    }

private:
    class Dismiss : public CefTask {
    public:
        explicit Dismiss(CefRefPtr<CefContextMenu> dismissed) : menu(std::move(dismissed)) { }
        void Execute() override {
            menu->answer();
        }

    private:
        CefRefPtr<CefContextMenu> menu;
        IMPLEMENT_REFCOUNTING(Dismiss);
    };

    static frontend::WindowStatus closed() {
        return std::unexpected(frontend::WindowFailure::closed);
    }
    [[nodiscard]] WindowPlacement current() {
        const auto      bounds = window->GetBounds();
        WindowPlacement result;
        if (positionable()) {
            result.x = bounds.x;
            result.y = bounds.y;
        }
        result.width      = bounds.width;
        result.height     = bounds.height;
        result.maximized  = window->IsMaximized();
        result.fullscreen = window->IsFullscreen();
        result.minimized  = window->IsMinimized();
        return result;
    }

    CefRefPtr<CefWindow>      window;
    CefRefPtr<CefView>        view;
    CefRefPtr<CefContextMenu> pending;
    WindowPlacement           remembered{};
    #if defined(__linux__)
    std::unique_ptr<frontend::detail::x11::GlobalShortcuts> grabber;  // the global shortcuts, X11 only
    #endif
    std::function<void(int, int)> minimumSizeChanged;
};

}  // namespace webfront::cef
#endif
