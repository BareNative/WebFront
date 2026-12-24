// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — services/window
// Role: Optional window service (ADR-020): the page of the embedded view controls its window through `webfront.services.window.*`.
// Thread: thread-safe | Alloc: unrestricted
// LLM: optional service; see docs/FRONTENDS.md, every function refuses a connection that is not the embedded view

#pragma once

#include "../../Task.hpp"
#include "../../WebFront.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace webfront::services {

/**
 * @brief Gives the page of the embedded view control of its window. Construct it once per application, before show(); the
 * application must outlive its connections as for any cppFunction. The page side is `windowService()` of
 * `@webfront/services`.
 *
 * Every function answers only the connection of the embedded view (UI::isEmbeddedView()): another connection is rejected
 * with the code `window.notEmbedded` and nothing happens. What the toolkit cannot do is rejected with
 * `window.unsupported`; the other codes are `window.<frontend::describe()>`. A page names no file: a tray set by a page
 * has no icon of its own (set one from C++ with frontend::WindowControl::setTray).
 */
template <typename App>
class Window {
    using UI = typename App::UI;

public:
    /// One menu item as the bridge carries it: depth (0 for the first level), id, label, shortcut and flags
    /// (1 disabled, 2 checkable, 4 checked, 8 separator). The items of a submenu follow it, one level deeper.
    using Entry   = std::tuple<std::int32_t, std::string, std::string, std::string, std::int32_t>;
    using Entries = std::vector<Entry>;
    /// hasPosition, x, y, width, height, maximized, fullscreen, minimized.
    using Placement = std::tuple<bool, std::int32_t, std::int32_t, std::int32_t, std::int32_t, bool, bool, bool>;

    /// The JavaScript function that receives the selections: (source, id, number). `number` is the request of a context menu, or the generation (given by the
    /// page with setMenu or setTray) of the menu a selection was made in. `source` is "application", "context", "tray" or "global"; `id` is empty for a
    /// dismissed context menu.
    static constexpr const char* eventFunction = "webfrontWindowEvents";
    /// What the page side is compared with (windowContract of js/services/index.mjs): raised on both sides when a function is added or changed.
    static constexpr std::int32_t contract = 1;

