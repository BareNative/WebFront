# The native rendering example: a Boing Ball presented into a host's surface

[Back to native rendering](NATIVE_RENDERING.md)

`examples/native-rendering/` (`WebFrontNativeRendering`) is the application side of [ADR-031](adr/ADR-031-surface-de-rendu-natif.md):
an engine that owns its thread, its device and its pace, draws a scene into a surface that a host lends it, while a web
interface drives the scene and reads its telemetry. [`examples/host-loop/`](HOST_LOOP_EXAMPLE.md) stays the example of
**streaming** images to a page; here no pixel crosses the bridge.

It is built on request, so that the ordinary configuration never needs a graphics SDK:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --target WebFrontNativeRendering --parallel
./build/examples/WebFrontNativeRendering --mode all --seconds 1
```

Without `--window` it runs on the host of the test component and on `SimulatedEngine`, which draws nothing: it exercises the
attachment, the pacing and the lifecycle of the surface, and prints how many frames each mode submitted. The scene, the commands
and the presenter below are the same with a real window.

## The window

```bash
./build/examples/WebFrontNativeRendering --window --seconds 0                             # until the window is closed
./build/examples/WebFrontNativeRendering --window --mode static-hud --panel-fallback      # the page over the scene, else the panel
./build/examples/WebFrontNativeRendering --window --cpu-copy                              # Linux: the CPU copies the images
```

`SceneStage.hpp` is the code to read, and to copy into an application: **one source for Windows, Linux and macOS**, with no system
named in it. It opens a [`scene::Window`](NATIVE_RENDERING.md#one-window-for-the-three-systems), serves the page with a `ServerOnlyFrontend`,
and gives the images of its engine to the presenter of the library.

| | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Engine (`SceneEngine.hpp`) | `VulkanSceneEngine.hpp` | the same | `MetalSceneEngine.hpp` |
| Presenter | [`VulkanPresenter`](NATIVE_RENDERING.md#presenting-from-vulkan) | the same | [`MetalPresenter`](NATIVE_RENDERING.md#presenting-from-metal) |
| Page over the scene (`--mode static-hud`, `animated-hud`) | once measured at this start | once proved on this display | refused; `--panel-fallback` keeps the panel |

The engine ray traces the ball in a compute shader, on a device of its own, into a buffer, and never sees a window. The page's
"Full screen" button, or F11, puts the window in full screen and back; only the page of the window itself can ask it.

`webfront_use_native_rendering()` prepares the target. Without the web engine of the system or the headers of Vulkan, the example is
built all the same, the configuration says what to install, and `--window` answers that this build has no window. At run time, a
machine without a display, the web engine or a device ends the run with status 77 and the reason.

**A measured run is another program.** `--report` and the options that go with it (`--output`, `--size`, `--block-js`, `--minimize`,
`--change-screen`, `--cpu`) run the stage that each system has for measures (`MeasuredWindow.hpp`: `GtkWindow.hpp`, `WinWindow.hpp`, `MacWindow.hpp`),
over the adapter, with an engine that presents by itself and so can date each frame. They are instruments and the reference of what
the adapters offer, not a model for an application.

On Linux, `--window --interface-measure dir [--animated] [--block-js] [--size WxH]` measures the overlay with the page of
[`WebFrontNativeInterface`](#scene-and-interface-in-one-gpu-frame), so that the two paths [can be compared](INTERFACE_TEXTURE.md#measures). The window must
fit the monitor at the size asked, or the run ends with the reason.

## Frosted glass under a panel

With the page over the scene, the "Controls" button closes and opens the panel, which slides and fades in 300 ms. The scene behind it is
blurred **by the engine**, since a page cannot blur what it does not draw:

- `ui/glass.mjs`, embedded by `webfront_embed_directory(... PACKAGES regions)`, tags the panel `glass` and calls
  `publishRegions(webFront, {follow: 'animations'})`. It measures nothing.
- `SceneStage.hpp` gives what `RegionChannel::onRegions()` hears to `glassPanels()` (`GlassPanel.hpp`), which converts it to pixels of the
  surface, and the result to the engine.
- The engine copies its image, then runs one more compute pass for each panel (`GlassPanel.comp`, and its Metal port in `MetalShader.hpp`): 48
  samples in a disc, inside the rounded box, at the opacity of the panel. A frame with no panel copies nothing.

The glass is where the page said the panel was, at least a frame earlier: on a fast slide its edge trails the panel's
([contract and limits](NATIVE_RENDERING.md#drawing-under-the-panels-of-the-page), [cost](INPUT_ROUTING_MEASURE.md#following-a-panel-during-its-transition-on-linux)).
The blur of each engine is compared with the same computation in C++ (`NativeSceneStage-frame`).

## The scene

`SceneControls.hpp`: the Boing Ball of the host-loop example (`BoingScene.hpp`), and what makes a run **reproducible**:
`frameAt(sequence, tick, settings, width, height)` is a pure function, so the same tick gives the same scene on every engine
and platform and two presentation paths can be compared at equal load. The adjustable parts:

| Setting | Range | Meaning |
| --- | --- | --- |
| camera | azimuth ±π, elevation 0.05 to 1.4, distance 2 to 20 | where the camera looks from |
| load | 1 to 64 | shading passes the engine does for each frame; 8 or more switches the glass ball on |
| mode | `engine-only`, `panel`, `static-hud`, `animated-hud` | how the web interface sits with the scene (the host moves its web view) |
| paused | on or off | freezes the animation, not the presentation |

## The engine thread

`Presenter.hpp` is ADR-031 section 6 in code:

- with no presentable surface (none yet, lost, suspended, hidden) the thread sleeps on `Surface::wait`: no loop spins;
- each `Lease` is kept until the engine's completion callback says the GPU no longer uses the frame, not until `submit` returns,
  with at most `maxInFlight` frames;
- nothing is submitted once `lease.current()` is false: a lost surface is released by the host after the last frame ends;
- the commands apply at a frame boundary, and nothing waits for the page.

An engine implements one function, `Engine::submitTo(frame, lease, done)`: it takes the lease and gives it to the presenter of
the library, which returns it. `done` runs exactly once, on any thread, when the frame is finished, shown or not. An engine that
presents by itself derives from `TargetEngine` and receives the native target instead.

## The commands and the telemetry

`SceneUI.hpp`: `scene.camera`, `scene.load`, `scene.mode`, `scene.pause` and `scene.attach` are `cppFunction`s that take the
calling `UI`. Each command is **checked at once** (an out-of-range value rejects the page's Promise), then carried out on the
interface thread by `Session::defer(ui.viewGrant(), ...)`: a command of a view that was replaced, whose proof was revoked or
whose connection closed is dropped. The page's `call()` settles every Promise with a failure handler, so no rejection is left
unhandled.

The engine tells the page about itself in one coalesced message, `nativeScene.onTelemetry(...)`, at most ten times a second,
the last value winning. It is a fire-and-forget call from C++ to JavaScript: an engine whose page never answers keeps
presenting.

The executable of this example is, without `--window`, the headless loop: it runs the engine on the simulated host in each layout and prints what the
presenter did. It then serves no page, having no window to put a web view in. The path that a web view
takes (`install()`, the page's commands, the telemetry to the attached view, the refusal of a view that was replaced) is
exercised by `NativeRenderingTests.cpp` against a real `WebFront` application and the session of the simulated host. The
telemetry stops going to a page that no longer is the view of the session, even if its connection stays open.

## Gestures over the scene

The page receives the gestures and relays the camera with `scene.camera`, the command its sliders already use: a drag
orbits (mouse, pen or one finger), the wheel or a pinch zooms, and the arrow keys and `+`/`-` do both once the scene area
has the focus. It takes Pointer Events with capture, so a gesture that ends over a button clicks nothing, ignores a third
contact, sends at most one command per frame, and stops on `pointercancel`, on the loss of the window's focus, when the
page is hidden and when the connection is lost.

This is enough where the page covers the scene and receives its inputs (page routing, the only mode the overlays offer),
and needs no native code. Its cost: an input of the scene waits for the page's script. A page that is busy delays the
camera, not the presentation, which the engine keeps drawing. In the panel layout the scene's own window receives nothing
from this: the free space of the panel, below the controls, takes the gestures.

## Scene and interface in one GPU frame

> **Last resort.** This program needs CEF, a download of 300 to 900 MB, because its subject is a page painted into the image
> of the engine. For a scene with its interface, start with `WebFrontNativeRendering` above and the web view of the system;
> [these cases](INTERFACE_TEXTURE.md#before-you-choose-cef) alone justify CEF.

`WebFrontNativeInterface` (Linux, `-DWEBFRONT_ENABLE_NATIVE_RENDERING=ON -DWEBFRONT_EMBED_CEF=ON
-DWEBFRONT_CEF_REASON="page in the image of the engine"`, with the Vulkan loader and headers and Xlib) draws the same Boing Ball with Vulkan, composes over it a web page painted by a windowless CEF view
([the adapter](NATIVE_RENDERING.md#a-windowless-cef-view)), and presents one image into an X11 window it owns
(`Presentation::nativeTarget`). The page is transparent except where it draws.

```bash
./examples/WebFrontNativeInterface --block --capture frame.ppm   # shared GPU images: a Wayland session only
./examples/WebFrontNativeInterface --cpu                         # pixels painted in memory, then uploaded
./examples/WebFrontNativeInterface --fallback                    # shared images if possible, else the CPU path
```

| Option | Effect |
|---|---|
| `--seconds s` | Length of the run (4). |
| `--animated` | A turning square in the page: the interface is copied as it changes. |
| `--block` | Holds the page's JavaScript for one second and counts the frames presented meanwhile. |
| `--resize` | Enlarges the window during the run and checks that scene and interface follow. |
| `--popup` | Opens the page's drop-down list and checks that it is composed above the page, then leaves. |
| `--lose-device` | Has the engine's device answer that it is lost, and checks that another one composes the same page, over the same connection. |
| `--kill-gpu-process` | Kills CEF's GPU process and checks that images come again, or that the view says why not, while the scene goes on. |
| `--measure dir` | Records the run ([format](PRESENTATION_MEASURE.md#format)) instead of checking it; `<name>.run.json` counts the images of the interface the run copied. With `--engine-only` or `--inputs` (the latter on a still page only). A `--block` run needs `--seconds` above 3, or it fails: the page must stall within it. |
| `--size WxH` | The size of the window, 960x540 by default. |
| `--device name` | A Vulkan device by a part of its name; a discrete GPU by default. |
| `--capture file.ppm` | Writes the last composed image. |

The program exits with 0 when the frames were presented, a still interface was not copied again, and the composed image is
source-over of the premultiplied interface on the scene (an opaque block, a half-transparent one, an empty area);
with 1 when a check fails; with 77, and the reason, when the machine cannot do what was asked.

- **A window that is not shown**: with the first-in first-out present mode, a compositor that does not show the window
  (hidden, covered, screen off) gives no image back, and next to nothing is presented; `--block` then fails.
- **One frame at a time**: the engine takes the last complete image of the exchange, keeps it until the fence of its frame
  signalled, then gives it back. The exchange never writes a texture that is held.
- **The lent image**: `copy()` waits for the writer's implicit fence, imports the DMA-BUF, blits it into the engine's
  texture, waits for that and destroys the import before returning, so CEF reuses its resource only after the read.
- **Device**: CEF does not say which GPU it paints with. An image the engine's device cannot import is refused with the
  modifier or the reason; `--device` picks another.

Observed on an AMD Radeon AI PRO R9700 (Mesa RADV), Wayland session, the window through XWayland: both paths, no copy
while the page is still, presentation going on while JavaScript is held, and no error from the Khronos validation layer.
Under Xvfb, CI runs the uploaded path and the refusal of shared images on a software device
(`NativeRenderingInterfaceUpload`, `NativeRenderingInterfaceFallback`). Other drivers and compositors are untested; no
latency or cost is judged by the run; see [the measures](INTERFACE_TEXTURE.md#measures).

### On macOS

With CEF, the same name builds an application bundle whose Metal engine composes the page over the scene and presents the image into the
`CAMetalLayer` of its window (`MacInterfaceComposition.cpp`, `MetalInterfaceOverlay.hpp`). Its options are `--cpu`, `--fallback`, `--block`,
`--animated`, `--resize`, `--popup`, `--kill-gpu-process`, `--seconds` and `--capture`, as above, and `--no-acceleration`, which starts the
browser without its GPU: shared images are then refused with that reason, and `--fallback` takes the CPU path.

```bash
./examples/WebFrontNativeInterface.app/Contents/MacOS/WebFrontNativeInterface --block --popup --resize
```

Observed on an Apple M2 (macOS 27.2.1, scale 2), with the validation layer of Metal and no error from it: both paths, 60 frames a second, no
copy while the page is still, 42 frames presented during 0.7 s of held JavaScript, and images again after CEF's GPU process was killed. The
window gives its mouse and keyboard to the page; `--popup` goes through them with events posted to the application. The
image that is checked is the one given to the window, read back, not a capture of the screen. The four `NativeRenderingInterface*` cases of
CTest run it by hand: CI does not build CEF on macOS. The input method, the measures and the loss of the device belong to the Linux program.

### On Windows

With CEF and the Vulkan SDK, the same name builds a program whose Vulkan engine, that of Linux, composes the page over the scene and presents the
image into its window (`WinInterfaceComposition.cpp`, `VulkanD3D11Texture.hpp`). Its options are those of macOS, and `--lose-device` as on Linux.

```powershell
.\examples\WebFrontNativeInterface.exe --block --popup --resize
```

Observed on a GeForce RTX 4060 Ti (Windows 11, driver 617.42, scale 1), with the Vulkan validation layer and no error from it: both paths, no copy
while the page is still, 60 frames a second, 42 and 43 frames presented during 0.7 s of held JavaScript, the drop-down list, a new window size,
another device after a loss, and images again after CEF's GPU process was killed. Another scale was not tried. Earlier that day the desktop itself
composed 21.6 images a second, probably because the display was asleep, and the engine followed: `--block` therefore compares the frames with the
pace measured before it, which a presentation that stops with the page fails.
The same was observed on an Intel Iris Plus 655 (Windows 11, driver 31.0.101.2146, scale 1, screen at 120 Hz), also without a validation error:
60 frames a second, 42 and 43 during the held JavaScript, in three runs of each case.
The image that is checked is the one given to the window, read back. The five `NativeRenderingInterface*` cases
of CTest run it by hand: CI does not build CEF on Windows.

## What is verified

`test/unit/NativeRenderingTests.cpp`, without a GPU: the reproducible frames, the validation of the commands, the coalescing of
the telemetry, a lease held until the GPU is done, no submission after a loss, the resume on a new generation, suspension,
the close of the window, a replaced view whose queued command is dropped, and an engine that advances while the page never
answers.

`test/web/NativeSceneStage.cpp`, one source in a real window of each system: the frame of the engine against the reference ray
tracer, what the window composites against the scene the engine showed, before and after a resize, beside the page and under it, the glass that follows
the panel as it closes and opens, a command of the page and one refused, the full screen button (Windows, and Wayland on Linux), a lost surface and a close with frames in
flight. The macOS cases of the page over the scene and of its glass are skipped, as the overlay is refused there.

These tests measure no real presentation, display rate or latency: the campaigns run by hand on 60 Hz screens do, and
[the matrix](NATIVE_RENDERING_MATRIX.md#displayed-cadence-and-latency) gathers their figures. The latency from a system input to the
display is **not measured**.
