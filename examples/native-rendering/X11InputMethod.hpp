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
#include <cwchar>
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

/// Text in the encoding of the current locale as UTF-8; what the locale cannot decode is dropped.
inline std::string utf8FromLocale(const std::string& text) {
    std::string    utf8;
    std::mbstate_t state{};
    const char*    at  = text.data();
    const char*    end = at + text.size();
    while (at < end) {
        wchar_t    wide  = 0;
        const auto taken = std::mbrtowc(&wide, at, static_cast<std::size_t>(end - at), &state);
        if (taken == static_cast<std::size_t>(-1) || taken == static_cast<std::size_t>(-2)) {
            state = {};
            ++at;  // not in this locale
            continue;
        }
        at              += taken == 0 ? 1 : taken;
        const auto point = static_cast<char32_t>(wide);
        if (point < 0x80)
            utf8 += static_cast<char>(point);
        else if (point < 0x800) {
            utf8 += static_cast<char>(0xc0 | (point >> 6));
            utf8 += static_cast<char>(0x80 | (point & 0x3f));
        } else if (point < 0x10000) {
            utf8 += static_cast<char>(0xe0 | (point >> 12));
            utf8 += static_cast<char>(0x80 | ((point >> 6) & 0x3f));
            utf8 += static_cast<char>(0x80 | (point & 0x3f));
        } else if (point < 0x110000) {
            utf8 += static_cast<char>(0xf0 | (point >> 18));
            utf8 += static_cast<char>(0x80 | ((point >> 12) & 0x3f));
            utf8 += static_cast<char>(0x80 | ((point >> 6) & 0x3f));
            utf8 += static_cast<char>(0x80 | (point & 0x3f));
        }
    }
    return utf8;
}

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
    /// The key of a release, which the input method is not asked about (Xlib: only a press is looked up): no text.
    [[nodiscard]] static XimKey release(XKeyEvent& event) {
        char   buffer[8];
        KeySym symbol = NoSymbol;
        XLookupString(&event, buffer, static_cast<int>(sizeof buffer), &symbol, nullptr);
        return XimKey{.kind = XimKey::Kind::key, .text = {}, .symbol = symbol};
    }
    /// The text of a key press, or the key. A commit of the input method comes as text with no key (`XLookupChars`).
    [[nodiscard]] XimKey lookup(XKeyEvent& event) const {
        std::string buffer(128, '\0');
        KeySym      symbol = NoSymbol;
        Status      status = 0;
        const auto  look   = [&] {
            return context ? Xutf8LookupString(context, &event, buffer.data(), static_cast<int>(buffer.size()), &symbol, &status)
                           : XLookupString(&event, buffer.data(), static_cast<int>(buffer.size()), &symbol, nullptr);
        };
        int length = look();
        if (context && status == XBufferOverflow && length > 0) {  // a long commit: the length asked for is returned
            buffer.assign(static_cast<std::size_t>(length), '\0');
            length = look();
        }
        if (!context)
            status = length > 0 ? (symbol != NoSymbol ? XLookupBoth : XLookupChars) : XLookupKeySym;
        if (length < 0 || status == XBufferOverflow)
            length = 0;
        // Without an input method the bytes are in the locale's encoding: they are converted to UTF-8.
        if (!context && length > 0) {
            buffer.assign(utf8FromLocale(buffer.substr(0, static_cast<std::size_t>(length))));
            length = static_cast<int>(buffer.size());
        }
        XimKey key{.kind = XimKey::Kind::key, .text = buffer.substr(0, static_cast<std::size_t>(length)), .symbol = symbol};
        // Text with no key, or a commit of several characters whatever key came with it: all of it is typed.
        if (length > 0 && (status == XLookupChars || length > 1))
            key.kind = XimKey::Kind::text;
        return key;
    }
};

}  // namespace nativerendering
