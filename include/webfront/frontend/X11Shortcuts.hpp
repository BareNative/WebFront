// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: Global shortcuts under X11 (WebKitGTK, CEF): keys grabbed on the root window through an XCB connection of their own.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Linux only, libxcb loaded at run time (thread-safe, errors checked per request); an internal thread reads the events

#pragma once

#include "../Platform.hpp"
#include "WindowControl.hpp"

#if WEBFRONT_TARGET_LINUX

    #include <algorithm>
    #include <array>
    #include <atomic>
    #include <cstdint>
    #include <cstdlib>
    #include <functional>
    #include <iterator>
    #include <memory>
    #include <mutex>
    #include <optional>
    #include <string>
    #include <string_view>
    #include <thread>
    #include <utility>
    #include <vector>

    #include <dlfcn.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <unistd.h>

namespace webfront::frontend::detail::x11 {

/// The calls of XCB that a grab needs, loaded once; none of X11's headers is included. XCB is thread-safe and reports the
/// error of a request to whoever checks it, so neither XInitThreads nor Xlib's process-wide error handler is involved.
struct Xcb {
    using Connection = void;
    struct Cookie {
        unsigned sequence;
    };
    struct Setup;
    struct ScreenIterator {
        const void* data;
        int         remaining;
        int         index;
    };
    struct Screen {  // xcb_screen_t, the fields up to the root window
        std::uint32_t root;
    };
    struct KeyEvent {  // xcb_key_press_event_t
        std::uint8_t  responseType;
        std::uint8_t  detail;
        std::uint16_t sequence;
        std::uint32_t time, root, event, child;
        std::int16_t  rootX, rootY, eventX, eventY;
        std::uint16_t state;
        std::uint8_t  sameScreen, pad;
    };
    struct MappingCookie {
        unsigned sequence;
    };
    struct ModifierReply {  // xcb_get_modifier_mapping_reply_t
        std::uint8_t  responseType;
        std::uint8_t  keycodesPerModifier;
        std::uint16_t sequence;
        std::uint32_t length;
        std::uint8_t  pad[24];
    };
    struct MappingReply {  // xcb_get_keyboard_mapping_reply_t
        std::uint8_t  responseType;
        std::uint8_t  keysymsPerKeycode;
        std::uint16_t sequence;
        std::uint32_t length;
        std::uint8_t  pad[24];
    };

    void* library = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
    template <typename Function>
    Function symbol(const char* name) const {
        return library ? reinterpret_cast<Function>(dlsym(library, name)) : nullptr;
    }
    Connection* (*connect)(const char*, int*) = symbol<decltype(connect)>("xcb_connect");
    int (*hasError)(Connection*)              = symbol<decltype(hasError)>("xcb_connection_has_error");
    void (*disconnect)(Connection*)           = symbol<decltype(disconnect)>("xcb_disconnect");
    const Setup* (*setup)(Connection*)        = symbol<decltype(setup)>("xcb_get_setup");
    ScreenIterator (*roots)(const Setup*)     = symbol<decltype(roots)>("xcb_setup_roots_iterator");
    void (*nextScreen)(ScreenIterator*)       = symbol<decltype(nextScreen)>("xcb_screen_next");
    int (*fileDescriptor)(Connection*)        = symbol<decltype(fileDescriptor)>("xcb_get_file_descriptor");
    void* (*pollEvent)(Connection*)           = symbol<decltype(pollEvent)>("xcb_poll_for_event");
    int (*flush)(Connection*)                 = symbol<decltype(flush)>("xcb_flush");
    Cookie (*grabKey)(Connection*, std::uint8_t, std::uint32_t, std::uint16_t, std::uint8_t, std::uint8_t, std::uint8_t) =
        symbol<decltype(grabKey)>("xcb_grab_key_checked");
    Cookie (*ungrabKey)(Connection*, std::uint8_t, std::uint32_t, std::uint16_t) = symbol<decltype(ungrabKey)>("xcb_ungrab_key_checked");
    void* (*requestCheck)(Connection*, Cookie)                                   = symbol<decltype(requestCheck)>("xcb_request_check");
    MappingCookie (*mapping)(Connection*, std::uint8_t, std::uint8_t)            = symbol<decltype(mapping)>("xcb_get_keyboard_mapping");
    MappingReply* (*mappingReply)(Connection*, MappingCookie, void**)            = symbol<decltype(mappingReply)>("xcb_get_keyboard_mapping_reply");
    const std::uint32_t* (*mappingKeysyms)(const MappingReply*)                  = symbol<decltype(mappingKeysyms)>("xcb_get_keyboard_mapping_keysyms");
    MappingCookie (*modifiers)(Connection*)                                      = symbol<decltype(modifiers)>("xcb_get_modifier_mapping");
    ModifierReply* (*modifiersReply)(Connection*, MappingCookie, void**)         = symbol<decltype(modifiersReply)>("xcb_get_modifier_mapping_reply");
    const std::uint8_t* (*modifiersKeycodes)(const ModifierReply*)               = symbol<decltype(modifiersKeycodes)>("xcb_get_modifier_mapping_keycodes");
    int (*mappingLength)(const MappingReply*)                                    = symbol<decltype(mappingLength)>("xcb_get_keyboard_mapping_keysyms_length");

