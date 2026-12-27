# WebKitGTK on Linux

WebKitGTKFrontend is an optional GTK 4 embedded window using the distribution's
WebKitGTK 6.0 runtime. It never changes the system-browser default.
For NVIDIA Jetson Orin, see the [Jetson qualification guide](JETSON.md), including
the separate real-display Canvas/WebGL probe; Xvfb software rendering does not
qualify the Tegra GPU.

```cpp
#include <webfront/WebFront.hpp>
using App = webfront::WebFrontWithFrontend<webfront::frontend::WebKitGTKFrontend>;
int main() {
    App app;
    app.show();
}
```

Install development packages before configuring:

| Distribution | Packages |
| --- | --- |
| Ubuntu 24.04 / 26.04, Debian with WebKitGTK 6.0 | `sudo apt install libwebkitgtk-6.0-dev pkg-config xvfb` |
| Fedora | `sudo dnf install webkitgtk6.0-devel pkgconf-pkg-config xorg-x11-server-Xvfb` |
| Arch Linux | `sudo pacman -S webkitgtk-6.0 pkgconf xorg-server-xvfb` |

```bash
cmake -S . -B build-webkitgtk -DCMAKE_BUILD_TYPE=Release \
  -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_ENABLE_TESTING=ON \
  -DWEBFRONT_WEBTEST_FRONTEND=WebKitGTK
cmake --build build-webkitgtk --parallel 2
ctest --test-dir build-webkitgtk -L web-integration --output-on-failure --no-tests=error
```

CMake discovers `webkitgtk-6.0` with pkg-config and exposes `PkgConfig::WebKitGTK`.
The development package is required only for this configure-time detection. The
adapter neither includes its SDK headers nor links the imported target; a deployed
executable needs only the WebKitGTK 6.0 runtime and its runtime dependencies, not
the development package or pkg-config.
GTK 3 / WebKitGTK 4.1 and the obsolete libsoup 2 / WebKitGTK 4.0 API are not supported.
The header-only adapter loads `libwebkitgtk-6.0.so.4` locally with `dlopen`; no GTK,
GLib or X11 headers or macros propagate through `WebFront.hpp`. Disabled builds
need neither pkg-config nor WebKitGTK. A missing runtime reports an exception.
Embedded Jasmine, React and Babel assets use gzip because WebKitGTK does not
advertise Brotli over local plain HTTP.
The module remains loaded for process-global GTK type registrations; each opening
releases its window, web view, network session, handlers and main loop.

Construct the application and call `show()` on the **process main thread**. Both
initialization and opening reject worker threads before touching GTK. `show()` runs
the GTK loop while WebFront serves requests on its own thread. Closing the native
window or calling `window.close()` returns even if no bridge connected. Unreachable
initial navigation and HTTP errors throw; initial navigation has a 30-second bound
until document commit, independent of bridge readiness and slow page subresources.
Do not nest or overlap GTK sessions, or combine this loop with another toolkit's
active main loop. CEF may be enabled in the same binary, but its window loop and
GTK's must be used separately on the main thread.

