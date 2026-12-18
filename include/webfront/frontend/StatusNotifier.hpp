// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: Notification area icon on Linux (WebKitGTK, CEF): a StatusNotifierItem with its com.canonical.dbusmenu menu on the session bus.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Linux only, GIO loaded at run time, bus calls dispatched by the default GLib context; `failed` without a notification area

#pragma once

#include "../Platform.hpp"
#include "WindowControl.hpp"

#if WEBFRONT_TARGET_LINUX

    #include <cstdint>
    #include <filesystem>
    #include <functional>
    #include <memory>
    #include <string>
    #include <string_view>
    #include <tuple>
    #include <utility>
    #include <vector>

    #include <dlfcn.h>
    #include <unistd.h>

namespace webfront::frontend::detail::sni {

/// The calls of GIO and GLib that the item needs; none of their headers is included.
struct Gio {
    using Object  = void*;
    using Variant = void*;
    struct Error {
        std::uint32_t domain;
        int           code;
        char*         message;
    };
    using MethodCall  = void (*)(Object, const char*, const char*, const char*, const char*, Variant, Object, void*);
    using GetProperty = Variant (*)(Object, const char*, const char*, const char*, const char*, Error**, void*);
    struct VTable {
        MethodCall  method;
        GetProperty property;
        void*       setProperty;
        void*       padding[8];
    };

