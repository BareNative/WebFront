// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-15
//
// WebFront — frontend
// Role: A GTK 4 window with a WebKitGTK 6 view beside a widget that shows the images of an engine (ADR-031, #930).
// Thread: ui-loop | Alloc: unrestricted
// LLM: optional adapter; only the stable C ABI crosses dlopen, no GTK header; GTK 4 has no native target widget, so the surface is an ImageSink

// A desktop container of the graphics contract for Linux (docs/NATIVE_RENDERING_LINUX.md). The window holds a `GtkPicture`
// beside a WebKitGTK view (panel layout). GTK 4 gives a foreign swapchain no widget to present into, so the surface it lends
// is an `ImageSink` (components/graphics/ImageSink.hpp): the engine hands it DMA-BUF images, which GTK imports as a
// `GdkDmabufTexture`, or pixels that it copies. The two are different presentations and are never exchanged silently:
//  - `Presentation::cpuImageCopy` is always offered;
//  - `Presentation::imageImport` is offered only after `validateImport()` imported a real DMA-BUF of this machine, rendered
//    by a GL or Vulkan renderer of GTK (a Cairo renderer would copy), and read back the pixels the engine wrote.
//
// Everything here runs on the GTK main thread, except the sink, which any engine thread may call. The window never runs a loop
// of its own for a session: `loop()` is an interface loop that GTK's main context serves with an idle source, and `run()` /
// `pump()` only turn that context.

#pragma once

#include "../components/graphics/Desktop.hpp"
#include "../components/graphics/ImageSink.hpp"
#include "../components/graphics/NativeInput.hpp"
#include "../components/graphics/PageWindows.hpp"
#include "../components/graphics/WindowCapture.hpp"
#include "../ContentPolicy.hpp"
#include "../Platform.hpp"
#include "../ViewAssociation.hpp"
#include "UIExecutor.hpp"
#include "WebKitGTK.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(WEBFRONT_EMBED_WEBKITGTK) && WEBFRONT_TARGET_LINUX

    #include <cstdlib>
    #include <cstring>

    #include <dlfcn.h>
    #include <unistd.h>

namespace webfront::frontend::gtksurface {

namespace webkitgtk = ::webfront::frontend::detail::webkitgtk;

/// @brief Which windowing system GTK runs on.
enum class Backend : std::uint8_t { wayland, x11, other };

[[nodiscard]] constexpr std::string_view toString(Backend backend) noexcept {
    switch (backend) {
        case Backend::wayland:
            return "wayland";
        case Backend::x11:
            return "x11";
        case Backend::other:
            return "other";
    }
    return "unknown";
}

/// @brief What this GTK, on this display, can do for the surface; filled once the toolkit runs.
struct Environment {
    unsigned    gtkMajor{0}, gtkMinor{0}, gtkMicro{0};
    Backend     backend{Backend::other};
    std::string renderer{};             ///< The GSK renderer of the window ("GskNglRenderer", ...), empty before the window is realized.
    bool        dmabufTextures{false};  ///< GTK 4.14 or later: GdkDmabufTextureBuilder exists.
    std::size_t dmabufFormats{0};       ///< The (fourcc, modifier) pairs the display imports.
    bool        importValidated{false};
    std::string importDiagnostic{};     ///< Why imageImport is not offered, or how it was validated.
};

namespace detail {

/// Symbols that WebKitGTK.hpp's table does not have. The module stays loaded for the process, as there.
class Gtk {
    void* module = dlopen("libwebkitgtk-6.0.so.4", RTLD_NOW | RTLD_LOCAL);

    template <typename Function>
    Function symbol(const char* name) {
        if (!module)
            throw std::runtime_error("GTK 4: cannot load libwebkitgtk-6.0.so.4 (and with it GTK 4); install the WebKitGTK 6.0 runtime");
        const auto result = reinterpret_cast<Function>(dlsym(module, name));
        if (!result)
            throw std::runtime_error(std::string("GTK 4: missing runtime symbol ") + name);
        return result;
    }
    template <typename Function>
    Function optionalSymbol(const char* name) {
        return module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
    }

public:
    using Object = void*;

    unsigned (*major)() = symbol<decltype(major)>("gtk_get_major_version");
    unsigned (*minor)() = symbol<decltype(minor)>("gtk_get_minor_version");
    unsigned (*micro)() = symbol<decltype(micro)>("gtk_get_micro_version");

    Object (*pictureNew)()                                                              = symbol<decltype(pictureNew)>("gtk_picture_new");
    void (*pictureSetPaintable)(Object, Object)                                         = symbol<decltype(pictureSetPaintable)>("gtk_picture_set_paintable");
    void (*pictureFit)(Object, int)                                                     = optionalSymbol<decltype(pictureFit)>("gtk_picture_set_content_fit");
    void (*hexpand)(Object, int)                                                        = symbol<decltype(hexpand)>("gtk_widget_set_hexpand");
    void (*vexpand)(Object, int)                                                        = symbol<decltype(vexpand)>("gtk_widget_set_vexpand");
    int (*widgetWidth)(Object)                                                          = symbol<decltype(widgetWidth)>("gtk_widget_get_width");
    int (*widgetHeight)(Object)                                                         = symbol<decltype(widgetHeight)>("gtk_widget_get_height");
    int (*scaleFactor)(Object)                                                          = symbol<decltype(scaleFactor)>("gtk_widget_get_scale_factor");
    int (*mapped)(Object)                                                               = symbol<decltype(mapped)>("gtk_widget_get_mapped");
    unsigned (*addTick)(Object, int (*)(Object, Object, void*), void*, void (*)(void*)) = symbol<decltype(addTick)>("gtk_widget_add_tick_callback");
    void (*removeTick)(Object, unsigned)                                                = symbol<decltype(removeTick)>("gtk_widget_remove_tick_callback");
    void (*boxRemove)(Object, Object)                                                   = symbol<decltype(boxRemove)>("gtk_box_remove");
    Object (*nativeSurface)(Object)                                                     = symbol<decltype(nativeSurface)>("gtk_native_get_surface");
    Object (*nativeRenderer)(Object)                                                    = optionalSymbol<decltype(nativeRenderer)>("gtk_native_get_renderer");
    const char* (*typeNameOf)(void*)                                                    = symbol<decltype(typeNameOf)>("g_type_name_from_instance");
    Object (*displayDefault)()                                                          = symbol<decltype(displayDefault)>("gdk_display_get_default");
    Object (*monitorAtSurface)(Object, Object) = symbol<decltype(monitorAtSurface)>("gdk_display_get_monitor_at_surface");
    int (*refreshRate)(Object)                 = symbol<decltype(refreshRate)>("gdk_monitor_get_refresh_rate");
    double (*surfaceScale)(Object)             = optionalSymbol<decltype(surfaceScale)>("gdk_surface_get_scale");
    int (*isA)(void*, std::uintptr_t)          = symbol<decltype(isA)>("g_type_check_instance_is_a");
    std::uintptr_t (*waylandDisplayType)()     = optionalSymbol<decltype(waylandDisplayType)>("gdk_wayland_display_get_type");
    std::uintptr_t (*x11DisplayType)()         = optionalSymbol<decltype(x11DisplayType)>("gdk_x11_display_get_type");

    Object (*bytesNew)(const void*, std::size_t)                 = symbol<decltype(bytesNew)>("g_bytes_new");
    Object (*memoryTexture)(int, int, int, Object, std::size_t)  = symbol<decltype(memoryTexture)>("gdk_memory_texture_new");
    void (*textureDownload)(Object, unsigned char*, std::size_t) = symbol<decltype(textureDownload)>("gdk_texture_download");
    int (*textureWidth)(Object)                                  = symbol<decltype(textureWidth)>("gdk_texture_get_width");
    int (*textureHeight)(Object)                                 = symbol<decltype(textureHeight)>("gdk_texture_get_height");