A working X11 (`DISPLAY`) or Wayland (`WAYLAND_DISPLAY`) desktop is required. Failed
`gtk_init_check()` throws an error suggesting the display variables and Xvfb.
On WSLg, preserve its supplied display variables and runtime directory. Native
Wayland and WSLg require manual verification on those desktops; automated coverage
uses X11/Xvfb. No WSL-specific library environment changes are applied. A run by hand
on WSLg is in [native rendering on Linux](NATIVE_RENDERING_LINUX.md#under-wsl-2).

### Snap-hosted editor terminals

A terminal inherited from a Snap-packaged editor exposes Snap library and GTK
module paths. This is a normal way to start an application, so WebFront repairs it.
The cause is isolated: `GIO_MODULE_DIR` alone is enough. With VSCodium the Snap's
GIO modules (`libgiognutls.so`, `libgiolibproxy.so`) carry an RPATH to
`/snap/core20/current/lib`; the system `WebKitNetworkProcess` loads them and then
Snap's `libpthread.so.0`, which fails with a `GLIBC_PRIVATE` symbol error
(`undefined symbol: __libc_pthread_init`). Any GIO program does the same, not only
WebFront.

VS Code and VSCodium overwrite a set of variables in their terminals and keep each
original value in `<NAME>_VSCODE_SNAP_ORIG`. That mark is the evidence WebFront
relies on: when `LD_LIBRARY_PATH`, `LD_PRELOAD`, `GIO_MODULE_DIR`, `GTK_PATH`,
`GTK_EXE_PREFIX`, `GTK_IM_MODULE_FILE`, `GDK_PIXBUF_MODULE_FILE`,
`GDK_PIXBUF_MODULEDIR`, `GSETTINGS_SCHEMA_DIR`, `LOCPATH`, `XDG_DATA_DIRS` or
`XDG_CONFIG_DIRS` has such a mark and a value that differs from
it, outside a verified Snap confinement, the frontend repairs the variable before the
toolkit starts and prints the names it changed on `stderr`. It does not use the
WebFront logger, which is silent until the application enables a level and registers
a sink.

- The saved original is the starting point (an empty one means the variable is unset,
  for a list too).
- From it, the Snap entries are removed from a list, or a single Snap path is unset.
  A Snap path inside the saved original is dropped too, and the saved original is
  rewritten to the repaired value, so nothing is repaired twice.
- Removing Snap entries keeps the others unchanged, empty entries included. A lone
  empty entry left in `LD_LIBRARY_PATH`, where it names the current directory, becomes
  `.`; in any other list, `LD_PRELOAD` included, nothing left means the variable is unset.

A Snap path alone is not repaired. An application may configure one on purpose, for
example `XDG_DATA_DIRS=/opt/share:/snap/pkg/current/share`, and a `/snap/` or
`/var/lib/snapd/snap/` value without the editor's mark is left unchanged, as is a
value equal to its saved original. The frontend names those variables, for the case where
WebKit then fails, whether or not it repaired others: on `stderr` when it also
repaired or skipped a repair (one unmarked `GIO_MODULE_DIR` can break WebKit alone),
otherwise as a `warn` that stays silent unless the application enables logging. The price of the mark is that a value you set yourself in an editor terminal,
such as `export XDG_DATA_DIRS=$XDG_DATA_DIRS:/foo`, is replaced by the saved original.
Snap-packaged editors other than VS Code and VSCodium are not covered unless they
use the same mark. Nothing changes inside a verified Snap confinement.

This revises an earlier position: WebFront used to leave these variables alone,
because the host application and its other threads may depend on them. It now changes
the application's own environment, with `setenv`/`unsetenv`, which is not safe
against a concurrent `getenv` in another thread. The change is therefore made only
when it cannot race: in the frontend's first initialization of the process (the
second one, when `show()` opens the page, never changes the environment), on the main
thread, before the toolkit starts, and only if `/proc/self/task` proves a single
thread. If the application already runs other threads, or if `/proc/self/task` cannot
be read so that the count is unknown, nothing is changed and `stderr` says which of the
two applies and names the variables that would break WebKit and the two ways out: construct
the frontend before starting threads, or start the application with those variables
cleaned.

`LD_LIBRARY_PATH` and `LD_PRELOAD` have a limit that no repair can lift: the dynamic
loader read them when the process started, so changing them in the running process
does not unload what `LD_PRELOAD` already loaded and does not change the search paths
the process uses for its own later `dlopen`. They only reach the processes started
afterwards, such as WebKit's. If the host process itself loads a Snap library through
them, start it from a cleaned environment; the message printed on `stderr` says so
when one of the two was repaired.

The repair applies to the processes WebKit launches, which inherit the environment at
that moment, so restoring a value after `show()` or `start()` is too late for them.
To keep the inherited environment, start the application with
`WEBFRONT_KEEP_SNAP_ENVIRONMENT=1`: nothing is repaired or printed, and the failure
above comes back unless the launcher fixed the variables itself. Other variables are
not yet covered; report a failure with its variable.

