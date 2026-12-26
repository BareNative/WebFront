// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-23
//
// WebFront — services/preferences
// Role: Optional preferences service (ADR-020): what the page keeps between sessions is kept by C++ in one file, the same for every frontend and port.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional service; see docs/FRONTENDS.md, values are opaque text to C++, never a place for secrets

#pragma once

#include "../../frontend/WindowControl.hpp"
#include "../../utils/Json.hpp"
#include "../../WebFront.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace webfront::services {

/// @brief Why the preferences did not change.
enum class PreferenceFailure {
    notEmbedded,  ///< The caller is not the view of the window, and the application admits no other connection.
    invalid,      ///< A key that is not one line of 1 to 128 bytes of UTF-8, or a value that is not well-formed UTF-8.
    full,         ///< The value, the number of keys or their total size is over the limit.
    unavailable,  ///< No file to keep them in: an invalid name, or a platform that names no state folder.
    failed,       ///< The file could not be written; the preferences are as they were.
};

[[nodiscard]] constexpr std::string_view describe(PreferenceFailure failure) noexcept {
    switch (failure) {
        case PreferenceFailure::notEmbedded:
            return "notEmbedded";
        case PreferenceFailure::invalid:
            return "invalid";
        case PreferenceFailure::full:
            return "full";
        case PreferenceFailure::unavailable:
            return "unavailable";
        case PreferenceFailure::failed:
            return "failed";
    }
    return "failed";
}

/// @brief One change of the preferences, as PreferenceStore::subscribe() tells it.
struct PreferenceChange {
    std::string                key;
    std::optional<std::string> value;     ///< What is now kept under the key; nothing once it was removed.
    std::uint64_t              revision;  ///< Its number since the store was constructed: each change has the next one.
};

/// Keeps a handler of PreferenceStore::subscribe() while it lives.
using PreferenceSubscription = UISubscription;

/**
 * @brief Keys and their values, kept in one JSON file that is rewritten whole at each change (written beside, then renamed
 * over the file). The file is read once, when the store is constructed: a file that is absent, or is not an object of
 * strings within the limits, gives an empty store, and the first change replaces it. Every member may be called from any
 * thread; two processes that share a file each keep what they last read, and the last one to write wins.
 */
class PreferenceStore {
public:
    static constexpr std::size_t maximumKeySize   = 128;
    static constexpr std::size_t maximumValueSize = 64 * 1024;
    static constexpr std::size_t maximumEntries   = 1024;
    static constexpr std::size_t maximumTotalSize = 1024 * 1024;  ///< Of the keys and the values together, in bytes.

    /// The revision at which what was asked holds: that of the last change made, or the current one when nothing changed.
    using Status = std::expected<std::uint64_t, PreferenceFailure>;
    using Values = std::map<std::string, std::string, std::less<>>;

    /// `file` is where the preferences are kept; without one the store is empty and every change answers `unavailable`.
    explicit PreferenceStore(std::optional<std::filesystem::path> file) : path(std::move(file)) {
        if (path)
            values = read(*path);
    }

    /// The file of the preferences named `name` (validStateName()) in `directory`, or in the user's state folder of the
    /// platform when it is empty: the folder of the window placements.
    [[nodiscard]] static std::optional<std::filesystem::path> fileOf(std::string_view name, std::filesystem::path directory = {}) {
        if (!frontend::validStateName(name))
            return std::nullopt;
        directory = frontend::stateDirectory(std::move(directory));
        if (directory.empty())
            return std::nullopt;
        return directory / (std::string(name) + ".preferences.json");
    }

    [[nodiscard]] static bool validKey(std::string_view key) noexcept {
        return !key.empty() && key.size() <= maximumKeySize && frontend::validTitle(key);
    }