    void* library = dlopen("libgio-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    template <typename Function>
    Function symbol(const char* name) const {
        return library ? reinterpret_cast<Function>(dlsym(library, name)) : nullptr;
    }
    char* (*busAddress)(int, Object, Error**)                           = symbol<decltype(busAddress)>("g_dbus_address_get_for_bus_sync");
    Object (*connectAddress)(const char*, int, Object, Object, Error**) = symbol<decltype(connectAddress)>("g_dbus_connection_new_for_address_sync");
    int (*closeSync)(Object, Object, Error**)                           = symbol<decltype(closeSync)>("g_dbus_connection_close_sync");
    void (*objectUnref)(Object)                                         = symbol<decltype(objectUnref)>("g_object_unref");
    void (*free)(void*)                                                 = symbol<decltype(free)>("g_free");
    Object (*nodeInfo)(const char*, Error**)                            = symbol<decltype(nodeInfo)>("g_dbus_node_info_new_for_xml");
    Object (*lookupInterface)(Object, const char*)                      = symbol<decltype(lookupInterface)>("g_dbus_node_info_lookup_interface");
    unsigned (*registerObject)(Object, const char*, Object, const VTable*, void*, void (*)(void*), Error**) =
        symbol<decltype(registerObject)>("g_dbus_connection_register_object");
    int (*unregisterObject)(Object, unsigned) = symbol<decltype(unregisterObject)>("g_dbus_connection_unregister_object");
    Variant (*callSync)(Object, const char*, const char*, const char*, const char*, Variant, const char*, int, int, Object, Error**) =
        symbol<decltype(callSync)>("g_dbus_connection_call_sync");
    int (*emitSignal)(Object, const char*, const char*, const char*, const char*, Variant, Error**) =
        symbol<decltype(emitSignal)>("g_dbus_connection_emit_signal");
    void (*returnValue)(Object, Variant)                  = symbol<decltype(returnValue)>("g_dbus_method_invocation_return_value");
    void (*returnError)(Object, const char*, const char*) = symbol<decltype(returnError)>("g_dbus_method_invocation_return_dbus_error");
    Variant (*variant)(const char*, ...)                  = symbol<decltype(variant)>("g_variant_new");
    Variant (*variantString)(const char*)                 = symbol<decltype(variantString)>("g_variant_new_string");
    Variant (*variantBoolean)(int)                        = symbol<decltype(variantBoolean)>("g_variant_new_boolean");
    Variant (*variantInt)(std::int32_t)                   = symbol<decltype(variantInt)>("g_variant_new_int32");
    Variant (*variantVariant)(Variant)                    = symbol<decltype(variantVariant)>("g_variant_new_variant");
    void (*variantGet)(Variant, const char*, ...)         = symbol<decltype(variantGet)>("g_variant_get");
    unsigned long (*childCount)(Variant)                  = symbol<decltype(childCount)>("g_variant_n_children");
    Variant (*childValue)(Variant, unsigned long)         = symbol<decltype(childValue)>("g_variant_get_child_value");
    std::int32_t (*int32Of)(Variant)                      = symbol<decltype(int32Of)>("g_variant_get_int32");
    void (*variantUnref)(Variant)                         = symbol<decltype(variantUnref)>("g_variant_unref");
    Object (*builderNew)(const char*)                     = symbol<decltype(builderNew)>("g_variant_builder_new");
    void (*builderAddValue)(Object, Variant)              = symbol<decltype(builderAddValue)>("g_variant_builder_add_value");
    Variant (*builderEnd)(Object)                         = symbol<decltype(builderEnd)>("g_variant_builder_end");
    void (*builderUnref)(Object)                          = symbol<decltype(builderUnref)>("g_variant_builder_unref");
    const char* (*uniqueName)(Object)                     = symbol<decltype(uniqueName)>("g_dbus_connection_get_unique_name");
    void (*errorFree)(Error*)                             = symbol<decltype(errorFree)>("g_error_free");

    [[nodiscard]] bool loaded() const {
        return busAddress && connectAddress && closeSync && objectUnref && free && nodeInfo && lookupInterface && registerObject && unregisterObject && callSync
               && emitSignal && returnValue && returnError && variant && variantString && variantBoolean && variantInt && variantVariant && variantGet
               && variantUnref && builderNew && builderAddValue && builderEnd && builderUnref && uniqueName && errorFree && childCount && childValue && int32Of;
    }
    static Gio& instance() {
        static Gio api;
        return api;
    }
    /// A dictionary entry {key, value} of an a{sv}.
    Variant entry(const char* key, Variant value) {
        return variant("{sv}", key, value);
    }
};

inline constexpr const char* interfaces = R"xml(<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <method name="Activate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="ContextMenu"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
    <method name="Scroll"><arg name="delta" type="i" direction="in"/><arg name="orientation" type="s" direction="in"/></method>
    <signal name="NewTitle"/><signal name="NewIcon"/><signal name="NewToolTip"/>
  </interface>
  <interface name="com.canonical.dbusmenu">
    <property name="Version" type="u" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <method name="GetLayout">
      <arg name="parentId" type="i" direction="in"/><arg name="recursionDepth" type="i" direction="in"/>
      <arg name="propertyNames" type="as" direction="in"/>
      <arg name="revision" type="u" direction="out"/><arg name="layout" type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg name="ids" type="ai" direction="in"/><arg name="propertyNames" type="as" direction="in"/>
      <arg name="properties" type="a(ia{sv})" direction="out"/>
    </method>
    <method name="Event">
      <arg name="id" type="i" direction="in"/><arg name="eventId" type="s" direction="in"/>
      <arg name="data" type="v" direction="in"/><arg name="timestamp" type="u" direction="in"/>
    </method>
    <method name="AboutToShow"><arg name="id" type="i" direction="in"/><arg name="needUpdate" type="b" direction="out"/></method>
    <signal name="LayoutUpdated"><arg name="revision" type="u"/><arg name="parent" type="i"/></signal>
  </interface>
</node>)xml";

/**
 * One icon in the notification area, its menu served with com.canonical.dbusmenu. The item has a connection of its own to the
 * session bus, whose closing removes it from the area. `chosen(index)` receives the position of the chosen item
 * among the leaves of the menu (menuLeaves()), on the thread of the default GLib main context.
 */
class StatusNotifierItem {
public:
    using Chosen = std::function<void(std::size_t)>;

    /// Whether GIO can be loaded; a session bus and a notification area are only known by show().
    static bool available() {
        return Gio::instance().loaded();
    }

    explicit StatusNotifierItem(Chosen chosen) : choose(std::move(chosen)) { }
    StatusNotifierItem(const StatusNotifierItem&)            = delete;
    StatusNotifierItem& operator=(const StatusNotifierItem&) = delete;
    ~StatusNotifierItem() {
        remove();
    }

