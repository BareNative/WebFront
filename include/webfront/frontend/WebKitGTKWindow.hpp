// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — frontend
// Role: WindowControl of the WebKitGTK window: GTK 4 state and menus, Xlib for what GTK 4 no longer does (position, above).
// Thread: ui-loop | Alloc: unrestricted
// LLM: used by WebKitGTK.hpp only; Wayland has no position nor always-on-top; the tray is a StatusNotifierItem (GTK 4 has none)

#pragma once

#include "../Platform.hpp"
#include "StatusNotifier.hpp"
#include "WindowControl.hpp"
#include "X11Shortcuts.hpp"

#if defined(WEBFRONT_EMBED_WEBKITGTK) && WEBFRONT_TARGET_LINUX

    #include <cstdint>
    #include <cstring>
    #include <memory>
    #include <stdexcept>
    #include <string>
    #include <utility>
    #include <vector>

    #include <dlfcn.h>

namespace webfront::frontend::detail::webkitgtk {

// As in WebKitGTK.hpp, only the stable C ABI crosses this boundary: no GTK nor X11 header.
class WindowApi {
    void* module = dlopen("libwebkitgtk-6.0.so.4", RTLD_NOW | RTLD_LOCAL);
    void* x11    = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);

    template <typename Function>
    Function symbol(const char* name) {
        const auto result = module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
        if (!result)
            throw std::runtime_error(std::string("WebKitGTK: missing runtime symbol ") + name);
        return result;
    }
    template <typename Function>
    Function optionalSymbol(const char* name) {
        return module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
    }
    template <typename Function>
    Function xSymbol(const char* name) {
        return x11 ? reinterpret_cast<Function>(dlsym(x11, name)) : nullptr;
    }

public:
    using Object   = void*;
    using Callback = void (*)();
    struct Rectangle {
        int x, y, width, height;
    };