    [[nodiscard]] Values all() const {
        const std::scoped_lock lock{mutex};
        return values;
    }
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const {
        const std::scoped_lock lock{mutex};
        const auto             found = values.find(key);
        return found == values.end() ? std::nullopt : std::optional{found->second};
    }
    /// Keeps `value` under `key`; a value already kept as it is writes nothing.
    Status set(std::string_view key, std::string_view value) {
        if (!validKey(key) || !wellFormed(value))
            return std::unexpected(PreferenceFailure::invalid);
        if (value.size() > maximumValueSize)
            return std::unexpected(PreferenceFailure::full);
        return changed([&]() -> Status {
            const auto found = values.find(key);
            if (found != values.end() && found->second == value)
                return revision;
            if (found == values.end() && values.size() >= maximumEntries)
                return std::unexpected(PreferenceFailure::full);
            const auto before = found == values.end() ? 0 : key.size() + found->second.size();
            if (totalSize() - before + key.size() + value.size() > maximumTotalSize)
                return std::unexpected(PreferenceFailure::full);
            auto next = values;
            next.insert_or_assign(std::string(key), std::string(value));
            std::vector<PreferenceChange> changes;
            changes.push_back({std::string(key), std::string(value), 0});
            return commit(std::move(next), std::move(changes));
        });
    }
    /// Forgets `key`; a key that is not kept writes nothing.
    Status remove(std::string_view key) {
        return changed([&]() -> Status {
            const auto found = values.find(key);
            if (found == values.end())
                return revision;
            auto next = values;
            next.erase(next.find(key));
            std::vector<PreferenceChange> changes;
            changes.push_back({std::string(key), std::nullopt, 0});
            return commit(std::move(next), std::move(changes));
        });
    }
    /// Forgets every key: one change for each, in the order of the keys.
    Status clear() {
        return changed([&]() -> Status {
            if (values.empty())
                return revision;
            std::vector<PreferenceChange> changes;
            for (const auto& [key, value] : values)
                changes.push_back({key, std::nullopt, 0});
            return commit({}, std::move(changes));
        });
    }

    using Handler = std::function<void(const PreferenceChange&)>;
    /**
     * Calls `handler` with each change made from now on by set(), remove() and clear(), whoever calls them, in the order
     * of the changes and one at a time, for as long as the returned handle lives. It runs outside the lock of the store,
     * on a thread that changes the preferences: usually the one that made this change, before its call returns. It may read
     * and change them too; what it changes is told after the present change. Dropping the handle does not wait for a call
     * already under way on another thread.
     */
    [[nodiscard]] PreferenceSubscription subscribe(Handler handler) {
        auto added = std::make_shared<Subscriber>(std::move(handler));
        subscribers->add(added);
        return PreferenceSubscription{[known = std::weak_ptr(subscribers), added = std::weak_ptr(added)] {
            const auto subscriber = added.lock();
            if (!subscriber)
                return;
            subscriber->active = false;
            if (const auto list = known.lock())
                list->remove(subscriber);
        }};
    }

