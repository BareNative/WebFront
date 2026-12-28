// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-17
//
// WebFront — frontend
// Role: A CEF view without a window, run by the host's own loop, whose images feed a UiTextureExchange (ADR-031, section 11).
// Thread: ui-loop | Alloc: unrestricted
// LLM: LAST RESORT, take a native surface with the web view of the system first (docs/NATIVE_RENDERING.md); requires
// WEBFRONT_EMBED_CEF; opt-in, unrelated to CEFFrontend; one CEF per process; inputs come from the host only

// An application that composes the interface into its own scene includes this header; no other header of WebFront does.
// It keeps its loop: `OffscreenRuntime` asks to be pumped, and `OffscreenContainer` is the `graphics::SurfaceContainer`
// that a session mounts the view in. It paints on the CPU (`Composition::uiTextureUpload`) or, when the runtime is
// accelerated, lends shared images (`Composition::uiTexture`): a DMA-BUF on Linux, an IOSurface on macOS, a D3D11 texture on Windows. The application asks
// for one by name. See docs/NATIVE_RENDERING.md.

#pragma once

#include "../components/graphics/Desktop.hpp"
#include "../components/graphics/ImageSink.hpp"
#include "../components/graphics/NativeInput.hpp"
#include "../components/graphics/UiProof.hpp"
#include "../components/graphics/UiTexture.hpp"
#include "CEF.hpp"
#include "CEFOffscreenInput.hpp"

#ifdef WEBFRONT_EMBED_CEF

    #include <algorithm>
    #include <atomic>
    #include <chrono>
    #include <cmath>
    #include <cstdint>
    #include <cstdlib>
    #include <expected>
    #include <filesystem>
    #include <functional>
    #include <memory>
    #include <mutex>
    #include <stdexcept>
    #include <string>
    #include <thread>
    #include <utility>
    #include <vector>

    #include "cef_render_handler.h"
    #include "cef_task.h"
    #ifdef __APPLE__
        #include "ObjCRuntime.hpp"
    #endif

namespace webfront::cef {

/// @brief What the host's loop gives CEF.
struct OffscreenSettings {
    /// Called from any thread when CEF has work: the loop must call pump() soon. Only post, never pump from here.
    std::function<void()> wake;
    /// Where the browser keeps its data; empty for a folder beside the executable, leased to one process at a time.
    std::filesystem::path profile{};
    /// The browser paints with the GPU and lends each image as a shared resource (Composition::uiTexture): on Linux, a
    /// DMA-BUF, offered on a Wayland session only; on macOS, an IOSurface; on Windows, a D3D11 texture. Off, images are painted in memory and no GPU process is
    /// used.
    bool accelerated{false};
};

namespace detail {

    #ifdef __APPLE__
/// Chromium asks the application object whether it is handling an event, and ends the process of one that cannot say. An
/// application made for CEF answers itself (CefAppProtocol); any other is given the answer "no": its loop calls pump(), it
/// does not do so from inside an event.
inline void answerChromium() {
    namespace objc       = frontend::detail::objc;
    const id application = objc::send(objc::type("NSApplication"), "sharedApplication");
    if (objc::send<BOOL>(application, "respondsToSelector:", sel_registerName("isHandlingSendEvent")))
        return;
    const Class cls = object_getClass(application);
    objc::addMethod(
        cls,
        "isHandlingSendEvent",
        +[](id, SEL) -> BOOL {
            return false;
        },
        "B@:");
    if (!objc::send<BOOL>(application, "respondsToSelector:", sel_registerName("setHandlingSendEvent:")))
        objc::addMethod(cls, "setHandlingSendEvent:", +[](id, SEL, BOOL) { }, "v@:B");
    for (const char* name : {"CrAppProtocol", "CrAppControlProtocol", "CefAppProtocol"})
        if (auto* protocol = objc_getProtocol(name))
            class_addProtocol(cls, protocol);
}
    #endif

/// What the runtime, its views and CEF's callbacks share. Everything but `due` and `wake` belongs to the interface thread.
struct OffscreenShared {
    std::mutex                            mutex;
    std::function<void()>                 wake;
    std::chrono::steady_clock::time_point due{std::chrono::steady_clock::now()};
    std::size_t                           browsers{0};
    struct Closer {
        std::weak_ptr<void>   view;
        std::function<void()> close;             // closes its browser
    };
    std::vector<Closer>              closers;    // of the views still there
    std::vector<std::weak_ptr<void>> proofRuns;  // the runs of the proof of shared images that are open, one per exchange
    frontend::UIExecutorHost         host;
    bool                             running{false};
    bool                             accelerated{false};
    bool                             wayland{false};  ///< Accelerated on a Wayland session: the one platform whose images can be read.

    void requestPump(std::chrono::milliseconds delay) {
        std::function<void()> call;
        {
            std::lock_guard lock(mutex);
            due  = std::chrono::steady_clock::now() + std::max(delay, std::chrono::milliseconds{0});
            call = wake;
        }
        if (call)
            call();
    }
};

class OffscreenApp : public CefApp, public CefBrowserProcessHandler {
public:
    explicit OffscreenApp(std::weak_ptr<OffscreenShared> runtime) : shared(std::move(runtime)) { }

    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
        return this;
    }
    void OnScheduleMessagePumpWork(int64_t delayMs) override {
        if (const auto runtime = shared.lock())
            runtime->requestPump(std::chrono::milliseconds{delayMs});
    }
    void OnBeforeCommandLineProcessing(const CefString&, CefRefPtr<CefCommandLine> line) override {
        line->AppendSwitch("use-mock-keychain");
        line->AppendSwitch("disable-password-manager");
        line->AppendSwitchWithValue("password-store", "basic");
        const auto runtime = shared.lock();
        if (!runtime || !runtime->accelerated) {
            // Images are painted in memory: no GPU process to start, and the same result with or without a graphics card.
            line->AppendSwitch("disable-gpu");
            line->AppendSwitch("disable-gpu-compositing");
        }
    #ifdef __linux__
        else if (std::getenv("WAYLAND_DISPLAY"))
            line->AppendSwitchWithValue("ozone-platform", "wayland");  // the platform that was observed to lend a DMA-BUF
    #endif
        line->AppendSwitch("disable-gpu-sandbox");
        line->AppendSwitch("disable-extensions");
    #ifdef __linux__
        line->AppendSwitch("no-sandbox");
        line->AppendSwitch("disable-dev-shm-usage");
    #endif
    }

private:
    std::weak_ptr<OffscreenShared> shared;
    #ifdef __clang__
        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Wextra-semi"
    #endif
    IMPLEMENT_REFCOUNTING(OffscreenApp);
    #ifdef __clang__
        #pragma clang diagnostic pop
    #endif
};

}  // namespace detail

