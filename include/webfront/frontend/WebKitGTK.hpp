// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-19
//
// WebFront — frontend
// Role: Opt-in Linux WebKitGTK frontend: GTK window, web view and sandbox handling loaded at run time.
// Thread: ui-loop | Alloc: unrestricted
// LLM: opt-in adapter; see docs/WEBKITGTK.md, main thread only and sandbox off only in development

#pragma once

#include "../ContentPolicy.hpp"
#include "../Platform.hpp"
#include "../tooling/Logger.hpp"
#include "../ViewAssociation.hpp"
#include "Action.hpp"
#include "Capture.hpp"
#include "CloseRequest.hpp"
#include "DefaultBrowser.hpp"
#include "DirectBridge.hpp"
#include "DirectResources.hpp"
#include "Downloads.hpp"
#include "EmbeddedFrontend.hpp"
#include "NativeWindow.hpp"
#include "ProfileLease.hpp"
#include "ScriptDialogs.hpp"
#include "SharedImages.hpp"
#include "StartupTrace.hpp"
#include "UIExecutor.hpp"
#include "Url.hpp"
#include "WebKitGTKPolicy.hpp"
#include "WebKitGTKWindow.hpp"
#include "Window.hpp"
#include "WindowControl.hpp"
#include "WindowRegistry.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(WEBFRONT_EMBED_WEBKITGTK) && WEBFRONT_TARGET_LINUX
    #include <cstdint>
    #include <cstdio>
    #include <cstdlib>
    #include <exception>

    #include <dlfcn.h>
    #include <sys/syscall.h>
    #include <unistd.h>

namespace webfront::frontend::detail::webkitgtk {

// Only the stable C ABI crosses this boundary. In particular no GTK, GLib or X11 header
// is included in a consumer translation unit. Keep the module loaded for the process:
// GTK registers process-global GTypes whose callbacks must never point into an unloaded DSO.
class Api {
    void* module = dlopen("libwebkitgtk-6.0.so.4", RTLD_NOW | RTLD_LOCAL);

    template <typename Function>
    Function symbol(const char* name) {
        if (!module)
            throw std::runtime_error("WebKitGTK: cannot load libwebkitgtk-6.0.so.4; install the WebKitGTK 6.0 runtime");
        const auto result = reinterpret_cast<Function>(dlsym(module, name));
        if (!result)
            throw std::runtime_error(std::string("WebKitGTK: missing runtime symbol ") + name);
        return result;
    }

    // A symbol that only some runtimes provide: null instead of an exception, so the rest of the adapter keeps working.
    template <typename Function>
    Function optionalSymbol(const char* name) {
        return module ? reinterpret_cast<Function>(dlsym(module, name)) : nullptr;
    }

public:
    // Opaque C object pointers deliberately stay private to the adapter's ABI boundary.
    using Object   = void*;
    using Callback = void (*)();
    using Destroy  = void (*)(void*, void*);
    struct Error {
        unsigned domain;
        int      code;
        char*    message;
    };