    /// The text of the file that keeps `entries`: one JSON object of strings, a key per line.
    [[nodiscard]] static std::string encode(const Values& entries) {
        std::string text = "{";
        for (const auto& [key, value] : entries)
            text += (text.size() > 1 ? ",\n" : "\n") + json::quote(key) + ":" + json::quote(value);
        return text += entries.empty() ? "}\n" : "\n}\n";
    }
    /// What a file's text keeps; nothing for a text that is not an object of strings within the limits.
    [[nodiscard]] static std::optional<Values> decode(std::string_view text) {
        try {
            Values       entries;
            std::size_t  total = 0;
            bool         valid = true;
            json::Reader reader(text);
            reader.object([&](const std::string& key) {
                auto value = reader.string();
                total     += key.size() + value.size();
                valid      = valid && validKey(key) && wellFormed(value) && value.size() <= maximumValueSize && total <= maximumTotalSize
                             && entries.size() < maximumEntries && entries.emplace(key, std::move(value)).second;
            });
            reader.end();
            if (!valid)
                return std::nullopt;
            return entries;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }

private:
    struct Subscriber {
        Handler           handler;
        std::atomic<bool> active{true};

        explicit Subscriber(Handler called) : handler(std::move(called)) { }
    };
    using Told = std::vector<std::shared_ptr<Subscriber>>;
    /// Apart from the store, which a handle may outlive.
    struct Subscribers {
        std::mutex mutex;
        Told       known;

        void add(std::shared_ptr<Subscriber> subscriber) {
            const std::scoped_lock lock{mutex};
            known.push_back(std::move(subscriber));
        }
        void remove(const std::shared_ptr<Subscriber>& subscriber) {
            const std::scoped_lock lock{mutex};
            std::erase(known, subscriber);
        }
        Told now() {
            const std::scoped_lock lock{mutex};
            return known;
        }
    };
    /// Changes made together, with who was subscribed when they were.
    struct Untold {
        std::vector<PreferenceChange> changes;
        Told                          told;
    };

    std::optional<std::filesystem::path> path;
    mutable std::mutex                   mutex;
    Values                               values;
    std::uint64_t                        revision{0};
    std::deque<Untold>                   untold;
    bool                                 telling{false};  ///< A thread is telling the changes: it takes those made meanwhile.
    std::shared_ptr<Subscribers>         subscribers = std::make_shared<Subscribers>();

    /// Runs `change` under the lock, then tells what it changed outside of it.
    template <typename Change>
    Status changed(Change&& change) {
        std::unique_lock lock{mutex};
        const Status     status = change();
        if (telling)
            return status;
        telling = true;
        while (!untold.empty()) {
            const auto next = std::move(untold.front());
            untold.pop_front();
            lock.unlock();
            for (const auto& one : next.changes)
                for (const auto& subscriber : next.told)
                    if (subscriber->active)
                        tell(*subscriber, one);
            lock.lock();
        }
        telling = false;
        return status;
    }
    /// The change is made and kept: a handler that throws is reported, and the others are told all the same.
    static void tell(const Subscriber& subscriber, const PreferenceChange& change) noexcept {
        try {
            subscriber.handler(change);
        } catch (...) {
            try {
                log::error("WebFront: a handler of the preferences threw on the change of '{}'", change.key);
            } catch (...) { }
        }
    }

    /// Well-formed UTF-8, whatever its characters: what a JavaScript string becomes on the bridge.
    [[nodiscard]] static bool wellFormed(std::string_view text) noexcept {
        for (std::size_t at = 0; at < text.size();) {
            const auto        lead   = static_cast<unsigned char>(text[at]);
            const std::size_t length = lead < 0x80                    ? 1
                                       : lead >= 0xC2 && lead <= 0xDF ? 2
                                       : lead >= 0xE0 && lead <= 0xEF ? 3
                                       : lead >= 0xF0 && lead <= 0xF4 ? 4
                                                                      : 0;
            if (length == 0 || text.size() - at < length)
                return false;
            char32_t point = length == 1 ? lead : lead & (0xFFU >> (length + 1));
            for (std::size_t next = 1; next < length; ++next) {
                const auto byte = static_cast<unsigned char>(text[at + next]);
                if ((byte & 0xC0U) != 0x80U)
                    return false;
                point = (point << 6) | (byte & 0x3FU);
            }
            // Overlong forms, surrogates and what is beyond Unicode.
            if (length > 1 && (point < (length == 3 ? 0x800U : length == 4 ? 0x10000U : 0x80U) || (point >= 0xD800 && point <= 0xDFFF) || point > 0x10FFFF))
                return false;
            at += length;
        }
        return true;
    }

    [[nodiscard]] std::size_t totalSize() const {
        std::size_t total = 0;
        for (const auto& [key, value] : values)
            total += key.size() + value.size();
        return total;
    }

    [[nodiscard]] static Values read(const std::filesystem::path& file) {
        try {
            std::error_code code;
            const auto      size = std::filesystem::file_size(file, code);
            // An escaped character takes up to six bytes of the file.
            if (code || size > 6 * maximumTotalSize + 8 * maximumEntries + 16)
                return {};
            std::ifstream input(file, std::ios::binary);
            if (!input)
                return {};
            // A counted read stays within the checked size even if the file grows, and avoids GCC 13's null-dereference
            // false positive in an inlined istreambuf_iterator.
            std::string text(static_cast<std::size_t>(size), '\0');
            input.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<std::size_t>(input.gcount()));
            if (auto entries = decode(text))
                return *std::move(entries);
            log::warn("WebFront: the preferences in {} are not readable and are ignored", file.string());
        } catch (const std::exception&) { }
        return {};
    }