    // GTK 4.14: absent on an older runtime, which then offers no import.
    Object (*dmabufFormats)(Object)                                       = optionalSymbol<decltype(dmabufFormats)>("gdk_display_get_dmabuf_formats");
    std::size_t (*formatsCount)(Object)                                   = optionalSymbol<decltype(formatsCount)>("gdk_dmabuf_formats_get_n_formats");
    void (*formatAt)(Object, std::size_t, std::uint32_t*, std::uint64_t*) = optionalSymbol<decltype(formatAt)>("gdk_dmabuf_formats_get_format");
    Object (*builderNew)()                                                = optionalSymbol<decltype(builderNew)>("gdk_dmabuf_texture_builder_new");
    void (*builderDisplay)(Object, Object)                                = optionalSymbol<decltype(builderDisplay)>("gdk_dmabuf_texture_builder_set_display");
    void (*builderWidth)(Object, unsigned)                                = optionalSymbol<decltype(builderWidth)>("gdk_dmabuf_texture_builder_set_width");
    void (*builderHeight)(Object, unsigned)                               = optionalSymbol<decltype(builderHeight)>("gdk_dmabuf_texture_builder_set_height");
    void (*builderFourcc)(Object, std::uint32_t)                          = optionalSymbol<decltype(builderFourcc)>("gdk_dmabuf_texture_builder_set_fourcc");
    void (*builderModifier)(Object, std::uint64_t)            = optionalSymbol<decltype(builderModifier)>("gdk_dmabuf_texture_builder_set_modifier");
    void (*builderPremultiplied)(Object, int)                 = optionalSymbol<decltype(builderPremultiplied)>("gdk_dmabuf_texture_builder_set_premultiplied");
    void (*builderPlanes)(Object, unsigned)                   = optionalSymbol<decltype(builderPlanes)>("gdk_dmabuf_texture_builder_set_n_planes");
    void (*builderFd)(Object, unsigned, int)                  = optionalSymbol<decltype(builderFd)>("gdk_dmabuf_texture_builder_set_fd");
    void (*builderOffset)(Object, unsigned, unsigned)         = optionalSymbol<decltype(builderOffset)>("gdk_dmabuf_texture_builder_set_offset");
    void (*builderStride)(Object, unsigned, unsigned)         = optionalSymbol<decltype(builderStride)>("gdk_dmabuf_texture_builder_set_stride");
    Object (*builderBuild)(Object,
                           void (*)(void*),
                           void*,
                           webkitgtk::Api::Error**)           = optionalSymbol<decltype(builderBuild)>("gdk_dmabuf_texture_builder_build");
    Object (*widgetPaintable)(Object)                         = symbol<decltype(widgetPaintable)>("gtk_widget_paintable_new");
    void (*paintableSnapshot)(Object, Object, double, double) = symbol<decltype(paintableSnapshot)>("gdk_paintable_snapshot");
    Object (*snapshotNew)()                                   = symbol<decltype(snapshotNew)>("gtk_snapshot_new");
    Object (*snapshotNode)(Object)                            = symbol<decltype(snapshotNode)>("gtk_snapshot_free_to_node");
    Object (*renderTexture)(Object, Object, const void*)      = symbol<decltype(renderTexture)>("gsk_renderer_render_texture");
    void (*nodeUnref)(Object)                                 = symbol<decltype(nodeUnref)>("gsk_render_node_unref");
    Object (*overlayNew)()                                    = symbol<decltype(overlayNew)>("gtk_overlay_new");
    void (*overlaySetChild)(Object, Object)                   = symbol<decltype(overlaySetChild)>("gtk_overlay_set_child");
    void (*overlayAdd)(Object, Object)                        = symbol<decltype(overlayAdd)>("gtk_overlay_add_overlay");
    void (*overlayRemove)(Object, Object)                     = symbol<decltype(overlayRemove)>("gtk_overlay_remove_overlay");
    Object (*widgetPick)(Object, double, double, int)         = symbol<decltype(widgetPick)>("gtk_widget_pick");
    // Telling the web view its pointer is gone (#1049): GTK makes no event of its own for it, its controllers take the signal.
    Object (*observeControllers)(Object)     = symbol<decltype(observeControllers)>("gtk_widget_observe_controllers");
    unsigned (*itemCount)(Object)            = symbol<decltype(itemCount)>("g_list_model_get_n_items");
    Object (*itemAt)(Object, unsigned)       = symbol<decltype(itemAt)>("g_list_model_get_item");  ///< A reference of the caller's.
    std::uintptr_t (*motionControllerType)() = symbol<decltype(motionControllerType)>("gtk_event_controller_motion_get_type");
    double (*widgetGetOpacity)(Object)       = symbol<decltype(widgetGetOpacity)>("gtk_widget_get_opacity");
    void (*unfullscreen)(Object)             = symbol<decltype(unfullscreen)>("gtk_window_unfullscreen");
    int (*isFullscreen)(Object)              = symbol<decltype(isFullscreen)>("gtk_window_is_fullscreen");
    // The colour of the window (`Options::background`): a style sheet for a class that its content alone has.
    Object (*cssNew)()                                   = symbol<decltype(cssNew)>("gtk_css_provider_new");
    void (*cssLoad)(Object, const char*, std::ptrdiff_t) = symbol<decltype(cssLoad)>("gtk_css_provider_load_from_data");
    void (*addCssClass)(Object, const char*)             = symbol<decltype(addCssClass)>("gtk_widget_add_css_class");
    void (*addStyle)(Object, Object, unsigned)           = symbol<decltype(addStyle)>("gtk_style_context_add_provider_for_display");
    void (*removeStyle)(Object, Object)                  = symbol<decltype(removeStyle)>("gtk_style_context_remove_provider_for_display");
    int (*isAncestor)(Object, Object)                    = symbol<decltype(isAncestor)>("gtk_widget_is_ancestor");
    void (*loadHtml)(Object, const char*, const char*)   = symbol<decltype(loadHtml)>("webkit_web_view_load_html");
    int (*isLoading)(Object)                             = symbol<decltype(isLoading)>("webkit_web_view_is_loading");
    int (*mainIteration)(Object, int)                    = symbol<decltype(mainIteration)>("g_main_context_iteration");
    void (*formatsUnref)(Object)                         = optionalSymbol<decltype(formatsUnref)>("gdk_dmabuf_formats_unref");
    // Routing by regions: a controller that sees every event of the overlay before the web view does.
    struct Point2f {
        float x{0}, y{0};
    };
    Object (*legacyNew)()                                             = symbol<decltype(legacyNew)>("gtk_event_controller_legacy_new");
    void (*controllerPhase)(Object, int)                              = symbol<decltype(controllerPhase)>("gtk_event_controller_set_propagation_phase");
    void (*addController)(Object, Object)                             = symbol<decltype(addController)>("gtk_widget_add_controller");
    void (*removeController)(Object, Object)                          = symbol<decltype(removeController)>("gtk_widget_remove_controller");
    void (*surfaceTransform)(Object, double*, double*)                = symbol<decltype(surfaceTransform)>("gtk_native_get_surface_transform");
    int (*computePoint)(Object, Object, const Point2f*, Point2f*)     = symbol<decltype(computePoint)>("gtk_widget_compute_point");
    int (*eventType)(Object)                                          = symbol<decltype(eventType)>("gdk_event_get_event_type");
    Object (*eventSurface)(Object)                                    = symbol<decltype(eventSurface)>("gdk_event_get_surface");
    int (*eventPosition)(Object, double*, double*)                    = symbol<decltype(eventPosition)>("gdk_event_get_position");
    int (*eventEmulated)(Object)                                      = symbol<decltype(eventEmulated)>("gdk_event_get_pointer_emulated");
    void* (*eventSequence)(Object)                                    = symbol<decltype(eventSequence)>("gdk_event_get_event_sequence");
    Object (*eventTool)(Object)                                       = symbol<decltype(eventTool)>("gdk_event_get_device_tool");
    unsigned (*eventState)(Object)                                    = symbol<decltype(eventState)>("gdk_event_get_modifier_state");
    int (*eventAxis)(Object, int, double*)                            = symbol<decltype(eventAxis)>("gdk_event_get_axis");
    unsigned (*eventButton)(Object)                                   = symbol<decltype(eventButton)>("gdk_button_event_get_button");
    int (*scrollDirection)(Object)                                    = symbol<decltype(scrollDirection)>("gdk_scroll_event_get_direction");
    void (*scrollDeltas)(Object, double*, double*)                    = symbol<decltype(scrollDeltas)>("gdk_scroll_event_get_deltas");
    int (*scrollUnit)(Object)                                         = optionalSymbol<decltype(scrollUnit)>("gdk_scroll_event_get_unit");
    int (*pinchPhase)(Object)                                         = symbol<decltype(pinchPhase)>("gdk_touchpad_event_get_gesture_phase");
    double (*pinchScale)(Object)                                      = symbol<decltype(pinchScale)>("gdk_touchpad_event_get_pinch_scale");
    double (*pinchAngle)(Object)                                      = symbol<decltype(pinchAngle)>("gdk_touchpad_event_get_pinch_angle_delta");
    int (*windowActive)(Object)                                       = symbol<decltype(windowActive)>("gtk_window_is_active");
    std::int64_t (*clockCounter)(Object)                              = symbol<decltype(clockCounter)>("gdk_frame_clock_get_frame_counter");
    std::int64_t (*clockHistoryStart)(Object)                         = symbol<decltype(clockHistoryStart)>("gdk_frame_clock_get_history_start");
    Object (*clockTimings)(Object, std::int64_t)                      = symbol<decltype(clockTimings)>("gdk_frame_clock_get_timings");
    int (*timingsComplete)(Object)                                    = symbol<decltype(timingsComplete)>("gdk_frame_timings_get_complete");
    std::int64_t (*timingsPresentation)(Object)                       = symbol<decltype(timingsPresentation)>("gdk_frame_timings_get_presentation_time");
    std::int64_t (*timingsRefresh)(Object)                            = symbol<decltype(timingsRefresh)>("gdk_frame_timings_get_refresh_interval");
    std::int64_t (*timingsFrameTime)(Object)                          = symbol<decltype(timingsFrameTime)>("gdk_frame_timings_get_frame_time");
    Object (*evaluateFinish)(Object, Object, webkitgtk::Api::Error**) = symbol<decltype(evaluateFinish)>("webkit_web_view_evaluate_javascript_finish");
};

inline Gtk& gtk() {
    static Gtk instance;
    return instance;
}

}  // namespace detail

/// Two B, G, R, A pixels as read back from a renderer, which may round a channel.
[[nodiscard]] inline bool sameColour(std::uint32_t found, std::uint32_t wanted) noexcept {
    for (int shift = 0; shift < 24; shift += 8)
        if (std::abs(static_cast<int>((found >> shift) & 0xFF) - static_cast<int>((wanted >> shift) & 0xFF)) > 6)
            return false;
    return true;
}

/// @brief The content of a window as its renderer drew it.
using Rendered = graphics::WindowCapture;

/// @brief The part of a window that the engine's threads reach: shows images in the picture, from any thread.
class ImageHost final : public std::enable_shared_from_this<ImageHost> {
public:
    using Object = void*;

    /// The engine's release of an image, which must never throw into GTK or into the window's teardown.
    static void callRelease(std::function<void()>& released) noexcept {
        if (!released)
            return;
        try {
            auto call = std::move(released);
            released  = nullptr;
            call();
        } catch (...) {
            // Nothing can be done with the engine's failure here: the image is no longer ours.
        }
    }

    /// A frame waiting for the interface thread: the latest replaces the one before.
    struct Pending {
        std::vector<std::uint8_t>            pixels{};  ///< CPU copy.
        std::uint32_t                        width{0}, height{0};
        std::size_t                          stride{0};
        std::optional<graphics::DmabufImage> dmabuf{};
        std::function<void()>                released{};
        std::uint64_t                        epoch{0};
    };

    ImageHost()                            = default;
    ImageHost(const ImageHost&)            = delete;
    ImageHost& operator=(const ImageHost&) = delete;

    /// On the interface thread, once the picture exists.
    void attach(Object picture, Object display) {
        const std::scoped_lock lock{mutex};
        target = picture;
        shown  = display;
    }
    /// On the interface thread, before the picture goes: nothing is shown after, and what waits is released.
    void detach() {
        std::function<void()> released;
        {
            const std::scoped_lock lock{mutex};
            target = nullptr;
            if (waiting) {
                released = std::move(waiting->released);
                waiting.reset();
            }
        }
        callRelease(released);
    }
    /// The surface is revoked, replaced or lost: no frame of an earlier generation is shown or kept, the displayed one included,
    /// so that an engine that waits for its last image's release before returning its lease is never waiting for the picture.
    /// On the interface thread.
    void revoke() {
        std::function<void()> released;
        Object                picture{};
        {
            const std::scoped_lock lock{mutex};
            ++epoch;
            picture = target;
            if (waiting) {
                released = std::move(waiting->released);
                waiting.reset();
            }
        }
        callRelease(released);
        if (picture)
            detail::gtk().pictureSetPaintable(picture, nullptr);
    }
    /// A new surface: the previous generation's sink answers `stale` from now on.
    std::uint64_t newEpoch() noexcept {
        return ++epoch;
    }
    [[nodiscard]] std::uint64_t currentEpoch() const noexcept {
        return epoch.load();
    }
    /// On the interface thread: empties the picture if `generation` is still the current one.
    void clearIfCurrent(std::uint64_t generation) {
        Object picture{};
        {
            const std::scoped_lock lock{mutex};
            picture = epoch.load() == generation ? target : nullptr;
        }
        if (picture)
            detail::gtk().pictureSetPaintable(picture, nullptr);
    }

    void setImportValidation(std::vector<graphics::DmabufFormat> formats, std::string diagnostic) {
        const std::scoped_lock lock{mutex};
        validated = std::move(formats);
        why       = std::move(diagnostic);
    }
    [[nodiscard]] std::vector<graphics::DmabufFormat> validatedFormats() const {
        const std::scoped_lock lock{mutex};
        return validated;
    }
    [[nodiscard]] std::string importDiagnostic() const {
        const std::scoped_lock lock{mutex};
        return why;
    }
    [[nodiscard]] std::string failure() {
        const std::scoped_lock lock{mutex};
        return std::exchange(lastError, {});
    }
    /// Frames the interface thread turned into a texture of the picture.
    [[nodiscard]] std::uint64_t shownFrames() const noexcept {
        return framesShown.load();
    }
    [[nodiscard]] std::uint64_t replacedFrames() const noexcept {
        return framesReplaced.load();
    }

    std::expected<void, std::string> presentCpu(std::uint64_t generation, const graphics::CpuImage& image) {
        if (!image.pixels || image.width == 0 || image.height == 0 || image.stride < static_cast<std::size_t>(image.width) * 4)
            return std::unexpected("the image has no pixels, no size or a stride below its width");
        // GTK takes the sizes as int, and the copy must be representable: a stride times a height that wraps would give a short buffer.
        constexpr auto largest = static_cast<std::size_t>(std::numeric_limits<int>::max());
        if (image.width > largest || image.height > largest || image.stride > largest || image.height > std::numeric_limits<std::size_t>::max() / image.stride)
            return std::unexpected("the image is too large to copy");
        Pending frame;
        frame.width  = image.width;
        frame.height = image.height;
        frame.stride = image.stride;
        frame.epoch  = generation;
        frame.pixels.assign(image.pixels, image.pixels + image.stride * image.height);
        return submit(std::move(frame));
    }
    std::expected<void, std::string> presentDmabuf(std::uint64_t generation, const graphics::DmabufImage& image, std::function<void()> released) {
        if (!detail::gtk().builderNew)
            return std::unexpected("this GTK cannot import a DMA-BUF (4.14 or later is needed)");
        if (image.planes.empty() || image.width == 0 || image.height == 0)
            return std::unexpected("the DMA-BUF image has no plane or no size");
        {
            const std::scoped_lock lock{mutex};
            if (validated.empty())
                return std::unexpected("no DMA-BUF import was validated on this display: imageImport is not offered");
            if (std::ranges::find(validated, graphics::DmabufFormat{image.fourcc, image.modifier}) == validated.end())
                return std::unexpected("this format and modifier were not validated on this display: imageImport is offered for "
                                       + std::to_string(validated.size()) + " pair(s) only");
        }
        Pending frame;
        frame.width    = image.width;
        frame.height   = image.height;
        frame.dmabuf   = image;
        frame.released = std::move(released);
        frame.epoch    = generation;
        return submit(std::move(frame));
    }

