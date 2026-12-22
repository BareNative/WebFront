// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — tests/web
// Role: Real events of a private X server (XTest), for the GTK window tests that act on a page as a user does.
// Thread: ui-loop | Alloc: unrestricted
// LLM: refuses to run without WEBFRONT_TEST_PRIVATE_DISPLAY=1: the pointer it moves is the display's

#pragma once

#include <chrono>
#include <cstdlib>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <dlfcn.h>

namespace xinject {

/// Real events of the X server (XTest), as a user's: only ever on a server of this test's own.
class Pointer {
    using Display = void*;
    void* x11     = dlopen("libX11.so.6", RTLD_NOW);
    void* xtest   = dlopen("libXtst.so.6", RTLD_NOW);
    template <typename Function>
    static Function symbol(void* module, const char* name) {
        const auto found = module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
        if (!found)
            throw std::runtime_error(std::string("XTest is unavailable: ") + name);
        return found;
    }
    int (*flush)(Display)                                                                         = symbol<decltype(flush)>(x11, "XFlush");
    unsigned long (*rootOf)(Display)                                                              = symbol<decltype(rootOf)>(x11, "XDefaultRootWindow");
    int (*translate)(Display, unsigned long, unsigned long, int, int, int*, int*, unsigned long*) = symbol<decltype(translate)>(x11, "XTranslateCoordinates");
    unsigned long (*createWindow)(Display, unsigned long, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long) =
        symbol<decltype(createWindow)>(x11, "XCreateSimpleWindow");
    int (*mapWindow)(Display, unsigned long)                    = symbol<decltype(mapWindow)>(x11, "XMapWindow");
    int (*destroyWindow)(Display, unsigned long)                = symbol<decltype(destroyWindow)>(x11, "XDestroyWindow");
    int (*setFocus)(Display, unsigned long, int, unsigned long) = symbol<decltype(setFocus)>(x11, "XSetInputFocus");
    unsigned char (*keycodeOf)(Display, unsigned long)          = symbol<decltype(keycodeOf)>(x11, "XKeysymToKeycode");
    int (*motion)(Display, int, int, int, unsigned long)        = symbol<decltype(motion)>(xtest, "XTestFakeMotionEvent");
    int (*button)(Display, unsigned, int, unsigned long)        = symbol<decltype(button)>(xtest, "XTestFakeButtonEvent");
    int (*key)(Display, unsigned, int, unsigned long)           = symbol<decltype(key)>(xtest, "XTestFakeKeyEvent");

public:
    std::function<void(std::chrono::milliseconds)>                pump;
    std::function<std::optional<std::string>(const std::string&)> evaluate;
    Display                                                       display{nullptr};
    unsigned long                                                 top{0};                  ///< The stage's own X window.
    unsigned long                                                 other{0};
    int                                                           offsetX{0}, offsetY{0};  ///< Root position of the page's origin.