    void (*defaultSize)(Object, int*, int*)    = symbol<decltype(defaultSize)>("gtk_window_get_default_size");
    void (*setDefaultSize)(Object, int, int)   = symbol<decltype(setDefaultSize)>("gtk_window_set_default_size");
    int (*isMaximized)(Object)                 = symbol<decltype(isMaximized)>("gtk_window_is_maximized");
    int (*isFullscreen)(Object)                = symbol<decltype(isFullscreen)>("gtk_window_is_fullscreen");
    void (*maximize)(Object)                   = symbol<decltype(maximize)>("gtk_window_maximize");
    void (*unmaximize)(Object)                 = symbol<decltype(unmaximize)>("gtk_window_unmaximize");
    void (*fullscreen)(Object)                 = symbol<decltype(fullscreen)>("gtk_window_fullscreen");
    void (*unfullscreen)(Object)               = symbol<decltype(unfullscreen)>("gtk_window_unfullscreen");
    void (*minimize)(Object)                   = symbol<decltype(minimize)>("gtk_window_minimize");
    void (*sizeRequest)(Object, int, int)      = symbol<decltype(sizeRequest)>("gtk_widget_set_size_request");
    void (*windowTitle)(Object, const char*)   = symbol<decltype(windowTitle)>("gtk_window_set_title");
    const char* (*windowGetTitle)(Object)      = symbol<decltype(windowGetTitle)>("gtk_window_get_title");
    void (*transientFor)(Object, Object)       = symbol<decltype(transientFor)>("gtk_window_set_transient_for");
    Object (*transientOf)(Object)              = symbol<decltype(transientOf)>("gtk_window_get_transient_for");
    int (*width)(Object)                       = symbol<decltype(width)>("gtk_widget_get_width");
    int (*height)(Object)                      = symbol<decltype(height)>("gtk_widget_get_height");
    Object (*nativeSurface)(Object)            = symbol<decltype(nativeSurface)>("gtk_native_get_surface");
    int (*instanceIsA)(Object, std::uintptr_t) = symbol<decltype(instanceIsA)>("g_type_check_instance_is_a");
    Object (*surfaceDisplay)(Object)           = symbol<decltype(surfaceDisplay)>("gdk_surface_get_display");
    std::uintptr_t (*x11SurfaceType)()         = optionalSymbol<decltype(x11SurfaceType)>("gdk_x11_surface_get_type");
    unsigned long (*x11Xid)(Object)            = optionalSymbol<decltype(x11Xid)>("gdk_x11_surface_get_xid");
    Object (*x11Display)(Object)               = optionalSymbol<decltype(x11Display)>("gdk_x11_display_get_xdisplay");
    // Menus.
    Object (*menuNew)()                                                = symbol<decltype(menuNew)>("g_menu_new");
    void (*menuAppend)(Object, const char*, const char*)               = symbol<decltype(menuAppend)>("g_menu_append");
    void (*menuSection)(Object, const char*, Object)                   = symbol<decltype(menuSection)>("g_menu_append_section");
    void (*menuSubmenu)(Object, const char*, Object)                   = symbol<decltype(menuSubmenu)>("g_menu_append_submenu");
    Object (*groupNew)()                                               = symbol<decltype(groupNew)>("g_simple_action_group_new");
    Object (*actionNew)(const char*, Object)                           = symbol<decltype(actionNew)>("g_simple_action_new");
    Object (*statefulActionNew)(const char*, Object, Object)           = symbol<decltype(statefulActionNew)>("g_simple_action_new_stateful");
    Object (*variantBoolean)(int)                                      = symbol<decltype(variantBoolean)>("g_variant_new_boolean");
    void (*actionEnabled)(Object, int)                                 = symbol<decltype(actionEnabled)>("g_simple_action_set_enabled");
    void (*addAction)(Object, Object)                                  = symbol<decltype(addAction)>("g_action_map_add_action");
    void (*activateAction)(Object, const char*, Object)                = symbol<decltype(activateAction)>("g_action_group_activate_action");
    void (*insertGroup)(Object, const char*, Object)                   = symbol<decltype(insertGroup)>("gtk_widget_insert_action_group");
    Object (*menuBarNew)(Object)                                       = symbol<decltype(menuBarNew)>("gtk_popover_menu_bar_new_from_model");
    Object (*popoverNew)(Object)                                       = symbol<decltype(popoverNew)>("gtk_popover_menu_new_from_model");
    void (*popoverArrow)(Object, int)                                  = symbol<decltype(popoverArrow)>("gtk_popover_set_has_arrow");
    void (*popoverPointing)(Object, const Rectangle*)                  = symbol<decltype(popoverPointing)>("gtk_popover_set_pointing_to");
    void (*popoverPopup)(Object)                                       = symbol<decltype(popoverPopup)>("gtk_popover_popup");
    void (*popoverPopdown)(Object)                                     = symbol<decltype(popoverPopdown)>("gtk_popover_popdown");
    void (*setParent)(Object, Object)                                  = symbol<decltype(setParent)>("gtk_widget_set_parent");
    void (*unparent)(Object)                                           = symbol<decltype(unparent)>("gtk_widget_unparent");
    int (*translate)(Object, Object, double, double, double*, double*) = symbol<decltype(translate)>("gtk_widget_translate_coordinates");
    void (*boxPrepend)(Object, Object)                                 = symbol<decltype(boxPrepend)>("gtk_box_prepend");
    void (*boxRemove)(Object, Object)                                  = symbol<decltype(boxRemove)>("gtk_box_remove");
    Object (*firstChild)(Object)                                       = symbol<decltype(firstChild)>("gtk_widget_get_first_child");
    Object (*nextSibling)(Object)                                      = symbol<decltype(nextSibling)>("gtk_widget_get_next_sibling");
    void (*setSensitive)(Object, int)                                  = symbol<decltype(setSensitive)>("gtk_widget_set_sensitive");
    int (*getSensitive)(Object)                                        = symbol<decltype(getSensitive)>("gtk_widget_get_sensitive");
    unsigned (*toplevelState)(Object)                                  = symbol<decltype(toplevelState)>("gdk_toplevel_get_state");
    Object (*shortcutControllerNew)()                                  = symbol<decltype(shortcutControllerNew)>("gtk_shortcut_controller_new");
    void (*propagationPhase)(Object, int)                              = symbol<decltype(propagationPhase)>("gtk_event_controller_set_propagation_phase");
    Object (*triggerParse)(const char*)                                = symbol<decltype(triggerParse)>("gtk_shortcut_trigger_parse_string");
    Object (*namedAction)(const char*)                                 = symbol<decltype(namedAction)>("gtk_named_action_new");
    Object (*shortcutNew)(Object, Object)                              = symbol<decltype(shortcutNew)>("gtk_shortcut_new");
    void (*addShortcut)(Object, Object)                                = symbol<decltype(addShortcut)>("gtk_shortcut_controller_add_shortcut");
    void (*addController)(Object, Object)                              = symbol<decltype(addController)>("gtk_widget_add_controller");
    void (*removeController)(Object, Object)                           = symbol<decltype(removeController)>("gtk_widget_remove_controller");
    unsigned long (*connect)(Object, const char*, Callback, Object, void (*)(void*, void*), int) = symbol<decltype(connect)>("g_signal_connect_data");
    void (*unref)(Object)                                                                        = symbol<decltype(unref)>("g_object_unref");
    unsigned (*idleAdd)(int, int (*)(void*), void*, void (*)(void*))                             = symbol<decltype(idleAdd)>("g_idle_add_full");
    int (*sourceRemove)(unsigned)                                                                = symbol<decltype(sourceRemove)>("g_source_remove");
    unsigned (*timeoutAdd)(int, unsigned, int (*)(void*), void*, void (*)(void*))                = symbol<decltype(timeoutAdd)>("g_timeout_add_full");
    Object (*displayMonitors)(Object)           = symbol<decltype(displayMonitors)>("gdk_display_get_monitors");
    unsigned (*itemCount)(Object)               = symbol<decltype(itemCount)>("g_list_model_get_n_items");
    Object (*itemAt)(Object, unsigned)          = symbol<decltype(itemAt)>("g_list_model_get_item");
    void (*monitorGeometry)(Object, Rectangle*) = symbol<decltype(monitorGeometry)>("gdk_monitor_get_geometry");
    int (*monitorScale)(Object)                 = symbol<decltype(monitorScale)>("gdk_monitor_get_scale_factor");

    // The file dialog of the system (a portal where the session has one). Optional: without them, no file dialog.
    Object (*chooserNew)(const char*, Object, int, const char*, const char*) = optionalSymbol<decltype(chooserNew)>("gtk_file_chooser_native_new");
    void (*dialogModal)(Object, int)                                         = optionalSymbol<decltype(dialogModal)>("gtk_native_dialog_set_modal");
    void (*dialogShow)(Object)                                               = optionalSymbol<decltype(dialogShow)>("gtk_native_dialog_show");
    void (*dialogDestroy)(Object)                                            = optionalSymbol<decltype(dialogDestroy)>("gtk_native_dialog_destroy");
    void (*chooserMultiple)(Object, int)         = optionalSymbol<decltype(chooserMultiple)>("gtk_file_chooser_set_select_multiple");
    void (*chooserAddFilter)(Object, Object)     = optionalSymbol<decltype(chooserAddFilter)>("gtk_file_chooser_add_filter");
    void (*chooserName)(Object, const char*)     = optionalSymbol<decltype(chooserName)>("gtk_file_chooser_set_current_name");
    int (*chooserFolder)(Object, Object, void**) = optionalSymbol<decltype(chooserFolder)>("gtk_file_chooser_set_current_folder");
    Object (*chooserFiles)(Object)               = optionalSymbol<decltype(chooserFiles)>("gtk_file_chooser_get_files");
    Object (*filterNew)()                        = optionalSymbol<decltype(filterNew)>("gtk_file_filter_new");
    void (*filterName)(Object, const char*)      = optionalSymbol<decltype(filterName)>("gtk_file_filter_set_name");
    void (*filterPattern)(Object, const char*)   = optionalSymbol<decltype(filterPattern)>("gtk_file_filter_add_pattern");
    Object (*fileForPath)(const char*)           = optionalSymbol<decltype(fileForPath)>("g_file_new_for_path");
    char* (*filePath)(Object)                    = optionalSymbol<decltype(filePath)>("g_file_get_path");
    void (*gFree)(void*)                         = optionalSymbol<decltype(gFree)>("g_free");
    void (*errorFree)(void*)                     = optionalSymbol<decltype(errorFree)>("g_error_free");
    int (*isFloating)(Object)                    = optionalSymbol<decltype(isFloating)>("g_object_is_floating");
    Object (*refSink)(Object)                    = optionalSymbol<decltype(refSink)>("g_object_ref_sink");