    int (*init)()                                                                 = symbol<decltype(init)>("gtk_init_check");
    Object (*displayDefault)()                                                    = symbol<decltype(displayDefault)>("gdk_display_get_default");
    Object (*windowNew)()                                                         = symbol<decltype(windowNew)>("gtk_window_new");
    void (*windowTitle)(Object, const char*)                                      = symbol<decltype(windowTitle)>("gtk_window_set_title");
    const char* (*windowGetTitle)(Object)                                         = symbol<decltype(windowGetTitle)>("gtk_window_get_title");
    void (*windowSize)(Object, int, int)                                          = symbol<decltype(windowSize)>("gtk_window_set_default_size");
    void (*windowChild)(Object, Object)                                           = symbol<decltype(windowChild)>("gtk_window_set_child");
    Object (*boxNew)(int, int)                                                    = symbol<decltype(boxNew)>("gtk_box_new");
    void (*boxAppend)(Object, Object)                                             = symbol<decltype(boxAppend)>("gtk_box_append");
    void (*widgetVexpand)(Object, int)                                            = symbol<decltype(widgetVexpand)>("gtk_widget_set_vexpand");
    void (*windowMaximize)(Object)                                                = symbol<decltype(windowMaximize)>("gtk_window_maximize");
    void (*windowFullscreen)(Object)                                              = symbol<decltype(windowFullscreen)>("gtk_window_fullscreen");
    void (*windowDecorated)(Object, int)                                          = symbol<decltype(windowDecorated)>("gtk_window_set_decorated");
    int (*windowGetDecorated)(Object)                                             = symbol<decltype(windowGetDecorated)>("gtk_window_get_decorated");
    void (*widgetSizeRequest)(Object, int, int)                                   = symbol<decltype(widgetSizeRequest)>("gtk_widget_set_size_request");
    void (*widgetGetSizeRequest)(Object, int*, int*)                              = symbol<decltype(widgetGetSizeRequest)>("gtk_widget_get_size_request");
    void (*widgetOpacity)(Object, double)                                         = symbol<decltype(widgetOpacity)>("gtk_widget_set_opacity");
    void (*windowPresent)(Object)                                                 = symbol<decltype(windowPresent)>("gtk_window_present");
    void (*widgetVisible)(Object, int)                                            = symbol<decltype(widgetVisible)>("gtk_widget_set_visible");
    void (*windowDestroy)(Object)                                                 = symbol<decltype(windowDestroy)>("gtk_window_destroy");
    Object (*loopNew)(Object, int)                                                = symbol<decltype(loopNew)>("g_main_loop_new");
    void (*loopRun)(Object)                                                       = symbol<decltype(loopRun)>("g_main_loop_run");
    int (*loopIsRunning)(Object)                                                  = symbol<decltype(loopIsRunning)>("g_main_loop_is_running");
    void (*loopQuit)(Object)                                                      = symbol<decltype(loopQuit)>("g_main_loop_quit");
    void (*loopUnref)(Object)                                                     = symbol<decltype(loopUnref)>("g_main_loop_unref");
    unsigned long (*connect)(Object, const char*, Callback, Object, Destroy, int) = symbol<decltype(connect)>("g_signal_connect_data");
    void (*disconnect)(Object, unsigned long)                                     = symbol<decltype(disconnect)>("g_signal_handler_disconnect");
    void (*unref)(Object)                                                         = symbol<decltype(unref)>("g_object_unref");
    Object (*refSink)(Object)                                                     = symbol<decltype(refSink)>("g_object_ref_sink");
    Object (*objectNew)(std::uintptr_t, const char*, ...)                         = symbol<decltype(objectNew)>("g_object_new");
    void (*objectSet)(Object, const char*, ...)                                   = symbol<decltype(objectSet)>("g_object_set");
    void (*objectGet)(Object, const char*, ...)                                   = symbol<decltype(objectGet)>("g_object_get");
    Object (*settingsDefault)()                                                   = symbol<decltype(settingsDefault)>("gtk_settings_get_default");
    std::uintptr_t (*viewType)()                                                  = symbol<decltype(viewType)>("webkit_web_view_get_type");
    Object (*networkNew)(const char*, const char*)                                = symbol<decltype(networkNew)>("webkit_network_session_new");
    Object (*settings)(Object)                                                    = symbol<decltype(settings)>("webkit_web_view_get_settings");
    void (*load)(Object, const char*)                                             = symbol<decltype(load)>("webkit_web_view_load_uri");
    const char* (*viewUri)(Object)                                                = symbol<decltype(viewUri)>("webkit_web_view_get_uri");
    const char* (*viewTitle)(Object)                                              = symbol<decltype(viewTitle)>("webkit_web_view_get_title");
    void (*windowClose)(Object)                                                   = symbol<decltype(windowClose)>("gtk_window_close");
    void (*emitByName)(Object, const char*, ...)                                  = symbol<decltype(emitByName)>("g_signal_emit_by_name");
    void (*stop)(Object)                                                          = symbol<decltype(stop)>("webkit_web_view_stop_loading");
    Object (*navigationAction)(Object)                      = symbol<decltype(navigationAction)>("webkit_navigation_policy_decision_get_navigation_action");
    Object (*request)(Object)                               = symbol<decltype(request)>("webkit_navigation_action_get_request");
    const char* (*uri)(Object)                              = symbol<decltype(uri)>("webkit_uri_request_get_uri");
    int (*userGesture)(Object)                              = symbol<decltype(userGesture)>("webkit_navigation_action_is_user_gesture");
    void (*ignore)(Object)                                  = symbol<decltype(ignore)>("webkit_policy_decision_ignore");
    int (*mainResource)(Object)                             = symbol<decltype(mainResource)>("webkit_response_policy_decision_is_main_frame_main_resource");
    const char* (*responseUri)(Object)                      = symbol<decltype(responseUri)>("webkit_uri_response_get_uri");
    unsigned (*timeoutAdd)(unsigned, int (*)(void*), void*) = symbol<decltype(timeoutAdd)>("g_timeout_add");
    int (*sourceRemove)(unsigned)                           = symbol<decltype(sourceRemove)>("g_source_remove");
    Object (*response)(Object)                              = symbol<decltype(response)>("webkit_response_policy_decision_get_response");
    unsigned (*status)(Object)                              = symbol<decltype(status)>("webkit_uri_response_get_status_code");
    void (*evaluate)(Object, const char*, long, const char*, const char*, Object, Callback, Object) =
        symbol<decltype(evaluate)>("webkit_web_view_evaluate_javascript");
    unsigned (*idleAddFull)(int, int (*)(void*), void*, void (*)(void*)) = symbol<decltype(idleAddFull)>("g_idle_add_full");
    // Capture needs GTK 4.6 (gdk_texture_save_to_png_bytes): an older runtime still opens windows, but cannot capture.
    void (*snapshot)(Object, int, int, Object, Callback, void*) = optionalSymbol<decltype(snapshot)>("webkit_web_view_get_snapshot");
    Object (*snapshotFinish)(Object, Object, Error**)           = optionalSymbol<decltype(snapshotFinish)>("webkit_web_view_get_snapshot_finish");
    Object (*texturePng)(Object)                                = optionalSymbol<decltype(texturePng)>("gdk_texture_save_to_png_bytes");
    const void* (*bytesData)(Object, std::size_t*)              = symbol<decltype(bytesData)>("g_bytes_get_data");
    void (*bytesUnref)(Object)                                  = symbol<decltype(bytesUnref)>("g_bytes_unref");
    void (*errorFree)(Error*)                                   = symbol<decltype(errorFree)>("g_error_free");
    // GLib resolves the folder from user-dirs.dirs (a user may have moved it), not only from the environment.
    const char* (*homeDirectory)()                    = symbol<decltype(homeDirectory)>("g_get_home_dir");
    const char* (*userDirectory)(int)                 = symbol<decltype(userDirectory)>("g_get_user_special_dir");  // G_USER_DIRECTORY_DOWNLOAD = 2
    void (*downloadDestination)(Object, const char*)  = symbol<decltype(downloadDestination)>("webkit_download_set_destination");
    void (*downloadCancel)(Object)                    = symbol<decltype(downloadCancel)>("webkit_download_cancel");
    const char* (*downloadGetDestination)(Object)     = symbol<decltype(downloadGetDestination)>("webkit_download_get_destination");
    void (*chooserSelect)(Object, const char* const*) = symbol<decltype(chooserSelect)>("webkit_file_chooser_request_select_files");
    void (*chooserCancel)(Object)                     = symbol<decltype(chooserCancel)>("webkit_file_chooser_request_cancel");
    // WEBKIT_SCRIPT_DIALOG_ALERT = 0, CONFIRM = 1, PROMPT = 2, BEFORE_UNLOAD_CONFIRM = 3.
    int (*dialogType)(Object)                     = symbol<decltype(dialogType)>("webkit_script_dialog_get_dialog_type");
    const char* (*dialogMessage)(Object)          = symbol<decltype(dialogMessage)>("webkit_script_dialog_get_message");
    void (*dialogConfirm)(Object, int)            = symbol<decltype(dialogConfirm)>("webkit_script_dialog_confirm_set_confirmed");
    const char* (*dialogDefault)(Object)          = symbol<decltype(dialogDefault)>("webkit_script_dialog_prompt_get_default_text");
    void (*dialogPromptText)(Object, const char*) = symbol<decltype(dialogPromptText)>("webkit_script_dialog_prompt_set_text");
    // User scripts: WebKitUserContentInjectedFrames TOP_FRAME = 1 and WebKitUserScriptInjectionTime START = 0.
    Object (*contextNew)()           = symbol<decltype(contextNew)>("webkit_web_context_new");
    Object (*contentManager)(Object) = symbol<decltype(contentManager)>("webkit_web_view_get_user_content_manager");
    Object (*scriptNew)(const char*, int, int, const char* const*, const char* const*) = symbol<decltype(scriptNew)>("webkit_user_script_new");
    void (*scriptAdd)(Object, Object)                                                  = symbol<decltype(scriptAdd)>("webkit_user_content_manager_add_script");
    void (*scriptUnref)(Object)                                                        = symbol<decltype(scriptUnref)>("webkit_user_script_unref");
    // Script messages (WebKitGTK 2.40 added the world name; an extra null argument is harmless to older callers' ABI).
    int (*registerMessage)(Object, const char*, const char*) = symbol<decltype(registerMessage)>("webkit_user_content_manager_register_script_message_handler");
    void (*viewBackground)(Object, const float*)             = symbol<decltype(viewBackground)>("webkit_web_view_set_background_color");
    // The startup trace reads the page's messages; JavaScriptCore is a dependency of the library.
    char* (*jsText)(Object)   = optionalSymbol<decltype(jsText)>("jsc_value_to_string");
    void (*freeMemory)(void*) = symbol<decltype(freeMemory)>("g_free");
    // Shared images (SharedImages.hpp): the extension of the web process and the message that gives it the memory.
    void (*extensionsDirectory)(Object, const char*) = symbol<decltype(extensionsDirectory)>("webkit_web_context_set_web_process_extensions_directory");
    void (*extensionsData)(Object, Object)        = symbol<decltype(extensionsData)>("webkit_web_context_set_web_process_extensions_initialization_user_data");
    void (*sandboxPath)(Object, const char*, int) = symbol<decltype(sandboxPath)>("webkit_web_context_add_path_to_sandbox");
    Object (*variantNew)(const char*, ...)        = symbol<decltype(variantNew)>("g_variant_new");
    const char* (*messageName)(Object)            = symbol<decltype(messageName)>("webkit_user_message_get_name");
    Object (*messageWithDescriptors)(const char*, Object, Object) = symbol<decltype(messageWithDescriptors)>("webkit_user_message_new_with_fd_list");
    void (*messageReply)(Object, Object)                          = symbol<decltype(messageReply)>("webkit_user_message_send_reply");
    Object (*descriptorsNew)()                                    = symbol<decltype(descriptorsNew)>("g_unix_fd_list_new");
    int (*descriptorsAppend)(Object, int, Error**)                = symbol<decltype(descriptorsAppend)>("g_unix_fd_list_append");
    // The resource scheme of a direct view (ADR-017): optional, so that an older library only refuses a direct view.
    void (*registerScheme)(Object, const char*, void (*)(Object, void*), void*, void (*)(void*)) =
        optionalSymbol<decltype(registerScheme)>("webkit_web_context_register_uri_scheme");
    Object (*securityManager)(Object)                   = optionalSymbol<decltype(securityManager)>("webkit_web_context_get_security_manager");
    void (*schemeSecure)(Object, const char*)           = optionalSymbol<decltype(schemeSecure)>("webkit_security_manager_register_uri_scheme_as_secure");
    void (*schemeCors)(Object, const char*)             = optionalSymbol<decltype(schemeCors)>("webkit_security_manager_register_uri_scheme_as_cors_enabled");
    const char* (*schemeUri)(Object)                    = optionalSymbol<decltype(schemeUri)>("webkit_uri_scheme_request_get_uri");
    const char* (*schemeMethod)(Object)                 = optionalSymbol<decltype(schemeMethod)>("webkit_uri_scheme_request_get_http_method");
    Object (*schemeHeaders)(Object)                     = optionalSymbol<decltype(schemeHeaders)>("webkit_uri_scheme_request_get_http_headers");
    Object (*schemeBody)(Object)                        = optionalSymbol<decltype(schemeBody)>("webkit_uri_scheme_request_get_http_body");
    Object (*schemeResponseNew)(Object, std::int64_t)   = optionalSymbol<decltype(schemeResponseNew)>("webkit_uri_scheme_response_new");
    void (*schemeStatus)(Object, unsigned, const char*) = optionalSymbol<decltype(schemeStatus)>("webkit_uri_scheme_response_set_status");
    void (*schemeContentType)(Object, const char*)      = optionalSymbol<decltype(schemeContentType)>("webkit_uri_scheme_response_set_content_type");
    void (*schemeResponseHeaders)(Object, Object)       = optionalSymbol<decltype(schemeResponseHeaders)>("webkit_uri_scheme_response_set_http_headers");
    void (*schemeFinish)(Object, Object)                = optionalSymbol<decltype(schemeFinish)>("webkit_uri_scheme_request_finish_with_response");
    void (*schemeFail)(Object, Error*)                  = optionalSymbol<decltype(schemeFail)>("webkit_uri_scheme_request_finish_error");
    Object (*headersNew)(int)                           = optionalSymbol<decltype(headersNew)>("soup_message_headers_new");
    void (*headersAppend)(Object, const char*, const char*)                          = optionalSymbol<decltype(headersAppend)>("soup_message_headers_append");
    void (*headersForEach)(Object, void (*)(const char*, const char*, void*), void*) = optionalSymbol<decltype(headersForEach)>("soup_message_headers_foreach");
    Object (*bytesNew)(const void*, std::size_t)                                     = optionalSymbol<decltype(bytesNew)>("g_bytes_new");
    Object (*streamFromBytes)(Object)                               = optionalSymbol<decltype(streamFromBytes)>("g_memory_input_stream_new_from_bytes");
    long (*streamRead)(Object, void*, std::size_t, Object, Error**) = optionalSymbol<decltype(streamRead)>("g_input_stream_read");
    Object (*objectRef)(Object)                                     = optionalSymbol<decltype(objectRef)>("g_object_ref");
    Error* (*errorNew)(std::uint32_t, int, const char*)             = optionalSymbol<decltype(errorNew)>("g_error_new_literal");
    std::uint32_t (*quark)(const char*)                             = optionalSymbol<decltype(quark)>("g_quark_from_static_string");

    // The message handler that carries the bridge of a direct view: strings in, a string back.
    int (*registerWithReply)(Object, const char*, const char*) =
        optionalSymbol<decltype(registerWithReply)>("webkit_user_content_manager_register_script_message_handler_with_reply");
    void (*replyValue)(Object, Object)          = optionalSymbol<decltype(replyValue)>("webkit_script_message_reply_return_value");
    Object (*replyRef)(Object)                  = optionalSymbol<decltype(replyRef)>("webkit_script_message_reply_ref");
    void (*replyUnref)(Object)                  = optionalSymbol<decltype(replyUnref)>("webkit_script_message_reply_unref");
    Object (*jsContext)(Object)                 = optionalSymbol<decltype(jsContext)>("jsc_value_get_context");
    int (*jsIsString)(Object)                   = optionalSymbol<decltype(jsIsString)>("jsc_value_is_string");
    Object (*jsStringBytes)(Object)             = optionalSymbol<decltype(jsStringBytes)>("jsc_value_to_string_as_bytes");
    Object (*jsStringFromBytes)(Object, Object) = optionalSymbol<decltype(jsStringFromBytes)>("jsc_value_new_string_from_bytes");

    /// Whether this WebKitGTK and its libraries offer what a direct view needs.
    [[nodiscard]] bool servesDirectViews() const {
        return registerScheme && securityManager && schemeSecure && schemeCors && schemeUri && schemeMethod && schemeHeaders && schemeBody && schemeResponseNew
               && schemeStatus && schemeContentType && schemeResponseHeaders && schemeFinish && schemeFail && headersNew && headersAppend && headersForEach
               && bytesNew && streamFromBytes && streamRead && objectRef && errorNew && quark && registerWithReply && replyValue && replyRef && replyUnref
               && jsContext && jsIsString && jsStringBytes && jsStringFromBytes;
    }