    [[nodiscard]] bool loaded() const {
        return connect && hasError && disconnect && setup && roots && nextScreen && fileDescriptor && pollEvent && flush && grabKey && ungrabKey && requestCheck
               && mapping && mappingReply && mappingKeysyms && mappingLength && modifiers && modifiersReply && modifiersKeycodes;
    }
    static Xcb& instance() {
        static Xcb api;
        return api;
    }
};

/// The keysym of a key of parseShortcut(), 0 when X has none: Latin-1 characters are their own code.
inline std::uint32_t keysymOf(const std::string& key) {
    if (key.size() == 1) {
        const auto character = static_cast<unsigned char>(key[0]);
        return character > ' ' && character < 127 ? character : 0u;
    }
    static constexpr std::pair<std::string_view, std::uint32_t> names[] = {
        { "enter", 0xFF0D},
        {"escape", 0xFF1B},
        {"delete", 0xFFFF},
        { "space", 0x0020},
        {   "tab", 0xFF09},
        {  "left", 0xFF51},
        {    "up", 0xFF52},
        { "right", 0xFF53},
        {  "down", 0xFF54},
        {  "plus", 0x002B},
    };
    for (const auto& [name, keysym] : names)
        if (key == name)
            return keysym;
    if (key.size() > 1 && key[0] == 'f')
        return 0xFFBEu + static_cast<std::uint32_t>(std::atoi(key.c_str() + 1) - 1);  // XK_F1 and on
    return 0;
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
        const char* wayland = std::getenv("WAYLAND_DISPLAY");  // set with XWayland even when the session type is not
        return display && *display && !(wayland && *wayland) && !waylandSession(session ? session : "") && Xcb::instance().loaded();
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

    /// Grabs the keys of `shortcuts` instead of the former ones; `invalid` for a key the keyboard does not have or two
    /// shortcuts on one key, `failed` (the former ones kept) when one cannot be grabbed, for instance because another program
    /// holds it.
    WindowStatus set(const std::vector<Shortcut>& shortcuts) {
        if (!available())
            return std::unexpected(WindowFailure::unsupported);
        if (!start())
            return std::unexpected(WindowFailure::failed);
        std::lock_guard   lock(shared->mutex);
        std::vector<Grab> next;
        for (const auto& shortcut : shortcuts) {
            const auto grab = resolve(shortcut);
            if (!grab)
                return std::unexpected(WindowFailure::invalid);
            for (const auto& other : next)
                if (other.code == grab->code && other.modifiers == grab->modifiers)
                    return std::unexpected(WindowFailure::invalid);  // both would run on each press
            next.push_back(*grab);
        }
        // The presses already read are the former list's: they are dropped, not matched against the new one.
        auto& x = Xcb::instance();
        while (auto* event = x.pollEvent(shared->connection))
            std::free(event);
        ungrab(shared->grabs);
        if (!grab(next)) {
            ungrab(next);
            grab(shared->grabs);
            return std::unexpected(WindowFailure::failed);
        }
        shared->grabs = std::move(next);
        ++shared->generation;  // a press read before this replacement belongs to the former list: it is dropped
        return {};
    }

private:
    struct Grab {
        std::uint8_t  code;
        std::uint16_t modifiers;
    };
    struct Shared {
        std::mutex                 mutex;
        Xcb::Connection*           connection = nullptr;
        std::uint32_t              root       = 0;
        std::vector<Grab>          grabs;
        Post                       post;
        Fired                      fired;
        std::atomic<bool>          stopping{false};
        std::atomic<std::uint64_t> generation{0};  // of the list of grabs, which set() replaces
        std::uint16_t              numLock = 16u;  // set before the reader starts
    };
    // The modifiers of the column of the keyboard mapping where a keysym is found: the levels of the first group, then of the
    // third and fourth columns (AltGr, Mod5) as XKB writes the core mapping.
    static constexpr std::uint16_t columns[] = {0u, 1u /*Shift*/, 0u, 0u, 128u /*Mod5*/, 129u};

    std::shared_ptr<Shared> shared;
    std::uint16_t           numLock = 16u;  // the modifier that holds Num Lock in the server's mapping (Mod2 if it cannot tell)

    // The locks the user's keyboard may have on: a grab is made for each combination, so Caps Lock or Num Lock do not hide it.
    [[nodiscard]] std::array<std::uint16_t, 4> locks() const {
        return {0u, 2u /*Lock*/, numLock, static_cast<std::uint16_t>(2u | numLock)};
    }
    std::thread reader;
    int         wake[2] = {-1, -1};

    bool start() {
        if (shared->connection)
            return true;
        auto& x          = Xcb::instance();
        int   screen     = 0;
        auto* connection = x.connect(nullptr, &screen);
        if (!connection || x.hasError(connection) || pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) {
            if (connection)
                x.disconnect(connection);
            return false;
        }
        auto iterator = x.roots(x.setup(connection));
        for (int index = 0; index < screen && iterator.remaining > 0; ++index)
            x.nextScreen(&iterator);
        if (iterator.remaining <= 0) {
            x.disconnect(connection);
            ::close(wake[0]);
            ::close(wake[1]);
            return false;
        }
        shared->connection = connection;
        shared->root       = static_cast<const Xcb::Screen*>(iterator.data)->root;
        if (const auto mask = modifierOf(0xFF7F /*Num_Lock*/))
            numLock = mask;
        shared->numLock = numLock;
        reader          = std::thread([state = shared, fd = x.fileDescriptor(connection), stopFd = wake[0]] {
            run(state, fd, stopFd);
        });
        return true;
    }
    void stop() noexcept {
        if (!shared->connection)
            return;
        shared->stopping = true;
        const char byte  = 0;
        if (::write(wake[1], &byte, 1) < 0) { }  // the reader also wakes every 250 ms
        if (reader.joinable())
            reader.join();
        auto& x = Xcb::instance();
        {
            std::lock_guard lock(shared->mutex);
            ungrab(shared->grabs);
            shared->grabs.clear();
            x.disconnect(std::exchange(shared->connection, nullptr));
        }
        ::close(wake[0]);
        ::close(wake[1]);
    }

    /// The key and modifiers that type the shortcut's key: its keycode, and the column of the keyboard mapping where its keysym
    /// is (Shift for plus on a US keyboard, AltGr where it needs it). Called with the mutex held.
    std::optional<Grab> resolve(const Shortcut& shortcut) {
        auto&      x      = Xcb::instance();
        const auto keysym = keysymOf(shortcut.key);
        if (!keysym)
            return std::nullopt;
        constexpr std::uint8_t first = 8, count = 248;  // the keycodes X allows
        auto*                  reply = x.mappingReply(shared->connection, x.mapping(shared->connection, first, count), nullptr);
        if (!reply)
            return std::nullopt;
        std::optional<Grab> found;
        const auto*         keysyms = x.mappingKeysyms(reply);
        const auto          length  = x.mappingLength(reply);
        const auto          width   = reply->keysymsPerKeycode;
        for (int column = 0; column < static_cast<int>(std::size(columns)) && column < width && !found; ++column) {
            if (column == 2 || column == 3)
                continue;  // the second group, which no modifier chooses
            for (int index = 0; index + column < length && !found; index += width) {
                auto value = keysyms[index + column];
                // An uppercase letter is typed by Shift with the key whose first column is its lowercase.
                if (value == keysym || (column == 0 && keysym >= 'a' && keysym <= 'z' && value == keysym - 32u))
                    found = Grab{static_cast<std::uint8_t>(first + index / width), static_cast<std::uint16_t>(modifierMask(shortcut) | columns[column])};
            }
        }
        std::free(reply);
        return found;
    }

    /// The modifier mask (1 << index) whose keys include the key of keysym, 0 when none does.
    std::uint16_t modifierOf(std::uint32_t keysym) {
        auto&                     x = Xcb::instance();
        std::vector<std::uint8_t> codes;
        constexpr std::uint8_t    first = 8, count = 248;
        if (auto* reply = x.mappingReply(shared->connection, x.mapping(shared->connection, first, count), nullptr)) {
            const auto* keysyms = x.mappingKeysyms(reply);
            const auto  length  = x.mappingLength(reply);
            const auto  width   = reply->keysymsPerKeycode;
            for (int index = 0; width && index < length; ++index)
                if (keysyms[index] == keysym)
                    codes.push_back(static_cast<std::uint8_t>(first + index / width));
            std::free(reply);
        }
        std::uint16_t mask = 0;
        if (auto* reply = x.modifiersReply(shared->connection, x.modifiers(shared->connection), nullptr)) {
            const auto* keycodes = x.modifiersKeycodes(reply);
            for (int modifier = 0; modifier < 8; ++modifier)
                for (int slot = 0; slot < reply->keycodesPerModifier; ++slot) {
                    const auto code = keycodes[modifier * reply->keycodesPerModifier + slot];
                    if (code && std::ranges::find(codes, code) != codes.end())
                        mask = static_cast<std::uint16_t>(mask | (1u << modifier));
                }
            std::free(reply);
        }
        return mask;
    }

    // Called with the mutex held.
    bool grab(const std::vector<Grab>& grabs) {
        auto& x       = Xcb::instance();
        bool  refused = false;
        for (const auto& item : grabs)
            for (const auto lock : locks()) {
                // BadAccess: another client holds the key.
                if (auto* error = x.requestCheck(
                        shared->connection,
                        x.grabKey(shared->connection, 0, shared->root, static_cast<std::uint16_t>(item.modifiers | lock), item.code, 1, 1))) {
                    std::free(error);
                    refused = true;
                }
            }
        return !refused;
    }
    void ungrab(const std::vector<Grab>& grabs) {
        auto& x = Xcb::instance();
        for (const auto& item : grabs)
            for (const auto lock : locks())
                if (auto* error = x.requestCheck(shared->connection,
                                                 x.ungrabKey(shared->connection, item.code, shared->root, static_cast<std::uint16_t>(item.modifiers | lock))))
                    std::free(error);
    }

    static void run(std::shared_ptr<Shared> state, int connection, int stopFd) noexcept {
        auto& x = Xcb::instance();
        while (!state->stopping) {
            // The events already read (by a request's reply) first, then whatever the connection brings.
            std::vector<std::size_t> pressed;
            std::uint64_t            generation = 0;
            {
                std::lock_guard lock(state->mutex);
                generation = state->generation;
                while (state->connection) {
                    auto* event = static_cast<Xcb::KeyEvent*>(x.pollEvent(state->connection));
                    if (!event)
                        break;
                    if ((event->responseType & 0x7F) == 2 /*KeyPress*/) {
                        // The modifiers a shortcut may hold, without the locks (Caps Lock, and Num Lock where this server puts it).
                        const auto relevant  = static_cast<std::uint16_t>((1u | 4u | 8u | 64u | 128u) & ~static_cast<unsigned>(state->numLock));
                        const auto modifiers = static_cast<std::uint16_t>(event->state & relevant);
                        for (std::size_t index = 0; index < state->grabs.size(); ++index)
                            if (state->grabs[index].code == event->detail && (state->grabs[index].modifiers & relevant) == modifiers)
                                pressed.push_back(index);
                    }
                    std::free(event);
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
            pollfd watched[] = {
                {connection, POLLIN, 0},
                {    stopFd, POLLIN, 0}
            };
            if (::poll(watched, 2, 250) < 0)
                continue;
            if (watched[1].revents & POLLIN) {
                char drained[64];
                while (::read(stopFd, drained, sizeof(drained)) > 0) { }
            }
        }
    }
};

}  // namespace webfront::frontend::detail::x11
#endif