    explicit Window(App& app) : application(app) {
        application.cppFunction("webfront.services.window.contract", [] {
            return contract;
        });
        add<std::vector<std::string>>("features", [](frontend::WindowControl& window) {
            return window.features().names();
        });
        add<Placement>("placement", [](frontend::WindowControl& window) {
            const auto value = checked(window.placement());
            return Placement{value.x && value.y,
                             value.x.value_or(0),
                             value.y.value_or(0),
                             value.width,
                             value.height,
                             value.maximized,
                             value.fullscreen,
                             value.minimized};
        });
        add<void, std::int32_t, std::int32_t>("move", [](frontend::WindowControl& window, std::int32_t x, std::int32_t y) {
            check(window.move(x, y));
        });
        add<void, std::int32_t, std::int32_t>("resize", [](frontend::WindowControl& window, std::int32_t width, std::int32_t height) {
            check(window.resize(width, height));
        });
        add<void, bool>("maximize", [](frontend::WindowControl& window, bool on) {
            check(window.setMaximized(on));
        });
        add<void, bool>("fullscreen", [](frontend::WindowControl& window, bool on) {
            check(window.setFullscreen(on));
        });
        add<void>("minimize", [](frontend::WindowControl& window) {
            check(window.minimize());
        });
        add<void, bool>("alwaysOnTop", [](frontend::WindowControl& window, bool on) {
            check(window.setAlwaysOnTop(on));
        });
        add<void, std::int32_t, std::int32_t>("minimumSize", [](frontend::WindowControl& window, std::int32_t width, std::int32_t height) {
            check(window.setMinimumSize(width, height));
        });
        // Each screen as [x, y, width, height], in the units of the placement.
        add<std::vector<std::tuple<std::int32_t, std::int32_t, std::int32_t, std::int32_t>>>("screens", [](frontend::WindowControl& window) {
            std::vector<std::tuple<std::int32_t, std::int32_t, std::int32_t, std::int32_t>> areas;
            for (const auto& area : checked(window.screenAreas()))
                areas.emplace_back(area.x, area.y, area.width, area.height);
            return areas;
        });
        add<std::string>("title", [](frontend::WindowControl& window) {
            return checked(window.title());
        });
        add<void, std::string>("setTitle", [](frontend::WindowControl& window, const std::string& title) {
            check(window.setTitle(title));
        });
        addForCaller<void, Entries, std::int32_t>("setMenu", [](frontend::WindowControl& window, UI caller, const Entries& entries, std::int32_t generation) {
            check(window.setMenu(menuOf(entries), notify(caller, "application", generation)));
        });
        addForCaller<void, std::string, std::string, Entries, std::int32_t>(
            "setTray",
            [](frontend::WindowControl& window,
               UI                       caller,
               const std::string&       title,
               const std::string&       tooltip,
               const Entries&           entries,
               std::int32_t             generation) {
                check(window.setTray(frontend::Tray{.title = title, .tooltip = tooltip, .menu = menuOf(entries)}, notify(caller, "tray", generation)));
            });
        add<void>("removeTray", [](frontend::WindowControl& window) {
            check(window.setTray(std::nullopt, {}));
        });
        addForCaller<void, Entries, std::int32_t, std::int32_t, std::int32_t>(
            "contextMenu",
            [](frontend::WindowControl& window, UI caller, const Entries& entries, std::int32_t x, std::int32_t y, std::int32_t request) {
                check(window.showContextMenu(menuOf(entries), x, y, [caller, request](std::optional<std::string> id) {
                    caller.jsFunction(eventFunction)("context", id.value_or(std::string{}), request);
                }));
            });
        // Each shortcut as [id, shortcut]; a selection reaches the page as ("global", id, generation).
        addForCaller<void, std::vector<std::tuple<std::string, std::string>>, std::int32_t>(
            "setGlobalShortcuts",
            [](frontend::WindowControl& window, UI caller, const std::vector<std::tuple<std::string, std::string>>& entries, std::int32_t generation) {
                std::vector<frontend::GlobalShortcut> shortcuts;
                for (const auto& [id, shortcut] : entries)
                    shortcuts.push_back({.id = id, .shortcut = shortcut});
                check(window.setGlobalShortcuts(shortcuts, notify(caller, "global", generation)));
            });
        // A window of the application's own pages: the page is a reference under the application's origin, never a URL.
        // openSatellite opens it as a satellite of the first window (WindowOptions::satellite); it is a function of its
        // own so that a page built with an earlier package still calls openWindow as it did.
        for (const bool satellite : {false, true})
            application.cppFunction(
                satellite ? "webfront.services.window.openSatellite" : "webfront.services.window.openWindow",
                [&app = application,
                 satellite](UI caller, std::string page, std::string title, std::int32_t width, std::int32_t height, std::string rememberAs) {
                    requireView(caller);
                    if (!validPage(page) || !frontend::validTitle(title) || width < 0 || height < 0)
                        fail(frontend::WindowFailure::invalid);
                    if (!App::canShowSecondaryWindow())
                        fail(frontend::WindowFailure::unsupported);
                    WindowOptions options{.title = std::move(title), .rememberAs = std::move(rememberAs)};
                    options.satellite = satellite;
                    if (width > 0)
                        options.width = width;
                    if (height > 0)
                        options.height = height;
                    return onExecutor<void>(app.uiExecutor(), [&app, page = std::move(page), options = std::move(options)] {
                        try {
                            app.openSecondaryWindow(page, options);
                        } catch (const std::invalid_argument&) {
                            fail(frontend::WindowFailure::invalid);
                        } catch (const std::logic_error&) {
                            fail(frontend::WindowFailure::notOpen);
                        } catch (const std::runtime_error&) {
                            fail(frontend::WindowFailure::failed);
                        }
                    });
                });
        application.cppFunction("webfront.services.window.closeWindow", [&app = application](UI caller, std::string page) {
            requireView(caller);
            if (!validPage(page))
                fail(frontend::WindowFailure::invalid);
            return onExecutor<bool>(app.uiExecutor(), [&app, page = std::move(page)] {
                return app.requestClose(page);
            });
        });
        // A page that asks is told the secondary windows that close, as ("window", page, 0).
        application.cppFunction("webfront.services.window.watchWindows", [watchers = watchers](UI caller) {
            requireView(caller);
            std::scoped_lock lock{watchers->mutex};
            // Once per connection, however many times its page asks.
            std::erase_if(watchers->pages, [&](const UI& page) {
                return page == caller || !page.isEmbeddedView();
            });
            watchers->pages.push_back(caller);
        });
        closedWindows = application.subscribeWindowClosed([watchers = watchers](const std::string& page) {
            std::vector<UI> told;
            {
                std::scoped_lock lock{watchers->mutex};
                told = watchers->pages;
            }
            for (const auto& watcher : told)
                if (watcher.isEmbeddedView())
                    watcher.jsFunction(eventFunction)("window", page, std::int32_t{0});
        });
        add<void, std::string, std::string>("activate", [](frontend::WindowControl& window, const std::string& source, const std::string& id) {
            using Source = frontend::MenuSource;
            if (source != "application" && source != "context" && source != "tray" && source != "global")
                fail(frontend::WindowFailure::invalid);
            check(window.activate(source == "tray"      ? Source::tray
                                  : source == "context" ? Source::context
                                  : source == "global"  ? Source::global
                                                        : Source::application,
                                  id));
        });
    }

