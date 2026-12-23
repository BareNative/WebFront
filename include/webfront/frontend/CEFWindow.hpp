// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of a CEF Views window: placement, state, menus (a bar of buttons), context menu, tray (Linux) and global shortcuts.
// Thread: ui-loop | Alloc: unrestricted
// LLM: included by CEF.hpp only with WEBFRONT_EMBED_CEF; every call on CEF's UI thread, release() before CefShutdown

#pragma once

#include "StatusNotifier.hpp"
#include "WindowControl.hpp"
#include "X11Shortcuts.hpp"

#if defined(WEBFRONT_EMBED_CEF)

    #include "cef_browser.h"
    #include "cef_menu_model.h"
    #include "cef_menu_model_delegate.h"
    #include "cef_task.h"
    #include "views/cef_browser_view.h"
    #include "views/cef_display.h"
    #include "views/cef_label_button.h"
    #include "views/cef_menu_button.h"
    #include "views/cef_menu_button_delegate.h"
    #include "views/cef_panel.h"
    #include "views/cef_window.h"

    #if defined(__linux__)
        #include "internal/cef_types_linux.h"
    #endif

    #include <cstdlib>
    #include <filesystem>
    #include <map>
    #include <memory>
    #include <string>
    #include <string_view>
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

/// The key of a parsed shortcut as CEF's accelerators take it (a Windows virtual key) and whether Shift types it on a US
/// keyboard (plus, !, ?...); a key of 0 when CEF has none.
struct AcceleratorKey {
    int  key   = 0;
    bool shift = false;
};
inline AcceleratorKey acceleratorKey(const frontend::Shortcut& shortcut) {
    const auto& key = shortcut.key;
    if (key.size() == 1) {
        const auto character = key[0];
        if (character >= 'a' && character <= 'z')
            return {character - 'a' + 'A'};
        if (character >= '0' && character <= '9')
            return {character};
        static constexpr std::pair<char, AcceleratorKey> punctuation[] = {
            { '-',       {0xBD}},
            { '=',       {0xBB}},
            { ',',       {0xBC}},
            { '.',       {0xBE}},
            { '/',       {0xBF}},
            { ';',       {0xBA}},
            {'\'',       {0xDE}},
            { '[',       {0xDB}},
            { ']',       {0xDD}},
            {'\\',       {0xDC}},
            { '`',       {0xC0}},
            { '!',  {'1', true}},
            { '@',  {'2', true}},
            { '#',  {'3', true}},
            { '$',  {'4', true}},
            { '%',  {'5', true}},
            { '^',  {'6', true}},
            { '&',  {'7', true}},
            { '*',  {'8', true}},
            { '(',  {'9', true}},
            { ')',  {'0', true}},
            { '_', {0xBD, true}},
            { '+', {0xBB, true}},
            { '{', {0xDB, true}},
            { '}', {0xDD, true}},
            { '|', {0xDC, true}},
            { ':', {0xBA, true}},
            { '"', {0xDE, true}},
            { '<', {0xBC, true}},
            { '>', {0xBE, true}},
            { '?', {0xBF, true}},
            { '~', {0xC0, true}},
        };
        for (const auto& [symbol, code] : punctuation)
            if (character == symbol)
                return code;
        return {};
    }
    static constexpr std::pair<std::string_view, AcceleratorKey> names[] = {
        { "enter",       {0x0D}},
        {"escape",       {0x1B}},
        {"delete",       {0x2E}},
        { "space",       {0x20}},
        {   "tab",       {0x09}},
        {    "up",       {0x26}},
        {  "down",       {0x28}},
        {  "left",       {0x25}},
        { "right",       {0x27}},
        {  "plus", {0xBB, true}},
    };
    for (const auto& [name, code] : names)
        if (key == name)
            return code;
    if (key.size() > 1 && key[0] == 'f')
        return {0x70 + std::atoi(key.c_str() + 1) - 1};
    return {};
}
/**
 * The application menu of a CEF window: Views has no menu bar, so it is a row of buttons above the page, each opening its
 * submenu (a top-level item without one is chosen by its button), and the shortcuts are accelerators of the window.
 */
