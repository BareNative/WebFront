// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of a Win32 window: placement, full screen, menu bar, context menu, accelerators and notification icon.
// Thread: ui-loop | Alloc: unrestricted
// LLM: used by WebView2.hpp; every call happens on the interface thread, release() before the window is destroyed

#pragma once

#include "Win32Dpi.hpp"
#include "WindowControl.hpp"

#if defined(_WIN32)

    #include "../system/WindowsCompat.hpp"

    #include <algorithm>
    #include <cstdlib>
    #include <cwchar>
    #include <filesystem>
    #include <string>
    #include <utility>
    #include <vector>

    #include <shellapi.h>
    #include <shobjidl.h>
    #include <windows.h>
    #include <wrl/client.h>

namespace webfront::frontend::detail::win32 {

/// How many menu loops run on this thread: a secondary window is not destroyed under one (its control is in use).
inline thread_local int modalDepth = 0;
/// The context menu shown last on this thread, whichever window shows it: the one EndMenu() ends.
inline thread_local const void* topmostContext = nullptr;

/// The message the notification icon sends to the window.
inline constexpr UINT trayMessage = WM_APP + 0x4C5;

inline std::wstring wide(std::string_view text) {
    if (text.empty())
        return {};
    const auto   size   = static_cast<int>(text.size());
    const auto   length = MultiByteToWideChar(CP_UTF8, 0, text.data(), size, nullptr, 0);
    std::wstring result(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
    if (length > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), size, result.data(), length);
    return result;
}

/// The virtual key of a parsed shortcut, 0 when the keyboard has none.
inline UINT virtualKey(const Shortcut& shortcut) {
    const auto& key = shortcut.key;
    if (key.size() == 1 || key == "plus") {
        // The key that types the character in the current layout (its modifiers: layoutModifiers()).
        const auto scan = VkKeyScanW(key == "plus" ? L'+' : static_cast<wchar_t>(key[0]));
        return scan == -1 ? 0u : static_cast<UINT>(scan & 0xFF);
    }
    static constexpr std::pair<std::string_view, UINT> names[] = {
        { "enter",   VK_RETURN},
        {"escape",   VK_ESCAPE},
        {"delete",   VK_DELETE},
        { "space",    VK_SPACE},
        {   "tab",      VK_TAB},
        {    "up",       VK_UP},
        {  "down",     VK_DOWN},
        {  "left",     VK_LEFT},
        { "right",    VK_RIGHT},
        {  "plus", VK_OEM_PLUS}
    };
    for (const auto& [name, code] : names)
        if (key == name)
            return code;
    if (key.size() > 1 && key[0] == 'f')
        return static_cast<UINT>(VK_F1 + std::atoi(key.c_str() + 1) - 1);
    return 0;
}

/// The modifiers the keyboard layout needs to type the character of a shortcut (Shift for plus on a US keyboard, AltGr
/// elsewhere), as RegisterHotKey flags; none for a key that types no character.
inline UINT layoutModifiers(const Shortcut& shortcut) {
    const auto& key = shortcut.key;
    if (key.size() != 1 && key != "plus")
        return 0;
    const auto scan = VkKeyScanW(key == "plus" ? L'+' : static_cast<wchar_t>(key[0]));
    if (scan == -1)
        return 0;
    const auto shifts = (scan >> 8) & 0xFF;
    return ((shifts & 1) ? MOD_SHIFT : 0u) | ((shifts & 2) ? MOD_CONTROL : 0u) | ((shifts & 4) ? MOD_ALT : 0u);
}

class WindowControlWin32 : public WindowControl {
    using Scale = win32surface::DpiScope;  // the window's own coordinates, whatever the awareness of the calling thread

    static constexpr UINT applicationBase = 1000;
    static constexpr UINT trayBase        = 2000;
    static constexpr UINT contextBase     = 3000;
    static constexpr UINT trayId          = 1;
    static constexpr int  hotKeyBase      = 0x4000;  // the identifiers of RegisterHotKey: 0x4000 to 0xBFFF, renewed on each list