    /// On the interface thread: builds the texture of the latest waiting frame and gives it to the picture.
    void showWaiting() {
        std::optional<Pending> frame;
        Object                 picture{};
        Object                 display{};
        {
            const std::scoped_lock lock{mutex};
            posted = false;
            if (!waiting)
                return;
            frame = std::move(waiting);
            waiting.reset();
            picture = target;
            display = shown;
        }
        auto& g = detail::gtk();
        if (!picture || frame->epoch != epoch.load()) {
            callRelease(frame->released);
            return;
        }
        Object texture{};
        if (frame->dmabuf)
            texture = dmabufTexture(*frame, display);
        else {
            const auto bytes = g.bytesNew(frame->pixels.data(), frame->pixels.size());
            texture = g.memoryTexture(static_cast<int>(frame->width), static_cast<int>(frame->height), 0 /*B8G8R8A8_PREMULTIPLIED*/, bytes, frame->stride);
            webkitgtk::api().bytesUnref(bytes);
        }
        if (!texture)
            return;                       // the failure is recorded, and a DMA-BUF's release was called
        g.pictureSetPaintable(picture, texture);
        webkitgtk::api().unref(texture);  // the picture holds it; its release runs when the picture lets go of the last texture
        ++framesShown;
    }

    /// Imports a DMA-BUF into a texture, owned by the caller (`unref` it); `released` runs when GTK lets go of it. Empty with the
    /// reason otherwise. On the interface thread.
    [[nodiscard]] std::expected<Object, std::string> importTexture(const graphics::DmabufImage& image, std::function<void()> released) {
        Pending frame;
        frame.width    = image.width;
        frame.height   = image.height;
        frame.dmabuf   = image;
        frame.released = std::move(released);
        Object display = nullptr;
        {
            const std::scoped_lock lock{mutex};
            display = shown;
        }
        const auto texture = dmabufTexture(frame, display);
        if (!texture)
            return std::unexpected(failure());
        return texture;
    }
    /// Shows pixels in the picture at once, outside any generation of the surface: the window's own probes, which an engine's sink
    /// never sees. On the interface thread.
    void showPixels(int width, int height, const std::uint8_t* pixels) {
        Object picture{};
        {
            const std::scoped_lock lock{mutex};
            picture = target;
        }
        if (!picture)
            return;
        auto&      g     = detail::gtk();
        const auto bytes = g.bytesNew(pixels, static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
        const auto image = g.memoryTexture(width, height, 0 /*B8G8R8A8_PREMULTIPLIED*/, bytes, static_cast<std::size_t>(width) * 4);
        webkitgtk::api().bytesUnref(bytes);
        g.pictureSetPaintable(picture, image);
        webkitgtk::api().unref(image);
    }
    /// Gives the picture a texture of the caller's (and keeps no reference); null empties it. On the interface thread.
    void showTexture(Object texture) {
        Object picture{};
        {
            const std::scoped_lock lock{mutex};
            picture = target;
        }
        if (picture)
            detail::gtk().pictureSetPaintable(picture, texture);
    }

private:
    struct Texture {
        std::function<void()> released;
    };
    static void textureGone(void* data) noexcept {
        std::unique_ptr<Texture> owned{static_cast<Texture*>(data)};
        callRelease(owned->released);
    }
    Object dmabufTexture(Pending& frame, Object display) {
        auto&       g       = detail::gtk();
        auto&       a       = webkitgtk::api();
        const auto& image   = *frame.dmabuf;
        const auto  builder = g.builderNew();
        g.builderDisplay(builder, display);
        g.builderWidth(builder, image.width);
        g.builderHeight(builder, image.height);
        g.builderFourcc(builder, image.fourcc);
        g.builderModifier(builder, image.modifier);
        g.builderPremultiplied(builder, image.premultiplied ? 1 : 0);
        g.builderPlanes(builder, static_cast<unsigned>(image.planes.size()));
        for (unsigned plane = 0; plane < image.planes.size(); ++plane) {
            g.builderFd(builder, plane, image.planes[plane].fd);
            g.builderOffset(builder, plane, image.planes[plane].offset);
            g.builderStride(builder, plane, image.planes[plane].stride);
        }
        webkitgtk::Api::Error* error   = nullptr;
        auto*                  owner   = new Texture{std::move(frame.released)};
        const auto             texture = g.builderBuild(builder, textureGone, owner, &error);
        a.unref(builder);
        if (!texture) {
            {
                const std::scoped_lock lock{mutex};
                lastError = error && error->message ? error->message : "GTK refused the DMA-BUF image";
            }
            if (error)
                a.errorFree(error);
            textureGone(owner);  // the build did not keep it: release now
        }
        return texture;
    }
    std::expected<void, std::string> submit(Pending frame) {
        std::function<void()> replaced;
        bool                  post = false;
        {
            const std::scoped_lock lock{mutex};
            if (!target)
                return std::unexpected("the window is closed");
            if (frame.epoch != epoch.load())
                return std::unexpected("the surface was replaced or lost");
            if (waiting) {
                replaced = std::move(waiting->released);
                ++framesReplaced;
            }
            waiting = std::move(frame);
            post    = !std::exchange(posted, true);
        }
        callRelease(replaced);  // never shown: its memory is free at once
        if (post) {
            auto self = shared_from_this();
            webkitgtk::api().idleAddFull(
                0,
                [](void* data) -> int {
                    auto* held = static_cast<std::shared_ptr<ImageHost>*>(data);
                    (*held)->showWaiting();
                    return 0;
                },
                new std::shared_ptr<ImageHost>(std::move(self)),
                [](void* data) {
                    delete static_cast<std::shared_ptr<ImageHost>*>(data);
                });
        }
        return {};
    }

    mutable std::mutex                  mutex;
    Object                              target{nullptr};
    Object                              shown{nullptr};
    std::optional<Pending>              waiting;
    bool                                posted{false};
    std::string                         lastError;
    std::vector<graphics::DmabufFormat> validated;
    std::string                         why{"imageImport was not validated: call validateImport() with an engine that exports a DMA-BUF"};
    std::atomic<std::uint64_t>          epoch{0};
    std::atomic<std::uint64_t>          framesShown{0};
    std::atomic<std::uint64_t>          framesReplaced{0};
};

/// @brief The sink of one generation of the surface; once a later generation exists, it refuses.
class GenerationSink final : public graphics::ImageSink {
public:
    GenerationSink(std::shared_ptr<ImageHost> images, std::uint64_t generation) : host(std::move(images)), epoch(generation) { }

    /// Those of the display, for a stale sink too: the window moves on to the next generation before the engine's lease is revoked, and
    /// a frame started in between would find that the host imports nothing. `presentDmabuf()` refuses it instead.
    [[nodiscard]] std::vector<graphics::DmabufFormat> dmabufFormats() const override {
        return host->validatedFormats();
    }
    [[nodiscard]] std::expected<void, std::string> presentDmabuf(const graphics::DmabufImage& image, std::function<void()> released) override {
        return host->presentDmabuf(epoch, image, std::move(released));
    }
    [[nodiscard]] std::expected<void, std::string> presentCpu(const graphics::CpuImage& image) override {
        return host->presentCpu(epoch, image);
    }
    [[nodiscard]] std::string lastFailure() override {
        return host->failure();
    }

private:
    std::shared_ptr<ImageHost> host;
    std::uint64_t              epoch;
};

/// @brief What GTK knows of one frame it painted, times in microseconds of CLOCK_MONOTONIC.
struct FrameTiming {
    std::int64_t counter{0};
    std::int64_t painted{0};  ///< The frame time of the paint.
    /// GTK's presentation time, 0 when it has none. What it is depends on the backend (GTK 4.22.4). On X11 it is the window
    /// manager's report (`_NET_WM_FRAME_TIMINGS`). On Wayland it is an estimate, the frame callback's time plus one refresh:
    /// GTK uses `wp_presentation` for its predictions only, so it must not be published as a time the display showed a frame.
    std::int64_t presented{0};
    std::int64_t refresh{0};  ///< The refresh interval GTK holds for the frame (on X11, the window manager's), 0 when unknown.
};

/// @brief What the window still holds, for the conformance fixture and for a leak test.
struct Counters {
    std::atomic<std::size_t> views{0};           ///< Mounted web views not destroyed.
    std::atomic<std::size_t> surfaces{0};        ///< Announced and not released.
    std::atomic<std::size_t> released{0};        ///< Releases made.
    std::atomic<std::size_t> releasedTwice{0};   ///< Always 0.
    std::atomic<std::size_t> releasedAbroad{0};  ///< Releases off the interface thread: always 0.
};

/// @brief How the web view sits with the scene.
enum class Layout : std::uint8_t {
    panel,    ///< The web view is a column beside the scene (adjacent viewport).
    overlay,  ///< The web view is drawn over the scene in a GtkOverlay, with a transparent background (overlay), once qualified.
    page,     ///< The web view alone, with no scene: what a second window of the application's pages is made with. It offers no surface.
};

struct Options {
    std::string title{"WebFront native rendering"};
    int         width{1100};
    int         height{640};
    int         panelWidth{360};  ///< The web view's width beside the scene.
    /// The sandbox of the web views: that of the application's WebKitGTK frontend (distribution when `WEBFRONT_DISTRIBUTION` is set).
    /// WebKitGTK takes one mode for the process: a window and a frontend that differ refuse each other, as the frontends do.
    webkitgtk::SandboxMode sandbox{
    #if defined(WEBFRONT_DISTRIBUTION) && WEBFRONT_DISTRIBUTION
        webkitgtk::SandboxMode::distribution
    #else
        webkitgtk::SandboxMode::development
    #endif
    };
    /// Not empty: the window offers no surface and says this, as a toolkit that cannot present (a conformance fixture, or a policy).
    std::string refuseImages{};
    Layout      layout{Layout::panel};
    /// Set: ask GTK for its dark (true) or light (false) theme, title bar included, and the views report it as
    /// `prefers-color-scheme`. Empty: the session decides. It is a setting of the display, so it applies to every window of
    /// the process.
    std::optional<bool> darkTheme{};
    /// 0xRRGGBB of the window where neither the scene nor the page has drawn, such as before the first frame. Empty: the theme's.
    std::optional<std::uint32_t> background{};
    /// The rules every navigation of the view obeys; the application's own origin is the one of the view's URL.
    ContentPolicy contentPolicy{};
};

/// @brief A container that is never offered a surface: the toolkit is missing or has no display, and says why.
class UnavailableContainer final : public graphics::DesktopContainer {
public:
    explicit UnavailableContainer(std::string reason) : why(std::move(reason)) { }
    graphics::Offer offer() override {
        return graphics::Offer::none(why);
    }
    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest&) override {
        return nullptr;
    }

private:
    std::string why;
};

/// @brief The GTK 4 window of the contract.
class Window final : public graphics::DesktopContainer, public std::enable_shared_from_this<Window> {
public:
    using Object = void*;

