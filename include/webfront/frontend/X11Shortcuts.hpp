// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: Global shortcuts under X11 (WebKitGTK, CEF): keys grabbed on the root window through a connection of their own.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Linux only, libX11 loaded at run time; set() on the interface thread, an internal thread reads the connection; no grab under Wayland

#pragma once

#include "WindowControl.hpp"

#if defined(__linux__)

    #include <atomic>
    #include <cstdint>
    #include <cstdlib>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <string>
    #include <thread>
    #include <utility>
    #include <vector>

    #include <dlfcn.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <unistd.h>

namespace webfront::frontend::detail::x11 {

/// The calls of Xlib that a grab needs, loaded once; none of X11's headers is included.
struct Xlib {
    using Display = void;
    struct KeyEvent {  // XKeyEvent, as laid out by Xlib
        int           type;
        unsigned long serial;
        int           sendEvent;
        Display*      display;
        unsigned long window, root, subwindow, time;
        int           x, y, xRoot, yRoot;
        unsigned      state, keycode;
        int           sameScreen;
    };
    union Event {
        int      type;
        KeyEvent key;
        long     pad[24];
    };
    using ErrorHandler = int (*)(Display*, void*);

    void* library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    template <typename Function>
    Function symbol(const char* name) const {
        return library ? reinterpret_cast<Function>(dlsym(library, name)) : nullptr;
    }
    Display* (*openDisplay)(const char*)                                  = symbol<decltype(openDisplay)>("XOpenDisplay");
    int (*closeDisplay)(Display*)                                         = symbol<decltype(closeDisplay)>("XCloseDisplay");
    unsigned long (*rootWindow)(Display*)                                 = symbol<decltype(rootWindow)>("XDefaultRootWindow");
    unsigned long (*stringToKeysym)(const char*)                          = symbol<decltype(stringToKeysym)>("XStringToKeysym");
    unsigned char (*keysymToKeycode)(Display*, unsigned long)             = symbol<decltype(keysymToKeycode)>("XKeysymToKeycode");
    int (*grabKey)(Display*, int, unsigned, unsigned long, int, int, int) = symbol<decltype(grabKey)>("XGrabKey");
    int (*ungrabKey)(Display*, int, unsigned, unsigned long)              = symbol<decltype(ungrabKey)>("XUngrabKey");
    int (*sync)(Display*, int)                                            = symbol<decltype(sync)>("XSync");
    int (*pending)(Display*)                                              = symbol<decltype(pending)>("XPending");
    int (*nextEvent)(Display*, Event*)                                    = symbol<decltype(nextEvent)>("XNextEvent");
    int (*connection)(Display*)                                           = symbol<decltype(connection)>("XConnectionNumber");
    ErrorHandler (*setErrorHandler)(ErrorHandler)                         = symbol<decltype(setErrorHandler)>("XSetErrorHandler");
    unsigned long (*keycodeToKeysym)(Display*, unsigned char, int, int)   = symbol<decltype(keycodeToKeysym)>("XkbKeycodeToKeysym");

    [[nodiscard]] bool loaded() const {
        return openDisplay && closeDisplay && rootWindow && stringToKeysym && keysymToKeycode && grabKey && ungrabKey && sync && pending && nextEvent
               && connection && setErrorHandler && keycodeToKeysym;
    }
    static Xlib& instance() {
        static Xlib api;
        return api;
    }
};

/// The X keysym name of a key of parseShortcut(), empty when X has none.
inline std::string keysymName(const std::string& key) {
    if (key.size() == 1) {
        static constexpr std::pair<char, const char*> punctuation[] = {
            { '-',        "minus"},
            { '=',        "equal"},
            { ',',        "comma"},
            { '.',       "period"},
            { '/',        "slash"},
            { ';',    "semicolon"},
            {'\'',   "apostrophe"},
            { '[',  "bracketleft"},
            { ']', "bracketright"},
            {'\\',    "backslash"},
            { '`',        "grave"},
        };
        for (const auto& [character, name] : punctuation)
            if (key[0] == character)
                return name;
        return key;  // letters and digits are their own names
    }
    static constexpr std::pair<std::string_view, const char*> names[] = {
        { "enter", "Return"},
        {"escape", "Escape"},
        {"delete", "Delete"},
        { "space",  "space"},
        {   "tab",    "Tab"},
        {    "up",     "Up"},
        {  "down",   "Down"},
        {  "left",   "Left"},
        { "right",  "Right"},
        {  "plus",   "plus"},
    };
    for (const auto& [name, keysym] : names)
        if (key == name)
            return keysym;
    if (key.size() > 1 && key[0] == 'f')
        return "F" + key.substr(1);
    return {};
}

/// The modifier mask of a shortcut: Shift, Control, Mod1 (Alt), Mod4 (Super).
constexpr unsigned modifierMask(const Shortcut& shortcut) {
    return (shortcut.shift ? 1u : 0u) | (shortcut.control ? 4u : 0u) | (shortcut.alt ? 8u : 0u) | (shortcut.meta ? 64u : 0u);
}

/**
 * Keys grabbed on the root window of the display, for the whole session. `fired(index)` runs on the interface thread, through
 * `post`, when the key of shortcut `index` is pressed.
 */
class GlobalShortcuts {
public:
    using Post  = std::function<void(std::function<void()>)>;
    using Fired = std::function<void(std::size_t)>;