    struct Accelerator {
        Shortcut    shortcut;
        UINT        key;
        std::string id;
    };

    HWND                     window;
    std::function<void()>    relayout;
    HMENU                    menuBar = nullptr;
    std::vector<std::string> menuIds;
    std::vector<Accelerator> accelerators;
    Selected                 menuSelected;
    HMENU                    trayMenu     = nullptr;
    HICON                    trayIcon     = nullptr;
    bool                     trayShown    = false;
    bool                     ownsTrayIcon = false;
    std::vector<std::string> trayIds;
    Selected                 traySelected;
    bool                     full       = false;
    LONG_PTR                 savedStyle = 0;
    WINDOWPLACEMENT          savedWindowPlacement{};
    int                      minimumWidth = 0, minimumHeight = 0;
    // The context menu being shown: TrackPopupMenu runs a modal loop, which still dispatches the interface thread's work, so
    // activate("context", id) can choose in it and end that loop.
    struct ShownContext {
        HMENU                      menu = nullptr;
        std::vector<std::string>   ids;
        std::optional<std::size_t> chosen;
    };
    ShownContext* shownContext = nullptr;
    // The modal loop of a menu dispatches timers but not the messages posted to wake the interface thread: while a menu is
    // open, a timer runs modalPump (the executor's queue) instead.
    static inline thread_local const std::function<void()>* activePump = nullptr;
    static void CALLBACK                                    onModalTimer(HWND, UINT, UINT_PTR, DWORD) {
        if (activePump && *activePump)
            (*activePump)();
    }
    /// Runs menu with TrackPopupMenu, the interface thread's work still running.
    BOOL trackModal(HMENU menu, POINT at) {
        const auto outer = std::exchange(activePump, &modalPump);
        ++modalDepth;
        const auto timer  = SetTimer(nullptr, 0, 25, onModalTimer);
        const auto chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, window, nullptr);
        if (timer)
            KillTimer(nullptr, timer);
        activePump = outer;
        --modalDepth;
        return chosen;
    }

    [[nodiscard]] bool alive() const {
        return window && IsWindow(window);
    }
    static WindowStatus closed() {
        return std::unexpected(WindowFailure::closed);
    }
    static WindowStatus status(BOOL done) {
        if (!done)
            return std::unexpected(WindowFailure::failed);
        return {};
    }

    static HMENU build(const Menu& menu, HMENU target, UINT base, std::vector<std::string>& ids, std::vector<Accelerator>* keys) {
        for (const auto& item : menu) {
            if (item.separator) {
                AppendMenuW(target, MF_SEPARATOR, 0, nullptr);
                continue;
            }
            std::wstring label;
            for (const auto character : wide(item.label)) {
                label += character;
                if (character == L'&')
                    label += L'&';  // not a mnemonic
            }
            UINT flags = MF_STRING;
            if (!item.enabled)
                flags |= MF_GRAYED;
            if (!item.items.empty()) {
                const auto child = build(item.items, CreatePopupMenu(), base, ids, keys);
                AppendMenuW(target, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(child), label.c_str());
                continue;
            }
            if (item.checked)
                flags |= MF_CHECKED;
            if (const auto shortcut = parseShortcut(item.shortcut)) {
                label += L'\t' + wide(item.shortcut);
                if (keys && item.enabled)
                    keys->push_back({*shortcut, virtualKey(*shortcut), item.id});
            }
            AppendMenuW(target, flags, base + static_cast<UINT>(ids.size()), label.c_str());
            ids.push_back(item.id);
        }
        return target;
    }

    static void choose(const std::vector<std::string>& ids, const Selected& selected, std::size_t index) noexcept {
        if (index >= ids.size() || !selected)
            return;
        try {
            // Copies: the handler may replace the menu it comes from.
            const auto id      = ids[index];
            const auto handler = selected;
            handler(id);
        } catch (...) {
            try {
                log::error("WebView2: a menu handler failed");
            } catch (...) { }
        }
    }