    [[nodiscard]] bool fileDialogs() const {
        return chooserNew && dialogModal && dialogShow && dialogDestroy && chooserMultiple && chooserAddFilter && chooserName && chooserFolder && chooserFiles
               && filterNew && filterName && filterPattern && fileForPath && filePath && gFree && errorFree && isFloating && refSink;
    }
    // Xlib, absent on a Wayland-only system.
    int (*xMove)(Object, unsigned long, int, int)                                                 = xSymbol<decltype(xMove)>("XMoveWindow");
    int (*xFlush)(Object)                                                                         = xSymbol<decltype(xFlush)>("XFlush");
    int (*xSync)(Object, int)                                                                     = xSymbol<decltype(xSync)>("XSync");
    int (*xDefaultScreen)(Object)                                                                 = xSymbol<decltype(xDefaultScreen)>("XDefaultScreen");
    unsigned long (*xRoot)(Object)                                                                = xSymbol<decltype(xRoot)>("XDefaultRootWindow");
    int (*xScreenWidth)(Object, int)                                                              = xSymbol<decltype(xScreenWidth)>("XDisplayWidth");
    int (*xScreenHeight)(Object, int)                                                             = xSymbol<decltype(xScreenHeight)>("XDisplayHeight");
    int (*xTranslate)(Object, unsigned long, unsigned long, int, int, int*, int*, unsigned long*) = xSymbol<decltype(xTranslate)>("XTranslateCoordinates");
    unsigned long (*xAtom)(Object, const char*, int)                                              = xSymbol<decltype(xAtom)>("XInternAtom");
    int (*xProperty)(Object,
                     unsigned long,
                     unsigned long,
                     long,
                     long,
                     int,
                     unsigned long,
                     unsigned long*,
                     int*,
                     unsigned long*,
                     unsigned long*,
                     unsigned char**)                                                             = xSymbol<decltype(xProperty)>("XGetWindowProperty");
    int (*xFree)(void*)                                                                           = xSymbol<decltype(xFree)>("XFree");
    int (*xSendEvent)(Object, unsigned long, int, long, void*)                                    = xSymbol<decltype(xSendEvent)>("XSendEvent");

    [[nodiscard]] bool hasX11() const {
        return x11SurfaceType && x11Xid && x11Display && xMove && xFlush && xTranslate && xRoot && xAtom && xProperty && xFree && xSendEvent && xDefaultScreen
               && xScreenWidth && xScreenHeight && xSync;
    }
};

inline WindowApi& windowApi() {
    static WindowApi instance;
    return instance;
}

/// The GTK name of the key of a shortcut, and the accelerator string gtk_shortcut_trigger_parse_string reads.
[[nodiscard]] inline std::string gtkAccelerator(const Shortcut& shortcut) {
    std::string result;
    if (shortcut.control)
        result += "<Control>";
    if (shortcut.alt)
        result += "<Alt>";
    if (shortcut.shift)
        result += "<Shift>";
    if (shortcut.meta)
        result += "<Super>";
    static constexpr std::pair<std::string_view, std::string_view> names[] = {
        { "enter",       "Return"},
        {"escape",       "Escape"},
        {"delete",       "Delete"},
        { "space",        "space"},
        {   "tab",          "Tab"},
        {    "up",           "Up"},
        {  "down",         "Down"},
        {  "left",         "Left"},
        { "right",        "Right"},
        {  "plus",         "plus"},
        {     ",",        "comma"},
        {     ".",       "period"},
        {     "-",        "minus"},
        {     "=",        "equal"},
        {     "/",        "slash"},
        {    "\\",    "backslash"},
        {     ";",    "semicolon"},
        {     "'",   "apostrophe"},
        {     "`",        "grave"},
        {     "[",  "bracketleft"},
        {     "]", "bracketright"},
        {     "<",         "less"},
        {     ">",      "greater"},
        {     "?",     "question"},
        {     "!",       "exclam"}
    };
    for (const auto& [key, name] : names)
        if (shortcut.key == key)
            return result + std::string(name);
    if (shortcut.key.size() > 1 && shortcut.key[0] == 'f')
        return result + "F" + shortcut.key.substr(1);
    return result + shortcut.key;
}

/// The control of one window. `window` is the GtkWindow, `box` the vertical GtkBox that holds `view`.
class GtkWindowControl : public WindowControl {
    using Object = WindowApi::Object;

    struct Choice {
        static inline std::size_t live = 0;  // interface thread only
        std::function<void()>     chosen;
        Choice() {
            ++live;
        }
        Choice(const Choice&)            = delete;
        Choice& operator=(const Choice&) = delete;
        ~Choice() {
            --live;
        }
    };
    struct Popup {
        GtkWindowControl*          owner;
        Object                     popover = nullptr;
        Object                     group   = nullptr;
        std::vector<std::string>   ids;
        std::optional<std::string> chosen;
        Closed                     closed;
        unsigned                   source = 0;
    };

