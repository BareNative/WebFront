// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of an NSWindow through the Objective-C runtime: placement, state, menus and status item.
// Thread: ui-loop | Alloc: unrestricted
// LLM: used by WKWebView.hpp; main thread only, release() before the window is released

#pragma once

#include "../Platform.hpp"
#include "WindowControl.hpp"

#if WEBFRONT_TARGET_MACOS

    #include <algorithm>
    #include <cctype>
    #include <cmath>
    #include <cstdint>
    #include <cstdlib>
    #include <filesystem>
    #include <memory>
    #include <string>
    #include <string_view>
    #include <utility>
    #include <vector>

    #include <CoreFoundation/CoreFoundation.h>
    #include <CoreGraphics/CGGeometry.h>
    #include <dlfcn.h>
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

/// The window class of a discreet window (`ViewOptions::discreet`): it answers that it has the keyboard while it is on screen.
/// The application is never activated, so AppKit gives it none, and WebKit reads the focus of a page from these answers.
inline Class discreetWindowClass() {
    static const Class created = [] {
        constexpr auto name = "WebFrontDiscreetWindow";
        if (auto existing = objc_lookUpClass(name))
            return existing;  // registered by another image of this process
        auto cls = objc_allocateClassPair(objc_getClass("NSWindow"), name, 0);
        if (!cls)
            return objc_lookUpClass(name);
        const auto onScreen = +[](id self, SEL) -> BOOL {
            return msg<BOOL>(self, "isVisible");
        };
        for (const char* question : {"isKeyWindow", "isMainWindow"})
            class_addMethod(cls, sel_registerName(question), reinterpret_cast<IMP>(onScreen), "B@:");
        objc_registerClassPair(cls);
        return cls;
    }();
    return created;
}

/// Leaves a window or a panel on screen for the engine and out of the way of the person at the machine: nobody sees one per cent
/// of opacity, but the display still takes the frames of the window, which it does not at zero (a Metal layer is then never
/// presented). Called before a panel opens, so that it never shows.
inline void makeDiscreet(id window) {
    msg<void>(window, "setAlphaValue:", static_cast<CGFloat>(0.01));
    msg<void>(window, "setIgnoresMouseEvents:", static_cast<BOOL>(true));
    msg<void>(window, "setHasShadow:", static_cast<BOOL>(false));
}

/// Keeps a discreet window above the windows of the person at the machine and on every Space, full-screen ones included: covered
/// by them, it would no longer be drawn. A floating window is not above them all: a video played in full screen may be a window at the
/// level of the pop-up menus (101). Not for a panel, which follows its window.
inline void keepUncovered(id window) {
    msg<void>(window, "setLevel:", 1000L);                                 // NSScreenSaverWindowLevel
    msg<void>(window, "setCollectionBehavior:", (1UL << 0) | (1UL << 8));  // can join all Spaces, full screen auxiliary
}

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

/// The hot keys of Carbon (HIToolbox), the only system interface for a shortcut delivered whichever program has the keyboard,
/// loaded at run time: none of its headers is included.
struct Carbon {
    using OSStatus = std::int32_t;
    struct EventTypeSpec {
        std::uint32_t eventClass;
        std::uint32_t eventKind;
    };
    struct EventHotKeyID {
        std::uint32_t signature;
        std::uint32_t id;
    };
    using Handler = OSStatus (*)(void*, void*, void*);