    /// A name no other writer of this file uses, in its folder: two writers never share the file they write beside it.
    [[nodiscard]] std::filesystem::path temporaryFile() const {
        static std::atomic<unsigned> counter{0};
        std::random_device           entropy;
        auto                         temporary = *path;
        temporary                             += "." + std::to_string(entropy()) + "-" + std::to_string(counter++) + ".tmp";
        return temporary;
    }

    /// Writes `next`, then keeps it: what is in memory is what the file holds. `changes` are then to be told.
    Status commit(Values next, std::vector<PreferenceChange> changes) {
        if (!path)
            return std::unexpected(PreferenceFailure::unavailable);
        auto last = revision;
        for (auto& change : changes)
            change.revision = ++last;
        // Queued before the file changes: nothing may fail between a change that is kept and its telling.
        auto       told   = subscribers->now();
        const bool queued = !told.empty();
        if (queued)
            untold.push_back({std::move(changes), std::move(told)});
        std::filesystem::path temporary;
        try {
            // A file named without a folder is kept in the current one, which exists.
            if (const auto folder = path->parent_path(); !folder.empty())
                std::filesystem::create_directories(folder);
            temporary = temporaryFile();
            {
                std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
                output << encode(next);
                if (!output.flush())
                    throw std::runtime_error("cannot write the file");
            }
            std::filesystem::rename(temporary, *path);
        } catch (const std::exception& error) {
            std::error_code ignored;
            if (!temporary.empty())
                std::filesystem::remove(temporary, ignored);
            try {
                log::warn("WebFront: the preferences were not saved: {}", error.what());
            } catch (...) { }
            if (queued)
                untold.pop_back();
            return std::unexpected(PreferenceFailure::failed);
        }
        values   = std::move(next);
        revision = last;
        return revision;
    }
};

/// @brief What an application says of its preferences.
struct PreferencesOptions {
    /// Names the file (`<name>.preferences.json`): letters, digits, `.`, `_` and `-`, not starting with a dot. Two
    /// applications that give one name share their preferences.
    std::string name{};
    /// Folder of that file; empty selects the user's state folder of the platform, where the window placements are kept.
    std::filesystem::path directory{};
    /// Also answers the connections that are not the embedded view (a browser that reaches the application): they then
    /// read and change the same preferences. False answers them `preferences.notEmbedded`.
    bool everyConnection{false};
};

/**
 * @brief Keeps what a page wants to find again at the next session (a theme, a layout, the last files opened) in a file of
 * the application, where the page's own storage does not: `localStorage` follows the port of the address, and each
 * frontend keeps it in a profile of its own. Construct it once per application, before show(); the functions it gives
 * the application keep the preferences alive, so the object may end before the application does. The page side is `preferences()` of `@webfront/services`.
 *
 * A value is text that C++ does not interpret (the page side writes JSON). Failures are rejected with the code
 * `preferences.<describe(PreferenceFailure)>`. A page that asks (`watch()`) is told each change, whoever makes it: another
 * page, another window or C++ through store(). The file is readable by the user's other programs: it is no place for a secret.
 */
template <typename App>
class Preferences {
    using UI = typename App::UI;

public:
    using Entry = std::tuple<std::string, std::string>;
    /// What the page side is compared with (preferencesContract of js/services/index.mjs): raised on both sides when a function is added or changed.
    static constexpr std::int32_t contract = 2;
    /// The function a page that watches defines, called as (key, whether it is kept, value, revision).
    static constexpr std::string_view eventFunction = "webfrontPreferenceEvents";