    WindowApi&               a = windowApi();
    Object                   window;
    Object                   box;
    Object                   view;
    Object                   menuBar   = nullptr;
    Object                   group     = nullptr;
    Object                   shortcuts = nullptr;
    unsigned                 greyed    = 0;  // names the actions that stand for disabled submenus
    std::vector<std::string> menuIds;
    Selected                 menuSelected;
    std::unique_ptr<Popup>   popup;
    // The shortcuts of the menu, kept for the satellites: each one has a controller of its own for them, and the group of
    // the menu's actions. `self` tells a satellite whether this control still lives.
    struct Satellite {
        Object window;
        Object shortcuts = nullptr;
    };
    std::vector<std::pair<std::string, std::string>> menuAccelerators;
    std::vector<Satellite>                           satellites;
    std::shared_ptr<GtkWindowControl*>               self = std::make_shared<GtkWindowControl*>(this);

    // The name of the menu's action group in this window, and in a satellite: a satellite may have a menu of its own,
    // whose group bears the first name in its window.
    static constexpr const char* menuGroup      = "wf";
    static constexpr const char* satelliteGroup = "wfs";

    /// A controller of the menu's shortcuts for `target`, which then holds it; their actions are those of `groupName` there.
    Object addShortcuts(Object target, std::string_view groupName) {
        const auto controller = a.shortcutControllerNew();
        a.propagationPhase(controller, 1);  // GTK_PHASE_CAPTURE: before the page sees the key
        for (const auto& [accelerator, action] : menuAccelerators) {
            // An action is named "<group>.<name>" where it is used.
            const auto dot = action.find('.');
            if (dot == std::string::npos)
                continue;
            const auto named = std::string(groupName) + action.substr(dot);
            if (const auto trigger = a.triggerParse(accelerator.c_str()))
                a.addShortcut(controller, a.shortcutNew(trigger, a.namedAction(named.c_str())));
        }
        a.addController(target, controller);
        return controller;
    }
    void equip(Satellite& satellite) {
        if (!group || satellite.shortcuts)
            return;
        a.insertGroup(satellite.window, satelliteGroup, group);
        satellite.shortcuts = addShortcuts(satellite.window, satelliteGroup);
    }
    void strip(Satellite& satellite) {
        if (!satellite.shortcuts)
            return;
        a.removeController(satellite.window, std::exchange(satellite.shortcuts, nullptr));
        a.insertGroup(satellite.window, satelliteGroup, nullptr);
    }
    // A file dialog being shown: it answers by its "response" signal, or when this control ends.
    struct FileRequest {
        GtkWindowControl* owner;
        Object            dialog = nullptr;
        FilesChosen       chosen;
    };
    std::vector<std::unique_ptr<FileRequest>> fileRequests;
    // Where the window was when last neither maximized nor full screen. GTK 4 tells of no move, so it is sampled; a sample
    // counts once the next one agrees, as a window manager may move a window before it says that it is maximized.
    std::optional<std::pair<int, int>>    normalPosition;
    std::optional<std::pair<int, int>>    candidatePosition;
    unsigned                              tracker = 0;
    std::unique_ptr<x11::GlobalShortcuts> grabber;   // the global shortcuts, X11 only
    sni::TrayIcon                         trayIcon;  // GTK 4 has no status icon: a StatusNotifierItem on the session bus

    // The handlers of the application that this control runs now: it must not be destroyed under them.
    std::shared_ptr<int> running = std::make_shared<int>(0);
    Selected             counted(Selected handler) const {
        if (!handler)
            return handler;
        return [handler = std::move(handler), count = running](const std::string& id) {
            struct Scope {
                int& value;
                explicit Scope(int& counter) : value(counter) {
                    ++value;
                }
                Scope(const Scope&)            = delete;
                Scope& operator=(const Scope&) = delete;
                ~Scope() {
                    --value;
                }
            } const scope{*count};
            handler(id);
        };
    }

    static int runPosted(void* data) noexcept {
        try {
            (*static_cast<std::function<void()>*>(data))();
        } catch (...) { }
        return 0;
    }
    static void freePosted(void* data) noexcept {
        delete static_cast<std::function<void()>*>(data);
    }

    [[nodiscard]] std::optional<std::pair<int, int>> positionIfNormal() {
        const auto now = placement();
        if (!now || now->maximized || now->fullscreen || now->minimized || !now->x || !now->y)
            return std::nullopt;
        return std::pair{*now->x, *now->y};
    }
    /// Before this program changes the state of the window: its position is known to be the normal one.
    void rememberPosition() {
        if (const auto position = positionIfNormal())
            normalPosition = candidatePosition = position;
    }
    static int onSample(void* data) noexcept {
        auto* self = static_cast<GtkWindowControl*>(data);
        try {
            const auto position = self->positionIfNormal();
            if (position && position == self->candidatePosition)
                self->normalPosition = position;
            self->candidatePosition = position;
        } catch (...) { }
        return 1;
    }

    struct X11 {
        Object        display;
        unsigned long window;
    };

    /// The X window, or why there is none: not realized yet, or a display that is not X11.
    [[nodiscard]] std::expected<X11, WindowFailure> x11() const {
        const auto surface = a.nativeSurface(window);
        if (!surface)
            return std::unexpected(WindowFailure::notOpen);
        if (!a.hasX11() || !a.instanceIsA(surface, a.x11SurfaceType()))
            return std::unexpected(WindowFailure::unsupported);
        return X11{a.x11Display(a.surfaceDisplay(surface)), a.x11Xid(surface)};
    }