    /// What an engine renders to prove the import: an image, the pixel at its centre (B, G, R, A in the first four bytes of a
    /// little-endian word) and what to call when the image is no longer used.
    using Probe = graphics::ProbeImage;
    /// The engine's side of the validation: given the formats the display imports, renders a small image of one of them.
    using ProbeFunction = std::function<std::expected<Probe, std::string>(const std::vector<graphics::DmabufFormat>&)>;

    /// Opens the toolkit and builds the window, hidden. Throws std::runtime_error with the reason when GTK 4 or WebKitGTK 6 is
    /// missing, there is no display or this is not the main thread: `orUnavailable()` turns that into a container that refuses.
    [[nodiscard]] static std::shared_ptr<Window> create(Options options = {}) {
        return std::shared_ptr<Window>(new Window(std::move(options)));
    }
    /// The container to give a session when the window cannot be made: it offers nothing, with the reason.
    [[nodiscard]] static std::shared_ptr<graphics::SurfaceContainer> orUnavailable(Options options = {}) {
        try {
            return create(std::move(options));
        } catch (const std::exception& error) {
            return std::make_shared<UnavailableContainer>(error.what());
        }
    }
    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;
    ~Window() override {
        destroy();
    }

    graphics::Offer offer() override {
        if (!settings.refuseImages.empty())
            return graphics::Offer::none(settings.refuseImages);
        if (!window)
            return graphics::Offer::none("the window is closed");
        if (settings.layout == Layout::page)
            return graphics::Offer::none("a window of a page alone has no scene");
        const bool overlay = settings.layout == Layout::overlay;
        if (qualifying)
            return graphics::Offer::none("the overlay is being qualified: attach again when it has finished");
        if (overlay && !overlayProven)
            return graphics::Offer::none(overlayWhy);
        graphics::Offer result;
        const auto      formats = host->validatedFormats();
        for (const auto presentation : {graphics::Presentation::imageImport, graphics::Presentation::cpuImageCopy}) {
            if (presentation == graphics::Presentation::imageImport && formats.empty())
                continue;
            // The page covers the scene, so it receives the inputs and relays the scene's actions: `toolkit` routing would
            // deliver to the view whatever the scene is.
            result.configurations.push_back(
                overlay ? graphics::Configuration{graphics::Composition::overlay, presentation, graphics::InputRouting::page}
                        : graphics::Configuration{graphics::Composition::adjacentViewport, presentation, graphics::InputRouting::toolkit});
            // With regions the window chooses who receives each gesture; without a router, the page keeps them all.
            if (overlay)
                result.configurations.push_back({graphics::Composition::overlay, presentation, graphics::InputRouting::regions});
        }
        return result;
    }

    /// The mouse is routed by the overlay; touch and pen take the same path but no device was verified.
    graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        using graphics::InputSupport;
        if (settings.layout != Layout::overlay || !overlayProven)
            return {};
        if (routing == graphics::InputRouting::regions)
            return {.mouse = InputSupport::routed, .touch = InputSupport::unverified, .pen = InputSupport::unverified};
        if (routing == graphics::InputRouting::page)
            return {.mouse = InputSupport::pageOnly, .touch = InputSupport::unverified, .pen = InputSupport::unverified};
        return {};
    }
    /// Interface thread, overlay only. From now on, a gesture that starts outside the regions of `routed`'s router goes to the
    /// router's scene instead of the page; an empty `routed` gives the page everything again. The keyboard stays the page's.
    void routeInputs(graphics::RoutedInput routed);

    std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override;
    /// Mounts a view that shows `html` (a test, a diagnostic page); it is subject to the same rules as `mountView()` for what it navigates to.
    [[nodiscard]] std::unique_ptr<graphics::MountedView> mountHtml(std::string html);

    /// What a measured overlay showed: the pixels at two places of the window as the renderer composited them.
    struct OverlayProof {
        std::uint32_t scene{0};    ///< Where the page is transparent: must be the scene's colour.
        std::uint32_t control{0};  ///< Under the page's opaque control: must be the control's colour.
        bool          sceneThrough{false};
        bool          controlOver{false};
        bool          pageOwnsInput{false};    ///< The toolkit gives the page, not the scene, a point over a transparent area.
        bool          pageHasViewport{false};  ///< The page was laid out with a size: `innerWidth`, `innerHeight` and `devicePixelRatio`.
        std::string   diagnostic{};
    };
    /// The opacity of the window while it is being qualified: one step of the 255 GTK keeps.
    static constexpr double probeOpacity = 0.004;
    /// Qualifies the overlay layout on this window and display: loads a probe page with a transparent background and an opaque
    /// control over a scene of a known colour, renders the widget tree and reads the pixels back. `overlay` is offered only if the
    /// scene shows through the page, the control is drawn over the scene, and the page receives the inputs. On the interface
    /// thread, with the window shown. The outcome stays in `overlayProof()`; a refusal has its reason there and in `offer()`.
    ///
    /// The proof takes more than a second and paints test colours: the window is all but transparent meanwhile, and gets its
    /// opacity back before this returns. A window shown before the call therefore appears once the display is judged.
    ///
    /// `probePage` replaces the page of the proof: for a test that must see a page which hides the scene refused.
    std::expected<OverlayProof, std::string>         qualifyOverlay(std::string probePage = {});
    [[nodiscard]] const std::optional<OverlayProof>& overlayProof() const noexcept {
        return overlayResult;
    }

    /// Runs a script in the last mounted view and gives its value as a string: for a test or a diagnostic. Empty without a view,
    /// when the script failed, or when it did not answer within `within`. On the interface thread; it serves GTK's events meanwhile.
    [[nodiscard]] std::optional<std::string> evaluate(const std::string& script, std::chrono::milliseconds within = std::chrono::seconds(10));
    /// Keeps what GTK says of the frames it paints from now on (at most `most`), or stops and forgets. See `FrameTiming::presented`
    /// for what a presentation time is worth: without a window manager that reports it (Xvfb), it stays 0.
    void recordFrameTimings(bool record, std::size_t most = 100'000) {
        timingLimit = record ? most : 0;
        timings.clear();
        lastTimed = -1;
    }
    /// The frames GTK completed since `recordFrameTimings(true)`, oldest first. On the interface thread.
    [[nodiscard]] const std::vector<FrameTiming>& frameTimings() const noexcept {
        return timings;
    }
    /// Shows the window.
    void show() {
        if (!window)
            return;
        api().windowPresent(window);
        control->trackPosition(std::nullopt);
    }
    /// The control of this window (position, size, state, title, menus), as `UI::windowControl()` gives it to its page: usable on
    /// the interface thread until the window closes.
    [[nodiscard]] WindowControlRef windowControl() const {
        return hosted->control();
    }
    [[nodiscard]] std::shared_ptr<HostedWindow> hostedWindow() override {
        return hosted;
    }
    /// Runs the main context until `quit()`; for an application whose loop this is.
    void run() {
        if (!loop)
            loop = api().loopNew(nullptr, 0);
        api().loopRun(loop);
    }
    void quit() {
        if (loop)
            api().loopQuit(loop);
    }
    /// Runs the main context until the window is closed and destroyed: a program with no loop of its own ends with it, after it
    /// has given back the borrows of its engines (`Session::awaitIdle`).
    void runUntilClosed() {
        while (window)
            detail::gtk().mainIteration(nullptr, 1);
    }
    /// Handles the events that are ready, without waiting; false when there were none.
    bool pump() {
        bool any = false;
        for (int round = 0; round < 64 && detail::gtk().mainIteration(nullptr, 0); ++round)
            any = true;
        return any;
    }
    /// The interface loop of this window: work scheduled on its executor runs on the GTK main thread.
    [[nodiscard]] UIExecutorHost& interfaceLoop() noexcept {
        return *uiHost;
    }
    /// The sink of the current surface, for a test; an engine gets it from its lease.
    [[nodiscard]] graphics::ImageSink& sink() noexcept {
        return *currentSink;
    }
    [[nodiscard]] const std::shared_ptr<ImageHost>& images() const noexcept {
        return host;
    }
    [[nodiscard]] Environment environment() {
        auto&       g = detail::gtk();
        Environment result;
        result.gtkMajor    = g.major();
        result.gtkMinor    = g.minor();
        result.gtkMicro    = g.micro();
        const auto display = g.displayDefault();
        if (g.waylandDisplayType && g.isA(display, g.waylandDisplayType()))
            result.backend = Backend::wayland;
        else if (g.x11DisplayType && g.isA(display, g.x11DisplayType()))
            result.backend = Backend::x11;
        if (window && g.nativeRenderer)
            if (const auto renderer = g.nativeRenderer(window))
                result.renderer = g.typeNameOf(renderer);
        result.dmabufTextures   = g.builderNew != nullptr;
        result.dmabufFormats    = displayFormats().size();
        const auto validated    = host->validatedFormats();
        result.importValidated  = !validated.empty();
        result.importDiagnostic = host->importDiagnostic();
        return result;
    }

    /// Offers `imageImport` only if a DMA-BUF that the engine renders is imported by GTK and read back as written, on a GL or
    /// Vulkan renderer. The window must be shown and have had a frame, so that GTK has a renderer. On the interface thread. The
    /// refusal, with its reason, stays in `environment().importDiagnostic`.
    std::expected<void, std::string> validateImport(const ProbeFunction& probe) {
        auto&      g       = detail::gtk();
        const auto env     = environment();
        const auto refused = [&](std::string reason) -> std::expected<void, std::string> {
            host->setImportValidation({}, reason);
            return std::unexpected(std::move(reason));
        };
        if (!g.builderNew)
            return refused("GTK " + std::to_string(env.gtkMajor) + "." + std::to_string(env.gtkMinor)
                           + " has no DMA-BUF texture import (4.14 or later is needed)");
        const auto accepted = displayFormats();
        if (accepted.empty())
            return refused("the display advertises no DMA-BUF format to import");
        if (env.renderer.empty() || env.renderer.find("Cairo") != std::string::npos)
            return refused("the renderer of the window is "
                           + (env.renderer.empty() ? std::string{"not known yet (show the window and let it draw a frame)"} : env.renderer)
                           + ", which would copy the image on the CPU");
        auto produced = probe(accepted);
        if (!produced)
            return refused("the engine could not render an image to import: " + produced.error());
        // The image goes through the window's renderer, as every frame will, and what that renderer drew is read back.
        const auto texture = host->importTexture(produced->image, std::move(produced->released));
        if (!texture)
            return refused(texture.error());
        host->showTexture(*texture);
        const auto drawn = renderContent();
        host->showTexture(nullptr);
        api().unref(*texture);
        if (!drawn)
            return refused("the renderer could not draw the imported image: " + drawn.error());
        const auto at = [&](double x, double y) {
            return drawn->at(x, y);
        };
        const auto read = at(pictureSize().first / 2.0, pictureSize().second / 2.0);
        if (!sameColour(read, produced->centre))
            return refused("the renderer drew something else than the image the engine rendered (read " + std::to_string(read) + ", expected "
                           + std::to_string(produced->centre) + ")");
        std::vector<graphics::DmabufFormat> usable{
            {produced->image.fourcc, produced->image.modifier}
        };
        host->setImportValidation(std::move(usable),
                                  "validated on GTK " + std::to_string(env.gtkMajor) + "." + std::to_string(env.gtkMinor) + " with the " + env.renderer
                                      + " renderer: a " + std::to_string(produced->image.width) + "x" + std::to_string(produced->image.height)
                                      + " DMA-BUF of modifier " + std::to_string(produced->image.modifier)
                                      + " was imported, drawn by the renderer and read back as rendered; GTK does not say whether it then copied the image");
        return {};
    }