/// @brief CEF for windowless views, initialized once per process on the interface thread, which the host's loop keeps.
/// The host calls pump() when `OffscreenSettings::wake` was called, and at the latest after the delay pump() returned.
/// Call `webfront::cef::initialize()` first in `main()`: CEF's subprocesses are this executable started again.
class OffscreenRuntime {
    std::shared_ptr<detail::OffscreenShared> shared{std::make_shared<detail::OffscreenShared>()};
    std::thread::id                          owner{std::this_thread::get_id()};
    bool                                     pumping{false};

    #ifdef _WIN32
    /// The profile beside the executable, as on the other systems.
    [[nodiscard]] static std::filesystem::path defaultProfile() {
        std::wstring buffer(32768, L'\0');
        const auto   length = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0 || length >= buffer.size())
            throw std::runtime_error("OffscreenRuntime: the executable's path cannot be read");
        const std::filesystem::path executable{buffer.substr(0, length)};
        return executable.parent_path() / "cef_cache" / executable.stem();
    }
    #endif

public:
    /// Throws std::logic_error when the process already used CEF here, std::runtime_error when CEF cannot start.
    explicit OffscreenRuntime(OffscreenSettings options) {
        if (detail::frontendStarted())
            throw std::logic_error("OffscreenRuntime: CEFFrontend started CEF in this process, which has one CEF");
        if (!options.wake)
            throw std::logic_error("OffscreenRuntime: the host gave no way to wake its loop");
        if (detail::offscreenStarted())
            throw std::logic_error("OffscreenRuntime: CEF can be initialized once in a process");
        shared->wake        = std::move(options.wake);
        shared->accelerated = options.accelerated;
    #ifdef __linux__
        shared->wayland = options.accelerated && std::getenv("WAYLAND_DISPLAY") != nullptr;
    #endif
        setKeychainEnvironment();
    #ifdef __APPLE__
        detail::answerChromium();
    #endif
        auto [argc, arguments] = getCommandLineArgs();
        std::vector<char*> pointers;
        for (auto& argument : arguments)
            pointers.push_back(argument.data());
        const CefMainArgs mainArgs = makeMainArgs(
    #if !defined(_WIN32)
            argc,
            pointers.data()
    #endif
        );
        CefSettings settings;
        settings.no_sandbox                   = true;
        settings.windowless_rendering_enabled = true;
        settings.external_message_pump        = true;
        settings.multi_threaded_message_loop  = false;
        settings.disable_signal_handlers      = true;               // the host's loop owns the process
        settings.log_severity                 = LOGSEVERITY_INFO;
        configurePlatformPaths(settings, options.profile.empty());  // no profile is made beside the executable for nothing
    #ifdef _WIN32
        if (options.profile.empty())
            options.profile = defaultProfile();  // configurePlatformPaths() sets none here: without one CEF keeps it in memory
    #endif
        if (!options.profile.empty()) {
            // One live process per profile, as for the default one: another gets a folder of its own (ProfileLease.hpp).
            const auto profile = frontend::leaseProfileDirectory(std::filesystem::absolute(options.profile));
            CefString(&settings.root_cache_path).FromString(profile.string());
            CefString(&settings.cache_path).FromString(profile.string());
            CefString(&settings.log_file).FromString((profile / "cef_debug.log").string());
        }
        CefRefPtr<CefApp> app(new detail::OffscreenApp(shared));
        if (detail::offscreenStarted().exchange(true))  // claimed only once nothing else can fail before CEF starts
            throw std::logic_error("OffscreenRuntime: CEF can be initialized once in a process");
        if (!CefInitialize(mainArgs, settings, std::move(app), nullptr))
            throw std::runtime_error("CEF initialization failed");
        shared->running = true;
        shared->host.attach([weak = std::weak_ptr(shared)] {
            if (const auto runtime = weak.lock())
                runtime->requestPump(std::chrono::milliseconds{0});
        });
    }
    OffscreenRuntime(const OffscreenRuntime&)            = delete;
    OffscreenRuntime& operator=(const OffscreenRuntime&) = delete;
    OffscreenRuntime(OffscreenRuntime&&)                 = delete;
    OffscreenRuntime& operator=(OffscreenRuntime&&)      = delete;

    /// Closes the views still open, waits for their browsers (ten seconds at most), then ends CEF; CEF is left as it is when
    /// a browser did not close. On the interface thread.
    ~OffscreenRuntime() {
        for (const auto& closer : std::exchange(shared->closers, {}))
            closer.close();
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (shared->browsers > 0 && std::chrono::steady_clock::now() < limit) {
            static_cast<void>(pump());
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        const auto left = shared->browsers;
        shared->host.close();
        shared->running = false;
        {
            std::lock_guard lock(shared->mutex);
            shared->wake = {};
        }
        // CEF may not be ended under a browser: what is left goes with the process.
        if (left > 0)
            log::error("CEF: {} off-screen view(s) did not close in time, CEF is left running", left);
        else
            CefShutdown();
    }

    /// Runs CEF's due work and the interface executor's queue. Returns how long the loop may sleep at most.
    [[nodiscard]] std::chrono::milliseconds pump() {
        constexpr std::chrono::milliseconds longest{15};
        if (pumping)  // CEF does not allow its work to be run from inside itself
            return longest;
        pumping = true;
        {
            std::lock_guard lock(shared->mutex);
            shared->due = std::chrono::steady_clock::now() + longest;
        }
        CefDoMessageLoopWork();
        shared->host.drain();
        pumping = false;
        std::lock_guard lock(shared->mutex);
        const auto      left = std::chrono::ceil<std::chrono::milliseconds>(shared->due - std::chrono::steady_clock::now());
        return std::clamp(left, std::chrono::milliseconds{0}, longest);
    }

    /// The interface thread of the host's loop, for graphics::Session.
    [[nodiscard]] frontend::UIExecutor executor() const {
        return shared->host.executor();
    }

    /// For the adapter.
    [[nodiscard]] const std::shared_ptr<detail::OffscreenShared>& state() const noexcept {
        return shared;
    }
    [[nodiscard]] std::thread::id thread() const noexcept {
        return owner;
    }
};