    /// The left and top of the decoration a window manager drew around the window (_NET_FRAME_EXTENTS), 0 without one.
    [[nodiscard]] std::pair<int, int> frameExtents(const X11& target) const {
        const auto          property = a.xAtom(target.display, "_NET_FRAME_EXTENTS", 0);
        unsigned long       type = 0, count = 0, after = 0;
        int                 format = 0;
        unsigned char*      data   = nullptr;
        std::pair<int, int> result{0, 0};
        if (a.xProperty(target.display, target.window, property, 0, 4, 0, 6 /*XA_CARDINAL*/, &type, &format, &count, &after, &data) == 0 && data) {
            if (format == 32 && count == 4) {
                const auto* values = reinterpret_cast<const long*>(data);
                result             = {static_cast<int>(values[0]), static_cast<int>(values[2])};
            }
            a.xFree(data);
        }
        return result;
    }

    // The signal connection owns its Choice: it goes with the action, that is with the menu or popup it was built for.
    static void releaseChoice(void* choice, void*) noexcept {
        delete static_cast<Choice*>(choice);
    }
    static void onActivate(Object, Object, Choice* choice) noexcept {
        try {
            const auto chosen = choice->chosen;  // a copy: it may replace the menu it comes from
            chosen();
        } catch (...) {
            try {
                log::error("WebKitGTK: a menu handler failed");
            } catch (...) { }
        }
    }

    /// Builds the GMenu of `menu`, adding one action per leaf to `actions`, named "i<position of the leaf>".
    Object buildModel(const Menu&                                              menu,
                      Object                                                   actions,
                      const std::string&                                       prefix,
                      std::vector<std::string>&                                ids,
                      std::vector<std::pair<std::string, std::string>>&        accelerators,
                      const std::function<std::function<void()>(std::string)>& handler,
                      bool                                                     topLevelOfBar = false) {
        const auto model   = a.menuNew();
        auto       section = a.menuNew();
        const auto flush   = [&] {
            a.menuSection(model, nullptr, section);
            a.unref(section);
        };
        for (const auto& item : menu) {
            if (item.separator) {
                flush();
                section = a.menuNew();
            } else if (!item.items.empty()) {
                const auto child = buildModel(item.items, actions, prefix, ids, accelerators, handler);
                if (item.enabled)
                    a.menuSubmenu(section, item.label.c_str(), child);
                else {
                    // A submenu cannot be greyed: an item of a disabled action takes its place. (The top level of a menu
                    // bar must stay submenus: setMenu() makes those insensitive.)
                    if (topLevelOfBar)
                        a.menuSubmenu(section, item.label.c_str(), child);
                    else {
                        const auto name   = "d" + std::to_string(greyed++);
                        const auto action = a.actionNew(name.c_str(), nullptr);
                        a.actionEnabled(action, 0);
                        a.addAction(actions, action);
                        a.unref(action);
                        a.menuAppend(section, item.label.c_str(), (prefix + "." + name).c_str());
                    }
                }
                a.unref(child);
            } else {
                const auto name   = "i" + std::to_string(ids.size());
                const auto action = item.checkable ? a.statefulActionNew(name.c_str(), nullptr, a.variantBoolean(item.checked ? 1 : 0))
                                                   : a.actionNew(name.c_str(), nullptr);
                a.actionEnabled(action, item.enabled ? 1 : 0);
                auto choice    = std::make_unique<Choice>();
                choice->chosen = handler(item.id);
                a.connect(action, "activate", reinterpret_cast<WindowApi::Callback>(onActivate), choice.release(), releaseChoice, 0);
                a.addAction(actions, action);
                a.unref(action);
                ids.push_back(item.id);
                const auto detailed = prefix + "." + name;
                a.menuAppend(section, item.label.c_str(), detailed.c_str());
                if (const auto shortcut = parseShortcut(item.shortcut))
                    accelerators.emplace_back(gtkAccelerator(*shortcut), detailed);
            }
        }
        flush();
        return model;
    }

    void removeMenu() {
        for (auto& satellite : satellites)
            strip(satellite);
        menuAccelerators.clear();
        if (shortcuts)
            a.removeController(window, std::exchange(shortcuts, nullptr));
        if (menuBar)
            a.boxRemove(box, std::exchange(menuBar, nullptr));
        if (group) {
            a.insertGroup(window, "wf", nullptr);
            a.unref(std::exchange(group, nullptr));
        }
        menuIds.clear();
        menuSelected = {};
        greyed       = 0;
    }

    void finishPopup() {
        if (!popup)
            return;
        auto done = std::move(popup);
        if (done->source)
            a.sourceRemove(done->source);
        a.insertGroup(done->popover, "wfc", nullptr);
        a.unparent(done->popover);
        a.unref(done->group);
        try {
            if (done->closed)
                done->closed(done->chosen);
        } catch (...) {
            try {
                log::error("WebKitGTK: a context menu handler failed");
            } catch (...) { }
        }
    }
    static int onPopupClosedLater(void* data) noexcept {
        auto* self          = static_cast<GtkWindowControl*>(data);
        self->popup->source = 0;
        self->finishPopup();
        return 0;
    }
    /// Closes a file dialog and gives its answer; what the handler throws stays here (GTK calls this).
    void finishFileRequest(FileRequest* request, bool accepted) noexcept {
        const auto at = std::ranges::find_if(fileRequests, [&](const auto& held) {
            return held.get() == request;
        });
        if (at == fileRequests.end())
            return;
        const auto done = std::move(*at);
        fileRequests.erase(at);
        try {
            std::vector<std::filesystem::path> paths;
            if (accepted)
                if (const auto files = a.chooserFiles(done->dialog)) {
                    for (unsigned index = 0, count = a.itemCount(files); index < count; ++index) {
                        const auto file = a.itemAt(files, index);
                        if (const auto path = file ? a.filePath(file) : nullptr) {
                            try {
                                paths.emplace_back(path);
                            } catch (...) {
                                a.gFree(path);
                                a.unref(file);
                                a.unref(files);
                                throw;
                            }
                            a.gFree(path);
                        }
                        if (file)
                            a.unref(file);
                    }
                    a.unref(files);
                }
            a.dialogDestroy(done->dialog);
            a.unref(std::exchange(done->dialog, nullptr));
            done->chosen(std::move(paths));
        } catch (...) {
            if (done->dialog) {
                a.dialogDestroy(done->dialog);
                a.unref(done->dialog);
            }
            try {
                log::error("WebKitGTK: a file dialog handler failed");
            } catch (...) { }
        }
    }
    static void onFileResponse(Object, int response, FileRequest* request) noexcept {
        request->owner->finishFileRequest(request, response == -3);  // GTK_RESPONSE_ACCEPT
    }