    // Portal identifier of the window (ADR-020): the backend's own symbols exist only when GTK was built with it, so each is
    // optional and a missing one leaves the identifier empty.
    Object (*nativeSurface)(Object)            = optionalSymbol<decltype(nativeSurface)>("gtk_native_get_surface");
    int (*instanceIsA)(Object, std::uintptr_t) = optionalSymbol<decltype(instanceIsA)>("g_type_check_instance_is_a");
    std::uintptr_t (*x11SurfaceType)()         = optionalSymbol<decltype(x11SurfaceType)>("gdk_x11_surface_get_type");
    unsigned long (*x11Xid)(Object)            = optionalSymbol<decltype(x11Xid)>("gdk_x11_surface_get_xid");
    std::uintptr_t (*waylandToplevelType)()    = optionalSymbol<decltype(waylandToplevelType)>("gdk_wayland_toplevel_get_type");
    int (*waylandExport)(Object,
                         void (*)(Object, const char*, void*),
                         void*,
                         void (*)(void*))      = optionalSymbol<decltype(waylandExport)>("gdk_wayland_toplevel_export_handle");
};

inline Api& api() {
    static Api instance;
    return instance;
}

inline void requireMainThread() {
    if (syscall(SYS_gettid) != getpid())
        throw std::runtime_error("WebKitGTK: construct the application and call show()/open() on the process main thread");
}

/// GTK leaves `gtk-xft-dpi` at -1 in a session without a settings service (no portal, no XSETTINGS daemon: a compositor
/// without a desktop, `gnome-shell --headless`), and a WebKitGTK view then lays its page out on a 0 x 0 viewport (#1048).
/// Supplies the usual 96 DPI (in 1024ths) only then, before the first view exists; a resolution the session gives is kept.
inline void defaultResolution() {
    auto& a = api();
    if (const auto settings = a.settingsDefault()) {
        int dpi = 0;
        a.objectGet(settings, "gtk-xft-dpi", &dpi, nullptr);
        if (dpi <= 0)
            a.objectSet(settings, "gtk-xft-dpi", 96 * 1024, nullptr);
    }
}

inline void initialize(SandboxMode mode = SandboxMode::development) {
    requireMainThread();
    static std::atomic<bool> snapRepairClaimed{false};  // initialize() runs again from open(), threads may exist by then
    if (claimOnce(snapRepairClaimed) && !keepSnapEnvironmentRequested() && !snapConfinementVerified()) {
        // Printed on stderr, not through the logger: an application that has not enabled logging would otherwise
        // run with a changed environment, or a broken WebKit, and no trace of it.
        const bool repairing = inheritedSnapToolkitPaths();
        if (repairing) {
            const auto threads = processThreadCount();
            const auto message = threads == 1 ? snapRepairMessage(scrubInheritedSnapEnvironment()) : snapRepairSkippedMessage(snapOverriddenNames(), threads);
            std::fwrite(message.data(), 1, message.size(), stderr);
        }
        // Looked up whether or not something was repaired: one unmarked variable (GIO_MODULE_DIR) can break WebKit alone.
        if (const auto unmarked = snapPathsWithoutEditorMark(); !unmarked.empty()) {
            if (repairing) {
                const auto message = snapUnmarkedMessage(unmarked);
                std::fwrite(message.data(), 1, message.size(), stderr);
            } else {
                std::string names;
                for (const auto& name : unmarked)
                    names += (names.empty() ? "" : ", ") + name;
                log::warn("WebKitGTK: " + names
                          + " hold Snap paths that no editor marked as inherited; left unchanged, see "
                            "docs/WEBKITGTK.md if WebKit fails to start");
            }
        }
    }
    requireSandboxEnvironment(mode);
    static std::optional<SandboxMode> prepared;
    if (prepared && *prepared != mode)
        throw std::runtime_error("WebKitGTK: cannot mix development and distribution frontends in one process");
    // The sandbox probe is a child process: it runs while the libraries are loaded and the toolkit starts.
    // On the heap: inside a std::optional, GCC 15 takes the probe for uninitialized.
    std::unique_ptr<SandboxLaunch> sandbox;
    if (!prepared)
        sandbox = std::make_unique<SandboxLaunch>(sandboxLauncherPath(), mode);
    const auto acceptSandbox = [&] {
        if (!sandbox)
            return;
        sandbox->finish();
        if (sandbox->developmentPolicy)
            log::warn("WebKitGTK development mode: sandbox disabled for native views; select WEBFRONT_DISTRIBUTION for packaged applications");
        else
            log::info("WebKitGTK distribution mode: sandbox required");
        prepared = mode;
        sandbox.reset();
    };
    bool displayOpened = false;
    try {
        // GTK tries once: after a failure, gtk_init_check() answers that it is initialized, still without a display.
        displayOpened = api().init() && api().displayDefault();
    } catch (...) {
        acceptSandbox();  // a refused sandbox is reported first, whatever else fails
        throw;
    }
    acceptSandbox();
    if (!displayOpened)
        throw std::runtime_error("WebKitGTK: cannot open a display; set DISPLAY or WAYLAND_DISPLAY for a working desktop, or run under xvfb-run -a");
    defaultResolution();
}

inline std::filesystem::path xdgRoot(const char* variable, const char* fallback) {
    const auto* value = std::getenv(variable);
    if (value && std::filesystem::path(value).is_absolute())
        return value;
    const auto* home = std::getenv("HOME");
    if (home && std::filesystem::path(home).is_absolute())
        return std::filesystem::path(home) / fallback;
    throw std::runtime_error(std::string("WebKitGTK: set ") + variable + " or HOME to an absolute writable directory");
}

inline std::string executableProfileName() {
    const auto executable = std::filesystem::read_symlink("/proc/self/exe");
    // Stable across launches and independent of std::hash's implementation.
    std::uint64_t hash = 14695981039346656037ULL;
    for (char byte : executable.string())
        hash = (hash ^ static_cast<unsigned char>(byte)) * 1099511628211ULL;
    return executable.filename().string() + "-" + std::to_string(hash);
}

/// Restricts a profile directory to its owner and checks that it is writable.
inline std::filesystem::path privateProfileDirectory(const std::filesystem::path& directory) {
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
    if (access(directory.c_str(), W_OK | X_OK) != 0)
        throw std::runtime_error("WebKitGTK: profile directory is not writable: " + directory.string());
    return directory;
}

inline std::filesystem::path profileDirectory(const char* variable, const char* fallback) {
    // One live process per profile: another instance of this executable gets a directory of its own (ProfileLease.hpp).
    return privateProfileDirectory(leaseProfileDirectory(xdgRoot(variable, fallback) / "webfront" / executableProfileName()));
}

/// The view as seen by capture requests: read and cleared only on the GTK main thread, so a request that
/// outlives the window finds it null.
struct CaptureJob;
struct CaptureTarget {
    Api::Object                 view = nullptr;
    PendingCaptures<CaptureJob> pending;  // Requests nobody has answered yet, queued or in flight.
};

struct CaptureJob {
    std::shared_ptr<CaptureTarget> target;
    std::promise<CaptureResult>    done;
    std::atomic<bool>              abandoned = false;  // The requester gave up: the main thread must not start it.
};

inline void answer(CaptureJob& job, CaptureResult result) noexcept {
    try {
        job.done.set_value(std::move(result));
    } catch (...) { }  // Already answered: a closing window may have answered before the engine did.
}

/// The window is going away: no pending request waits for an answer that will never come.
inline void abandonCaptures(CaptureTarget& target) noexcept {
    target.view = nullptr;
    for (const auto& job : target.pending.close())
        answer(*job, std::unexpected("the window is closed"));
}


// Runs on the GTK main thread; owns the job until the snapshot completes.
inline void finishCapture(Api::Object view, Api::Object result, void* owner) noexcept {
    std::unique_ptr<std::shared_ptr<CaptureJob>> job{static_cast<std::shared_ptr<CaptureJob>*>(owner)};
    auto&                                        a = api();
    (*job)->target->pending.untrack(*job);
    try {
        Api::Error* error   = nullptr;
        const auto  texture = a.snapshotFinish(view, result, &error);
        if (!texture) {
            std::string message = error && error->message ? error->message : "the engine returned no image";
            if (error)
                a.errorFree(error);
            answer(**job, std::unexpected("snapshot failed: " + message));
            return;
        }
        const auto bytes = a.texturePng(texture);
        a.unref(texture);
        if (!bytes) {
            answer(**job, std::unexpected("cannot encode the snapshot as PNG"));
            return;
        }
        std::size_t               size  = 0;
        const auto*               begin = static_cast<const std::uint8_t*>(a.bytesData(bytes, &size));
        std::vector<std::uint8_t> png(begin, begin + size);
        a.bytesUnref(bytes);
        answer(**job, std::move(png));
    } catch (...) {
        try {
            (*job)->done.set_exception(std::current_exception());
        } catch (...) { }
    }
}

// The idle source owns `data` (see releaseCapture): it is freed whether the source ran or was removed unserved.
inline int startCapture(void* data) noexcept {
    const auto& job = *static_cast<std::shared_ptr<CaptureJob>*>(data);
    auto&       a   = api();
    if (job->abandoned)
        return 0;
    if (!job->target->view) {
        answer(*job, std::unexpected("the window is closed"));
        return 0;
    }
    const auto view = job->target->view;
    // WEBKIT_SNAPSHOT_REGION_VISIBLE, WEBKIT_SNAPSHOT_OPTIONS_NONE. finishCapture owns its own reference to the job.
    a.snapshot(view, 0, 0, nullptr, reinterpret_cast<Api::Callback>(finishCapture), new std::shared_ptr<CaptureJob>(job));
    return 0;
}

inline void releaseCapture(void* data) noexcept {
    delete static_cast<std::shared_ptr<CaptureJob>*>(data);
}

inline CaptureProvider captureProvider(std::shared_ptr<CaptureTarget> target) {
    return [target = std::move(target)](std::chrono::milliseconds timeout) -> CaptureResult {
        const auto& a = api();
        if (!a.snapshot || !a.snapshotFinish || !a.texturePng)
            return std::unexpected("this WebKitGTK/GTK runtime cannot capture (GTK 4.6 is required)");
        auto job    = std::make_shared<CaptureJob>();
        job->target = target;
        auto future = job->done.get_future();
        if (!target->pending.track(job))
            return std::unexpected("the window is closed");
        constexpr int idlePriority = 200;  // G_PRIORITY_DEFAULT_IDLE
        a.idleAddFull(idlePriority, startCapture, new std::shared_ptr<CaptureJob>(job), releaseCapture);
        const auto answered = future.wait_for(timeout) == std::future_status::ready;
        target->pending.untrack(job);  // Whatever the outcome, a finished request is not kept until the window closes.
        if (!answered) {
            // The source is never touched from this thread: GLib hands out no counted reference to it, so one that the
            // main thread is serving could be freed under us. The flag makes it a no-op when it runs; a main loop that
            // never runs keeps only this small job until the process ends.
            job->abandoned = true;
            return std::unexpected("the window did not answer within the capture timeout");
        }
        return future.get();
    };
}

struct Session : FailureState {
    Api&                                 a       = api();
    Api::Object                          loop    = a.loopNew(nullptr, 0);
    Api::Object                          window  = nullptr;
    Api::Object                          content = nullptr;  // the vertical box of the window: the menu bar, then the view
    Api::Object                          view    = nullptr;
    Api::Object                          network = nullptr;
    webfront::detail::BoundContentPolicy policy;
    WindowOptions                        windowOptions;
    std::function<void()>                navigationCancelled;
    /// Per-launch proof of this view (ADR-020), given at the start of the top-level documents of the application's origin.
    ViewLaunch                       launch;
    std::shared_ptr<DirectResources> resources;              // the answers of a direct view's scheme (ADR-017)
    std::shared_ptr<DirectBridge>    bridge;                 // the bridge of a direct view, over a message handler
    std::chrono::milliseconds        startupTimeout{30000};  // the initial document must load within this interval
    /// A window opened beside the application's own (#616): it shares the network session (cookies, storage and downloads)
    /// of the first one, runs no loop of its own and reports its closing to `closedHook` instead of ending the loop.
    Api::Object sharedNetwork = nullptr;
    bool        secondary     = false;
    // A satellite (WindowOptions::satellite): the control of the first window, null once that one is gone.
    std::shared_ptr<GtkWindowControl*> ownerControl;
    std::string                        page;    // the page of a secondary window: its control is published under it
    WebProcessHandler                  webProcessLost{};
    std::string                        appUrl;  // what the window loaded, loaded again after a lost web process
    std::function<void()>              closedHook;
    /// Download folder; empty selects the user's XDG download folder, else the home folder.
    std::filesystem::path downloadDirectory;
    /// Test injection: answers <input type="file"> without a dialog (an empty list cancels). Unset shows the system dialog.
    std::function<std::vector<std::string>()> chooseFiles;
    /// Test hook: called when the system file dialog is about to open.
    std::function<void()> chooserOpened;
    /// Test injection: called with the destination of each finished download.
    std::function<void(const std::string&)> downloadFinished;
    /// Test injection: answers alert, confirm, prompt and beforeunload without a dialog. Unset shows WebKitGTK's own dialog.
    ScriptDialogHandler answerScriptDialog;
    /// Test hook: called when WebKitGTK's own script dialog is about to open.
    std::function<void()> scriptDialogOpened;
    struct Download {
        Api::Object                object;
        std::vector<unsigned long> handlers;
        std::filesystem::path      reserved;  // The destination given to this download, until it ends.
    };
    DownloadReservations           reservations;
    std::vector<Download>          downloads;
    unsigned long                  downloadStartedHandler = 0;
    bool                           closed                 = false;
    bool                           initialNavigation      = true;
    unsigned                       navigationTimer        = 0;
    unsigned                       presentTimer           = 0;      // presents the window anyway when the first frame is late
    bool                           firstNotified          = false;  // the page's first notification of the session came, whenever it did
    frontend::detail::Presentation presentation;
    frontend::detail::StartupTrace trace;
    unsigned                       portalTimer      = 0;  // retries the Wayland export until the toplevel can be exported
    int                            portalAttempts   = 0;
    std::uint64_t                  portalGeneration = 0;  // the publication this session's identifier belongs to
    /// The control of the window (position, state, menus), and the placement saved by an earlier session.
    std::unique_ptr<GtkWindowControl> control;
    std::optional<WindowPlacement>    savedPlacement;
    bool                              mapped        = false;
    unsigned long                     windowHandler = 0;
    std::vector<unsigned long>        viewHandlers;
    /// Profile files of the GStreamer opt-out (`WindowOptions::media == false`); empty otherwise.
    std::filesystem::path          mediaPlugins, mediaRegistry;
    unsigned long                  messageHandler = 0;  // on the content manager, not on the view
    unsigned long                  startupHandler = 0;  // the page probe of the startup trace, on the content manager
    unsigned                       tracedLoads    = 0;  // load events already traced, one bit each
    std::shared_ptr<CaptureTarget> captureTarget  = std::make_shared<CaptureTarget>();
    CaptureRegistration            captureRegistration;


