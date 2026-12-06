// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of an NSWindow through the Objective-C runtime: placement, state, menus and status item.
// Thread: ui-loop | Alloc: unrestricted
// LLM: used by WKWebView.hpp; main thread only, release() before the window is released

#pragma once

#include "WindowControl.hpp"

#if defined(__APPLE__)

    #include <algorithm>
    #include <cmath>
    #include <cstdlib>
    #include <string>
    #include <utility>
    #include <vector>

    #include <CoreFoundation/CoreFoundation.h>
    #include <CoreGraphics/CGGeometry.h>
    #include <objc/message.h>
    #include <objc/runtime.h>

namespace webfront::frontend::detail::cocoawindow {

/// How many menu tracking loops run on the main thread: a secondary window is not destroyed under one (its control is in use).
inline int modalDepth = 0;

template <typename Result = id, typename... Args>
Result msg(id object, const char* selector, Args... args) {
    return reinterpret_cast<Result (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}

/// A CGRect result: Intel returns a structure of this size through objc_msgSend_stret.
inline CGRect rectOf(id object, const char* selector) {
    #if defined(__x86_64__)
    CGRect result{};
    reinterpret_cast<void (*)(CGRect*, id, SEL)>(objc_msgSend_stret)(&result, object, sel_registerName(selector));
    return result;
    #else
    return msg<CGRect>(object, selector);
    #endif
}

inline id classNamed(const char* name) {
    return reinterpret_cast<id>(objc_getClass(name));
}

/// A retained NSString.
inline id string(std::string_view value) {
    return msg(msg(classNamed("NSString"), "alloc"), "initWithBytes:length:encoding:", value.data(), value.size(), 4UL);
}

struct Owned {
    id value;
    explicit Owned(id owned) : value(owned) { }
    Owned(const Owned&)            = delete;
    Owned& operator=(const Owned&) = delete;
    ~Owned() {
        msg<void>(value, "release");
    }
};

/// The key equivalent of a parsed shortcut, in UTF-8.
inline std::string keyEquivalent(const Shortcut& shortcut) {
    const auto& key = shortcut.key;
    if (key == "enter")
        return "\r";
    if (key == "escape")
        return "\x1b";
    if (key == "delete")
        return "\x08";
    if (key == "tab")
        return "\t";
    if (key == "space")
        return " ";
    if (key == "plus")
        return "+";
    // The function keys of AppKit (NSUpArrowFunctionKey 0xF700 and on), as three bytes of UTF-8.
    unsigned code = 0;
    if (key == "up")
        code = 0xF700;
    else if (key == "down")
        code = 0xF701;
    else if (key == "left")
        code = 0xF702;
    else if (key == "right")
        code = 0xF703;
    else if (key.size() > 1 && key[0] == 'f')
        code = 0xF704u + static_cast<unsigned>(std::atoi(key.c_str() + 1) - 1);
    if (code == 0)
        return key;
    return {static_cast<char>(0xE0 | (code >> 12)), static_cast<char>(0x80 | ((code >> 6) & 0x3F)), static_cast<char>(0x80 | (code & 0x3F))};
}

class CocoaWindowControl : public WindowControl {
    static constexpr long applicationBase = 1000;
    static constexpr long trayBase        = 2000;
    static constexpr long contextBase     = 3000;

    id window;
    id view;
    id target;  // the session's delegate, which answers webfrontMenu:

    std::vector<std::string>   menuIds, trayIds, contextIds;
    std::vector<id>            menuItems;  // the entries added to the main menu, retained
    std::vector<id>            menuLeaves, trayLeaves, contextLeaves;
    Selected                   menuSelected, traySelected;
    std::optional<std::string> contextChoice;
    // The context menu being shown: its tracking loop still runs the main queue, so activate("context", id) chooses in it.
    id              shownContext = nullptr;
    id              statusItem   = nullptr;
    WindowPlacement normal{};  // the geometry when neither zoomed, full screen nor miniaturized

    static WindowStatus closed() {
        return std::unexpected(WindowFailure::closed);
    }
    static id application() {
        return msg(classNamed("NSApplication"), "sharedApplication");
    }
    /// The height of the primary screen: AppKit counts from its bottom left corner.
    static CGFloat primaryHeight() {
        const auto screens = msg(classNamed("NSScreen"), "screens");
        return msg<unsigned long>(screens, "count") ? rectOf(msg(screens, "objectAtIndex:", 0UL), "frame").size.height : 0;
    }
    static CGRect flipped(CGRect rect) {
        rect.origin.y = primaryHeight() - rect.origin.y - rect.size.height;
        return rect;
    }

    [[nodiscard]] bool isFullscreen() const {
        return (msg<unsigned long>(window, "styleMask") & (1UL << 14)) != 0;
    }
    [[nodiscard]] bool isZoomed() const {
        return !isFullscreen() && msg<BOOL>(window, "isZoomed");
    }
    [[nodiscard]] WindowPlacement current() const {
        const auto      frame = flipped(rectOf(window, "frame"));
        WindowPlacement result;
        result.x          = static_cast<int>(std::lround(frame.origin.x));
        result.y          = static_cast<int>(std::lround(frame.origin.y));
        result.width      = static_cast<int>(std::lround(frame.size.width));
        result.height     = static_cast<int>(std::lround(frame.size.height));
        result.fullscreen = isFullscreen();
        result.maximized  = isZoomed();
        result.minimized  = msg<BOOL>(window, "isMiniaturized");
        return result;
    }

    /// Fills an NSMenu; the tag of a leaf is `base` plus its position among the leaves.
    void build(id nativeMenu, const Menu& menu, long base, std::vector<std::string>& ids, std::vector<id>* leaves) {
        msg<void>(nativeMenu, "setAutoenablesItems:", static_cast<BOOL>(false));
        for (const auto& item : menu) {
            if (item.separator) {
                msg<void>(nativeMenu, "addItem:", msg(classNamed("NSMenuItem"), "separatorItem"));
                continue;
            }
            const Owned label(string(item.label));
            const auto  shortcut = parseShortcut(item.shortcut);
            const Owned key(string(shortcut ? keyEquivalent(*shortcut) : std::string{}));
            const bool  leaf = item.items.empty();
            const Owned entry(msg(msg(classNamed("NSMenuItem"), "alloc"),
                                  "initWithTitle:action:keyEquivalent:",
                                  label.value,
                                  leaf ? sel_registerName("webfrontMenu:") : static_cast<SEL>(nullptr),
                                  key.value));
            msg<void>(entry.value, "setEnabled:", static_cast<BOOL>(item.enabled));
            if (leaf) {
                if (shortcut) {
                    const auto mask = (shortcut->shift ? 1UL << 17 : 0) | (shortcut->control ? 1UL << 18 : 0) | (shortcut->alt ? 1UL << 19 : 0)
                                      | (shortcut->meta ? 1UL << 20 : 0);
                    msg<void>(entry.value, "setKeyEquivalentModifierMask:", static_cast<unsigned long>(mask));
                }
                msg<void>(entry.value, "setTarget:", target);
                msg<void>(entry.value, "setTag:", base + static_cast<long>(ids.size()));
                msg<void>(entry.value, "setState:", item.checked ? 1L : 0L);
                ids.push_back(item.id);
                if (leaves)
                    leaves->push_back(entry.value);  // owned by its menu
            } else {
                const Owned submenu(msg(msg(classNamed("NSMenu"), "alloc"), "initWithTitle:", label.value));
                build(submenu.value, item.items, base, ids, leaves);
                msg<void>(entry.value, "setSubmenu:", submenu.value);
            }
            msg<void>(nativeMenu, "addItem:", entry.value);
        }
    }

    void removeMenu() {
        const auto main = msg(application(), "mainMenu");
        for (const auto item : menuItems) {
            if (main && msg<long>(main, "indexOfItem:", item) >= 0)
                msg<void>(main, "removeItem:", item);
            msg<void>(item, "release");
        }
        menuItems.clear();
        menuLeaves.clear();
        menuIds.clear();
        menuSelected = {};
    }
    void removeTray() {
        if (statusItem) {
            msg<void>(msg(classNamed("NSStatusBar"), "systemStatusBar"), "removeStatusItem:", statusItem);
            msg<void>(statusItem, "release");
            statusItem = nullptr;
        }
        trayLeaves.clear();
        trayIds.clear();
        traySelected = {};
    }

    static void choose(const std::vector<std::string>& ids, const Selected& selected, long index) noexcept {
        if (index < 0 || static_cast<std::size_t>(index) >= ids.size() || !selected)
            return;
        try {
            // Copies: the handler may replace the menu it comes from.
            const auto id      = ids[static_cast<std::size_t>(index)];
            const auto handler = selected;
            handler(id);
        } catch (...) {
            try {
                log::error("WKWebView: a menu handler failed");
            } catch (...) { }
        }
    }

    static void onModalTimer(CFRunLoopTimerRef, void* pump) {
        if (const auto& work = *static_cast<const std::function<void()>*>(pump))
            work();
    }

public:
    /// What the interface thread runs while a menu is open (WKWebView: the executor's queue).
    std::function<void()> modalPump;

    CocoaWindowControl(id nsWindow, id webView, id menuTarget) : window(nsWindow), view(webView), target(menuTarget) {
        normal = current();
    }
    ~CocoaWindowControl() override {
        release();
    }

    /// Removes the menus and the status item; the control then answers `closed`.
    void release() noexcept {
        if (!window)
            return;
        try {
            removeTray();
            removeMenu();
        } catch (...) { }
        window = nullptr;
    }

    /// The action of every menu item, sent to the session's delegate.
    void menuChosen(id sender) noexcept {
        const auto tag = msg<long>(sender, "tag");
        if (tag >= contextBase) {
            const auto index = static_cast<std::size_t>(tag - contextBase);
            if (index < contextIds.size())
                contextChoice = contextIds[index];
        } else if (tag >= trayBase)
            choose(trayIds, traySelected, tag - trayBase);
        else
            choose(menuIds, menuSelected, tag - applicationBase);
    }

    /// Called by the delegate after the window moved or was resized.
    void frameChanged() noexcept {
        if (!window)
            return;
        const auto now = current();
        if (!now.maximized && !now.fullscreen && !now.minimized)
            normal = now;
    }

    /// Frameless: the content covers the title bar, whose buttons are hidden. The window stays able to take the keyboard.
    void removeTitleBar() {
        msg<void>(window, "setStyleMask:", msg<unsigned long>(window, "styleMask") | (1UL << 15));  // full size content view
        msg<void>(window, "setTitlebarAppearsTransparent:", static_cast<BOOL>(true));
        msg<void>(window, "setTitleVisibility:", 1L);
        for (unsigned long button = 0; button < 3; ++button)  // close, miniaturize, zoom
            msg<void>(msg(window, "standardWindowButton:", button), "setHidden:", static_cast<BOOL>(true));
    }

    static std::vector<ScreenArea> screens() {
        std::vector<ScreenArea> areas;
        const auto              all = msg(classNamed("NSScreen"), "screens");
        for (unsigned long i = 0; i < msg<unsigned long>(all, "count"); ++i) {
            const auto area = flipped(rectOf(msg(all, "objectAtIndex:", i), "visibleFrame"));
            areas.push_back(
                {static_cast<int>(area.origin.x), static_cast<int>(area.origin.y), static_cast<int>(area.size.width), static_cast<int>(area.size.height)});
        }
        return areas;
    }

    [[nodiscard]] WindowFeatures features() override {
        return {.position    = true,
                .size        = true,
                .maximize    = true,
                .fullscreen  = true,
                .minimize    = true,
                .alwaysOnTop = true,
                .minimumSize = true,
                .menu        = true,
                .contextMenu = true,
                .tray        = true};
    }
    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> placement() override {
        if (!window)
            return std::unexpected(WindowFailure::closed);
        return current();
    }
    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> restorablePlacement() override {
        auto result = placement();
        if (result && (result->maximized || result->fullscreen || result->minimized)) {
            result->x         = normal.x;
            result->y         = normal.y;
            result->width     = normal.width;
            result->height    = normal.height;
            result->minimized = false;
        }
        return result;
    }

    WindowStatus move(int x, int y) override {
        if (!window)
            return closed();
        const auto    height = rectOf(window, "frame").size.height;
        const CGPoint origin{static_cast<CGFloat>(x), primaryHeight() - static_cast<CGFloat>(y) - height};
        msg<void>(window, "setFrameOrigin:", origin);
        frameChanged();
        return {};
    }
    WindowStatus resize(int width, int height) override {
        if (width <= 0 || height <= 0)
            return std::unexpected(WindowFailure::invalid);
        if (!window)
            return closed();
        auto frame      = rectOf(window, "frame");
        frame.origin.y += frame.size.height - static_cast<CGFloat>(height);  // the top left corner stays
        frame.size      = {static_cast<CGFloat>(width), static_cast<CGFloat>(height)};
        msg<void>(window, "setFrame:display:", frame, static_cast<BOOL>(true));
        frameChanged();
        return {};
    }
    WindowStatus setMaximized(bool on) override {
        if (!window)
            return closed();
        if (on != isZoomed())
            msg<void>(window, "zoom:", static_cast<id>(nullptr));
        return {};
    }
    WindowStatus setFullscreen(bool on) override {
        if (!window)
            return closed();
        msg<void>(window, "setCollectionBehavior:", msg<unsigned long>(window, "collectionBehavior") | (1UL << 7));  // full screen primary
        if (on != isFullscreen())
            msg<void>(window, "toggleFullScreen:", static_cast<id>(nullptr));
        return {};
    }
    WindowStatus minimize() override {
        if (!window)
            return closed();
        msg<void>(window, "miniaturize:", static_cast<id>(nullptr));
        return {};
    }
    WindowStatus setAlwaysOnTop(bool on) override {
        if (!window)
            return closed();
        msg<void>(window, "setLevel:", on ? 3L : 0L);  // NSFloatingWindowLevel, NSNormalWindowLevel
        return {};
    }
    WindowStatus setMinimumSize(int width, int height) override {
        if (width < 0 || height < 0)
            return std::unexpected(WindowFailure::invalid);
        if (!window)
            return closed();
        msg<void>(window, "setMinSize:", CGSize{static_cast<CGFloat>(width), static_cast<CGFloat>(height)});
        return {};
    }

    WindowStatus setMenu(const Menu& menu, Selected selected) override {
        if (!validMenu(menu))
            return std::unexpected(WindowFailure::invalid);
        if (!window)
            return closed();
        // What can be refused is checked before the old menu is taken away.
        const auto main = msg(application(), "mainMenu");
        if (!menu.empty() && !main)
            return std::unexpected(WindowFailure::failed);
        removeMenu();
        if (menu.empty())
            return {};
        menuSelected = std::move(selected);
        // Built into a menu of its own, then moved after the Application and Edit menus of the frontend.
        const Owned built(msg(classNamed("NSMenu"), "new"));
        build(built.value, withInheritedState(menu), applicationBase, menuIds, &menuLeaves);
        while (msg<long>(built.value, "numberOfItems") > 0) {
            const auto item = msg(msg(built.value, "itemAtIndex:", 0L), "retain");
            msg<void>(built.value, "removeItemAtIndex:", 0L);
            msg<void>(main, "addItem:", item);
            menuItems.push_back(item);
        }
        return {};
    }

    WindowStatus setTray(const std::optional<Tray>& tray, Selected selected) override {
        if (!window)
            return closed();
        if (tray && !validMenu(tray->menu))
            return std::unexpected(WindowFailure::invalid);
        if (!tray) {
            removeTray();
            return {};
        }
        // The icon is read before the old tray is taken away: an unreadable one leaves it in place.
        id image = nullptr;
        if (!tray->icon.empty()) {
            const Owned path(string(tray->icon.string()));
            image = msg(msg(classNamed("NSImage"), "alloc"), "initWithContentsOfFile:", path.value);
            if (!image)
                return std::unexpected(WindowFailure::invalid);
            msg<void>(image, "setSize:", CGSize{18, 18});
        }
        removeTray();
        statusItem         = msg(msg(msg(classNamed("NSStatusBar"), "systemStatusBar"), "statusItemWithLength:", static_cast<CGFloat>(-1)), "retain");
        const auto  button = msg(statusItem, "button");
        const Owned title(string(tray->title.empty() && !image ? std::string("\xE2\x97\x8F") : tray->title));
        const Owned tooltip(string(tray->tooltip));
        msg<void>(button, "setTitle:", title.value);
        msg<void>(button, "setToolTip:", tooltip.value);
        if (image) {
            msg<void>(button, "setImage:", image);
            msg<void>(image, "release");
        }
        if (!tray->menu.empty()) {
            const Owned nativeMenu(msg(classNamed("NSMenu"), "new"));
            build(nativeMenu.value, withInheritedState(tray->menu), trayBase, trayIds, &trayLeaves);
            msg<void>(statusItem, "setMenu:", nativeMenu.value);
        }
        traySelected = std::move(selected);
        return {};
    }

    WindowStatus activate(MenuSource source, std::string_view item) override {
        if (!window)
            return closed();
        if (source == MenuSource::context) {
            // Only while a context menu is shown: the call runs inside its tracking loop, which cancelTracking ends.
            const auto found = std::ranges::find(contextIds, item);
            if (!shownContext || found == contextIds.end())
                return std::unexpected(WindowFailure::invalid);
            const auto entry = contextLeaves[static_cast<std::size_t>(found - contextIds.begin())];
            if (!msg<BOOL>(entry, "isEnabled"))
                return {};  // a disabled item, as a click on it: the menu stays
            contextChoice = *found;
            msg<void>(shownContext, "cancelTracking");
            return {};
        }
        const bool  fromTray = source == MenuSource::tray;
        const auto& ids      = fromTray ? trayIds : menuIds;
        const auto& leaves   = fromTray ? trayLeaves : menuLeaves;
        const auto  found    = std::ranges::find(ids, item);
        if (found == ids.end())
            return std::unexpected(WindowFailure::invalid);
        const auto entry = leaves[static_cast<std::size_t>(found - ids.begin())];
        const auto menu  = msg(entry, "menu");
        // A top level item was moved to the main menu: its menu is that one.
        if (menu)
            msg<void>(menu, "performActionForItemAtIndex:", msg<long>(menu, "indexOfItem:", entry));
        return {};
    }

protected:
    WindowStatus popUp(const Menu& menu, int x, int y, Closed done) override {
        if (!window)
            return closed();
        // A menu shown from inside another one's tracking loop replaces it until it closes; the outer one is then the
        // menu activate() chooses in again.
        auto        outerIds    = std::exchange(contextIds, {});
        auto        outerLeaves = std::exchange(contextLeaves, {});
        auto        outerChoice = std::exchange(contextChoice, std::nullopt);
        const auto  outerShown  = shownContext;
        const Owned nativeMenu(msg(classNamed("NSMenu"), "new"));
        build(nativeMenu.value, withInheritedState(menu), contextBase, contextIds, &contextLeaves);
        // WKWebView is flipped: its coordinates are those of the page.
        const CGPoint at{static_cast<CGFloat>(x), static_cast<CGFloat>(y)};
        shownContext = nativeMenu.value;
        // The menu's tracking loop does not run the blocks that wake the interface thread: a timer of the common modes runs
        // its work instead while the menu is open (activate("context", id) among it).
        CFRunLoopTimerContext pumpContext{0, &modalPump, nullptr, nullptr, nullptr};
        const auto            pump = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 0.025, 0.025, 0, 0, onModalTimer, &pumpContext);
        if (pump)
            CFRunLoopAddTimer(CFRunLoopGetCurrent(), pump, kCFRunLoopCommonModes);
        ++modalDepth;
        msg<BOOL>(nativeMenu.value, "popUpMenuPositioningItem:atLocation:inView:", static_cast<id>(nullptr), at, view);
        --modalDepth;
        if (pump) {
            CFRunLoopTimerInvalidate(pump);
            CFRelease(pump);
        }
        auto chosen   = std::exchange(contextChoice, std::move(outerChoice));
        contextIds    = std::move(outerIds);
        contextLeaves = std::move(outerLeaves);
        shownContext  = outerShown;
        done(std::move(chosen));
        return {};
    }
};

}  // namespace webfront::frontend::detail::cocoawindow
#endif