    /// Whether the session has an X server that takes grabs: an X11 display that is not a Wayland session (XWayland grabs only
    /// the keys of its own windows).
    static bool available() {
        const char* display = std::getenv("DISPLAY");
        const char* session = std::getenv("XDG_SESSION_TYPE");
        return display && *display && !waylandSession(session ? session : "") && Xlib::instance().loaded();
    }

    GlobalShortcuts(Post post, Fired fired) : shared(std::make_shared<Shared>()) {
        shared->post  = std::move(post);
        shared->fired = std::move(fired);
    }
    GlobalShortcuts(const GlobalShortcuts&)            = delete;
    GlobalShortcuts& operator=(const GlobalShortcuts&) = delete;
    ~GlobalShortcuts() {
        stop();
    }

    /// Grabs the keys of `shortcuts` instead of the former ones; `failed` (the former ones kept) when one cannot be grabbed,
    /// for instance because another program holds it.
    WindowStatus set(const std::vector<Shortcut>& shortcuts) {
        if (!available())
            return std::unexpected(WindowFailure::unsupported);
        if (!start())
            return std::unexpected(WindowFailure::failed);
        std::vector<Grab> next;
        auto&             x = Xlib::instance();
        std::lock_guard   lock(shared->mutex);
        for (const auto& shortcut : shortcuts) {
            const auto          name = keysymName(shortcut.key);
            const auto          sym  = name.empty() ? 0 : x.stringToKeysym(name.c_str());
            const unsigned char code = sym ? x.keysymToKeycode(shared->display, sym) : static_cast<unsigned char>(0);
            if (!code)
                return std::unexpected(WindowFailure::invalid);
            // The level of the first group that types the character, and the modifiers it takes: Shift (level 2, plus on a US
            // keyboard), AltGr (level 3, Mod5) or both; the character is grabbed as it is typed.
            unsigned level = 0;
            while (level < 4 && x.keycodeToKeysym(shared->display, code, 0, static_cast<int>(level)) != sym)
                ++level;
            static constexpr unsigned levels[] = {0u, 1u /*Shift*/, 128u /*Mod5, AltGr*/, 129u};
            next.push_back({code, modifierMask(shortcut) | (level < 4 ? levels[level] : 0u)});
        }
        // Two shortcuts on one key would both run on each press: refused, as RegisterHotKey and Carbon refuse them.
        for (std::size_t index = 0; index < next.size(); ++index)
            for (std::size_t other = index + 1; other < next.size(); ++other)
                if (next[index].code == next[other].code && next[index].modifiers == next[other].modifiers)
                    return std::unexpected(WindowFailure::invalid);
        // The presses already read are the former list's: they are dropped, not matched against the new one.
        while (x.pending(shared->display) > 0) {
            Xlib::Event ignored{};
            x.nextEvent(shared->display, &ignored);
        }
        ungrab(shared->grabs);
        if (!grab(next)) {
            ungrab(next);
            grab(shared->grabs);
            return std::unexpected(WindowFailure::failed);
        }
        shared->grabs = std::move(next);
        ++shared->generation;  // a press read before this replacement belongs to the former list: it is dropped
        // XSync may have read a press into Xlib's queue, which the socket no longer tells of: the reader looks at it.
        const char byte = 1;
        static_cast<void>(::write(wake[1], &byte, 1));
        return {};
    }

private:
    struct Grab {
        int      code;
        unsigned modifiers;
    };
    struct Shared {
        std::mutex                 mutex;
        Xlib::Display*             display = nullptr;
        std::vector<Grab>          grabs;
        Post                       post;
        Fired                      fired;
        std::atomic<bool>          stopping{false};
        std::atomic<std::uint64_t> generation{0};  // of the list of grabs, which set() replaces
    };
    // The locks the user's keyboard may have on: a grab is made for each combination, so Caps Lock or Num Lock do not hide it.
    static constexpr unsigned locks[] = {0u, 2u /*Lock*/, 16u /*Mod2, Num Lock*/, 18u};
    // Xlib's error handler is the process's: one grab at a time sets it, takes the errors of its own display and passes the
    // others to the handler it replaced.
    static inline std::mutex                  grabbing;
    static inline std::atomic<Xlib::Display*> grabbingDisplay{nullptr};
    static inline std::atomic<bool>           refused{false};
    static inline Xlib::ErrorHandler          previousHandler = nullptr;
    static int                                onError(Xlib::Display* display, void* error) {
        if (display == grabbingDisplay.load()) {
            refused = true;  // BadAccess: another client holds the key
            return 0;
        }
        return previousHandler ? previousHandler(display, error) : 0;
    }