    void* library = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY | RTLD_LOCAL);
    template <typename Function>
    Function symbol(const char* name) const {
        return library ? reinterpret_cast<Function>(dlsym(library, name)) : nullptr;
    }
    void* (*applicationTarget)() = symbol<decltype(applicationTarget)>("GetApplicationEventTarget");
    OSStatus (*installHandler)(void*, Handler, unsigned long, const EventTypeSpec*, void*, void**) = symbol<decltype(installHandler)>("InstallEventHandler");
    OSStatus (*removeHandler)(void*)                                                               = symbol<decltype(removeHandler)>("RemoveEventHandler");
    OSStatus (*registerHotKey)(std::uint32_t, std::uint32_t, EventHotKeyID, void*, std::uint32_t, void**) =
        symbol<decltype(registerHotKey)>("RegisterEventHotKey");
    OSStatus (*unregisterHotKey)(void*) = symbol<decltype(unregisterHotKey)>("UnregisterEventHotKey");
    OSStatus (*parameter)(void*, std::uint32_t, std::uint32_t, std::uint32_t*, unsigned long, unsigned long*, void*) =
        symbol<decltype(parameter)>("GetEventParameter");

    static constexpr std::uint32_t code(const char (&text)[5]) {
        return (static_cast<std::uint32_t>(text[0]) << 24) | (static_cast<std::uint32_t>(text[1]) << 16) | (static_cast<std::uint32_t>(text[2]) << 8)
               | static_cast<std::uint32_t>(text[3]);
    }
    // The keyboard layout in use, to find the key that types a character (HIToolbox, CoreFoundation).
    void* (*currentLayout)()                      = symbol<decltype(currentLayout)>("TISCopyCurrentKeyboardLayoutInputSource");
    void* (*sourceProperty)(void*, const void*)   = symbol<decltype(sourceProperty)>("TISGetInputSourceProperty");
    const void* const* layoutDataKey              = symbol<const void* const*>("kTISPropertyUnicodeKeyLayoutData");
    const std::uint8_t* (*dataBytes)(const void*) = symbol<decltype(dataBytes)>("CFDataGetBytePtr");
    void (*release)(const void*)                  = symbol<decltype(release)>("CFRelease");
    std::uint8_t (*keyboardType)()                = symbol<decltype(keyboardType)>("LMGetKbdType");
    OSStatus (*translate)(const void*,
                          std::uint16_t,
                          std::uint16_t,
                          std::uint32_t,
                          std::uint32_t,
                          std::uint32_t,
                          std::uint32_t*,
                          unsigned long,
                          unsigned long*,
                          std::uint16_t*)         = symbol<decltype(translate)>("UCKeyTranslate");

    [[nodiscard]] bool loaded() const {
        return applicationTarget && installHandler && removeHandler && registerHotKey && unregisterHotKey && parameter;
    }
    /// A key and the modifiers (Carbon's shiftKey, optionKey) that type a character in the current layout.
    struct Typing {
        int           key       = -1;
        std::uint32_t modifiers = 0;
    };
    /// How character is typed in the current layout: without modifiers if it can be, else with Shift, Option or both; a key
    /// of -1 when it cannot be typed.
    [[nodiscard]] Typing keyTyping(char character) const {
        if (!currentLayout || !sourceProperty || !layoutDataKey || !*layoutDataKey || !dataBytes || !release || !keyboardType || !translate)
            return {};
        const auto source = currentLayout();
        if (!source)
            return {};
        Typing     found;
        const auto data = sourceProperty(source, *layoutDataKey);
        if (const auto* layout = data ? dataBytes(data) : nullptr) {
            for (const std::uint32_t modifiers : {0u, 0x200u /*shiftKey*/, 0x800u /*optionKey*/, 0xA00u})
                for (std::uint16_t key = 0; key < 128 && found.key < 0; ++key) {
                    std::uint32_t dead   = 0;
                    unsigned long length = 0;
                    std::uint16_t typed[4]{};
                    // kUCKeyActionDisplay, the modifiers as UCKeyTranslate takes them, kUCKeyTranslateNoDeadKeysMask
                    if (translate(layout, key, 3, (modifiers >> 8) & 0xFF, keyboardType(), 1, &dead, 4, &length, typed) == 0 && length == 1 && typed[0] < 128
                        && (modifiers == 0 ? std::tolower(typed[0]) : typed[0]) == static_cast<unsigned char>(character))
                        found = {key, modifiers};
                }
        }
        release(source);
        return found;
    }
    static Carbon& instance() {
        static Carbon api;
        return api;
    }
};