    /// `pumpFor` turns the toolkit's loop, `script` evaluates in the page.
    Pointer(std::function<void(std::chrono::milliseconds)> pumpFor, std::function<std::optional<std::string>(const std::string&)> script)
        : pump(std::move(pumpFor)), evaluate(std::move(script)) {
        const char* isPrivate = std::getenv("WEBFRONT_TEST_PRIVATE_DISPLAY");
        if (!isPrivate || std::string_view(isPrivate) != "1")
            throw std::runtime_error("this mode injects X events: it runs only where WEBFRONT_TEST_PRIVATE_DISPLAY=1 says the display is its own");
        const auto open = symbol<Display (*)(const char*)>(x11, "XOpenDisplay");
        display         = open(nullptr);
        if (!display)
            throw std::runtime_error("no X display");
        const auto query = symbol<int (*)(Display, const char*, int*, int*, int*)>(x11, "XQueryExtension");
        if (int a = 0, b = 0, c = 0; query(display, "XWAYLAND", &a, &b, &c))
            throw std::runtime_error("this is the X server of a Wayland desktop: no event is injected into it");
    }
    Pointer(const Pointer&)            = delete;
    Pointer& operator=(const Pointer&) = delete;
    ~Pointer() {
        if (other)
            destroyWindow(display, other);
        symbol<int (*)(Display)>(x11, "XCloseDisplay")(display);
    }
    /// GTK and the web process see one event before the next is made.
    void settle(int milliseconds = 60) {
        flush(display);
        pump(std::chrono::milliseconds(milliseconds));
    }
    /// Learns where the page is on the root window from what the page says of a pointer move, and focuses the stage's window.
    std::string calibrate(int rootX = 500, int rootY = 400) {
        static_cast<void>(evaluate("window.pointerAt = ''; addEventListener('mousemove', (e) => { window.pointerAt = e.clientX + ' ' + e.clientY; }); 'ok'"));
        for (int attempt = 0; attempt < 20; ++attempt) {
            motion(display, 0, rootX + attempt % 2, rootY, 0);
            settle(100);
            const auto seen = evaluate("window.pointerAt");
            if (seen && !seen->empty()) {
                std::istringstream values{*seen};
                int                x = 0, y = 0;
                values >> x >> y;
                offsetX    = rootX + attempt % 2 - x;
                offsetY    = rootY - y;
                int childX = 0, childY = 0;
                translate(display, rootOf(display), rootOf(display), rootX, rootY, &childX, &childY, &top);
                setFocus(display, top, 1 /*RevertToPointerRoot*/, 0);
                settle();
                return top ? std::string{} : std::string{"no window under the pointer"};
            }
        }
        return "the page never saw the pointer";
    }
    /// The first button pressed at a point, moved to another and released there.
    void drag(double x, double y, double toX, double toY) {
        moveTo(x, y);
        button(display, 1, 1, 0);
        settle();
        for (int step = 1; step <= 4; ++step)
            moveTo(x + (toX - x) * step / 4, y + (toY - y) * step / 4);
        button(display, 1, 0, 0);
        settle();
    }
    /// A key pressed while a modifier is held.
    void chord(unsigned long modifier, unsigned long keysym) {
        key(display, keycodeOf(display, modifier), 1, 0);
        tap(keysym);
        key(display, keycodeOf(display, modifier), 0, 0);
        settle();
    }
    /// A key kept down, or let go: a modifier held over pointer events.
    void keyHeld(unsigned long keysym, bool down) {
        key(display, keycodeOf(display, keysym), down ? 1 : 0, 0);
        settle();
    }
    void moveTo(double x, double y) {
        motion(display, 0, offsetX + static_cast<int>(x), offsetY + static_cast<int>(y), 0);
        settle();
    }
    void press(unsigned which, double x, double y) {
        moveTo(x, y);
        button(display, which, 1, 0);
        settle(30);
        button(display, which, 0, 0);
        settle();
    }
    /// The first button pressed at a point and kept down, then released where the pointer is.
    void hold(double x, double y) {
        moveTo(x, y);
        button(display, 1, 1, 0);
        settle();
    }
    void release() {
        button(display, 1, 0, 0);
        settle();
    }
    /// A click in the middle of an area with `left`, `top`, `right` and `bottom`.
    template <typename Area>
    void click(const Area& area) {
        press(1, (area.left + area.right) / 2, (area.top + area.bottom) / 2);
    }
    void tap(unsigned long keysym) {
        const auto code = keycodeOf(display, keysym);
        key(display, code, 1, 0);
        key(display, code, 0, 0);
        settle();
    }
    void type(std::string_view text) {
        for (const char letter : text)
            tap(static_cast<unsigned char>(letter));
    }
    /// Another window of the desktop takes the keyboard, then gives it back.
    void takeFocus() {
        if (!other) {
            other = createWindow(display, rootOf(display), 1150, 10, 60, 60, 0, 0, 0);
            mapWindow(display, other);
            settle(200);
        }
        setFocus(display, other, 1, 0);
        settle(200);
    }
    void giveFocusBack() {
        setFocus(display, top, 1, 0);
        settle(200);
    }
};

}  // namespace xinject