    void removeMenu() {
        if (menuBar) {
            if (alive() && GetMenu(window) == menuBar)
                SetMenu(window, nullptr);
            DestroyMenu(std::exchange(menuBar, nullptr));
        }
        menuIds.clear();
        accelerators.clear();
        menuSelected = {};
    }

    NOTIFYICONDATAW trayData() const {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd   = window;
        data.uID    = trayId;
        return data;
    }

    void removeTray() {
        if (std::exchange(trayShown, false)) {
            auto data = trayData();
            Shell_NotifyIconW(NIM_DELETE, &data);
        }
        if (trayMenu)
            releaseTrayMenu(std::exchange(trayMenu, nullptr));
        if (trayIcon && ownsTrayIcon)
            DestroyIcon(trayIcon);
        trayIcon     = nullptr;
        ownsTrayIcon = false;
        trayIds.clear();
        traySelected = {};
    }

    // The tray menu being shown: the application may replace the tray from inside its modal loop (the pump runs its work),
    // so the menu shown is destroyed only once the loop is over, and its own items and handler answer the choice.
    HMENU trackedTray  = nullptr;
    HMENU deferredTray = nullptr;
    void  releaseTrayMenu(HMENU menu) {
        if (menu == trackedTray)
            deferredTray = menu;
        else
            DestroyMenu(menu);
    }

    void showTrayMenu() {
        if (!trayMenu)
            return;
        POINT at{};
        GetCursorPos(&at);
        SetForegroundWindow(window);  // without it the menu does not close when the user clicks elsewhere
        const auto ids      = trayIds;
        const auto selected = traySelected;
        trackedTray         = trayMenu;
        const auto chosen   = trackModal(trayMenu, at);
        trackedTray         = nullptr;
        if (deferredTray)
            DestroyMenu(std::exchange(deferredTray, nullptr));
        if (chosen >= static_cast<BOOL>(trayBase))
            choose(ids, selected, static_cast<std::size_t>(chosen) - trayBase);
    }

    // The identifier of each global shortcut, in its order: a WM_HOTKEY of a former list, still queued, matches none.
    std::vector<int> hotKeyIds;
    int              nextHotKey = hotKeyBase;
    void             unregisterHotKeys(const std::vector<int>& ids) noexcept {
        for (const auto id : ids)
            UnregisterHotKey(window, id);
    }
    /// Registers each shortcut under a new identifier; on a refusal, none stays registered.
    std::expected<std::vector<int>, WindowFailure> registerHotKeys(const std::vector<GlobalShortcut>& shortcuts) {
        std::vector<int> ids;
        for (std::size_t index = 0; index < shortcuts.size(); ++index) {
            const auto shortcut  = parseShortcut(shortcuts[index].shortcut);
            const auto key       = shortcut ? virtualKey(*shortcut) : 0u;
            const UINT modifiers = (shortcut && shortcut->alt ? MOD_ALT : 0u) | (shortcut && shortcut->control ? MOD_CONTROL : 0u)
                                   | (shortcut && shortcut->shift ? MOD_SHIFT : 0u) | (shortcut && shortcut->meta ? MOD_WIN : 0u)
                                   | (shortcut ? layoutModifiers(*shortcut) : 0u) | MOD_NOREPEAT;
            const int  id        = nextHotKey;
            nextHotKey           = nextHotKey == 0xBFFF ? hotKeyBase : nextHotKey + 1;
            if (!key || !RegisterHotKey(window, id, modifiers, key)) {
                unregisterHotKeys(ids);
                return std::unexpected(key ? WindowFailure::failed : WindowFailure::invalid);
            }
            ids.push_back(id);
        }
        return ids;
    }

    RECT outerRect() const {
        RECT bounds{};
        GetWindowRect(window, &bounds);
        return bounds;
    }

public:
    /// What the interface thread runs while a menu is open (WebView2: the executor's queue).
    std::function<void()> modalPump;
    /// Where the page starts in the client area, in pixels, when it does not fill it.
    std::function<POINT()> pageOrigin;

    WindowControlWin32(HWND handle, std::function<void()> onClientAreaChanged) : window(handle), relayout(std::move(onClientAreaChanged)) { }
    ~WindowControlWin32() override {
        release();
    }