/// @brief What the views of a container answer in place of a window's dialogs, and where their downloads go.
struct OffscreenViewOptions {
    /// Answers alert, confirm, prompt and beforeunload. Unset: dialogs are dismissed, a page may be left.
    frontend::ScriptDialogHandler answerScriptDialog{};
    /// Answers `<input type="file">`. Unset: nothing is chosen.
    std::function<std::vector<std::string>()> chooseFiles{};
    /// A folder for downloads; empty: they are refused.
    std::filesystem::path                   downloadDirectory{};
    std::function<void(const std::string&)> downloadFinished{};
    /// The page asks for another shape of the pointer: the host's window shows it.
    std::function<void(CursorShape)> cursorChanged{};
    /// The page's focus entered or left a field that takes text, so that the host may show or hide its candidates. A move
    /// from one field to another may not be reported: a host that must abandon a composition then (the example does) has the
    /// page tell it. Called on the interface thread; `editable` is false when no field has the focus.
    std::function<void(bool editable)> textInputChanged{};
};

namespace detail {

/// One mounted view: its browser, its geometry and its place in the exchange. Interface thread only.
struct OffscreenView {
    graphics::UiTextureExchange exchange;
    graphics::UiViewToken       token{0};
    graphics::Geometry          geometry{};
    CefRefPtr<CefBrowser>       browser{};
    std::string                 failure{};
    bool                        closed{false};
    OffscreenInput              input{};
    /// The router of the container's inputs, shared so that closing the view ends the scene's gestures too.
    std::shared_ptr<graphics::RoutedInput> routed{std::make_shared<graphics::RoutedInput>()};
    std::string                            selection{};  ///< The text selected in the page.
    std::optional<CefRect>                 caret{};      ///< Where the text being composed ends, in painted pixels.

    explicit OffscreenView(graphics::UiTextureExchange textures) : exchange(std::move(textures)) { }

    [[nodiscard]] double scale() const {
        return geometry.scale > 0 ? geometry.scale : 1;
    }
    /// The size in pixels the view paints: that of the surface, edge by edge as Geometry::pixels() rounds them.
    /// Empty while there is no surface: then no image is taken.
    [[nodiscard]] graphics::UiSize pixels() const {
        const auto surface = geometry.pixels();
        return {static_cast<std::uint32_t>(std::max(0, surface.width)), static_cast<std::uint32_t>(std::max(0, surface.height))};
    }
    /// What CEF is told: it needs a pixel to paint, which the exchange refuses when there is no surface.
    [[nodiscard]] graphics::UiSize painted() const {
        const auto size = pixels();
        return {std::max<std::uint32_t>(1, size.width), std::max<std::uint32_t>(1, size.height)};
    }
    /// CEF 156 paints a windowless view at one pixel per unit of its rectangle whatever device_scale_factor says
    /// (observed on Linux): the view is therefore given its size in pixels, and the page the scale as a zoom, which
    /// keeps its CSS size logical and its devicePixelRatio the scale. Chromium keeps a zoom by origin.
    void zoom() const {
        if (browser)
            browser->GetHost()->SetZoomLevel(std::log(scale()) / std::log(1.2));
    }

    void apply(const graphics::Geometry& next) {
        geometry = next;
        exchange.resize(token, pixels(), scale());
        if (!browser)
            return;
        const auto host = browser->GetHost();
        input.target(host, {geometry.bounds.x, geometry.bounds.y}, scale());
        if (!geometry.visible)
            input.cancel();
        host->WasHidden(!geometry.visible);
        host->SetWindowlessFrameRate(std::clamp(static_cast<int>(std::lround(geometry.refreshHz.value_or(60))), 1, 240));
        zoom();
        host->NotifyScreenInfoChanged();
        host->WasResized();
        if (geometry.visible) {
            host->Invalidate(PET_VIEW);
            host->Invalidate(PET_POPUP);  // an open list does not paint again by itself
        }
    }

    void close() {
        if (std::exchange(closed, true))
            return;
        exchange.endView(token);
        if (*routed)
            static_cast<void>(routed->router->release(graphics::ReleaseCause::detached));
        input.cancel();  // nothing stays held in a page on its way out
        input.forget();
        if (browser) {
            browser->GetHost()->ImeCancelComposition();  // the text being composed is not committed by a close
            browser->GetHost()->CloseBrowser(true);
        }  // the host's request is not a navigation: the page is not asked
    }
};

/// The image CEF lends for the duration of a paint, as the exchange takes it; refused with why. Nothing of it may be kept.
[[nodiscard]] inline std::expected<graphics::UiSource, std::string> lentImage(const CefAcceleratedPaintInfo& info) {
    if (info.format != CEF_COLOR_TYPE_BGRA_8888 && info.format != CEF_COLOR_TYPE_RGBA_8888)
        return std::unexpected("CEF lends an image of an unknown format");
    const bool bgra = info.format == CEF_COLOR_TYPE_BGRA_8888;
    if (info.extra.coded_size.width <= 0 || info.extra.coded_size.height <= 0)
        return std::unexpected("CEF lends an image with no size");
    const auto width = static_cast<std::uint32_t>(info.extra.coded_size.width), height = static_cast<std::uint32_t>(info.extra.coded_size.height);
    #ifdef __APPLE__
    if (!info.shared_texture_io_surface)
        return std::unexpected("CEF lends an image with no IOSurface");
    return graphics::UiSharedImage{
        info.shared_texture_io_surface,
        {width, height},
        bgra ? graphics::UiPixelFormat::bgra8 : graphics::UiPixelFormat::rgba8
    };
    #elif defined(_WIN32)
    if (!info.shared_texture_handle)
        return std::unexpected("CEF lends an image with no D3D11 texture");
    return graphics::UiSharedImage{
        info.shared_texture_handle,
        {width, height},
        bgra ? graphics::UiPixelFormat::bgra8 : graphics::UiPixelFormat::rgba8
    };
    #else
    if (info.plane_count <= 0 || info.plane_count > kAcceleratedPaintMaxPlanes)
        return std::unexpected("CEF lends an image with no plane");
    // 'AB24': red, green, blue, alpha in memory
    graphics::DmabufImage image{.width = width, .height = height, .fourcc = bgra ? graphics::fourccArgb8888 : 0x34324241, .modifier = info.modifier};
    for (int plane = 0; plane < info.plane_count; ++plane)
        image.planes.push_back({info.planes[plane].fd, static_cast<std::uint32_t>(info.planes[plane].offset), info.planes[plane].stride});
    return image;
    #endif
}

