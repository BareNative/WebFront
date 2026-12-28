# Native rendering on macOS: AppKit, Metal and WKWebView

[Back to native rendering](NATIVE_RENDERING.md)

`include/webfront/frontend/WKWebViewSurface.hpp` is the macOS adapter of the [native rendering contract](NATIVE_RENDERING.md)
(ADR-031, #928). It is a `DesktopContainer`: an `NSWindow` whose content view holds two sibling AppKit views on the main
thread, a **scene view** whose layer is a `CAMetalLayer` that the window owns, and the `WKWebView` that the session mounts
beside it. It is built with `WEBFRONT_EMBED_WKWEBVIEW=ON` (macOS 13.3 or later) and, for its test and example,
`WEBFRONT_ENABLE_NATIVE_RENDERING=ON`.

Like the WKWebView frontend it drives Cocoa through the Objective-C runtime: no `.mm` file, no Cocoa or Metal header, nothing
to link. Metal and QuartzCore are loaded with `dlopen`; the only Metal call the adapter makes is
`MTLCreateSystemDefaultDevice`, to give the layer its device.

```cpp
using namespace webfront::frontend::cocoasurface;
auto window = Window::create();          // main thread; throws without a WindowServer session. orUnavailable() offers nothing and says why
window->show();
auto attachment = webfront::graphics::attachDesktop(window->interfaceLoop().executor(), window, options);
// ... the engine borrows the layer, presents Metal drawables into it, and gives every lease back ...
window->runUntilClosed();                // returns once the window closed; the application then waits for its engines:
session->awaitIdle(5s);                  // the window never stops a loop that borrows still need
```

`pump()` / `pumpFor()` turn the AppKit loop for a program that has none. The window also reacts to AppKit's own notifications
(resize, screen, scale, occlusion, close), so an application that runs `[NSApp run]` itself should publish geometry without
them; that case is **not covered by a test**.

## What the surface is

The window lends a surface of kind `SurfaceKind::cocoaLayer` whose handle is the `CAMetalLayer*`. The layer has the window's
`MTLDevice` (the system default), the pixel format `BGRA8Unorm`, `framebufferOnly = NO` (an engine may copy into its drawables)
and a drawable size that follows the scene view: its size in points times the backing scale factor of the window. The engine
creates its own `MTLCommandQueue` from `[layer device]`, asks the layer for drawables, presents them, and gives the lease back
**after the last command that uses a drawable completed**, not after it was committed.

| Configuration offered | When |
| --- | --- |
| adjacent viewport, native target, toolkit input | always, on a machine with a Metal device |
| anything else | never: no `imageImport`, no `cpuImageCopy`, no overlay (the page over the scene is #929) |

A machine with no Metal device, or a window created with `Options::withoutMetal`, offers nothing and says why
(`offer().unavailable`); `negotiate()` and a refused attachment carry that sentence. The application lists its fallbacks
explicitly, as the contract requires.

A generation is one `CAMetalLayer`. Its native reference is held by the surface until `release` runs (exactly once, on the
main thread, after the revocation and the last borrow), so an engine that still holds a lease when the window closes keeps a
valid layer until it returns it. A lost target (`dropTarget()`: the layer or the device went away) revokes the generation and
makes a new layer, of a new generation, at the next turn.

## Geometry

Published by revision from what AppKit reports, and only when it changed: the size of the scene view in points, the backing scale
factor of its window (Retina), whether the window is visible (shown, not miniaturized, and `occlusionState` says visible), and the
maximum refresh rate of its screen (`NSScreen.maximumFramesPerSecond`). A resize, a change of scale or of screen, an occlusion and
a miniaturization each republish it; the layer's frame, its `contentsScale` and its drawable size follow. A scene of zero width or
height is not presentable: borrows are refused as `notPresentable`, the layer keeps its last non-zero drawable size (Metal gives no
drawable for zero pixels) and the same generation presents again once the scene has a size.

The web view is a column of `Options::panelWidth` points beside the scene; the scene takes the rest. Both are laid out on every
resize of the window.

## Window controls

The [services common to the desktop adapters](NATIVE_RENDERING.md#window-services), on the main thread:

- `setFullscreen()` is a request: AppKit moves the window to a Space of its own with an animation, and `isFullscreen()` and the
  geometry follow. AppKit ignores a request made during that animation: the window keeps the last one and makes it when the
  animation ends.
- `Options::darkTheme` is the `NSAppearance` of the window, title bar and views included.
- `renderContent()` reads the image the window server composites (`CGWindowListCreateImage`, looked up at run time). Apple
  deprecates it for ScreenCaptureKit, which asks the user for permission: a system that no longer gives a process the image of
  its own window is a refusal with that reason, never a picture without the scene. A discreet window is refused too.

## The web view

The view the session mounts loads the URL of the session after the application's content policy admitted it, and every later
navigation is judged by the same policy (`BoundContentPolicy::allowsNavigation`); a page cannot open another window. It has a data
store of its own, in memory, so what a page keeps reaches neither a profile nor the application's WKWebView frontend. The proof of
the view (`viewLaunchScript`) runs at the start of each of its documents, which is what lets `ui.viewGrant()` tell the view of a
session from any other connection.

## The example

```bash
cmake -S . -B build -DWEBFRONT_EMBED_WKWEBVIEW=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --target WebFrontNativeRendering
./build/examples/WebFrontNativeRendering --window --seconds 10      # --seconds 0: until the window is closed
```

`--window` opens the [stage common to the three systems](NATIVE_RENDERING_EXAMPLE.md#the-window), whose engine gives its images to
[`MetalPresenter`](NATIVE_RENDERING.md#presenting-from-metal). With `--report` or `--cpu` it runs the macOS stage of the measures
(`MacWindow.hpp`): the same page beside the scene, and the Boing Ball presented by `MetalEngine` itself
(`examples/native-rendering/MetalEngine.hpp`). A compute shader (`MetalShader.hpp`, the Metal port of `BoingScene.comp`, compiled
by the engine at run time) ray traces the frame at the drawable size into a private buffer of the GPU, and a blit command of the
same command buffer copies it into the drawable, which that buffer presents: no pixel is read or written by the CPU. `--cpu` ray
traces on the CPU instead (`boing::pixel`, as in the host-loop example) and keeps the same blit and presentation. The load of the
scene is how many times the shading is done. A device that cannot compile the shader fails its frames with the reason: the engine
never changes to the CPU by itself.

## Measuring the window

```bash
WEBFRONT_DISPLAY_KIND=physical ./build/examples/WebFrontNativeRendering --window --report --seconds 10 --output out
```

`--report` measures `--seconds` (3 or more) after a warm-up of one second and prints, for the frames of that window, the intervals
of production, submission, command buffer completion and **display** (`MTLDrawable.presentedTime`, "when the drawable was displayed
onscreen", taken as the compositor's feedback of the [protocol](PRESENTATION_MEASURE.md) and converted from `mach_absolute_time` to
the engine's clock), the displayed rate, the latency from a camera change to the first displayed frame made with it, the CPU time of
the process, the time the GPU ran each command buffer (`GPUStartTime` to `GPUEndTime`) and the longest time without a new frame on
the display. `--output` writes `panel.json` and `panel.csv`. `--block-js`
makes the page's script loop for one second in the middle of the window, `--minimize` miniaturizes the window for one second, and
`--change-screen` puts it on another screen for one second, then back (77 with one screen); one at a time. Each says how many
frames the display showed meanwhile.

The camera change is posted to the controls of the scene, not injected as an event of the system: the latency is what the scene and
the display add, not that of an input. While it measures, the window floats above the others on every Space. The summary counts the
looks at which AppKit still called it unseen (another window, a sleeping display, a screen saver): **discard a run where that count is
not zero**. A run where no window can be seen from the start ends with status 77.

### A campaign on a 60 Hz screen

This campaign ran the CPU ray tracing (`--cpu`), before the compute shader; [the next one](#the-compute-shader) ran the shader.

Apple M2 (8 cores), macOS 27.2.1, the built-in 60 Hz Retina screen, panel layout, scene of 1480 x 1280 pixels, load 1, on a machine
with other work (1 min load average 7 to 16). Runs of 10 s, five of each of the first three scenarios, interleaved, then three
asking for 240 Hz; no run had the window unseen. Ranges over the runs:

| Scenario | Displayed rate | Display interval p50 / p99 | Camera change to display, p50 / p99 |
| --- | --- | --- | --- |
| steady | 56.9 to 59.2 Hz | 16.67 / 33.33 ms | 50 to 53 / 66 to 70 ms |
| page script blocked 1 s | 54.3 to 59.0 Hz | 16.67 / 33.33 ms | 50 to 53 / 64 to 73 ms |
| window miniaturized 1 s | 48.4 to 53.5 Hz | 16.67 / 33.33 ms | 49 to 55 / 950 to 1085 ms |
| `--rate 240` | 60.0 Hz | 16.67 / 16.67 ms | 70 to 72 / 81 ms |

With the script blocked, 50 to 56 frames were displayed during that second and the longest time without a new frame stayed 33 ms, as
in the steady runs. Miniaturized, 30 to 35 frames were still displayed while the window left the screen, the longest time without one
was about 1 s, and presentation resumed. The samples' summaries are in
[`benchmarks/macos-native-rendering-screen-2026-12-17.json`](benchmarks/macos-native-rendering-screen-2026-12-17.json). The figures
say nothing above 60 Hz: see [the matrix](NATIVE_RENDERING_MATRIX.md#the-gap-to-833-ms).

### The compute shader

The same machine, screen and scene (1480 x 1280) with the compute shader, idle this time (1 min load average 2.5 to 3.1): three
runs of 10 s of each scenario, interleaved; no run had the window unseen. Ranges over the runs:

| Scenario | Displayed rate | Display interval p50 / p99 | Camera change to display, p50 / p99 | GPU time of a frame, p50 / p99 |
| --- | --- | --- | --- | --- |
| steady | 59.9 Hz | 16.67 / 16.67 ms | 56 to 67 / 66 to 80 ms | 1.40 to 1.42 / 1.75 to 1.88 ms |
| page script blocked 1 s | 59.9 to 60.0 Hz | 16.67 / 16.67 ms | 53 to 61 / 64 to 76 ms | 1.35 to 1.41 / 1.71 to 1.90 ms |
| window miniaturized 1 s | 53.4 to 54.1 Hz | 16.67 / 16.67 ms | 68 to 70 / 899 to 1052 ms | 1.42 / 1.84 to 1.95 ms |
| `--rate 240` | 59.8 to 60.0 Hz | 16.67 / 16.67 ms | 73 to 88 / 81 to 97 ms | 1.41 to 1.42 / 1.69 to 1.81 ms |
| `--load 8` (glass ball, eight passes) | 18.2 to 18.7 Hz | 50 to 67 / 100 ms | 162 to 178 / 226 to 231 ms | 91 to 92 / 133 to 146 ms |

The GPU time is `GPUStartTime` to `GPUEndTime` of the command buffer (shader and copy to the drawable); the longest one seen at
load 1 was 6.5 ms. With the script blocked, 60 frames were displayed during that second. Miniaturized, 35 or 36 frames were still
displayed and the longest time without a new one was about 0.5 s. The process used 16 to 18 % of one core at load 1; the CPU campaign above ran on a
loaded machine, so the two do not compare run for run. The latency from a camera change is not lower than with the CPU ray tracing;
this campaign does not say why. Summaries:
[`benchmarks/macos-native-rendering-gpu-2026-12-17.json`](benchmarks/macos-native-rendering-gpu-2026-12-17.json).

## The overlay

The page over the scene is **not offered** on the system measured: the public API leaves a WKWebView opaque. The window refuses it
with the measure, and the panel is the explicit fallback ([NATIVE_RENDERING_MACOS_OVERLAY](NATIVE_RENDERING_MACOS_OVERLAY.md)).

## Vulkan

A Vulkan engine on macOS (MoltenVK) would take the same `CAMetalLayer*` as its `VkSurfaceKHR` (`VK_EXT_metal_surface`), so the
adapter does not stand in its way: it needs nothing but the layer. It is not required, not tested here and not a supported path;
Metal is the one this repository validates.

## What was validated

Machine: Apple M2, macOS 27, Retina (scale 2), one screen; the tests in `test/web/WKWebViewSurface.cpp`, each a real window with
a real `CAMetalLayer`, the real `WKWebView`, and the real Metal engine where a frame is needed.

| Mode (`ctest -R WKWebViewSurface`) | What it proves |
| --- | --- |
| `conformance` | the fixture of the desktop adapters: deferred creation, refusal and recovery, loss of the target, resize, closing during a borrow, two windows |
| `gpu-frame` | what the compute shader draws is what `boing::pixel()` computes, for the opaque ball and for the glass one under load |
| `present-cpu` | as `present`, with the CPU ray tracing |
| `present` | 12 frames of the example engine complete on the GPU and the display takes them (the layer's presented handler sees a presentation time); the drawable size is the scene in pixels |
| `resize` | the panel keeps its width, the scene takes the rest, the geometry is republished at each size, the drawable follows, a frame goes to the new size, the page is laid out in the panel (`innerWidth`) |
| `zero-size` | a scene of no width is not presentable, borrows are refused for that reason, the generation survives, the drawable is never given zero pixels |
| `close-in-flight` | a command that waits on the GPU (an `MTLSharedEvent` the test signals) is in flight when the window closes: the lease stops being current, the session detaches, the layer is **not** released and `awaitIdle` times out; once the command completes the layer is released exactly once and everything is returned |
| `target-lost` | the lease of a lost layer stops being current, the layer is released only after its command, a new generation presents |
| `page` | a click delivered to the panel reaches the page; a navigation outside the application's origin is refused |
| `scale` | the geometry carries the backing scale factor, an unchanged geometry is not republished, a move to another screen keeps the surface and publishes the scale and the refresh rate found there, where a second screen exists (**not exercised on this machine: one screen**) |
| `command` | the page of the example, served by a real WebFront application to the web view the window mounted, proves it is that view and sets the camera of the controls (the Boing Ball scene has a fixed camera in every engine of the example: the sliders change the controls, not the image); a value out of range rejects the page's Promise and changes nothing |
| `absent` | no Metal device: the window offers nothing and says so, `negotiate()` carries the sentence, the attachment fails as a refusal of the capabilities |

`NativeRenderingWindow` runs the example for three seconds: a 3 s run presented 162 frames, 160 of them shown by the display at
60 Hz.

A session whose screen is locked or whose display sleeps shows no window: AppKit reports the window occluded and the display takes
no frame. The adapter then offers no surface, as it should. The tests and the example detect that session, make the window count
as visible (`Options::ignoreOcclusion`) and **say that the display took no frame**: every mode except the displayed-frame count of
`present` is verified in such a session, and that count is checked only where the screen is unlocked.

What this does not prove:

- The figures of the tests above are counts, not a latency or a displayed rate: those are the subject of
  [Measuring the window](#measuring-the-window).
- A move between two screens, a change of scale by the system and a display with a refresh rate other than 60 Hz.
- What each configuration has and has not shown, on the three systems: [the matrix](NATIVE_RENDERING_MATRIX.md).
- A real Vulkan engine (see above), the compute shader on a GPU other than the Apple M2 and the CI's virtual one, and the sandbox of a distributed macOS application.