class CefApplicationMenu {
public:
    static constexpr int firstCommand = 27500;  // the leaves, in the order of menuLeaves()
    static constexpr int firstSubmenu = 26900;  // the entries that open a submenu, below the leaves (validMenu allows 512 items)

    using Chosen = std::function<void(std::size_t)>;

    /// Fills `bar` (emptied first) with the buttons of `menu`.
    CefApplicationMenu(CefRefPtr<CefPanel> bar, const Menu& menu, Chosen chosen) : panel(std::move(bar)), shared(new Shared(std::move(chosen))) {
        panel->RemoveAllChildViews();
        std::size_t leaf     = 0;
        int         top      = 0;
        int         submenus = 0;
        for (const auto& item : menu) {
            if (item.separator)
                continue;
            if (item.items.empty()) {
                auto button = CefLabelButton::CreateLabelButton(shared, item.label);
                button->SetID(1 + top);
                button->SetEnabled(item.enabled);
                shared->direct[1 + top] = leaf++;
                panel->AddChildView(button);
            } else {
                auto model = CefMenuModel::CreateMenuModel(shared);
                build(model, item.items, leaf, submenus);
                auto button = CefMenuButton::CreateMenuButton(shared, item.label);
                button->SetID(1 + top);
                button->SetEnabled(item.enabled);
                shared->models[1 + top] = model;
                panel->AddChildView(button);
            }
            ++top;
        }
        panel->Layout();
    }
    ~CefApplicationMenu() {
        // The models hold the delegate that holds them: the cycle is broken here.
        shared->chosen = {};
        shared->models.clear();
        shared->direct.clear();
        panel->RemoveAllChildViews();
        panel->Layout();
    }

private:
    // Both delegates in one object would derive twice from CefBaseRefCounted: the button and the model each have their own.
    struct Shared : CefMenuButtonDelegate, CefMenuModelDelegate {
        explicit Shared(Chosen value) : chosen(std::move(value)) { }
        void OnButtonPressed(CefRefPtr<CefButton> button) override {
            if (const auto found = direct.find(button->GetID()); found != direct.end() && chosen)
                chosen(found->second);
        }
        void OnMenuButtonPressed(CefRefPtr<CefMenuButton> button, const CefPoint& at, CefRefPtr<CefMenuButtonPressedLock>) override {
            if (const auto found = models.find(button->GetID()); found != models.end())
                button->ShowMenu(found->second, at, CEF_MENU_ANCHOR_TOPLEFT);
        }
        void ExecuteCommand(CefRefPtr<CefMenuModel>, int command, cef_event_flags_t) override {
            if (command >= firstCommand && chosen)
                chosen(static_cast<std::size_t>(command - firstCommand));
        }
        void AddRef() const override {
            references.AddRef();
        }
        bool Release() const override {
            if (references.Release()) {
                delete this;
                return true;
            }
            return false;
        }
        bool HasOneRef() const override {
            return references.HasOneRef();
        }
        bool HasAtLeastOneRef() const override {
            return references.HasAtLeastOneRef();
        }

        Chosen                                 chosen;
        std::map<int, std::size_t>             direct;
        std::map<int, CefRefPtr<CefMenuModel>> models;
        CefRefCount                            references;
    };

    static void build(CefRefPtr<CefMenuModel> target, const Menu& menu, std::size_t& leaf, int& submenus) {
        for (const auto& item : menu) {
            if (item.separator) {
                target->AddSeparator();
                continue;
            }
            if (!item.items.empty()) {
                // Its own command, past the leaves, so that its (inherited) state applies to the entry that opens it.
                const int  command = firstSubmenu + submenus++;
                const auto child   = target->AddSubMenu(command, item.label);
                target->SetEnabled(command, item.enabled);
                build(child, item.items, leaf, submenus);
                continue;
            }
            const int  command  = firstCommand + static_cast<int>(leaf++);
            const auto shortcut = frontend::parseShortcut(item.shortcut);
            const auto key      = shortcut && !shortcut->meta ? acceleratorKey(*shortcut) : AcceleratorKey{};
            // A shortcut the window cannot take (Meta) is still shown, in the label.
            const auto label = shortcut && !key.key ? item.label + " (" + item.shortcut + ")" : item.label;
            if (item.checkable) {
                target->AddCheckItem(command, label);
                target->SetChecked(command, item.checked);
            } else
                target->AddItem(command, label);
            if (key.key)
                target->SetAccelerator(command, key.key, shortcut->shift || key.shift, shortcut->control, shortcut->alt);
            target->SetEnabled(command, item.enabled);
        }
    }