    explicit Session(webfront::detail::BoundContentPolicy rules, WindowOptions settings = {})
        : policy(std::move(rules)), windowOptions(resolveWindow(std::move(settings))) { }
    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        // A secondary window destroyed with the first one (the registry's clear) never ran close(): its placement is kept and
        // its control withdrawn here.
        if (!closed)
            keepPlacement();
        if (secondary && control)
            secondaryWindowControlsOf<WebKitGTKHost>().retract(page, *control);
        control.reset();         // before the widgets it uses
        if (bridge)
            bridge->close();     // its pages are disconnected from the application
        if (resources)
            resources->close();  // no answer reaches a view that is going away
        if (portalTimer)
            a.sourceRemove(std::exchange(portalTimer, 0));
        stopNavigationTimer();
        stopPresentTimer();
        releaseDownloads();
        releaseView();
        destroyWindow();
        release(network);
        a.loopUnref(loop);
    }

    void release(Api::Object& object) {
        if (object)
            a.unref(std::exchange(object, nullptr));
    }
    void stopNavigationTimer() {
        if (navigationTimer)
            a.sourceRemove(std::exchange(navigationTimer, 0));
    }
    void stopPresentTimer() {
        if (presentTimer)
            a.sourceRemove(std::exchange(presentTimer, 0));
    }
    void releaseView() {
        captureRegistration = {};
        abandonCaptures(*captureTarget);
        if (!view)
            return;
        for (auto handler : viewHandlers)
            a.disconnect(view, handler);
        if (messageHandler)
            a.disconnect(a.contentManager(view), std::exchange(messageHandler, 0));
        if (startupHandler)
            a.disconnect(a.contentManager(view), std::exchange(startupHandler, 0));
        a.stop(view);
        release(view);
    }
    void releaseDownloads() {
        if (downloadStartedHandler && network)
            a.disconnect(network, std::exchange(downloadStartedHandler, 0));
        for (auto& download : downloads) {
            for (auto handler : download.handlers)
                a.disconnect(download.object, handler);
            a.downloadCancel(download.object);
            a.unref(download.object);
        }
        downloads.clear();
    }
    /// A satellite leaves the first window, if that one still lives, before its own window is destroyed.
    void leaveOwner() {
        if (const auto owner = std::exchange(ownerControl, nullptr); owner && *owner && window)
            (*owner)->removeSatellite(window);
    }
    void destroyWindow() {
        if (!window)
            return;
        leaveOwner();
        if (windowHandler)
            a.disconnect(window, windowHandler);
        a.windowDestroy(std::exchange(window, nullptr));
    }

    /// Keeps the placement of a window with `rememberAs` for its next one, while the window is still on screen.
    void keepPlacement() noexcept {
        if (!mapped || !control || windowOptions.rememberAs.empty())
            return;
        try {
            if (const auto placement = control->restorablePlacement())
                savePlacement(windowOptions, *placement);
        } catch (...) { }
    }
    /// What needs a mapped window: the saved position, if it is still on a screen, and the level of the window.
    void placeWindow() {
        mapped = true;
        std::optional<std::pair<int, int>> restored;
        if (savedPlacement && reachable(*savedPlacement, control->screens())) {
            static_cast<void>(control->move(*savedPlacement->x, *savedPlacement->y));
            restored = std::pair{*savedPlacement->x, *savedPlacement->y};
        }
        control->trackPosition(restored);
        if (windowOptions.alwaysOnTop)
            static_cast<void>(control->setAlwaysOnTop(true));
    }

