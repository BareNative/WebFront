// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: Control of an embedded window (geometry, state, menus, tray) as each toolkit allows it, and its persisted placement (ADR-020).
// Thread: ui-loop | Alloc: unrestricted
// LLM: public contract; call a WindowControl on the interface thread only, and treat `unsupported` as a normal answer

#pragma once

#include "../tooling/Logger.hpp"
#include "../utils/Json.hpp"
#include "UIExecutor.hpp"
#include "Window.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace webfront::frontend {

/// @brief Why an operation on the window did nothing.
enum class WindowFailure {
    unsupported,  ///< The toolkit, the display server or the window mode cannot do it.
    notEmbedded,  ///< The caller is not the view of the window (window service).
    notOpen,      ///< No window yet.
    closed,       ///< The window is gone.
    wrongThread,  ///< Not called on the interface thread.
    invalid,      ///< Arguments refused: a menu or a shortcut that cannot be built, a size that is not positive.
    failed,       ///< The system refused.
};

[[nodiscard]] constexpr std::string_view describe(WindowFailure failure) noexcept {
    switch (failure) {
        case WindowFailure::unsupported:
            return "unsupported";
        case WindowFailure::notEmbedded:
            return "notEmbedded";
        case WindowFailure::notOpen:
            return "notOpen";
        case WindowFailure::closed:
            return "closed";
        case WindowFailure::wrongThread:
            return "wrongThread";
        case WindowFailure::invalid:
            return "invalid";
        case WindowFailure::failed:
            return "failed";
    }
    return "failed";
}

using WindowStatus = std::expected<void, WindowFailure>;

/// @brief Where the window is and in which state. The units are those of the toolkit and round-trip on the same machine:
/// pixels of the outer window on Windows, points of the window's frame (origin at the top left of the primary screen) on
/// macOS, device pixels of the position and GTK's logical size under X11.
struct WindowPlacement {
    /// Absent when the system does not tell where a window is (Wayland).
    std::optional<int> x{};
    std::optional<int> y{};
    int                width{0};
    int                height{0};
    bool               maximized{false};
    bool               fullscreen{false};
    bool               minimized{false};

    [[nodiscard]] bool operator==(const WindowPlacement&) const = default;
};

/// The longest title a window takes, in bytes of UTF-8.
inline constexpr std::size_t maximumTitleSize = 1024;

/// @brief Whether a window can take this title: well-formed UTF-8 of at most maximumTitleSize bytes with no control
/// character (a title is one line, and the toolkits read it up to its first NUL).
[[nodiscard]] constexpr bool validTitle(std::string_view title) noexcept {
    if (title.size() > maximumTitleSize)
        return false;
    for (std::size_t at = 0; at < title.size();) {
        const auto lead = static_cast<unsigned char>(title[at]);
        if (lead < 0x80) {
            if (lead < 0x20 || lead == 0x7F)
                return false;
            ++at;
            continue;
        }
        const std::size_t length = lead >= 0xC2 && lead <= 0xDF ? 2 : lead >= 0xE0 && lead <= 0xEF ? 3 : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
        if (length == 0 || title.size() - at < length)
            return false;
        char32_t point = lead & (0xFFU >> (length + 1));
        for (std::size_t next = 1; next < length; ++next) {
            const auto byte = static_cast<unsigned char>(title[at + next]);
            if ((byte & 0xC0U) != 0x80U)
                return false;
            point = (point << 6) | (byte & 0x3FU);
        }
        // Overlong forms, surrogates, what is beyond Unicode, and the C1 controls.
        if (point < (length == 3 ? 0x800U : length == 4 ? 0x10000U : 0x80U) || (point >= 0xD800 && point <= 0xDFFF) || point > 0x10FFFF || point < 0xA0)
            return false;
        at += length;
    }
    return true;
}

/// A screen, or the part of it windows may use, in the units of WindowPlacement.
struct ScreenArea {
    int x{0};
    int y{0};
    int width{0};
    int height{0};

    [[nodiscard]] bool operator==(const ScreenArea&) const = default;
};

/// @brief What this window can do; an operation whose flag is false answers `unsupported`.
struct WindowFeatures {
    bool position{false};
    bool size{false};
    bool maximize{false};
    bool fullscreen{false};
    bool minimize{false};
    bool alwaysOnTop{false};
    bool minimumSize{false};
    bool menu{false};
    bool contextMenu{false};
    bool tray{false};
    bool globalShortcuts{false};
    bool title{false};
    bool screens{false};
    bool fileDialogs{false};