    #ifdef _MSC_VER
        #pragma warning(push)
        #pragma warning(disable : 4250)  // SimpleCEFClient counts the references for both bases, as intended
    #endif
/// The client of a windowless view: the content policy, proof, downloads and dialogs of SimpleCEFClient, and the paints.
class OffscreenClient : public SimpleCEFClient, public CefRenderHandler {
public:
    OffscreenClient(webfront::detail::BoundContentPolicy policy,
                    std::shared_ptr<OffscreenView>       mounted,
                    std::shared_ptr<OffscreenShared>     runtime,
                    const OffscreenViewOptions&          options)
        : SimpleCEFClient(std::move(policy)), view(std::move(mounted)), shared(std::move(runtime)) {
        answerScriptDialog = options.answerScriptDialog ? options.answerScriptDialog : [](const frontend::ScriptDialog& dialog) {
            return frontend::ScriptDialogAnswer{dialog.kind == frontend::ScriptDialog::Kind::beforeUnload, {}};
        };
        chooseFiles        = options.chooseFiles ? options.chooseFiles : [] {
            return std::vector<std::string>{};
        };
        downloadDirectory  = options.downloadDirectory;
        downloadFinished   = options.downloadFinished;
        cursorChanged      = options.cursorChanged;
        textInputChanged   = options.textInputChanged;
    }

    // A drop-down list is painted apart, at a place given in the view's pixels: composed above the page, never into it.
    void OnPopupShow(CefRefPtr<CefBrowser>, bool show) override {
        if (!show)
            view->exchange.placePopup(view->token, std::nullopt);
    }
    void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override {
        if (rect.width > 0 && rect.height > 0)
            view->exchange.placePopup(view->token,
                                      graphics::UiRect{
                                          rect.x,
                                          rect.y,
                                          {static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height)}
            });
    }
    void OnVirtualKeyboardRequested(CefRefPtr<CefBrowser>, TextInputMode mode) override {
        if (textInputChanged)
            textInputChanged(mode != CEF_TEXT_INPUT_MODE_NONE);
    }
    bool OnCursorChange(CefRefPtr<CefBrowser>, CefCursorHandle, cef_cursor_type_t type, const CefCursorInfo&) override {
        if (cursorChanged)
            cursorChanged(cursorShape(type));
        return true;  // no window of CEF's to give a cursor to
    }
    bool StartDragging(CefRefPtr<CefBrowser>, CefRefPtr<CefDragData> data, DragOperationsMask operations, int, int) override {
        view->input.startDrag(data->Clone(), static_cast<cef_drag_operations_mask_t>(operations));
        return view->input.dragging();
    }
    void UpdateDragCursor(CefRefPtr<CefBrowser>, DragOperation operation) override {
        view->input.dragCursor(static_cast<cef_drag_operations_mask_t>(operation));
    }
    void OnTextSelectionChanged(CefRefPtr<CefBrowser>, const CefString& text, const CefRange&) override {
        view->selection = text.ToString();
    }
    void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange&, const RectList& characters) override {
        if (characters.empty())
            view->caret.reset();
        else
            view->caret = characters.back();
    }

    CefRefPtr<CefRenderHandler> GetRenderHandler() override {
        return this;
    }

    void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
        const auto size = view->painted();
        rect            = CefRect(0, 0, static_cast<int>(size.width), static_cast<int>(size.height));
    }
    bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) override {
        const auto size          = view->painted();
        info.device_scale_factor = 1;
        info.depth               = 24;
        info.depth_per_component = 8;
        info.is_monochrome       = false;
        info.rect                = CefRect(0, 0, static_cast<int>(size.width), static_cast<int>(size.height));
        info.available_rect      = info.rect;
        return true;
    }
    /// The resource is lent for the duration of the call: the engine copies it before this returns, and nothing of it, a
    /// descriptor included, is kept.
    void OnAcceleratedPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const CefAcceleratedPaintInfo& info) override {
        if (view->closed || !view->geometry.visible)
            return;
        if (const auto image = lentImage(info))
            publish(layerOf(type), *image);
        else
            refuseImages(image.error());
    }
    void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void* buffer, int width, int height) override {
        if (view->closed || !view->geometry.visible || !buffer || width <= 0 || height <= 0)
            return;
        if (view->exchange.composition() == graphics::Composition::uiTexture) {
            refuseImages("CEF painted in memory: this session has no accelerated painting");
            return;
        }
        publish(layerOf(type),
                graphics::CpuImage{static_cast<std::uint32_t>(width),
                                   static_cast<std::uint32_t>(height),
                                   static_cast<std::size_t>(width) * 4,
                                   static_cast<const std::uint8_t*>(buffer)});
    }

    // Not the base's: it closes the browser from inside this callback, which ends the process for a windowless one.
    void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, ErrorCode error, const CefString& text, const CefString&) override {
        if (loaded || !frame->IsMain() || error == ERR_ABORTED)
            return;
        view->failure = "CEF initial navigation failed: " + text.ToString();
        view->exchange.endView(view->token);  // the engine's error page is not the interface
    }
    void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
        if (frame->IsMain()) {
            loaded = true;
            view->zoom();  // a new document may have come with another zoom
        }
        SimpleCEFClient::OnLoadEnd(browser, frame, status);
    }

    // The life of a windowless browser is not that of the application's window: nothing of the base is run here.
    void OnAfterCreated(CefRefPtr<CefBrowser>) override {
        ++shared->browsers;
    }
    void OnBeforeClose(CefRefPtr<CefBrowser>) override {
        view->browser = nullptr;
        view->input.forget();
        if (!view->closed) {
            // It closed by itself: its last image is not the interface any more, and the scene's gestures end.
            view->exchange.endView(view->token);
            if (*view->routed)
                static_cast<void>(view->routed->router->release(graphics::ReleaseCause::detached));
        }
        --shared->browsers;
    }
    bool OnBeforeDownload(CefRefPtr<CefBrowser>                browser,
                          CefRefPtr<CefDownloadItem>           item,
                          const CefString&                     suggested,
                          CefRefPtr<CefBeforeDownloadCallback> callback) override {
        if (downloadDirectory.empty())
            return true;  // handled and never continued: cancelled, as there is no window to ask where to save
        return SimpleCEFClient::OnBeforeDownload(browser, item, suggested, callback);
    }
    bool RunContextMenu(CefRefPtr<CefBrowser>,
                        CefRefPtr<CefFrame>,
                        CefRefPtr<CefContextMenuParams>,
                        CefRefPtr<CefMenuModel>,
                        CefRefPtr<CefRunContextMenuCallback> callback) override {
        callback->Cancel();
        return true;
    }
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString& error) override {
        view->failure = "the render process ended: " + error.ToString();
        view->exchange.endView(view->token);  // nothing will update the last image
    }

