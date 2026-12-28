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
| macOS (IOSurface to Metal) | supported on [an Apple M2](CEF_OFFSCREEN.md#macos-an-iosurface-read-by-metal), [composed by the example](NATIVE_RENDERING_EXAMPLE.md#on-macos); other GPUs untested | tested on the same machine |
| Windows (D3D11 to Vulkan) | imported, proved and [composed with a scene](NATIVE_RENDERING_EXAMPLE.md#on-windows) on [one GeForce RTX 4060 Ti](CEF_OFFSCREEN.md#windows-a-d3d11-texture-read-by-vulkan) and [one Intel Iris Plus 655](CEF_OFFSCREEN.md#on-an-intel-gpu); other GPUs untested | tested on the same machines |

The causes are in [the verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api). Limits of
[input](NATIVE_RENDERING.md#inputs-of-a-windowless-view) (no real device; IBus is the only input method tried) and of
[accessibility](NATIVE_RENDERING.md#accessibility-of-a-windowless-view) (**no screen reader reaches the page**) apply to
both paths.

## Choosing between a texture and a native overlay

| You need | Choose |
|---|---|
| Nothing below in particular | **the web view of the system**: a [proven overlay](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene), or the page beside the scene |
| A screen reader, the system's input method and gestures without a relay of your own | the web view of the system |
| Windows or macOS | the web view of the system: the texture was measured on neither |
| The interface in the engine's own image (capture, 3D placement, one presentation whose pace the engine owns), on Linux | the texture, [at the cost of CEF](#before-you-choose-cef); on X11, uploaded pixels only |

On the one machine where both were measured ([below](#measures)), neither path missed the pace of the display because of the page:
what decides is the table above, then the memory, about 170 MiB less for the overlay, and the processor when the page
moves, 7 to 8 % of a core against 12 %.

## Measures

2026-12-24, **with the screen on**. AMD Ryzen 9 3900X, AMD Radeon AI PRO R9700, Mesa 26.2.4 RADV, Linux 7.0.0 (Ubuntu 26.04),
one display of 3840 x 2160 at 60 Hz and scale 1, GNOME Shell on Wayland, CEF 156, WebKitGTK 2.52.6 with GTK 4.22. A frame every 16.67 ms for
10 s after a warm-up, three runs of each mode in alternating order, the median of the three below. Load average between 2.9
and 6.2, from other work; nobody touched the machine.

Both programs show the same scene, from the same shader, under the same page, in a scene of the same size:

- **the texture**, `WebFrontNativeInterface`: CEF paints the page, the engine composes it and presents one image into its X11
  window, through XWayland;
- **the overlay**, `WebFrontNativeRendering --window --interface-measure`: the engine hands its image to the WebKitGTK window
  (`imageImport`), and GTK draws the page over it.

```bash
# Keep the screen on, and the machine to itself.
for size in 960x540 1920x1080; do
  for mode in --engine-only "" --animated --inputs --block --cpu "--cpu --animated" "--cpu --inputs"; do
    ./examples/WebFrontNativeInterface $mode --size $size --seconds 10 --measure results/1-$size
  done
  for mode in "" --animated --block-js; do
    ./examples/WebFrontNativeRendering --window --interface-measure results/1-$size $mode --size $size --seconds 10
  done
done
```

**The last stage each path observes is not the same.** For the texture it is the GPU saying the frame is done: the X server
tells the program nothing of the display. For the overlay it is GTK painting the window, which `<name>.run.json` counts, and,
in separate runs traced with `WAYLAND_DEBUG=client`, the time the compositor says it showed the surface.

| Mode | Size | Images copied, or painted by GTK, in 600 frames | Interval between frames p50 / p95 / p99 (ms) | Intervals missed in each run | CPU (% of one core, all processes) | GPU busy (%, everyone's use) | Memory (MiB, PSS) |
|---|---|---|---|---|---|---|---|
| Engine only (view open, not composed) | 960 x 540 | 0 | 16.67 / 16.68 / 18.70 | 3, 0, 4 | 3.7 | 7.1 | 396 |
| | 1920 x 1080 | 0 | 16.67 / 16.68 / 17.69 | 3, 0, 4 | 3.5 | 8.4 | 396 |
| Shared texture, still | 960 x 540 | 0 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 3.7 | 6.0 | 395 |
| | 1920 x 1080 | 0 | 16.67 / 16.69 / 16.71 | 0, 0, 0 | 3.9 | 6.1 | 395 |
| Shared texture, animated | 960 x 540 | 600 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 12.3 | 6.3 | 397 |
| | 1920 x 1080 | 600 | 16.67 / 16.68 / 16.70 | 0, 0, 0 | 12.1 | 7.9 | 397 |
| Shared texture, a key every 250 ms | 960 x 540 | 40 | 16.67 / 16.69 / 17.54 | 4, 3, 0 | 5.5 | 8.1 | 396 |
| | 1920 x 1080 | 40 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 5.2 | 5.9 | 395 |
| Shared texture, JavaScript blocked for 1 s | 960 x 540 | 0 | 16.67 / 16.69 / 16.71 | 0, 0, 0 | 13.6 | 8.2 | 401 |
| | 1920 x 1080 | 0 | 16.67 / 16.68 / 16.69 | 0, 0, 0 | 13.6 | 12.6 | 405 |
| Uploaded texture, still | 960 x 540 | 1 | 16.67 / 16.70 / 17.06 | 2, 4, 0 | 3.6 | 8.2 | 361 |
| | 1920 x 1080 | 1 | 16.67 / 16.68 / 16.73 | 0, 4, 0 | 3.8 | 8.2 | 366 |
| Uploaded texture, animated | 960 x 540 | 601 | 16.67 / 16.69 / 16.71 | 0, 0, 3 | 9.7 | 6.5 | 361 |
| | 1920 x 1080 | 601 | 16.67 / 16.69 / 16.72 | 0, 0, 3 | 12.6 | 8.8 | 367 |
| Uploaded texture, a key every 250 ms | 960 x 540 | 41 | 16.67 / 16.69 / 16.71 | 0, 0, 2 | 5.2 | 7.2 | 361 |
| | 1920 x 1080 | 41 | 16.67 / 16.69 / 16.71 | 0, 0, 0 | 5.3 | 6.5 | 366 |
| **Native overlay, still** | 960 x 540 | 598 | 16.67 / 16.68 / 16.70 | 0, 0, 0 | 4.2 | 7.4 | 214 |
| | 1920 x 1080 | 597 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 4.4 | 8.1 | 227 |
| **Native overlay, animated** | 960 x 540 | 598 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 6.7 | 9.5 | 207 |
| | 1920 x 1080 | 598 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 7.7 | 8.3 | 227 |
| **Native overlay, JavaScript blocked for 1 s** | 960 x 540 | 598 | 16.67 / 16.68 / 16.70 | 0, 0, 0 | 14.3 | 16.1 | 218 |
| | 1920 x 1080 | 596 | 16.67 / 16.68 / 16.71 | 0, 0, 0 | 14.5 | 7.9 | 231 |

- **The two web engines differ**: CEF is Chromium in eight processes, the overlay is WebKit in three. The memory, and part
  of the processor, compare the engines as much as the paths.
- **What GTK painted**: an interval of 16.8 to 17.0 ms at p50, 17.1 to 18.1 at p95 and 19.0 to 19.3 at p99. A few images of 600 are
  replaced by a newer one before a paint.
- **What the compositor showed**, one traced run each: 59.1 and 59.8 images a second for the still page at the two sizes, 60.0 and 59.9 for
  the animated one, an interval of 16.67 ms at p50 and p95, and 8, 2, 0 and 1 intervals missed.
- **Submission to GPU done** says little of the texture now that the screen is on. The first-in first-out present mode
  makes the copy wait for an image that the display gives back, so a whole run is either at 0.2 to 0.6 ms or at 11 to 15 ms (p50), by where its
  60 Hz clock falls in the display's. Both were seen for the engine alone, the uploaded path and the runs with keys. The missed intervals of the table belong
  to those runs. The overlay has no such wait: 0.2 to 0.3 ms at p50, under 1 ms at p95.
- **Input to frame**, from the key given to the view to the GPU done with the first frame that shows the new image, p50 and
  p95 of each of the three runs. Shared: 8 / 13, 15 / 17, 4 / 11 ms at 960 x 540, 20 / 21, 13 / 14, 7 / 19 at 1920 x 1080. Uploaded: 7 / 12, 14 / 15,
  10 / 17, then 12 / 15, 7 / 14, 8 / 18. About one frame, by where the key falls in the engine's period; the screen's own delay is
  not in it. The overlay has no counterpart: its page is drawn by GTK, which no frame of the engine carries.
- At these sizes the shared path is **not cheaper** than the upload: the browser paints on the GPU, and the processes hold
  about 35 MiB more.
- GNOME Shell used 8 to 10 % of a core in every mode, the engine alone included; XWayland 3 % for the texture and 1 % for the overlay, whose window is Wayland's.
- The copies of one run are counted by the exchange; the uploaded still run's one is a paint that came after the warm-up.
- No latency or load threshold is checked by CI. Under Xvfb, CI runs the paths (`NativeRenderingInterface*`), not measures.
- Not measured: another GPU, rate or compositor, a fractional scale, Windows and macOS.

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