    Preferences(App& app, PreferencesOptions options)
        : state(std::make_shared<State>(options.everyConnection, PreferenceStore::fileOf(options.name, std::move(options.directory)))) {
        // The application alone keeps the list, in the function that fills it: a store that outlives it tells no page.
        const auto watchers = std::make_shared<Watchers>();
        state->told         = state->kept.subscribe([known = std::weak_ptr(watchers), every = options.everyConnection](const PreferenceChange& change) {
            const auto told = known.lock();
            if (!told)
                return;
            for (const auto& page : told->now())
                if (every || page.isEmbeddedView())
                    page.jsFunction(eventFunction)(change.key, change.value.has_value(), change.value.value_or(std::string{}), numbered(change.revision));
        });
        state->closed       = app.subscribeUIClosed([known = std::weak_ptr(watchers)](UI page) {
            if (const auto told = known.lock())
                told->remove(page);
        });
        // The page is told every change from this call on, its own included: it knows them by the revision its calls answer.
        app.cppFunction("webfront.services.preferences.watch", [state = state, watchers](UI caller) {
            state->require(caller);
            watchers->add(caller);
        });
        app.cppFunction("webfront.services.preferences.contract", [] {
            return contract;
        });
        // The functions hold the state: the application may still call them after this object is gone.
        app.cppFunction("webfront.services.preferences.all", [state = state](UI caller) {
            state->require(caller);
            std::vector<Entry> entries;
            for (auto& [key, value] : state->kept.all())
                entries.emplace_back(key, std::move(value));
            return entries;
        });
        // Whether the key is kept, and its value.
        app.cppFunction("webfront.services.preferences.get", [state = state](UI caller, std::string key) {
            state->require(caller);
            auto value = state->kept.get(key);
            return std::tuple<bool, std::string>{value.has_value(), std::move(value).value_or(std::string{})};
        });
        app.cppFunction("webfront.services.preferences.set", [state = state](UI caller, std::string key, std::string value) {
            state->require(caller);
            return check(state->kept.set(key, value));
        });
        app.cppFunction("webfront.services.preferences.remove", [state = state](UI caller, std::string key) {
            state->require(caller);
            return check(state->kept.remove(key));
        });
        app.cppFunction("webfront.services.preferences.clear", [state = state](UI caller) {
            state->require(caller);
            return check(state->kept.clear());
        });
    }

    /// The preferences, for C++ to read and change them as the page does.
    [[nodiscard]] PreferenceStore& store() noexcept {
        return state->kept;
    }

private:
    [[noreturn]] static void fail(PreferenceFailure failure) {
        const auto name = std::string(describe(failure));
        throw BridgeError("preferences." + name, "The preferences service failed: " + name);
    }
    /// The revision, for the page to know which of the changes it is told came before its own.
    static double check(const PreferenceStore::Status& status) {
        if (!status)
            fail(status.error());
        return numbered(*status);
    }
    static double numbered(std::uint64_t revision) {
        return static_cast<double>(revision);
    }

    /// The pages that asked to be told, once each.
    struct Watchers {
        std::mutex      mutex;
        std::vector<UI> pages;

        void add(const UI& page) {
            const std::scoped_lock lock{mutex};
            if (std::ranges::find(pages, page) == pages.end())
                pages.push_back(page);
        }
        void remove(const UI& page) {
            const std::scoped_lock lock{mutex};
            std::erase(pages, page);
        }
        std::vector<UI> now() {
            const std::scoped_lock lock{mutex};
            return pages;
        }
    };
    struct State {
        bool                   everyConnection;
        PreferenceStore        kept;
        PreferenceSubscription told{};
        UISubscription         closed{};

        State(bool every, std::optional<std::filesystem::path> file) : everyConnection(every), kept(std::move(file)) { }
        void require(const UI& caller) const {
            if (!everyConnection && !caller.isEmbeddedView())
                fail(PreferenceFailure::notEmbedded);
        }
    };
    std::shared_ptr<State> state;
};

template <typename App>
Preferences(App&, PreferencesOptions) -> Preferences<App>;

}  // namespace webfront::services