private:
    [[nodiscard]] static graphics::UiLayer layerOf(PaintElementType type) noexcept {
        return type == PET_POPUP ? graphics::UiLayer::popup : graphics::UiLayer::page;
    }
    void publish(graphics::UiLayer layer, const graphics::UiSource& image) {
        // The exchange refuses an image of another size than the view's: a late one.
        const auto published = view->exchange.publish(view->token, layer, image);
        if (published || published.error().diagnostic.empty())
            return;
        view->failure = published.error().diagnostic;
        // A shared image the engine cannot take will not come out better: the image of before must not pass for the page.
        // Uploaded pixels are asked for again by the exchange.
        if (view->exchange.composition() == graphics::Composition::uiTexture)
            view->exchange.endView(view->token);
    }
    /// This view will not give the interface: say why, and offer nothing of it. The application may ask for the CPU path.
    void refuseImages(std::string why) {
        view->failure = std::move(why);
        view->exchange.endView(view->token);
    }

    std::function<void(CursorShape)> cursorChanged;
    std::function<void(bool)>        textInputChanged;
    std::shared_ptr<OffscreenView>   view;
    std::shared_ptr<OffscreenShared> shared;
    bool                             loaded{false};  // the first document is there
};
    #ifdef _MSC_VER
        #pragma warning(pop)
    #endif

/// One run of the proof of shared images (graphics/UiProof.hpp): a test view and what ends it. Interface thread only; shared by
/// the view's client, the deadline and the runtime's closers.
struct OffscreenProofRun {
    graphics::UiTextureExchange      exchange;
    std::weak_ptr<OffscreenView>     view;
    std::shared_ptr<OffscreenShared> shared;
    std::uint64_t                    epoch{0};  ///< The device this run proves: a replaced one is proved by a run of its own.
    CefRefPtr<CefBrowser>            browser{};
    bool                             settled{false};
    bool                             closed{false};

    /// The proof is over, one way or the other: a refusal ends the interface's view with its cause, then the test view closes.
    void finish() {
        if (std::exchange(settled, true))
            return;
        refuseView();
        // Never from inside a callback of the browser: a windowless one that closes there ends the process.
        graphics::detail::postToInterface(shared->host.executor(), shared->host.executor().session(), [self = this->self.lock()] {
            if (self)
                self->closeNow();
        });
    }
    /// A refused proof ends the view's interface with its cause, as a refused image does: the application takes its fallback.
    void refuseView() {
        if (exchange.proofState() == graphics::UiProofState::refused)
            if (const auto target = view.lock(); target && !target->closed && target->failure.empty()) {
                target->failure = "shared images were refused: " + exchange.proofCause();
                target->exchange.endView(target->token);
            }
    }
    void closeNow() {
        if (!std::exchange(closed, true) && browser)
            browser->GetHost()->CloseBrowser(true);
    }
    /// The test image did not come: the machine is taken not to carry shared images.
    void expire() {
        if (settled)
            return;
        if (!exchange.deviceLost())  // else the engine's next device gets a run of its own
            exchange.setProof(graphics::UiProofState::refused, "the test image did not arrive in 5 s", epoch);
        finish();
    }
    std::weak_ptr<OffscreenProofRun> self{};
};

/// A call CEF makes on its UI thread after a delay.
class OffscreenDelayedCall : public CefTask {
public:
    explicit OffscreenDelayedCall(std::function<void()> call) : work(std::move(call)) { }
    void Execute() override {
        work();
    }

private:
    std::function<void()> work;
    #ifdef __clang__
        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Wextra-semi"
    #endif
    IMPLEMENT_REFCOUNTING(OffscreenDelayedCall);
    #ifdef __clang__
        #pragma clang diagnostic pop
    #endif
};

/// The test view of the proof: a 64 x 64 page of four colours, opened beside the interface's view. It loads nothing but a
/// `data:` page; its accelerated images are checked once that page has loaded, a few times if the browser has not painted it yet.
class OffscreenProofClient : public CefClient, public CefRenderHandler, public CefLifeSpanHandler, public CefLoadHandler {
public:
    static constexpr int paintsAllowed = 4;  ///< Paints with wrong colours that are asked again before the machine is refused.