    /// The toolkit starts making the surface and completes it only at `completeSurface()`: for a creation that takes time, and
    /// for the tests that need to place events inside it.
    void deferSurface() {
        holding = true;
        if (!announced && !pendingTicket)
            pendingTicket = windowSurfaceRequested();
    }
    void completeSurface() noexcept {
        holding = false;
    }
    /// While held, the window announces no surface by itself: the application decides when (see `deferSurface()`).
    void holdSurface(bool hold) noexcept {
        holding = hold;
    }
    /// The geometry last published to the session, empty before the surface.
    [[nodiscard]] const std::optional<graphics::Geometry>& publishedGeometry() const noexcept {
        return published;
    }
    [[nodiscard]] bool surfaceRequested() const noexcept {
        return pendingTicket.has_value();
    }
    [[nodiscard]] bool surfaceAnnounced() const noexcept {
        return announced;
    }
    /// A surface that was being made is refused, as a toolkit that could not create it.
    void failPendingSurface(std::string why) {
        if (pendingTicket)
            windowSurfaceFailed(std::move(why), std::exchange(pendingTicket, std::nullopt).value());
    }
    /// The target of the surface is gone (the display, the compositor or the widget): engines stop, and a new one is made.
    void dropTarget(std::string why) {
        announced = false;
        pendingTicket.reset();
        host->revoke();  // the picture shows nothing of the lost surface, whatever the engine still holds
        windowSurfaceLost(std::move(why));
    }
    /// A new session replaces the one the window served: it starts from no surface, and what the old one showed goes.
    [[nodiscard]] std::unique_ptr<graphics::Subscription> watch(std::weak_ptr<graphics::ContainerEvents> events) override {
        resetAnnouncement();
        return DesktopContainer::watch(std::move(events));
    }
    /// The session let go: nothing of its surface stays on screen, and the next session gets a surface of its own.
    void watchEnded() override {
        resetAnnouncement();
    }
    /// The user closes the window.
    void close() {
        if (window)
            api().windowClose(window);
    }
    /// Gives the picture this size, in logical units, and the window the room for it beside the panel.
    void resize(int width, int height) {
        api().widgetSizeRequest(picture, width, height);
        api().windowSize(window, width + (settings.layout == Layout::panel ? settings.panelWidth : 0), height);
    }
    /// Asks the compositor to make the window cover its monitor, or to give it back its size. It is a request: it takes effect
    /// after some turns of the loop, when the geometry published to the session follows, and a display without a window
    /// manager (a bare X server) ignores it. Interface thread; nothing once the window is closed.
    void setFullscreen(bool on) {
        if (window)
            on ? api().windowFullscreen(window) : detail::gtk().unfullscreen(window);
    }
    /// Whether the window covers its monitor now, as the compositor says. Interface thread.
    [[nodiscard]] bool isFullscreen() {
        return window && detail::gtk().isFullscreen(window) != 0;
    }
    /// The title of the window. Interface thread; nothing once the window is closed.
    void setTitle(const std::string& title) {
        if (window)
            api().windowTitle(window, title.c_str());
    }
    /// The `GtkWindow*` of this window, for what the adapter does not offer. Null once the window is closed. Use it on the
    /// interface thread only, and do not keep it: GTK destroys it when the window closes. It stays the adapter's: do not
    /// destroy it, change its child or disconnect its handlers.
    [[nodiscard]] void* nativeHandle() const noexcept {
        return window;
    }
    /// The size of the picture, in logical units, as GTK allocated it.
    [[nodiscard]] std::pair<int, int> pictureSize() {
        return picture ? std::pair{detail::gtk().widgetWidth(picture), detail::gtk().widgetHeight(picture)} : std::pair{0, 0};
    }
    [[nodiscard]] bool closed() const noexcept {
        return window == nullptr;
    }
    /// Draws the content of the window with its renderer, to a texture read back to memory: what a user would see of the picture and
    /// the views, composited. Waits, within `within`, for the window to be sized and drawable. On the interface thread, window shown.
    [[nodiscard]] std::expected<Rendered, std::string> renderContent(std::chrono::milliseconds within = std::chrono::seconds(10));
    /// True while this object lives: a view that outlives the window asks before it touches it.
    [[nodiscard]] std::shared_ptr<bool> alive() const noexcept {
        return aliveFlag;
    }
    [[nodiscard]] const std::shared_ptr<Counters>& counters() const noexcept {
        return held;
    }

private:
    friend class View;
    friend class graphics::PageWindows<Window>;

    static webkitgtk::Api& api() {
        return webkitgtk::api();
    }

    explicit Window(Options options) : settings(std::move(options)), host(std::make_shared<ImageHost>()), uiHost(std::make_shared<UIExecutorHost>()) {
        webkitgtk::initialize(settings.sandbox);
        auto& a = api();
        auto& g = detail::gtk();
        if (settings.darkTheme)
            if (const auto preferences = a.settingsDefault())
                a.objectSet(preferences, "gtk-application-prefer-dark-theme", *settings.darkTheme ? 1 : 0, nullptr);
        window = a.windowNew();
        a.windowTitle(window, settings.title.c_str());
        a.windowSize(window, settings.width, settings.height);
        const bool overlay = settings.layout == Layout::overlay;
        outerBox           = a.refSink(a.boxNew(1 /*GTK_ORIENTATION_VERTICAL*/, 0));  // the menu bar, when there is one, and the content
        content            = a.refSink(overlay ? g.overlayNew() : a.boxNew(0 /*GTK_ORIENTATION_HORIZONTAL*/, 0));
        if (settings.background)
            paintBackground(*settings.background);
        picture = a.refSink(g.pictureNew());
        if (g.pictureFit)
            g.pictureFit(picture, 0 /*GTK_CONTENT_FIT_FILL: the engine draws the size of the widget*/);
        g.hexpand(picture, 1);
        g.vexpand(picture, 1);
        if (overlay)
            g.overlaySetChild(content, picture);
        else
            a.boxAppend(content, picture);
        if (settings.layout == Layout::page)
            a.widgetVisible(picture, 0);
        a.boxAppend(outerBox, content);
        a.windowChild(window, outerBox);
        control = std::make_unique<webkitgtk::GtkWindowControl>(window, outerBox, nullptr);
        host->attach(picture, g.displayDefault());
        closeHandler   = a.connect(window, "close-request", reinterpret_cast<webkitgtk::Api::Callback>(onCloseRequest), this, nullptr, 0);
        destroyHandler = a.connect(window, "destroy", reinterpret_cast<webkitgtk::Api::Callback>(onDestroyed), this, nullptr, 0);
        tick           = g.addTick(picture, onTick, this, nullptr);
        mapHandler     = a.connect(picture, "map", reinterpret_cast<webkitgtk::Api::Callback>(onVisibility), this, nullptr, 0);
        unmapHandler   = a.connect(picture, "unmap", reinterpret_cast<webkitgtk::Api::Callback>(onVisibility), this, nullptr, 0);
        // The loop: GTK's main context runs the executor's jobs, woken from any thread by an idle source.
        uiHost->attach([host = std::weak_ptr<UIExecutorHost>{uiHost}] {
            auto* waker = new std::weak_ptr<UIExecutorHost>(host);
            api().idleAddFull(
                0,
                [](void* data) -> int {
                    if (const auto target = static_cast<std::weak_ptr<UIExecutorHost>*>(data)->lock())
                        target->drain();
                    return 0;
                },
                waker,
                [](void* data) {
                    delete static_cast<std::weak_ptr<UIExecutorHost>*>(data);
                });
        });
        currentSink = std::make_shared<GenerationSink>(host, 0);
        hosted      = std::make_shared<HostedWindow>(uiHost->executor());
        hosted->publish(*control);
        if (settings.layout != Layout::page) {
            pages = std::make_unique<graphics::PageWindows<Window>>(*this, hosted);
            hosted->opensPages(
                [this](HostedPage wanted) {
                    pages->open(std::move(wanted));
                },
                [this](const std::string& page) {
                    return pages->close(page);
                });
        }
    }

    // What graphics::PageWindows asks of the window of a page.
    static std::shared_ptr<Window> besideFirst(Window& first, const WindowOptions& wanted) {
        Options made    = first.settings;
        made.layout     = Layout::page;
        made.title      = wanted.title;
        made.width      = wanted.width;
        made.height     = wanted.height;
        made.background = graphics::backgroundOf(wanted).or_else([&] {
            return first.settings.background;
        });
        auto result     = create(std::move(made));
        if (wanted.frameless)
            api().windowDecorated(result->window, 0);
        if (wanted.satellite && first.control) {
            first.control->addSatellite(result->window);
            result->ownerControl = first.control->liveness();
        }
        return result;
    }
    void present() {
        show();
    }
    [[nodiscard]] WindowControl* controlOf() noexcept {
        return control.get();
    }
    static bool inModalLoop() noexcept {
        return false;  // the menus and the dialogs of GTK run on the main context, like the rest
    }
    void settleLater() noexcept { }
    void destroySoon() {
        api().widgetVisible(window, 0);
        graphics::detail::postToInterface(uiHost->executor(), uiHost->executor().session(), [this, life = std::weak_ptr<bool>{aliveFlag}] {
            if (const auto lives = life.lock(); !lives || !*lives || !window)
                return;
            control.reset();
            api().windowDestroy(window);  // "destroy" forgets it
        });
    }
    /// The window goes, whoever closes it: its second windows first, then what reaches its page, then its control.
    void leaveApplication() noexcept {
        if (pages)
            pages->closeAll();
        if (const auto told = std::exchange(closing, nullptr))
            told();
        hosted->retract();
        if (const auto owner = std::exchange(ownerControl, nullptr); owner && *owner && window)
            (*owner)->removeSatellite(window);
    }

    /// Under the scene and the page: the content covers the whole window, and `renderContent()` reads it.
    void paintBackground(std::uint32_t colour) {
        static std::atomic<unsigned> numbers{0};
        auto&                        g    = detail::gtk();
        const auto                   name = "webfront-scene-" + std::to_string(++numbers);
        char                         text[8]{};
        std::snprintf(text, sizeof text, "#%06x", static_cast<unsigned>(colour & 0xFFFFFFU));
        const auto sheet = "." + name + " { background: " + text + "; }";
        style            = g.cssNew();
        g.cssLoad(style, sheet.c_str(), -1);
        g.addStyle(g.displayDefault(), style, 600 /*GTK_STYLE_PROVIDER_PRIORITY_APPLICATION*/);
        g.addCssClass(content, name.c_str());
    }

    [[nodiscard]] std::vector<graphics::DmabufFormat> displayFormats() {
        auto&                               g = detail::gtk();
        std::vector<graphics::DmabufFormat> result;
        if (!g.dmabufFormats || !g.formatsCount || !g.formatAt)
            return result;
        const auto formats = g.dmabufFormats(g.displayDefault());
        if (!formats)
            return result;
        for (std::size_t index = 0; index < g.formatsCount(formats); ++index) {
            graphics::DmabufFormat format;
            g.formatAt(formats, index, &format.fourcc, &format.modifier);
            result.push_back(format);
        }
        return result;
    }