    // "closed" can come before the action of the chosen item: the answer is given from an idle callback.
    static void onPopupClosed(Object, GtkWindowControl* self) noexcept {
        if (self->popup && !self->popup->source)
            self->popup->source = self->a.idleAdd(200, onPopupClosedLater, self, nullptr);
    }

public:
    GtkWindowControl(Object gtkWindow, Object gtkBox, Object webView) : window(gtkWindow), box(gtkBox), view(webView) { }
    ~GtkWindowControl() override {
        *self = nullptr;
        grabber.reset();
        trayIcon.clear();
        if (tracker)
            a.sourceRemove(tracker);
        finishPopup();
        while (!fileRequests.empty())
            finishFileRequest(fileRequests.back().get(), false);
        removeMenu();
    }

    /// Whether a handler of a menu, of the tray or of a global shortcut is running.
    [[nodiscard]] bool handling() const noexcept {
        return *running > 0;
    }
    /// The web view the page's coordinates are those of, null when the window shows none: a window whose view is replaced
    /// says it, before the view it had is destroyed.
    void showsView(Object webView) {
        if (webView != view)
            finishPopup();
        view = webView;
    }

    /// Whether this control still lives, for the satellites of its window: they outlive it when the first window ends first.
    [[nodiscard]] std::shared_ptr<GtkWindowControl*> liveness() const {
        return self;
    }
    /// `other` becomes a satellite of this window: it stays above it, and the shortcuts of the menu answer in it too.
    void addSatellite(Object other) {
        a.transientFor(other, window);
        equip(satellites.emplace_back(Satellite{other}));
    }
    /// Before `other` is destroyed.
    void removeSatellite(Object other) {
        const auto found = std::ranges::find(satellites, other, &Satellite::window);
        if (found == satellites.end())
            return;
        strip(*found);
        a.transientFor(other, nullptr);
        satellites.erase(found);
    }
    /// For tests: the satellites of this window, and those the shortcuts of the menu answer in.
    [[nodiscard]] std::pair<std::size_t, std::size_t> satelliteCounts() const {
        return {satellites.size(), static_cast<std::size_t>(std::ranges::count_if(satellites, [](const Satellite& satellite) {
                    return satellite.shortcuts != nullptr;
                }))};
    }

    /// Once the window is mapped: follows its normal position. `known` is where it was put, should it open maximized.
    void trackPosition(std::optional<std::pair<int, int>> known) {
        normalPosition = known;
        if (!tracker && x11())
            tracker = a.timeoutAdd(0, 100, onSample, this, nullptr);
    }

    /// For tests: the menu items the toolkit still holds a handler for, in the whole process.
    [[nodiscard]] static std::size_t liveChoices() noexcept {
        return Choice::live;
    }
    /// For tests: which titles of the menu bar can be opened.
    [[nodiscard]] std::vector<bool> barSensitivity() const {
        std::vector<bool> result;
        for (auto title = menuBar ? a.firstChild(menuBar) : nullptr; title; title = a.nextSibling(title))
            result.push_back(a.getSensitive(title) != 0);
        return result;
    }

    [[nodiscard]] WindowFeatures features() override {
        const bool onX11 = x11().has_value();
        return {.position        = onX11,
                .size            = true,
                .maximize        = true,
                .fullscreen      = true,
                .minimize        = true,
                .alwaysOnTop     = onX11,
                .minimumSize     = true,
                .menu            = true,
                .contextMenu     = true,
                .tray            = sni::StatusNotifierItem::available(),
                .globalShortcuts = onX11 && x11::GlobalShortcuts::available(),
                .title           = true,
                .screens         = onX11,
                .fileDialogs     = a.fileDialogs()};
    }

    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> placement() override {
        WindowPlacement result;
        result.maximized  = a.isMaximized(window) != 0;
        result.fullscreen = a.isFullscreen(window) != 0;
        // GDK_TOPLEVEL_STATE_MINIMIZED, which only X11 reports: no Wayland protocol tells a window that it is minimized.
        if (const auto surface = a.nativeSurface(window))
            result.minimized = (a.toplevelState(surface) & 1u) != 0;
        a.defaultSize(window, &result.width, &result.height);
        if (result.maximized || result.fullscreen) {
            result.width  = a.width(window);
            result.height = a.height(window);
        }
        const auto target = x11();
        if (!target && target.error() == WindowFailure::notOpen)
            return std::unexpected(WindowFailure::notOpen);
        if (target) {
            int           x = 0, y = 0;
            unsigned long child = 0;
            if (a.xTranslate(target->display, target->window, a.xRoot(target->display), 0, 0, &x, &y, &child)) {
                const auto [left, top] = frameExtents(*target);
                result.x               = x - left;
                result.y               = y - top;
            }
        }
        return result;
    }

