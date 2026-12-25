// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — examples/native-rendering
// Role: The host's X input method (XIM) tied to a windowless view: composed text, candidates near the caret, cancellation.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Xlib only, on the interface thread; the page draws the text being composed (on the spot); IBus commits what a reset abandons

// An X11 host that owns its window gives the keys to the input method first (`filter`), asks it for the text a key
// finally types (`lookup`) and tells it where the page's caret is (`spot`). The text being composed is given to the page
// (`composed`), which draws it in its field and so knows where its caret is. With no input method server, `real()` is false and
// plain keys still arrive through `lookup`.

#pragma once

#include <webfront/components/graphics/NativeInput.hpp>

#include <algorithm>
#include <clocale>
#include <cstddef>
#include <cwchar>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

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

/// Text in the encoding of the current locale; what the locale cannot decode is dropped.
inline std::wstring wideFromLocale(std::string_view text) {
    std::wstring   wide;
    std::mbstate_t state{};
    for (const char& byte : text) {
        wchar_t    one   = 0;
        const auto taken = std::mbrtowc(&one, &byte, 1, &state);
        if (taken == static_cast<std::size_t>(-1))
            state = {};  // not in this locale
        else if (taken != static_cast<std::size_t>(-2))
            wide.push_back(one);
    }
    return wide;
}
/// The same for a text whose length is given in characters (XIMText): nothing is read after the last one, nor after a NUL.
inline std::wstring wideFromLocale(const char* text, std::size_t characters) {
    std::wstring   wide;
    std::mbstate_t state{};
    for (; wide.size() < characters && *text != '\0'; ++text) {
        wchar_t    one   = 0;
        const auto taken = std::mbrtowc(&one, text, 1, &state);
        if (taken == static_cast<std::size_t>(-1))
            break;
        if (taken != static_cast<std::size_t>(-2))
            wide.push_back(one);
    }
    return wide;
}
inline std::string utf8FromWide(std::wstring_view wide) {
    std::string utf8;
    for (const auto one : wide) {
        const auto point = static_cast<char32_t>(one);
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
    ::Display*                                       display{nullptr};
    ::Window                                         window{0};
    XIM                                              method{nullptr};
    XIC                                              context{nullptr};
    std::wstring                                     composing;  ///< What the input method composes now.
    std::string                                      abandoned;  ///< What was reset, which the input method may still commit.
    std::optional<webfront::graphics::CandidateSpot> placed;     ///< Told once: the server is not asked at each turn.

    static X11InputMethod& self(XPointer data) {
        return *reinterpret_cast<X11InputMethod*>(data);
    }
    static int preeditStart(XIC, XPointer data, XPointer) {
        self(data).abandoned.clear();  // what was abandoned was committed before another composition starts, or never will be
        return -1;                     // any length
    }
    static int preeditDone(XIC, XPointer data, XPointer) {
        self(data).edit(0, std::wstring::npos, {});
        return 0;
    }
    static int preeditDraw(XIC, XPointer data, XPointer call) {
        const auto&  change = *reinterpret_cast<XIMPreeditDrawCallbackStruct*>(call);
        std::wstring text;
        if (change.text && change.text->string.multi_byte)  // null: only the look of the text changes
            text = change.text->encoding_is_wchar ? std::wstring(change.text->string.wide_char, change.text->length)
                                                  : wideFromLocale(change.text->string.multi_byte, change.text->length);
        else if (change.text)
            return 0;
        self(data).edit(static_cast<std::size_t>(change.chg_first), static_cast<std::size_t>(change.chg_length), text);
        return 0;
    }
    static int preeditCaret(XIC, XPointer, XPointer) {
        return 0;  // the page keeps the caret at the end
    }

    void edit(std::size_t first, std::size_t length, const std::wstring& text) {
        const auto before = composing;
        composing.replace(std::min(first, composing.size()), length, text);
        if (composed && composing != before)
            composed(utf8FromWide(composing));
    }

public:
    /// The text being composed, empty once it is chosen or abandoned. Called from filter() and reset().
    std::function<void(const std::string&)> composed;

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
        // On the spot: the application draws the text being composed, the input method its candidates only, where it is told.
        constexpr XIMStyle wanted    = XIMPreeditCallbacks | XIMStatusNothing;
        bool               onTheSpot = false;
        for (unsigned short each = 0; each < styles->count_styles; ++each)
            onTheSpot = onTheSpot || styles->supported_styles[each] == wanted;
        XFree(styles);
        if (!onTheSpot) {
            close();
            return false;
        }
        const auto    own = reinterpret_cast<XPointer>(this);
        XICCallback   begin{own, &preeditStart}, end{own, &preeditDone}, draw{own, &preeditDraw}, caret{own, &preeditCaret};
        XPoint        origin{0, 0};
        XVaNestedList preedit = XVaCreateNestedList(0,
                                                    XNSpotLocation,
                                                    &origin,
                                                    XNPreeditStartCallback,
                                                    &begin,
                                                    XNPreeditDoneCallback,
                                                    &end,
                                                    XNPreeditDrawCallback,
                                                    &draw,
                                                    XNPreeditCaretCallback,
                                                    &caret,
                                                    nullptr);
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
        context = nullptr;
        method  = nullptr;
        composing.clear();
        abandoned.clear();
        placed.reset();
    }
    /// An input method answered: what it types is real, not injected.
    [[nodiscard]] bool real() const noexcept {
        return context != nullptr;
    }

    /// Gives the event to the input method first: true when it consumed it, and the host must not use it.
    [[nodiscard]] bool filter(XEvent& event) const {
        return XFilterEvent(&event, None) != False;
    }
    /// A window that loses the keyboard abandons what was being composed.
    void focus(bool gained) {
        if (!context)
            return;
        if (gained) {
            XSetICFocus(context);
        } else {
            reset();
            XUnsetICFocus(context);
        }
    }
    /// Where the candidates appear: the page's caret, in the window's device pixels (graphics::candidateSpot). IBus moves the ones it
    /// shows at the next key.
    void spot(webfront::graphics::CandidateSpot where) {
        if (!context || (placed && placed->x == where.x && placed->y == where.y))
            return;
        placed = where;
        XPoint        point{static_cast<short>(where.x), static_cast<short>(where.y)};
        XVaNestedList preedit = XVaCreateNestedList(0, XNSpotLocation, &point, nullptr);
        XSetICValues(context, XNPreeditAttributes, preedit, nullptr);
        XFree(preedit);
    }
    /// Abandons what was being composed (focus lost, another field, closing). IBus answers by committing it, some time later:
    /// lookup() drops that text, which would land in the field that has the focus by then.
    void reset() {
        if (!context || composing.empty())
            return;
        abandoned = utf8FromWide(composing);
        if (char* pending = Xutf8ResetIC(context))
            XFree(pending);
        edit(0, std::wstring::npos, {});
    }
    /// The key of a release, which the input method is not asked about (Xlib: only a press is looked up): no text.
    [[nodiscard]] static XimKey release(XKeyEvent& event) {
        char   buffer[8];
        KeySym symbol = NoSymbol;
        XLookupString(&event, buffer, static_cast<int>(sizeof buffer), &symbol, nullptr);
        return XimKey{.kind = XimKey::Kind::key, .text = {}, .symbol = symbol};
    }
    /// The text of a key press, or the key. A commit of the input method comes as text with no key (`XLookupChars`).
    [[nodiscard]] XimKey lookup(XKeyEvent& event) {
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
            buffer.assign(utf8FromWide(wideFromLocale(std::string_view(buffer).substr(0, static_cast<std::size_t>(length)))));
            length = static_cast<int>(buffer.size());
        }
        XimKey key{.kind = XimKey::Kind::key, .text = buffer.substr(0, static_cast<std::size_t>(length)), .symbol = symbol};
        // Text with no key, or a commit of several characters whatever key came with it: all of it is typed.
        if (length > 0 && (status == XLookupChars || length > 1))
            key.kind = XimKey::Kind::text;
        if (context && status == XLookupChars && !abandoned.empty() && std::exchange(abandoned, {}) == key.text)
            return {};
        return key;
    }
};

}  // namespace nativerendering