    [[nodiscard]] graphics::Geometry geometry() {
        auto&      g       = detail::gtk();
        const int  width   = g.widgetWidth(picture);
        const int  height  = g.widgetHeight(picture);
        const auto surface = g.nativeSurface(window);
        double     scale   = g.surfaceScale && surface ? g.surfaceScale(surface) : static_cast<double>(g.scaleFactor(picture));
        if (!(scale > 0))
            scale = 1;
        std::optional<double> refresh;
        if (surface)
            if (const auto monitor = g.monitorAtSurface(g.displayDefault(), surface))
                if (const int milliHertz = g.refreshRate(monitor); milliHertz > 0)
                    refresh = milliHertz / 1000.0;
        return {
            .bounds    = {.x = 0, .y = 0, .width = static_cast<double>(width), .height = static_cast<double>(height)},
            .scale     = scale,
            .rotation  = graphics::Rotation::none,
            .safeArea  = {},
            .visible   = g.mapped(picture) != 0 && width > 0 && height > 0,
            .refreshHz = refresh
        };
    }

    void resetAnnouncement() {
        announced = false;
        pendingTicket.reset();
        published.reset();
        host->revoke();
    }
    /// Publishes the geometry when the picture is shown or hidden, as well as at each frame.
    static void onVisibility(Object, Window* self) noexcept {
        try {
            if (self->window)
                self->tickOnce();
        } catch (...) {
            // The session refused a notification that changes nothing here.
        }
    }
    void tickOnce() {
        if (!window || holding)
            return;
        auto&      g     = detail::gtk();
        const auto ready = g.mapped(picture) != 0 && g.widgetWidth(picture) > 0 && g.widgetHeight(picture) > 0;
        if (!announced && !pendingTicket && ready)
            pendingTicket = windowSurfaceRequested();  // empty while nothing watches: asked again at the next tick
        if (pendingTicket && ready) {
            const auto ticket = *std::exchange(pendingTicket, std::nullopt);
            const auto where  = geometry();
            host->revoke();  // a surface replaces the one before: its frames, displayed or waiting, are released
            const auto epoch = host->currentEpoch();
            currentSink      = std::make_shared<GenerationSink>(host, epoch);
            graphics::NativeSurface surface{
                .kind   = graphics::SurfaceKind::imageSink,
                .handle = currentSink.get(),
                .release =
                    [sink = currentSink, shared = host, epoch, counts = held, thread = uiThread, once = std::make_shared<std::atomic<bool>>(false)] {
                        if (once->exchange(true))
                            ++counts->releasedTwice;
                        else {
                            ++counts->released;
                            --counts->surfaces;
                        }
                        if (std::this_thread::get_id() != thread)
                            ++counts->releasedAbroad;
                        shared->clearIfCurrent(epoch);
                    },
                .ticket   = ticket,
                .geometry = where};
            ++held->surfaces;
            if (windowSurface(std::move(surface), ticket)) {
                announced = true;
                published = where;
            }
        } else if (announced) {
            const auto now = geometry();
            if (!published || !(now == *published)) {
                published = now;
                windowResized(now);
            }
        }
    }
    void collectTimings(Object clock) {
        auto&              g        = detail::gtk();
        const std::int64_t painting = g.clockCounter(clock);
        if (lastTimed < 0)  // GTK keeps the timings of the frames before the recording started: they are not part of it
            lastTimed = painting - 1;
        // A frame is complete a few frames after it was painted: the next tick takes up where this one stopped.
        for (std::int64_t counter = std::max(lastTimed + 1, g.clockHistoryStart(clock)); counter < painting && timings.size() < timingLimit; ++counter) {
            const auto frame = g.clockTimings(clock, counter);
            if (frame && !g.timingsComplete(frame))
                return;
            if (frame)
                timings.push_back({counter, g.timingsFrameTime(frame), g.timingsPresentation(frame), g.timingsRefresh(frame)});
            lastTimed = counter;
        }
    }
    static int onTick(Object, Object clock, void* data) noexcept {
        try {
            if (static_cast<Window*>(data)->timingLimit > 0 && clock)
                static_cast<Window*>(data)->collectTimings(clock);
            static_cast<Window*>(data)->tickOnce();
        } catch (...) {
            // A notification that the session refuses changes nothing here.
        }
        return 1;  // G_SOURCE_CONTINUE
    }
    static int onCloseRequest(Object, Window* self) noexcept {
        try {
            self->releaseInputs(graphics::ReleaseCause::detached);
            self->resetAnnouncement();
            self->leaveApplication();
            self->windowClosed();  // the session detaches and destroys the view while the window still exists
        } catch (...) {
            // Closing goes on: the window is leaving.
        }
        if (self->control && self->control->handling()) {
            // Closed by a handler of the window's own menu: the control cannot go under it, nor the window before the control.
            self->destroySoon();
            return 1;
        }
        self->control.reset();  // before the widgets it uses
        return 0;               // the default handler destroys the window
    }
    static void onDestroyed(Object, Window* self) noexcept {
        self->hosted->retract();
        self->control.reset();
        self->window = nullptr;  // GTK is destroying the widgets
        self->host->revoke();
        self->host->detach();
    }
    void destroy() noexcept {
        input      = {};  // the application's router may already be gone
        *aliveFlag = false;
        auto& a    = api();
        leaveApplication();
        pages.reset();
        if (window) {
            // A window that goes with its session attached ends the session's use of it, as a close request does.
            try {
                windowClosed();
            } catch (...) {
                // The session's own teardown is not this window's to report.
            }
            a.disconnect(window, closeHandler);
            a.disconnect(window, destroyHandler);
            if (activeHandler)
                a.disconnect(window, std::exchange(activeHandler, 0));
            if (picture) {
                a.disconnect(picture, mapHandler);
                a.disconnect(picture, unmapHandler);
            }
            host->detach();
            control.reset();
            const auto toplevel = std::exchange(window, nullptr);
            a.windowDestroy(toplevel);
        }
        if (style) {
            detail::gtk().removeStyle(detail::gtk().displayDefault(), style);
            a.unref(std::exchange(style, nullptr));
        }
        if (picture)
            a.unref(std::exchange(picture, nullptr));
        if (content)
            a.unref(std::exchange(content, nullptr));
        if (outerBox)
            a.unref(std::exchange(outerBox, nullptr));
        if (loop)
            a.loopUnref(std::exchange(loop, nullptr));
        uiHost->close();
    }

    // Routing by regions. A gesture stays with whoever got its start, whatever the router takes back meanwhile: the events of
    // the page's go on to it untouched, the others stop here.
    static int onInput(Object controller, Object event, void* data) {
        static_cast<void>(controller);
        try {
            return static_cast<Window*>(data)->routeEvent(event) ? 1 : 0;
        } catch (...) {
            return 0;  // no exception crosses GTK
        }
    }
    static void onActive(Object, Object, void* data) {
        auto* self = static_cast<Window*>(data);
        try {
            if (self->window && !detail::gtk().windowActive(self->window))
                self->releaseInputs(graphics::ReleaseCause::focusLost);
        } catch (...) {
            // As above.
        }
    }
    static std::chrono::nanoseconds now() {
        return std::chrono::steady_clock::now().time_since_epoch();
    }
    /// The position of an event in the overlay, in logical units.
    [[nodiscard]] std::optional<graphics::Point> positionOf(Object event) const {
        auto&  g = detail::gtk();
        double x = 0, y = 0, tx = 0, ty = 0;
        if (!g.eventPosition(event, &x, &y))
            return std::nullopt;
        g.surfaceTransform(window, &tx, &ty);
        const detail::Gtk::Point2f from{static_cast<float>(x - tx), static_cast<float>(y - ty)};
        detail::Gtk::Point2f       to{};
        if (!g.computePoint(window, content, &from, &to))
            return std::nullopt;
        return graphics::Point{to.x, to.y};
    }
    /// True when the event stops here.
    bool routeEvent(Object event);
    /// The pointer passed from the page to the scene: the web view is told it left, as it is when the pointer leaves the
    /// widget, so that the page's hover ends, `:hover` included (#1049).
    void leavePage() {
        if (views.empty())
            return;
        auto&      g           = detail::gtk();
        auto&      a           = api();
        const auto controllers = g.observeControllers(views.back());
        for (unsigned index = 0, count = g.itemCount(controllers); index < count; ++index)
            if (const auto controller = g.itemAt(controllers, index)) {
                if (g.isA(controller, g.motionControllerType()))
                    a.emitByName(controller, "leave");
                a.unref(controller);
            }
        a.unref(controllers);
    }
    void follow(const graphics::Route& route) {
        if (route.leavePage)
            leavePage();
    }
    void releaseInputs(graphics::ReleaseCause cause) {
        if (!input)
            return;
        static_cast<void>(mouse.cancel(lastPointer, now()));
        static_cast<void>(input.router->release(cause));
        // What is left of a touch of the scene still stops here, but it no longer holds back anything else.
        for (auto& [contact, owner] : touches)
            if (owner != graphics::Recipient::page)
                owner = graphics::Recipient::none;
    }

    graphics::RoutedInput                              input{};
    graphics::MouseStream                              mouse{};
    graphics::Point                                    lastPointer{};
    std::optional<graphics::Recipient>                 mouseOwner;  ///< Of the press seen, until every button is up.
    graphics::Recipient                                pinchOwner{graphics::Recipient::none};
    double                                             pinchedTo{1.0};
    std::map<graphics::ContactId, graphics::Recipient> touches;
    std::optional<bool>                                emulatedStops;  ///< Of the press GTK made of a touch.
    Object                                             inputController{nullptr};
    unsigned long                                      activeHandler{0};

    Options                                 settings;
    std::vector<Object>                     views;  ///< The web views mounted, the last one is that of the session.
    std::vector<FrameTiming>                timings;
    std::size_t                             timingLimit{0};
    std::int64_t                            lastTimed{-1};
    std::shared_ptr<bool>                   aliveFlag = std::make_shared<bool>(true);
    std::shared_ptr<Counters>               held      = std::make_shared<Counters>();
    std::thread::id                         uiThread  = std::this_thread::get_id();
    std::shared_ptr<ImageHost>              host;
    std::shared_ptr<UIExecutorHost>         uiHost;
    Object                                  window{nullptr};
    Object                                  outerBox{nullptr};  ///< The child of the window: `content` under the menu bar.
    Object                                  content{nullptr};
    Object                                  picture{nullptr};
    Object                                  loop{nullptr};
    Object                                  style{nullptr};  ///< The style sheet of `Options::background`.
    unsigned long                           closeHandler{0};
    unsigned long                           destroyHandler{0};
    unsigned long                           mapHandler{0};
    unsigned long                           unmapHandler{0};
    unsigned                                tick{0};
    std::shared_ptr<GenerationSink>         currentSink;
    bool                                    holding{false};
    bool                                    announced{false};
    std::optional<graphics::CreationTicket> pendingTicket;
    std::optional<graphics::Geometry>       published;
    bool                                    overlayProven{false};
    bool                                    qualifying{false};
    std::string                             overlayWhy{"the overlay layout is not qualified on this display: call qualifyOverlay()"};
    std::optional<OverlayProof>             overlayResult;

    std::shared_ptr<HostedWindow>                  hosted;
    std::unique_ptr<webkitgtk::GtkWindowControl>   control;       ///< Until the window closes.
    std::shared_ptr<webkitgtk::GtkWindowControl*>  ownerControl;  ///< Of a satellite: the control of the first window, null once it is gone.
    std::unique_ptr<graphics::PageWindows<Window>> pages;         ///< The second windows; none for a window that is one.
    std::function<void()>                          closing;       ///< Of a second window: tells the first that it closes.
};