    /// Shows the icon, or replaces what it shows; `failed` without a session bus or a StatusNotifierWatcher.
    WindowStatus show(const Tray& tray) {
        auto& g = Gio::instance();
        if (!g.loaded())
            return std::unexpected(WindowFailure::unsupported);
        if (!connection && !connect())
            return std::unexpected(WindowFailure::failed);
        title   = tray.title;
        tooltip = tray.tooltip;
        icon    = tray.icon.empty() ? std::string("application-x-executable") : std::filesystem::absolute(tray.icon).string();
        menu    = withInheritedState(tray.menu);
        ++revision;
        if (shown) {
            for (const auto* signal : {"NewTitle", "NewIcon", "NewToolTip"})
                g.emitSignal(connection, nullptr, itemPath, "org.kde.StatusNotifierItem", signal, nullptr, nullptr);
            g.emitSignal(connection, nullptr, menuPath, "com.canonical.dbusmenu", "LayoutUpdated", g.variant("(ui)", revision, 0), nullptr);
            return {};
        }
        // The watcher answers with an error when the session has no notification area.
        Gio::Error* error  = nullptr;
        const auto  answer = g.callSync(connection,
                                        "org.kde.StatusNotifierWatcher",
                                        "/StatusNotifierWatcher",
                                        "org.kde.StatusNotifierWatcher",
                                        "RegisterStatusNotifierItem",
                                        g.variant("(s)", name.c_str()),
                                        nullptr,
                                        0,
                                        2000,
                                        nullptr,
                                        &error);
        if (!answer) {
            if (error)
                g.errorFree(error);
            remove();
            return std::unexpected(WindowFailure::failed);
        }
        g.variantUnref(answer);
        shown = true;
        return {};
    }

    /// Takes the icon away: the item's own connection to the bus is closed, so its name vanishes and the area forgets it.
    void remove() noexcept {
        auto& g = Gio::instance();
        if (!connection)
            return;
        for (const auto id : objects)
            g.unregisterObject(connection, id);
        objects.clear();
        g.closeSync(connection, nullptr, nullptr);
        g.objectUnref(std::exchange(connection, nullptr));
        name.clear();
        shown = false;
    }

    /// The bus name of the item while it is shown (tests).
    [[nodiscard]] const std::string& busName() const {
        return name;
    }

private:
    static constexpr const char* itemPath = "/StatusNotifierItem";
    static constexpr const char* menuPath = "/MenuBar";

    Chosen                choose;
    Gio::Object           connection = nullptr;
    std::vector<unsigned> objects;
    std::string           name, title, tooltip, icon;
    Menu                  menu;
    std::uint32_t         revision = 0;
    bool                  shown    = false;

    /// A connection of its own to the session bus: each item has its own name, under the object paths the hosts expect.
    bool connect() {
        auto&       g       = Gio::instance();
        Gio::Error* error   = nullptr;
        char*       address = g.busAddress(2 /*G_BUS_TYPE_SESSION*/, nullptr, &error);
        if (address)
            connection = g.connectAddress(address, 1 | 8 /*AUTHENTICATION_CLIENT | MESSAGE_BUS_CONNECTION*/, nullptr, nullptr, &error);
        g.free(address);
        if (!connection) {
            if (error)
                g.errorFree(error);
            return false;
        }
        static Gio::Object       info = g.nodeInfo(interfaces, nullptr);  // kept for the life of the process
        static const Gio::VTable item{onItemCall, onItemProperty, nullptr, {}};
        static const Gio::VTable dbusmenu{onMenuCall, onMenuProperty, nullptr, {}};
        const auto*              unique = g.uniqueName(connection);
        name                            = unique ? unique : "";
        if (!info || name.empty()) {
            remove();
            return false;
        }
        for (const auto& [path, interfaceName, table] : {
                 std::tuple{itemPath, "org.kde.StatusNotifierItem",     &item},
                 std::tuple{menuPath,     "com.canonical.dbusmenu", &dbusmenu}
        }) {
            const auto id = g.registerObject(connection, path, g.lookupInterface(info, interfaceName), table, this, nullptr, nullptr);
            if (!id) {
                remove();
                return false;
            }
            objects.push_back(id);
        }
        return true;
    }
    // --- org.kde.StatusNotifierItem -------------------------------------------------------------------------------------
    static Gio::Variant onItemProperty(Gio::Object, const char*, const char*, const char*, const char* property, Gio::Error**, void* data) {
        auto&       g    = Gio::instance();
        const auto& self = *static_cast<StatusNotifierItem*>(data);
        const auto  text = [&](const std::string& value) {
            return g.variantString(value.c_str());
        };
        const std::string_view name(property);
        if (name == "Category")
            return text("ApplicationStatus");
        if (name == "Id")
            return text(self.name);
        if (name == "Title")
            return text(self.title);
        if (name == "Status")
            return text("Active");
        if (name == "IconName")
            return text(self.icon);
        if (name == "ToolTip")
            return g.variant("(s@a(iiay)ss)", "", g.variant("a(iiay)", nullptr), self.title.c_str(), self.tooltip.c_str());
        if (name == "Menu")
            return g.variant("o", menuPath);
        if (name == "ItemIsMenu")
            return g.variantBoolean(1);
        return nullptr;
    }
    static void onItemCall(Gio::Object, const char*, const char*, const char*, const char*, Gio::Variant, Gio::Object invocation, void*) {
        Gio::instance().returnValue(invocation, nullptr);  // the area shows the menu itself
    }