    [[nodiscard]] std::vector<std::string> names() const {
        std::vector<std::string> result;
        const auto               add = [&](bool present, const char* name) {
            if (present)
                result.emplace_back(name);
        };
        add(position, "position");
        add(size, "size");
        add(maximize, "maximize");
        add(fullscreen, "fullscreen");
        add(minimize, "minimize");
        add(alwaysOnTop, "alwaysOnTop");
        add(minimumSize, "minimumSize");
        add(menu, "menu");
        add(contextMenu, "contextMenu");
        add(tray, "tray");
        add(globalShortcuts, "globalShortcuts");
        add(title, "title");
        add(screens, "screens");
        add(fileDialogs, "fileDialogs");
        return result;
    }
};

// Declared in Window.hpp, which ViewOptions needs.
using webfront::Menu;
using webfront::MenuItem;

/// @brief Where a selection comes from.
enum class MenuSource { application, context, tray, global };

/// @brief An icon in the notification area. The icon file is chosen by C++ only (a page never names a path).
struct Tray {
    std::string           title{};  ///< Shown instead of an icon on macOS; Windows has no title.
    std::string           tooltip{};
    std::filesystem::path icon{};   ///< `.ico` on Windows, any image NSImage reads on macOS; empty keeps a default.
    Menu                  menu{};
};

/// @brief A shortcut that the system delivers to the application whichever program has the keyboard: id is what the
/// handler of setGlobalShortcuts() receives, shortcut is written as for a menu item.
struct GlobalShortcut {
    std::string id{};
    std::string shortcut{};
};

/// @brief A kind of file that a file dialog offers: a name the user reads and the extensions it covers, without their dot
/// ("png").
struct FileFilter {
    std::string              name{};
    std::vector<std::string> extensions{};
};

/// @brief A file dialog of the system, asked by C++ only: a page never asks for one through this, and never reads the paths.
struct FileDialog {
    /// `open` chooses one existing file, `openMany` one or more, `folder` one existing folder, `save` the file to write
    /// (the system asks before it lets an existing one be replaced).
    enum class Kind { open, openMany, folder, save };

    Kind                    kind{Kind::open};
    std::string             title{};          ///< Empty keeps the system's title. Some systems show none.
    std::vector<FileFilter> filters{};        ///< The kinds of files offered, the first one selected; none offers every file. Not for `folder`.
    std::filesystem::path   directory{};      ///< The absolute folder shown first; empty lets the system choose (often the last one used).
    std::string             suggestedName{};  ///< The file name proposed by `save`; no other kind takes one.
};

inline constexpr std::size_t maximumFileFilters      = 32;
inline constexpr std::size_t maximumFilterExtensions = 32;
inline constexpr std::size_t maximumExtensionSize    = 16;
inline constexpr std::size_t maximumSuggestedName    = 255;

/// @brief Whether a file dialog can be shown as described: one line of text for the title and the names, extensions of
/// ASCII letters and digits, an absolute folder, and a suggested name that is a file name and not a path.
[[nodiscard]] inline bool validFileDialog(const FileDialog& dialog) {
    if (!validTitle(dialog.title) || dialog.filters.size() > maximumFileFilters)
        return false;
    if (dialog.kind == FileDialog::Kind::folder && !dialog.filters.empty())
        return false;
    for (const auto& filter : dialog.filters) {
        if (filter.name.empty() || !validTitle(filter.name) || filter.name.contains('|'))
            return false;
        if (filter.extensions.empty() || filter.extensions.size() > maximumFilterExtensions)
            return false;
        for (const auto& extension : filter.extensions)
            if (extension.empty() || extension.size() > maximumExtensionSize || !std::ranges::all_of(extension, [](unsigned char letter) {
                    return std::isalnum(letter) != 0;
                }))
                return false;
    }
    if (!dialog.directory.empty() && !dialog.directory.is_absolute())
        return false;
    const auto& name = dialog.suggestedName;
    if (name.empty())
        return true;
    return dialog.kind == FileDialog::Kind::save && name.size() <= maximumSuggestedName && validTitle(name) && name.find_first_of("/\\:") == std::string::npos
           && name != "." && name != "..";
}

/// @brief A keyboard shortcut of a menu item, e.g. "Ctrl+Shift+S", "CmdOrCtrl+Q" or "F5".
struct Shortcut {
    bool        control{false};
    bool        alt{false};
    bool        shift{false};
    bool        meta{false};
    std::string key{};  ///< A lowercase letter, a digit, a punctuation character, "f1" to "f12" or a name (see parseShortcut).