/// @brief The web view of a window: loads the plan's URL, with the proof, and obeys the content policy.
class View final : public graphics::MountedView {
public:
    View(Window& window, graphics::ViewLoad plan, webfront::detail::BoundContentPolicy rules, std::string html = {})
        : owner(&window), policy(std::move(rules)), alive(window.alive()) {
        auto&          a       = Window::api();
        const auto     data    = webkitgtk::profileDirectory("XDG_DATA_HOME", ".local/share");
        const auto     cache   = webkitgtk::profileDirectory("XDG_CACHE_HOME", ".cache");
        const auto     network = a.networkNew(data.c_str(), cache.c_str());
        Window::Object context;
        {
            webkitgtk::DevelopmentSandboxEnvironment environment(window.settings.sandbox);
            context = a.contextNew();
        }
        view = a.refSink(a.objectNew(a.viewType(), "web-context", context, "network-session", network, nullptr));
        a.unref(context);
        a.unref(network);
        if (!plan.startScript.empty()) {
            const auto script = a.scriptNew(plan.startScript.c_str(), 1 /*top frame*/, 0 /*document start*/, nullptr, nullptr);
            a.scriptAdd(a.contentManager(view), script);
            a.scriptUnref(script);
        }
        counters = window.held;
        ++counters->views;
        overlay = window.settings.layout == Layout::overlay;
        if (overlay) {
            const float transparent[4] = {0, 0, 0, 0};  // GdkRGBA: the scene shows through where the page paints nothing
            a.viewBackground(view, transparent);
        } else if (window.settings.layout == Layout::panel)
            a.widgetSizeRequest(view, window.settings.panelWidth, -1);
        else if (const auto colour = window.settings.background) {
            const auto channel = [&](int shift) {
                return static_cast<float>((*colour >> shift) & 0xFFU) / 255.0F;
            };
            const float opaque[4] = {channel(16), channel(8), channel(0), 1};
            a.viewBackground(view, opaque);
        }
        a.widgetVexpand(view, 1);
        if (window.settings.layout != Layout::panel)
            detail::gtk().hexpand(view, 1);
        policyHandler = a.connect(view, "decide-policy", reinterpret_cast<webkitgtk::Api::Callback>(onPolicy), this, nullptr, 0);
        if (overlay)
            detail::gtk().overlayAdd(window.content, view);
        else
            a.boxAppend(window.content, view);
        if (html.empty())
            a.load(view, plan.url.c_str());
        else
            detail::gtk().loadHtml(view, html.c_str(), nullptr);
        window.views.push_back(view);
        if (window.control)
            window.control->showsView(view);
    }
    View(const View&)            = delete;
    View& operator=(const View&) = delete;
    ~View() override {
        auto& a = Window::api();
        a.disconnect(view, policyHandler);
        if (*alive) {
            std::erase(owner->views, view);
            if (owner->control)
                owner->control->showsView(owner->views.empty() ? nullptr : owner->views.back());
        }
        if (*alive && owner->content) {
            if (overlay)
                detail::gtk().overlayRemove(owner->content, view);
            else
                detail::gtk().boxRemove(owner->content, view);
        }
        a.stop(view);
        a.unref(view);
        --counters->views;
    }
    [[nodiscard]] Window::Object widget() const noexcept {
        return view;
    }

private:
    static int onPolicy(Window::Object, Window::Object decision, int type, View* self) noexcept {
        try {
            auto& a = Window::api();
            using namespace webkitgtk;
            const auto     event = static_cast<PolicyEvent>(type);
            PolicyDecision result{};
            if (event == PolicyEvent::response) {
                if (!a.mainResource(decision))
                    return 0;
                const auto resource = a.response(decision);
                if (!resource) {
                    a.ignore(decision);
                    return 1;
                }
                result = decidePolicy(self->policy, {event, a.responseUri(resource), true, a.status(resource), false});
            } else {
                const auto action = a.navigationAction(decision);
                result            = decidePolicy(self->policy, {event, a.uri(a.request(action))});
            }
            if (result == PolicyDecision::allow)
                return 0;
            a.ignore(decision);  // a popup leaves nothing to open: the contract lends no browser
            return 1;
        } catch (...) {
            return 1;
        }
    }

    Window*                              owner;
    webfront::detail::BoundContentPolicy policy;
    std::shared_ptr<bool>                alive;
    Window::Object                       view{nullptr};
    unsigned long                        policyHandler{0};
    std::shared_ptr<Counters>            counters;
    bool                                 overlay{false};
};

inline std::unique_ptr<graphics::MountedView> Window::mountView(const graphics::ViewRequest& request) {
    webfront::detail::BoundContentPolicy rules{request.url, settings.contentPolicy};
    auto                                 plan = graphics::planViewLoad(request, rules);
    if (!plan)
        throw std::runtime_error(plan.error());
    return std::make_unique<View>(*this, std::move(*plan), std::move(rules));
}

inline void Window::routeInputs(graphics::RoutedInput routed) {
    releaseInputs(graphics::ReleaseCause::detached);
    input = overlayProven && window ? std::move(routed) : graphics::RoutedInput{};
    if (!input || inputController)
        return;
    auto& g         = detail::gtk();
    inputController = g.legacyNew();
    g.controllerPhase(inputController, 1 /*GTK_PHASE_CAPTURE*/);
    api().connect(inputController, "event", reinterpret_cast<webkitgtk::Api::Callback>(onInput), this, nullptr, 0);
    g.addController(content, inputController);  // the widget owns it
    activeHandler = api().connect(window, "notify::is-active", reinterpret_cast<webkitgtk::Api::Callback>(onActive), this, nullptr, 0);
}

inline bool Window::routeEvent(Object event) {
    using graphics::PointerPhase;
    using graphics::Recipient;
    auto& g = detail::gtk();
    // A popup of the page (a list, a menu) has a surface of its own and is the page's.
    if (!input || !window || g.eventSurface(event) != g.nativeSurface(window))
        return false;
    static_cast<void>(input.update());
    const auto position = positionOf(event);
    const auto type     = g.eventType(event);  // GdkEventType
    // GdkModifierType: shift 0, control 2, alt 3, super 26, meta 28.
    const auto         state = g.eventState(event);
    const std::uint8_t keys  = static_cast<std::uint8_t>(
        ((state & (1U << 0)) ? graphics::modifier::shift : 0U) | ((state & (1U << 2)) ? graphics::modifier::control : 0U)
        | ((state & (1U << 3)) ? graphics::modifier::alt : 0U) | ((state & ((1U << 26) | (1U << 28))) ? graphics::modifier::meta : 0U));
    // The pointer events GTK makes of a touch follow what the touch did.
    // A release goes where its press went, even once the touch itself has ended.
    if (type >= 1 && type <= 3 && g.eventEmulated(event)) {
        const bool scene = emulatedStops.value_or(std::ranges::any_of(touches, [](const auto& touch) {
            return touch.second == Recipient::scene;
        }));
        if (type == 2)
            emulatedStops = scene;
        else if (type == 3)
            emulatedStops.reset();
        return scene;
    }
    switch (type) {
        case 1: {  // motion
            if (!position)
                return false;
            lastPointer      = *position;
            const auto route = input.router->pointer(mouse.move(lastPointer, now(), keys));
            follow(route);
            return mouse.buttons() != 0 ? mouseOwner != Recipient::page : route.to != Recipient::page;
        }
        case 2:    // button press
        case 3: {  // button release
            if (!position)
                return false;
            lastPointer       = *position;
            const auto number = g.eventButton(event);
            const auto button = number == 1 ? 1U : number == 3 ? 2U : number == 2 ? 4U : number == 8 ? 8U : number == 9 ? 16U : 0U;
            if (button == 0)
                return false;  // a button the router has no bit for is the page's
            if (type == 2) {
                const bool first = mouse.buttons() == 0;
                const auto route = input.router->pointer(mouse.down(button, lastPointer, now(), keys));
                follow(route);
                if (first)
                    mouseOwner = route.to;
                return mouseOwner != Recipient::page;
            }
            if (const auto up = mouse.up(button, lastPointer, now(), keys))
                static_cast<void>(input.router->pointer(*up));
            // A release whose press was not seen goes to the page, which may have had it before the routing.
            const bool stops = mouseOwner && *mouseOwner != Recipient::page;
            if (mouse.buttons() == 0)
                mouseOwner.reset();
            return stops;
        }
        case 7:  // the pointer left the window
            if (mouse.buttons() == 0)
                static_cast<void>(input.router->pointer(mouse.leave(lastPointer, now(), keys)));
            return false;
        case 15: {  // scroll: an event that says no position is where the pointer was last seen
            if (position)
                lastPointer = *position;
            double     dx = 0, dy = 0;
            const auto direction = g.scrollDirection(event);
            double     unit      = 48.0;
            if (direction == 4 /*GDK_SCROLL_SMOOTH*/) {
                g.scrollDeltas(event, &dx, &dy);
                if (g.scrollUnit && g.scrollUnit(event) == 1 /*GDK_SCROLL_UNIT_SURFACE*/)
                    unit = 1.0;
            } else {
                dy = direction == 0 ? -1.0 : direction == 1 ? 1.0 : 0.0;
                dx = direction == 2 ? -1.0 : direction == 3 ? 1.0 : 0.0;
            }
            const auto route = input.router->wheel({.position = lastPointer, .deltaX = dx * unit, .deltaY = dy * unit, .time = now(), .modifiers = keys});
            return route.to != Recipient::page;
        }
        case 16:  // the grab is taken away: every gesture in progress ends
            releaseInputs(graphics::ReleaseCause::focusLost);
            return false;
        case 17:    // touch begin
        case 18:    // touch update
        case 19:    // touch end
        case 20: {  // touch cancel
            if (!position)
                return false;
            const auto contact = (graphics::ContactId{1} << 63) | static_cast<graphics::ContactId>(reinterpret_cast<std::uintptr_t>(g.eventSequence(event)));
            graphics::PointerEvent touch{.contact   = contact,
                                         .type      = g.eventTool(event) ? graphics::PointerType::pen : graphics::PointerType::touch,
                                         .phase     = type == 17   ? PointerPhase::began
                                                      : type == 18 ? PointerPhase::moved
                                                      : type == 19 ? PointerPhase::ended
                                                                   : PointerPhase::cancelled,
                                         .position  = *position,
                                         .buttons   = type < 19 ? 1U : 0U,
                                         .time      = now(),
                                         .modifiers = keys};
            if (double pressure = 0; g.eventAxis(event, 5 /*GDK_AXIS_PRESSURE*/, &pressure))
                touch.pressure = pressure;
            const auto route = input.router->pointer(touch);
            follow(route);  // a touch of the scene ends a hover of the mouse in the page
            if (type == 17)
                touches[contact] = route.to;
            const auto found = touches.find(contact);
            const bool stops = found != touches.end() && found->second != Recipient::page;
            if (type >= 19 && found != touches.end())
                touches.erase(found);
            return stops;
        }
        case 22: {  // touchpad pinch, which also turns
            const auto phase = g.pinchPhase(event);
            const auto read  = phase == 0   ? graphics::GesturePhase::began
                               : phase == 2 ? graphics::GesturePhase::ended
                               : phase == 3 ? graphics::GesturePhase::cancelled
                                            : graphics::GesturePhase::changed;
            if (position)
                lastPointer = *position;
            const double scale = g.pinchScale(event);
            const double grown = phase == 0 || pinchedTo <= 0 ? 0.0 : scale / pinchedTo - 1.0;
            pinchedTo          = scale;
            const auto route   = input.router->gesture(
                {.kind = graphics::GestureKind::magnify, .phase = read, .position = lastPointer, .delta = grown, .time = now(), .modifiers = keys});
            if (const double turned = g.pinchAngle(event); turned != 0.0 || read != graphics::GesturePhase::changed)
                static_cast<void>(input.router->gesture(
                    {.kind = graphics::GestureKind::rotate, .phase = read, .position = lastPointer, .delta = turned, .time = now(), .modifiers = keys}));
            if (phase == 0)
                pinchOwner = route.to;
            return pinchOwner != Recipient::page;
        }
        default:
            return false;
    }
}