    std::shared_ptr<Shared> shared;
    std::thread             reader;
    int                     wake[2] = {-1, -1};

    bool start() {
        if (shared->display)
            return true;
        auto& x = Xlib::instance();
        // Only this object uses this connection, under its mutex, whichever of its threads calls: Xlib needs no XInitThreads
        // for that, which a library could not call before the toolkit's first Xlib call anyway.
        shared->display = x.openDisplay(nullptr);
        if (!shared->display || pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) {
            if (shared->display)
                x.closeDisplay(std::exchange(shared->display, nullptr));
            return false;
        }
        reader = std::thread([state = shared, fd = x.connection(shared->display), stopFd = wake[0]] {
            run(state, fd, stopFd);
        });
        return true;
    }
    void stop() noexcept {
        if (!shared->display)
            return;
        shared->stopping = true;
        const char byte  = 0;
        static_cast<void>(::write(wake[1], &byte, 1));
        if (reader.joinable())
            reader.join();
        auto& x = Xlib::instance();
        {
            std::lock_guard lock(shared->mutex);
            ungrab(shared->grabs);
            shared->grabs.clear();
            x.sync(shared->display, 0);
            x.closeDisplay(std::exchange(shared->display, nullptr));
        }
        ::close(wake[0]);
        ::close(wake[1]);
    }

    // Called with the mutex held.
    bool grab(const std::vector<Grab>& grabs) {
        auto&           x    = Xlib::instance();
        const auto      root = x.rootWindow(shared->display);
        std::lock_guard one(grabbing);
        refused         = false;
        grabbingDisplay = shared->display;
        previousHandler = x.setErrorHandler(onError);
        for (const auto& item : grabs)
            for (const auto lock : locks)
                x.grabKey(shared->display, item.code, item.modifiers | lock, root, 0, 1 /*GrabModeAsync*/, 1);
        x.sync(shared->display, 0);
        x.setErrorHandler(previousHandler);
        grabbingDisplay = nullptr;
        return !refused;
    }
    void ungrab(const std::vector<Grab>& grabs) {
        auto&      x    = Xlib::instance();
        const auto root = x.rootWindow(shared->display);
        for (const auto& item : grabs)
            for (const auto lock : locks)
                x.ungrabKey(shared->display, item.code, item.modifiers | lock, root);
        x.sync(shared->display, 0);
    }

    static void run(std::shared_ptr<Shared> state, int connection, int stopFd) noexcept {
        auto& x = Xlib::instance();
        for (bool first = true; !state->stopping; first = false) {
            // The queue is read first, then whenever the connection or set() (through the pipe) says there may be more.
            if (!first) {
                pollfd watched[] = {
                    {connection, POLLIN, 0},
                    {    stopFd, POLLIN, 0}
                };
                if (::poll(watched, 2, -1) < 0)
                    continue;
                if (watched[1].revents & POLLIN) {
                    char drained[64];
                    while (::read(stopFd, drained, sizeof(drained)) > 0) { }
                }
            }
            if (state->stopping)
                return;
            std::vector<std::size_t> pressed;
            std::uint64_t            generation = 0;
            {
                std::lock_guard lock(state->mutex);
                generation = state->generation;
                while (state->display && x.pending(state->display) > 0) {
                    Xlib::Event event{};
                    x.nextEvent(state->display, &event);
                    if (event.type != 2 /*KeyPress*/)
                        continue;
                    const auto modifiers = event.key.state & (1u | 4u | 8u | 64u | 128u);
                    for (std::size_t index = 0; index < state->grabs.size(); ++index)
                        if (static_cast<unsigned>(state->grabs[index].code) == event.key.keycode && state->grabs[index].modifiers == modifiers)
                            pressed.push_back(index);
                }
            }
            for (const auto index : pressed) {
                try {
                    state->post([weak = std::weak_ptr<Shared>(state), index, generation] {
                        if (const auto alive = weak.lock(); alive && !alive->stopping && alive->generation == generation && alive->fired)
                            alive->fired(index);
                    });
                } catch (...) { }
            }
        }
    }
};

}  // namespace webfront::frontend::detail::x11
#endif