/// The virtual key code of a key of parseShortcut() and the modifiers its character needs, a code of -1 when there is none:
/// the key that types it in the current layout, else its place on a US keyboard (and always for the keys that type no
/// character).
inline Carbon::Typing virtualKeyCode(const std::string& key) {
    if (key.size() == 1 || key == "plus")
        if (const auto typed = Carbon::instance().keyTyping(key == "plus" ? '+' : key[0]); typed.key >= 0)
            return typed;
    static constexpr std::pair<std::string_view, int> codes[] = {
        {     "a", 0x00},
        {     "s", 0x01},
        {     "d", 0x02},
        {     "f", 0x03},
        {     "h", 0x04},
        {     "g", 0x05},
        {     "z", 0x06},
        {     "x", 0x07},
        {     "c", 0x08},
        {     "v", 0x09},
        {     "b", 0x0B},
        {     "q", 0x0C},
        {     "w", 0x0D},
        {     "e", 0x0E},
        {     "r", 0x0F},
        {     "y", 0x10},
        {     "t", 0x11},
        {     "1", 0x12},
        {     "2", 0x13},
        {     "3", 0x14},
        {     "4", 0x15},
        {     "6", 0x16},
        {     "5", 0x17},
        {     "=", 0x18},
        {     "9", 0x19},
        {     "7", 0x1A},
        {     "-", 0x1B},
        {     "8", 0x1C},
        {     "0", 0x1D},
        {     "]", 0x1E},
        {     "o", 0x1F},
        {     "u", 0x20},
        {     "[", 0x21},
        {     "i", 0x22},
        {     "p", 0x23},
        {     "l", 0x25},
        {     "j", 0x26},
        {     "'", 0x27},
        {     "k", 0x28},
        {     ";", 0x29},
        {    "\\", 0x2A},
        {     ",", 0x2B},
        {     "/", 0x2C},
        {     "n", 0x2D},
        {     "m", 0x2E},
        {     ".", 0x2F},
        {     "`", 0x32},
        { "enter", 0x24},
        {   "tab", 0x30},
        { "space", 0x31},
        {"escape", 0x35},
        {"delete", 0x75},
        {  "plus", 0x18},
        {  "left", 0x7B},
        { "right", 0x7C},
        {  "down", 0x7D},
        {    "up", 0x7E},
        {    "f1", 0x7A},
        {    "f2", 0x78},
        {    "f3", 0x63},
        {    "f4", 0x76},
        {    "f5", 0x60},
        {    "f6", 0x61},
        {    "f7", 0x62},
        {    "f8", 0x64},
        {    "f9", 0x65},
        {   "f10", 0x6D},
        {   "f11", 0x67},
        {   "f12", 0x6F},
    };
    for (const auto& [name, code] : codes)
        if (key == name)
            return {code, key == "plus" ? 0x200u : 0u};
    return {};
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

    // A file dialog shown as a sheet of the window. Its panel answers later, on the main thread, perhaps after the control
    // is gone: the block that receives the answer holds this state and the list, not the control.
    struct FileSheet {
        id          panel = nullptr;  // retained until its answer
        FilesChosen chosen;
        bool        save     = false;
        bool        answered = false;

        /// Answers once; what the handler throws stays there (AppKit calls this).
        void answer(std::vector<std::filesystem::path> paths) noexcept {
            if (std::exchange(answered, true))
                return;
            try {
                const auto handler = std::move(chosen);
                handler(std::move(paths));
            } catch (...) { }
        }
    };
    using FileSheets                       = std::vector<std::shared_ptr<FileSheet>>;
    std::shared_ptr<FileSheets> fileSheets = std::make_shared<FileSheets>();

    /// The types of these extensions as the panel takes them: UTType objects where the system has them (macOS 11).
    static void allowExtensions(id panel, const std::vector<FileFilter>& filters) {
        static const bool loaded    = dlopen("/System/Library/Frameworks/UniformTypeIdentifiers.framework/UniformTypeIdentifiers", RTLD_LAZY | RTLD_GLOBAL)
                                      != nullptr;
        const auto        typeClass = loaded ? classNamed("UTType") : nullptr;
        const bool        byType    = typeClass && msg<BOOL>(panel, "respondsToSelector:", sel_registerName("setAllowedContentTypes:"));
        const auto        allowed   = msg(classNamed("NSMutableArray"), "array");
        for (const auto& filter : filters)
            for (const auto& extension : filter.extensions) {
                const Owned text(string(extension));
                // An extension the system knows no type for gets a type made for it, which still matches the files that bear it.
                const auto entry = byType ? msg(typeClass, "typeWithFilenameExtension:", text.value) : text.value;
                if (entry)
                    msg<void>(allowed, "addObject:", entry);
            }
        if (msg<unsigned long>(allowed, "count") == 0)
            return;
        if (byType)
            msg<void>(panel, "setAllowedContentTypes:", allowed);
        else if (msg<BOOL>(panel, "respondsToSelector:", sel_registerName("setAllowedFileTypes:")))
            msg<void>(panel, "setAllowedFileTypes:", allowed);
    }
    /// The paths a panel answered with.
    static std::vector<std::filesystem::path> chosenPaths(id panel, bool save) {
        std::vector<std::filesystem::path> paths;
        const auto                         add = [&](id url) {
            const auto* path = url ? msg<const char*>(msg(url, "path"), "UTF8String") : nullptr;
            if (path && *path)
                paths.emplace_back(path);
        };
        if (save) {
            add(msg(panel, "URL"));
            return paths;
        }
        const auto urls = msg(panel, "URLs");
        for (unsigned long at = 0, count = msg<unsigned long>(urls, "count"); at < count; ++at)
            add(msg(urls, "objectAtIndex:", at));
        return paths;
    }
    /// Dismisses the file dialogs still shown: each answers that nothing was chosen.
    void dismissFileSheets() noexcept {
        const auto shown = *fileSheets;  // a copy: an answer takes its sheet out of the list
        for (const auto& sheet : shown) {
            sheet->answer({});
            try {
                msg<void>(sheet->panel, "cancel:", static_cast<id>(nullptr));
            } catch (...) { }
        }
    }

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

    // The hot keys of the global shortcuts, in their order, and the handler that receives them while there are some.
    std::vector<void*> hotKeys;
    // Their identifiers, unique in the application: every window's handler sees every hot key, and leaves the others'.
    std::vector<std::uint32_t>     hotKeyIds;
    static inline std::uint32_t    nextHotKeyId    = 1;  // main thread only
    void*                          hotKeyHandler   = nullptr;
    static constexpr std::uint32_t hotKeySignature = Carbon::code("WFgs");

    static Carbon::OSStatus onHotKey(void*, void* event, void* data) noexcept {
        auto&                      carbon = Carbon::instance();
        Carbon::EventHotKeyID      key{};
        constexpr Carbon::OSStatus notHandled = -9874;  // eventNotHandledErr: the next handler gets the event
        if (carbon.parameter(event, Carbon::code("----"), Carbon::code("hkid"), nullptr, sizeof(key), nullptr, &key) != 0 || key.signature != hotKeySignature)
            return notHandled;
        auto&      self  = *static_cast<CocoaWindowControl*>(data);
        const auto found = std::ranges::find(self.hotKeyIds, key.id);
        if (found == self.hotKeyIds.end())
            return notHandled;  // another window's, or one replaced since it was pressed
        self.fireGlobal(static_cast<std::size_t>(found - self.hotKeyIds.begin()));
        return 0;
    }
    void removeHotKeys() noexcept {
        auto& carbon = Carbon::instance();
        for (const auto key : hotKeys)
            carbon.unregisterHotKey(key);
        hotKeys.clear();
        hotKeyIds.clear();
        if (hotKeyHandler)
            carbon.removeHandler(std::exchange(hotKeyHandler, nullptr));
    }
    /// Registers each shortcut under a new identifier; on a refusal, none stays registered.
    WindowStatus addHotKeys(const std::vector<GlobalShortcut>& shortcuts) {
        auto& carbon = Carbon::instance();
        if (shortcuts.empty())
            return {};
        const Carbon::EventTypeSpec pressed{Carbon::code("keyb"), 5 /*kEventHotKeyPressed*/};
        if (carbon.installHandler(carbon.applicationTarget(), onHotKey, 1, &pressed, this, &hotKeyHandler) != 0)
            return std::unexpected(WindowFailure::failed);
        for (std::size_t index = 0; index < shortcuts.size(); ++index) {
            const auto shortcut  = parseShortcut(shortcuts[index].shortcut);
            const auto typing    = shortcut ? virtualKeyCode(shortcut->key) : Carbon::Typing{};
            const auto code      = typing.key;
            const auto modifiers = (shortcut && shortcut->meta ? 0x100u : 0u) | (shortcut && shortcut->shift ? 0x200u : 0u)
                                   | (shortcut && shortcut->alt ? 0x800u : 0u) | (shortcut && shortcut->control ? 0x1000u : 0u) | typing.modifiers;
            void*      key       = nullptr;
            if (code < 0
                || carbon.registerHotKey(static_cast<std::uint32_t>(code), modifiers, {hotKeySignature, nextHotKeyId}, carbon.applicationTarget(), 0, &key)
                       != 0) {
                removeHotKeys();
                return std::unexpected(code < 0 ? WindowFailure::invalid : WindowFailure::failed);
            }
            hotKeys.push_back(key);
            hotKeyIds.push_back(nextHotKeyId++);
        }
        return {};
    }

public:
    /// What the interface thread runs while a menu is open (WKWebView: the executor's queue).
    std::function<void()> modalPump;
    /// The window is a discreet one (`ViewOptions::discreet`): so are the dialogs shown over it.
    bool discreet = false;

    CocoaWindowControl(id nsWindow, id webView, id menuTarget) : window(nsWindow), view(webView), target(menuTarget) {
        normal = current();
    }
    ~CocoaWindowControl() override {
        release();
    }

    /// The web view the page's coordinates are those of, null when the window shows none.
    void showsView(id webView) noexcept {
        view = webView;
    }

    /// Removes the menus and the status item; the control then answers `closed`.
    void release() noexcept {
        if (!window)
            return;
        dismissFileSheets();
        try {
            removeTray();
            removeMenu();
            removeHotKeys();
            globals.clear();
            globalSelected = {};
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
                .globalShortcuts = Carbon::instance().loaded(),
                .title           = true,
                .screens         = true,
                .fileDialogs     = true};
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
        // Full screen primary, which excludes the auxiliary behavior of a discreet window.
        msg<void>(window, "setCollectionBehavior:", (msg<unsigned long>(window, "collectionBehavior") & ~(1UL << 8)) | (1UL << 7));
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
    [[nodiscard]] std::expected<std::vector<ScreenArea>, WindowFailure> screenAreas() override {
        return screens();
    }
    [[nodiscard]] std::expected<std::string, WindowFailure> title() override {
        if (!window)
            return std::unexpected(WindowFailure::closed);
        const auto* text = msg<const char*>(msg(window, "title"), "UTF8String");
        return std::string(text ? text : "");
    }
    WindowStatus setTitle(std::string_view title) override {
        if (!validTitle(title))
            return std::unexpected(WindowFailure::invalid);
        if (!window)
            return closed();
        const Owned text(string(title));
        msg<void>(window, "setTitle:", text.value);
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

    WindowStatus setGlobalShortcuts(const std::vector<GlobalShortcut>& shortcuts, Selected selected) override {
        if (!validGlobalShortcuts(shortcuts))
            return std::unexpected(WindowFailure::invalid);
        if (!window)
            return closed();
        auto& carbon = Carbon::instance();
        if (!carbon.loaded())
            return unsupported();
        removeHotKeys();
        if (const auto refused = addHotKeys(shortcuts); !refused) {
            static_cast<void>(addHotKeys(globals));  // the former ones
            return std::unexpected(refused.error());
        }
        globals        = shortcuts;
        globalSelected = std::move(selected);
        return {};
    }

    WindowStatus activate(MenuSource source, std::string_view item) override {
        if (!window)
            return closed();
        if (source == MenuSource::global)
            return activateGlobal(item);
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
        if (!view)
            return std::unexpected(WindowFailure::notOpen);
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

    WindowStatus runFileDialog(const FileDialog& dialog, FilesChosen chosen) override {
        if (!window)
            return closed();
        const bool save  = dialog.kind == FileDialog::Kind::save;
        const auto panel = save ? msg(classNamed("NSSavePanel"), "savePanel") : msg(classNamed("NSOpenPanel"), "openPanel");
        if (!panel)
            return std::unexpected(WindowFailure::failed);
        if (!dialog.title.empty()) {
            // A sheet has no title bar: the text shows as the panel's message.
            const Owned text(string(dialog.title));
            msg<void>(panel, "setMessage:", text.value);
        }
        if (!save) {
            const bool folder = dialog.kind == FileDialog::Kind::folder;
            msg<void>(panel, "setCanChooseFiles:", static_cast<BOOL>(!folder));
            msg<void>(panel, "setCanChooseDirectories:", static_cast<BOOL>(folder));
            msg<void>(panel, "setAllowsMultipleSelection:", static_cast<BOOL>(dialog.kind == FileDialog::Kind::openMany));
        }
        msg<void>(panel, "setCanCreateDirectories:", static_cast<BOOL>(save || dialog.kind == FileDialog::Kind::folder));
        allowExtensions(panel, dialog.filters);
        if (!dialog.directory.empty()) {
            const Owned path(string(dialog.directory.string()));
            msg<void>(panel, "setDirectoryURL:", msg(classNamed("NSURL"), "fileURLWithPath:isDirectory:", path.value, static_cast<BOOL>(true)));
        }
        if (!dialog.suggestedName.empty()) {
            const Owned name(string(dialog.suggestedName));
            msg<void>(panel, "setNameFieldStringValue:", name.value);
        }
        auto sheet    = std::make_shared<FileSheet>();
        sheet->panel  = msg(panel, "retain");
        sheet->chosen = std::move(chosen);
        sheet->save   = save;
        fileSheets->push_back(sheet);
        const auto sheets      = fileSheets;
        void (^finished)(long) = ^(long response) {
            std::erase(*sheets, sheet);
            std::vector<std::filesystem::path> paths;
            try {
                if (response == 1 && !sheet->answered)  // NSModalResponseOK
                    paths = chosenPaths(sheet->panel, sheet->save);
            } catch (...) { }
            sheet->answer(std::move(paths));
            msg<void>(sheet->panel, "release");
        };
        if (discreet)
            makeDiscreet(panel);
        msg<void>(panel, "beginSheetModalForWindow:completionHandler:", window, finished);
        return {};
    }
};

}  // namespace webfront::frontend::detail::cocoawindow
#endif