    [[nodiscard]] std::expected<WindowPlacement, WindowFailure> restorablePlacement() override {
        auto result = placement();
        if (result)
            result->minimized = false;                               // a window does not open minimized
        if (result && (result->maximized || result->fullscreen)) {
            a.defaultSize(window, &result->width, &result->height);  // GTK keeps the size from before
            result->x = result->y = std::nullopt;
            if (normalPosition && x11()) {
                result->x = normalPosition->first;
                result->y = normalPosition->second;
            }
        }
        return result;
    }

    /// The monitors of the X display, each in the pixels a window position is given in (GDK divides them by the scale of the
    /// monitor); the whole X screen when GDK lists none. Empty without an X display.
    [[nodiscard]] std::vector<ScreenArea> screens() const {
        const auto target = x11();
        if (!target)
            return {};
        std::vector<ScreenArea> areas;
        if (const auto monitors = a.displayMonitors(a.surfaceDisplay(a.nativeSurface(window)))) {
            for (unsigned i = 0, count = a.itemCount(monitors); i < count; ++i) {
                const auto monitor = a.itemAt(monitors, i);
                if (!monitor)
                    continue;
                WindowApi::Rectangle geometry{};
                a.monitorGeometry(monitor, &geometry);
                const auto scale = std::max(1, a.monitorScale(monitor));
                areas.push_back({geometry.x * scale, geometry.y * scale, geometry.width * scale, geometry.height * scale});
                a.unref(monitor);
            }
        }
        if (areas.empty()) {
            const auto screen = a.xDefaultScreen(target->display);
            areas.push_back({0, 0, a.xScreenWidth(target->display, screen), a.xScreenHeight(target->display, screen)});
        }
        return areas;
    }

    WindowStatus move(int x, int y) override {
        const auto target = x11();
        if (!target)
            return std::unexpected(target.error());
        a.xMove(target->display, target->window, x, y);
        a.xSync(target->display, 0);
        return {};
    }
    WindowStatus resize(int newWidth, int newHeight) override {
        if (newWidth <= 0 || newHeight <= 0)
            return std::unexpected(WindowFailure::invalid);
        a.setDefaultSize(window, newWidth, newHeight);
        return {};
    }
    WindowStatus setMaximized(bool on) override {
        rememberPosition();
        (on ? a.maximize : a.unmaximize)(window);
        return {};
    }
    WindowStatus setFullscreen(bool on) override {
        rememberPosition();
        (on ? a.fullscreen : a.unfullscreen)(window);
        return {};
    }
    WindowStatus minimize() override {
        a.minimize(window);
        return {};
    }
    WindowStatus setAlwaysOnTop(bool on) override {
        const auto target = x11();
        if (!target)
            return std::unexpected(target.error());
        // The EWMH request a window manager honours; the layout of XClientMessageEvent, padded to the size of XEvent.
        union {
            struct {
                int           type;
                unsigned long serial;
                int           sendEvent;
                Object        display;
                unsigned long window;
                unsigned long messageType;
                int           format;
                long          data[5];
            } message;
            long padding[24];
        } event;
        std::memset(&event, 0, sizeof event);
        event.message.type        = 33;  // ClientMessage
        event.message.window      = target->window;
        event.message.messageType = a.xAtom(target->display, "_NET_WM_STATE", 0);
        event.message.format      = 32;
        event.message.data[0]     = on ? 1 : 0;
        event.message.data[1]     = static_cast<long>(a.xAtom(target->display, "_NET_WM_STATE_ABOVE", 0));
        event.message.data[3]     = 1;                        // a normal application
        constexpr long mask       = (1L << 19) | (1L << 20);  // SubstructureNotifyMask | SubstructureRedirectMask
        const auto     sent       = a.xSendEvent(target->display, a.xRoot(target->display), 0, mask, &event);
        a.xFlush(target->display);
        if (!sent)
            return std::unexpected(WindowFailure::failed);
        return {};
    }
    WindowStatus setMinimumSize(int minimumWidth, int minimumHeight) override {
        if (minimumWidth < 0 || minimumHeight < 0)
            return std::unexpected(WindowFailure::invalid);
        a.sizeRequest(window, minimumWidth > 0 ? minimumWidth : -1, minimumHeight > 0 ? minimumHeight : -1);
        return {};
    }
    [[nodiscard]] std::expected<std::vector<ScreenArea>, WindowFailure> screenAreas() override {
        if (!x11())
            return std::unexpected(WindowFailure::unsupported);
        return screens();
    }
    [[nodiscard]] std::expected<std::string, WindowFailure> title() override {
        const auto* text = a.windowGetTitle(window);
        return std::string(text ? text : "");
    }
    WindowStatus setTitle(std::string_view title) override {
        if (!validTitle(title))
            return std::unexpected(WindowFailure::invalid);
        a.windowTitle(window, std::string(title).c_str());
        return {};
    }

    WindowStatus setMenu(const Menu& menu, Selected selected) override {
        if (!validMenu(menu))
            return std::unexpected(WindowFailure::invalid);
        finishPopup();
        removeMenu();
        if (menu.empty())
            return {};
        menuSelected = counted(std::move(selected));
        group        = a.groupNew();
        std::vector<std::pair<std::string, std::string>> accelerators;
        const auto                                       inherited = withInheritedState(menu);
        const auto                                       model     = buildModel(
            inherited,
            group,
            "wf",
            menuIds,
            accelerators,
            [this](std::string id) {
                return std::function<void()>([this, id = std::move(id)] {
                    if (const auto handler = menuSelected)
                        handler(id);
                });
            },
            true);
        a.insertGroup(window, "wf", group);
        menuBar = a.menuBarNew(model);
        a.unref(model);
        a.boxPrepend(box, menuBar);
        auto title = a.firstChild(menuBar);
        for (const auto& item : inherited) {
            if (item.separator || item.items.empty() || !title)
                continue;
            a.setSensitive(title, item.enabled ? 1 : 0);
            title = a.nextSibling(title);
        }
        menuAccelerators = std::move(accelerators);
        shortcuts        = addShortcuts(window, menuGroup);
        for (auto& satellite : satellites)
            equip(satellite);
        return {};
    }

