// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-22
//
// WebFront — frontend
// Role: The DPI awareness a thread needs to see a lent Win32 window in pixels: the scope of a host's render thread.
// Thread: worker-safe | Alloc: zero-hot-path
// LLM: Windows only, no WebView2 SDK; the context is the calling thread's, so the scope lives and dies on one thread

#pragma once

#if defined(_WIN32)

    #include "../system/WindowsCompat.hpp"

namespace webfront::frontend::win32surface {

/// @brief Makes the calling thread per-monitor DPI aware (v2) while the scope lives, then gives back the context it had.
///
/// A thread that presents into the window the adapter lends (`SurfaceKind::win32Window`) needs it unless the application is
/// already declared per-monitor aware, by its manifest or `SetProcessDpiAwarenessContext`: without it Windows answers a
/// virtualised client area above 100 %, a swapchain takes that size (`currentExtent`) and the system stretches it over the
/// window. Declare it on that thread before it asks the window anything, for as long as it presents:
///
/// @code
/// const webfront::frontend::win32surface::DpiScope dpi;  // first line of the render thread
/// @endcode
class DpiScope {
    DPI_AWARENESS_CONTEXT previous;

public:
    DpiScope() noexcept : previous(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) { }
    /// The awareness of `window`, whose coordinates are then those the thread asks for and gives.
    explicit DpiScope(HWND window) noexcept : previous(window ? SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(window)) : nullptr) { }
    DpiScope(const DpiScope&)            = delete;
    DpiScope& operator=(const DpiScope&) = delete;
    ~DpiScope() {
        if (previous)
            SetThreadDpiAwarenessContext(previous);
    }
};

}  // namespace webfront::frontend::win32surface

#endif