Persistent data lives in `$XDG_DATA_HOME/webfront/<executable>-<path-hash>` and caches
in `$XDG_CACHE_HOME/webfront/<executable>-<path-hash>`. Absolute XDG paths are honored;
otherwise absolute `$HOME/.local/share` and `$HOME/.cache` are used. The stable hash
of `/proc/self/exe` separates equally named executables in different directories.
The per-executable data and cache directories are restricted to mode `0700`,
including existing profiles, independently of the process umask.
Directory creation errors propagate instead of silently using a shared temporary
profile. Instances within a process and concurrent processes launched from the
same executable path share these persistent directories; there is no per-instance
profile isolation or per-application profile option. To isolate separate processes,
launch each with different absolute XDG roots. CTest explicitly appends private
data/cache paths inside its build tree to every WebKitGTK test environment. These
variables are process-wide, so the programs the application under test starts (a
terminal's shell, a client installing itself under `$XDG_DATA_HOME`) inherit the
throwaway profile too. The roots of the environment that launches the tests are
exported as `WEBFRONT_TEST_REAL_XDG_DATA_HOME` and `WEBFRONT_TEST_REAL_XDG_CACHE_HOME`,
absent when the variable was unset or empty. `cmake/CaptureRealXdg.cmake` records
them: `ctest` includes it when it starts, for the tests that WebFront's own helpers
register, and every script that replaces the roots includes it first (the
`webfront_add_jasmine_test` runner of consuming projects, `RunWfDriver.cmake`,
`RunStartupTime.cmake`). The capture is made when the tests run, not when the build
is configured, so a build configured elsewhere (another account, a container) still
sees the roots of the run. The first capture wins: it sets `WEBFRONT_TEST_XDG_CAPTURED`,
which the tests and every program they start inherit along with the two roots, so a
script or a `ctest` started inside a test keeps the values captured at launch instead
of the throwaway ones. A shell opened by the application under test inherits these
variables too; unset `WEBFRONT_TEST_XDG_CAPTURED` there to capture again. An
application can give the roots back to its children: restore `XDG_DATA_HOME` and
`XDG_CACHE_HOME` from them, or remove the variable when its real counterpart is absent.

The shared content policy blocks unmanaged popups, controls DevTools and context
menus, and checks main-document HTTP(S) responses before commit, including redirected
destinations. WebKitGTK's navigation-action API does not identify unnamed frames,
so origin checks happen at the response decision: a denied HTTP request may already
have reached its destination, while its document is never committed. HTTP(S)
iframes and subresources remain outside the top-level origin policy.
The navigation-action scheme filter applies to every frame: `data:`, `blob:` and
`file:` are rejected, including in iframes; `about:blank` and `about:srcdoc` are
allowed. Bridge origins are checked separately by the server. Popup forwarding
requires a real user gesture.

CTest runs Jasmine and all shared lifecycle cases under Xvfb, plus missing-display,
worker-thread, repeated-show, HTTP-error, pre-run failure and profile-permission
cases. Native-close schedules a GTK timeout, checks that the loop is running and
then closes the real window. Errors recorded before `run()` are also propagated. Software rendering
uses `GSK_RENDERER=cairo` and `LIBGL_ALWAYS_SOFTWARE=1`.

Adapter-specific CTest names use `WebKitGTKAdapter-<case>`; the
`WebKitGTKLifecycle-<case>` names identify the shared lifecycle suite. Toolkit-free
unit tests cover the policy decision table, null error diagnostics, preserving
the first failure when a timeout or callback reports a later error, and the
sandbox launcher check described below.

## Startup and first display

The window is mapped at once, but almost transparent, and becomes opaque when the page reports its first frame (two
animation frames after `DOMContentLoaded`). If no frame is reported, a one-second timer shows it anyway, even when the
server has sent nothing yet, so a window may still appear empty (in the colour of `background`, if any) when the load is
slow; GLib can also run the timer late when other events keep the main loop busy. Without a compositing manager the
opacity is ignored and the window appears immediately, as before. The navigation timeout and its diagnostics are
unchanged. `WindowOptions::background` (`"#rgb"`, `"#rrggbb"` or `"#rrggbbaa"`) is the colour of the view under the page,
so a dark interface does not flash white once the window is shown; only WebKitGTK applies it so far.
`WebKitGTKStartupTime-cold` and `-warm` (label `startup`, in the standard tier) start the lifecycle program's `startup-time`
scenario with the trace enabled and fail when the page needs more than 10 s (cold: fresh `HOME` and `XDG_*` directories,
hence an empty GStreamer registry and font cache) or 5 s (warm: the same directories after a first start) to answer the host.
The time runs from the start of the program, and each case also requires the window's `window shown` milestone (the close waits 1.5 s for it) and applies the limit to it. The limits only catch a regression of seconds on a loaded runner; they do not qualify the 500 ms and 1 s targets.
`WEBFRONT_STARTUP_TRACE=1` prints the start's milestones on standard error, in milliseconds since the process was
executed: those of the application (frontend initialization, application constructed, first browser connected), those of
the view (session creation, view created, load started, navigation started and committed, load finished, first frame,
window shown) and those the page reports (navigation start, DOM content loaded, bridge ready, first contentful paint).
For the last ones the view injects a script into its pages, only while the trace is enabled, which defines
`window.webFront` once as `WebFront.js` assigns it. Only the first frame notification of the session is a milestone (a
late one is marked as such), a reload is not. [PERFORMANCE.md](PERFORMANCE.md) measures a start with them. A close request (`requestClose()`) made
before the window is shown still ends the session.

### Skipping GStreamer

WebKitGTK initializes GStreamer in the page's process shortly after a page loads, even if it never uses media, and scans
every plugin when the registry is cold (the first launch of a user, and after each update of the system's plugins): up to
1.7 s during which the WebSocket handshake and the frames of the page are blocked. Disabling the media settings of the
view does not prevent it, and WebFront cannot know in advance whether a page will use media. An application whose pages
never use `<audio>`, `<video>` or Web Audio therefore opts out with `WebFrontConfig::window.media = false`: WebKit's
processes are launched with an empty `GST_PLUGIN_SYSTEM_PATH_1_0` and `GST_PLUGIN_PATH_1_0` and a registry of the
application's profile (`no-media-registry.bin`, so that the user's own registry is never rewritten). The variables are set from the creation of the view (WebKit may
keep a spare web process from then) until the page reports that its load started (or the one-second delay expires), then
restored. WebKitGTK offers no per-process environment, so **the variables are process-wide during that window**, a few
hundred milliseconds at the start of the session: a thread that initializes GStreamer in the application during it
reads the empty plugin directory and keeps that configuration after the restoration, and a process the application
starts during it inherits the variables. An application that starts GStreamer or child processes from other threads
at startup must keep `media = true` or wait for its page before doing so. A web process launched later in the session
(a process swap) runs without the restriction: it initializes GStreamer as usual, only slower. **A page that does use media
after the opt-out terminates its web process** (WebKitGTK cannot create its media elements without the plugins, and the
session fails with "web process terminated"), which is why the default is `true`. Other frontends ignore the option.

### GPU buffers

WebKit's web process draws the page and hands each frame to the window. On some drivers WebKit does so through main
memory: `webkit://gpu` then says `Renderer: DMABuf (Supported buffers: Shared Memory)`, from which we infer a read back
and an upload per frame. `WebFrontConfig::window.hardwareBuffers = true` sets `WEBKIT_FORCE_DMABUF_RENDERER=1` while WebKit's
processes are launched, with the same process-wide window as above; a value the user already gave to that variable is
kept. It is off by default: WebKit's own choice protects drivers on which the window stays blank or the web process
ends. Only the first window's value is used; a secondary window's is ignored, and whether the web process of a
secondary window then uses GPU buffers was not checked. On a Jetson Orin Nano it [raises the rate of the host loop example](HOST_LOOP_EXAMPLE.md#why-the-window-trails-the-browser);
no other machine was tried. Other frontends ignore the option.

### Shared images

A large image sent over the bridge is slow to reach a WebKitGTK page: 2.7 MB took about 35 ms on a Jetson Orin Nano. An
application can hand such images to its own window through memory it shares with the web process
([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md)):

```cmake
webfront_add_shared_images(my_app)   # builds the extension beside my_app
```

```cpp
auto images = webfront::images::SharedImages::create(1920 * 1080 * 4);   // null on a system without this path
webfront::WebFrontWithFrontend<webfront::frontend::NativeWebViewFrontend> app{
    webfront::WebFrontConfig{.window = {.sharedImages = images}}};
// `reads` is what this browser's page answered: Boolean(window.webfrontSharedImages?.available()).
if (const auto sequence = images && reads ? images->write(bytes) : std::nullopt)
    ui.jsFunction("showShared")(*sequence);   // write the image, then say its number over the bridge
else
    ui.jsFunction("show")(bytes);             // every other case: the bytes themselves
```

```js
function showShared(sequence) {
    const bytes = window.webfrontSharedImages.read(sequence);   // a Uint8Array copy, or null
    if (bytes) show(bytes);
}
```

- `webfrontSharedImages` exists only in the main document of the application's origin in the first window.
  `available()` turns true shortly after the document starts. **The application keeps a path over the bridge**: another
  browser, a secondary window, another system, or a missing extension has no object. Let the page say whether it reads
  shared images before sending it a number.
- The memory holds three images: one can be read until two more were written. `read()` returns null for an image that is
  no longer there, never a mix of two. Write the next one after the page asked for it.
- The memory is anonymous and sealed: the web process cannot resize it nor write into it, and nothing remains in
  `/dev/shm`. A kernel older than 5.1 cannot forbid the writing: `create()` returns null there.
- The extension is built by `webfront_add_shared_images()` where the headers of the web process extension API are
  installed (`webkitgtk-web-process-extension-6.0`; Ubuntu: `libwebkitgtk-6.0-dev`). Install the
  `webfront-web-extensions` directory it fills beside the executable, or give its place to `create()`. Without it the
  window logs a warning and the page finds no object.
- With WebKit's sandbox the adapter makes that directory visible to the web process. The `webkitgtk-sandbox` CI job
  checks it on Ubuntu 26.04 with unprivileged user namespaces allowed: `WebKitGTKSharedImages-sandboxed` reads an image
  from a sandboxed web process. The test is skipped where the system refuses the sandbox, as the development board does.

The cost of the first layout depends on the fonts of the page: fontconfig walks every installed font for each family it
cannot find or that is a CSS generic such as `system-ui` or `ui-monospace`, for each weight and style. A page that
lists several absent families (`"Segoe UI"`, `Inter`, `"JetBrains Mono"`, `Menlo`) can spend hundreds of milliseconds
before its first paint on a machine with thousands of fonts (hundreds of milliseconds measured on Ubuntu 26.04 with
WebKitGTK 2.52 and 2 333 installed fonts, for the stacks of one application). Even a generic or an installed family is
looked up once per variant, so a short stack does not make the first family free: it avoids the lookups of every family
that follows it. Keep stacks to a generic (`sans-serif`, `monospace`) or to a family you know to be installed, with no
absent families after it; the embedded pages, the starter and the examples do.

When an application serves a document root (`NativeDebugFS`, the development path), the first time it serves a `.css`
file whose `font-family` declaration lists four or more families other than `serif`, `sans-serif`, `monospace`, `cursive`
and `fantasy`, it writes one hint per file on standard error. The check (`include/webfront/system/FontStacks.hpp`) only
counts families, because it cannot know which are installed: it ignores comments, `var()` and custom properties, reads
nothing over 1 MiB, checks a file again when its size or modification time changes (and not otherwise) and never fails a request. A production build serves embedded files and does not run it. `wf check`
does not report font stacks: its checks type-check TypeScript, and a new check would change the environment's published
archive.

### Construction of the application (measured)

Time spent before the view exists, in a distribution build of the Game of Life, on a Ryzen 9 3900X with WebKitGTK 6.0 in a
Wayland session (#858; one machine, see [PERFORMANCE](PERFORMANCE.md)):

| Step | Time |
| --- | ---: |
| `bwrap` probe of the sandbox (`sh` then `bwrap --unshare-all true`) | 12 ms |
| `dlopen` of `libwebkitgtk-6.0.so.4` and its libraries | 26 ms |
| `gtk_init_check` | 65 ms |
| of which waiting for the settings portal (`org.freedesktop.portal.Settings.ReadAll`) | 55 ms |
| the server: routes, bind and listen | under 10 ms |

- **The probe runs beside the two next steps**: it is started first and its result is required before `initialize()`
  returns, so before any view; a refused launcher refuses the start with the same diagnostic, and is reported before a
  missing display. No thread is added. This takes about 10 ms off the initialization (median of `frontend initialized` 99
  to 89 ms with empty caches, 104 to 90 ms with primed ones, 20 interleaved starts each on an idle machine); the later
  milestones moved less than their spread.
- **The settings portal is not WebFront's**: GTK asks it synchronously and the desktop's service takes that long to answer
  any caller. `GDK_DEBUG=no-portals` brings `gtk_init_check` to 6 ms, but also takes the portal's settings and file
  dialogs away: it is not set.
- **Listening before `Frontend::initialize()` would gain nothing**: the server takes a few milliseconds, answers no request
  before `show()` starts its thread, and the load is requested only when the view exists.
- Disabling Vulkan or choosing a renderer (`GDK_DISABLE=vulkan`, `GSK_RENDERER=gl`) made `gtk_init_check` slower there.

### Launch of the web process (measured)

From `load started` to the start of the page's navigation, `WebKitWebProcess` is launched (#859; same machine, WebKitGTK
2.52.6, Game of Life, medians with minima in parentheses, interleaved starts on an idle machine):

| Caches | Distribution (sandbox) | Development (no sandbox) | Starts |
| --- | ---: | ---: | ---: |
| primed | 174 ms (163) | 138 ms (114) | 30 each |
| empty | 588 ms (524) | 554 ms (475) | 20 each |

- **Order**: `WebKitNetworkProcess` is executed while the view is created. The web process comes only after the load is
  requested: `bwrap` and `xdg-dbus-proxy` for the session bus, then `bwrap` and `WebKitWebProcess`. No spare web process
  was seen at the creation of the context.
- **The sandbox costs about 35 ms.** WebFront adds one path to it, the directory of the shared images, only when
  `window.sharedImages` is used.
- **Most of the difference between empty and primed caches is not in this process**: it is the compilation of the shaders of the toolkit, in the
  application's process, which delays the navigation ([below](#first-launch-with-empty-caches)).
- **No public API of WebKitGTK 6.0 prewarms a web process**: only a load launches one. Requesting the load before the
  window is presented (30 starts primed, 20 empty) started the navigation about 20 ms earlier with primed caches (median
  375 to 362 ms; paired difference −20 ms, 95 % between −50 and −5), not the first paint (579 to 559 ms, within the
  spread), and nothing with empty caches: not kept.
- `WEBKIT_DISABLE_COMPOSITING_MODE=1` did not shorten it either (182 against 174 ms, 30 starts).

### First launch with empty caches

A user's first start is slower by about 400 ms than the next ones. One cache makes the difference (#861; Game of Life,
distribution build, Ryzen 9 3900X with a radeon GPU, Mesa 26.2, GTK 4.22, WebKitGTK 2.52.6, 12 interleaved starts per
case, medians of `page first contentful paint`, on an idle machine):

| Removed before each start | First paint |
| --- | ---: |
| nothing | 563 ms |
| Mesa's shader cache (`$XDG_CACHE_HOME/mesa_shader_cache`) | 976 ms |
| radv's built-in shaders (`radv_builtin_shaders`) | 576 ms |
| WebKit's cache of the application | 578 ms |
| the application's profile data | 584 ms |
| the whole cache directory | 1002 ms |

The shaders are those GTK compiles in the application's process to draw its window, which holds back the navigation of
the page. Choosing another renderer, with empty caches:

| `GSK_RENDERER` | `load started` to navigation | First paint | Memory (PSS, primed) |
| --- | ---: | ---: | ---: |
| unset (GTK's choice) | 584 ms | 979 ms | 230 MiB |
| `gl` | 625 ms | 986 ms | 243 MiB |
| `cairo` (no GPU) | 174 ms | 536 ms | 242 MiB |

- **WebFront sets nothing.** `cairo` removes the delay of the first start, which a user pays once per update of Mesa or of
  the driver, but costs 12 MiB at every start and composes every frame of the window on the processor. An application
  whose first start matters more can set the variable itself before creating its `WebFront`.
- No setting of the web view shortened it: `WEBKIT_DISABLE_COMPOSITING_MODE`, `WEBKIT_DISABLE_DMABUF_RENDERER`, hardware
  acceleration "never" and `LIBGL_ALWAYS_SOFTWARE` all left it between 560 and 612 ms from `load started` to the
  navigation, against 574 ms without them.
- The cache is Mesa's, per user: an application cannot ship it. Another GPU or driver may behave otherwise.
- GStreamer's registry is a separate cost of a first launch, for pages that use media ([above](#skipping-gstreamer)).

## A module that waits when its view closes

With WebKitGTK 2.52.6, a web process sometimes outlives the application by ten seconds, one processor busy, then aborts with
`WebProcess didn't exit as expected after the UI process connection was closed`. It takes a module that waits **at its top
level**, such as `await import('./view.mjs')`, and a view destroyed at that moment: the module resumes in a document that has gone,
and the engine evaluates it again and again until its own watchdog ends the process. A plain page without WebFront does it too.
Whoever waits for the output or the process group of the application, a test runner for example, waits for that time and for
the crash report.

It is rare and needs an application closed while its page still starts: here, one run in twenty-seven of a test that closes its
window after 0.4 s. WebFront's fallback page no longer waits at its top level. To do the same in yours, put the waiting in a
function:

```js
async function start() {
    await webFront.ready;
    const {mount} = await import('./view.mjs');
    mount();
}
start().catch(console.error);
```

## Development and distribution

WebKitGTK has two **build modes**, independent of Debug/Release, `NDEBUG`,
`wf embed`, and whether the application calls `bootstrap("developer")`:

| Mode | Selection | Web process |
| --- | --- | --- |
| Development (default) | `WEBFRONT_DISTRIBUTION=OFF` | Sandbox explicitly disabled; native windows and Jasmine run without configuring the OS |
| Distribution | `WEBFRONT_DISTRIBUTION=ON` or `webfront_use_distribution(target)` | Sandbox required; a conflicting environment or refused namespace is an initialization error |

For top-level builds, CMake announces the default policy; a per-target selection
can override it. Initialization reports the selected policy through the library's
logger (warning for development, information for distribution), so the application
can filter it or choose its sink.

Development temporarily sets `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1` while
constructing an explicit WebKit context. WebKit snapshots this setting into its
process pool; WebFront restores the previous environment before creating the
window or calling application callbacks, including on failure. The system-browser
fallback therefore does not inherit an opt-out introduced by WebFront. This brief
operation still changes the process environment: applications must not concurrently
mutate it or launch unrelated children during native context construction.
It disables the native renderer sandbox on every system without probing bubblewrap.
It is for trusted development interfaces and specs. The web process has the
application's OS rights; the origin policy does not isolate HTTP(S) iframes,
subresources or a vulnerable renderer. A native Jasmine pass in development
therefore validates the page, bridge and lifecycle, not renderer isolation.
Neither mode changes AppArmor, sysctls or installed packages at run time.

### Distribution

Select the policy in the build, rather than relying on the launching environment:

```bash
cmake -S . -B build-distribution -DWEBFRONT_EMBED_WEBKITGTK=ON \
  -DWEBFRONT_DISTRIBUTION=ON -DCMAKE_BUILD_TYPE=Release
```

For a consumer with separate development and packaged executables, call
`webfront_use_distribution(my_app native_ui)` after creating the packaged targets.
List every library that compiles native UI code: executable definitions are private;
library definitions propagate to their consumers. The helper does not traverse
linked dependencies or rebuild imported libraries. Prefer the global option when
all WebFront targets belong to the distribution. The selected frontends are distinct
C++ template specializations, so the linker cannot substitute development methods
for distribution methods from another translation unit. Attempting to initialize
both policies in one process is rejected. Header-only consumers
without CMake can define the same macro consistently in all their translation
units. This switch currently controls the WebKitGTK sandbox policy; it does not
embed assets, remove developer callbacks or generate an installer.

An inherited `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1` is rejected, including
inside containers. Unset the variable or set it to `0`, the upstream value that
keeps the sandbox enabled. Environment variables cannot downgrade a distribution
build. In a development build, `WEBFRONT_REQUIRE_WEBKIT_SANDBOX=1` selects the
same strict policy; `0` does not. A refusal throws before WebKit can abort.
`NativeOrBrowserFrontend` may then use its documented system-browser fallback;
applications requiring the embedded window select `WebKitGTKFrontend` directly.

### Sandbox and user namespaces

On ordinary Linux hosts, WebKit uses bubblewrap and unprivileged user namespaces.
Distribution initialization checks the launcher before opening the window. Some
Ubuntu 24.04 installations lack the AppArmor integration that allows this setup;
Ubuntu introduced a `bwrap-userns-restrict` profile in later releases
([release notes](https://documentation.ubuntu.com/release-notes/25.04/#apparmor-profile-for-bwrap)).
Flatpak delegates isolation to its package sandbox. Snap variables are accepted
only when `/proc/self/attr/current` confirms an enforced `snap.<name>.*` AppArmor
label matching `SNAP_NAME`; inherited variables alone are rejected in distribution.
These verified package environments skip this probe. Docker runs the bubblewrap
probe, including its proc/dev mounts and `--unshare-all` setup. Distribution
rejects environments with `/run/.containerenv` (including Podman): WebKit can
silently disable bubblewrap if its later container probe fails, even after a
successful WebFront preflight. WebKitGTK exposes no supported fail-closed hook
for that fallback. Development remains available there; distribution must use a
qualified environment without that marker. A missing launcher or any unsuccessful probe
rejects distribution initialization, even when stderr is empty. The container refusal prevents WebKit's fallback from silently disabling its sandbox.
The environment opt-out is checked again on every initialization call. The probe
has a three-second deadline; its supervisor owns the launcher child, so a host
that ignores `SIGCHLD` or reaps its own children does not invalidate its result.

CMake discovers `bwrap` on its search path. Set
`WEBFRONT_WEBKITGTK_BWRAP_EXECUTABLE` to **the path compiled into the target WebKit
engine** when it differs (for example, a Nix/Guix store path). Standalone headers
use `bwrap` on `PATH`, or accept the same quoted compile definition. This is a
preflight of that launcher, not an attestation of every WebKit build or its full
sandbox; nonstandard builds must be qualified with their actual engine.

### Package the application's profile

A distribution executable can ship its own AppArmor namespace authorization.
WebFront generates a profile for **one literal installed executable**, without
adding a runtime or changing the development machine:

```cmake
add_subdirectory(WebFront)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE WebFront::WebFront)
webfront_use_native_window(my_app)
install(TARGETS my_app RUNTIME DESTINATION bin)
if(WEBFRONT_DISTRIBUTION)
    webfront_generate_webkitgtk_profile(
        APPARMOR_ABI 4.0 # Declare the target OS policy ABI, not the build host ABI.
        TARGET my_app
        EXECUTABLE /usr/bin/my_app
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/apparmor/webfront.my_app")
endif()
```

Generating a profile does not change the target's build mode; the project stays
in development by default even when preparing packaging files. Select distribution
with the option or `webfront_use_distribution(my_app)`. The installed path must match the package, including the executable's final name; it must be
stable and controlled by the installer. Patterns are rejected. Profile identifiers
include a hash of that path so unrelated packages with a target called `app` do
not replace each other's policies. It grants `userns` to the application to let
WebKit establish its own sandbox; it is not a confinement profile for the C++ host.

Generation requires an explicit `APPARMOR_ABI 4.0`, as qualified on Ubuntu 24.04.
Other values are rejected during configuration. This profile is intended for
targets with AppArmor 4 and restricted unprivileged user namespaces. Do not ship it
unconditionally on Ubuntu 22.04 or Debian 12: those older policy parsers do not
support this template, and their ordinary namespace setup does not need this
AppArmor 4 authorization. Build a separate package variant without the generated
profile and qualify the sandbox on that target.
For an Ubuntu 24.04+ application package, add `dh-apparmor` to its build dependencies,
ship the generated file in `/etc/apparmor.d/`, and let the packaging machinery
reload it on installation. For example, with debhelper configured to build in
`build/`, `debian/my-app.install` includes:

```text
build/apparmor/webfront.my_app etc/apparmor.d
```

In `debian/rules`, after `dh_install` in `override_dh_install`, run:

```make
	dh_apparmor --profile-name=webfront.my_app -pmy-app
```

Configure that package with `-DCMAKE_INSTALL_PREFIX=/usr` and
`-DWEBFRONT_DISTRIBUTION=ON`. Declare the WebKitGTK runtime dependency explicitly
(`libwebkitgtk-6.0-4` on Ubuntu); `dlopen` dependencies are not discovered by
ordinary ELF dependency scanning. The profile-installation recipe also needs the
AppArmor loader supplied by `apparmor`. For older distributions, omit this template as described above. The packaging hook is required: copying the file
alone does not activate a profile. Use the normal package manager to install and
remove the application; no manual AppArmor editing is part of the end-user flow.
See [`dh_apparmor`](https://manpages.debian.org/trixie/dh-apparmor/dh_apparmor.1.en.html).
The library itself still has no install/export rules; these are application
packaging steps.

The installed profile does not cover arbitrary executables under `build/`.
Development windows and Jasmine use development mode without installation.
Before shipping, additionally test the installed distribution application with
its sandbox active and without the upstream opt-out. Generated-profile syntax
and staging tests do not replace that on-system qualification; the generated
profile was validated by installing and removing a temporary native application
package on the Jetson: its bridge connected, its renderer had a separate mount
and PID namespace, no effective capabilities, `NoNewPrivs=1` and seccomp active.
See [the qualification record](JETSON.md#hybrid-policy-qualification-597). This
software-rendered Xvfb check does not qualify accelerated rendering or every
application package.