    // --- com.canonical.dbusmenu -----------------------------------------------------------------------------------------
    // Ids: 0 is the root, then every item in the order of the menu, submenus included; a leaf's position among the leaves is
    // what `chosen` receives.
    struct Located {
        const MenuItem* item = nullptr;
        std::size_t     leaf = 0;
    };
    Located locate(int wanted) const {
        int         id   = 0;
        std::size_t leaf = 0;
        Located     found;
        const auto  visit = [&](const auto& self, const Menu& level) -> void {
            for (const auto& item : level) {
                if (++id == wanted)
                    found = {&item, leaf};
                if (!item.separator && item.items.empty())
                    ++leaf;
                self(self, item.items);
            }
        };
        visit(visit, menu);
        return found;
    }
    /// The dbusmenu properties of an item; the root (no item) only has children.
    static Gio::Variant properties(const MenuItem* item) {
        auto&      g       = Gio::instance();
        const auto entries = g.builderNew("a{sv}");
        if (item && item->separator)
            g.builderAddValue(entries, g.entry("type", g.variantString("separator")));
        else if (item) {
            g.builderAddValue(entries, g.entry("label", g.variantString(item->label.c_str())));
            g.builderAddValue(entries, g.entry("enabled", g.variantBoolean(item->enabled)));
            if (item->checkable) {
                g.builderAddValue(entries, g.entry("toggle-type", g.variantString("checkmark")));
                g.builderAddValue(entries, g.entry("toggle-state", g.variantInt(item->checked ? 1 : 0)));
            }
        }
        if (!item || !item->items.empty())
            g.builderAddValue(entries, g.entry("children-display", g.variantString("submenu")));
        const auto value = g.builderEnd(entries);
        g.builderUnref(entries);
        return value;
    }
    /// The number of items under level, at every depth.
    static int count(const Menu& level) {
        int total = 0;
        for (const auto& item : level)
            total += 1 + count(item.items);
        return total;
    }
    /// The layout of the item numbered id (its descendants follow it in that numbering), with level its children, down
    /// to depth levels (-1: all); id ends past its last descendant, listed or not.
    Gio::Variant layout(const Menu& level, int& id, Gio::Variant itemProperties, int depth) const {
        auto&      g        = Gio::instance();
        const auto own      = id;
        const auto children = g.builderNew("av");
        if (depth == 0)
            id += count(level);
        else
            for (const auto& item : level) {
                ++id;
                g.builderAddValue(children, g.variantVariant(layout(item.items, id, properties(&item), depth < 0 ? -1 : depth - 1)));
            }
        const auto list = g.builderEnd(children);
        g.builderUnref(children);
        return g.variant("(i@a{sv}@av)", own, itemProperties, list);
    }
    static void
    onMenuCall(Gio::Object, const char*, const char*, const char*, const char* method, Gio::Variant parameters, Gio::Object invocation, void* data) {
        auto&                  g    = Gio::instance();
        auto&                  self = *static_cast<StatusNotifierItem*>(data);
        const std::string_view name(method);
        if (name == "GetLayout") {
            // The subtree of the item asked for, to the depth asked for (-1: all of it).
            std::int32_t parent = 0, depth = 0;
            g.variantGet(parameters, "(ii@as)", &parent, &depth, nullptr);
            const auto found = parent == 0 ? Located{} : self.locate(parent);
            if (parent != 0 && !found.item) {
                g.returnError(invocation, "org.freedesktop.DBus.Error.InvalidArgs", "No such menu item");
                return;
            }
            int id = parent;
            g.returnValue(invocation,
                          g.variant("(u@(ia{sv}av))",
                                    self.revision,
                                    self.layout(found.item ? found.item->items : self.menu, id, properties(found.item), depth < 0 ? -1 : depth)));
        } else if (name == "Event") {
            std::int32_t  id    = 0;
            const char*   event = nullptr;
            Gio::Variant  value = nullptr;
            std::uint32_t time  = 0;
            g.variantGet(parameters, "(i&svu)", &id, &event, &value, &time);
            if (value)
                g.variantUnref(value);
            const auto found = self.locate(id);
            g.returnValue(invocation, nullptr);
            if (event && std::string_view(event) == "clicked" && found.item && found.item->enabled && found.item->items.empty() && !found.item->separator
                && self.choose)
                self.choose(found.leaf);
        } else if (name == "AboutToShow") {
            g.returnValue(invocation, g.variant("(b)", 0));
        } else if (name == "GetGroupProperties") {
            // The properties of each item asked for that exists; 0 is the root.
            Gio::Variant ids = nullptr;
            g.variantGet(parameters, "(@ai@as)", &ids, nullptr);
            const auto answer = g.builderNew("a(ia{sv})");
            for (unsigned long index = 0, count = ids ? g.childCount(ids) : 0; index < count; ++index) {
                const auto child = g.childValue(ids, index);
                const auto id    = g.int32Of(child);
                g.variantUnref(child);
                const auto found = id == 0 ? Located{} : self.locate(id);
                if (id == 0 || found.item)
                    g.builderAddValue(answer, g.variant("(i@a{sv})", id, properties(found.item)));
            }
            if (ids)
                g.variantUnref(ids);
            const auto list = g.builderEnd(answer);
            g.builderUnref(answer);
            g.returnValue(invocation, g.variant("(@a(ia{sv}))", list));
        } else
            g.returnError(invocation, "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
    }
    static Gio::Variant onMenuProperty(Gio::Object, const char*, const char*, const char*, const char* property, Gio::Error**, void*) {
        auto&                  g = Gio::instance();
        const std::string_view name(property);
        if (name == "Version")
            return g.variant("u", 3u);
        if (name == "Status")
            return g.variantString("normal");
        if (name == "TextDirection")
            return g.variantString("ltr");
        return nullptr;
    }
};

/// The notification icon of a WindowControl on Linux: the item, the ids of its menu's leaves and the handler.
class TrayIcon {
    std::unique_ptr<StatusNotifierItem> item;
    std::vector<std::string>            ids;
    std::vector<bool>                   enabled;
    WindowControl::Selected             selected;