    [[nodiscard]] bool operator==(const Shortcut&) const = default;
};

/// @brief Reads a shortcut: modifiers (Ctrl, Alt, Shift, Meta, CmdOrCtrl) then a key, joined with "+". A key that types
/// text needs a modifier other than Shift. Named keys: Enter, Escape, Delete, Space, Tab, Up, Down, Left, Right, Plus.
[[nodiscard]] inline std::optional<Shortcut> parseShortcut(std::string_view text) {
#if defined(__APPLE__)
    constexpr bool apple = true;
#else
    constexpr bool apple = false;
#endif
    Shortcut result;
    while (!text.empty()) {
        const auto  plus = text.find('+');
        std::string token(text.substr(0, plus));
        std::ranges::transform(token, token.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        const bool last = plus == std::string_view::npos;
        text.remove_prefix(last ? text.size() : plus + 1);
        if (!last) {
            if (text.empty())
                return std::nullopt;
            if (token == "ctrl" || token == "control")
                result.control = true;
            else if (token == "alt" || token == "option")
                result.alt = true;
            else if (token == "shift")
                result.shift = true;
            else if (token == "meta" || token == "cmd" || token == "super")
                result.meta = true;
            else if (token == "cmdorctrl")
                (apple ? result.meta : result.control) = true;
            else
                return std::nullopt;
            continue;
        }
        bool function = false;
        if (token.size() > 1 && token[0] == 'f') {
            int        number = 0;
            const auto end    = token.data() + token.size();
            const auto parsed = std::from_chars(token.data() + 1, end, number);
            function          = parsed.ec == std::errc{} && parsed.ptr == end && number >= 1 && number <= 12;
        }
        static constexpr std::string_view names[]   = {"enter", "escape", "delete", "space", "tab", "up", "down", "left", "right", "plus"};
        const bool                        named     = std::ranges::find(names, token) != std::end(names);
        const bool                        character = token.size() == 1 && token[0] > ' ' && token[0] < 127;
        if (!function && !named && !character)
            return std::nullopt;
        if (!function && !result.control && !result.alt && !result.meta)
            return std::nullopt;
        result.key = std::move(token);
    }
    if (result.key.empty())
        return std::nullopt;
    return result;
}

namespace detail {
inline constexpr std::size_t maximumMenuItems = 512;
inline constexpr std::size_t maximumMenuDepth = 4;

inline bool validMenuLevel(const Menu& menu, std::set<std::string>& ids, std::size_t& count, std::size_t depth) {
    if (depth > maximumMenuDepth)
        return false;
    for (const auto& item : menu) {
        if (++count > maximumMenuItems)
            return false;
        if (item.separator)
            continue;
        if (item.label.empty())
            return false;
        if (!item.items.empty()) {
            if (!item.shortcut.empty() || !validMenuLevel(item.items, ids, count, depth + 1))
                return false;
            continue;
        }
        if (item.id.empty() || !ids.insert(item.id).second)
            return false;
        if (!item.shortcut.empty() && !parseShortcut(item.shortcut))
            return false;
    }
    return true;
}
}  // namespace detail

/// @brief Whether every native toolkit can be given this menu: labels, unique ids for the items that can be chosen, shortcuts
/// that parse, at most 512 items and 4 levels.
[[nodiscard]] inline bool validMenu(const Menu& menu) {
    std::set<std::string> ids;
    std::size_t           count = 0;
    return detail::validMenuLevel(menu, ids, count, 1);
}

/// @brief The menu with everything under a disabled submenu disabled too: no toolkit keeps the items (and their shortcuts)
/// of a greyed submenu from being chosen by itself.
[[nodiscard]] inline Menu withInheritedState(Menu menu, bool enabled = true) {
    for (auto& item : menu) {
        item.enabled = item.enabled && enabled;
        item.items   = withInheritedState(std::move(item.items), item.enabled);
    }
    return menu;
}

/// @brief The items that can be chosen, in the order a native menu is built: their position is the native identifier.
[[nodiscard]] inline std::vector<const MenuItem*> menuLeaves(const Menu& menu) {
    std::vector<const MenuItem*> leaves;
    const auto                   visit = [&leaves](const auto& self, const Menu& level) -> void {
        for (const auto& item : level) {
            if (item.separator)
                continue;
            if (item.items.empty())
                leaves.push_back(&item);
            else
                self(self, item.items);
        }
    };
    visit(visit, menu);
    return leaves;
}

/**
 * @brief The window of an embedded frontend, as its toolkit lets it be controlled. Every member is called on the interface
 * thread (UIExecutor). What a toolkit cannot do answers `unsupported`; features() tells it beforehand.
 */
class WindowControl {
public:
    using Selected = std::function<void(const std::string&)>;
    using Closed   = std::function<void(std::optional<std::string>)>;
    /// What a file dialog answers: the absolute paths chosen, none when it was dismissed.
    using FilesChosen = std::function<void(std::vector<std::filesystem::path>)>;

    WindowControl()                                = default;
    WindowControl(const WindowControl&)            = delete;
    WindowControl& operator=(const WindowControl&) = delete;
    virtual ~WindowControl()                       = default;

    [[nodiscard]] virtual WindowFeatures                                features()  = 0;
    [[nodiscard]] virtual std::expected<WindowPlacement, WindowFailure> placement() = 0;
    /// The placement to restore in another session: the geometry of the window when it is neither maximized nor full screen,
    /// with the flags of its state.
    [[nodiscard]] virtual std::expected<WindowPlacement, WindowFailure> restorablePlacement() {
        return placement();
    }
    virtual WindowStatus move(int, int) {
        return unsupported();
    }
    virtual WindowStatus resize(int, int) {
        return unsupported();
    }
    virtual WindowStatus setMaximized(bool) {
        return unsupported();
    }
    virtual WindowStatus setFullscreen(bool) {
        return unsupported();
    }
    virtual WindowStatus minimize() {
        return unsupported();
    }
    virtual WindowStatus setAlwaysOnTop(bool) {
        return unsupported();
    }
    /// 0 leaves that side to the toolkit.
    virtual WindowStatus setMinimumSize(int, int) {
        return unsupported();
    }
    /// The title of the window as the system holds it.
    [[nodiscard]] virtual std::expected<std::string, WindowFailure> title() {
        return std::unexpected(WindowFailure::unsupported);
    }
    /// Replaces the title of the window; `invalid` for a title that validTitle() refuses.
    virtual WindowStatus setTitle(std::string_view) {
        return unsupported();
    }
    /// The part of each screen windows may use (without the system's bars where the toolkit tells it), in the units of
    /// placement() and move(): a window is placed on a screen with a position inside its area. `unsupported` where the system
    /// does not tell where a window is (Wayland).
    [[nodiscard]] virtual std::expected<std::vector<ScreenArea>, WindowFailure> screenAreas() {
        return std::unexpected(WindowFailure::unsupported);
    }
    /// Replaces the application menu; an empty menu removes it. `selected` runs on the interface thread.
    virtual WindowStatus setMenu(const Menu&, Selected) {
        return unsupported();
    }
    /// Replaces the notification area icon; nothing removes it. `selected` runs on the interface thread.
    virtual WindowStatus setTray(const std::optional<Tray>&, Selected) {
        return unsupported();
    }
    /// Replaces the global shortcuts of the application (an empty list removes them); ailed, with the former ones kept,
    /// when the system refuses one (another program holds it). selected runs on the interface thread with the id.
    virtual WindowStatus setGlobalShortcuts(const std::vector<GlobalShortcut>&, Selected) {
        return unsupported();
    }
    /// Chooses an item of the application or tray menu as the user would, through the native menu (automation and tests).
    virtual WindowStatus activate(MenuSource, std::string_view) {
        return unsupported();
    }
    /// Shows a context menu at a point of the page (CSS pixels from its top left corner). `closed` runs once on the interface
    /// thread with the chosen id, or nothing when the menu was dismissed; it may run before this returns.
    WindowStatus showContextMenu(const Menu& menu, int x, int y, Closed closed) {
        if (menu.empty() || !validMenu(menu))
            return std::unexpected(WindowFailure::invalid);
        if (answerContextMenu) {
            closed(answerContextMenu(menu));
            return {};
        }
        return popUp(menu, x, y, std::move(closed));
    }

    /// Test injection (ViewOptions::answerContextMenu): chooses in a context menu instead of showing it.
    std::function<std::optional<std::string>(const Menu&)> answerContextMenu{};

    /// Shows a file dialog of the system over this window. `chosen` runs once on the interface thread with the paths, or
    /// with none when the dialog was dismissed or its window closed first; it may run before this returns. The paths go to
    /// C++ only: what the page learns of them is the application's decision.
    WindowStatus showFileDialog(const FileDialog& dialog, FilesChosen chosen) {
        if (!chosen || !validFileDialog(dialog))
            return std::unexpected(WindowFailure::invalid);
        if (answerFileDialog) {
            chosen(answerFileDialog(dialog));
            return {};
        }
        return runFileDialog(dialog, std::move(chosen));
    }

    /// Test injection (ViewOptions::answerFileDialog): chooses in a file dialog instead of showing it.
    std::function<std::vector<std::filesystem::path>(const FileDialog&)> answerFileDialog{};

protected:
    virtual WindowStatus popUp(const Menu&, int, int, Closed) {
        return unsupported();
    }
    virtual WindowStatus runFileDialog(const FileDialog&, FilesChosen) {
        return unsupported();
    }
    static WindowStatus unsupported() {
        return std::unexpected(WindowFailure::unsupported);
    }

    // The global shortcuts in force, for the implementations: their order is the index the system reports.
    std::vector<GlobalShortcut> globals;
    Selected                    globalSelected;
    /// Runs the handler of the global shortcut at index.
    void fireGlobal(std::size_t index) noexcept {
        if (index >= globals.size() || !globalSelected)
            return;
        try {
            // Copies: the handler may replace the shortcuts.
            const auto id      = globals[index].id;
            const auto handler = globalSelected;
            handler(id);
        } catch (...) {
            try {
                log::error("WebFront: a global shortcut handler failed");
            } catch (...) { }
        }
    }
    /// activate(MenuSource::global, id): runs the handler as the key would.
    WindowStatus activateGlobal(std::string_view id) {
        const auto found = std::ranges::find(globals, id, &GlobalShortcut::id);
        if (found == globals.end())
            return std::unexpected(WindowFailure::invalid);
        fireGlobal(static_cast<std::size_t>(found - globals.begin()));
        return {};
    }
};

/// @brief Whether every toolkit can be given these global shortcuts: at most 64, unique ids, and shortcuts that parse, each
/// combination once (two ids on one key would both run on every press under X11, and be refused elsewhere).
[[nodiscard]] inline bool validGlobalShortcuts(const std::vector<GlobalShortcut>& shortcuts) {
    std::set<std::string> ids;
    std::vector<Shortcut> keys;
    if (shortcuts.size() > 64)
        return false;
    return std::ranges::all_of(shortcuts, [&](const GlobalShortcut& item) {
        const auto key = parseShortcut(item.shortcut);
        if (item.id.empty() || !ids.insert(item.id).second || !key || std::ranges::find(keys, *key) != keys.end())
            return false;
        keys.push_back(*key);
        return true;
    });
}

namespace detail {
class WindowControlShared {
public:
    /// `owner` is the loop of the window when it is not the one its references were made with.
    void publish(WindowControl& value, std::optional<UIExecutor> owner = std::nullopt) {
        std::lock_guard lock(mutex);
        control   = &value;
        published = true;
        loop      = std::move(owner);
    }
    void retract() noexcept {
        std::lock_guard lock(mutex);
        control = nullptr;
    }
    [[nodiscard]] std::expected<WindowControl*, WindowFailure> get(const UIExecutor& executor) const {
        WindowControl*            value = nullptr;
        std::optional<UIExecutor> owner;
        {
            std::lock_guard lock(mutex);
            if (!control)
                return std::unexpected(published ? WindowFailure::closed : WindowFailure::notOpen);
            value = control;
            owner = loop;
        }
        if (!(owner ? *owner : executor).onUIThread())
            return std::unexpected(WindowFailure::wrongThread);
        return value;
    }

private:
    mutable std::mutex        mutex;
    WindowControl*            control{nullptr};
    bool                      published{false};
    std::optional<UIExecutor> loop;
};
}  // namespace detail

/// @brief Handle to the WindowControl of a frontend, as NativeWindow is to its window: cheap to copy, answers only on the
/// interface thread while the window exists. A default-constructed one is `unsupported`.
class WindowControlRef {
    std::weak_ptr<detail::WindowControlShared> shared;
    UIExecutor                                 executor;

public:
    WindowControlRef() = default;
    WindowControlRef(std::weak_ptr<detail::WindowControlShared> value, UIExecutor uiExecutor) : shared(std::move(value)), executor(std::move(uiExecutor)) { }

    /// Valid inside the interface-thread operation that asked for it; never keep it.
    [[nodiscard]] std::expected<WindowControl*, WindowFailure> get() const {
        const auto state = shared.lock();
        if (!state)
            return std::unexpected(WindowFailure::unsupported);
        return state->get(executor);
    }
};

/// @brief The frontend's side: publishes the control of the window it created and retracts it before it dies.
class WindowControlHost {
    std::shared_ptr<detail::WindowControlShared> shared{std::make_shared<detail::WindowControlShared>()};
    UIExecutor                                   executor;

public:
    explicit WindowControlHost(UIExecutor uiExecutor) : executor(std::move(uiExecutor)) { }
    [[nodiscard]] WindowControlRef control() const {
        return WindowControlRef{shared, executor};
    }
    void publish(WindowControl& value) {
        shared->publish(value);
    }
    void retract() noexcept {
        shared->retract();
    }
};

template <typename Tag>
[[nodiscard]] WindowControlHost& windowControlHostOf() {
    static WindowControlHost host{uiExecutorHostOf<Tag>().executor()};
    return host;
}

/// @brief Keeps a handler of closed secondary windows registered for as long as it lives (SecondaryWindowControls::whenClosed).
/// Destroying it removes the handler and waits for a call of it that is running on another thread; destroyed inside that
/// call, it only removes it. A default-constructed one holds nothing.
class WindowClosedSubscription {
    struct State {
        std::recursive_mutex mutex;  // held while the handler runs
        // Shared with the call that runs it: a handler that ends its own subscription stays alive until it returns.
        std::shared_ptr<const std::function<void(const std::string&)>> handler;
    };
    std::shared_ptr<State> state;
    friend class SecondaryWindowControls;
    explicit WindowClosedSubscription(std::shared_ptr<State> value) : state(std::move(value)) { }

public:
    WindowClosedSubscription()                                    = default;
    WindowClosedSubscription(WindowClosedSubscription&&) noexcept = default;
    WindowClosedSubscription& operator=(WindowClosedSubscription&& other) noexcept {
        if (this != &other) {
            reset();
            state = std::move(other.state);
        }
        return *this;
    }
    ~WindowClosedSubscription() {
        reset();
    }
    void reset() noexcept {
        if (!state)
            return;
        {
            std::lock_guard lock(state->mutex);
            state->handler = nullptr;
        }
        state.reset();
    }
    [[nodiscard]] explicit operator bool() const noexcept {
        return static_cast<bool>(state);
    }
};

/// @brief The controls of the secondary windows of a frontend, by the page they show (the string given to
/// openSecondaryWindow()). A reference follows the page: it answers `notOpen` before its window first opens, `closed` once it
/// closed, and the next window of that page again.
class SecondaryWindowControls {
    mutable std::mutex                                                               mutex;
    std::map<std::string, std::shared_ptr<detail::WindowControlShared>, std::less<>> windows;
    std::map<std::string, const WindowControl*, std::less<>>                         owners;
    std::vector<std::weak_ptr<WindowClosedSubscription::State>>                      listeners;
    UIExecutor                                                                       executor;

    std::shared_ptr<detail::WindowControlShared> entry(std::string_view page) {
        auto found = windows.find(page);
        if (found == windows.end())
            found = windows.emplace(std::string(page), std::make_shared<detail::WindowControlShared>()).first;
        return found->second;
    }

public:
    explicit SecondaryWindowControls(UIExecutor uiExecutor) : executor(std::move(uiExecutor)) { }

    [[nodiscard]] WindowControlRef control(std::string_view page) {
        std::lock_guard lock(mutex);
        return WindowControlRef{entry(page), executor};
    }
    /// Whether a window of `page` was opened, or asked for with control().
    [[nodiscard]] bool knows(std::string_view page) const {
        std::lock_guard lock(mutex);
        return windows.contains(page);
    }
    /// The window of `page` was created with `control`; `loop` when its interface loop is not the one of the others.
    void publish(std::string_view page, WindowControl& control, std::optional<UIExecutor> loop = std::nullopt) {
        std::lock_guard lock(mutex);
        entry(page)->publish(control, std::move(loop));
        owners.insert_or_assign(std::string(page), &control);
    }
    /// The window of `page` that had `control` is closing; a newer window of that page, opened meanwhile, stays published.
    /// The handlers of whenClosed() are told once per window, on the calling (interface) thread.
    void retract(std::string_view page, const WindowControl& control) noexcept {
        std::vector<std::shared_ptr<WindowClosedSubscription::State>> told;
        {
            std::lock_guard lock(mutex);
            const auto      owner = owners.find(page);
            if (owner == owners.end() || owner->second != &control)
                return;
            owners.erase(owner);
            if (const auto found = windows.find(page); found != windows.end())
                found->second->retract();
            try {
                // The subscriptions that ended are forgotten here.
                std::erase_if(listeners, [&](const auto& listener) {
                    auto state = listener.lock();
                    if (!state)
                        return true;
                    told.push_back(std::move(state));
                    return false;
                });
            } catch (...) {  // out of memory: nobody is told, the window is retracted all the same
                told.clear();
            }
        }
        // Each handler apart: one that throws does not keep the others from being told.
        for (const auto& state : told) {
            try {
                std::lock_guard running(state->mutex);
                if (const auto handler = state->handler)
                    (*handler)(std::string(page));
            } catch (const std::exception& error) {
                log::error("A handler of closed windows failed: {}", error.what());
            } catch (...) {
                log::error("A handler of closed windows failed");
            }
        }
    }

    /// Calls `handler` with the page of each secondary window that closes from now on (by its user, by requestClose(page) or
    /// with the first window), on the interface thread, for as long as the returned subscription lives.
    [[nodiscard]] WindowClosedSubscription whenClosed(std::function<void(const std::string&)> handler) {
        auto state     = std::make_shared<WindowClosedSubscription::State>();
        state->handler = std::make_shared<const std::function<void(const std::string&)>>(std::move(handler));
        std::lock_guard lock(mutex);
        listeners.push_back(state);
        return WindowClosedSubscription{std::move(state)};
    }
    /// Tells the handler of `subscription`, made by another SecondaryWindowControls, of the windows that close here too.
    void alsoTell(const WindowClosedSubscription& subscription) {
        if (!subscription.state)
            return;
        std::lock_guard lock(mutex);
        listeners.push_back(subscription.state);
    }
};

template <typename Tag>
[[nodiscard]] SecondaryWindowControls& secondaryWindowControlsOf() {
    static SecondaryWindowControls controls{uiExecutorHostOf<Tag>().executor()};
    return controls;
}

/// @brief Publishes a control for the time of a scope.
class PublishedWindowControl {
    WindowControlHost& host;

public:
    PublishedWindowControl(WindowControlHost& value, WindowControl& control) : host(value) {
        host.publish(control);
    }
    PublishedWindowControl(const PublishedWindowControl&)            = delete;
    PublishedWindowControl& operator=(const PublishedWindowControl&) = delete;
    ~PublishedWindowControl() {
        host.retract();
    }
};

// --- Persisted placement -----------------------------------------------------------------------------------------------

/// @brief Whether `name` may name what an application keeps in its state folder: letters, digits, `.`, `_` and `-`, at
/// most 128 of them, not starting with a dot.
[[nodiscard]] inline bool validStateName(std::string_view name) {
    return !name.empty() && name.size() <= 128 && name.front() != '.' && std::ranges::all_of(name, [](unsigned char c) {
        return std::isalnum(c) || c == '.' || c == '_' || c == '-';
    });
}

/// @brief The folder where an application keeps its state between sessions: `chosen`, or the user's state folder of the
/// platform when it is empty. Empty when the platform names none.
[[nodiscard]] inline std::filesystem::path stateDirectory(std::filesystem::path chosen = {}) {
    auto directory = std::move(chosen);
    if (directory.empty()) {
#if defined(_WIN32)
        std::wstring buffer(32768, L'\0');  // the longest value Windows keeps; too large for the stack
        const auto   length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length > 0 && length < buffer.size()) {
            buffer.resize(length);
            directory = std::filesystem::path(buffer) / "webfront";
        }
#elif defined(__APPLE__)
        if (const auto* home = std::getenv("HOME"); home && *home)
            directory = std::filesystem::path(home) / "Library" / "Application Support" / "webfront";
#else
        if (const auto* state = std::getenv("XDG_STATE_HOME"); state && std::filesystem::path(state).is_absolute())
            directory = std::filesystem::path(state) / "webfront";
        else if (const auto* home = std::getenv("HOME"); home && *home)
            directory = std::filesystem::path(home) / ".local" / "state" / "webfront";
#endif
    }
    return directory;
}