    /// Removes the menu and the notification icon; the control then answers `closed`.
    void release() noexcept {
        try {
            removeTray();
            removeMenu();
            unregisterHotKeys(hotKeyIds);
            hotKeyIds.clear();
            globals.clear();
            globalSelected = {};
        } catch (...) { }
        window   = nullptr;
        relayout = {};
    }

    /// The messages of the window that are the control's; true when handled, with `result` as the procedure's answer.
    bool handleMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) {
        result = 0;
        if (message == WM_COMMAND && lParam == 0 && HIWORD(wParam) == 0) {
            const UINT id = LOWORD(wParam);
            if (id >= applicationBase && id < trayBase)
                choose(menuIds, menuSelected, id - applicationBase);
            else if (id >= trayBase && id < contextBase)
                choose(trayIds, traySelected, id - trayBase);
            else
                return false;
            return true;
        }
        if (message == WM_HOTKEY && static_cast<int>(wParam) >= hotKeyBase) {
            if (const auto found = std::ranges::find(hotKeyIds, static_cast<int>(wParam)); found != hotKeyIds.end())
                fireGlobal(static_cast<std::size_t>(found - hotKeyIds.begin()));
            return true;
        }
        if (message == trayMessage && wParam == trayId) {
            const auto event = static_cast<UINT>(lParam);
            if (event == WM_LBUTTONUP || event == WM_RBUTTONUP)
                showTrayMenu();
            return true;
        }
        if (message == WM_GETMINMAXINFO && (minimumWidth > 0 || minimumHeight > 0)) {
            auto& limits = *reinterpret_cast<MINMAXINFO*>(lParam);
            if (minimumWidth > 0)
                limits.ptMinTrackSize.x = minimumWidth;
            if (minimumHeight > 0)
                limits.ptMinTrackSize.y = minimumHeight;
            return true;
        }
        return false;
    }

    /// The item of the application menu whose shortcut is `key` with the modifiers held now.
    [[nodiscard]] std::optional<std::string> itemOfKey(UINT key) const {
        const auto down = [](int code) {
            return (GetKeyState(code) & 0x8000) != 0;
        };
        for (const auto& accelerator : accelerators) {
            const auto& shortcut = accelerator.shortcut;
            if (accelerator.key == key && down(VK_CONTROL) == shortcut.control && down(VK_MENU) == shortcut.alt && down(VK_SHIFT) == shortcut.shift
                && (down(VK_LWIN) || down(VK_RWIN)) == shortcut.meta)
                return accelerator.id;
        }
        return std::nullopt;
    }
    /// A key pressed in the page: true when it is a shortcut of the application menu, which then has been chosen.
    bool handleKey(UINT key) {
        const auto id = itemOfKey(key);
        if (!id)
            return false;
        const auto found = std::ranges::find(menuIds, *id);
        if (found != menuIds.end())
            choose(menuIds, menuSelected, static_cast<std::size_t>(found - menuIds.begin()));
        return true;
    }

    /// The work areas of the monitors.
    static std::vector<ScreenArea> screens() {
        std::vector<ScreenArea> areas;
        EnumDisplayMonitors(
            nullptr,
            nullptr,
            [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
                MONITORINFO info{};
                info.cbSize = sizeof(info);
                if (GetMonitorInfoW(monitor, &info)) {
                    const auto& work = info.rcWork;
                    reinterpret_cast<std::vector<ScreenArea>*>(data)->push_back({static_cast<int>(work.left),
                                                                                 static_cast<int>(work.top),
                                                                                 static_cast<int>(work.right - work.left),
                                                                                 static_cast<int>(work.bottom - work.top)});
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&areas));
        return areas;
    }

    [[nodiscard]] WindowFeatures features() override {
        return {.position        = true,
                .size            = true,
                .maximize        = true,
                .fullscreen      = true,
                .minimize        = true,
                .alwaysOnTop     = true,
                .minimumSize     = true,
                .menu            = true,
                .contextMenu     = true,
                .tray            = true,
                .globalShortcuts = true,
                .title           = true,
                .screens         = true,
                .fileDialogs     = true};
    }

    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> placement() override {
        if (!alive())
            return std::unexpected(WindowFailure::closed);
        const Scale     scale{window};
        const auto      bounds = outerRect();
        WindowPlacement result;
        result.x          = static_cast<int>(bounds.left);
        result.y          = static_cast<int>(bounds.top);
        result.width      = static_cast<int>(bounds.right - bounds.left);
        result.height     = static_cast<int>(bounds.bottom - bounds.top);
        result.maximized  = IsZoomed(window) != FALSE;
        result.fullscreen = full;
        result.minimized  = IsIconic(window) != FALSE;
        return result;
    }

    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> restorablePlacement() override {
        auto result = placement();
        if (!result || (!result->maximized && !result->minimized && !result->fullscreen))
            return result;
        const Scale     scale{window};
        WINDOWPLACEMENT state{};
        state.length = sizeof(state);
        if (full)
            state = savedWindowPlacement;
        else if (!GetWindowPlacement(window, &state))
            return std::unexpected(WindowFailure::failed);
        // rcNormalPosition is in workspace coordinates: shifted by what the taskbar takes at the left or top.
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        GetMonitorInfoW(MonitorFromRect(&state.rcNormalPosition, MONITOR_DEFAULTTONEAREST), &monitor);
        const auto& normal = state.rcNormalPosition;
        result->x          = static_cast<int>(normal.left + monitor.rcWork.left - monitor.rcMonitor.left);
        result->y          = static_cast<int>(normal.top + monitor.rcWork.top - monitor.rcMonitor.top);
        result->width      = static_cast<int>(normal.right - normal.left);
        result->height     = static_cast<int>(normal.bottom - normal.top);
        result->maximized  = result->maximized || state.showCmd == SW_SHOWMAXIMIZED || (state.flags & WPF_RESTORETOMAXIMIZED) != 0;
        result->minimized  = false;
        return result;
    }

    WindowStatus move(int x, int y) override {
        if (!alive())
            return closed();
        const Scale scale{window};
        return status(SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE));
    }
    WindowStatus resize(int width, int height) override {
        if (width <= 0 || height <= 0)
            return std::unexpected(WindowFailure::invalid);
        if (!alive())
            return closed();
        const Scale scale{window};
        return status(SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    }
    WindowStatus setMaximized(bool on) override {
        if (!alive())
            return closed();
        if (on != (IsZoomed(window) != FALSE))
            ShowWindow(window, on ? SW_MAXIMIZE : SW_RESTORE);
        return {};
    }
    WindowStatus minimize() override {
        if (!alive())
            return closed();
        ShowWindow(window, SW_MINIMIZE);
        return {};
    }
    WindowStatus setFullscreen(bool on) override {
        if (!alive())
            return closed();
        if (on == full)
            return {};
        const Scale scale{window};
        if (on) {
            savedWindowPlacement.length = sizeof(savedWindowPlacement);
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            if (!GetWindowPlacement(window, &savedWindowPlacement) || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
                return std::unexpected(WindowFailure::failed);
            full       = true;
            savedStyle = GetWindowLongPtrW(window, GWL_STYLE);
            SetMenu(window, nullptr);
            SetWindowLongPtrW(window, GWL_STYLE, savedStyle & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            const auto& area = monitor.rcMonitor;
            SetWindowPos(window, HWND_TOP, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            full = false;
            SetWindowLongPtrW(window, GWL_STYLE, savedStyle);
            if (menuBar)
                SetMenu(window, menuBar);
            SetWindowPlacement(window, &savedWindowPlacement);
            SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
        if (relayout)
            relayout();
        return {};
    }
    WindowStatus setAlwaysOnTop(bool on) override {
        if (!alive())
            return closed();
        return status(SetWindowPos(window, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
    }
    WindowStatus setMinimumSize(int width, int height) override {
        if (width < 0 || height < 0)
            return std::unexpected(WindowFailure::invalid);
        minimumWidth  = width;
        minimumHeight = height;
        return {};
    }
    /// Whether the window covers its monitor now.
    [[nodiscard]] bool fullscreen() const noexcept {
        return full;
    }
    [[nodiscard]] std::expected<std::vector<ScreenArea>, WindowFailure> screenAreas() override {
        const Scale scale{window};
        return screens();
    }
    [[nodiscard]] std::expected<std::string, WindowFailure> title() override {
        if (!alive())
            return std::unexpected(WindowFailure::closed);
        std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
        text.resize(static_cast<std::size_t>(GetWindowTextW(window, text.data(), static_cast<int>(text.size()))));
        if (text.empty())
            return std::string{};
        const auto  length = static_cast<int>(text.size());
        const auto  size   = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
        std::string result(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
        if (size > 0)
            WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), size, nullptr, nullptr);
        return result;
    }
    WindowStatus setTitle(std::string_view title) override {
        if (!validTitle(title))
            return std::unexpected(WindowFailure::invalid);
        if (!alive())
            return closed();
        return status(SetWindowTextW(window, wide(title).c_str()));
    }

    WindowStatus setMenu(const Menu& menu, Selected selected) override {
        if (!validMenu(menu))
            return std::unexpected(WindowFailure::invalid);
        if (!alive())
            return closed();
        if (menu.empty()) {
            removeMenu();
        } else {
            // The new bar is complete before the old one goes: a refusal leaves the old menu in place.
            std::vector<std::string> ids;
            std::vector<Accelerator> keys;
            const auto               bar = build(withInheritedState(menu), CreateMenu(), applicationBase, ids, &keys);
            if (!full && !SetMenu(window, bar)) {
                DestroyMenu(bar);
                return std::unexpected(WindowFailure::failed);
            }
            if (const auto old = std::exchange(menuBar, bar))
                DestroyMenu(old);  // already detached by SetMenu, or never attached while full screen
            menuIds      = std::move(ids);
            accelerators = std::move(keys);
            menuSelected = std::move(selected);
        }
        DrawMenuBar(window);
        if (relayout)
            relayout();
        return {};
    }

    WindowStatus setTray(const std::optional<Tray>& tray, Selected selected) override {
        if (!alive())
            return closed();
        if (tray && !validMenu(tray->menu))
            return std::unexpected(WindowFailure::invalid);
        if (!tray) {
            removeTray();
            return {};
        }
        // Everything the new tray needs is made before the old one is touched: a refusal leaves the old tray in place.
        HICON icon     = nullptr;
        bool  ownsIcon = false;
        if (!tray->icon.empty()) {
            icon = static_cast<HICON>(LoadImageW(nullptr, tray->icon.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
            if (!icon)
                return std::unexpected(WindowFailure::invalid);
            ownsIcon = true;
        } else
            icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION, shared: never destroyed
        std::vector<std::string> ids;
        HMENU                    menu = nullptr;
        if (!tray->menu.empty())
            menu = build(withInheritedState(tray->menu), CreatePopupMenu(), trayBase, ids, nullptr);
        auto data             = trayData();
        data.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.uCallbackMessage = trayMessage;
        data.hIcon            = icon;
        const auto tip        = wide(tray->tooltip.empty() ? tray->title : tray->tooltip);
        wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
        if (!Shell_NotifyIconW(trayShown ? NIM_MODIFY : NIM_ADD, &data)) {
            if (menu)
                DestroyMenu(menu);
            if (ownsIcon)
                DestroyIcon(icon);
            return std::unexpected(WindowFailure::failed);
        }
        if (trayMenu)
            releaseTrayMenu(trayMenu);
        if (trayIcon && ownsTrayIcon)
            DestroyIcon(trayIcon);
        trayMenu     = menu;
        trayIcon     = icon;
        ownsTrayIcon = ownsIcon;
        trayIds      = std::move(ids);
        traySelected = std::move(selected);
        trayShown    = true;
        return {};
    }

    WindowStatus setGlobalShortcuts(const std::vector<GlobalShortcut>& shortcuts, Selected selected) override {
        if (!validGlobalShortcuts(shortcuts))
            return std::unexpected(WindowFailure::invalid);
        if (!alive())
            return closed();
        unregisterHotKeys(hotKeyIds);
        auto ids = registerHotKeys(shortcuts);
        if (!ids) {
            hotKeyIds = registerHotKeys(globals).value_or(std::vector<int>{});  // the former ones, which nobody took meanwhile
            return std::unexpected(ids.error());
        }
        hotKeyIds      = std::move(*ids);
        globals        = shortcuts;
        globalSelected = std::move(selected);
        return {};
    }

    WindowStatus activate(MenuSource source, std::string_view id) override {
        if (!alive())
            return closed();
        if (source == MenuSource::global)
            return activateGlobal(id);
        if (source == MenuSource::context) {
            // Only while a context menu is shown: the call runs inside its modal loop, which EndMenu() ends.
            // A menu under another one (of another window) cannot be ended without ending that one: refused.
            if (!shownContext || shownContext != topmostContext)
                return std::unexpected(WindowFailure::invalid);
            const auto found = std::ranges::find(shownContext->ids, id);
            if (found == shownContext->ids.end())
                return std::unexpected(WindowFailure::invalid);
            const auto index = static_cast<std::size_t>(found - shownContext->ids.begin());
            const auto state = GetMenuState(shownContext->menu, contextBase + static_cast<UINT>(index), MF_BYCOMMAND);
            if (state == static_cast<UINT>(-1) || (state & MF_GRAYED) != 0)
                return {};  // a disabled item, as a click on it: the menu stays
            shownContext->chosen = index;
            EndMenu();
            return {};
        }
        const bool  fromTray = source == MenuSource::tray;
        const auto& ids      = fromTray ? trayIds : menuIds;
        const auto  menu     = fromTray ? trayMenu : menuBar;
        const auto  found    = std::ranges::find(ids, id);
        if (found == ids.end())
            return std::unexpected(WindowFailure::invalid);
        const auto command = (fromTray ? trayBase : applicationBase) + static_cast<UINT>(found - ids.begin());
        const auto state   = GetMenuState(menu, command, MF_BYCOMMAND);
        if (state != static_cast<UINT>(-1) && (state & MF_GRAYED) == 0)
            SendMessageW(window, WM_COMMAND, command, 0);
        return {};
    }

protected:
    WindowStatus popUp(const Menu& menu, int x, int y, Closed done) override {
        if (!alive())
            return closed();
        ShownContext shown;
        const auto   popup = build(withInheritedState(menu), CreatePopupMenu(), contextBase, shown.ids, nullptr);
        const Scale  scale{window};
        const auto   dpi    = static_cast<int>(GetDpiForWindow(window));
        const auto   origin = pageOrigin ? pageOrigin() : POINT{};
        POINT        at{origin.x + MulDiv(x, dpi, 96), origin.y + MulDiv(y, dpi, 96)};
        ClientToScreen(window, &at);
        SetForegroundWindow(window);
        // A menu shown from inside another one's loop replaces it as the one activate() chooses in, until it closes.
        shown.menu          = popup;
        const auto outer    = std::exchange(shownContext, &shown);
        const auto outerTop = std::exchange(topmostContext, &shown);
        const auto chosen   = trackModal(popup, at);
        shownContext        = outer;
        topmostContext      = outerTop;
        DestroyMenu(popup);
        std::optional<std::string> id;
        if (chosen >= static_cast<BOOL>(contextBase) && static_cast<std::size_t>(chosen) - contextBase < shown.ids.size())
            id = shown.ids[static_cast<std::size_t>(chosen) - contextBase];
        else if (shown.chosen)
            id = shown.ids[*shown.chosen];
        done(std::move(id));
        return {};
    }

    WindowStatus runFileDialog(const FileDialog& dialog, FilesChosen chosen) override {
        using Microsoft::WRL::ComPtr;
        if (!alive())
            return closed();
        const auto failed = [] {
            return WindowStatus{std::unexpected(WindowFailure::failed)};
        };
        const bool          save = dialog.kind == FileDialog::Kind::save;
        ComPtr<IFileDialog> shown;
        if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shown))))
            return failed();
        FILEOPENDIALOGOPTIONS flags = 0;
        if (FAILED(shown->GetOptions(&flags)))
            return failed();
        // Paths of the file system only, and the process keeps its working directory.
        flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
        if (dialog.kind == FileDialog::Kind::folder)
            flags |= FOS_PICKFOLDERS;
        if (dialog.kind == FileDialog::Kind::openMany)
            flags |= FOS_ALLOWMULTISELECT;
        if (FAILED(shown->SetOptions(flags)))
            return failed();
        if (!dialog.title.empty() && FAILED(shown->SetTitle(wide(dialog.title).c_str())))
            return failed();
        if (!dialog.filters.empty()) {
            std::vector<std::wstring> names, patterns;
            for (const auto& filter : dialog.filters) {
                std::wstring pattern;
                for (const auto& extension : filter.extensions)
                    pattern += (pattern.empty() ? L"*." : L";*.") + wide(extension);
                names.push_back(wide(filter.name));
                patterns.push_back(std::move(pattern));
            }
            std::vector<COMDLG_FILTERSPEC> kinds;
            for (std::size_t at = 0; at < names.size(); ++at)
                kinds.push_back({names[at].c_str(), patterns[at].c_str()});
            if (FAILED(shown->SetFileTypes(static_cast<UINT>(kinds.size()), kinds.data())) || FAILED(shown->SetFileTypeIndex(1)))
                return failed();
            // The extension of the kind selected is added to a name typed without one.
            if (save)
                static_cast<void>(shown->SetDefaultExtension(wide(dialog.filters.front().extensions.front()).c_str()));
        }
        if (!dialog.directory.empty()) {
            // A folder that cannot be shown leaves the system's choice.
            ComPtr<IShellItem> folder;
            if (SUCCEEDED(SHCreateItemFromParsingName(dialog.directory.c_str(), nullptr, IID_PPV_ARGS(&folder))))
                static_cast<void>(shown->SetFolder(folder.Get()));
        }
        if (!dialog.suggestedName.empty() && FAILED(shown->SetFileName(wide(dialog.suggestedName).c_str())))
            return failed();
        // The dialog runs a modal loop, as a menu does: the interface thread's work runs from a timer meanwhile. Nothing of
        // this control is read after the loop, during which its window may have been closed.
        const auto pump  = modalPump;
        const auto owner = window;
        const auto outer = std::exchange(activePump, &pump);
        const auto timer = SetTimer(nullptr, 0, 25, onModalTimer);
        ++modalDepth;
        const auto result = shown->Show(owner);
        --modalDepth;
        if (timer)
            KillTimer(nullptr, timer);
        activePump = outer;
        std::vector<std::filesystem::path> paths;
        const auto                         add = [&](IShellItem* item) {
            PWSTR path = nullptr;
            if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                try {
                    paths.emplace_back(path);
                } catch (...) {
                    CoTaskMemFree(path);
                    throw;
                }
                CoTaskMemFree(path);
            }
        };
        // Anything but a confirmed choice (a dismissal is ERROR_CANCELLED) answers that nothing was chosen.
        if (SUCCEEDED(result)) {
            ComPtr<IFileOpenDialog> open;
            ComPtr<IShellItemArray> items;
            DWORD                   count = 0;
            if (!save && SUCCEEDED(shown.As(&open)) && SUCCEEDED(open->GetResults(&items)) && SUCCEEDED(items->GetCount(&count))) {
                for (DWORD at = 0; at < count; ++at) {
                    ComPtr<IShellItem> item;
                    if (SUCCEEDED(items->GetItemAt(at, &item)))
                        add(item.Get());
                }
            } else {
                ComPtr<IShellItem> item;
                if (SUCCEEDED(shown->GetResult(&item)))
                    add(item.Get());
            }
        }
        chosen(std::move(paths));
        return {};
    }
};

}  // namespace webfront::frontend::detail::win32
#endif