    CefRefPtr<CefPanel> panel;
    CefRefPtr<Shared>   shared;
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
    /// The panel above the page that holds the buttons of the application menu.
    void setMenuBar(CefRefPtr<CefPanel> panel) {
        menuBar = std::move(panel);
    }
    /// An accelerator of the window was pressed: true when it is the shortcut of an item of the application menu.
    bool acceleratorPressed(int command) {
        if (command < CefApplicationMenu::firstCommand || static_cast<std::size_t>(command - CefApplicationMenu::firstCommand) >= menuIds.size())
            return false;
        chooseMenu(static_cast<std::size_t>(command - CefApplicationMenu::firstCommand));
        return true;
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
        trayIcon.clear();
    #endif
        globals.clear();
        globalSelected = {};
        if (window)
            window->RemoveAllAccelerators();
        applicationMenu.reset();
        menuBar = nullptr;
        menuIds.clear();
        menuEnabled.clear();
        menuSelected = {};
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
                .menu        = menuBar != nullptr,
                .contextMenu = true,
    #if defined(__linux__)
                .tray            = frontend::detail::sni::StatusNotifierItem::available(),
                .globalShortcuts = frontend::detail::x11::GlobalShortcuts::available(),
    #else
                .tray            = false,
                .globalShortcuts = false,
    #endif
                .title       = true,
                .screens     = placed,
                .fileDialogs = true};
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
    [[nodiscard]] std::expected<std::vector<frontend::ScreenArea>, frontend::WindowFailure> screenAreas() override {
        if (!positionable())
            return std::unexpected(frontend::WindowFailure::unsupported);
        return screens();
    }
    [[nodiscard]] std::expected<std::string, frontend::WindowFailure> title() override {
        if (!window)
            return std::unexpected(frontend::WindowFailure::closed);
        return window->GetTitle().ToString();
    }
    frontend::WindowStatus setTitle(std::string_view title) override {
        if (!frontend::validTitle(title))
            return std::unexpected(frontend::WindowFailure::invalid);
        if (!window)
            return closed();
        window->SetTitle(CefString(std::string(title)));
        return {};
    }
    frontend::WindowStatus setMenu(const Menu& menu, Selected selected) override {
        if (!frontend::validMenu(menu))
            return std::unexpected(frontend::WindowFailure::invalid);
        if (!window)
            return closed();
        if (!menuBar)
            return unsupported();
        window->RemoveAllAccelerators();
        applicationMenu.reset();
        menuIds.clear();
        menuEnabled.clear();
        menuSelected = {};
        if (!menu.empty()) {
            const auto shown = frontend::withInheritedState(menu);
            applicationMenu  = std::make_unique<CefApplicationMenu>(menuBar, shown, [this](std::size_t index) {
                chooseMenu(index);
            });
            for (const auto* leaf : frontend::menuLeaves(shown)) {
                const auto command = CefApplicationMenu::firstCommand + static_cast<int>(menuIds.size());
                menuIds.push_back(leaf->id);
                menuEnabled.push_back(leaf->enabled);
                // Views accelerators have no Meta: such a shortcut stays in the label only.
                if (const auto shortcut = frontend::parseShortcut(leaf->shortcut); shortcut && leaf->enabled && !shortcut->meta)
                    if (const auto key = acceleratorKey(*shortcut); key.key)
                        window->SetAccelerator(command, key.key, shortcut->shift || key.shift, shortcut->control, shortcut->alt, false);
            }
            menuSelected = std::move(selected);
        }
        window->InvalidateLayout();
        return {};
    }
    frontend::WindowStatus setTray(const std::optional<frontend::Tray>& tray, Selected selected) override {
        if (!window)
            return closed();
    #if defined(__linux__)
        return trayIcon.set(tray, std::move(selected));
    #else
        static_cast<void>(tray);
        static_cast<void>(selected);
        return unsupported();
    #endif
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
        if (source == frontend::MenuSource::application) {
            const auto found = std::ranges::find(menuIds, id);
            if (!window)
                return closed();
            if (found == menuIds.end())
                return std::unexpected(frontend::WindowFailure::invalid);
            chooseMenu(static_cast<std::size_t>(found - menuIds.begin()));
            return {};
        }
        if (source == frontend::MenuSource::tray) {
    #if defined(__linux__)
            return trayIcon.activate(id);
    #else
            return unsupported();
    #endif
        }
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

    frontend::WindowStatus runFileDialog(const frontend::FileDialog& dialog, FilesChosen chosen) override {
        using Kind = frontend::FileDialog::Kind;
        if (!window || !view)
            return closed();
        const auto page    = view->AsBrowserView();
        const auto browser = page ? page->GetBrowser() : nullptr;
        if (!browser)
            return closed();
        const auto mode = dialog.kind == Kind::save       ? FILE_DIALOG_SAVE
                          : dialog.kind == Kind::folder   ? FILE_DIALOG_OPEN_FOLDER
                          : dialog.kind == Kind::openMany ? FILE_DIALOG_OPEN_MULTIPLE
                                                          : FILE_DIALOG_OPEN;
        // One entry per kind of file: "name|.ext;.ext".
        std::vector<CefString> filters;
        for (const auto& kind : dialog.filters) {
            std::string entry = kind.name + "|";
            for (const auto& extension : kind.extensions)
                entry += (entry.back() == '|' ? "." : ";.") + extension;
            filters.emplace_back(entry);
        }
        // The folder shown first and the name proposed travel as one path; a folder alone ends with a separator.
        // A path is wide on Windows, where its narrow form is not UTF-8.
        const auto proposed = std::filesystem::path(std::u8string(dialog.suggestedName.begin(), dialog.suggestedName.end()));
        const auto initial  = dialog.directory.empty() ? proposed : dialog.directory / proposed;
        browser->GetHost()->RunFileDialog(mode, dialog.title, CefString(initial.native()), filters, new FileAnswer(std::move(chosen)));
        return {};
    }

private:
    /// Receives what a file dialog answers, on the interface thread.
    class FileAnswer : public CefRunFileDialogCallback {
    public:
        explicit FileAnswer(FilesChosen handler) : chosen(std::move(handler)) { }
        void OnFileDialogDismissed(const std::vector<CefString>& files) override {
            try {
                std::vector<std::filesystem::path> paths;
                for (const auto& file : files)
    #if defined(_WIN32)
                    paths.emplace_back(file.ToWString());
    #else
                    paths.emplace_back(file.ToString());
    #endif
                if (const auto handler = std::exchange(chosen, {}))
                    handler(std::move(paths));
            } catch (...) {
                try {
                    log::error("CEF: a file dialog handler failed");
                } catch (...) { }
            }
        }

    private:
        FilesChosen chosen;
        IMPLEMENT_REFCOUNTING(FileAnswer);
    };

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

    CefRefPtr<CefWindow>                window;
    CefRefPtr<CefView>                  view;
    CefRefPtr<CefContextMenu>           pending;
    WindowPlacement                     remembered{};
    CefRefPtr<CefPanel>                 menuBar;
    std::unique_ptr<CefApplicationMenu> applicationMenu;
    std::vector<std::string>            menuIds;
    std::vector<bool>                   menuEnabled;
    Selected                            menuSelected;
    #if defined(__linux__)
    frontend::detail::sni::TrayIcon trayIcon;  // a StatusNotifierItem on the session bus
    #endif

    void chooseMenu(std::size_t index) noexcept {
        if (index >= menuIds.size() || !menuEnabled[index] || !menuSelected)
            return;
        try {
            // Copies: the handler may replace the menu it comes from.
            const auto id      = menuIds[index];
            const auto handler = menuSelected;
            handler(id);
        } catch (...) {
            try {
                log::error("CEF: a menu handler failed");
            } catch (...) { }
        }
    }
    #if defined(__linux__)
    std::unique_ptr<frontend::detail::x11::GlobalShortcuts> grabber;  // the global shortcuts, X11 only
    #endif
    std::function<void(int, int)> minimumSizeChanged;
};

}  // namespace webfront::cef
#endif
