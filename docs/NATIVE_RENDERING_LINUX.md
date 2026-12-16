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

## The example's engine and window

`WebFrontNativeRendering --window` is the Linux stage of the [example](NATIVE_RENDERING_EXAMPLE.md): a window of this adapter,
the page of the commands served to its WebKitGTK view beside the scene, and `VulkanDmabufEngine`
(`examples/native-rendering/VulkanDmabufEngine.hpp`).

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

`--report` (implied by `--output`) prints the intervals of the engine's frames, from the program's clock, and those of the
frames GTK painted, from the compositor's presentation feedback (`GdkFrameTimings`, `Window::recordFrameTimings()`). They are
two traces of the [presentation measure](PRESENTATION_MEASURE.md): GTK does not say which engine frame a painted frame shows.
Where the compositor reports no presentation time (X11 under Xvfb) the second one is declared not measured.

## Overlay: the page over the scene

`Options::layout = Layout::overlay` puts the web view in a `GtkOverlay` above the picture, with a transparent background
(`webkit_web_view_set_background_color`), so the scene shows through where the page paints nothing (#931). Such a window
offers nothing (`offer().unavailable` says why) until `qualifyOverlay()` ran on this window and display. It loads a probe page
(a transparent document with one opaque 40 x 40 control) over a scene of a known colour, renders the widget tree to a texture
with the window's renderer, reads the pixels back, and offers `Composition::overlay` only if

1. the pixel where the page is transparent is the scene's colour,
2. the pixel under the control is the control's colour (the page is over the scene), and
3. `gtk_widget_pick` gives the page, not the picture, the point over both a transparent area and the control.

The offered configurations are `overlay` with `imageImport` or `cpuImageCopy` and `InputRouting::page`; never `toolkit`.
The page covers the whole scene, so GTK delivers every pointer and key event to it, transparent areas included, and the
scene receives none: the page relays the actions that concern the scene through the bridge. A transparent area does not
let events through to the picture, and this layout does not try to make it. An application that needs the scene to receive
the pointer directly lists the adjacent layout as its fallback; a window that failed qualification offers nothing, and the
adjacent window of the same display still offers its own configuration.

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
- **A HUD that does not move and one that does**, and **a page script blocked for 1.5 s**: meanwhile the engine presents and GTK
  shows new images.
- **Refusal** (`overlay-refused`, `overlay-fallback`): an opaque probe page stands for a display that cannot do it; the stage
  refuses with its reason, and lays the page beside the scene only when `--panel-fallback` asked for it.

### Cadence against the panel

The same example, scene and load (2 passes) on the same machine, 10 s a run, three runs of each layout: a headless Mutter
(GNOME Shell) Wayland compositor with a 1920 x 1080 virtual monitor at 60 Hz, AMD Radeon AI PRO R9700 (RADV), GTK 4.22 Vulkan
renderer, `imageImport`. Intervals between the compositor's presentation times of the window's frames, range over the runs:

| Layout | p50 | p95 | p99 | max |
| --- | --- | --- | --- | --- |
| panel beside the scene | 16.65 to 16.66 ms | 16.89 to 16.94 ms | 17.15 to 17.65 ms | 30.9 to 50.7 ms |
| static HUD over the scene | 16.66 to 16.67 ms | 16.88 to 16.92 ms | 16.97 to 17.11 ms | 18.1 to 39.1 ms |
| animated HUD over the scene | 16.66 to 16.67 ms | 16.86 to 16.87 ms | 17.02 to 17.51 ms | 17.9 to 21.1 ms |

At this size and on this GPU the overlay costs no frame: the three layouts keep the monitor's 60 Hz, and the isolated long
intervals are not specific to one layout. It says nothing about a physical display, a higher refresh rate, a larger window,
another GPU, or the latency of an input to the screen; CPU and GPU use were not measured.

The compositor is started for the measure in a D-Bus session and a runtime directory of its own:

```bash
dbus-run-session -- sh -c 'gnome-shell --headless --wayland --no-x11 --virtual-monitor 1920x1080 --wayland-display wf & \
    sleep 5; WAYLAND_DISPLAY=wf GDK_BACKEND=wayland ./build-gtk/examples/WebFrontNativeRendering --window --report'
```

Not verified: a real X11 session (only Xvfb, so no window manager, no compositor's cadence and no presentation feedback on
X11); real pointer and key events under Wayland (the event test injects into X); touch, input methods and drag and drop; the
cadence on a physical screen; compositors other than the ones above.

## What was validated

| Environment | Result |
| --- | --- |
| GTK 4.22.4, WebKitGTK 6 2.52.6, Wayland session, AMD GPU (RADV, Mesa 26.2), GL renderer | example window: `imageImport` validated, the engine's frames shown as DMA-BUF |
| the same, Vulkan renderer | the same |
| Xvfb, GL renderer, the AMD GPU or lavapipe (llvmpipe) | the same |
| Xvfb, software Cairo renderer (the default of the browser tests) | `imageImport` refused with the renderer's name; `cpuImageCopy` offered and used; overlay qualified, real X events delivered |
| headless Mutter (Wayland), Vulkan renderer, the AMD GPU | `imageImport`, overlay qualified, static and animated HUD, cadence above |
| no display, or no Vulkan driver | the stage says why and ends with status 77 |

The conformance fixture of the desktop adapters (`adapterConformance`) passes on a real window. Scenarios: deferred creation,
refusal and recovery, explicit refusal of the offer, loss of the target, resize, closing during a borrow, two windows.

The tests of the example's stage (`WebKitGTKNativeRendering-*`) run the real engine in the real window: with the scene paused,
what GTK's renderer composited is compared with the reference ray tracer at sampled points, at three sizes of the window, with
import and with copy; the page receives the telemetry and its commands (and the refusal of a value out of range) reach the
engine; the target is lost and a new surface gets frames; the window is closed while frames are in flight.

What this does not prove:

- That GTK imported the buffer does not say that the compositor scans it out directly; that depends on the compositor and is
  not measured here. Use the [presentation measure](PRESENTATION_MEASURE.md) to compare `cpuImageCopy` and `imageImport` on
  your machine: a submission-only trace never claims a displayed rate.
- A virtual machine or Xvfb has no real display cadence; its figures are marked as such by the protocol.
- One GPU vendor (AMD) and the software driver; no NVIDIA or Intel driver was tried. No real X11 session, only Xvfb.
- The continuous integration runners have no GPU: they run the engine on lavapipe, and skip the import where the container
  cannot export or import a DMA-BUF.

## Tests

```bash
cmake -S . -B build-gtk -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build-gtk --target webkitgtk_surface webkitgtk_native_rendering
ctest --test-dir build-gtk -R "WebKitGTKSurface|WebKitGTKNativeRendering" --output-on-failure
```

`conformance`, `conformance-overlay`, `overlay`, `overlay-live`, `close`, `cpu-copy`, `import-refused` and `absent` run everywhere
(CTest sets `WEBFRONT_TEST_OVERLAY=require`, where Xvfb and the software renderer qualify the overlay, so a refusal fails; without
it the overlay modes record the refusal and its reason, and `conformance-overlay` skips with code 77); `import-dmabuf` skips (code 77) on a machine that
cannot allocate or import a DMA-BUF, and then proves instead that `imageImport` is not offered. Set
`WEBFRONT_TEST_DMABUF=gbm` or `udmabuf` to require one allocator.

`WebKitGTKNativeRendering-input` moves the pointer and types: CTest gives it a private Xvfb, and it refuses any other display
(`WEBFRONT_TEST_PRIVATE_DISPLAY=1` says the display is its own; the X server of a Wayland desktop is refused even then).

`WebKitGTKNativeRendering-*` need the Vulkan headers to build and a Vulkan driver to run: without one they skip with code 77,
unless `WEBFRONT_TEST_VULKAN=require` (set in CI) makes it a failure. `scene` also skips where `imageImport` is not offered.
