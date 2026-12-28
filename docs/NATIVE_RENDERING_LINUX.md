# Native rendering on Linux: GTK 4 and WebKitGTK 6

`include/webfront/frontend/WebKitGTKSurface.hpp` is the Linux adapter of the [native rendering contract](NATIVE_RENDERING.md)
(ADR-031, #930). It is a `DesktopContainer`: a GTK 4 window with a WebKitGTK 6 view beside a `GtkPicture` that shows the
images of the application's engine. It needs the same runtime as the WebKitGTK frontend (`libwebkitgtk-6.0.so.4`, loaded with
`dlopen`; no GTK header is included in your code) and is compiled with `WEBFRONT_EMBED_WEBKITGTK=ON`.

```cpp
using namespace webfront::frontend::gtksurface;
auto window = Window::create();          // throws if GTK or the display is missing; Window::orUnavailable() offers nothing and says why
window->show();
auto attachment = webfront::graphics::attachDesktop(window->interfaceLoop().executor(), window, options);
// ... the engine borrows the surface, presents into its ImageSink, and gives every lease back ...
window->runUntilClosed();                // returns once the user closed the window; the application then waits for its engines:
session->awaitIdle(5s);                  // the window never stops a loop that borrows still need
```

`run()`/`quit()` and `pump()` are there for an application that has a main loop of its own. The web views use the sandbox of the
application's WebKitGTK frontend (`Options::sandbox`: distribution when `WEBFRONT_DISTRIBUTION` is set); WebKitGTK takes one
mode for the process, so a window and a frontend that differ refuse each other.

## What the surface is

GTK 4 has no widget that a foreign swapchain can present into. The window therefore lends a surface of kind
`SurfaceKind::imageSink` whose handle is a `webfront::graphics::ImageSink` (`components/graphics/ImageSink.hpp`). The engine
renders into images it owns and hands them to the sink:

| Presentation offered | What it is | When it is offered |
| --- | --- | --- |
| `cpuImageCopy` | `presentCpu()` copies B8G8R8A8 premultiplied pixels into a `GdkMemoryTexture`. | Always. |
| `imageImport` | `presentDmabuf()` gives GTK the DMA-BUF of the engine's image, imported as a `GdkDmabufTexture`; no pixel is copied by the CPU. | Only after `Window::validateImport()` succeeded on this display. |

`nativeTarget` is never offered on GTK 4. A request for it is refused with a diagnostic that names the configurations the
window offers, so an application asks for `imageImport` and lists `cpuImageCopy` as its fallback.

The sink is latest-wins: a frame that GTK has not turned into a texture yet is replaced by the next one and its `released`
callback runs at once. A frame that was shown is released when GTK drops its texture, on whatever thread GTK does it, so an
engine keeps a ring of images and reuses one only after its `released` ran. A sink belongs to one generation of the surface:
once a later one exists (or the window is gone), it refuses with a reason instead of showing a stale image.

## Validation of the zero-copy path

`validateImport(probe)` runs on the interface thread, after the window has drawn a frame. It offers `imageImport` only if all
of this holds, and otherwise keeps the reason in `environment().importDiagnostic`:

1. GTK is 4.14 or later (`GdkDmabufTextureBuilder`), and the display advertises DMA-BUF formats;
2. the renderer of the window is the GL or the Vulkan one (a Cairo renderer would copy the image on the CPU);
3. the engine (`probe`) renders a small image of a format and modifier the display accepts;
4. GTK imports it, the window's renderer draws the picture that shows it, and the pixel read back from what the renderer drew is
   the one the engine wrote.

Only the exact (format, modifier) pair that passed is then accepted by `presentDmabuf()`: any other is refused before the host
takes the frame. Nothing is announced before that: the capability is a measured fact of this process, not a property of the
library. GTK does not say whether it imported the buffer directly or fell back to a copy for a format its renderer cannot take;
the diagnostic says so, and `PRESENTATION_MEASURE.md` is how to compare.

## Lifetime

