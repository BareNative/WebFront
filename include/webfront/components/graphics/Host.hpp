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

#include "../../ViewAssociation.hpp"
#include "Capabilities.hpp"
#include "Geometry.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace webfront::graphics {

/// @brief A view's identifier: unique in the process and never reused, 0 meaning no view.
using ViewId = std::uint64_t;

/// @brief A surface's number within its session: increasing and never reused, 0 meaning no surface. A notification or a
/// borrow names it, so that one meant for an earlier surface is recognized even if the native address was reused.
using Generation = std::uint64_t;

/// @brief One asynchronous creation of a surface, so that one which completes after a later one is recognized.
using CreationTicket = std::uint64_t;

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
    imageSink,            ///< `ImageSink*` (ImageSink.hpp): the host shows the images the engine gives it, imported or copied.
};

/// @brief A surface the host announces. The host holds its own native reference on `handle` until `release` runs.
struct NativeSurface {
    SurfaceKind kind{SurfaceKind::test};
    void*       handle{nullptr};
    /// Called exactly once, on the interface thread, after the surface was revoked and every borrow returned.
    std::function<void()> release{};
    /// The ticket of the creation this surface answers, from ContainerEvents::surfaceRequested(); 0 for a surface the
    /// host did not have to create asynchronously.
    CreationTicket ticket{0};
    /// The geometry the surface starts with, published with it. Left empty, the surface is not presentable until
    /// geometryChanged() says otherwise.
    Geometry geometry{};
};

/// @brief Why an operation on a session was refused.
enum class SessionError : std::uint8_t {
    wrongThread,          ///< Not called on the interface thread.
    detached,             ///< The session has been detached.
    invalidSurface,       ///< A surface without a handle.
    capabilitiesChanged,  ///< The container no longer offers the configuration the session was given.
    superseded,           ///< A later creation was requested or announced since.
    invalidGeometry,      ///< Values that are not finite, negative sizes or a scale that is not positive.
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
        case SessionError::superseded:
            return "a later surface creation replaced this one";
        case SessionError::invalidGeometry:
            return "the geometry is not valid";
    }
    return "unknown session error";
}

using SessionResult = std::expected<void, SessionError>;

/// @brief What awaitIdle() found.
enum class IdleStatus : std::uint8_t {
    idle,        ///< Nothing is borrowed and the revoked surfaces are released.
    timedOut,    ///< Something is still borrowed: nothing was released under it.
    presenting,  ///< The surface is still available: suspend or lose it first.
};

/// @brief What the container is asked to mount.
struct ViewRequest {
    ViewId        view{};
    std::string   url{};
    Configuration configuration{};
    /// The proof the view must present, when the session was given ViewProofs: run viewLaunchScript(launch) at the start
    /// of the view's documents. Never give it to a system browser. Empty without ViewProofs.
    ViewLaunch launch{};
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

    /// The host starts creating a surface asynchronously: its result, a surface or a failure, carries this ticket. A later
    /// request or announcement makes it stale.
    virtual std::expected<CreationTicket, SessionError> surfaceRequested() = 0;
    /// A surface is ready to present into; it replaces the current one, which is revoked. The session takes `surface` in
    /// every case, whatever the calling thread: a refused one is released on the interface thread, before this returns when
    /// called there.
    virtual std::expected<Generation, SessionError> surfaceAvailable(NativeSurface surface) = 0;
    /// The surface of `generation` is destroyed; `why` goes into the diagnostic. Ignored for an earlier generation.
    virtual SessionResult surfaceLost(Generation generation, std::string why) = 0;
    /// The host could not create a surface: the reason is published. Ignored for a stale ticket.
    virtual SessionResult surfaceFailed(std::string why, CreationTicket ticket) = 0;
    /// The geometry, visibility or refresh rate of the surface of `generation` changed. Ignored for an earlier generation.
    /// A host whose notifications may arrive out of order numbers what it captured, increasing for one surface: a number
    /// not greater than the last accepted one is ignored. 0 means the notifications are delivered in order.
    virtual SessionResult geometryChanged(Generation generation, const Geometry& geometry, std::uint64_t sequence) = 0;
    /// Borrows are refused until resume(); a borrow in use stays valid.
    virtual SessionResult suspend() = 0;
    virtual SessionResult resume()  = 0;
    /// For a system that takes the surface back when its callback returns (Android's `surfaceDestroyed`): after `surfaceLost()`, or
    /// after the session left this container, waits, at most `timeout`, until the surface of `generation` is released. `idle` is the only
    /// answer that allows the callback to return. After `suspend()`, for a system that only forbids the GPU (UIKit in the background), the
    /// surface stays the host's and `idle` says that nobody borrows it. It names a generation, so that a session presenting elsewhere by now is not waited for.
    virtual std::expected<IdleStatus, SessionError> awaitRelease(Generation generation, std::chrono::milliseconds timeout) = 0;
};

/// @brief A container of a host, able to receive one session's view and surface.
/// The session never keeps a container alive. The host calls containerLost() or containerClosed() before destroying one,
/// which releases the view and the subscription while it is still valid; since it cannot be forced to, what mountView()
/// and watch() return must also stay destructible once the container is gone.
/// A notification sent from inside watch() cannot release the subscription watch() has not returned yet: the container
/// stays valid until watch() returns, by which time the session has released everything.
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
    /// What it does with each type of pointer under `routing`. Claims nothing unless the adapter says so.
    [[nodiscard]] virtual InputLimits inputLimits([[maybe_unused]] InputRouting routing) {
        return {};
    }
    /// Mounts a view that loads the requested URL. Throws, or returns nullptr, when it cannot.
    [[nodiscard]] virtual std::unique_ptr<MountedView> mountView(const ViewRequest& request) = 0;
    /// Reports the container's notifications to `events`. Throws, or returns nullptr, when it cannot.
    [[nodiscard]] virtual std::unique_ptr<Subscription> watch(std::weak_ptr<ContainerEvents> events) = 0;
    /// The window the views are in, which the application then controls on behalf of their pages (UI::windowControl(), the
    /// window service). Null, the default, when the container has no window of its own to lend.
    [[nodiscard]] virtual std::shared_ptr<frontend::HostedWindow> hostedWindow() {
        return nullptr;
    }
};

}  // namespace webfront::graphics