    void close() noexcept {
        const bool first = !closed;
        if (first)
            keepPlacement();
        if (first && secondary && control)
            secondaryWindowControlsOf<WebKitGTKHost>().retract(page, *control);
        closed = true;
        launchScope.reset();
        a.loopQuit(loop);
        // A secondary window is destroyed later, from an idle callback: it disappears now, so that the close request that
        // reported it closed is not answered while the window is still on screen.
        if (first && secondary && window) {
            leaveOwner();  // a closed satellite no longer answers the shortcuts of the first window's menu
            a.widgetVisible(window, 0);
        }
        if (first && closedHook) {
            try {
                closedHook();
            } catch (...) { }
        }
    }
    void failAndClose(std::string_view message) noexcept {
        FailureState::fail(message);
        close();
    }
    template <typename Function>
    void guard(Function operation) noexcept {
        try {
            operation();
        } catch (...) {
            rememberFailure();
            close();
        }
    }
    void evaluate(const char* script) {
        a.evaluate(view, script, -1, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    template <typename Function>
    void on(const char* signal, Function callback, int flags = 0) {
        viewHandlers.push_back(a.connect(view, signal, reinterpret_cast<Api::Callback>(callback), this, nullptr, flags));
    }

    /// The environment WebKit reads as it launches its processes: without media GStreamer finds no plugin to scan, and
    /// `hardwareBuffers` asks for GPU buffers. A value the user already gave to the latter is kept.
    std::optional<ScopedEnvironment> launchScope;  // set from the first load until the page's load starts
    ScopedEnvironment                launchEnvironment() const {
        ScopedEnvironment environment;
        if (!mediaPlugins.empty()) {
            environment.set("GST_PLUGIN_SYSTEM_PATH_1_0", mediaPlugins.string());
            environment.set("GST_PLUGIN_PATH_1_0", mediaPlugins.string());
            environment.set("GST_REGISTRY_1_0", mediaRegistry.string());
        }
        if (windowOptions.hardwareBuffers && !std::getenv("WEBKIT_FORCE_DMABUF_RENDERER"))
            environment.set("WEBKIT_FORCE_DMABUF_RENDERER", "1");
        return environment;
    }

    void create(SandboxMode mode = SandboxMode::development) {
        trace("session creation");
        const auto data  = profileDirectory("XDG_DATA_HOME", ".local/share");
        const auto cache = profileDirectory("XDG_CACHE_HOME", ".cache");
        if (!windowOptions.media && !secondary) {
            mediaPlugins  = data / "no-media-plugins";
            mediaRegistry = data / "no-media-registry.bin";  // never rewrite the user's own registry
            std::filesystem::create_directories(mediaPlugins);
        }
        // WebKit launches the web process from its main loop shortly after the first load is requested, and may keep a spare one
        // from the creation of the context: the variables stay set from here until the page reports that its load started (or
        // the delay expires), then are restored. The environment is process-wide, so the application is exposed during that
        // window, as docs/WEBKITGTK.md says; a web process launched later (a process swap) runs without the restriction.
        if (!secondary)
            launchScope.emplace(launchEnvironment());
        network = sharedNetwork ? a.refSink(sharedNetwork) : a.networkNew(data.c_str(), cache.c_str());
        Api::Object context;
        {
            DevelopmentSandboxEnvironment environment(mode);
            context = a.contextNew();
        }
        const std::unique_ptr<void, void (*)(Api::Object)> contextOwner(context, a.unref);  // the view takes its own reference
        if (windowOptions.sharedImages && !secondary)
            offerSharedImages(context, mode);
        if (launch.direct)
            serveDirectly(context);
        view           = a.refSink(a.objectNew(a.viewType(), "web-context", context, "network-session", network, nullptr));
        savedPlacement = loadPlacement(windowOptions);
        windowOptions  = restoredOptions(std::move(windowOptions), savedPlacement);
        window         = a.windowNew();
        a.windowTitle(window, windowOptions.title.c_str());
        a.windowSize(window, windowOptions.width, windowOptions.height);
        content = a.boxNew(1 /*GTK_ORIENTATION_VERTICAL*/, 0);
        a.widgetVexpand(view, 1);
        a.boxAppend(content, view);
        a.windowChild(window, content);
        control = std::make_unique<GtkWindowControl>(window, content, view);
        if (windowOptions.minimumWidth > 0 || windowOptions.minimumHeight > 0)  // -1: no minimum on that side
            a.widgetSizeRequest(window,
                                windowOptions.minimumWidth > 0 ? windowOptions.minimumWidth : -1,
                                windowOptions.minimumHeight > 0 ? windowOptions.minimumHeight : -1);
        if (windowOptions.frameless)
            a.windowDecorated(window, 0);
        if (windowOptions.fullscreen)
            a.windowFullscreen(window);
        else if (windowOptions.maximized)
            a.windowMaximize(window);
        configureSettings();
        applyBackground();
        installViewAssociation();
        installDirectChannel();
        installFirstFrameProbe();
        installStartupProbe();
        registerHandlers();
        // The network session is shared: its downloads are tracked once, by the application's own window.
        if (!secondary)
            downloadStartedHandler = a.connect(network, "download-started", reinterpret_cast<Api::Callback>(onDownloadStarted), this, nullptr, 0);
        trace("view created");
        captureTarget->view = view;
        captureTarget->pending.open();
        if (!secondary)
            captureRegistration = CaptureRegistration{captureProvider(captureTarget)};
    }

    /// The file webfront_add_shared_images() puts in the extension directory.
    static constexpr const char* sharedImagesModule  = "libwebfront_shared_images.so";
    bool                         sharedImagesOffered = false;

    /// Loads the extension that gives the page the application's shared images. Called before the view exists, so that every
    /// web process of the context has it. Without the module the page finds no object and uses the bridge.
    void offerSharedImages(Api::Object context, SandboxMode mode) {
        auto            directory = windowOptions.sharedImages->directory();
        std::error_code error;
        if (directory.empty()) {
            const auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
            if (error) {  // never the current directory: a module found there would run with the application's rights
                log::warn("WebKitGTK: no shared images, the executable's directory is unknown; the page uses the bridge");
                return;
            }
            directory = executable.parent_path() / "webfront-web-extensions";
        }
        directory = std::filesystem::absolute(directory, error);
        if (error || !std::filesystem::is_regular_file(directory / sharedImagesModule, error)) {
            log::warn("WebKitGTK: no shared images, " + (directory / sharedImagesModule).string()
                      + " is missing (webfront_add_shared_images builds it); the page uses the bridge");
            return;
        }
        // A sandboxed web process sees the system's directories already, and WebKit refuses to add them.
        const auto text = directory.string();
        if (mode == SandboxMode::distribution && !text.starts_with("/usr/"))
            a.sandboxPath(context, text.c_str(), 1);
        a.extensionsDirectory(context, text.c_str());
        a.extensionsData(context, a.variantNew("(ss)", webfront::images::layout::settings, policy.origin().c_str()));
        sharedImagesOffered = true;
    }

    /// The extension asks for the memory when the application's main document starts; no other document is given it.
    static int onUserMessage(Api::Object, Api::Object message, Session* self) noexcept {
        auto&       a    = self->a;
        const auto* name = a.messageName(message);
        if (!name || std::string_view(name) != webfront::images::layout::message)
            return 0;
        const auto* url = a.viewUri(self->view);
        if (!url || !self->policy.isApplicationOrigin(url))
            return 1;  // unanswered: WebKit tells the sender that it failed
        const auto  list  = a.descriptorsNew();
        Api::Error* error = nullptr;
        if (a.descriptorsAppend(list, self->windowOptions.sharedImages->descriptor(), &error) >= 0)
            a.messageReply(message, a.messageWithDescriptors(webfront::images::layout::message, nullptr, list));
        else if (error)
            a.errorFree(error);
        a.unref(list);
        return 1;
    }

    void applyBackground() {
        if (const auto color = parseBackground(windowOptions.background))
            a.viewBackground(view, color->data());
    }

    /// The window is mapped at once but fully transparent: WebKit paints, and animation frames run, only in a mapped view, so
    /// the first frame can be awaited. Without a compositing manager the opacity is ignored and the window shows as before.
    void presentHidden() {
        a.widgetOpacity(window, 0.01);  // GTK does not draw a widget at 0, and WebKit would wait for a frame forever
        a.windowPresent(window);
        placeWindow();
        if (!secondary)  // the portal identifier is that of the application's own window
            startPortalExport();
    }
    /// Shows the window once the page painted its first frame, or when the delay expired.
    void presentWindow(bool byFrame) {
        if (closed || !presentation.begin(byFrame))
            return;
        stopPresentTimer();
        a.widgetOpacity(window, 1.0);
        trace("window shown");
        presentation.announce();
    }
    static void onFirstFrame(Api::Object, Api::Object, Session* self) noexcept {
        if (!self->firstNotified) {  // a reload injects the probe again: only the first notification is a milestone
            self->firstNotified = true;
            self->trace(self->presentation.shown ? "first frame (after the delay)" : "first frame");
        }
        self->guard([self] {
            self->presentWindow(true);
        });
    }
    static int onPresentTimeout(void* data) noexcept {
        auto* self         = static_cast<Session*>(data);
        self->presentTimer = 0;
        self->launchScope.reset();  // a page that reports nothing must not keep the environment changed
        self->trace("present delay expired");
        self->guard([self] {
            self->presentWindow(false);
        });
        return 0;
    }
    /// The page tells the toolkit that its first frame is painted (two animation frames after DOMContentLoaded), so that the
    /// window appears with content instead of black. The message handler is the content manager's: a page can only advance the
    /// presentation, which the timer would do anyway.
    void installFirstFrameProbe() {
        constexpr const char* name   = "webfrontFirstFrame";
        const auto            script = a.scriptNew(
            R"js((function(){if(window.top!==window)return;var sent=false;function post(){if(sent)return;sent=true;try{window.webkit.messageHandlers.webfrontFirstFrame.postMessage(0);}catch(e){}}function frames(){requestAnimationFrame(function(){requestAnimationFrame(post);});}if(document.readyState==="loading")document.addEventListener("DOMContentLoaded",frames);else frames();})();)js",
            1,
            0,
            nullptr,
            nullptr);
        a.scriptAdd(a.contentManager(view), script);
        a.scriptUnref(script);
        a.registerMessage(a.contentManager(view), name, nullptr);
        messageHandler =
            a.connect(a.contentManager(view), "script-message-received::webfrontFirstFrame", reinterpret_cast<Api::Callback>(onFirstFrame), this, nullptr, 0);
    }

    static void onStartupMilestone(Api::Object, Api::Object value, Session* self) noexcept {
        const std::unique_ptr<char, void (*)(void*)> text(self->a.jsText(value), self->a.freeMemory);
        if (!text)
            return;
        if (const auto milestone = frontend::detail::parsePageMilestone(text.get()))
            self->trace.page(*milestone);
    }
    /// Only while the startup is traced, and never otherwise: the page reports when its document began, loaded, got its
    /// bridge and first showed content, so that an application is measured without including anything. The script defines
    /// `window.webFront` once, as WebFront.js assigns it, to hear its `ready`.
    void installStartupProbe() {
        if (!frontend::detail::StartupTrace::enabled() || !a.jsText)
            return;
        constexpr const char* name   = "webfrontStartup";
        const auto            script = a.scriptNew(
            R"js((function(){if(window.top!==window||!window.performance)return;
function post(n,t){try{window.webkit.messageHandlers.webfrontStartup.postMessage(n+"@"+Math.round(performance.timeOrigin+t));}catch(e){}}
post("navigation start",0);
try{new PerformanceObserver(function(l){l.getEntries().forEach(function(e){if(e.name==="first-contentful-paint")post("first contentful paint",e.startTime);});}).observe({type:"paint",buffered:true});}catch(e){}
document.addEventListener("DOMContentLoaded",function(){post("DOM content loaded",performance.now());});
Object.defineProperty(window,"webFront",{configurable:true,enumerable:true,get:function(){return undefined;},set:function(v){
Object.defineProperty(window,"webFront",{configurable:true,enumerable:true,writable:true,value:v});
if(v&&v.ready)v.ready.then(function(){post("bridge ready",performance.now());},function(){});}});})();)js",
            1,
            0,
            nullptr,
            nullptr);
        a.scriptAdd(a.contentManager(view), script);
        a.scriptUnref(script);
        a.registerMessage(a.contentManager(view), name, nullptr);
        startupHandler = a.connect(a.contentManager(view),
                                   "script-message-received::webfrontStartup",
                                   reinterpret_cast<Api::Callback>(onStartupMilestone),
                                   this,
                                   nullptr,
                                   0);
    }

    /// A direct view (ADR-017): the pages of the application come from the scheme of the direct origin, which this context
    /// serves from the application's server without HTTP. The scheme is a secure context, as the loopback is, and follows
    /// CORS as an HTTP origin does.
    void serveDirectly(Api::Object context) {
        if (!a.servesDirectViews())
            throw std::runtime_error("WebKitGTK: this library cannot show a direct view (its resource scheme is missing)");
        // What an answer or a message of the application takes to come back to this thread, from any other.
        const auto toInterfaceThread = [this_api = &a](std::function<void()> work) {
            constexpr int defaultPriority = 0;  // G_PRIORITY_DEFAULT
            this_api->idleAddFull(
                defaultPriority,
                +[](void* data) -> int {
                    (*static_cast<std::function<void()>*>(data))();
                    return 0;  // G_SOURCE_REMOVE
                },
                new std::function<void()>(std::move(work)),
                +[](void* data) {
                    delete static_cast<std::function<void()>*>(data);
                });
        };
        resources = std::make_shared<DirectResources>(launch.direct, toInterfaceThread);
        if (launch.direct->openBridge)
            bridge = DirectBridge::create(launch.direct, toInterfaceThread);
        const std::string scheme(webfront::detail::directScheme);
        // The context keeps this copy of the pointer as long as the scheme is registered, which may be longer than the session.
        a.registerScheme(
            context,
            scheme.c_str(),
            &Session::onDirectRequest,
            new std::shared_ptr<DirectResources>(resources),
            +[](void* data) {
                delete static_cast<std::shared_ptr<DirectResources>*>(data);
            });
        const auto security = a.securityManager(context);
        a.schemeSecure(security, scheme.c_str());
        a.schemeCors(security, scheme.c_str());
    }

    /// The bridge of a direct view (ADR-017): the page reaches the application through a message handler whose name only
    /// the main document of the direct origin is given, by a script that runs before any of its own.
    void installDirectChannel() {
        if (!bridge)
            return;
        // WebKit keeps no list of its handlers for a page to read: the name is the proof that the script gave it.
        const auto name    = "wf" + webfront::detail::newViewSecret().substr(0, 32);
        const auto manager = a.contentManager(view);
        const auto signal  = "script-message-with-reply-received::" + name;
        a.connect(
            manager,
            signal.c_str(),
            reinterpret_cast<Api::Callback>(&Session::onBridgeMessage),
            new std::shared_ptr<DirectBridge>(bridge),
            +[](void* data, void*) {
                delete static_cast<std::shared_ptr<DirectBridge>*>(data);
            },
            0);
        a.registerWithReply(manager, name.c_str(), nullptr);
        const auto source = DirectBridge::channelScript(name, webfront::detail::directOrigin);
        const auto script = a.scriptNew(source.c_str(), 1 /*top frame*/, 0 /*document start*/, nullptr, nullptr);
        a.scriptAdd(manager, script);
        a.scriptUnref(script);
    }

    /// On the interface thread: a message the page posted to the bridge's handler; it is answered now or when the
    /// application has something for the page.
    static int onBridgeMessage(Api::Object, Api::Object value, Api::Object reply, void* data) noexcept {
        auto&       gtk    = api();
        const auto& bridge = *static_cast<std::shared_ptr<DirectBridge>*>(data);
        gtk.replyRef(reply);
        gtk.objectRef(value);  // its context makes the answer
        auto answer = [value, reply](std::string text) {
            auto&      library = api();
            const auto bytes   = library.bytesNew(text.data(), text.size());
            const auto result  = library.jsStringFromBytes(library.jsContext(value), bytes);
            library.replyValue(reply, result);
            library.unref(result);
            library.bytesUnref(bytes);
            library.replyUnref(reply);
            library.unref(value);
        };
        try {
            if (!gtk.jsIsString(value)) {
                answer({});
                return 1;
            }
            const auto        bytes = gtk.jsStringBytes(value);
            std::size_t       size  = 0;
            const auto*       text  = static_cast<const char*>(gtk.bytesData(bytes, &size));
            const std::string message(text ? text : "", size);
            gtk.bytesUnref(bytes);
            bridge->posted(message, std::move(answer));
        } catch (...) {
            // A message that cannot be read is dropped: the page sees no answer for it and its connection closes.
        }
        return 1;
    }

    /// On the interface thread: a request of the direct scheme. It is read here, answered by the application's server on
    /// a worker thread, and finished back here.
    static void onDirectRequest(Api::Object request, void* data) {
        auto&       a         = api();
        const auto& resources = *static_cast<std::shared_ptr<DirectResources>*>(data);
        const auto  fail      = [&a](Api::Object failed, const char* reason) {
            auto* error = a.errorNew(a.quark("webfront-direct"), 1, reason);
            a.schemeFail(failed, error);
            a.errorFree(error);
        };
        const char* uri    = a.schemeUri(request);
        const auto  target = uri ? DirectResources::targetOf(uri) : std::nullopt;
        if (!target)
            return fail(request, "Not a resource of this application");
        http::InternalRequest asked;
        if (const char* method = a.schemeMethod(request); method && *method)
            asked.method = method;
        asked.target = *target;
        asked.host   = resources->host();
        if (const auto headers = a.schemeHeaders(request))
            a.headersForEach(
                headers,
                +[](const char* name, const char* value, void* into) {
                    static_cast<http::InternalRequest*>(into)->headers.emplace_back(name, value);
                },
                &asked);
        if (const auto body = a.schemeBody(request)) {
            // A body is in memory when the engine gives it: read here, bounded as a message of the bridge is.
            constexpr std::size_t limit = 64 * 1024 * 1024;
            char                  buffer[16384];
            for (;;) {
                const auto count = a.streamRead(body, buffer, sizeof buffer, nullptr, nullptr);
                if (count <= 0)
                    break;
                asked.body.append(buffer, static_cast<std::size_t>(count));
                if (asked.body.size() > limit)
                    return fail(request, "Request body too large");
            }
        }
        a.objectRef(request);
        resources->ask(std::move(asked), [request, fail](std::optional<http::InternalResponse> response) {
            auto& gtk = api();
            if (!response) {
                fail(request, "The application did not answer");
                gtk.unref(request);
                return;
            }
            const auto bytes  = gtk.bytesNew(response->body.data(), response->body.size());
            const auto stream = gtk.streamFromBytes(bytes);
            const auto answer = gtk.schemeResponseNew(stream, static_cast<std::int64_t>(response->body.size()));
            gtk.schemeStatus(answer, static_cast<unsigned>(response->status), nullptr);
            constexpr int responseHeaders = 1;  // SOUP_MESSAGE_HEADERS_RESPONSE
            const auto    headers         = gtk.headersNew(responseHeaders);
            for (const auto& [name, value] : response->headers) {
                // The framing of the internal connection is not the engine's business; the type has its own setter.
                if (http::InternalResponse::sameField(name, "Connection") || http::InternalResponse::sameField(name, "Keep-Alive")
                    || http::InternalResponse::sameField(name, "Transfer-Encoding"))
                    continue;
                if (http::InternalResponse::sameField(name, "Content-Type"))
                    gtk.schemeContentType(answer, value.c_str());
                gtk.headersAppend(headers, name.c_str(), value.c_str());
            }
            gtk.schemeResponseHeaders(answer, headers);  // takes the headers
            gtk.schemeFinish(request, answer);
            gtk.unref(answer);
            gtk.unref(stream);
            gtk.bytesUnref(bytes);
            gtk.unref(request);
        });
    }

    void installViewAssociation() {
        const auto source = webfront::detail::viewSecretScript(launch.secret, launch.origin);
        if (source.empty())
            return;
        // No allow list: WebKit match patterns carry no port, so one built from the origin would match nothing. The script
        // itself compares location.origin, port included, and only defines the secret for the application's origin.
        const auto script = a.scriptNew(source.c_str(), 1, 0, nullptr, nullptr);
        a.scriptAdd(a.contentManager(view), script);
        a.scriptUnref(script);
    }

    void configureSettings() {
        a.objectSet(a.settings(view),
                    "javascript-can-open-windows-automatically",
                    1,
                    "allow-modal-dialogs",
                    0,
                    "enable-developer-extras",
                    policy.options().devToolsEnabled ? 1 : 0,
                    nullptr);
    }
    void registerHandlers() {
        viewHandlers.reserve(10);
        windowHandler = a.connect(window, "close-request", reinterpret_cast<Api::Callback>(onCloseRequest), this, nullptr, 0);
        on("close", onViewClose);
        on("context-menu", onContextMenu);
        on("load-changed", onLoadChanged);
        // G_CONNECT_SWAPPED puts Session first; the unused trailing WebView argument is omitted.
        on("load-failed", onLoadFailed, 2);
        on("web-process-terminated", onProcessTerminated);
        on("decide-policy", onDecidePolicy);
        on("run-file-chooser", onRunFileChooser);
        on("script-dialog", onScriptDialog);
        if (sharedImagesOffered)
            on("user-message-received", onUserMessage);
    }

    std::filesystem::path destinationFolder() const {
        if (!downloadDirectory.empty())
            return downloadDirectory;
        const auto* home = std::getenv("HOME");
        if (!home || !*home)
            home = a.homeDirectory();  // GLib reads the passwd database when HOME is unset.
        if (const auto* folder = a.userDirectory(2); folder && *folder) {
            std::error_code error;
            // GLib reports the home folder itself when no download folder is configured: never write there.
            if (!(home && *home && std::filesystem::equivalent(folder, home, error)))
                return folder;
        }
        if (home && *home)
            return std::filesystem::path(home) / "Downloads";  // Created on demand.
        return std::filesystem::temp_directory_path();
    }
    std::filesystem::path reserveDestination(std::string_view suggested) {
        const auto      folder = destinationFolder();
        std::error_code error;
        std::filesystem::create_directories(folder, error);  // WebKitGTK writes into an existing folder only.
        if (error)
            throw std::filesystem::filesystem_error("WebKitGTK: cannot create the download folder", folder, error);
        return reservations.reserve(folder, suggested);
    }
    void trackDownload(Api::Object download) {
        Download entry{download, {}, {}};
        a.refSink(download);
        entry.handlers.push_back(a.connect(download, "decide-destination", reinterpret_cast<Api::Callback>(onDecideDestination), this, nullptr, 0));
        entry.handlers.push_back(a.connect(download, "finished", reinterpret_cast<Api::Callback>(onDownloadFinished), this, nullptr, 0));
        entry.handlers.push_back(a.connect(download, "failed", reinterpret_cast<Api::Callback>(onDownloadFailed), this, nullptr, 0));
        downloads.push_back(std::move(entry));
    }
    void forgetDownload(Api::Object download) {
        const auto found = std::ranges::find(downloads, download, &Download::object);
        if (found == downloads.end())
            return;
        for (auto handler : found->handlers)
            a.disconnect(download, handler);
        if (!found->reserved.empty())
            reservations.release(found->reserved);
        a.unref(found->object);
        downloads.erase(found);
    }

    bool initialDocumentFailed() const {
        if (!initialNavigation)
            return false;
        const auto* url = a.viewUri(view);
        if (!url)
            return true;
        return !policy.allowsNavigation(url);
    }
    void navigationCommitted() {
        if (initialDocumentFailed()) {
            failAndClose("initial navigation failed: engine committed an error document; check the local URL");
            return;
        }
        initialNavigation = false;
        stopNavigationTimer();
    }
    /// Another document took the view: the connections of the former one are over.
    void documentReplaced() {
        if (bridge)
            bridge->documentGone();
    }
    void loadFailed(Api::Error* error) {
        if (initialNavigation && !closed)
            failAndClose(initialNavigationError(error ? error->message : nullptr));
    }
    PolicyDecision responseDecision(Api::Object decision) const {
        if (!a.mainResource(decision))
            return PolicyDecision::allow;
        const auto resource = a.response(decision);
        if (!resource)
            return PolicyDecision::cancel;
        return decidePolicy(policy, {PolicyEvent::response, a.responseUri(resource), true, a.status(resource), initialNavigation});
    }
    void forwardPopup(Api::Object action, const char* url) const {
        try {
            policy.handlePopup(url ? url : "", a.userGesture(action) != 0, browser::launch);
        } catch (const std::exception& error) {
            log::error("WebKitGTK popup launch failed: {}", error.what());
        } catch (...) {
            log::error("WebKitGTK popup launch failed with a non-standard exception");
        }
    }
    int applyPolicyDecision(Api::Object decision, PolicyDecision result) {
        if (result == PolicyDecision::allow)
            return 0;
        a.ignore(decision);
        if (result == PolicyDecision::failInitialNavigation)
            failAndClose("initial navigation returned an HTTP error; check the page path");
        else if (navigationCancelled)
            navigationCancelled();
        return 1;
    }
    int policyDecision(Api::Object decision, PolicyEvent event) {
        if (event == PolicyEvent::response)
            return applyPolicyDecision(decision, responseDecision(decision));
        const auto  action = a.navigationAction(decision);
        const auto* url    = a.uri(a.request(action));
        const auto  result = decidePolicy(policy, {event, url});
        if (result != PolicyDecision::popup)
            return applyPolicyDecision(decision, result);
        a.ignore(decision);
        forwardPopup(action, url);
        return 1;
    }

    static int onCloseRequest(Api::Object, Session* self) noexcept {
        self->close();
        return 1;  // Destruction is centralized in the session destructor.
    }
    static void onViewClose(Api::Object, Session* self) noexcept {
        self->close();
    }
    static int onContextMenu(Api::Object, Api::Object, Api::Object, Session* self) noexcept {
        return self->policy.options().contextMenusEnabled ? 0 : 1;
    }
    /// WEBKIT_LOAD_STARTED = 0, COMMITTED = 2, FINISHED = 3; a redirection is not a milestone. The first of each only.
    void traceLoad(int event) noexcept {
        const char* milestone = event == 0 ? "navigation started" : event == 2 ? "navigation committed" : event == 3 ? "load finished" : nullptr;
        if (!milestone || (tracedLoads & (1u << event)))
            return;
        tracedLoads |= 1u << event;
        trace(milestone);
    }
    static void onLoadChanged(Api::Object, int event, Session* self) noexcept {
        self->launchScope.reset();  // the web process was launched with its environment
        self->traceLoad(event);
        if (event == 2)             // WEBKIT_LOAD_COMMITTED: slow subresources are not a startup failure.
            self->guard([self] {
                self->documentReplaced();
                self->navigationCommitted();
            });
    }
    static int onLoadFailed(Session* self, int, const char*, Api::Error* error) noexcept {
        self->guard([self, error] {
            self->loadFailed(error);
        });
        return 1;
    }
    static std::string_view terminationReason(int reason) noexcept {
        switch (reason) {
            case 0:
                return "it crashed";
            case 1:
                return "it exceeded its memory limit";
            case 2:
                return "at the request of the application";
            default:
                return "unknown reason";
        }
    }
    static void onProcessTerminated(Api::Object, int reason, Session* self) noexcept {
        if (self->closed)
            return;
        const auto why = terminationReason(reason);
        if (frontend::detail::reloadsAfterWebProcessLoss(self->webProcessLost, why) && !self->closed) {
            log::warn("WebKitGTK: web process terminated ({}); loading the page again", why);
            self->guard([self] {
                self->a.load(self->view, self->appUrl.c_str());
            });
        } else if (!self->closed)
            self->failAndClose("web process terminated (" + std::string(why) + "); check the WebKitGTK runtime and sandbox configuration");
    }
    static int onDecidePolicy(Api::Object, Api::Object decision, int type, Session* self) noexcept {
        try {
            return self->policyDecision(decision, static_cast<PolicyEvent>(type));
        } catch (...) {
            self->rememberFailure();
            self->close();
            return 1;
        }
    }
    static void onDownloadStarted(Api::Object, Api::Object download, Session* self) noexcept {
        self->guard([self, download] {
            self->trackDownload(download);
        });
    }
    static int onDecideDestination(Api::Object download, const char* suggested, Session* self) noexcept {
        try {
            const auto destination = self->reserveDestination(suggested ? suggested : "");
            if (const auto entry = std::ranges::find(self->downloads, download, &Download::object); entry != self->downloads.end())
                entry->reserved = destination;
            else
                self->reservations.release(destination);
            api().downloadDestination(download, destination.c_str());
        } catch (...) {
            api().downloadCancel(download);
        }
        return 1;
    }
    static void onDownloadFinished(Api::Object download, Session* self) noexcept {
        std::string destination;
        if (const auto* path = api().downloadGetDestination(download))
            destination = path;
        self->guard([self, download, destination] {
            self->forgetDownload(download);
            if (self->downloadFinished)
                self->downloadFinished(destination);
        });
    }
    static void onDownloadFailed(Api::Object download, Api::Error*, Session* self) noexcept {
        self->guard([self, download] {
            self->forgetDownload(download);
        });
    }
    static int onRunFileChooser(Api::Object, Api::Object request, Session* self) noexcept {
        if (!self->chooseFiles) {
            if (self->chooserOpened)
                self->chooserOpened();
            return 0;  // The system dialog, attached to the window by WebKitGTK.
        }
        try {
            const auto               files = self->chooseFiles();
            std::vector<const char*> pointers;
            for (const auto& file : files)
                pointers.push_back(file.c_str());
            pointers.push_back(nullptr);
            if (files.empty())
                api().chooserCancel(request);
            else
                api().chooserSelect(request, pointers.data());
        } catch (...) {
            api().chooserCancel(request);
        }
        return 1;
    }
    static int onScriptDialog(Api::Object, Api::Object dialog, Session* self) noexcept {
        if (!self->answerScriptDialog) {
            if (self->scriptDialogOpened)
                self->scriptDialogOpened();
            return 0;  // WebKitGTK's dialog, attached to the window; closing the window dismisses it.
        }
        auto&        a = api();
        ScriptDialog description;
        switch (a.dialogType(dialog)) {
            case 1:
                description.kind = ScriptDialog::Kind::confirm;
                break;
            case 2:
                description.kind = ScriptDialog::Kind::prompt;
                break;
            case 3:
                description.kind = ScriptDialog::Kind::beforeUnload;
                break;
            default:
                description.kind = ScriptDialog::Kind::alert;
                break;
        }
        if (const auto* message = a.dialogMessage(dialog))
            description.message = message;
        if (description.kind == ScriptDialog::Kind::prompt)
            if (const auto* initial = a.dialogDefault(dialog))
                description.defaultText = initial;
        ScriptDialogAnswer reply;
        try {
            reply = self->answerScriptDialog(description);
        } catch (...) {
            reply = {};  // A failing injection dismisses the dialog; the page must not wait for it.
        }
        if (description.kind == ScriptDialog::Kind::prompt)
            a.dialogPromptText(dialog, reply.accepted ? reply.text.c_str() : nullptr);  // A null text is the prompt's null.
        else if (description.kind != ScriptDialog::Kind::alert) {
            a.dialogConfirm(dialog, reply.accepted ? 1 : 0);
        }
        return 1;
    }
    static int onNavigationTimeout(void* data) noexcept {
        auto* self            = static_cast<Session*>(data);
        self->navigationTimer = 0;
        self->failAndClose("initial navigation timed out after " + std::to_string(self->startupTimeout.count()) + " milliseconds; check the local server");
        return 0;
    }

    /// The GdkSurface of the window, once GTK has realized it (null before).
    Api::Object surface() const {
        return a.nativeSurface ? a.nativeSurface(window) : nullptr;
    }
    /// "x11:<hex XID>" under X11, empty otherwise (Wayland's identifier is exported asynchronously, see startPortalExport).
    std::string x11PortalParent() const {
        const auto target = surface();
        if (!target || !a.instanceIsA || !a.x11SurfaceType || !a.x11Xid || !a.instanceIsA(target, a.x11SurfaceType()))
            return {};
        char text[32];
        std::snprintf(text, sizeof text, "x11:%lx", a.x11Xid(target));
        return text;
    }
    // The export is asynchronous: its answer can arrive after the window closed and another one opened. `data` is the
    // generation of the publication that asked, so the host drops an answer that is not about the current window.
    static void onWaylandExported(Api::Object, const char* handle, void* data) {
        if (handle)
            nativeWindowHostOf<WebKitGTKHost>().setPortalParent(std::string("wayland:") + handle, reinterpret_cast<std::uintptr_t>(data));
    }
    // gdk_wayland_toplevel_export_handle fails until the toplevel has its xdg role: retry every 100 ms for 5 s, then give up
    // (the identifier stays empty and a dialog is simply not parented).
    // One attempt: true when the identifier is set (X11) or its export was requested (Wayland). False while the surface is not
    // realized yet or the toplevel cannot be exported yet.
    bool tryPortalParent() {
        if (auto x11 = x11PortalParent(); !x11.empty()) {
            nativeWindowHostOf<WebKitGTKHost>().setPortalParent(std::move(x11), portalGeneration);
            return true;
        }
        const auto target = surface();
        return target && a.instanceIsA && a.waylandToplevelType && a.waylandExport && a.instanceIsA(target, a.waylandToplevelType())
               && a.waylandExport(target, onWaylandExported, reinterpret_cast<void*>(static_cast<std::uintptr_t>(portalGeneration)), nullptr);
    }
    static int onPortalTimer(void* data) noexcept {
        auto* self = static_cast<Session*>(data);
        if (self->tryPortalParent() || ++self->portalAttempts >= 50) {
            self->portalTimer = 0;
            return 0;  // done, or given up: the identifier stays empty and a dialog is simply not parented
        }
        return 1;      // not ready yet (no surface, no xdg role): try again in 100 ms
    }
    void startPortalExport() {
        // open() published this session's window just before run(): that is the generation current now.
        portalGeneration = nativeWindowHostOf<WebKitGTKHost>().generation();
        if (tryPortalParent())
            return;
        // GTK realizes the surface and the compositor gives the toplevel its role after present(): retry for 5 s.
        portalTimer = a.timeoutAdd(100, onPortalTimer, this);
    }

    void run(const std::string& url) {
        rethrowIfFailed();
        if (closed)
            return;
        navigationTimer = a.timeoutAdd(frontend::detail::timerMilliseconds(startupTimeout, "WebKitGTKFrontend"), onNavigationTimeout, this);
        presentTimer    = a.timeoutAdd(presentation.delayMs, onPresentTimeout, this);
        presentHidden();
        trace("load started");
        appUrl = url;
        a.load(view, url.c_str());
        if (!closed)
            a.loopRun(loop);
        rethrowIfFailed();
    }

    /// Starts the load of a secondary window and returns: the loop of the application's own window drives it.
    void start(const std::string& url) {
        navigationTimer = a.timeoutAdd(frontend::detail::timerMilliseconds(startupTimeout, "WebKitGTKFrontend"), onNavigationTimeout, this);
        presentTimer    = a.timeoutAdd(presentation.delayMs, onPresentTimeout, this);
        presentHidden();
        appUrl = url;
        a.load(view, url.c_str());
    }
};

