// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples/native-rendering
// Role: A user at the keyboard of a private X server: real keys (XTest), the focus, and where the candidates appear.
// Thread: ui-loop | Alloc: unrestricted
// LLM: refuses to run without WEBFRONT_TEST_PRIVATE_DISPLAY=1: the keys it types go to whatever has the focus

#pragma once

#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <dlfcn.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace nativerendering {

/// Types into a window as a user does. The input method, which listens to the X server, cannot tell these keys from real ones.
class X11Typist {
    ::Display* display{nullptr};
    ::Window   target{0};
    ::Window   elsewhere{0};
    void*      library{nullptr};
    int (*fakeKey)(::Display*, unsigned, int, unsigned long){nullptr};

public:
    struct Box {
        int x{0}, y{0}, width{0}, height{0};
    };

    explicit X11Typist(::Window window) : target(window) {
        const char* own = std::getenv("WEBFRONT_TEST_PRIVATE_DISPLAY");
        if (!own || std::string_view(own) != "1")
            throw std::runtime_error("--ime-check types keys: it runs only where WEBFRONT_TEST_PRIVATE_DISPLAY=1 says the display is its own");
        library = dlopen("libXtst.so.6", RTLD_NOW);
        fakeKey = library ? reinterpret_cast<decltype(fakeKey)>(dlsym(library, "XTestFakeKeyEvent")) : nullptr;
        if (!fakeKey)
            throw std::runtime_error("the XTest library is missing (libXtst.so.6)");
        display = XOpenDisplay(nullptr);
        if (!display)
            throw std::runtime_error("no X display");
        elsewhere = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 700, 40, 40, 0, 0, 0);
        XMapWindow(display, elsewhere);
        XSync(display, False);
    }
    X11Typist(const X11Typist&)            = delete;
    X11Typist& operator=(const X11Typist&) = delete;
    ~X11Typist() {
        if (display) {
            XDestroyWindow(display, elsewhere);
            XCloseDisplay(display);
        }
        if (library)
            dlclose(library);
    }

    /// Gives the keyboard to the example's window, or to another one.
    void focus(bool here) {
        XSetInputFocus(display, here ? target : elsewhere, RevertToParent, CurrentTime);
        XSync(display, False);
    }
    /// The key of this symbol, with Shift where the layout wants it. False when no key gives it.
    bool press(KeySym symbol) {
        const auto code = XKeysymToKeycode(display, symbol);
        if (code == 0)
            return false;
        const auto shift   = XKeysymToKeycode(display, XK_Shift_L);
        const bool shifted = XkbKeycodeToKeysym(display, code, 0, 0) != symbol && XkbKeycodeToKeysym(display, code, 0, 1) == symbol;
        if (shifted)
            fakeKey(display, shift, True, CurrentTime);
        fakeKey(display, code, True, CurrentTime);
        fakeKey(display, code, False, CurrentTime);
        if (shifted)
            fakeKey(display, shift, False, CurrentTime);
        XSync(display, False);
        return true;
    }
    /// The windows of the input method that are shown: those the window manager leaves alone (menus and candidates), but ours.
    [[nodiscard]] std::vector<Box> popups() {
        ::Window         root = 0, parent = 0;
        ::Window*        children = nullptr;
        unsigned         count    = 0;
        std::vector<Box> shown;
        if (XQueryTree(display, DefaultRootWindow(display), &root, &parent, &children, &count) == 0)
            return shown;
        for (unsigned each = 0; each < count; ++each) {
            XWindowAttributes now{};
            if (children[each] != target && children[each] != elsewhere && XGetWindowAttributes(display, children[each], &now) != 0
                && now.map_state == IsViewable && now.override_redirect && now.width > 8 && now.height > 8)
                shown.push_back({now.x, now.y, now.width, now.height});
        }
        if (children)
            XFree(children);
        return shown;
    }
};

}  // namespace nativerendering
