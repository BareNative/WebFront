// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-14
//
// WebFront — components/graphics
// Role: What a host implements to receive a graphics session: its container, the view it mounts and its events (ADR-031).
// Thread: ui-loop | Alloc: heap-init
// LLM: optional component, no graphics SDK; every call of these interfaces is on the interface thread

// The host side of ADR-031: a toolkit or a mobile system implements SurfaceContainer around a container it owns (a
// widget, an Activity's layout, a UIKit scene). WebFront never closes the container or its loop; it only mounts a view in
// it, watches it and releases what it mounted. Every function here is called on the interface thread of the loop that the
// session was attached to.

#pragma once

#include "Capabilities.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace webfront::graphics {

/// @brief A view's identifier: unique in the process and never reused, 0 meaning no view.
using ViewId = std::uint64_t;

/// @brief A surface's number within its session: increasing and never reused, 0 meaning no surface. A notification or a
/// borrow names it, so that one meant for an earlier surface is recognized even if the native address was reused.
using Generation = std::uint64_t;

/// @brief What the handle of a native surface points to.
enum class SurfaceKind : std::uint8_t {
    test,                 ///< No toolkit: a test's own object.
    win32Window,          ///< `HWND`.
    cocoaLayer,           ///< `CAMetalLayer*` of a macOS view.
    x11Window,            ///< X11 `Window`, carried in the pointer.
    waylandSurface,       ///< `wl_surface*`.
    gtkWidget,            ///< `GtkWidget*`.
    androidNativeWindow,  ///< `ANativeWindow*`.
    uiKitLayer,           ///< `CAMetalLayer*` of a UIKit view.
};

/// @brief A surface the host announces. The host holds its own native reference on `handle` until `release` runs.
struct NativeSurface {
    SurfaceKind kind{SurfaceKind::test};
    void*       handle{nullptr};
    /// Called exactly once, on the interface thread, after the surface was revoked and every borrow returned.
    std::function<void()> release{};
};

/// @brief Why an operation on a session was refused.
enum class SessionError : std::uint8_t {
    wrongThread,          ///< Not called on the interface thread.
    detached,             ///< The session has been detached.
    invalidSurface,       ///< A surface without a handle.
    capabilitiesChanged,  ///< The container no longer offers the configuration the session was given.
};

[[nodiscard]] constexpr std::string_view toString(SessionError error) noexcept {
    switch (error) {
        case SessionError::wrongThread:
            return "not on the interface thread";
        case SessionError::detached:
            return "the session is detached";
        case SessionError::invalidSurface:
            return "the surface has no handle";
        case SessionError::capabilitiesChanged:
            return "the container no longer offers the configuration";
    }
    return "unknown session error";
}

using SessionResult = std::expected<void, SessionError>;

/// @brief What the container is asked to mount.
struct ViewRequest {
    ViewId        view{};
    std::string   url{};
    Configuration configuration{};
};

/// @brief The view a container mounted. Destroying it removes the view from the container, on the interface thread.
class MountedView {
public:
    MountedView()                              = default;
    MountedView(const MountedView&)            = delete;
    MountedView& operator=(const MountedView&) = delete;
    MountedView(MountedView&&)                 = delete;
    MountedView& operator=(MountedView&&)      = delete;
    virtual ~MountedView()                     = default;
};

/// @brief Keeps a container's notifications coming; destroying it stops them. It may be destroyed from inside one of the
/// notifications it delivers.
class Subscription {
public:
    Subscription()                               = default;
    Subscription(const Subscription&)            = delete;
    Subscription& operator=(const Subscription&) = delete;
    Subscription(Subscription&&)                 = delete;
    Subscription& operator=(Subscription&&)      = delete;
    virtual ~Subscription()                      = default;
};

/// @brief What a container tells its session, on the interface thread. The host holds it weakly and drops a notification
/// that no longer has a receiver; one that arrives after the session moved on is ignored.
class ContainerEvents {
public:
    ContainerEvents()                                  = default;
    ContainerEvents(const ContainerEvents&)            = delete;
    ContainerEvents& operator=(const ContainerEvents&) = delete;
    ContainerEvents(ContainerEvents&&)                 = delete;
    ContainerEvents& operator=(ContainerEvents&&)      = delete;
    virtual ~ContainerEvents()                         = default;

    /// The container is gone but may be recreated (an Activity being recreated): the view goes, the session stays.
    virtual SessionResult containerLost() = 0;
    /// The container is gone for good (the window closed, the scene was removed): the session is detached.
    virtual SessionResult containerClosed() = 0;

    /// A surface is ready to present into; it replaces the current one, which is revoked. The session takes `surface` in
    /// every case: when it is refused, its release() has run before this returns.
    virtual std::expected<Generation, SessionError> surfaceAvailable(NativeSurface surface) = 0;
    /// The surface of `generation` is destroyed; `why` goes into the diagnostic. Ignored for an earlier generation.
    virtual SessionResult surfaceLost(Generation generation, std::string why) = 0;
    /// The host could not create a surface: the reason is published.
    virtual SessionResult surfaceFailed(std::string why) = 0;
    /// Borrows are refused until resume(); a borrow in use stays valid.
    virtual SessionResult suspend() = 0;
    virtual SessionResult resume()  = 0;
};

/// @brief A container of a host, able to receive one session's view and surface.
/// The session never keeps a container alive. The host calls containerLost() or containerClosed() before destroying one,
/// which releases the view and the subscription while it is still valid; since it cannot be forced to, what mountView()
/// and watch() return must also stay destructible once the container is gone.
class SurfaceContainer {
public:
    SurfaceContainer()                                   = default;
    SurfaceContainer(const SurfaceContainer&)            = delete;
    SurfaceContainer& operator=(const SurfaceContainer&) = delete;
    SurfaceContainer(SurfaceContainer&&)                 = delete;
    SurfaceContainer& operator=(SurfaceContainer&&)      = delete;
    virtual ~SurfaceContainer()                          = default;

    /// What this container can do, asked before anything is allocated.
    [[nodiscard]] virtual Offer offer() = 0;
    /// Mounts a view that loads the requested URL. Throws, or returns nullptr, when it cannot.
    [[nodiscard]] virtual std::unique_ptr<MountedView> mountView(const ViewRequest& request) = 0;
    /// Reports the container's notifications to `events`. Throws, or returns nullptr, when it cannot.
    [[nodiscard]] virtual std::unique_ptr<Subscription> watch(std::weak_ptr<ContainerEvents> events) = 0;
};

}  // namespace webfront::graphics
