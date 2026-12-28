// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-27
//
// WebFront — examples
// Role: The monitors of the GTK display, and the move of a window from one to another (#932).
// Thread: ui-loop | Alloc: unrestricted
// LLM: an instrument of the measures and of the tests; a Wayland client cannot place its window, but it chooses the monitor its full screen covers

#pragma once

#include <webfront/frontend/WebKitGTKSurface.hpp>

#if defined(__linux__) && defined(WEBFRONT_EMBED_WEBKITGTK)

    #include <chrono>
    #include <stdexcept>
    #include <string>
    #include <thread>
    #include <vector>

    #include <dlfcn.h>

namespace nativerender::gtkstage {

/// A monitor of the display. `handle` is GTK's, valid while the monitor is connected.
struct Monitor {
    void*       handle{nullptr};
    std::string connector{};  ///< "DP-3", ...; empty when the display does not say.
    double      refreshHz{0};
};

/// GTK's functions for monitors, which the adapter does not need: from the library it already loaded.
class MonitorApi {
    void* module = dlopen("libgtk-4.so.1", RTLD_NOW | RTLD_LOCAL);

    template <typename Function>
    Function symbol(const char* name) {
        const auto result = module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
        if (!result)
            throw std::runtime_error(std::string("GTK 4: missing runtime symbol ") + name);
        return result;
    }

public:
    void* (*monitors)(void*)                  = symbol<decltype(monitors)>("gdk_display_get_monitors");
    const char* (*connector)(void*)           = symbol<decltype(connector)>("gdk_monitor_get_connector");
    void (*fullscreenOnMonitor)(void*, void*) = symbol<decltype(fullscreenOnMonitor)>("gtk_window_fullscreen_on_monitor");
    void (*unref)(void*)                      = symbol<decltype(unref)>("g_object_unref");
};

inline MonitorApi& monitorApi() {
    static MonitorApi table;
    return table;
}

inline Monitor describe(void* handle) {
    const char* name = handle ? monitorApi().connector(handle) : nullptr;
    return {handle, name ? name : "", handle ? webfront::frontend::gtksurface::detail::gtk().refreshRate(handle) / 1000.0 : 0};
}

inline std::vector<Monitor> monitors() {
    auto&                g    = webfront::frontend::gtksurface::detail::gtk();
    const auto           list = monitorApi().monitors(g.displayDefault());
    std::vector<Monitor> found;
    for (unsigned index = 0; index < g.itemCount(list); ++index) {
        const auto handle = g.itemAt(list, index);
        found.push_back(describe(handle));
        monitorApi().unref(handle);  // the display keeps it
    }
    return found;
}

/// The monitor that shows most of an open window; without a handle when GTK does not know yet.
inline Monitor monitorOf(webfront::frontend::gtksurface::Window& window) {
    auto&      g       = webfront::frontend::gtksurface::detail::gtk();
    const auto surface = window.nativeHandle() ? g.nativeSurface(window.nativeHandle()) : nullptr;
    return describe(surface ? g.monitorAtSurface(g.displayDefault(), surface) : nullptr);
}

/// A monitor other than the window's; without a handle when there is none.
inline Monitor anotherMonitor(webfront::frontend::gtksurface::Window& window) {
    const auto home = monitorOf(window);
    for (const auto& monitor : monitors())
        if (home.handle && monitor.handle != home.handle)
            return monitor;
    return {};
}

/// Puts the window on that monitor, with the size it had: it covers the monitor, then leaves the full screen there. False when the
/// compositor did not do so in time.
inline bool moveToMonitor(webfront::frontend::gtksurface::Window& window, const Monitor& target, std::chrono::milliseconds within = std::chrono::seconds(5)) {
    const auto limit = std::chrono::steady_clock::now() + within;
    const auto reach = [&](bool fullscreen) {
        while (window.isFullscreen() != fullscreen || monitorOf(window).handle != target.handle) {
            if (window.closed() || std::chrono::steady_clock::now() > limit)
                return false;
            if (!window.pump())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    };
    if (!window.nativeHandle())
        return false;
    monitorApi().fullscreenOnMonitor(window.nativeHandle(), target.handle);
    const bool covered = reach(true);
    window.setFullscreen(false);
    return covered && reach(false);
}

}  // namespace nativerender::gtkstage

#endif
