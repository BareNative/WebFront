// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — examples/native-rendering
// Role: The host's X input method (XIM) tied to a windowless view: composed text, candidates near the caret, cancellation.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Xlib only, on the interface thread; the input method draws its own preedit (over the spot), so only commits reach the page

// An X11 host that owns its window gives the keys to the input method first (`filter`), asks it for the text a key
// finally types (`lookup`) and tells it where the page's caret is (`spot`). It is a bridge, not a test of any input
// method: with no input method server, `real()` is false and plain keys still arrive through `lookup`.

#pragma once

#include <webfront/components/graphics/NativeInput.hpp>

#include <clocale>
#include <cstddef>
#include <string>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace nativerendering {

/// What a key of the host's window gave once the input method looked at it.
struct XimKey {
    enum class Kind { none, text, key };
    Kind        kind{Kind::none};
    std::string text{};  ///< UTF-8: what the input method committed, or what the key types.
    KeySym      symbol{NoSymbol};
};

class X11InputMethod {
    ::Display* display{nullptr};
    ::Window   window{0};
    XIM        method{nullptr};
    XIC        context{nullptr};
    bool       overTheSpot{false};

public:
    X11InputMethod()                                 = default;
    X11InputMethod(const X11InputMethod&)            = delete;
    X11InputMethod& operator=(const X11InputMethod&) = delete;
    ~X11InputMethod() {
        close();
    }

    /// Opens the input method the environment names (`XMODIFIERS`). False without one: keys still go through lookup().
    bool open(::Display* connection, ::Window target) {
        close();
        std::setlocale(LC_CTYPE, "");  // the locale decides the encoding the input method speaks
        XSetLocaleModifiers("");
        display = connection;
        window  = target;
        method  = XOpenIM(display, nullptr, nullptr, nullptr);
        if (!method)
            return false;
        XIMStyles* styles = nullptr;
        if (XGetIMValues(method, XNQueryInputStyle, &styles, nullptr) != nullptr || !styles) {
            close();
            return false;
        }
        // Over the spot: the input method draws the text being composed and its candidates where the application says.
        const XIMStyle wanted = XIMPreeditPosition | XIMStatusNothing;
        for (unsigned short each = 0; each < styles->count_styles; ++each)
            overTheSpot = overTheSpot || styles->supported_styles[each] == wanted;
        XFree(styles);
        if (!overTheSpot) {
            close();
            return false;
        }
        XPoint        origin{0, 0};
        XVaNestedList preedit = XVaCreateNestedList(0, XNSpotLocation, &origin, nullptr);
        context               = XCreateIC(method, XNInputStyle, wanted, XNClientWindow, window, XNFocusWindow, window, XNPreeditAttributes, preedit, nullptr);
        XFree(preedit);
        if (!context) {
            close();
            return false;
        }
        return true;
    }
    void close() {
        if (context)
            XDestroyIC(context);
        if (method)
            XCloseIM(method);
        context     = nullptr;
        method      = nullptr;
        overTheSpot = false;
    }
    /// An input method answered: what it types is real, not injected.
    [[nodiscard]] bool real() const noexcept {
        return context != nullptr;
    }

    /// Gives the event to the input method first: true when it consumed it, and the host must not use it.
    [[nodiscard]] bool filter(XEvent& event) const {
        return XFilterEvent(&event, None) != False;
    }
    void focus(bool gained) const {
        if (!context)
            return;
        if (gained)
            XSetICFocus(context);
        else
            XUnsetICFocus(context);
    }
    /// Where the candidates appear: the page's caret, in the window's device pixels (graphics::candidateSpot).
    void spot(webfront::graphics::CandidateSpot where) const {
        if (!context)
            return;
        XPoint        point{static_cast<short>(where.x), static_cast<short>(where.y)};
        XVaNestedList preedit = XVaCreateNestedList(0, XNSpotLocation, &point, nullptr);
        XSetICValues(context, XNPreeditAttributes, preedit, nullptr);
        XFree(preedit);
    }
    /// Abandons what was being composed (focus lost, another field, closing); what it held is dropped, never committed.
    void reset() const {
        if (!context)
            return;
        if (char* pending = XmbResetIC(context))
            XFree(pending);
    }
    /// The text of a key press, or the key. A commit of the input method comes as text with no key (`XLookupChars`).
    [[nodiscard]] XimKey lookup(XKeyEvent& event) const {
        char   buffer[128];
        KeySym symbol = NoSymbol;
        Status status = 0;
        int    length = context ? Xutf8LookupString(context, &event, buffer, static_cast<int>(sizeof buffer) - 1, &symbol, &status)
                                : XLookupString(&event, buffer, static_cast<int>(sizeof buffer) - 1, &symbol, nullptr);
        if (!context)
            status = length > 0 ? (symbol != NoSymbol ? XLookupBoth : XLookupChars) : XLookupKeySym;
        if (length < 0)
            length = 0;  // XBufferOverflow: a commit longer than the buffer is not given
        XimKey key{.kind = XimKey::Kind::key, .text = std::string(buffer, static_cast<std::size_t>(length)), .symbol = symbol};
        if (status == XLookupChars && length > 0)
            key.kind = XimKey::Kind::text;
        return key;
    }
};

}  // namespace nativerendering
