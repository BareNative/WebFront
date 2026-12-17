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
| Machine | Windows 11, RTX 4060 Ti, one ~59 Hz monitor at 96 dpi | Apple M2, macOS 27, built-in 60 Hz Retina screen | AMD Radeon AI PRO R9700, GNOME 50, 60 Hz; Xvfb and lavapipe in CI |
| Engine of the example | CPU ray tracing, Vulkan swapchain | CPU ray tracing, Metal | Vulkan compute shader, DMA-BUF images or pixels |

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
| `page` (HUD) | simulated: posted messages | refused with the overlay | demonstrated with XTest events under Xvfb; not with real events on Wayland |
| `regions` (HUD) | simulated: posted messages | refused with the overlay; simulated with the tests' setting | simulated: XTest on a private X server |

Touch, pen, software keyboard, input method and screen reader on a device: **not tested** anywhere
([qualification scenario](INPUT_DEVICE_QUALIFICATION.md)).

## Behaviour

| | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Resize | demonstrated | demonstrated | demonstrated |
| Page script blocked for 1 s, panel | the engine keeps completing frames (a count, not a display) | demonstrated: 50 to 56 frames displayed during the second | not tested |
| Page script blocked for 1 s, HUD | the engine keeps completing frames | only with the tests' setting | demonstrated: the engine presents and GTK shows new images |
| Minimised or hidden | demonstrated: not presentable, borrows refused, same generation on return | demonstrated: about 1 s without a new frame for a window miniaturized about 1 s, then presentation resumes | not tested |
| Move to another screen, monitor removed | not tested | not tested (one screen; the test follows a move only where a second screen exists) | not tested |
| Scale other than 1 | not tested | demonstrated (Retina, 2) | not tested |

## Displayed cadence and latency

Only times that observe the display count here. A count of frames completed by the GPU is not one.

| | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Source of the display times | none: the window has no `--report` | `MTLDrawable.presentedTime` | `wp_presentation` (Wayland), `_NET_WM_FRAME_TIMINGS` (Xwayland) |
| Layouts measured at 60 Hz | none | panel | panel, static HUD, animated HUD |
| Interval, p50 / p99 | not measured | 16.67 / 33.33 ms | 16.67 / 16.67 to 50.00 ms ([table](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen)) |
| Input to display | not measured | camera change posted to the controls: p50 50 to 53 ms; no system event | not measured |
| 240 Hz | not measured | not measured | not measured |
| Engine alone (`engine-only`) | not offered by the window | not offered by the window | not offered by the window |

The `engine-only` mode exists in the [bench](PRESENTATION_MEASURE.md#the-bench), on the test host with the engine that draws nothing: it
checks the protocol and says nothing of a display.

### The gap to 4.17 ms

Two different things, not to be confused:

- **Not measurable here.** No machine used so far has a 240 Hz screen: whether any path displays 240 frames a second is unknown,
  on every system.
- **Not reached.** On the Apple M2, the example's engine asked for 240 Hz still produced a frame every 16.7 ms (p50): the
  60 Hz screen paces the drawables, so this run alone does not say what the engine could do. Its CPU time does: at 60 frames a
  second the process used 6.4 to 6.9 cores, about 106 to 115 core-milliseconds a frame, where 8 cores have 33 in 4.17 ms. The
  CPU ray tracer at 1480 x 1280 therefore cannot hold 240 Hz on this machine, whatever its screen; a GPU shader is needed
  there. For the Windows engine (CPU) and the Linux one (GPU compute) nothing was measured against this budget.

## What remains before a cadence can be claimed

1. A campaign on a physical 240 Hz screen, with the commands of the [Linux](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen) or
   [macOS](NATIVE_RENDERING_MACOS.md#measuring-the-window) guide and `--rate 240`.
2. Display times for the Windows window (DXGI frame statistics or PresentMon), then its campaign.
3. A GPU engine on macOS and Windows.
4. A move between screens, different scales and a real X11 session.
5. Latency from a system input to the display ([routing paths](INPUT_ROUTING_MEASURE.md) stop at the GPU completion).

No threshold of hardware is imposed on the generic CI.