struct OpenOptions {
    ContentPolicy                 contentPolicy{};
    WindowOptions                 window{};
    std::function<void(Session&)> configure{};
    ViewLaunch                    launch{};
    std::chrono::milliseconds     startupTimeout{30000};  // the initial document must load within this interval
    // The test injections of ViewOptions, for the first window and for the secondary ones.
    std::function<std::vector<std::string>()>                            chooseFiles{};
    std::filesystem::path                                                downloadDirectory{};
    std::function<void(const std::string&)>                              downloadFinished{};
    ScriptDialogHandler                                                  answerScriptDialog{};
    std::function<std::optional<std::string>(const Menu&)>               answerContextMenu{};
    std::function<std::vector<std::filesystem::path>(const FileDialog&)> answerFileDialog{};
    WebProcessHandler                                                    webProcessLost{};
};

/// The options a frontend receives, as the session of a window takes them.
inline OpenOptions openOptionsOf(const ViewOptions& view) {
    return {.contentPolicy      = view.contentPolicy,
            .window             = view.window,
            .launch             = view.launch,
            .startupTimeout     = view.startupTimeout,
            .chooseFiles        = view.chooseFiles,
            .downloadDirectory  = view.downloadDirectory,
            .downloadFinished   = view.downloadFinished,
            .answerScriptDialog = view.answerScriptDialog,
            .answerContextMenu  = view.answerContextMenu,
            .answerFileDialog   = view.answerFileDialog,
            .webProcessLost     = view.webProcessLost};
}