inline std::unique_ptr<graphics::MountedView> Window::mountHtml(std::string html) {
    webfront::detail::BoundContentPolicy rules{"http://127.0.0.1:9002/", settings.contentPolicy};
    return std::make_unique<View>(*this, graphics::ViewLoad{.url = "about:blank", .startScript = {}}, std::move(rules), std::move(html));
}

inline std::optional<std::string> Window::evaluate(const std::string& script, std::chrono::milliseconds within) {
    if (views.empty())
        return std::nullopt;
    struct Answer {
        bool                       done{false};
        std::optional<std::string> value;
    };
    auto  answer = std::make_shared<Answer>();
    auto& a      = api();
    if (!a.jsText)
        return std::nullopt;
    // The reply may arrive after the wait ended: the callback owns a reference of its own.
    a.evaluate(views.back(),
               script.c_str(),
               -1,
               nullptr,
               nullptr,
               nullptr,
               reinterpret_cast<webkitgtk::Api::Callback>(+[](Object source, Object result, void* data) {
                   const std::unique_ptr<std::shared_ptr<Answer>> reply{static_cast<std::shared_ptr<Answer>*>(data)};
                   auto&                                          table = api();
                   webkitgtk::Api::Error*                         error = nullptr;
                   if (const auto value = detail::gtk().evaluateFinish(source, result, &error)) {
                       const std::unique_ptr<char, void (*)(void*)> text(table.jsText(value), table.freeMemory);
                       (*reply)->value = std::string(text.get() ? text.get() : "");
                       table.unref(value);
                   }
                   if (error)
                       table.errorFree(error);
                   (*reply)->done = true;
               }),
               new std::shared_ptr<Answer>(answer));
    const auto limit = std::chrono::steady_clock::now() + within;
    while (!answer->done && std::chrono::steady_clock::now() < limit)
        if (!pump())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return answer->value;
}

inline std::expected<Rendered, std::string> Window::renderContent(std::chrono::milliseconds within) {
    auto&      g     = detail::gtk();
    auto&      a     = api();
    const auto limit = std::chrono::steady_clock::now() + within;
    const auto turn  = [&] {
        if (!pump())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    const auto renderer = window && g.nativeRenderer ? g.nativeRenderer(window) : nullptr;
    if (!renderer)
        return std::unexpected("this GTK cannot render the window to a texture (no renderer: show the window first)");
    // One paintable for the whole wait: it takes the widget's content after a painted frame, and a new one has none while the
    // widget is about to be redrawn, which a scene or a page that animates makes nearly permanent.
    const auto paintable = g.widgetPaintable(content);
    Object     node      = nullptr;
    while (!node) {
        if (g.widgetWidth(content) > 0 && g.widgetHeight(content) > 0) {
            const auto snapshot = g.snapshotNew();
            g.paintableSnapshot(paintable, snapshot, g.widgetWidth(content), g.widgetHeight(content));
            node = g.snapshotNode(snapshot);
        }
        if (node || std::chrono::steady_clock::now() >= limit)
            break;
        turn();
    }
    a.unref(paintable);
    if (!node)
        return std::unexpected("the window drew nothing to check");
    const auto texture = g.renderTexture(renderer, node, nullptr);
    g.nodeUnref(node);
    if (!texture)
        return std::unexpected("the renderer could not render the window to a texture");
    Rendered result;
    result.width  = g.textureWidth(texture);
    result.height = g.textureHeight(texture);
    result.pixels.resize(static_cast<std::size_t>(result.width) * static_cast<std::size_t>(result.height) * 4);
    g.textureDownload(texture, result.pixels.data(), static_cast<std::size_t>(result.width) * 4);
    a.unref(texture);
    result.scale = g.widgetWidth(content) > 0 ? static_cast<double>(result.width) / g.widgetWidth(content) : 1.0;
    return result;
}

inline std::expected<Window::OverlayProof, std::string> Window::qualifyOverlay(std::string probePage) {
    const auto refused = [&](std::string reason) -> std::expected<OverlayProof, std::string> {
        overlayProven = false;
        overlayWhy    = reason;
        return std::unexpected(std::move(reason));
    };
    // A probe that does not run says nothing about the display: the capability measured before stays what it was.
    const auto declined = [](std::string reason) -> std::expected<OverlayProof, std::string> {
        return std::unexpected(std::move(reason));
    };
    if (settings.layout != Layout::overlay)
        return declined("this window uses the panel layout; create it with Layout::overlay");
    if (qualifying)
        return declined("the overlay is already being qualified");
    if (watched() || announced || pendingTicket)
        return declined("a session is attached to this window: qualify the overlay before attaching it");
    // The pumping below can run a callback that lets go of the application's last reference: the probe keeps the window alive.
    const auto keepAlive = shared_from_this();
    auto&      g         = detail::gtk();
    const auto size      = pictureSize();
    if (size.first < 128 || size.second < 128)
        return declined("the window is not shown or too small (under 128 logical units) to qualify the overlay");
    // No session attaches while the probe covers the window: the offer says so until the probe is gone.
    struct Qualifying {
        bool& flag;
        explicit Qualifying(bool& value) : flag(value) {
            flag = true;
        }
        ~Qualifying() {
            flag = false;
        }
    } qualifyingNow{qualifying};
    // The probe paints flat test colours in the window (#1050): it does so at an opacity nobody sees, and the window gets
    // back the opacity it had, on every way out. Not 0: GTK then draws nothing, and WebKit would wait for a frame for ever.
    // What the renderer composites is read from the content, which the window's opacity does not reach.
    struct Unseen {
        std::shared_ptr<bool> alive;
        const Object&         toplevel;
        const double          before;
        Unseen(std::shared_ptr<bool> windowAlive, const Object& target)
            : alive(std::move(windowAlive)), toplevel(target), before(detail::gtk().widgetGetOpacity(target)) {
            api().widgetOpacity(target, std::min(before > 0 ? before : 1.0, probeOpacity));
        }
        ~Unseen() {
            if (*alive && toplevel)  // the user may have closed the window during the probe
                api().widgetOpacity(toplevel, before);
        }
        Unseen(const Unseen&)            = delete;
        Unseen& operator=(const Unseen&) = delete;
    } unseen{aliveFlag, window};
    // The upload is B, G, R, A in memory whatever the byte order of the machine.
    const auto putBgra = [](std::uint8_t* where, std::uint32_t argb) {
        where[0] = static_cast<std::uint8_t>(argb);
        where[1] = static_cast<std::uint8_t>(argb >> 8);
        where[2] = static_cast<std::uint8_t>(argb >> 16);
        where[3] = static_cast<std::uint8_t>(argb >> 24);
    };
    // The scene: pixels of a known colour in the picture, shown by the window itself and never through the sink of a surface.
    constexpr std::uint32_t   sceneColour = 0xFF2040C0, controlColour = 0xFFE01010;  // A, R, G, B of the pixels as read back
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size.first) * static_cast<std::size_t>(size.second) * 4);
    for (std::size_t offset = 0; offset < pixels.size(); offset += 4)
        putBgra(pixels.data() + offset, sceneColour);
    host->showPixels(size.first, size.second, pixels.data());
    // The page: transparent, with one opaque control of known colour at (10, 10), 40 by 40.
    const std::string html = !probePage.empty() ? std::move(probePage)
                                                : "<!doctype html><html style='background:transparent'><body style='margin:0;background:transparent'>"
                                                  "<button id='go' style='position:absolute;left:10px;top:10px;width:40px;height:40px;border:0;padding:0;"
                                                  "background:#e01010'></button></body></html>";
    webfront::detail::BoundContentPolicy rules{"http://127.0.0.1:9002/"};
    OverlayProof                         proof;
    std::string                          why, viewportReport;
    {
        View probe{
            *this,
            graphics::ViewLoad{.url = "about:blank", .startScript = {}},
            std::move(rules),
            html
        };
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        const auto turn  = [&] {
            if (!pump())
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        };
        while (g.isLoading(probe.widget()) && std::chrono::steady_clock::now() < limit)
            turn();
        // A view laid out on a 0 x 0 viewport draws the probe's absolutely placed control all the same (#1048): the page
        // itself says whether it was given a size.
        const auto viewport   = evaluate("(()=>{const v=[innerWidth,innerHeight,devicePixelRatio];"
                                         "return (v.every(n=>Number.isFinite(n)&&n>0)?'ok ':'no ')+v.join()})()",
                                         std::chrono::seconds(5));
        proof.pageHasViewport = viewport && viewport->starts_with("ok ");
        viewportReport        = viewport ? "innerWidth, innerHeight, devicePixelRatio: " + viewport->substr(std::min<std::size_t>(3, viewport->size()))
                                         : "it did not say";
        // WebKit paints a frame or two after the load: draw again until what the renderer shows is the expected composition, or the
        // time is out. A sample point that is on neither the control nor its margin: the scene shows there, at every accepted size.
        const double sceneX = size.first - 20.0, sceneY = size.second - 20.0;
        for (;;) {
            // Frames take time, not turns of the loop: the web process and the compositor need a moment before the first draw, and a draw
            // made too early was seen to keep a Wayland WebKit view from painting at all (hence a long first wait).
            for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000); std::chrono::steady_clock::now() < until;)
                turn();
            const auto drawn = renderContent(std::chrono::seconds(2));
            if (!drawn) {
                why = drawn.error();
            } else {
                proof.scene        = drawn->at(sceneX, sceneY);
                proof.control      = drawn->at(30, 30);
                proof.sceneThrough = sameColour(proof.scene, sceneColour);
                proof.controlOver  = sameColour(proof.control, controlColour);
                why.clear();
                if (proof.sceneThrough && proof.controlOver)
                    break;
            }
            if (!window || std::chrono::steady_clock::now() >= limit)
                break;
        }
        // A colour match is not transparency (an opaque page of the scene's colour matches too): the scene changes, the page stays,
        // and the sample must follow it while the control stays what it was.
        if (why.empty() && proof.sceneThrough && proof.controlOver) {
            constexpr std::uint32_t secondColour = 0xFFC04020;
            for (std::size_t offset = 0; offset < pixels.size(); offset += 4)
                putBgra(pixels.data() + offset, secondColour);
            host->showPixels(size.first, size.second, pixels.data());
            bool followed = false;
            for (const auto again = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                 window && std::chrono::steady_clock::now() < again && !followed;) {
                for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200); std::chrono::steady_clock::now() < until;)
                    turn();
                if (const auto drawn = renderContent(std::chrono::seconds(2)))
                    followed = sameColour(drawn->at(sceneX, sceneY), secondColour) && sameColour(drawn->at(30, 30), controlColour);
            }
            proof.sceneThrough = followed;
        }
        // Who the toolkit gives a point over a transparent part of the page, and one over the control: the page, never the scene.
        const auto isPage = [&](void* widget) {
            return widget && (widget == probe.widget() || g.isAncestor(widget, probe.widget()));
        };
        proof.pageOwnsInput = isPage(g.widgetPick(content, sceneX, sceneY, 0)) && isPage(g.widgetPick(content, 30, 30, 0));
    }
    host->showTexture(nullptr);  // the probe's scene goes: the engine's own images come later
    if (why.empty()) {
        if (!proof.sceneThrough)
            why += "the scene does not show through the transparent page (read " + std::to_string(proof.scene) + "); ";
        if (!proof.controlOver)
            why += "the control is not drawn over the scene (read " + std::to_string(proof.control) + "); ";
        if (!proof.pageOwnsInput)
            why += "the page does not receive the inputs over it; ";
        if (!proof.pageHasViewport)
            why += "the page was given no viewport (" + viewportReport + "); ";
    }
    proof.diagnostic = why;
    overlayResult    = proof;
    if (!why.empty())
        return refused(why);
    overlayProven = true;
    overlayWhy.clear();
    return proof;
}

}  // namespace webfront::frontend::gtksurface

#endif
