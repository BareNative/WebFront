# Frontends

[Back to the README](../README.md#use-webfront-in-your-project)

A frontend decides how the interface is displayed: the system browser (`DefaultBrowserFrontend`, the default), an embedded native web view (`WebView2Frontend` on Windows, `WKWebViewFrontend` on macOS, `WebKitGTKFrontend` on Linux) or, as a [last resort](DEVELOPING_WITH_AGENTS.md#the-window-the-systems-web-engine-first), an embedded Chromium window (`CEFFrontend`). The application code and interface assets do not change when the frontend does. Platform-specific notes live next to each frontend, for example [WebView2](WEBVIEW2.md) and [WKWebView](WKWEBVIEW.md). This page states the rules they all follow; the C++ concept is `frontend::FrontendType` in `include/webfront/frontend/Frontend.hpp`.

## The contract

A frontend is a type with:

| Member | Meaning |
| --- | --- |
| `static void initialize()` | Called once successfully per frontend type, before the first `BasicWF` listener is created. A thrown exception aborts construction; the next construction retries. With `WebFrontConfig::deferFrontend`, the first `show()`, `start()` or `initializeFrontend()` calls it instead ([one application type](#one-application-type-with-or-without-its-window)). |
| `static constexpr bool initializesFirst` (optional) | `true` when the constructor must call `initialize()` whatever `deferFrontend` says: CEF, whose child processes are the program started again. |
| `static void open(std::string_view port, std::string_view file)` | Called by `show()` / `openAndRun()` on the calling thread, while the HTTP server runs on its own thread. |
| `static void open(address, port, page, const ContentPolicy&)` (optional) | Preferred overload receiving the per-application [content policy](CONTENT_POLICY.md). |
| `static void open(address, port, page, const ContentPolicy&, const WindowOptions&, const ViewLaunch&)` (optional) | Richest overload: also receives the [view association](#view-association) proof of this launch. A frontend that offers it declares `static bool providesViewProof()`. |
| `static bool providesViewProof()` (required with the `ViewLaunch` overload) | `true` when the frontend gives the proof to its view, `false` when it does not (the system browser, which receives `ViewLaunch` only for the origin). While it is `true`, the developer environment's project writes and the terminal's C++ commands are refused to a page that is not a local client (ADR-027, section 2). A frontend with the `ViewLaunch` overload that leaves it undeclared fails to compile where WebFront checks it; any other frontend counts as `false`. |
| `static constexpr Action action` | What `BasicWF` does once `open()` returns. |
| `static void launch(address, port, page)` (optional) | Opens the interface and returns without waiting for it (the system browser spawns its opener command and does not wait for it to end). `BasicWF::start()` requires it; only a frontend without a window loop offers it (the system browser). A `launch(address, port, page, const ContentPolicy&)` overload is preferred when present; neither receives window options or the view-association proof. |
| `static constexpr bool endsOnRequest` (optional) | `false` when `requestClose()` cannot end every session (`NativeOrBrowserFrontend` with the plain system browser as fallback); `webfront::UIThread` then refuses the frontend. |
| `static void openSecondaryWindow(address, port, file, policy, window, launch)` and `static bool closeSecondaryWindow(file)` (optional) | A second window beside the one `open()` runs (#616), callable from any thread while it runs; `invokeOnUIThread()` (UIExecutor.hpp) hops to the interface thread. Opening a page a secondary window already shows brings it to the front (a hidden window stays hidden and does not take the focus); the first window's end closes the others. A window is identified by the `file` string as given, query included. `WebKitGTKFrontend`, `WKWebViewFrontend` and `WebView2Frontend` implement it: `BasicWF::openSecondaryWindow()` throws `std::logic_error` for a frontend without it (CEF, the system browser), never opening a browser. `BasicWF::supportsSecondaryWindow` tells it from the frontend type; an optional `static bool secondaryWindowsAvailable()` tells it at run time, and `BasicWF::canShowSecondaryWindow()` combines both. `NativeOrBrowserFrontendFor` offers the functions only when its native frontend does, and reports them unavailable once it fell back to the system browser. The call waits for the interface thread (it runs at once on that thread): a `cppFunction` callback, which runs on the server's thread, schedules it with `app.uiExecutor()` instead of holding every exchange of the application while it waits. A window that cannot start throws the failure to the caller; one that fails to load later closes and writes the failure to stderr (the call has returned: nothing can throw it). A request that runs after the first window closed is refused with `std::logic_error`. A frontend whose first window cannot host another yet throws `frontend::WindowNotReady` (a `std::logic_error`): `BasicWF` and `invokeOnUIThreadWhenReady()` try again from another thread, and pass it to a caller on the interface thread. WebKitGTK shares the first window's network session (cookies, storage; downloads are tracked by the first window) and ignores `WindowOptions::media`, `WindowOptions::hardwareBuffers` and `WindowOptions::sharedImages`. WKWebView shares its nonpersistent website data store and follows the first window's visibility (a hidden application shows no window and does not take the focus). WebView2 creates the second browser from the first window's environment, so the profile (storage, cookies) and the browser process are shared; it follows the first window's visibility, and has its own startup watchdog, with the first window's delay (the one `WebView2FrontendWithOptions` configured). A call made before the first window's own load has started (its environment, then its view, are being created) waits for that start, bounded by that window's watchdog, so that the second view is never created beside the first one (#716); on the interface thread it throws `std::logic_error`. Placement is left to the toolkit. |
| `static bool requestClose()` (optional) | Asks, from any thread, the session that `open()` runs to end as if the user had closed the window; false when nothing is open. `BasicWF::requestClose()` forwards it only for the application whose `show()` owns that session (its thread is the frontend's published interface thread). A frontend with an executor takes `requestClose(std::optional<UISession>)` and drops the request, on its interface thread, if another loop runs by then. |
| `static constexpr bool requiresMainThread` (optional) | `open()` belongs to the process main thread; `webfront::UIThread` refuses the frontend at compile time. Undeclared means any thread. |

- **Blocking.** With `Action::closeServerAfterOpen` (embedded windows), `open()` blocks until the window is closed, releases its session resources, and returns; `BasicWF` then stops the server and joins its thread, so `show()` returns after a clean shutdown. With `Action::keepServerRunning` (the system browser), the server keeps running after `open()` returns, until `stop()` or application destruction. The action determines server lifetime, not whether opening returns immediately: the built-in system-browser adapter waits for Enter in the console after launching the page and cannot observe when the external browser closes.
- **Threading.** Construct the application and call `show()` from its main thread when selecting an embedded frontend, because initialization can also have thread affinity. `show()` runs `open()` on that calling thread while the server runs separately. AppKit and GTK require toolkit-specific thread checks, and WebView2 needs an STA-compatible thread (an MTA thread is rejected with a clear error). Thread validation belongs in each adapter: the C++ concept checks signatures and supplies no main-thread detection or automatic dispatch. An adapter declares `requiresMainThread` (true for WKWebView, WebKitGTK, CEF and, on macOS, the system browser's loop mode) so that `webfront::UIThread` refuses it at compile time; the native adapters still check their toolkit's requirements before using it. An application that keeps its own loop follows [host integration](HOST_INTEGRATION.md).
- **Errors.** A frontend reports failure by throwing from `open()`, whatever its action. `show()` / `openAndRun()` stop and join the server before the original exception propagates, including non-standard exceptions, so a failed start leaves no running thread behind. `openWindow()` is a lower-level delegation API: it neither starts nor joins the server, and returns the requested `WindowAction` to its caller.
- **Unavailable frontends.** Every frontend type is always declared. In a build without its support, initialization or opening throws a message naming the CMake option that enables it (`-DWEBFRONT_EMBED_WEBVIEW2=ON`, `-DWEBFRONT_EMBED_WKWEBVIEW=ON`, `-DWEBFRONT_EMBED_WEBKITGTK=ON`, and for the last resort `-DWEBFRONT_EMBED_CEF=ON`).
- **URL.** Built-in frontends also provide `open(address, port, file)`, which `BasicWF` prefers when available. Build the URL with `frontend::detail::applicationUrl(address, port, file)` in `frontend/Url.hpp`: it uses the configured address and preserves URI query/fragment syntax and existing percent escapes. Spaces and UTF-8 bytes are encoded. For literal filename delimiters use `%23`, `%3F` and `%25`. The two-argument overload uses `127.0.0.1`; wildcard binds open their matching loopback address.
- **Selection.** `webfront::WebFront` always uses the system browser. An application opts into another frontend with `webfront::WebFrontWithFrontend<...>`; enabling an embedded engine at configuration time never changes the default.

A CEF view **without a window**, composed by the application's own engine, is not one of these frontends: it mounts in a
host's loop (`frontend/CEFOffscreen.hpp`), see [the interface as a texture](INTERFACE_TEXTURE.md).

## View association

`UI::isEmbeddedView()` tells whether a connection comes from the view of an embedded frontend of this application, and
`UI::isLocalClient()` is the only criterion of a "local client" for system services (ADR-020, rule 3). A loopback address
proves nothing: a remote browser behind a local proxy or an SSH tunnel, or another user of the machine, arrives from it too.

Each launch creates a random 256-bit secret. A frontend that implements the `open(..., const ViewLaunch&)` overload gives it
to its own view, in the process, at the start of every top-level document whose origin is the application's
(`ViewLaunch::origin`). The page receives it as the window property `__webfrontView`; `WebFront.js` takes it when it loads, removes
it from the window and presents it in the handshake of every connection of that page (a reconnection included). The server
accepts one handshake per connection and compares the secret in constant time; a proof of another size than 64 characters is
not even copied. It is never served over HTTP and never put
on a command line or in a URL.

| Engine | Injection at the start of the document |
| --- | --- |
| WKWebView | `WKUserScript`, `WKUserScriptInjectionTimeAtDocumentStart`, main frame only |
| WebView2 | `AddScriptToExecuteOnDocumentCreated`, top-level documents of the origin (the script checks `window === window.top`); the first navigation waits for successful registration in its completion handler, with the startup watchdog active during that wait; registration failure fails the opening |
| WebKitGTK | `WebKitUserScript` at document start, top frame, no URL allow list (the script compares `location.origin`, port included) |
| CEF | extra browser information given to `CefBrowserView::CreateBrowserView`, read by the renderer process's `OnBrowserCreated` and defined on the window by `OnContextCreated` through the same script as the other engines, evaluated in the new context so that the page itself answers for its origin (the render process app is the one given to `CefExecuteProcess`; a separate helper executable must give it its own `ViewSecretRenderApp`) |

- The system browser receives no secret (a command line or a history could disclose it, and a remote browser would present
  it first): its connections are never local, whatever their address. An application that accepts that risk sets
  `WebFrontConfig::trustLoopbackClients`, which reads the peer address and is unsafe on a shared machine or behind a proxy or tunnel.
- `NativeOrBrowserFrontend` passes the proof to the native window only.
- The association does not protect against a script admitted into the view (ADR-008): it shares the authority of the bridge
  and could read the property before `WebFront.js`. An adapter that cannot inject a script simply does not implement the overload.
- A custom frontend that wants services restricted to its own view implements the overload, declares
  `providesViewProof()` returning `true`, and applies
  `webfront::detail::viewSecretScript(secret, origin)` (or the engine's equivalent) at the start of the document. The helper
  returns an empty script, hence no association, unless the secret is lowercase hexadecimal and the origin a plain http origin;
  give it `webfront::detail::browserOrigin(address, port)` (lowercase, without port 80), which `ViewLaunch::origin` already is.
  The script uses the browser's `URL` parser to serialize that origin before comparing it with `location.origin`, including
  IPv6 compression and embedded IPv4 notation (`::ffff:127.0.0.1` becomes `[::ffff:7f00:1]` as a URL host).

## Window title and size

`maximized`, `fullscreen`, `frameless`, `alwaysOnTop`, `minimumWidth` and `minimumHeight` set the initial state,
decoration and smallest size of the window. Every embedded frontend applies them; a window manager or compositor may not
honour them, and always-on-top is not available under Wayland. A frameless window has no close button: the page offers
one (under WKWebView the title bar becomes transparent and its buttons are hidden). `satellite` makes a secondary
window a [satellite](#satellite-windows) of the first one. The system browser ignores all of this.

`WebFrontConfig::window` (`webfront::WindowOptions`: `title`, `width`, `height`) sets the initial window of the
embedded frontends (WebKitGTK, CEF, WebView2, WKWebView); the system browser ignores it. An empty title selects the
executable's name ("WebFront" if it cannot be determined), and a non-positive size selects 1200 x 800. `BasicWF` passes the
options to a frontend that provides `open(address, port, file, policy, window)`; WebView2 and WKWebView also accept
them in `WebView2Options::window` and `WKWebViewOptions::window`. The title does not follow
`document.title`: an application changes it with [`setTitle`](#window-control-persistence-and-menus). `background` colours the view under the page and the window, and every embedded
frontend shows its window when the first document has loaded or after one second (CEF and WKWebView at the document's load, WebKitGTK
and WebView2 at their first frame), so that the window does not appear blank; CEF applies the colour to the browser
and to its window, as an opaque colour whatever non-zero alpha is given (CEF accepts only 0x00 or 0xFF; `#rrggbb00` leaves its default), and `media`, `hardwareBuffers` and [`sharedImages`](WEBKITGTK.md#shared-images) concern WebKitGTK only.

## Window control, persistence and menus

`WindowOptions::rememberAs` names the window: when it closes, an embedded frontend writes its position, size, maximized
and full screen state to `<name>.window.json`, and the next window of that name opens there. The folder is
`$XDG_STATE_HOME/webfront` (or `~/.local/state/webfront`), `~/Library/Application Support/webfront` or
`%LOCALAPPDATA%\webfront`; `stateDirectory` replaces it. A position on a screen that is gone is not applied. A secondary
window is remembered too when the `WindowOptions` given to `openSecondaryWindow()` name it: give each window its own name.

`app.windowControl()` gives C++ the window of the embedded view, on its [interface thread](#interface-thread-executor):
`placement`, `move`, `resize`, `setMaximized`, `setFullscreen`, `minimize`, `setAlwaysOnTop`, `setMinimumSize`, the title
(`title`, `setTitle`: one line of well-formed UTF-8, at most 1024 bytes, `invalid` otherwise), the screens
(`screenAreas`: the part of each screen windows may use, in the units of the placement, so that `move` puts a window on a
chosen screen), the
application menu (`setMenu`, with shortcuts such as `CmdOrCtrl+S`), a context menu (`showContextMenu`), a notification
icon (`setTray`), global shortcuts that the system delivers whichever program has the keyboard (`setGlobalShortcuts`,
`failed` when another program holds one) and `features()`, which tells beforehand what answers `unsupported`. `app.windowControl(page)` is
the control of the secondary window showing `page` (the string given to `openSecondaryWindow()`): `notOpen` until it
opens, `closed` once it closed, then the next window of that page.

`showFileDialog(dialog, chosen)` shows a file dialog of the system over the window, asked by C++ and for C++: a menu
entry such as "Open…" or "Save as…" needs no gesture in the page, and the paths never reach the page unless the
application sends them. `dialog.kind` is `open` (one existing file), `openMany`, `folder` or `save` (the system asks
before an existing file is replaced); `title`, `filters` (a name and extensions without their dot, e.g.
`{"Firmware", {"hex", "elf"}}`; none offers every file), `directory` (absolute, shown first) and `suggestedName`
(`save` only, a file name and not a path) are optional, and a request that cannot be shown as described answers
`invalid`. `chosen` runs once on the interface thread with the absolute paths, or with none when the dialog was
dismissed or its window closed first; it may run before `showFileDialog` returns (Windows runs the dialog in a modal
loop, during which the interface thread's work still runs).

```cpp
// The page asks for it from a menu entry; the dialog and its answer stay on the C++ side.
app.cppFunction("openFirmware", [&](App::UI ui) -> webfront::ResultTask<void> {
    co_await (app.uiExecutor().schedule() | ex::then([&, ui] {
        if (const auto window = ui.windowControl().get())
            static_cast<void>((*window)->showFileDialog(
                {.kind = FileDialog::Kind::open, .title = "Load firmware", .filters = {{"Firmware", {"hex", "elf"}}}},
                [&](std::vector<std::filesystem::path> paths) {
                    if (!paths.empty())
                        load(paths.front());
                }));
    }));
});
```

| Frontend | Dialog | Notes |
| --- | --- | --- |
| WKWebView | `NSOpenPanel` / `NSSavePanel` as a sheet of the window | the title shows as the panel's message; the extensions of all the filters are accepted together (AppKit has no list of kinds) |
| WebView2 | `IFileOpenDialog` / `IFileSaveDialog` owned by the window | file system paths only; `save` adds the extension of the first filter to a name typed without one |
| WebKitGTK | `GtkFileChooserNative` (the portal's dialog where the session has one) | feature `fileDialogs` absent when the GTK in use lacks it |
| CEF (Chrome runtime) | the runtime's dialog (`CefBrowserHost::RunFileDialog`) | |

`ViewOptions::answerFileDialog` is the test injection: it answers in place of the system, after the request was validated.

`ui.windowPage()` names the secondary window a connection comes from (nothing for the first window): each secondary window
proves itself with a secret of its own, so the page does not choose it. `ui.windowControl()` is the control of that window.

The page reaches the same operations when the application constructs the optional service before `show()`:

```cpp
#include <webfront/services/window/WindowService.hpp>

webfront::services::Window<decltype(app)> windowService(app);
```

The page side is `windowService()` of `@webfront/services`, which `wf` [provides](DEVELOPER_ENVIRONMENT.md#the-packages-wf-provides):
import it by name, in the version that goes with the library (a directory embedded from CMake takes it with
[`PACKAGES services`](EMBEDDED_ASSETS.md#embedding-an-interface-directory-from-cmake)). Only the connection of the embedded view is served: any other
one is rejected with `window.notEmbedded` ([ADR-020](adr/ADR-020-services-systeme.md)). Every script the view admits can
use the service. A page acts on the window it lives in: the page of a secondary window moves, resizes and renames that
window, and its context menu opens there. The application menu of macOS, the notification icon and the global shortcuts
belong to the application whichever window sets them: the last call wins, and its selections go to the page that made it.

`openWindow(page, {title, width, height, rememberAs, satellite})` opens a page of the application in a window of its own, as
`openSecondaryWindow()` does, and `closeWindow(page)` closes it. The page is a reference under the application's origin,
never a URL, and `window.unsupported` answers where the frontend has one window only (CEF).

`app.subscribeWindowClosed(handler)` tells C++ the page of each secondary window that closes, whoever closed it (its user,
`requestClose(page)`, or the end of the first window), on the interface thread and for as long as the returned
subscription lives. A page asks for the same with `onWindowClosed(handler)` of the service. The windows that end with the
first one are told to C++; their pages, which end too, may not hear it.

The page of a [native rendering window](NATIVE_RENDERING.md#what-the-page-asks-of-its-window) is served the same way, with
the window it is in: a view that a host mounts itself is an embedded view by its proof, and its container says which window
it lives in. A view whose container says nothing keeps `window.unsupported` everywhere. In C++, `ui.windowControl()`,
`ui.uiExecutor()`, `ui.canShowSecondaryWindow()` and `ui.openSecondaryWindow(page, options)` follow the window of the
connection, whoever made it; the functions of `app` name the frontend's, or the first hosted window when the frontend shows none.

| | WebKitGTK | WKWebView | WebView2 | CEF |
|---|---|---|---|---|
| position, always on top, screens | X11 only; `unsupported` under Wayland | yes | yes | not under Wayland |
| size, maximize, full screen, minimize, minimum size, title | yes | yes | yes | yes |
| application menu and shortcuts | menu bar in the window | the macOS menu bar | menu bar; shortcuts while the page has the keyboard | a bar of buttons above the page; shortcuts are accelerators of the window (none with Meta) |
| context menu | yes | yes | yes | yes |
| notification icon | StatusNotifierItem on the session bus (GTK 4 has no status icon); `failed` without a notification area | status item | notification area | Linux: as WebKitGTK; elsewhere `unsupported` |
| `activate("context", id)` (automation) | yes | yes, while the menu is shown | yes, while the menu is shown | yes |
| global shortcuts (`setGlobalShortcuts`) | X11 only (keys grabbed on the root window); `unsupported` under Wayland | Carbon hot keys | `RegisterHotKey` | X11 only; `unsupported` under Wayland |

Under Wayland the system neither tells nor accepts where a window is: a placement has no position, and a remembered
window reopens with its size and state only (tested with a headless weston where it is installed,
`WebKitGTKWayland-*`). Nor does Wayland
tell a window that it is minimized: WebKitGTK reports `minimized` under X11 only. Positions and sizes are in the units of the toolkit (pixels of the outer window on Windows,
points of the frame on macOS) and are meant to be given back on the same machine.

On Linux, maximizing, full screen and minimizing depend on a window manager; the automated tests, which run without one,
do not verify their effect.

GTK 4 reports no window move, so WebKitGTK samples the position every 100 ms to know where a window was before the window
manager maximized or full-screened it; a sample counts once the next one agrees. A window moved and then maximized within
about 200 ms of that move therefore reopens at its previous normal position, never at a wrong one. CEF reports the
position as unsupported in a Wayland session (`XDG_SESSION_TYPE=wayland`), even though an X server may be reachable.

### Satellite windows

A secondary window opened with `WindowOptions::satellite` (or `satellite: true` from the page) is a tool window of the
first one, such as an instrument beside a workbench: it stays above the first window, without rising above the windows of
other programs, and the shortcuts of the application menu answer while it has the keyboard, so that a shortcut set with
`setMenu` on the first window does not stop working when the user clicks in the satellite. The first window ignores the
option, and a window keeps what it was opened as.

| Frontend | Mechanism | What the system adds |
| --- | --- | --- |
| WKWebView | a child window of the first one (`addChildWindow:ordered:`); the menu bar is the application's | it moves with the first window; a hidden application's satellite is not attached |
| WebView2 | a window owned by the first one; keys the page does not take are matched against the first window's menu | no taskbar button; it leaves the screen while the first window is minimized and is destroyed with it |
| WebKitGTK | `gtk_window_set_transient_for`; a shortcut controller of its own for the menu's shortcuts | the window manager decides the stacking: the automated tests, which run without one, check the relation and not its effect |

The selections reach the handler given with the menu, in the first window's page when the page set it. A context menu, the
tray and the global shortcuts are unchanged.

## Preferences

A page that keeps a theme or a layout in `localStorage` loses it when the port of the address changes (the storage
belongs to the origin, see [several instances](HOST_INTEGRATION.md#several-instances-at-once)), and each frontend keeps it
in a profile of its own: the application shown in WKWebView does not find what it kept in the browser. The optional
preferences service keeps these values on the C++ side, in one file that every frontend and every port reads:

```cpp
#include <webfront/services/preferences/PreferencesService.hpp>

webfront::services::Preferences preferences(app, {.name = "bench"});
```

```js
import {preferences} from '@webfront/services';  // provided by wf: nothing to install

const settings = preferences();
const layout = await settings.get('layout', {columns: [240, 0.6]});
await settings.set('theme', 'dark');
```

The file is `<name>.preferences.json` in `PreferencesOptions::directory`, or in the user's state folder of the platform
when it is empty: the folder of the [window placements](#window-control-persistence-and-menus). It is one JSON object of
strings, rewritten whole at each change (written beside under a name of its own, then renamed over the file) and read once, when the service is
constructed. A file that is absent or unreadable gives no preference, and the first change replaces it. Two processes that
share a name each keep what they read when they started: the last one to write wins.

A key is one line of 1 to 128 bytes; a value is text that C++ does not interpret (the page side writes JSON) of at most
64 KiB, with at most 1024 keys and 1 MiB in all. Calls are rejected with the codes `preferences.invalid`,
`preferences.full`, `preferences.unavailable` (an invalid name, or no state folder) and `preferences.failed` (the file was
not written: the preferences are as they were). Only the embedded view is answered; another connection is rejected with
`preferences.notEmbedded` unless the application sets `everyConnection`, which lets a browser that reaches the
application read and change the same preferences. C++ reads and changes them with `preferences.store()`
(`get`, `set`, `remove`, `clear`, `all`, from any thread). The user's other programs can read the file: it is no place
for a secret.

A page that shows what another window, another page or C++ may change watches the preferences:

```js
const stop = settings.watch((key, value) => apply(key, value));  // value is undefined once the key was removed
await stop.ready;                                                // from here on, no change is missed
apply('theme', await settings.get('theme', 'light'));
```

The handler is called with each change that the page did not make itself, in the order of the changes, whoever made it: `set`,
`remove`, or `clear`, which is told as the removal of each key. When a page and another change one key at the same time, the
page is told of the other's change only if it came last: what it shows is then what is kept. A page that is linked again
after a [lost connection](ASYNC_EXECUTION.md#reconnection) is told the changes from that moment on; it reads
what it shows again in `webFront.onReconnect`. `stop.ready` rejects for a page the service does not answer.

C++ listens with `preferences.store().subscribe(handler)`, for as long as the handle it returns lives. The handler gets a
`PreferenceChange` (key, value or nothing, number of the change), every change included, on a thread that changes the
preferences: often the one of the server, so it hands long work over. `store().set()` from a native menu thus reaches the pages
that watch, with nothing more to send. What another process writes in the same file is told to nobody.

## Content policy

The [shared content policy](CONTENT_POLICY.md) defines bridge-origin authorization, embedded navigation, popup handling, DevTools and context-menu settings, including defaults and opt-outs. The system browser cannot expose embedded navigation/UI hooks; its bridge is protected by the same server check.

## Contract tests

`test/unit/FrontendContractTests.cpp` uses a synchronized mock window and a server loop that stays active
until stopped. It verifies blocking until closure, execution on the calling thread, server-loop
completion before `show()` returns or propagates an exception, and continued service after a
`keepServerRunning` frontend returns. Standard and non-standard exceptions are covered, including
startup failures before any window is created. Coordination waits have a 30-second upper bound.
`test/unit/WebFrontTests.cpp` also checks initialization once per frontend type, retry after failed
initialization, frontend selection and unavailable-engine diagnostics. These tests need no GUI.

## Lost web process

A view's page runs in a process of the engine that can be lost: a crash, or a memory limit, for instance under an agent's
script (ADR-032). WKWebView, WebKitGTK, WebView2 and CEF tell the application through `ViewOptions::webProcessLost`, on the
interface thread, with the reason in words, and do what it answers:

```cpp
struct Recovering {
    static webfront::frontend::ViewOptions get() {
        webfront::frontend::ViewOptions options;
        options.webProcessLost = [losses = 0](std::string_view reason) mutable {
            webfront::log::warn("web process lost: {}", reason);
            return ++losses <= 3 ? webfront::frontend::WebProcessRecovery::reload : webfront::frontend::WebProcessRecovery::fail;
        };
        return options;
    }
};
// or WebKitGTKFrontendWithOptions, WebView2FrontendWithOptions, CEFFrontendWithOptions
using Frontend = webfront::frontend::WKWebViewFrontendWithOptions<Recovering>;
```

- `reload` loads the window's page again in a new process. The pages of the lost process are gone with their bridge
  connections: a pending call fails, a running agent's script ends with `webfront.code.viewlost`, and the page that
  connects is a new `UI`. The application attaches its state again as after a reconnection (`onUIStarted`, `ui.pageId()`);
  the next script runs in the new page.
- `fail` ends the window: `show()` throws with the reason. Without a handler the same happens, except with CEF, which
  keeps its window as before, dead page and all.
- With WebView2, only a lost renderer can load again: a lost browser process is told, then ends the window whatever the
  answer. A windowed CEF application has no secondary windows.
- A process lost again asks again. Bound the retries, as above: a page that always exhausts its memory would otherwise be
  reloaded without end.

Secondary windows use the first window's handler. Each window that lost its process asks for itself, so engines that share
one process between windows ask once per window. The handler's state is copied with the options at each opening. The
surfaces of native rendering (`WKWebViewSurface`, `WebKitGTKSurface`, `WebView2Surface`) and the CEF off-screen view have
their own path and do not use this option.

## File chooser and downloads

The embedded frontends use their engine's file chooser and download handling without a WebFront API (ADR-020, rule 6).
Coverage varies by engine and does not yet qualify all native dialogs, `accept` filters or directory selection. A `blob:` URL of an
admitted origin passes the navigation policy (`webfront::detail::blobOriginUrl`); a `blob:` URL of any other origin does not.

| Frontend | Chooser | Download | Test injection |
| --- | --- | --- | --- |
| WebKitGTK | default `run-file-chooser` dialog (portal under Flatpak) | `download-started` / `decide-destination`: the user's XDG download folder (`~/Downloads` when none is configured, never the home folder itself; leading dots are removed from names), the page's name reduced to its last component, never overwriting (`name (1).ext`), also between downloads that run at the same time (`DownloadReservations`) | `Session::chooseFiles`, `downloadDirectory`, `downloadFinished` |
| CEF (Chrome runtime) | the runtime's dialog | the runtime's download handling | `SimpleCEFClient::chooseFiles` (`CefDialogHandler::OnFileDialog`), `downloadDirectory`, `downloadFinished`. The runtime itself turns a suggested name `../x` into `_x` |
| WKWebView | `runOpenPanelWithParameters` shows an `NSOpenPanel` sheet of the window; only frames of the application's own origin | `WKDownload` (macOS 11.3+): a save panel proposes the name | `WKWebViewOptions::chooseFiles`, `downloadDirectory`, `downloadFinished` |
| WebView2 | the engine's native chooser | the engine's native download UI | DevTools intercepts the chooser in tests; `DownloadStarting` redirects the download to a private path |

The engines require a user gesture to open a chooser, so the native scenarios click with a real pointer event (XTest under
Xvfb for WebKitGTK), a `Runtime.evaluate` with `userGesture` (CEF) or `evaluateJavaScript`, which WebKit treats as a user
gesture (WKWebView). The WKWebView scenarios (`WKWebViewLifecycle-download`, `-choose-file`, `-cancel-choose`,
`-replaced-download`) use the test injections of `WKWebViewOptions`: they qualify the delegate wiring, the blob download
policy, the destination handling and the replace-on-success logic, not the system `NSOpenPanel`/`NSSavePanel` themselves.
The real panels were driven by hand on macOS before the private staging change in `52d8c68` (accessibility actions, a
local slow server, no automated test): saving and the
"Replace" choice report the finished download and leave no `.part` file; cancelling the save sheet creates nothing; an
`<input webkitdirectory>` panel offers folders only; two simultaneous downloads of one name get `same.bin` and
`same (1).bin`; closing the window cancels the downloads in progress and removes their incomplete files; a response the
engine cannot display (`application/octet-stream`) is saved as a download.
These earlier manual results do not qualify the private staging implementation; the PR records subsequent validation
separately. Native dialog qualification remains incomplete.
WebKit reduces a suggested name such as `../x.txt` to `_x.txt` before the frontend sees it.
If all 10,000 candidate names are occupied, automatic destination selection fails and cancels the download.
WKWebView writes each download in a private staging directory beside the destination. On success it installs the file;
if a destination that was free appears during the download, it preserves that file and discards the download. Failed and
cancelled downloads remove their staging directory. A new destination is installed with a hard link, or by a copy that still refuses an existing file on filesystems without links (exFAT, network shares); a failed installation is reported on `stderr`. Staging directories left by a crash are removed after a week. Two downloads cannot target the same chosen file at once. The file chooser opens only for the application's own origin.

### Tests

`ConsumerJasmine-file-services` (all engines) checks that files reach the page as `File` objects, that the `accept` and
`webkitdirectory` properties keep their values (filtering and directory selection themselves are not exercised), and
that offering a generated Blob leaves the page and the bridge working. `WebKitGTKAdapter-download|choose-file|cancel-choose`
and `CEFFileServices-download|choose|cancel` drive the dialog and the download through the injection points.
`WebKitGTKAdapter-download-user-dir` checks that, without a configured folder, the download lands in GLib's user download
directory (read from `user-dirs.dirs`, not from an environment variable). `WebKitGTKAdapter-close-with-dialog` opens the
real system dialog with a pointer click, closes the window under it and requires a clean exit; CEF and WebView2 do not
test that case. `WKWebViewLifecycle-close-with-open-panel|close-with-save-panel` close the window under an
`NSOpenPanel` / `NSSavePanel` sheet, and `choose-in-blank|choose-in-srcdoc` open a chooser from `about:blank` and `srcdoc`
frames, which WKWebView judges by their inherited origin.
`WebView2Lifecycle-file-choose|file-cancel|file-download` verifies the engine's chooser request, selection and cancellation
events, and the bytes written by a completed Blob download. It intercepts the chooser with DevTools and suppresses the download UI,
so it does not qualify the native dialogs themselves or closing the window while one is open.

## Script dialogs

`alert`, `confirm` and `prompt` work in every embedded frontend, and `beforeunload` in all but WKWebView, without a WebFront API (ADR-020, rule 6, #452).
All four engines use the system's or the engine's own box attached to the window by default; each frontend also has a test
injection that answers without a box, with the shared types of `frontend/ScriptDialogs.hpp` (`ScriptDialog`,
`ScriptDialogAnswer`, `ScriptDialogHandler`). Closing the window with a box open never waits for an answer. Under WKWebView the sheet's completion handler answers dismissed (`false` for `confirm`, `null` for `prompt`);
under the other engines the page is gone with the window, and the value its call would have returned is not observable.

| Frontend | Dialogs | Test injection |
| --- | --- | --- |
| WebKitGTK | `script-dialog` signal; the default handler shows WebKitGTK's dialog on the window | `Session::answerScriptDialog` (`scriptDialogOpened` reports the default dialog) |
| CEF (Chrome runtime) | `CefJSDialogHandler` (`OnJSDialog`, `OnBeforeUnloadDialog`) answered only by the injection; otherwise the runtime's own dialogs | `SimpleCEFClient::answerScriptDialog` |
| WKWebView | the three `WKUIDelegate` panel methods (alert, confirm, prompt; not `beforeunload`, see below) show an `NSAlert` sheet of the window (an accessory text field for `prompt`); only frames whose security origin is the application's, others (including a sandboxed frame without `allow-same-origin`, whose origin is opaque even at the application's URL) are dismissed | `WKWebViewOptions::answerScriptDialog` |
| WebView2 | the engine's own dialogs, until the injection turns them off and answers `ScriptDialogOpening` (kinds alert, confirm, prompt, beforeunload) | `Session::answerScriptDialog` (adapter-internal, set from a `prepare` hook) |

Origin filtering differs: WKWebView answers dismissed for a frame outside the application's origin, because its code shows the
box itself. WebKitGTK, CEF and WebView2 leave the decision to the engine's own dialog (or to the injection), without a
WebFront origin check; the content policy that already restricts navigation to admitted origins is the guard there.

**Limit: closing the window does not ask `beforeunload`.** Closing the window itself is not a page navigation. Under WebView2
the window's `WM_CLOSE` ends in `ICoreWebView2Controller::Close`, which does not raise `beforeunload`; navigations and reloads
can reach the handler. Under WebKitGTK and CEF this was not verified. A page can therefore lose unsaved changes when the user
closes the window; the application must save its state itself (for example on `visibilitychange`).

**Limit: WKWebView does not handle `beforeunload`.** The public `WKUIDelegate` has no method for it; WebKit routes it through a
private selector (`_webView:runBeforeUnloadConfirmPanelWithMessage:initiatedByFrame:completionHandler:`), not through the confirm
method, and WebFront does not implement a private selector. A page that asks for a confirmation before leaving can therefore
lose unsaved changes under WKWebView; the application must save its state itself (for example on `visibilitychange`). This was
not verified on macOS: support through the private selector, if wanted, needs a decision and a check on a real system. The other
three engines report `ScriptDialog::Kind::beforeUnload`.

Tests: `WebKitGTKAdapter-script-dialogs` and `CEFFileServices-dialogs` check that each dialog reaches the injection with its
message and default text, that a confirmed `confirm` returns `true`, an accepted `prompt` returns its text and a dismissed
one returns `null`. `WebKitGTKAdapter-close-with-script-dialog` and `CEFFileServices-hold` close the window under an open
alert; `WKWebViewLifecycle-script-dialogs|close-with-script-dialog|sandboxed-script-dialog` (the last: a sandboxed opaque-origin frame's `confirm` is dismissed, never shown) and `WebView2Lifecycle-script-dialogs` cover the same
on their engines (the WebView2 case has no close-under-dialog scenario). No scenario triggers a real `beforeunload` (the
engines show it only after a user gesture on the page); its wiring is implemented but not exercised end to end.

## Assistive technologies

Each engine exposes the page through its platform's accessibility interface. What was measured is limited:

- WebKitGTK (AT-SPI): the tree of a probe page was read once under Xvfb; roles, names, states and later changes of the
  DOM were there. Not part of the tests.
- WebView2 (UI Automation): the tree of a probe page is read by `WebView2Lifecycle-accessibility-tree` on every Windows run;
  roles, names, states, the live region and an element added after loading are there.
- WKWebView (NSAccessibility), CEF and the system browser: not measured.

No screen reader was run on any of them. See [accessibility](ACCESSIBILITY.md#engines-and-assistive-technologies).

## Adding a frontend

1. Implement the type in `include/webfront/frontend/` following the contract above and include it from `Frontend.hpp`. Keep platform headers behind the option's macro.
2. Add its support module and one `webfront_register_frontend(...)` entry in `cmake/Frontends.cmake`, using the fields below.
3. Extend `FrontendSelection` coverage and run the shared Jasmine and lifecycle suites. Enabling the engine on a `TEST_PLATFORMS` platform automatically registers the shared lifecycle cases; `WEBFRONT_TEST_FRONTEND` selects its C++ type in both runners.

| Field | Meaning |
| --- | --- |
| `OPTION` | Availability option named `WEBFRONT_EMBED_<NAME>`, always defaulting to `OFF`. |
| `DESCRIPTION` | Plain-text CMake option help, checked against the option table below after removing Markdown code delimiters. |
| `PLATFORMS` | Supported CMake platform names. Enabling the option elsewhere fails before fetching dependencies. |
| `SUPPORT` | Module loaded when the engine is enabled. Registration checks that its file exists. |
| `SETUP` | Optional function configuring each application's target, including runtime deployment. |
| `POLICY` | `strict` rejects an unavailable engine for the browser runner; `lenient` permits a diagnostic build. CEF uses `lenient` to retain its CEF-off runner. |
| `TEST_PLATFORMS` | Platforms with a validated browser runner, independently of engine availability. Currently Linux for CEF and WebKitGTK, Windows for WebView2 and macOS for WKWebView. |
| `TEST_NAME`, `TEST_TIMEOUT` | Shared Jasmine CTest name and positive timeout in seconds. |
| `TEST_SETUP` | Optional function adding engine-specific tests. It receives the explicit list of registered shared tests (including Jasmine), and runs even if missing Xvfb prevents shared registration; the module decides which additional tests need a display. |
| `XVFB_LINUX` | Wrap the shared tests with Xvfb on Linux. Other registered test platforms run without that wrapper. |
| `STARTUP_TRACE` | The frontend prints the `WebFront startup: window shown at <ms> ms` milestone on standard error when `WEBFRONT_STARTUP_TRACE=1` (see `WKWebView.hpp`). Only then are `<Frontend>StartupTime-cold` and `-warm` registered; a frontend without it (CEF, a third party) gets no start-up test and no failing standard tier. Requires `OPTION`. |
| `ALWAYS_AVAILABLE` | Declare a frontend without an availability option. Defaults to `POLICY lenient`, rejects `POLICY strict`, and cannot supply engine or test fields. |

The selectors, cache choices, diagnostics, dependency loading and CTest registration use this entry. The optional `SETUP` and `TEST_SETUP` functions are checked immediately after the enabled support module is loaded.

Registry order determines the initial cache default: the first enabled embedded engine supported on the target platform wins. Reconfiguration preserves that cached choice. WebView2 precedes CEF on Windows, WKWebView precedes CEF on macOS. Use `-DWEBFRONT_WEBTEST_FRONTEND=WebView2` to switch explicitly, or `-UWEBFRONT_WEBTEST_FRONTEND` to recompute the default. Selecting CEF on Windows or macOS emits a warning because no browser test is validated there. With no embedded engine enabled, the runner retains CEF for its diagnostic build and registers no browser test.

## Lifecycle tests

`test/web/FrontendLifecycle.cpp` runs the same cases under the selected embedded engine:

- `no-bridge`: close a page that never connects to the bridge and return from `show()`.
- `early-close`: close immediately from the page's first script, before any bridge connection.
- `rejected-ready`: reject `webFront.ready` using an unreachable WebSocket endpoint, handle the rejection and close.
- `unconnected` (#1295): a page whose first connection fails tells its host with a request (`unconnected.js`), which ends its case at once with the reason.
- `navigation-failure`: open an unreachable initial URL and require a navigation exception.
- `path-encoding`: load `encoded path #.html` and verify that its query and fragment survived.
- `content-policy`: block a popup and a foreign-origin top-level navigation while keeping the original page alive.
- `navigation-allow-list`: permit the same top-level destination through the explicit navigation allow-list.
- `second-window` (#616): a second window shares storage, a `cppFunction` and a pushed `jsFunction` with the first and carries the embedded-view proof; the same page again opens nothing; closing the second leaves the first usable and it can reopen; closing the first closes the second; a window opened as soon as the loop runs, before the first page connected, opens; a request that runs in the pass where the first window closed is refused (WebKitGTK, WKWebView). Frontends without the capability must refuse with `std::logic_error`.
- `secondary-close` (#702, #708; WKWebView and WebView2): a secondary window opened and closed five times in a row disconnects each time within 3 s, and the first window stays usable.
- `host-close`: a host thread exchanges with the page while `show()` runs, then `requestClose()` ends the session; a request before and after the window is refused.
- `host-thread` (not CEF): `webfront::UIThread` runs the application on a secondary thread where the frontend allows it; elsewhere a window opened on a secondary thread must be refused with the main-thread diagnostic.
- `view-association`: the page of the view connects with the secret of the launch and `UI::isEmbeddedView()` is true; a second connection of that page, from the same loopback address and without the secret, is not associated.

Each runs in a separate process as `<Frontend>Lifecycle-<case>`, with the registry's timeout, the
`web-integration` label and the same port lock as Jasmine. Linux CEF and WebKitGTK cases use Xvfb. On Linux CEF, run
`cmake --build <build> --target webtest developer_integration webfront-wf --parallel` to prepare the complete browser suite.
For other validated test platforms, build all targets to include engine-specific runners as well. Run
`ctest --test-dir <build> -L web-integration --output-on-failure` for the complete browser suite.
A missing Xvfb skips both shared suites. A new frontend inherits this coverage through its registry
entry; no engine-specific lifecycle runner is required.

`CEFContentPolicy` additionally opens DevTools under Xvfb and checks the runtime command IDs and context-menu filtering.

WebView2 retains a separate runner for COM, missing runtimes, startup timers, later navigation
failures, slow page loading, repeated `show()` calls and native closure during window creation.
Repeated-show coverage includes rejected ready and encoded paths; a separate navigation case also
checks the WebView2 error diagnostic. These cases use WebView2's implementation details and keep
their own CTest timeouts.

WKWebView adds native main-thread, Quit/closure, repeated-opening, initial HTTP failure, stalled-loading
deadline and data-store/inspector/menu tests. See [WKWebView verification](WKWEBVIEW.md#unattended-verification).

## Interface-thread executor

An embedded frontend runs a loop on the thread that called `show()`; services (the native dialogs of ADR-020) must run code
there. `app.uiExecutor()` returns a `frontend::UIExecutor`, a cheap handle: `available()` is true while the loop runs, and
`schedule()` is a sender completing on the interface thread (compose it with `ex::then`). Completions: `set_value()` on the
interface thread; `set_stopped()` when the receiver's stop token fires before the operation started, or when the window closes with it
pending (nothing runs after closure); `set_error(UIExecutorUnavailable)` when no loop is attached (before `show()`, after closure,
frontends without a loop). An operation that started is never interrupted, and `schedule()` always queues, even from the interface thread.

| Frontend | Wake-up |
| --- | --- |
| WKWebView | block on the main queue |
| WebView2 | window message `WM_APP + 0x4C3` |
| WebKitGTK | `g_idle_add_full` on the default context |
| CEF | `CefPostTask(TID_UI, ...)` |
| `BrowserWithUILoopFrontend` | message-only window (Windows), run loop source (macOS), GLib eventfd watch (Linux, GLib 2.36+) |

The plain `DefaultBrowserFrontend` runs no loop and has no executor. `BrowserWithUILoopFrontend` launches the page in the system
browser and runs the minimal loop on the calling thread until `BrowserWithUILoopFrontend::requestStop()` (any thread); the server
then keeps running, as with the plain browser. On macOS it sets `NSApplication` to the Accessory policy (no Dock icon) only when
it is still Regular. A frontend author implements it with `UIExecutorHost`: `attach(wake)` on the interface thread, `drain()` when woken,
`close()` when the loop ends (`uiExecutorHostOf<Frontend>()` gives the process-wide host).

## Native window

The native dialogs of ADR-020 need the window that parents them. `app.nativeWindow()` returns a `frontend::NativeWindow` handle, whose `get()` gives a
`std::expected<NativeWindowHandle, NativeWindowError>`; `ui.nativeWindow()` is the window of one connection and returns that
`std::expected` directly, with no `get()`: `app.nativeWindow().get()` and `ui.nativeWindow()` are the two forms.
The handle carries `kind` (`win32`: `HWND`, `cocoa`: `NSWindow*`, `gtk`: `GtkWindow*`, `cef`: `CefBrowser*`), the `pointer`, and `portalParent`.

| Error | Meaning |
| --- | --- |
| `unsupported` | the frontend has no native window (system browser, test double) |
| `notEmbedded` | `ui.nativeWindow()` only: the connection is not the view of the frontend's window (remote client, system browser, loopback peer) |
| `notOpen` | the window is not created yet |
| `closed` | the loop ended; the window is gone |
| `wrongThread` | not called on the interface thread: toolkit objects belong to it |

Call it inside an operation scheduled with `app.uiExecutor()` and do not keep the pointer. The window stays published until the loop ends,
including after the user closed it, so check the object with the toolkit when that matters (`IsWindow`, `-[NSWindow isVisible]`).
The connection's window is the frontend's primary window, reached through the association of ADR-020 rule 3 (`ui.isEmbeddedView()`). For a secondary connection, `ui.nativeWindow()` also identifies the primary window; per-secondary-window native handles are not implemented. The
system browser never has one. `portalParent` is the `parent_window` of the desktop portals: under WebKitGTK `x11:<hex XID>` when the
window is on X11, `wayland:<handle>` once `gdk_wayland_toplevel_export_handle` succeeds (either is tried every 100 ms for 5 s after the window is
presented, until the surface exists and can be exported; empty until then); it is empty on Windows and macOS. A frontend author calls `nativeWindowHostOf<Frontend>().publish(...)` on the interface
thread after the window exists and `retract()` before it is destroyed. `publish()` returns the generation of the publication, and an
answer that completes later (the Wayland export) goes through `setPortalParent(text, generation)`, which drops it when its window was
withdrawn or replaced by a newer one.

Manual check of a parented dialog (to run on each platform with the first native backend): open a native dialog parented to
`ui.nativeWindow()` from an `app.uiExecutor()` operation; it must open over the application's window, stay on top of it, block it as
the platform does and return focus to it. No native dialog exists before the ADR-020 native backend; until then the manual program
`native_integration_manual` (`test/web/NativeIntegrationManual.cpp`) opens one itself. Run on Windows with WebView2 and with the
system browser's loop, and on Linux with the system browser's loop and WebKitGTK (X11 and Wayland); the `[look]` points of the dialog
(over the window, on top, blocking, focus returned) were confirmed by eye on Wayland and remain for a person to confirm on each other desktop. See the
[platform validation of #450](validation/native-integration-450.md).

## Native window with browser fallback

Without a preprocessor test, `webfront::embeddedFrontendAvailable` (`inline constexpr bool`, true when a native engine or CEF is
compiled in) and `webfront::EmbeddedWebFront` (always defined; the native web view when compiled in, otherwise CEF) tell an application what the build holds.
Without any engine, constructing `EmbeddedWebFront` throws `std::runtime_error`, so that case falls back with an ordinary `try`/`catch`.

What the constructor reports at run time depends on the engine, because each runs its own initialization at a different moment:

| Engine | Unusable engine or display is reported by |
| --- | --- |
| no engine compiled in | the constructor (`std::runtime_error`) |
| WebKitGTK, WKWebView | the constructor (`initialize()`: no display, missing runtime) |
| WebView2 | the constructor (`initialize()`: missing Evergreen runtime); an engine that fails to start is reported by `show()` |
| CEF | `show()`: `CefInitialize` runs in `open()` |

The constructor also builds the HTTP server, so a `catch` around it receives a bind or configuration error as well as a frontend
failure. The fallback then constructs a second server with the same configuration, which fails again with the same error
and propagates: nothing is hidden, but the attempt is repeated. Keep the `try` to the construction and serving outside it, so
an error of the application is never taken for a frontend failure:

```cpp
template <bool Embedded>
int run(const webfront::WebFrontConfig& config) {
    if constexpr (Embedded) {
        std::optional<webfront::EmbeddedWebFront> window;
        try {
            window.emplace(config);
        } catch (const std::exception&) { /* no usable engine: fall back to the browser */ }
        if (window)
            return serve(*window);
    }
    webfront::WebFront web{config};
    return serve(web);
}

int main() {
    return run<webfront::embeddedFrontendAvailable>(webfront::WebFrontConfig{});
}
```

This does not cover CEF failures, nor a WebView2 runtime that is installed but does not start: they surface from `show()` inside
`serve`. An application that wants a fallback for them
catches around its own `show()` call and then serves with `WebFront`; it decides which errors count as a frontend failure.
For the native engines, `frontend::NativeOrBrowserFrontend` below is the more precise tool: it intercepts only the failure
of the frontend's `initialize()`, which runs before the server is built, so no second server is constructed.

The selection is a function template on a `bool` because the condition of an `if constexpr` outside a template does not
depend on a template parameter, so its discarded branch would still be checked. Here the branch that names `EmbeddedWebFront`
is not instantiated when the argument is `false`, so a `serve` that does not accept that type compiles without an engine.

`frontend::nativeWebViewAvailable` is `true` when this platform's native engine is compiled in. It says
nothing about the session. `frontend::NativeOrBrowserFrontend` decides at run time: its `initialize()`
tries the native engine and, if that throws (engine not compiled in, no `DISPLAY`/`WAYLAND_DISPLAY`,
missing runtime), it initializes the browser frontend and uses the system browser for the whole process and prints the reason once to
`std::cerr`. Only `initialize()` triggers the fallback: if the native `open()` throws, the exception
propagates as for any frontend. `fallbackReason()` returns that reason and `usesNativeWindow()` tells which path was taken
once the application is constructed.

```cpp
using App = webfront::WebFrontWithFrontend<webfront::frontend::NativeOrBrowserFrontend>;
```

A native window stops the server when it closes; the browser path leaves it running until Enter, as
`DefaultBrowserFrontend` does. Because `action` is `constexpr`, the frontend reports this through the
optional `closeServerAfterOpen()` hook, which `show()` consults after `open()` returns.
`NativeOrBrowserFrontendFor<Native, Browser>` composes any two frontends the same way.

### One application type, with or without its window

The function template above instantiates the whole application twice, once per type: its functions, services and routes are
compiled for both, which [costs time and memory](BUILD_TIME_STUDY.md#one-application-type-instead-of-two-1359). With
`WebFrontConfig::deferFrontend`, the constructor leaves the engine alone, and an application that has a window can serve
without it:

```cpp
int main() {
    webfront::EmbeddedWebFront app{webfront::WebFrontConfig{.deferFrontend = true}};
    setUp(app);  // functions, services, routes: compiled for one type
    try {
        app.initializeFrontend();
    } catch (const std::exception& error) {  // no engine in this build, no display
        std::cerr << error.what() << "\nOpen http://127.0.0.1:" << app.port() << "/ in a browser\n";
        app.run();  // serves until app.stop()
        return 0;
    }
    app.show();
}
```

- An application that calls `run()` alone never touches the engine: a server started without `DISPLAY` nor `WAYLAND_DISPLAY`
  needs no other type.
- `show()` and `start()` initialize the frontend first. If that throws, the server has not started, so `run()` can still
  serve on the same object. Calling `initializeFrontend()` apart tells this failure from one of the application.
- **WebKitGTK** tries the display once per process, as GTK does: after a failure, only a new process can open the window.
- **CEF** finds its missing display, and **WebView2** a runtime that does not start, when the window opens (the table above):
  `show()` throws after it started the server, and stops it for good. Destroy that application, construct another of the same
  type and call `run()` on it. A WebView2 runtime that is not installed is found before, like a missing display.
- CEF is initialized by the constructor all the same, because its child processes are the program started again; that opens no
  display.
- Nothing opens the page in this fallback. `NativeOrBrowserFrontend`, also a single type, opens the system browser itself;
  with `deferFrontend` it decides at `show()`, and `run()` alone serves with neither. With `HeadlessFrontend` as its second
  frontend (below), `show()` serves without a window and nothing is caught.

### Serving without a screen

`frontend::HeadlessFrontend` (`<webfront/frontend/Headless.hpp>`) opens nothing, for a device without a screen, a service or a
kiosk whose browser is started apart. `show()` prints the address of the page on `std::cerr` and serves until `requestClose()`,
from any thread; `start()` prints it and returns. It waits for no key, unlike the system browser. One application then takes a
window where one can open, and serves everywhere else:

```cpp
#include <webfront/frontend/Headless.hpp>
#include <webfront/WebFront.hpp>

using Frontend = webfront::frontend::NativeOrBrowserFrontendFor<webfront::frontend::NativeWebViewFrontend,
                                                                webfront::frontend::HeadlessFrontend>;

int main() {
    webfront::WebFrontWithFrontend<Frontend> app;
    app.show();  // without a display: "WebFront: serving http://127.0.0.1:9002/index.html"
}
```

- It serves this machine only, as every application does by default. To be reached from another machine, an application
  [declares its exposure](NETWORK_EXPOSURE.md): its public origins are then the addresses printed, and it may ask each
  browser to be [paired](NETWORK_EXPOSURE.md#pairing-the-browsers).
- A kiosk starts its browser on that address once the line is printed, for example `cog http://127.0.0.1:9002/` or
  `chromium --kiosk http://127.0.0.1:9002/`; such a browser has no [view association](#view-association). These two commands
  are not part of WebFront's tests.
- `Ctrl+C` and `SIGTERM` end the process at once, as usual; an application that has something to finish calls `requestClose()`
  from its own handling of them.
- An application that mounts its own view, such as a [scene window](NATIVE_RENDERING.md), takes `ServerOnlyFrontend`, which
  prints nothing and does not wait.

## Direct engine access

Every frontend currently loads its page over HTTP and exchanges bridge messages over a WebSocket. [ADR-017](adr/ADR-017-acces-direct-aux-frontends.md)
(proposed) describes how an adapter may add its engine's native resource scheme and message channel without replacing that
path.

The bridge side of it exists, and the direct view of WebKitGTK uses it. A `WebLink` only knows `weblink::Transport`; the WebSocket of
the embedded server is one implementation, `weblink::ChannelTransport` another. An adapter that carries the bridge over
its engine's message channel:

1. calls `app.makeChannelTransport(send, stopped)`: `send(message, done)` receives each message for the page on the server
   context, one at a time, and calls `done` once the view took it, from any thread;
2. gives every message of the page to the transport's `receive()` and tells it `closed()` when the page or the view goes
   away, from its toolkit's thread: both are handed to the server context before anything is decoded, so no callback of
   the application runs on the interface thread;
3. calls `app.attachTransport(transport)`, after checking what a WebSocket upgrade checks on the HTML path: that the
   channel belongs to the main frame of a document of the application's origin;
4. defines `__webfrontChannel` at the start of the document, before any script of the page. `WebFront.js` takes it,
   removes it from the window and calls its `connect(address)`, which returns the part of a WebSocket the bridge uses:
   `send(buffer)`, `close()`, `readyState` and the `onopen`, `onmessage`, `onclose` and `onerror` handlers.

Handshake, `webFront.ready`, calls, cancellation and disconnection are those of a WebSocket (`ChannelTransportTests.cpp`,
the "Bridge over a channel" specs). A page attached this way is outside every [space](SPACES.md), and the HTTP server
still serves the resources.

### Direct view

`WebFrontConfig::directView` makes the view of a frontend load its pages from the origin `webfront://app`, through the
engine's own resource scheme, instead of HTTP. Only a frontend that declares `static constexpr bool directViews = true`
can (`frontend::supportsDirectViews`): `WebKitGTKFrontend` so far; `show()` throws `std::logic_error` with another one. Not
available on Windows.

```cpp
webfront::WebFrontWithFrontend<webfront::frontend::WebKitGTKFrontend> app{
    webfront::WebFrontConfig{.directView = true, .listen = false}};
app.show();  // webfront://app/index.html; no socket listens, app.port() is empty
```

- The adapter serves nothing itself. It gives each request of the scheme to the application's server over a connection
  made inside the process, a socket pair that has no address (`http::Server::openInternalConnection`,
  `http/InternalExchange.hpp`, `frontend/DirectResources.hpp`). The pipeline is the one a browser reaches: routes, file
  providers in their order, ranges, the decoded content of a compressed asset, the headers of the content policy.
- `listen = false` binds no socket: the application has no port and no address. Leave it `true` to keep serving browsers
  beside the direct view. The system browser and the developer environment need a listener.
- The scheme is registered as a secure context and follows CORS. The [content policy](CONTENT_POLICY.md) reads its URLs as
  the application's own for that view only.
- The bridge of a direct view goes through the view's own channel, not a WebSocket: `WebFront.js` takes the channel the
  adapter defined before the page's scripts. With `listen = false` the page and its bridge use no socket at all. Each
  `WebFrontBridge` of the page is a connection of its own; a document that replaces another closes the former one's.
  `ui.isEmbeddedView()` holds as for any embedded view.
- **It is not faster.** Measured on WebKitGTK 2.52.6, the bridge over the channel equals the WebSocket for a small
  isolated call and is slower everywhere else (1.9 times at 32 KiB, 2.7 times at 1 MiB, 4 to 6 times with many calls in
  flight): the engine's messages carry strings, not bytes, and the page takes one message per connection at a time. Choose a direct view for an application that must not listen, not for speed
  ([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md) has the figures).
- The channel is given to the main document of the direct origin only: a framed page has no bridge in a direct view, and
  a page connected this way belongs to no [space](SPACES.md). The developer environment, whose pages are framed, needs
  the HTML path.
- The engine keeps no cookie for this origin (checked on WebKitGTK 2.52.6), so the reads bound to a browser
  (`addReadRoute`, `webFront.bound`) are refused: `webFront.bound` rejects. Send such a result through the bridge, or use the HTML path.
- WebKitGTK plays no media from this origin: `<audio>` and `<video>` report an unsupported source. Read the file with
  `fetch()` and give the element a `blob:` URL; it is then whole in memory.
- An answer is read whole before the engine gets it: a large or endless body is not streamed.

A new adapter registers the scheme of `detail::directScheme` when `ViewLaunch::direct` is set, reads each request on its
interface thread, asks `DirectResources`, and finishes the request with the answer it is given back on that thread.
`WebKitGTKDirectView` loads a page, a module, a range, a missing file and a route this way in a real window, and its
`bridge` mode carries calls in both directions, a typed array and a second bridge with no socket anywhere.
`WebKitGTKDirectView-jasmine` runs the shared Jasmine specs in the main document of a direct view
(`test/web/suite/direct/`, whose `skipped.mjs` names the specs that cannot run there and why). An adapter
whose engine exchanges strings carries the bridge with `frontend/DirectBridge.hpp`: it gives the handler's name to the
main document only (`DirectBridge::channelScript`), passes each posted string to `posted()` and tells `documentGone()`
and `close()`. `webkitgtk_direct_view measure-direct` and `measure-html` are the manual measure of both carriers.

Transport benchmarks are **manual measurement tools**, excluded from the default build,
CTest and every CI workflow. The targets are `webkitgtk_transport_benchmark`,
`webview2_transport_benchmark`, `wkwebview_transport_benchmark` and `cef_transport_benchmark` (Linux) for their respective engines.
Build one explicitly, then launch its executable (the macOS executable is inside its `.app` bundle).

For comparable Linux timings, use Release without coverage:

```bash
cmake -S . -B build-performance -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_TESTING=ON \
  -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_WEBTEST_FRONTEND=WebKitGTK
cmake --build build-performance --target webkitgtk_transport_benchmark --parallel 2
cd test/web
xvfb-run -a ../../build-performance/test/web/webkitgtk_transport_benchmark /tmp/webkitgtk-transport-benchmark.json
```

The former `performance-linux` CI job and timed transport CTest cases have been removed (#283).
The shared page still uses the same sizes, call counts, warm-up, five samples and concurrent
calls when launched manually. `WebKitGTKTransportContracts` and `WebView2TransportContracts`
exercise native string replies, C++ evaluation, wrong echoes and evaluation exceptions with
at most two calls per size; WebView2 also checks shared-buffer calls in both directions.
They use a separate page without timing batches or performance reports.
`WKWebViewTransportContracts` runs a separate contracts-only
executable in CTest; it does not execute measurement batches.

Each prints a table, writes `webkitgtk-transport-benchmark.json`, `webview2-transport-benchmark.json` or
`wkwebview-transport-benchmark.json` in the build directory
of `test/web`, and fails only on a wrong echo. WebView2 also measures a shared buffer, which is the only WebView2 direct path
that beats the HTML bridge at every size; its string messages do not. The ADR gives the figures and the recommended default
per platform. WKWebView measures `evaluateJavaScript`, `callAsyncJavaScript` and a base64 byte envelope; its public API
documents Foundation values rather than a shared binary buffer. `WKWebViewTransportContracts` checks replies, errors,
Promises, incorrect echoes, base64 bytes and subframe rejection separately from timings. These test-only native channels
do not change the production HTTP/WebSocket transport.

### iOS and iPadOS

`UIKitWKWebViewFrontend` is the direct view of WKWebView under UIKit: it needs `WebFrontConfig::directView`, returns from `show()` once its
view is attached (the system owns the main loop) and holds no secondary window. Its lifecycle cases (lost web process, pending call, background and foreground) run on the simulator with `test/mobile/RunUIKitLifecycle.sh`; the shared `FrontendLifecycle` cases need a desktop window and a socket, and `RunUIKitDirectView.sh` is their socket-free counterpart. [docs/IOS.md](IOS.md) describes it and lists what is supported (script dialogs, external links, back gestures, the window service refused with `window.notOpen`) and what is not (downloads, secondary windows, menus).

`AndroidWebViewFrontend` is the direct view of the system WebView in an `Activity`: it needs `WebFrontConfig::directView`, returns from `show()` once the page is loading (the system owns the main loop) and holds no secondary window. Its resources come from `shouldInterceptRequest` on `https://appassets.androidplatform.net` and its bridge from one message port given to the main frame of that origin; the page of a view is `AndroidSession.hpp`, with no JNI and tested over a double of the Java host, and JNI is in `AndroidJni.hpp` only. `RunAndroidDirectView.sh` runs a real application on the emulator, the socket-free counterpart of the shared lifecycle cases, and `RunAndroidLifecycle.sh` its lifecycle cases (a render process that ends, a pending call, background, memory trim and foreground, a rotation that recreates the activity, a process that dies and a restored task), and `RunAndroidBehaviours.sh` its web behaviours (dialogs, back, file chooser, download, refused permissions, keyboard, `beforeunload`). [docs/ANDROID.md](ANDROID.md) describes it, builds Hello World from a clean machine (`examples/android/`, `RunAndroidExamples.sh`) and lists its limits (messages as ArrayBuffers where the WebView carries them and strings elsewhere, no request body; dialogs, the file chooser, downloads of the application's resources, the way back and the system bars are handled, the window service is absent).

## Build options

Enabling an engine makes its adapter available; select it explicitly in your application.
`webfront::NativeApp` chooses the native engine for the current platform.

The options default to `OFF`. Configuration first probes the native engine of the platform (registered with `NATIVE`: WebKitGTK through
`pkg-config webkitgtk-6.0`, WKWebView on Clang with macOS 13.3+, WebView2 with an MSVC-compatible compiler) and sets `ON` or `OFF` in a normal variable, so `cmake ..` is enough to build the Life
example with a native window. Automatic values do not create engine cache entries and are probed again at the next configuration.
An explicit normal or cached option is never replaced, even if it equals the last detected value. Remove the cache entry with
`-UWEBFRONT_EMBED_WKWEBVIEW` (or the corresponding platform option) to resume automatic detection.
A missing engine only prints a status; the Life examples then use the default browser and CMake explains what to install.
Platforms without a registered native engine use the default browser as well. `-DWEBFRONT_AUTODETECT_NATIVE=OFF`
turns the detection off. CEF is never detected. When cross-compiling, WebKitGTK is detected only if pkg-config
searches the target's packages, and no desktop engine is probed or can be enabled for Android or iOS, where
`NativeWebViewFrontend` and `DefaultBrowserFrontend` throw a diagnostic naming the platform
([cross-compiling](CROSS_COMPILING.md)).
`WEBFRONT_ENABLE_TESTING` and `WEBFRONT_ENABLE_FUZZING` disable the detection. A parent project's own `ENABLE_TESTING` or
`ENABLE_FUZZING` changes neither the detection nor WebFront's tests: only the prefixed options do.

Consumers can call `webfront_use_native_window(target)` after linking `WebFront::WebFront`.
It applies the native engine's setup and defines `WEBFRONT_NATIVE_WINDOW` on that target when
enabled. Application code uses that definition to select `NativeWebViewFrontend` or the
default browser, as shown in the [README](../README.md#use-webfront-in-your-project).
The registry and configured options are shared across directories: the lower-level
`webfront_native_frontend_option(out)` and `webfront_setup_frontends_for_target(target)`
also work from a parent or sibling directory. The latter sets up every enabled engine;
the native helper never selects CEF.

| Option | Default | Description |
| --- | --- | --- |
| `WEBFRONT_EMBED_WEBVIEW2` | OFF | Download the pinned WebView2 SDK and link its static loader (Windows only) |
| `WEBFRONT_EMBED_WKWEBVIEW` | OFF | Link the system Cocoa and WebKit frameworks for WKWebViewFrontend (macOS 13.3+ only) |
| `WEBFRONT_EMBED_WEBKITGTK` | OFF | Enable the system WebKitGTK 6.0 embedded frontend (Linux only) |
| `WEBFRONT_EMBED_CEF` | OFF | Last resort, after the native window of the system: download several hundred megabytes of Chromium and link CEF so CEFFrontend is available (Windows, Linux x86_64 and aarch64, and macOS only). Other platforms fail at configure time |

`WEBFRONT_EMBED_CEF=ON` prints a warning before the download: its size, and the engine of the system, found or to install.
`-DWEBFRONT_CEF_REASON="..."` states why the build needs CEF and replaces the warning; the tests of WebFront use it.

## Writing a native frontend

WebKitGTK, WKWebView, WebView2 and CEF share their toolkit-independent logic in `include/webfront/frontend/`; a new native frontend declares only the calls of its toolkit. The shared parts are tested on Linux with fake windows (`test/unit/WindowRegistryTests.cpp`).

- `EmbeddedFrontend.hpp`: `EmbeddedFrontend<Derived>` gives `uiExecutor()`, `nativeWindow()`, `requestClose()`, `initialize()`, `openSecondaryWindow()`, `closeSecondaryWindow()` and every overload of `open()`. The frontend declares `Host` (the tag of its executor and window hosts), `Options` (`ViewOptions`, which every native frontend takes: `startupTimeout`, `userDataFolder` (WebView2), `contentPolicy`, `window`, `visible`, `launch` and the test injections `chooseFiles`, `downloadDirectory`, `downloadFinished`, `answerScriptDialog`; a frontend ignores what its toolkit has no use for, and `WKWebViewOptions` and `WebView2Options` are aliases of it), `compiled`, `name` and `enable` (the message of a build without the engine), `secondaryWindows`, and the toolkit calls `openNative`, `closeNative`, `openSecondaryNative`, `closeSecondaryNative` (on the interface thread) and optionally `initializeNative`, `defaultOptions` and `waitsForFirstWindow`. Members that name the engine are instantiated only when `compiled` holds, so no `#if` surrounds them. A frontend without `initializeNative` throws from `initialize()` when it is not compiled; WebView2 declares an empty one, because its COM apartment belongs to each `open()`, and fails there.
- `WindowRegistry.hpp`: `WindowRegistry<Session, Hooks>` is the table of the secondary windows (open, bring to the front, close, retire a window that closed, reap it outside its own callback, clear when the first window ends) and `InterfaceSession<Registry>` is what an `open()` holds while its loop runs (attach, publish, then on every exit, also by exception: clear the secondary windows, withdraw the window, close the host). The hooks are `scheduleReap`, `cancelReap`, `present`, `close` and the `name` of the messages: an idle callback in WebKitGTK, a queued block in WKWebView, a message to the first window in WebView2.
- `StartupTrace.hpp`: `StartupTrace` (`WEBFRONT_STARTUP_TRACE=1`, with the one platform function that tells the age of the process; a secondary window's lines name its page, `WebFront startup (page): ...`, #716) and `Presentation` (the window shows nearly transparent and becomes opaque once, at the page's first frame or after `Presentation::maximumDelayMs`; the frontend sets the opacity and runs the timer).

The startup delay (`startupTimeout`) is an option of WKWebView, WebView2 and WebKitGTK (30 s by default, the same message when it expires); CEF has none. WKWebView and WebKitGTK start the secondary windows with the first window's delay and test injections, as WebView2 does.