    WindowStatus setTray(const std::optional<Tray>& tray, Selected selected) override {
        return trayIcon.set(tray, counted(std::move(selected)));
    }

    WindowStatus setGlobalShortcuts(const std::vector<GlobalShortcut>& list, Selected selected) override {
        if (!validGlobalShortcuts(list))
            return std::unexpected(WindowFailure::invalid);
        // The display GTK uses, not only the session's variables: grabs on XWayland miss the keys of Wayland windows.
        if (!x11() || !x11::GlobalShortcuts::available())
            return unsupported();
        if (!grabber)
            grabber = std::make_unique<x11::GlobalShortcuts>(
                [&api = a](std::function<void()> work) {
                    api.idleAdd(0, runPosted, new std::function<void()>(std::move(work)), freePosted);
                },
                [this](std::size_t index) {
                    fireGlobal(index);
                });
        std::vector<Shortcut> keys;
        for (const auto& item : list)
            keys.push_back(*parseShortcut(item.shortcut));
        if (const auto status = grabber->set(keys); !status)
            return status;
        globals        = list;
        globalSelected = counted(std::move(selected));
        return {};
    }

    WindowStatus activate(MenuSource source, std::string_view id) override {
        if (source == MenuSource::global)
            return activateGlobal(id);
        if (source == MenuSource::tray)
            return trayIcon.activate(id);
        const bool  context = source == MenuSource::context;
        const auto& ids     = context ? (popup ? popup->ids : std::vector<std::string>{}) : menuIds;
        const auto  found   = std::ranges::find(ids, id);
        if (found == ids.end())
            return std::unexpected(WindowFailure::invalid);
        const auto name = "i" + std::to_string(found - ids.begin());
        a.activateAction(context ? popup->group : group, name.c_str(), nullptr);
        if (context && popup)
            a.popoverPopdown(popup->popover);
        return {};
    }

    /// Whether a context menu is shown, and dismisses it (tests).
    bool dismissContextMenu() {
        if (!popup)
            return false;
        a.popoverPopdown(popup->popover);
        return true;
    }

protected:
    WindowStatus popUp(const Menu& menu, int x, int y, Closed closed) override {
        if (!view)
            return std::unexpected(WindowFailure::notOpen);
        finishPopup();
        popup         = std::make_unique<Popup>();
        popup->owner  = this;
        popup->closed = std::move(closed);
        popup->group  = a.groupNew();
        std::vector<std::pair<std::string, std::string>> accelerators;
        const auto model = buildModel(withInheritedState(menu), popup->group, "wfc", popup->ids, accelerators, [this](std::string id) {
            return std::function<void()>([this, id = std::move(id)] {
                if (popup)
                    popup->chosen = id;
            });
        });
        popup->popover   = a.popoverNew(model);
        a.unref(model);
        a.insertGroup(popup->popover, "wfc", popup->group);
        a.setParent(popup->popover, box);
        a.popoverArrow(popup->popover, 0);
        double left = x, top = y;
        a.translate(view, box, x, y, &left, &top);
        const WindowApi::Rectangle at{static_cast<int>(left), static_cast<int>(top), 1, 1};
        a.popoverPointing(popup->popover, &at);
        a.connect(popup->popover, "closed", reinterpret_cast<WindowApi::Callback>(onPopupClosed), this, nullptr, 0);
        a.popoverPopup(popup->popover);
        return {};
    }

    WindowStatus runFileDialog(const FileDialog& dialog, FilesChosen chosen) override {
        if (!a.fileDialogs())
            return unsupported();
        // GTK_FILE_CHOOSER_ACTION_OPEN, _SAVE and _SELECT_FOLDER. No labels: the system's own.
        const int  action = dialog.kind == FileDialog::Kind::save ? 1 : dialog.kind == FileDialog::Kind::folder ? 2 : 0;
        const auto native = a.chooserNew(dialog.title.empty() ? nullptr : dialog.title.c_str(), window, action, nullptr, nullptr);
        if (!native)
            return std::unexpected(WindowFailure::failed);
        try {
            a.dialogModal(native, 1);
            a.chooserMultiple(native, dialog.kind == FileDialog::Kind::openMany ? 1 : 0);
            for (const auto& kind : dialog.filters) {
                const auto filter = a.filterNew();
                if (!filter)
                    continue;
                // GTK 4 gives a reference of the filter; were it a floating one, as in GTK 3, it is made ours first.
                if (a.isFloating(filter))
                    a.refSink(filter);
                a.filterName(filter, kind.name.c_str());
                for (const auto& extension : kind.extensions)
                    a.filterPattern(filter, ("*." + extension).c_str());
                a.chooserAddFilter(native, filter);
                a.unref(filter);  // ours; the chooser holds its own
            }
            if (!dialog.directory.empty())
                if (const auto folder = a.fileForPath(dialog.directory.c_str())) {
                    // A folder that cannot be shown leaves the system's choice.
                    void* error = nullptr;
                    a.chooserFolder(native, folder, &error);
                    if (error)
                        a.errorFree(error);
                    a.unref(folder);
                }
            if (!dialog.suggestedName.empty())
                a.chooserName(native, dialog.suggestedName.c_str());
            auto request    = std::make_unique<FileRequest>();
            request->owner  = this;
            request->dialog = native;
            request->chosen = std::move(chosen);
            fileRequests.push_back(std::move(request));
        } catch (...) {
            a.dialogDestroy(native);
            a.unref(native);
            throw;
        }
        a.connect(native, "response", reinterpret_cast<WindowApi::Callback>(onFileResponse), fileRequests.back().get(), nullptr, 0);
        a.dialogShow(native);
        return {};
    }
};

}  // namespace webfront::frontend::detail::webkitgtk
#endif