    explicit OffscreenProofClient(std::shared_ptr<OffscreenProofRun> started) : run(std::move(started)) { }

    CefRefPtr<CefRenderHandler> GetRenderHandler() override {
        return this;
    }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override {
        return this;
    }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override {
        return this;
    }
    void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
        rect = CefRect(0, 0, static_cast<int>(graphics::uiProofSize.width), static_cast<int>(graphics::uiProofSize.height));
    }
    bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo& info) override {
        info.device_scale_factor = 1;
        info.depth               = 24;
        info.depth_per_component = 8;
        info.is_monochrome       = false;
        info.rect                = CefRect(0, 0, static_cast<int>(graphics::uiProofSize.width), static_cast<int>(graphics::uiProofSize.height));
        info.available_rect      = info.rect;
        return true;
    }
    void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int) override {
        if (!frame->IsMain())
            return;
        loaded = true;
        browser->GetHost()->Invalidate(PET_VIEW);  // what was painted before the page is not the test image
    }
    void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList&, const CefAcceleratedPaintInfo& info) override {
        if (type != PET_VIEW || run->settled || !loaded)
            return;
        if (run->exchange.proofState() != graphics::UiProofState::pending || run->exchange.proofEpoch() != run->epoch) {
            run->finish();  // the device was replaced: another run proves the new one
            return;
        }
        const auto image = lentImage(info);
        if (!image) {
            run->exchange.setProof(graphics::UiProofState::refused, "the test image: " + image.error(), run->epoch);
            run->finish();
            return;
        }
        // The resource is lent for this call only: the engine imports it, reads it back and checks it before it returns.
        static_cast<void>(graphics::proveSharedImage(run->exchange, *image, ++paints >= paintsAllowed, run->epoch));
        if (run->exchange.proofState() == graphics::UiProofState::pending)
            browser->GetHost()->Invalidate(PET_VIEW);  // wrong colours, and a paint to come: look again
        else
            run->finish();
    }
    void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList&, const void*, int, int) override {
        if (type == PET_VIEW && !run->settled && loaded) {
            run->exchange.setProof(graphics::UiProofState::refused,
                                   "CEF painted the test image in memory: this session has no accelerated painting",
                                   run->epoch);
            run->finish();
        }
    }
    void OnAfterCreated(CefRefPtr<CefBrowser>) override {
        ++run->shared->browsers;
    }
    void OnBeforeClose(CefRefPtr<CefBrowser>) override {
        --run->shared->browsers;
        run->browser = nullptr;
    }

private:
    std::shared_ptr<OffscreenProofRun> run;
    bool                               loaded{false};
    int                                paints{0};
    #ifdef __clang__
        #pragma clang diagnostic push
        #pragma clang diagnostic ignored "-Wextra-semi"
    #endif
    IMPLEMENT_REFCOUNTING(OffscreenProofClient);
    #ifdef __clang__
        #pragma clang diagnostic pop
    #endif
};

/// Opens the test view of the proof of shared images for the device the exchange has now, when none was proved or begun, and
/// arms its deadline. Interface thread. The view it belongs to is the one a refusal ends.
inline void
startOffscreenProof(graphics::UiTextureExchange exchange, const std::shared_ptr<OffscreenShared>& shared, const std::weak_ptr<OffscreenView>& view) {
    if (exchange.composition() != graphics::Composition::uiTexture || !shared->running)
        return;
    // A proof the machine already settled, or one under way for a view that was replaced, now belongs to this view.
    if (exchange.proofState() == graphics::UiProofState::refused) {
        if (const auto target = view.lock(); target && !target->closed && target->failure.empty()) {
            target->failure = "shared images were refused: " + exchange.proofCause();
            target->exchange.endView(target->token);
        }
        return;
    }
    if (exchange.proofState() == graphics::UiProofState::confirmed)
        return;
    if (exchange.proofState() == graphics::UiProofState::pending) {
        // A run of the current device under way keeps its test view and now answers to this view; another is of a device
        // that was replaced, and a run of the new device is started.
        bool taken = false;
        for (const auto& each : shared->proofRuns)
            if (const auto open = std::static_pointer_cast<OffscreenProofRun>(each.lock());
                open && !open->settled && open->exchange.sameAs(exchange) && open->epoch == exchange.proofEpoch()) {
                open->view = view;
                taken      = true;
            }
        if (taken)
            return;
    } else if (exchange.proofState() == graphics::UiProofState::unproven)
        exchange.setProof(graphics::UiProofState::pending);
    else
        return;
    auto run  = std::make_shared<OffscreenProofRun>(OffscreenProofRun{exchange, view, shared, exchange.proofEpoch()});
    run->self = run;
    std::erase_if(shared->proofRuns, [](const auto& each) {
        return each.expired();
    });
    shared->proofRuns.push_back(run);
    CefRefPtr<CefClient> client(new OffscreenProofClient(run));
    CefWindowInfo        window;
    window.SetAsWindowless(0);
    window.shared_texture_enabled = true;
    CefBrowserSettings settings;
    settings.windowless_frame_rate = 30;
    run->browser                   = CefBrowserHost::CreateBrowserSync(window, std::move(client), graphics::uiProofUrl(), settings, nullptr, nullptr);
    if (!run->browser) {
        run->exchange.setProof(graphics::UiProofState::refused, "CEF refused to create the test view", run->epoch);
        run->finish();
        return;
    }
    shared->closers.push_back({run, [weak = std::weak_ptr(run)] {
                                   if (const auto target = weak.lock())
                                       target->closeNow();
                               }});
    CefPostDelayedTask(TID_UI,
                       new OffscreenDelayedCall([run] {
                           run->expire();
                       }),
                       5000);
}