/// What the registry of the secondary windows (WindowRegistry.hpp) asks of GTK: reaping is an idle callback.
struct WindowHooks {
    static constexpr std::string_view name   = "WebKitGTKFrontend";
    unsigned                          reaper = 0;

    template <typename Registry>
    void scheduleReap(Registry&) {
        if (!reaper)
            reaper = api().idleAddFull(200, reap, nullptr, nullptr);
    }
    void cancelReap() {
        if (reaper)
            api().sourceRemove(std::exchange(reaper, 0));
    }
    void present(Session& session) {
        api().windowPresent(session.window);
    }
    bool close(Session& session) {
        session.close();
        return true;
    }
    static int reap(void*) noexcept;
};

/// The windows of the application beside the first one (#616). Every member is used on the interface thread only.
struct Windows : frontend::detail::WindowRegistry<Session, WindowHooks> {
    static Windows& instance() {
        static Windows windows;
        return windows;
    }
};

inline int WindowHooks::reap(void*) noexcept {
    auto& windows        = Windows::instance();
    windows.hooks.reaper = 0;
    windows.reap();  // destroys the sessions, outside of any of their own callbacks
    return 0;
}

/// On the interface thread: opens `file` in a window of its own, or brings the window already showing it to the front.
inline void openSecondary(const std::string& address, const std::string& port, const std::string& file, OpenOptions options, SandboxMode mode) {
    Windows::instance().open(
        file,
        [&](Session& primary) {
            auto session = std::make_shared<Session>(
                webfront::detail::BoundContentPolicy{applicationUrl(address, port, "", options.launch.origin), options.contentPolicy},
                options.window);
            session->secondary          = true;
            session->page               = file;
            session->trace.label        = file;  // its milestones are told from the first window's (#716)
            session->sharedNetwork      = primary.network;
            session->launch             = options.launch;
            session->startupTimeout     = primary.startupTimeout;  // the first window's delay and test injections
            session->chooseFiles        = primary.chooseFiles;
            session->downloadDirectory  = primary.downloadDirectory;
            session->downloadFinished   = primary.downloadFinished;
            session->answerScriptDialog = primary.answerScriptDialog;
            session->webProcessLost     = primary.webProcessLost;
            session->create(mode);
            if (options.window.satellite && primary.control) {
                primary.control->addSatellite(session->window);
                session->ownerControl = primary.control->liveness();
            }
            secondaryWindowControlsOf<WebKitGTKHost>().publish(file, *session->control);
            return session;
        },
        [&](Session& session, Session&) {
            session.start(applicationUrl(address, port, file, options.launch.origin));
        });
}