    void choose(std::size_t index) noexcept {
        if (index >= ids.size() || !enabled[index] || !selected)
            return;
        try {
            // Copies: the handler may replace the tray.
            const auto id      = ids[index];
            const auto handler = selected;
            handler(id);
        } catch (...) {
            try {
                log::error("WebFront: a tray menu handler failed");
            } catch (...) { }
        }
    }

public:
    /// Shows, replaces or (nullopt) removes the icon; a refusal leaves the former one in place.
    WindowStatus set(const std::optional<Tray>& tray, WindowControl::Selected handler) {
        if (!tray) {
            clear();
            return {};
        }
        if (!validMenu(tray->menu))
            return std::unexpected(WindowFailure::invalid);
        if (!StatusNotifierItem::available())
            return std::unexpected(WindowFailure::unsupported);
        if (!item)
            item = std::make_unique<StatusNotifierItem>([this](std::size_t index) {
                choose(index);
            });
        if (const auto status = item->show(*tray); !status) {
            if (ids.empty() && !selected)
                item.reset();
            return status;
        }
        ids.clear();
        enabled.clear();
        const auto shownMenu = withInheritedState(tray->menu);
        for (const auto* leaf : menuLeaves(shownMenu)) {
            ids.push_back(leaf->id);
            enabled.push_back(leaf->enabled);
        }
        selected = std::move(handler);
        return {};
    }
    /// activate(MenuSource::tray, id): chooses as a click in the area would.
    WindowStatus activate(std::string_view id) {
        const auto found = std::ranges::find(ids, id);
        if (!item || found == ids.end())
            return std::unexpected(WindowFailure::invalid);
        choose(static_cast<std::size_t>(found - ids.begin()));
        return {};
    }
    void clear() noexcept {
        item.reset();
        ids.clear();
        enabled.clear();
        selected = {};
    }
    /// The bus name of the shown item, empty without one (tests).
    [[nodiscard]] std::string busName() const {
        return item ? item->busName() : std::string{};
    }
};

}  // namespace webfront::frontend::detail::sni
#endif