The surface of a generation ends, for the engine, when the session revokes it: the lease says `current() == false`. The picture
stops showing that generation's frames at the same time (a lost target, a replacement, the close of the window, the end of the
session that watched it), and the images it held are released then, so an engine that waits for its last image to be released
before it returns its final lease never waits for the picture. A session attached to an open window again starts from no
surface and is announced one. A release callback that throws is contained; it reaches neither GTK nor the window's teardown.

## Wayland and X11

The window works on both: `Environment::backend` reports which one GTK uses (`gdk_wayland_display_get_type` and
`gdk_x11_display_get_type` are looked up at run time, so a GTK built for one of them still loads). The geometry the session
publishes comes from the picture widget: its size in logical units, the scale of its surface, its visibility (mapped, not
zero-sized) and the refresh rate of the monitor the surface is on, republished at each frame tick when it changed. A resize
republishes a new revision of the same generation; closing the window (`close-request`) ends the session before the widgets go.

## Window controls

`setFullscreen(bool)`, `isFullscreen()` and `setTitle()` act on the window after its creation, and `Options::darkTheme`
asks GTK for its dark or light theme, title bar and `prefers-color-scheme` of the views included. The theme is a setting of
the display, so it applies to every window of the process; left empty, the session decides. Full screen is a request to
the compositor: it takes effect after some turns of the loop, the published geometry follows as for any resize, and a
display without a window manager (a bare X server) ignores it. `Options::background` is the colour under the scene and the
page, seen before the first frame, and `renderContent()` gives the content as GTK draws it (a `graphics::WindowCapture`). The
[three desktop adapters](NATIVE_RENDERING.md#window-services) have these services under the same names.

For what the adapter does not offer, `nativeHandle()` gives the `GtkWindow*` (#1051). It is an escape hatch: use it on the
interface thread only, never keep it (it is null once the window has closed), and do not destroy the window, replace its
child or disconnect the adapter's handlers.

The methods take the names of the frontends' `WindowControl` where it has one.

## The example's engine and window

`WebFrontNativeRendering --window` opens the [stage common to the three systems](NATIVE_RENDERING_EXAMPLE.md#the-window), over this
adapter. With `--report` or `--size` it runs the Linux stage of the measures (`GtkWindow.hpp`): a window of this adapter, the page of
the commands served to its WebKitGTK view beside the scene, and `VulkanDmabufEngine`
(`examples/native-rendering/VulkanDmabufEngine.hpp`), which exports its images itself. The table below is about that engine.

```bash
cmake -S . -B build-gtk -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build-gtk --target WebFrontNativeRendering --parallel 4
./build-gtk/examples/WebFrontNativeRendering --window --seconds 0      # until the window is closed
./build-gtk/examples/WebFrontNativeRendering --window --cpu-copy       # asks for the CPU copy
./build-gtk/examples/WebFrontNativeRendering --window --mode animated-hud                     # the page over the scene
./build-gtk/examples/WebFrontNativeRendering --window --mode static-hud --panel-fallback      # the panel if refused
./build-gtk/examples/WebFrontNativeRendering --window --mode panel --seconds 10 --output out/ # cadence, JSON and CSV
```

Prerequisites: the WebKitGTK 6.0 runtime (with GTK 4) and `libvulkan.so.1` with a Vulkan 1.2 driver, both loaded at run time;
to build, `libwebkitgtk-6.0-dev` and the Vulkan headers (`libvulkan-dev`, else the pinned Khronos headers are fetched). No
shader compiler is needed: `BoingShaderSpirv.hpp` is committed, generated by `glslc` from `BoingScene.comp`.

| Question | Answer of this engine |
| --- | --- |
| Where is the scene computed? | On the GPU: a compute shader ray traces the Boing Ball (the port of `BoingScene.hpp`), once per pass of the load. |
| Who owns the presentation? | The window: GTK composites the images in its `GtkPicture`. The engine owns no swapchain, only the images it exports. |
| Formats and modifiers | `ARGB8888` or `XRGB8888` with a modifier that both the device can export (as the destination of a copy) and the display imports, tiled ones tried first; the one `validateImport()` accepted is the only one used. |
| Synchronization | The engine waits for the fence of its command before handing the image over, and releases it to `VK_QUEUE_FAMILY_FOREIGN_EXT` where the driver has it. GTK takes no fence with a DMA-BUF. |
| Lifetime | A ring of at most 8 images. One is written again only after the sink ran its `released` callback; its descriptor stays open until then, even after the engine is destroyed. When the host holds them all for 100 ms the frame is dropped and counted. |
| CPU copy | `cpuImageCopy`: the shader writes into host memory and the sink copies the pixels. |

The stage asks for `imageImport` and lists `cpuImageCopy` as its fallback; when the import cannot be validated (Cairo renderer,
a device without `VK_EXT_external_memory_dma_buf` or `VK_EXT_image_drm_format_modifier`, no common modifier) it prints why and
that the pixels are copied. The line `presentation:` says which one was negotiated. Without GTK 4, a display or a Vulkan
device, the program says so and ends with status 77.

The commands of the page go through `install()` and the proof of the mounted view, as on the other systems: a value out of range
rejects the page's Promise.

`--mode static-hud` and `--mode animated-hud` draw that page over the scene (the layout of the next section) instead of beside
it: the page's background is made transparent, its controls stay, and the animated variant adds an element that moves at every
animation frame. A display that does not pass the proof ends the run with status 77 and the reason; `--panel-fallback` asks for
the panel instead, and the run says so.

`--report` (implied by `--output`) prints the intervals of the engine's frames, from the program's clock, and what GTK says of
the frames it painted (`Window::recordFrameTimings()`). `--size WxH` sets the window's size without the panel, so that the
panel layout and the overlay render a scene of the same size. They are two traces of the
[presentation measure](PRESENTATION_MEASURE.md): GTK does not say which engine frame a painted frame shows. What a
`GdkFrameTimings` presentation time is worth depends on the backend (GTK 4.22.4):

| Backend | `gdk_frame_timings_get_presentation_time()` | In `--report` |
| --- | --- | --- |
| X11 | the window manager's report (`_NET_WM_FRAME_DRAWN` and `_NET_WM_FRAME_TIMINGS`) | recorded as the display stage |
| Wayland | an estimate: the time of the frame callback plus one refresh; `wp_presentation` only feeds GTK's predictions | declared not measured |
| Xvfb, no window manager | none | declared not measured |

Under Wayland the compositor's own times are in the protocol log (`WAYLAND_DEBUG=client`, the `presented` events of
`wp_presentation`); `test/tools/PresentationCampaign.py` reads them (see [on a real screen](#cadence-on-a-real-screen)).

## Overlay: the page over the scene

`Options::layout = Layout::overlay` puts the web view in a `GtkOverlay` above the picture, with a transparent background
(`webkit_web_view_set_background_color`), so the scene shows through where the page paints nothing (#931). Such a window
offers nothing (`offer().unavailable` says why) until `qualifyOverlay()` ran on this window and display. It loads a probe page
(a transparent document with one opaque 40 x 40 control) over a scene of a known colour, renders the widget tree to a texture
with the window's renderer, reads the pixels back, and offers `Composition::overlay` only if

1. the pixel where the page is transparent is the scene's colour,
2. the pixel under the control is the control's colour (the page is over the scene),
3. `gtk_widget_pick` gives the page, not the picture, the point over both a transparent area and the control, and
4. the probe page says it was given a viewport: `innerWidth`, `innerHeight` and `devicePixelRatio` finite and positive.

The offered configurations are `overlay` with `imageImport` or `cpuImageCopy` and `InputRouting::page`; never `toolkit`.
The page covers the whole scene, so GTK delivers every pointer and key event to it, transparent areas included, and the
scene receives none: the page relays the actions that concern the scene through the bridge. A transparent area does not
let events through to the picture, and this layout does not try to make it. An application that needs the scene to receive
the pointer directly lists the adjacent layout as its fallback; a window that failed qualification offers nothing, and the
adjacent window of the same display still offers its own configuration.

**What the user sees.** The proof paints flat test colours and lasts more than a second (#1050). The window is at an opacity
of 0.004 meanwhile and gets the opacity it had back before `qualifyOverlay()` returns, so an application that shows its
window and then qualifies it appears once the display is judged; under a compositor nothing of the proof is seen (a bare
X server without a compositing manager ignores the opacity and shows a dark window). The renderer is read below the
window's opacity, so a display that does not qualify is refused as before.

**The proof is not retained between launches.** What it measures depends on the compositor, the GSK renderer, the GPU and
its driver, the WebKit and GTK builds, and on the state of the session (a locked or blanked screen paints nothing). No key
read at start-up covers all of them, and a stale acceptance would offer an overlay that hides the scene. Since the proof is
no longer visible, its cost is a little over a second of start-up.

The proof runs before a session attaches: it shows its own scene in the picture and refuses to run once a session has, or is
making, the surface of the window (it would otherwise disturb the engine's sink), and it needs a window of at least 128
logical units. It waits a second after loading the probe page before the first draw: a draw made too early was seen to keep
the WebKit view of a Wayland window from painting at all, so the first sample would never show the control.

The proof is not decoration: a probe page with an opaque background is refused by the same code (`overlay` test mode), and the
fixture of the desktop adapters passes on an overlay window (`conformance-overlay`).

| Environment | Overlay |
| --- | --- |
| Wayland, GL renderer | qualified; conformance passes |
| Wayland, Vulkan renderer | qualified |
| Xvfb, GL renderer | qualified; conformance passes |
| Xvfb, software Cairo renderer | qualified; conformance passes |

A session without a settings service (no settings portal, no XSETTINGS daemon) leaves GTK's `gtk-xft-dpi` at -1, and on
some machines a WebKitGTK view then lays its page out on a 0 x 0 viewport (#1048). Both the window and `WebKitGTKFrontend`
give GTK 96 DPI in that case, before the first view; a resolution the session provides is kept.

A session that is locked, or a screen that is blanked, paints nothing: the proof then fails ("the control is not drawn over the
scene") and the overlay is not offered.

### The overlay with the real engine

The `WebKitGTKNativeRendering` tests run the Vulkan engine under the page:

- **The scene behind the page.** With the scene paused, what GTK composited is compared with the reference ray tracer at sampled
  points outside the page's controls, and a point of the translucent panel is compared with the blend of the panel's colour and
  the scene's, at three sizes of the window.
- **A usable control, real events** (`input`, XTest on a private Xvfb): a click pauses the engine, a click and arrow keys set the
  load, typed text arrives in a field, the wheel scrolls a list, a click on a transparent area reaches the page and not the
  scene. When another X window takes the focus the page gets `blur` and no key; when it gives it back the page gets `focus` and
  the same field gets the keys again.
- **A HUD that does not move and one that does**, and **a blocked page script**: meanwhile the engine presents and GTK
  shows new images.
- **Refusal** (`overlay-refused`, `overlay-fallback`): an opaque probe page stands for a display that cannot do it; the stage
  refuses with its reason, and lays the page beside the scene only when `--panel-fallback` asked for it.

### Cadence on a real screen

The same example, Vulkan engine, scene and load (2 passes) on one machine and one screen: AMD Radeon AI PRO R9700 (RADV),
kernel 7.0, GNOME Shell 50.1, GTK 4.22.4, `imageImport`, a 3840 x 2160 screen at 59.997 Hz and scale 1 (the primary one; a
second screen was connected and the measured window was never on it). Five runs of 10 s of each layout, interleaved, on a
desktop in use and a machine loaded by other work (1 min load average 5 to 11 on 24 threads); the idle inhibitor was held so
that the screen could not blank. The panel window is widened by the panel, so that all layouts render the same scene. No
input was injected. Two backends:

* **Wayland**, native client, GTK's Vulkan renderer. Times are the compositor's `wp_presentation` events, all flagged vsync,
  hardware clock and hardware completion, never zero copy (the window is composited), none discarded.
* **X11 client through Xwayland under Mutter**, GTK's GL renderer. Times are the window manager's `_NET_WM_FRAME_TIMINGS`
  report. This is not an X11 or Xorg session: the compositor is the same Wayland compositor.

Intervals between presented frames, ranges over the runs; "missed" counts, per run, the intervals longer than 1.5 periods of
about 590:

| Scene, backend | Layout | p50 | p95 | p99 | max | missed per run |
| --- | --- | --- | --- | --- | --- | --- |
| 1100 x 640, Wayland | panel | 16.67 ms | 16.67 ms | 16.67 to 33.33 ms | 33.3 to 116.7 ms | 1 to 10 |
| | static HUD | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 50.0 to 100.0 ms | 1 to 9 |
| | animated HUD | 16.67 ms | 16.67 ms | 16.67 ms | 50.0 to 83.3 ms | 1 to 4 |
| 1100 x 640, Xwayland | panel | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 50.0 to 66.7 ms | 1 to 8 |
| | static HUD | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 66.7 to 83.3 ms | 1 to 6 |
| | animated HUD (4 runs) | 16.67 ms | 16.67 ms | 16.67 to 33.33 ms | 66.7 to 116.7 ms | 1 to 8 |
| 2560 x 1440, Wayland | panel | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 66.7 to 83.3 ms | 1 to 8 |
| | static HUD | 16.67 ms | 16.67 ms | 16.67 ms | 66.7 to 100.0 ms | 1 to 4 |
| | animated HUD | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 66.7 to 83.3 ms | 1 to 11 |
| 2560 x 1440, Xwayland | panel | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 50.0 to 66.7 ms | 1 to 7 |
| | static HUD | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 50.0 to 83.3 ms | 4 to 11 |
| | animated HUD | 16.67 ms | 16.67 ms | 16.67 to 50.00 ms | 66.7 to 100.0 ms | 4 to 8 |

The engine produced 60 frames a second in every run. One run of the 60 was discarded (the window was covered). On Wayland no
layout stands out. Under Xwayland at 2560 x 1440 the two HUD layouts missed somewhat more intervals than the panel, on
overlapping ranges and a loaded machine: five runs do not establish a cause. The summaries, the intervals of every run and the
state of the session around it are in
[`benchmarks/linux-native-rendering-screen-2026-12-16.json`](benchmarks/linux-native-rendering-screen-2026-12-16.json):

```bash
gnome-session-inhibit --inhibit idle python3 test/tools/PresentationCampaign.py \
    --program build-gtk/examples/WebFrontNativeRendering --json result.json \
    --size wayland=1100x677,x11=1100x640 --size wayland=2560x1477,x11=2560x1440
```

(The extra 37 units under Wayland are the title bar GTK draws inside the window. Run it with the screen unlocked; the windows
open and close on it for about twelve minutes.)

### Between two screens

`--change-screen` has the window visit another monitor for one second in the middle of the run, then come back (77 with one monitor). A
Wayland client cannot place its window, but it chooses the monitor its full screen covers: the window covers the other monitor, leaves the
full screen there and has its size again. It must fit on both monitors: one too wide for an upright monitor ended across the two, and the
run says so and fails.

Run on 2026-12-27 on the machine of the campaign above, between its two physical screens: DP-3, 3840 x 2160 at 59.997 Hz and scale 1, and
HDMI-1, 3840 x 2160 at 120 Hz and scale 1.5, turned upright. Native Wayland client, `imageImport`, scene of 800 x 640 at load 2, the engine
asked for 120 frames a second, three runs of 6 s of each layout. **The GPU and the CPU were shared with other work**, which the runs show: the
table separates them by the mean use of the GPU, that of the whole device. Times are the compositor's `wp_presentation` events, which gave
both refresh intervals (16.67 and 8.33 ms) in every run.

| Runs | On DP-3 before | On HDMI-1 for 1 s | Interval on HDMI-1, p50 | Longest time without a new frame, going / coming back |
| --- | --- | --- | --- | --- |
| GPU under 50 % (5 runs) | 57.1 to 59.6 frames a second | 104.9 to 118.0 frames a second | 8.33 ms | 14 to 30 ms / 20 to 283 ms |
| GPU over 50 % (4 runs) | 43.7 to 57.2 | 41.8 to 101.4 | 8.33 to 16.67 ms | 17 to 83 ms / 8 to 184 ms |

In both `change-screen` tests, on the same screens, the surface stayed the same one, its geometry had the refresh rate of each screen and scales 1 and
1.5, and frames were shown after each move. Through Xwayland they pass too, at scale 2 on both; there the window at times comes back 37 units
taller, which a plain GTK window does too. This is a check of the moves, not a campaign at 120 Hz: a second on a loaded machine
qualifies no cadence. The runs are in
[`benchmarks/linux-native-rendering-two-screens-2026-12-27.json`](benchmarks/linux-native-rendering-two-screens-2026-12-27.json):

```bash
gnome-session-inhibit --inhibit idle python3 test/tools/PresentationCampaign.py \
    --program build-gtk/examples/WebFrontNativeRendering --json result.json \
    --backend wayland --runs 3 --seconds 6 --rate 120 --change-screen --size wayland=800x677
```

**A withdrawn figure.** An earlier version of this guide gave the cadence of a headless Mutter compositor from GTK's
presentation times. On Wayland those are estimates from frame callbacks, not times a frame was shown: the table is removed.

**A real X11 session is still not measured** (GNOME 50 has none, and the machine had no Xorg). On a machine that has an X11
session with a compositing window manager (for instance KDE Plasma on X11), build as above, log into that session and run,
for each layout, several times:

```bash
for mode in panel static-hud animated-hud; do
    WEBFRONT_DISPLAY_KIND=physical GDK_BACKEND=x11 ./build-gtk/examples/WebFrontNativeRendering \
        --window --mode $mode --seconds 10 --load 2 --size 1100x640 --output out/$mode
done
```

`out/<layout>/<layout>-window.json` holds the window manager's times where it reports them; where it does not, the report says
the cadence is not measured. The campaign tool itself checks a GNOME session and does not run there.

Not measured: a real X11 (Xorg) session; input-to-image latency; photons on the panel (no external capture); CPU and GPU use
per layout (the recorded process CPU time includes start-up and, on Wayland, the protocol log, and the GPU figure is the whole
device's); a campaign at a refresh rate other than 60 Hz; other GPUs and compositors. Not verified: real pointer and key events under
a real device under Wayland (the events are made by the X server, or by a headless GNOME Shell for the input pages, which also makes those of a touch
screen, of an input method and of a drag and drop).

## Routing by regions

A proven overlay also offers `{overlay, imageImport or cpuImageCopy, regions}`; routing does not depend on the presentation.
Two ways to decide who gets an event were compared:

* **Widget targeting** (`gtk_widget_set_can_target`, a widget over the web view): the choice is per widget, not per point;
  choosing by point needs a GObject subclass overriding `contains`, and the events GTK would then deliver to the scene widget
  reach the router no differently.
* **A capture-phase controller on the `GtkOverlay`** (chosen): `Window::routeInputs({&router, synchronize})` adds a
  `GtkEventControllerLegacy` that sees every event before the web view. It returns false for the page's, which arrive as GTK
  made them, never re-emitted, and true for the scene's, which stop there.

A gesture stays with whoever got its start. The scene loses its gesture when the window is no longer active, loses the grab or
closes; the page's popups have surfaces of their own and are left alone. The keyboard stays the page's. A busy page does not
delay the scene.

When the pointer passes from the page to a scene area, the web view is told it left, as when it leaves the widget: the
page's `pointerleave` handlers run and `:hover` ends (#1049). The adapter does it by emitting `leave` on the motion
controllers of the web view, since GTK makes no event of its own there.

Limits: in a scene area the cursor stays the last one the page asked for. A gesture the router takes back from the page (a new view or surface) is not
cancelled in the page, which receives its end from GTK.

| Input | X11 (private Xvfb, XTest, `cpuImageCopy`) | Wayland (headless GNOME Shell) | Xwayland |
| --- | --- | --- | --- |
| Pointer press, drag, wheel; busy page; loss of focus and closing during a gesture | checked in CI (`input-regression-regions`) | checked in CI (`WebKitGTKSurfaceShell-input-regression-regions`) | **not run** |
| Touch: one finger, two fingers in the scene, one in the scene and one on a control, a tap that is one click, loss of focus | implemented, **not run** | checked in CI | **not run** |
| Stylus and pressure, touchpad pinch and rotation, grab taken by the compositor | implemented, **not run** | **not run** | **not run** |
| Input method (the text input protocol), drag and drop inside the page | **not run** | checked in CI | **not run** |
| The page in the accessibility tree (AT-SPI): its controls and the scene, by role and name | **not run** | checked in CI, without routing by regions | **not run** |
| Menus of the page, a screen reader | **not run** | **not run** | **not run** |

A press in the scene ends the composition of the page's field: mutter does so at any press on the surface, whoever gets it. The field
keeps the keyboard and the input method, and the wheel over the scene leaves the composition alone.

On a window that is not offered an overlay, `routeInputs()` does nothing and the panel is the fallback.

## What was validated

| Environment | Result |
| --- | --- |
| GTK 4.22.4, WebKitGTK 6 2.52.6, Wayland session, AMD GPU (RADV, Mesa 26.2), GL renderer | example window: `imageImport` validated, the engine's frames shown as DMA-BUF |
| the same, Vulkan renderer | the same |
| Xvfb, GL renderer, the AMD GPU or lavapipe (llvmpipe) | the same |
| Xvfb, software Cairo renderer (the default of the browser tests) | `imageImport` refused with the renderer's name; `cpuImageCopy` offered and used; overlay qualified, real X events delivered |
| headless Mutter (Wayland), Vulkan renderer, the AMD GPU | `imageImport`, overlay qualified, static and animated HUD |
| GNOME Shell 50.1 on a 3840 x 2160 screen at 60 Hz, native Wayland and X11 clients through Xwayland | `imageImport`, overlay qualified, [cadence](#cadence-on-a-real-screen) |
| WSLg (WSL 2, Ubuntu 26.04), Wayland, GL renderer on an Intel Iris Plus 655 through Mesa's D3D12 driver | `cpuImageCopy`, overlay qualified, static and animated HUD ([limits](#under-wsl-2)) |
| no display, or no Vulkan driver | the stage says why and ends with status 77 |

The conformance fixture of the desktop adapters (`adapterConformance`) passes on a real window. Scenarios: deferred creation,
refusal and recovery, explicit refusal of the offer, loss of the target, resize, closing during a borrow, two windows.

The tests of the example's stage (`WebKitGTKNativeRendering-*`) run the real engine in the real window: with the scene paused,
what GTK's renderer composited is compared with the reference ray tracer at sampled points, at three sizes of the window, with
import and with copy; the page receives the telemetry and its commands (and the refusal of a value out of range) reach the
engine; the target is lost and a new surface gets frames; the window is closed while frames are in flight.

### Under WSL 2

Run on 2026-12-27 with GTK 4.22.4, WebKitGTK 6 2.52.6 and Mesa 26.2.4, in real WSLg windows. The Intel GPU draws GTK's and
WebKit's OpenGL only, through Direct3D 12 and the driver of Windows: Ubuntu's Mesa has no Vulkan driver for it, so the engine
runs on lavapipe and `imageImport` is refused (no `VK_EXT_image_drm_format_modifier`). This says nothing of Intel's Linux driver.

- The panel, both HUDs, full screen and the loss of the target work, with the composited scene equal to the reference.
  `conformance-overlay` took 38 s.
- `NativeSceneStage-glass` fails there: too few images are shown during the slide of the panel. On Xvfb it fails at times.
- In one comparison of the static HUD, GTK showed 243 of 586 frames with OpenGL on the GPU, and all 500 with software OpenGL
  (`GALLIUM_DRIVER=llvmpipe`).
- Three unit scenarios expect a Linux without WSL and fail: two read the command that opens the system browser, which is
  PowerShell's there, and one removes `WAYLAND_DISPLAY` to have no display, but GTK still finds the `wayland-0` socket of WSLg.

What this does not prove:

- That GTK imported the buffer does not say that the compositor scans it out directly; that depends on the compositor and is
  not measured here. Use the [presentation measure](PRESENTATION_MEASURE.md) to compare `cpuImageCopy` and `imageImport` on
  your machine: a submission-only trace never claims a displayed rate.
- A virtual machine or Xvfb has no real display cadence; its figures are marked as such by the protocol.
- One GPU vendor (AMD) and the software driver; no NVIDIA driver nor Intel's own (ANV) was tried. No real X11 session: Xvfb, and X11 clients
  through Xwayland under Mutter.
- The continuous integration runners have no GPU: they run the engine on lavapipe, and skip the import where the container
  cannot export or import a DMA-BUF.

## Tests

```bash
cmake -S . -B build-gtk -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build-gtk --target webkitgtk_surface webkitgtk_native_rendering
ctest --test-dir build-gtk -R "WebKitGTKSurface|WebKitGTKNativeRendering" --output-on-failure
```

`window-controls` also runs as a Wayland client of a headless weston (`WebKitGTKSurfaceWayland-window-controls`), where the
window really covers its output; `WebKitGTKNativeRenderingWayland-fullscreen` does the same with the example's button. Both
are registered where weston is installed.

The same three pages run under Wayland with the events of the compositor (`WebKitGTKSurfaceShell-input-regression`,
`-overlay`, `-regions`, #1053): `test/tools/WithGnomeShell.sh` starts a headless GNOME Shell of its own, with a private bus
and home, and `test/web/ShellPointer.hpp` asks it for the events of Clutter's virtual pointer, keyboard and touch
screen, speaks as the input method of the session, and reads the accessibility bus. They need no screen and
skip (code 77) where `gnome-shell`, `gdbus` or `dbus-run-session` is missing. By hand:

```bash
test/tools/WithGnomeShell.sh build-gtk/test/web/webkitgtk_surface input-regression-regions
```

`WebKitGTKSurfaceShell-change-monitor` (#932) gives that shell two virtual monitors, one at 60 Hz and one at 120 Hz
(`WithGnomeShell.sh --two-monitors`). The shell moves the window from one to the other, sets the second one to scale 2, then takes it
away under the window: the surface stays the same one, its geometry follows the refresh rate and the scale, and a frame is shown
after each change. No screen is involved: it says nothing of a cadence.

`change-screen`, of `webkitgtk_surface` and of `webkitgtk_native_rendering`, asks nothing of the shell: the window goes to the other monitor and
back by itself, twice, and changes no setting of the session. CTest runs both under that shell (`WebKitGTKSurfaceShell-change-screen`,
`WebKitGTKNativeRenderingShell-change-screen`); by hand they run on the screens of the session, and end with 77 where there is one:

```bash
GDK_BACKEND=wayland build-gtk/test/web/webkitgtk_surface change-screen
GDK_BACKEND=wayland build-gtk/test/web/webkitgtk_native_rendering change-screen
```

`--unsafe-mode`, which lets the test ask for events, is only ever given to that private shell: never run a desktop with it.

`input-regression`, `-overlay` and `-regions` play the [common input page](NATIVE_RENDERING.md#the-input-regression-page) with
XTest events on a private Xvfb. `conformance`, `conformance-overlay`, `overlay`, `overlay-live`, `close`, `cpu-copy`, `import-refused` and `absent` run everywhere
(CTest sets `WEBFRONT_TEST_OVERLAY=require`, where Xvfb and the software renderer qualify the overlay, so a refusal fails; without
it the overlay modes record the refusal and its reason, and `conformance-overlay` skips with code 77); `import-dmabuf` skips (code 77) on a machine that
cannot allocate or import a DMA-BUF, and then proves instead that `imageImport` is not offered. Set
`WEBFRONT_TEST_DMABUF=gbm` or `udmabuf` to require one allocator.

`WebKitGTKNativeRendering-input` moves the pointer and types: CTest gives it a private Xvfb, and it refuses any other display
(`WEBFRONT_TEST_PRIVATE_DISPLAY=1` says the display is its own; the X server of a Wayland desktop is refused even then).

`WebKitGTKNativeRendering-*` need the Vulkan headers to build and a Vulkan driver to run: without one they skip with code 77,
unless `WEBFRONT_TEST_VULKAN=require` (set in CI) makes it a failure. `scene` also skips where `imageImport` is not offered.
