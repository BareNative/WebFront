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

This build runs on the host of the test component and on `SimulatedEngine`, which draws nothing: it exercises the
attachment, the pacing and the lifecycle of the surface, and prints how many frames each mode submitted. The real engines
(Vulkan, Metal, Direct3D) come with the adapters of #901, which supply their own container; the scene, the commands and the
presenter below are shared by all of them.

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

An engine implements one function, `Engine::submit(frame, target, done)`; `done` runs exactly once, on any thread, when the
GPU and the presentation are finished with `target`.

## The commands and the telemetry

`SceneUI.hpp`: `scene.camera`, `scene.load`, `scene.mode`, `scene.pause` and `scene.attach` are `cppFunction`s that take the
calling `UI`. Each command is **checked at once** (an out-of-range value rejects the page's Promise), then carried out on the
interface thread by `Session::defer(ui.viewGrant(), ...)`: a command of a view that was replaced, whose proof was revoked or
whose connection closed is dropped. The page's `call()` settles every Promise with a failure handler, so no rejection is left
unhandled.

The engine tells the page about itself in one coalesced message, `nativeScene.onTelemetry(...)`, at most ten times a second,
the last value winning. It is a fire-and-forget call from C++ to JavaScript: an engine whose page never answers keeps
presenting.

On Linux, `--window` is the GTK 4 window of [the Linux adapter](NATIVE_RENDERING_LINUX.md#the-examples-engine-and-window), the
page in its WebKitGTK view, and `VulkanDmabufEngine`, which ray traces the scene in a compute shader and hands the window
DMA-BUF images (or pixels, with `--cpu-copy`). `--mode static-hud` or `animated-hud` puts the page over the scene, where the
window proves it can.
On macOS, `--window` is the real stage: the AppKit window of [the macOS adapter](NATIVE_RENDERING_MACOS.md), the page of the commands
served to its web view, and `MetalEngine`, which presents the scene into the window's `CAMetalLayer`.
On Windows, `--window` is the Win32 window of [the Windows adapter](NATIVE_RENDERING_WINDOWS.md), the same page in its WebView2, and `VulkanEngine`,
which presents the scene through a swapchain made on the HWND that the window lends.

The executable of this example is, without `--window`, the headless loop: it runs the engine on the simulated host in each layout and prints what the
presenter did. It does not serve `scenePage` itself, because it has no window to put a web view in. The path that a web view
takes (`install()`, the page's commands, the telemetry to the attached view, the refusal of a view that was replaced) is
exercised by `NativeRenderingTests.cpp` against a real `WebFront` application and the session of the simulated host; an
application with a real container (an adapter of #901) calls `install()` and serves `scenePage` as that test does. The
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

## What is verified

`test/unit/NativeRenderingTests.cpp`, without a GPU: the reproducible frames, the validation of the commands, the coalescing of
the telemetry, a lease held until the GPU is done, no submission after a loss, the resume on a new generation, suspension,
the close of the window, a replaced view whose queued command is dropped, and an engine that advances while the page never
answers. Real presentation, display rate and input latency are **not measured** here: see [#925](https://github.com/BareNative/WebFront/issues/925).