class OffscreenMountedView final : public graphics::MountedView {
    std::shared_ptr<OffscreenView> view;

public:
    explicit OffscreenMountedView(std::shared_ptr<OffscreenView> mounted) : view(std::move(mounted)) { }
    OffscreenMountedView(const OffscreenMountedView&)            = delete;
    OffscreenMountedView& operator=(const OffscreenMountedView&) = delete;
    OffscreenMountedView(OffscreenMountedView&&)                 = delete;
    OffscreenMountedView& operator=(OffscreenMountedView&&)      = delete;
    ~OffscreenMountedView() override {
        view->close();
    }
};

}  // namespace detail

/// @brief The container of one windowless view. The surface the engine presents into stays the host's window: the host
/// announces it with hostSurface() and hostGeometry(), and the view takes its size, scale, visibility and rate from them.
/// Every function is called on the runtime's thread.
class OffscreenContainer : public graphics::DesktopContainer {
    std::shared_ptr<detail::OffscreenShared> shared;
    std::thread::id                          thread;
    graphics::UiTextureExchange              exchange;
    webfront::detail::BoundContentPolicy     policy;
    OffscreenViewOptions                     options;
    std::shared_ptr<detail::OffscreenView>   view;
    graphics::Geometry                       geometry{};
    std::uint64_t                            resizes{0};
    std::shared_ptr<graphics::RoutedInput>   routed{std::make_shared<graphics::RoutedInput>()};

public:
    OffscreenContainer(const OffscreenRuntime&              runtime,
                       graphics::UiTextureExchange          textures,
                       webfront::detail::BoundContentPolicy contentPolicy,
                       OffscreenViewOptions                 viewOptions = {})
        : shared(runtime.state()),
          thread(runtime.thread()),
          exchange(std::move(textures)),
          policy(std::move(contentPolicy)),
          options(std::move(viewOptions)) { }

    [[nodiscard]] graphics::Offer offer() override {
        if (!shared->running)
            return graphics::Offer::none("CEF has ended");
        const auto composition = exchange.composition();
        if (composition != graphics::Composition::uiTexture && composition != graphics::Composition::uiTextureUpload)
            return graphics::Offer::none("a windowless view gives an interface texture only: shared (uiTexture) or uploaded (uiTextureUpload)");
        if (composition == graphics::Composition::uiTexture && !shared->accelerated)
            return graphics::Offer::none("the runtime was started without acceleration: it offers uiTextureUpload only");
    #ifdef __linux__
        // Under ozone X11, XWayland included, the images lent name no layout (DRM modifier): none can be imported.
        if (composition == graphics::Composition::uiTexture && !shared->wayland)
            return graphics::Offer::none("shared images are read on a Wayland session only, not under X11: it offers uiTextureUpload only");
    #endif
        return graphics::Offer{
            {{composition, graphics::Presentation::nativeTarget, graphics::InputRouting::page},
             {composition, graphics::Presentation::nativeTarget, graphics::InputRouting::regions}},
            {}
        };
    }
    /// What was verified with injected events (docs/NATIVE_RENDERING.md); a pen is given as one, and nothing was verified.
    [[nodiscard]] graphics::InputLimits inputLimits(graphics::InputRouting routing) override {
        using enum graphics::InputSupport;
        if (routing == graphics::InputRouting::page)
            return {pageOnly, pageOnly, unverified};
        if (routing == graphics::InputRouting::regions)
            return {graphics::InputSupport::routed, graphics::InputSupport::routed, unverified};
        return {};
    }

    // ---- the inputs of the host's window: nothing reaches a view without one otherwise. Interface thread. ----

    /// From now on, what starts outside the regions of `routing`'s router goes to the router's scene instead of the page; an
    /// empty `routing` gives the page everything again. The keyboard stays the page's. The router is used until then,
    /// and when the view closes: give an empty routing before destroying it.
    void routeInputs(graphics::RoutedInput routing) {
        releaseInputs(graphics::ReleaseCause::detached);
        *routed = std::move(routing);
    }
    /// A mouse, a finger or a pen, at a position in the units of Geometry::bounds.
    void pointer(const graphics::PointerEvent& event, const KeyModifiers& keys = {}) {
        if (!live())
            return;
        if (const auto& routing = *routed) {
            takeBack(routing);
            const auto route = routing.router->pointer(event);
            if (route.cancelledInPage)
                view->input.takeBack(event.contact);
            if (route.leavePage)
                view->input.leave();
            if (route.to != graphics::Recipient::page)
                return;
        }
        view->input.pointer(event, keys);
    }
    void wheel(const graphics::WheelEvent& event, const KeyModifiers& keys = {}) {
        if (!live())
            return;
        if (const auto& routing = *routed) {
            takeBack(routing);
            const auto route = routing.router->wheel(event);
            if (route.leavePage)
                view->input.leave();
            if (route.to != graphics::Recipient::page)
                return;
        }
        view->input.wheel(event, keys);
    }
    void key(const KeyInput& input) {
        if (live())
            view->input.key(input);
    }
    /// The host's window gained or lost the keyboard. Losing it takes back what was held, from the page and the scene.
    void focus(bool gained) {
        if (!gained) {
            releaseInputs(graphics::ReleaseCause::focusLost);
            cancelComposition();  // a composition does not outlive the focus it was typed in
        }
        if (live())
            view->browser->GetHost()->SetFocus(gained);
    }
    /// A contact cannot go on (ADR-031, section 10): the focus, the surface or the view is going.
    void releaseInputs(graphics::ReleaseCause cause) {
        if (const auto& routing = *routed)
            static_cast<void>(routing.router->release(cause));
        if (cause != graphics::ReleaseCause::surfaceLost && live())
            view->input.cancel();
    }

    // ---- text composed by the host's input method ----