    /// The menu of a flat list of entries; throws the `window.invalid` error for depths that do not form a tree.
    [[nodiscard]] static frontend::Menu menuOf(const Entries& entries) {
        frontend::Menu menu;
        std::size_t    next = 0;
        read(entries, next, 0, menu);
        if (next != entries.size() || !frontend::validMenu(menu))
            fail(frontend::WindowFailure::invalid);
        return menu;
    }

    /// Whether a page may name a window of the application: at most 2048 bytes, no control character and no backslash. It
    /// is always resolved under the application's origin, so it cannot name another site.
    [[nodiscard]] static bool validPage(std::string_view page) noexcept {
        if (page.size() > 2048)
            return false;
        for (const auto character : page)
            if (static_cast<unsigned char>(character) < 0x20 || character == 0x7F || character == '\\')
                return false;
        return true;
    }

private:
    App& application;
    struct Watchers {
        std::mutex      mutex;
        std::vector<UI> pages;
    };
    std::shared_ptr<Watchers>          watchers = std::make_shared<Watchers>();
    frontend::WindowClosedSubscription closedWindows;

    static void read(const Entries& entries, std::size_t& next, std::int32_t depth, frontend::Menu& menu) {
        while (next < entries.size() && std::get<0>(entries[next]) == depth) {
            const auto& [level, id, label, shortcut, flags] = entries[next++];
            frontend::MenuItem item{.id        = id,
                                    .label     = label,
                                    .shortcut  = shortcut,
                                    .enabled   = (flags & 1) == 0,
                                    .checkable = (flags & 2) != 0,
                                    .checked   = (flags & 4) != 0,
                                    .separator = (flags & 8) != 0};
            if (depth < static_cast<std::int32_t>(frontend::detail::maximumMenuDepth))
                read(entries, next, depth + 1, item.items);
            menu.push_back(std::move(item));
        }
    }

    [[noreturn]] static void fail(frontend::WindowFailure failure) {
        const auto name = std::string(frontend::describe(failure));
        throw BridgeError("window." + name, "The window service failed: " + name);
    }
    static void check(const frontend::WindowStatus& status) {
        if (!status)
            fail(status.error());
    }
    template <typename Value>
    static Value checked(std::expected<Value, frontend::WindowFailure> result) {
        if (!result)
            fail(result.error());
        return *std::move(result);
    }

    static frontend::WindowControl::Selected notify(UI caller, std::string source, std::int32_t generation) {
        return [caller, source = std::move(source), generation](const std::string& id) {
            caller.jsFunction(eventFunction)(source, id, generation);
        };
    }

    static void requireView(const UI& caller) {
        if (!caller.isEmbeddedView())
            fail(frontend::WindowFailure::notEmbedded);
    }

    /// Runs `work` on the interface thread.
    template <typename Result, typename Work>
    static ResultTask<Result> onExecutor(frontend::UIExecutor executor, Work work) {
        if (!executor.available())
            fail(frontend::WindowFailure::unsupported);
        if constexpr (std::is_void_v<Result>)
            co_await (executor.schedule() | networking::ex::then(std::move(work)));
        else
            co_return co_await (executor.schedule() | networking::ex::then(std::move(work)));
    }

    /// Runs `operation` on the interface thread with the window's control.
    template <typename Result, typename Operation>
    static ResultTask<Result> onInterfaceThread(frontend::UIExecutor executor, frontend::WindowControlRef reference, Operation operation) {
        auto work = [reference = std::move(reference), operation = std::move(operation)]() mutable {
            const auto control = reference.get();
            if (!control)
                fail(control.error());
            return operation(**control);
        };
        if (!executor.available())
            fail(frontend::WindowFailure::unsupported);
        if constexpr (std::is_void_v<Result>)
            co_await (executor.schedule() | networking::ex::then(std::move(work)));
        else
            co_return co_await (executor.schedule() | networking::ex::then(std::move(work)));
    }

    template <typename Result, typename... Args, typename Function>
    void addForCaller(const char* name, Function function) {
        application.cppFunction(std::string("webfront.services.window.") + name, [&app = application, function](UI caller, Args... arguments) {
            requireView(caller);
            return onInterfaceThread<Result>(app.uiExecutor(),
                                             caller.windowControl(),
                                             [function, caller, ... values = std::move(arguments)](frontend::WindowControl& window) {
                                                 return function(window, caller, values...);
                                             });
        });
    }
    template <typename Result, typename... Args, typename Function>
    void add(const char* name, Function function) {
        addForCaller<Result, Args...>(name, [function](frontend::WindowControl& window, const UI&, const Args&... values) {
            return function(window, values...);
        });
    }
};

}  // namespace webfront::services
