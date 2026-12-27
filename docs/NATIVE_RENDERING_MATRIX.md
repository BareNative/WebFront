# Native rendering: what is demonstrated, refused and not tested

[Back to native rendering](NATIVE_RENDERING.md) · [presentation measure](PRESENTATION_MEASURE.md)

The state of each configuration of the panel and of the HUD on the three desktop adapters (#932), from the runs that the guide of
each records. **No configuration is qualified at 240 displayed frames a second**: no campaign has run on a 240 Hz screen.

| Word | Meaning |
| --- | --- |
| **demonstrated** | observed on a real window with the real web view, on the machine named below |
| **refused** | the adapter does not offer it and says why; a test checks the refusal |
| **simulated** | checked with injected or posted events, or on a double: not with the device |
| **not offered** | the adapter or the example has no such path |
| **not tested** | nothing was run |

| | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Guide | [Windows](NATIVE_RENDERING_WINDOWS.md), [overlay](NATIVE_RENDERING_WINDOWS_OVERLAY.md) | [macOS](NATIVE_RENDERING_MACOS.md), [overlay](NATIVE_RENDERING_MACOS_OVERLAY.md) | [Linux](NATIVE_RENDERING_LINUX.md) |
| Machine | Windows 11, RTX 4060 Ti, one 59.9 Hz monitor at 96 dpi | Apple M2, macOS 27, built-in 60 Hz Retina screen | AMD Radeon AI PRO R9700, GNOME 50, 60 Hz; Xvfb and lavapipe in CI |
| Engine of the example | Vulkan compute shader, swapchain (CPU ray tracing with `--cpu`) | Metal compute shader (CPU ray tracing with `--cpu`) | Vulkan compute shader, DMA-BUF images or pixels |

The page and the scene in the [common window](NATIVE_RENDERING.md#one-window-for-the-three-systems) take the same adapters: what it
offers on a system is what this table says of it, the panel everywhere and the HUD where the overlay is demonstrated.
`WebFrontNativeRendering --window` runs it; the campaigns below ran the measured stage of each system.

## Configurations

A configuration is a composition, a presentation and an input routing (`Capabilities.hpp`). `uiTexture` is offered by no adapter
(#903).

| Composition, presentation | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Panel (`adjacentViewport`), `nativeTarget` | demonstrated | demonstrated | not offered: the window is an image sink |
| Panel, `imageImport` | not offered | not offered | demonstrated once validated on the display (AMD, lavapipe); refused with the Cairo renderer |
| Panel, `cpuImageCopy` | not offered | not offered | demonstrated, only when asked for |
| HUD (`overlay`), `nativeTarget` | demonstrated after `qualifyOverlay()`; refused with an opaque page background | **refused**: the public API leaves a WKWebView opaque. Demonstrated only with the tests' non-public setting, which the product does not use | not offered |
| HUD, `imageImport` or `cpuImageCopy` | not offered | not offered | demonstrated after `qualifyOverlay()` (Wayland, Xvfb); refused otherwise |

**Fallbacks.** A window whose overlay is refused offers nothing for it; the panel is negotiated only when the application lists it
(`--panel-fallback` in the Linux example). No adapter falls back by itself, and `cpuImageCopy` is never chosen unasked.

| Input routing | Windows | macOS | Linux |
| --- | --- | --- | --- |
| `toolkit` (panel) | demonstrated (click) | demonstrated (click) | demonstrated |
| `page` (HUD) | simulated: posted messages | refused with the overlay | simulated: XTest under Xvfb, and the events of a headless GNOME Shell under Wayland |
| `regions` (HUD) | simulated: posted messages | refused with the overlay; simulated with the tests' setting | simulated: XTest under Xvfb, and the events of a headless GNOME Shell under Wayland |

Touch, pen, software keyboard, input method and screen reader on a device: **not tested** anywhere
([qualification scenario](INPUT_DEVICE_QUALIFICATION.md)). On Linux, fingers, an input method, a drag and drop and the accessibility
tree are simulated by a headless GNOME Shell ([the cases](NATIVE_RENDERING_LINUX.md#routing-by-regions)).

## Behaviour

| | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Resize | demonstrated | demonstrated | demonstrated |
| Page script blocked for 1 s, panel | demonstrated: 60 frames reached the desktop during the second | demonstrated: 60 frames displayed during the second (50 to 56 with the CPU engine) | not tested |
| Page script blocked for 1 s, HUD | the engine keeps completing frames | only with the tests' setting | demonstrated: the engine presents and GTK shows new images |
| Minimised or hidden | demonstrated: not presentable, borrows refused, same generation on return; 1.1 to 1.2 s without a new frame for a window minimized about 1 s | demonstrated: 0.5 s without a new frame (about 1 s with the CPU engine) for a window miniaturized about 1 s, then presentation resumes | not tested |
| Move to another screen, monitor removed | not tested | not tested (one screen; the test follows a move only where a second screen exists) | not tested |
| Scale other than 1 | not tested | demonstrated (Retina, 2) | not tested |

## Displayed cadence and latency

Only times that observe the display count here. A count of frames completed by the GPU is not one.

| | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Source of the display times | DXGI desktop duplication: the time of the composition, not of the scan out | `MTLDrawable.presentedTime` | `wp_presentation` (Wayland), `_NET_WM_FRAME_TIMINGS` (Xwayland) |
| Layouts measured at 60 Hz | panel | panel | panel, static HUD, animated HUD |
| Interval, p50 / p99 | 16.7 / 19.0 to 21.3 ms (16.7 / 35 to 43 ms with the CPU engine; [table](NATIVE_RENDERING_WINDOWS.md#campaign-on-a-real-screen)) | 16.67 / 16.67 ms (16.67 / 33.33 ms with the CPU engine, loaded machine) | 16.67 / 16.67 to 50.00 ms ([table](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen)) |
| Input to display | camera change posted to the controls: p50 64 to 93 ms (24 to 29 ms at 30 frames a second); no system event | camera change posted to the controls: p50 56 to 67 ms (50 to 53 ms with the CPU engine); no system event | not measured |
| 240 Hz | not measured | not measured | not measured |
| Engine alone (`engine-only`) | not offered by the window | not offered by the window | not offered by the window |

The `engine-only` mode exists in the [bench](PRESENTATION_MEASURE.md#the-bench), on the test host with the engine that draws nothing: it
checks the protocol and says nothing of a display.

### The gap to 4.17 ms

Two different things, not to be confused:

- **Not measurable here.** No machine used so far has a 240 Hz screen: whether any path displays 240 frames a second is unknown,
  on every system.
- **On the Apple M2**, at load 1 the compute shader and the copy to the drawable take 1.4 ms of GPU time a frame (p50; p99 1.7 to
  1.9 ms, one frame at 6.5 ms), within the 4.17 ms budget. This is a time of execution measured at 60 frames a second, **not a
  displayed rate**: it leaves out the CPU's part of a frame and the presentation, and says nothing of the GPU's behaviour at four
  times that rate. Asked for 240 Hz, the engine still showed 60: the screen paces the drawables.
- **On the RTX 4060 Ti**, at load 1 the compute shader and the copy take 0.5 ms of GPU time a frame (p50; p99 2.2 to 2.8 ms,
  maximum 3.9 ms), within the budget; at load 8 they take 5.6 to 6.3 ms (p50), **beyond it**, while 60 frames a second are still
  displayed. These are execution times measured at 60 frames a second, with the clocks the driver chose for that pace.
- **Not reached** under load on the Apple M2: at load 8 (glass ball, eight passes) a frame takes about 92 ms of GPU time and 18 are displayed a
  second. The CPU ray tracing (`--cpu`) is far from the budget at load 1: at 60 frames a second the process used 6.4 to 6.9 of
  8 cores.

For the Linux engine (GPU compute) nothing was measured against this budget.

## What remains before a cadence can be claimed

1. A campaign on a physical 240 Hz screen, with the commands of the [Linux](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen),
   [macOS](NATIVE_RENDERING_MACOS.md#measuring-the-window) or [Windows](NATIVE_RENDERING_WINDOWS.md#measuring-the-window) guide and
   `--rate 240`.
2. On Windows, a check of the composition times against what the screen shows (PresentMon, or an external capture).
3. A move between screens, different scales and a real X11 session.
4. Latency from a system input to the display ([routing paths](INPUT_ROUTING_MEASURE.md) stop at the GPU completion, or at the paint of GTK).

No threshold of hardware is imposed on the generic CI.
