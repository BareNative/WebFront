# The interface as a texture: what is supported, what it costs, when to choose it

[Back to native rendering](NATIVE_RENDERING.md) · [the example](NATIVE_RENDERING_EXAMPLE.md) · [CEF off-screen](CEF_OFFSCREEN.md)

With `Composition::uiTexture` or `uiTextureUpload`, a windowless CEF view paints the page and the application's engine
composes it into its own final image ([the adapter](NATIVE_RENDERING.md#a-windowless-cef-view), epic #903).

## What is supported

| System, API | Shared images (`uiTexture`) | Uploaded pixels (`uiTextureUpload`) |
|---|---|---|
| Linux, Wayland session, DMA-BUF to Vulkan, AMD RADV | **supported** | **supported** |
| Linux, X11 (Xvfb included) | refused, not offered | **supported** (run under Xvfb) |
| Linux, NVIDIA or Intel drivers, two GPUs | untested | untested |
| Windows (D3D11), macOS (IOSurface) | untested, not offered | not built nor run with CEF |

The causes are in [the verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api). Limits of
[input](NATIVE_RENDERING.md#inputs-of-a-windowless-view) (no real device, no system input method tried) and of
[accessibility](NATIVE_RENDERING.md#accessibility-of-a-windowless-view) (**no screen reader reaches the page**) apply to
both paths.

## Choosing between a texture and a native overlay

| You need | Choose |
|---|---|
| The interface in the engine's own image (capture, 3D placement, one presentation whose pace the engine owns) | the texture |
| A screen reader, the system's input method and gestures without a relay of your own | a system web view beside the scene, or a [proven overlay](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene) |
| No CEF in the application (size, memory) | the system web view |
| Shared images on X11, Windows or macOS | not the texture today: uploaded pixels, or the system web view |

**The native overlay was not compared here.** On Linux it is the WebKitGTK window, with another engine and no recorder of
this form; on the day of the campaign the screen was locked, the overlay could not prove itself on that session, and its
run under a headless compositor did not finish. Its own figures are in
[cadence on a real screen](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen) and are not comparable with those below.

## Measures

2026-12-17. AMD Ryzen 9 3900X, AMD Radeon AI PRO R9700, Mesa 26.2.4 RADV, Linux 7.0.0 (Ubuntu 26.04), Wayland session
with the X11 window through XWayland, 960 x 540, a frame every 16.67 ms, 10 s after a warm-up, three runs of each mode;
the table gives the median of the three. Load average of the machine between 3.4 and 8.4, from other work.

**The screen was locked and off.** Nothing here observes a display: the last stage is the GPU saying the frame is done.
The first-in first-out present mode gives next to no image back in that state, so the runs forced mailbox.

```bash
for mode in --engine-only "" --animated --inputs --block --cpu "--cpu --animated" "--cpu --inputs"; do
  MESA_VK_WSI_PRESENT_MODE=mailbox ./examples/WebFrontNativeInterface $mode --seconds 10 --measure results/1
done
```

| Mode | Images of the interface copied in 600 frames | Interval between frames p50 / p95 / p99 (ms) | Submission to GPU done p50 / p95 (ms) | CPU (% of one core, all processes) | GPU busy (%, whole machine) | Memory (MiB, PSS) |
|---|---|---|---|---|---|---|
| Engine only (view open, not composed) | 0 | 16.66 / 16.79 / 17.02 | 0.30 / 0.40 | 3.5 | 5.3 | 414 |
| Shared, still | 0 | 16.67 / 16.79 / 16.90 | 0.25 / 0.38 | 3.0 | 5.0 | 415 |
| Shared, animated | 601 | 16.67 / 16.77 / 16.85 | 0.19 / 0.32 | 11.8 | 5.9 | 412 |
| Shared, a key every 250 ms | 40 | 16.67 / 16.77 / 16.89 | 0.25 / 0.36 | 5.1 | 5.6 | 411 |
| Shared, JavaScript blocked for 1 s | 0 | 16.66 / 16.80 / 18.12 | 0.26 / 0.50 | 13.6 | 5.6 | 421 |
| Uploaded, still | 1 | 16.67 / 16.78 / 16.91 | 0.25 / 0.38 | 3.5 | 5.3 | 374 |
| Uploaded, animated | 601 | 16.67 / 16.86 / 17.09 | 0.21 / 0.42 | 9.9 | 5.7 | 374 |
| Uploaded, a key every 250 ms | 41 | 16.67 / 16.78 / 17.07 | 0.26 / 0.37 | 4.7 | 5.0 | 374 |

- Two of the 24 runs missed intervals (longer than 1.5 periods) or frames, both while the machine was busy with other work:
  one shared animated run (8, with 565 frames) and one shared run with keys (1). The other 22 missed none.
- **Input to frame**, from the key given to the view to the GPU done with the first frame that shows the new image, p50 and
  p95 of each of the three runs: shared 16 / 18, 12 / 16, 14 / 17 ms; uploaded 15 / 16, 10 / 13, 13 / 16 ms. About one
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