/// On the interface thread: asks the secondary window showing `file` to close, as its user would. False when there is none.
inline bool closeSecondary(const std::string& file) {
    return Windows::instance().close(file);
}

inline void
open(std::string_view address, std::string_view port, std::string_view file, const OpenOptions& options = {}, SandboxMode mode = SandboxMode::development) {
    initialize(mode);
    // One window per process: a second open() on the main thread is refused before it creates a window.
    frontend::detail::InterfaceSession<Windows>::refuseSecond(uiExecutorHostOf<WebKitGTKHost>(), WindowHooks::name);
    (void)frontend::detail::timerMilliseconds(options.startupTimeout, WindowHooks::name);  // refused before a window exists
    Session session(webfront::detail::BoundContentPolicy{applicationUrl(address, port, "", options.launch.origin), options.contentPolicy}, options.window);
    session.launch             = options.launch;
    session.startupTimeout     = options.startupTimeout;
    session.chooseFiles        = options.chooseFiles;
    session.downloadDirectory  = options.downloadDirectory;
    session.downloadFinished   = options.downloadFinished;
    session.answerScriptDialog = options.answerScriptDialog;
    session.webProcessLost     = options.webProcessLost;
    session.create(mode);
    session.control->answerContextMenu = options.answerContextMenu;
    session.control->answerFileDialog  = options.answerFileDialog;
    PublishedWindowControl publishedControl(windowControlHostOf<WebKitGTKHost>(), *session.control);
    if (options.configure)
        options.configure(session);
    // g_idle_add_full is thread-safe and wakes the main context the loop of run() iterates. GTK realizes the window at
    // present(): run() then sets the X11 identifier, and the Wayland one arrives later.
    auto&                                       host = uiExecutorHostOf<WebKitGTKHost>();
    frontend::detail::InterfaceSession<Windows> interfaceSession(host,
                                                                 nativeWindowHostOf<WebKitGTKHost>(),
                                                                 Windows::instance(),
                                                                 session,
                                                                 [&host] {
                                                                     constexpr int defaultIdle = 200;  // G_PRIORITY_DEFAULT_IDLE
                                                                     api().idleAddFull(
                                                                         defaultIdle,
                                                                         +[](void* data) -> int {
                                                                             static_cast<UIExecutorHost*>(data)->drain();
                                                                             return 0;  // G_SOURCE_REMOVE
                                                                         },
                                                                         &host,
                                                                         nullptr);
                                                                 },
                                                                 {.kind = NativeWindowKind::gtk, .pointer = session.window, .portalParent = {}});
    session.run(applicationUrl(address, port, file, options.launch.origin));
}

}  // namespace webfront::frontend::detail::webkitgtk
#endif

namespace webfront::frontend {

/** @brief Optional Linux WebKitGTK 6.0 window. Construct and open on the process main thread. */
template <detail::webkitgtk::SandboxMode Mode, typename OptionsProvider>
struct BasicWebKitGTKFrontend : EmbeddedFrontend<BasicWebKitGTKFrontend<Mode, OptionsProvider>> {
    static constexpr detail::webkitgtk::SandboxMode sandboxMode        = Mode;
    static constexpr bool                           requiresMainThread = true;  // GTK is initialized and run on the process main thread
    static constexpr bool                           secondaryWindows   = true;  // they share the first window's network session
    /// It can load its pages through the scheme of the direct origin instead of HTTP (WebFrontConfig::directView, ADR-017).
    static constexpr bool             directViews = true;
    static constexpr std::string_view name        = "WebKitGTKFrontend";
    static constexpr std::string_view enable      = "Configure on Linux with -DWEBFRONT_EMBED_WEBKITGTK=ON";
#if defined(WEBFRONT_EMBED_WEBKITGTK) && WEBFRONT_TARGET_LINUX
    static constexpr bool compiled = true;
#else
    static constexpr bool compiled = false;
#endif
    using Options = ViewOptions;
    using Host    = WebKitGTKHost;

    static Options defaultOptions()
        requires(!std::is_void_v<OptionsProvider>)
    {
        return OptionsProvider::get();
    }

#if defined(WEBFRONT_EMBED_WEBKITGTK) && WEBFRONT_TARGET_LINUX
    static void initializeNative() {
        detail::webkitgtk::initialize(Mode);
    }
    static void openNative(std::string_view address, std::string_view port, std::string_view page, const Options& options) {
        detail::webkitgtk::open(address, port, page, detail::webkitgtk::openOptionsOf(options), Mode);
    }
    static void closeNative(const NativeWindowHandle& window) {
        // gtk_window_close ignores a window that is not realized, and the window is presented only after the first frame:
        // a request made before that must still end the session, so the close-request signal is emitted itself.
        int handled = 0;
        detail::webkitgtk::api().emitByName(window.pointer, "close-request", &handled);
    }
    static void openSecondaryNative(std::string_view address, std::string_view port, std::string_view page, const Options& options) {
        detail::webkitgtk::openSecondary(std::string(address), std::string(port), std::string(page), detail::webkitgtk::openOptionsOf(options), Mode);
    }
    static bool closeSecondaryNative(std::string_view page) {
        return detail::webkitgtk::closeSecondary(std::string(page));
    }
#endif
};

}  // namespace webfront::frontend
