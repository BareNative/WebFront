# The interface as a texture: what is supported, what it costs, when to choose it

[Back to native rendering](NATIVE_RENDERING.md) · [the example](NATIVE_RENDERING_EXAMPLE.md) · [CEF off-screen](CEF_OFFSCREEN.md)

With `Composition::uiTexture` or `uiTextureUpload`, a windowless CEF view paints the page and the application's engine
composes it into its own final image ([the adapter](NATIVE_RENDERING.md#a-windowless-cef-view), epic #903).

## Before you choose CEF

> **CEF is a last resort.** Start with the native window and the web engine of the system, over the scene or beside it
> ([which layout to choose](NATIVE_RENDERING.md#which-layout-to-choose)). CEF adds a download of 300 to 900 MB, which the
> application then ships and keeps up to date, and no screen reader reaches a page painted this way. A missing system package
> is no reason to choose it: install it.

Only these needs justify it:

- the interface must be **inside the image of the engine**: placed in the 3D scene, transformed or lit with it, or captured with
  it in one pass;
- the presentation must stay **one image whose pace the engine owns**, with no composition by the desktop.

Write the need in the configuration: `-DWEBFRONT_EMBED_CEF=ON -DWEBFRONT_CEF_REASON="..."`. Without a reason, CMake warns
before the download.

## What is supported

| System, API | Shared images (`uiTexture`) | Uploaded pixels (`uiTextureUpload`) |
|---|---|---|
| Linux, Wayland session, DMA-BUF to Vulkan, AMD RADV | **supported** | **supported** |
| Linux, X11 (Xvfb included) | refused, not offered | **supported** (run under Xvfb) |
| Linux, NVIDIA or Intel drivers, two GPUs | untested; offered only after [the proof](NATIVE_RENDERING.md#shared-images-by-system-and-api) | untested |
| Windows (D3D11), macOS (IOSurface) | untested, not offered | not built nor run with CEF |

The causes are in [the verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api). Limits of
[input](NATIVE_RENDERING.md#inputs-of-a-windowless-view) (no real device; IBus is the only input method tried) and of
[accessibility](NATIVE_RENDERING.md#accessibility-of-a-windowless-view) (**no screen reader reaches the page**) apply to
both paths.

## Choosing between a texture and a native overlay

| You need | Choose |
|---|---|
| Nothing below in particular | **the web view of the system**: a [proven overlay](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene), or the page beside the scene |
| A screen reader, the system's input method and gestures without a relay of your own | the web view of the system |
| Windows or macOS | the web view of the system: the texture is not offered there |
| The interface in the engine's own image (capture, 3D placement, one presentation whose pace the engine owns), on Linux | the texture, [at the cost of CEF](#before-you-choose-cef); on X11, uploaded pixels only |

**The native overlay was not compared here.** On Linux it is the WebKitGTK window, with another engine and no recorder of
this form; on the day of the campaign the screen was locked, the overlay could not prove itself on that session, and its
run under a headless compositor did not finish. Its own figures are in
[cadence on a real screen](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen) and are not comparable with those below.

## Measures

2026-12-17. AMD Ryzen 9 3900X, AMD Radeon AI PRO R9700, Mesa 26.2.4 RADV, Linux 7.0.0 (Ubuntu 26.04), Wayland session
with the X11 window through XWayland, 960 x 540, a frame every 16.67 ms, 10 s after a warm-up, three runs of each mode;
the table gives the median of the three. Load average of the machine between 3.2 and 14.6, from other work.

**The screen was locked and off.** Nothing here observes a display: the last stage is the GPU saying the frame is done.
The first-in first-out present mode gives next to no image back in that state, so the runs forced mailbox.

```bash
for mode in --engine-only "" --animated --inputs --block --cpu "--cpu --animated" "--cpu --inputs"; do
  MESA_VK_WSI_PRESENT_MODE=mailbox ./examples/WebFrontNativeInterface $mode --seconds 10 --measure results/1
done
```

| Mode | Images of the interface copied in 600 frames | Interval between frames p50 / p95 / p99 (ms) | Submission to GPU done p50 / p95 (ms) | CPU (% of one core, all processes) | GPU busy (%, the only GPU, everyone's use) | Memory (MiB, PSS) |
|---|---|---|---|---|---|---|
| Engine only (view open, not composed) | 0 | 16.67 / 16.79 / 16.90 | 0.32 / 0.47 | 4.0 | 5.4 | 416 |
| Shared, still | 0 | 16.67 / 16.80 / 17.05 | 0.26 / 0.41 | 3.6 | 5.1 | 415 |
| Shared, animated | 601 | 16.67 / 16.79 / 16.98 | 0.26 / 0.39 | 13.4 | 6.2 | 417 |
| Shared, a key every 250 ms | 40 | 16.67 / 16.80 / 16.97 | 0.27 / 0.40 | 5.3 | 5.1 | 417 |
| Shared, JavaScript blocked for 1 s | 0 | 16.67 / 16.82 / 16.94 | 0.26 / 0.43 | 13.5 | 4.9 | 425 |
| Uploaded, still | 1 | 16.67 / 16.80 / 17.21 | 0.29 / 0.50 | 3.9 | 5.2 | 377 |
| Uploaded, animated | 601 | 16.67 / 16.79 / 16.93 | 0.27 / 0.40 | 10.2 | 6.5 | 378 |
| Uploaded, a key every 250 ms | 41 | 16.67 / 16.79 / 17.09 | 0.26 / 0.42 | 5.2 | 5.0 | 378 |

- None of the 24 runs missed an interval (longer than 1.5 periods) or a frame.
- **Input to frame**, from the key given to the view to the GPU done with the first frame that shows the new image, p50 and
  p95 of each of the three runs: shared 15 / 20, 17 / 18, 11 / 15 ms; uploaded 17 / 18, 13 / 14, 17 / 18 ms. About one
  frame: the p50 moves with where the key falls in the engine's period. The screen's own delay is not in it. A key given while an earlier one still waits for its image is
  not timed, and the run prints how many; there was none.
- At this size the shared path is **not cheaper** than the upload: the browser paints on the GPU, and the processes use
  more processor and about 40 MiB more. Larger views and faster animations were not measured.
- The copies of one run are counted by the exchange; the uploaded still run's one is a paint that came after the warm-up.
- No latency or load threshold is checked by CI. Under Xvfb, CI runs the paths (`NativeRenderingInterface*`), not measures.

## The epic's criteria

| Criterion of #903 | Evidence |
|---|---|
| A runnable example composes scene and interface in one image on an accelerated configuration | `WebFrontNativeInterface` on the supported pair above ([example](NATIVE_RENDERING_EXAMPLE.md#scene-and-interface-in-one-gpu-frame)) |
| A still interface causes no new texture copy per native frame | 0 copies over 600 frames, shared, and the example's own check |
| Late callbacks | a publication of an ended view or old size is refused without a copy (unit tests of the exchange); replaced view and dead page in `CEFOffscreen` |
| No acceleration | `CEFOffscreen`, `CEFOffscreen-x11`, `NativeRenderingInterfaceFallback` |
| Drop-down lists | `CEFOffscreenRendering`; the example's `--popup` on the GPU |
| Blocked JavaScript | about 600 frames with no missed interval while the page was held; the example's `--block` |
| Real CEF tests and the suite without CEF | `web-integration` and the desktop jobs of CI |
| Xvfb apart from physical GPU | the table above is a physical GPU; CI is Xvfb and software rendering |