/// @brief Where the placement of a window with `WindowOptions::rememberAs` is kept; nothing without that name, with a name
/// that is not made of letters, digits, `.`, `_` and `-` (or starts with a dot), or without a folder to keep it in.
[[nodiscard]] inline std::optional<std::filesystem::path> placementFile(const WindowOptions& options) {
    const auto& name = options.rememberAs;
    if (!validStateName(name))
        return std::nullopt;
    const auto directory = stateDirectory(options.stateDirectory);
    if (directory.empty())
        return std::nullopt;
    return directory / (name + ".window.json");
}

[[nodiscard]] inline std::string encodePlacement(const WindowPlacement& placement) {
    std::string text   = "{";
    const auto  number = [&text](const char* key, int value) {
        text += std::string("\"") + key + "\":" + std::to_string(value) + ",";
    };
    if (placement.x && placement.y) {
        number("x", *placement.x);
        number("y", *placement.y);
    }
    number("width", placement.width);
    number("height", placement.height);
    number("maximized", placement.maximized ? 1 : 0);
    number("fullscreen", placement.fullscreen ? 1 : 0);
    text.back() = '}';
    return text;
}

/// Nothing for a text that is not a placement with a plausible size.
[[nodiscard]] inline std::optional<WindowPlacement> decodePlacement(std::string_view text) {
    try {
        WindowPlacement placement;
        json::Reader    reader(text);
        reader.object([&](const std::string& key) {
            const auto raw    = reader.rawValue();
            int        value  = 0;
            const auto parsed = std::from_chars(raw.data(), raw.data() + raw.size(), value);
            if (parsed.ec != std::errc{} || parsed.ptr != raw.data() + raw.size() || value < -1000000 || value > 1000000)
                return;
            if (key == "x")
                placement.x = value;
            else if (key == "y")
                placement.y = value;
            else if (key == "width")
                placement.width = value;
            else if (key == "height")
                placement.height = value;
            else if (key == "maximized")
                placement.maximized = value != 0;
            else if (key == "fullscreen")
                placement.fullscreen = value != 0;
        });
        reader.end();
        if (placement.width <= 0 || placement.height <= 0)
            return std::nullopt;
        if (!placement.x || !placement.y)
            placement.x = placement.y = std::nullopt;
        return placement;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

[[nodiscard]] inline std::optional<WindowPlacement> loadPlacement(const WindowOptions& options) {
    try {
        const auto file = placementFile(options);
        if (!file)
            return std::nullopt;
        std::ifstream input(*file, std::ios::binary);
        if (!input)
            return std::nullopt;
        std::string text(4096, '\0');
        input.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(input.gcount()));
        return decodePlacement(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

/// Keeps the placement for the next session; a failure is logged, never thrown (the window is closing).
inline void savePlacement(const WindowOptions& options, const WindowPlacement& placement) noexcept {
    try {
        const auto file = placementFile(options);
        if (!file || placement.width <= 0 || placement.height <= 0)
            return;
        auto kept = placement;
        // A maximized or full screen window does not tell where it was before: the last position kept stays.
        if (!kept.x && (kept.maximized || kept.fullscreen))
            if (const auto previous = loadPlacement(options)) {
                kept.x = previous->x;
                kept.y = previous->y;
            }
        std::filesystem::create_directories(file->parent_path());
        auto temporary = *file;
        temporary     += ".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output << encodePlacement(kept);
            if (!output.flush())
                throw std::runtime_error("cannot write the window placement");
        }
        std::filesystem::rename(temporary, *file);
    } catch (const std::exception& error) {
        try {
            log::warn("WebFront: the window placement was not saved: {}", error.what());
        } catch (...) { }
    }
}

/// The options of a window created with a saved placement: its size and state replace those asked for. The position is not
/// an option: the frontend applies it to the created window, when it is still on a screen (see reachable()).
[[nodiscard]] inline WindowOptions restoredOptions(WindowOptions options, const std::optional<WindowPlacement>& saved) {
    if (saved) {
        options.width      = saved->width;
        options.height     = saved->height;
        options.maximized  = saved->maximized;
        options.fullscreen = saved->fullscreen;
    }
    return options;
}

/// Whether a Linux session is a Wayland one, as Chromium decides when it picks its platform (XDG_SESSION_TYPE): there a
/// program can neither place nor read the position of its windows, even though an X server (XWayland) may be reachable.
[[nodiscard]] inline bool waylandSession(std::string_view sessionType) noexcept {
    return sessionType == "wayland";
}

/// Whether enough of a window at that position would be on one of the screens for the user to take hold of its title:
/// a placement saved with a screen that is gone is not applied.
[[nodiscard]] inline bool reachable(const WindowPlacement& placement, std::span<const ScreenArea> screens) {
    if (!placement.x || !placement.y)
        return false;
    constexpr int grip = 48;
    return std::ranges::any_of(screens, [&](const ScreenArea& screen) {
        const auto visible = std::min(*placement.x + placement.width, screen.x + screen.width) - std::max(*placement.x, screen.x);
        return visible >= std::min(grip, placement.width) && *placement.y >= screen.y - grip / 2 && *placement.y <= screen.y + screen.height - grip;
    });
}

}  // namespace webfront::frontend