    /// The text being composed, shown in the focused field with the caret at its end.
    void compose(const std::string& text) {
        if (!live() || text.empty())
            return;
        const CefString         composed(text);
        const auto              length = static_cast<std::uint32_t>(composed.length());
        CefCompositionUnderline underline;
        underline.range            = {0, length};
        underline.color            = 0xff000000;
        underline.background_color = 0;
        view->browser->GetHost()->ImeSetComposition(composed, {underline}, CefRange::InvalidRange(), {length, length});
    }
    void commit(const std::string& text) {
        if (live())
            view->browser->GetHost()->ImeCommitText(text, CefRange::InvalidRange(), 0);
    }
    void cancelComposition() {
        if (live())
            view->browser->GetHost()->ImeCancelComposition();
    }
    /// Where the host's input method shows its candidates: the end of the composed text, in the units of Geometry::bounds.
    [[nodiscard]] std::optional<graphics::LogicalRect> caret() const {
        if (!view || !view->caret)
            return std::nullopt;
        const auto scale = view->scale();
        return graphics::LogicalRect{geometry.bounds.x + view->caret->x / scale,
                                     geometry.bounds.y + view->caret->y / scale,
                                     view->caret->width / scale,
                                     view->caret->height / scale};
    }
    /// The text selected in the page, for the host's clipboard or menu.
    [[nodiscard]] std::string selectedText() const {
        return view ? view->selection : std::string{};
    }

    /// Where the proof of shared images stands (ADR-031, section 11.6): `uiTexture` is provisional until `confirmed`. The test
    /// image is painted beside the interface's view, so the interface does not wait for it; a test image that did not come in
    /// 5 s refuses them, and a new device of the engine is proved again. A refusal ends the interface's view with its cause.
    /// `notNeeded` for pixels painted in memory.
    [[nodiscard]] graphics::UiProofState sharedImagesProof() const {
        return exchange.proofState();
    }
    /// Why the proof was refused; empty otherwise.
    [[nodiscard]] std::string sharedImagesRefusal() const {
        return exchange.proofCause();
    }

    [[nodiscard]] std::unique_ptr<graphics::MountedView> mountView(const graphics::ViewRequest& request) override {
        if (std::this_thread::get_id() != thread || !shared->running)
            throw std::logic_error("OffscreenContainer: mounted off the thread of its runtime, or after its end");
        const auto load = graphics::planViewLoad(request, policy);
        if (!load)
            throw std::runtime_error(load.error());
        auto mounted      = std::make_shared<detail::OffscreenView>(exchange);
        mounted->geometry = geometry;
        mounted->routed   = routed;
        mounted->token    = mounted->exchange.beginView(request.view, mounted->pixels(), mounted->scale());

        CefRefPtr<detail::OffscreenClient> client(new detail::OffscreenClient(policy, mounted, shared, options));
        CefWindowInfo                      window;
        window.SetAsWindowless(0);
        window.shared_texture_enabled = exchange.composition() == graphics::Composition::uiTexture;
        CefBrowserSettings settings;
        settings.windowless_frame_rate = 60;
        CefRefPtr<CefDictionaryValue> extraInfo;
        if (!request.launch.secret.empty()) {
            extraInfo = CefDictionaryValue::Create();
            extraInfo->SetString(ViewSecretRenderApp::secretKey, request.launch.secret);
            extraInfo->SetString(ViewSecretRenderApp::originKey, request.launch.origin);
        }
        mounted->browser = CefBrowserHost::CreateBrowserSync(window, client, load->url, settings, extraInfo, nullptr);
        if (!mounted->browser) {
            mounted->close();
            throw std::runtime_error("CEF refused to create the windowless browser");
        }
        // The exchange asks for a new image after a new factory or a failed copy: only post, from whatever thread.
        mounted->exchange.onRepaintNeeded(mounted->token, [loop = shared->host.executor(), weak = std::weak_ptr(mounted)] {
            graphics::detail::postToInterface(loop, loop.session(), [weak] {
                if (const auto target = weak.lock(); target && target->browser && !target->closed) {
                    target->browser->GetHost()->Invalidate(PET_VIEW);
                    target->browser->GetHost()->Invalidate(PET_POPUP);  // nothing is painted when no list is open
                }
            });
        });
        mounted->apply(geometry);
        view = mounted;
        exchange.onProofNeeded(mounted->token, [loop = shared->host.executor(), runtime = shared, textures = exchange, weak = std::weak_ptr(mounted)] {
            graphics::detail::postToInterface(loop, loop.session(), [runtime, textures, weak] {
                detail::startOffscreenProof(textures, runtime, weak);
            });
        });
        detail::startOffscreenProof(exchange, shared, mounted);
        std::erase_if(shared->closers, [](const auto& closer) {
            return closer.view.expired();
        });
        shared->closers.push_back({mounted, [weak = std::weak_ptr(mounted)] {
                                       if (const auto target = weak.lock())
                                           target->close();
                                   }});
        return std::make_unique<detail::OffscreenMountedView>(std::move(mounted));
    }

    /// The host's window is ready to be presented into: announced to the session, with its geometry for the view.
    std::optional<graphics::Generation> hostSurface(graphics::NativeSurface surface) {
        const auto next       = surface.geometry;
        const auto before     = resizes;
        const auto generation = windowSurface(std::move(surface));
        // A refused surface changes nothing of the view, and a geometry given while it was published is the newer one.
        if (generation && resizes == before)
            resizeView(next);
        return generation;
    }
    /// The size, scale, visibility or rate of the host's window changed. A hidden view stops painting.
    void hostGeometry(const graphics::Geometry& next) {
        resizeView(next);
        windowResized(next);
    }
    /// Why the current view shows nothing new: a failed load or copy, a render process that ended. Empty otherwise.
    [[nodiscard]] std::string failure() const {
        return view ? view->failure : std::string{};
    }

private:
    /// Cancels in the page the contacts the router took back since the last event.
    void takeBack(const graphics::RoutedInput& routing) {
        for (const auto contact : routing.update())
            view->input.takeBack(contact);
    }
    [[nodiscard]] bool live() const noexcept {
        return view && !view->closed && view->browser;
    }
    void resizeView(const graphics::Geometry& next) {
        if (!next.valid())
            return;  // the session refuses it with its reason: nothing of it reaches CEF
        ++resizes;
        geometry = next;
        if (!next.visible && *routed)
            static_cast<void>(routed->router->release(graphics::ReleaseCause::suspended));
        if (view && !view->closed)
            view->apply(next);
    }
};

}  // namespace webfront::cef

#endif  // WEBFRONT_EMBED_CEF
