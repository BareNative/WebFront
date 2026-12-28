# CEF off-screen: what the pinned version provides

> **CEF is a last resort.** Start with the native window and the web engine of the system;
> [these cases](INTERFACE_TEXTURE.md#before-you-choose-cef) alone justify CEF.

The off-screen path (epic #903) lets an engine compose the page into its own final image: CEF renders a windowless view and
hands each paint to the application, which copies it into a texture of the engine. This document records what the pinned CEF,
**156.0.28+g57389f0** (Chromium 156.0.8078.88, `cmake/CEFIntegration.cmake`), actually does, observed with
`test/tools/cef-offscreen-probe` (#1016). WebFront offers this path to an engine with the windowless view of
`frontend/CEFOffscreen.hpp` and the [interface texture](NATIVE_RENDERING.md); what it qualifies is in
[the interface as a texture](INTERFACE_TEXTURE.md).

The CEF headers disagree with each other: `cef_types_linux.h` says `shared_texture_enabled` is "only supported on Windows
(D3D11)", while `OnAcceleratedPaint` describes IOSurfaces and DMA-BUF planes. On Linux with a physical GPU, the second is
right.

## Verdict per system, driver and graphics API

| System and CEF platform | GPU and driver | Graphics API of the importer | `OnAcceleratedPaint` | Verdict |
| --- | --- | --- | --- | --- |
| Linux, ozone Wayland (the default in a Wayland session) | AMD Radeon AI PRO R9700, Mesa 26.2.4 RADV | Vulkan 1.2 | called | **observed**: import and copy correct, no validation error |
| Linux, ozone X11 (XWayland) | same | Vulkan 1.2 | called | **refused**: modifier `0xffffffffffffff` (`DRM_FORMAT_MOD_INVALID`), see below |
| Linux, ANGLE Vulkan or ANGLE GL/EGL (`--use-angle`) | same | Vulkan 1.2 | called | observed, same description as the default |
| Linux, ANGLE SwiftShader | none | - | neither callback | **refused**: the view paints nothing |
| Linux, ozone headless | same GPU present | - | neither callback | **refused**: the view paints nothing |
| Linux, Xvfb without a Wayland compositor (what a CI runner offers) | GPU present but not reachable through the X server | - | not called, `OnPaint` | **refused**: silent fallback to the CPU |
| Linux, no display server at all | - | - | - | **refused**: `CefInitialize` fails (`Missing X server or $DISPLAY`) |
| Linux, NVIDIA or Intel drivers | - | Vulkan | - | not tested (no hardware) |
| Linux, two GPUs | - | Vulkan | - | not tested (one physical GPU; llvmpipe is no second GPU) |
| Windows 11, D3D11 shared handle | NVIDIA GeForce RTX 4060 Ti, driver 617.42 | Vulkan 1.2 | called | **observed**: import and copy correct, images complete and in order, no validation error; [details](#windows-a-d3d11-texture-read-by-vulkan) |
| Windows 11, D3D11 shared handle | Intel Iris Plus 655, driver 31.0.101.2146 | Vulkan 1.3 | called | **observed**: the same, [slower at 2560 x 1600](#on-an-intel-gpu) |
| Windows, `--use-angle=swiftshader` | none | - | neither callback | **refused**: the view paints nothing |
| Windows, AMD drivers, two GPUs | - | Vulkan | - | not tested (one physical GPU in each machine) |
| macOS 27.2, IOSurface | Apple M2 | Metal | called | **observed**: import and copy correct, images complete and in order; [details](#macos-an-iosurface-read-by-metal) |

## What a paint carries on the observed path

For an 800x600 view:

- One `OnAcceleratedPaint` per new image, `PET_VIEW`, format `CEF_COLOR_TYPE_BGRA_8888`.
- One plane: stride 3584 bytes (not 3200: rows are padded), offset 0, size 2150400; modifier `0x200000000082305`, an AMD
  tiled layout. `coded_size`, `visible_rect` and `content_rect` were the view.
- A pool of resources: 1 distinct DMA-BUF for a page that does not move, 2 to 6 for an animated one (more at 144 Hz), under
  descriptor numbers that are reused. A descriptor number therefore says nothing about identity, and CEF's header forbids
  keeping the resource past the callback anyway: it returns to the pool when the callback returns.
- Dirty rectangles: the whole frame first, then partial rectangles for a small animation. Each image is complete: the
  rectangles only say what changed.

## macOS: an IOSurface read by Metal

Observed with the probe on 2026-12-28 (Apple M2, macOS 27.2.1, CEF 156.0.28), in an application bundle whose subprocesses are the same
executable started again:

- One `OnAcceleratedPaint` per new image, `CEF_COLOR_TYPE_BGRA_8888`; `shared_texture_io_surface` is an IOSurface of the size of the view,
  without planes nor padding (stride 3200 for 800 pixels), from a pool of 1 to 6. `newTextureWithDescriptor:iosurface:plane:` takes it as it is.
- **No synchronization is handed over**, as on Linux. A page whose whole colour counts its frames, under eight blurred layers, gave 562 images
  (302 of them of 2560 x 1600): each had one colour, and each was newer than the one before. No image was read before CEF had finished it. This
  is what one machine showed, not a promise of CEF; the copy must still be over before the callback returns.
- The copy to a private texture and to memory, with the wait and the check of the pixels, took 1 to 1.6 ms on average for 800 x 600 and 4.7 ms
  for 2560 x 1600.
- `--disable-gpu-compositing`, or both GPU switches of `SimpleCEFApp`, give `OnPaint` with the right colours, as on Linux.
- An executable linked to the framework that also opens it with `CefScopedLibraryLoader` loaded it twice in some subprocesses (`Trying to
  load the allocator multiple times. This is *not* supported`): Chromium starts them from a copy it makes of the bundle, where the two paths
  differ. WebFront's CMake no longer links it. The helper applications that CEF documents for macOS were not tried.

The adapter offers it, provisional until its proof as on Linux, and [an example](NATIVE_RENDERING_EXAMPLE.md#on-macos) composes it with a scene
([verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api)).

## Windows: a D3D11 texture read by Vulkan

Observed with the probe on 2026-12-28 (Windows 11 Pro 10.0.22631, GeForce RTX 4060 Ti, driver 617.42, CEF 156.0.28):

- One `OnAcceleratedPaint` per new image, `CEF_COLOR_TYPE_BGRA_8888`; `shared_texture_handle` is an NT handle to a `DXGI_FORMAT_B8G8R8A8_UNORM`
  texture of the size of the view, **without a keyed mutex**, as `cef_types_win.h` says. The value of the handle changes from one paint to the next
  and names nothing: the size of the pool is not observable.
- `ID3D11Device1::OpenSharedResource1` opens it on the adapter that painted it only. Its LUID chooses the Vulkan device
  (`VkPhysicalDeviceIDProperties`), which imports the texture as `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`.
- **No synchronization is handed over**, as on the other systems. A page whose whole colour counts its frames, under eight blurred layers, gave
  1547 images of 2560 x 1600, at 60 and 144 Hz: each had one colour, and each was newer than the one before. This is what one machine showed, not
  a promise of CEF; the copy must still be over before the callback returns.
- The copy to memory, with the wait and the check of the pixels, took 1.6 to 2.1 ms on average for 800 x 600 and 6.5 to 6.8 ms for 2560 x 1600,
  the first one included (250 to 320 ms: it creates both devices).
- `--disable-gpu-compositing`, or both GPU switches of `SimpleCEFApp`, give `OnPaint` with the right colours.

### On an Intel GPU

The same probe on 2026-12-28 on an Intel Iris Plus 655 (Core i5-8279U, driver 31.0.101.2146, Windows 11 build 26200, screen at 120 Hz):

- The texture is the same: BGRA, an NT handle, no keyed mutex, opened and imported on the adapter that painted it.
- The page whose colour counts its frames gave 1717 images of 800 x 600 and 215 of 2560 x 1600, asked at 60 and 144 Hz: each had one colour, and
  each was newer than the one before.
- **At 2560 x 1600 this GPU does not follow**: 122 images in 9 s asked at 60 Hz, 93 asked at 144 Hz. The copy to memory, with the wait and the
  check of the pixels, took 23 and 39 ms on average, against 2 to 3.2 ms for 800 x 600. The page and its eight blurred layers load the GPU too: this
  is not the cost of the composed path.

The adapter offers it, provisional until its proof as on Linux ([verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api)).

## Synchronization: none is handed over

`cef_accelerated_paint_info_t` carries no fence, semaphore or sync object, and CEF documents none. The probe exported the
implicit fence of the DMA-BUF (`DMA_BUF_IOCTL_EXPORT_SYNC_FILE`) on entering the callback: it had signalled for all but one
of several thousand paints, but **one was still pending** (ANGLE Vulkan, not reproduced on later runs). An importer must therefore not assume the content
is finished when the callback starts: it waits for the implicit fence (as a semaphore of its API, or on the CPU), and it
waits for its own copy to complete before returning, since nothing else tells CEF that the resource is still being read.

On 2026-12-28, on the same Radeon (Mesa 26.2.4, Wayland session), `--animated` gave 235 images with all their colours right and the fence
signalled each time; `--flash` gave 18 images of 2560 x 1600, each of one colour and newer than the one before. That second run is short: the
machine was busy, and its rate says nothing of the path.

Importing with an explicit Vulkan modifier and copying, with the wait, took 0.4 to 0.6 ms per paint once warm (25 to 50 ms
for the first one, which creates the device): a figure of this probe, not a measure of the composed path (#1024).

## Scale

The pinned CEF paints a windowless view at one pixel per unit of the rectangle `GetViewRect` answers, whatever
`device_scale_factor` `GetScreenInfo` reports (observed with the CPU path on Linux, with and without the GPU). The
adapter therefore answers the size in pixels and zooms the page by the scale
([NATIVE_RENDERING](NATIVE_RENDERING.md#a-windowless-cef-view)).

## Rate

| Setting | Animated page, 4 s | Static page, 4 s |
| --- | --- | --- |
| `windowless_frame_rate` 30 / 60 / 144 | 119 / 238 / 569 paints | 1 paint |
| `external_begin_frame_enabled`, `SendExternalBeginFrame` at 60 Hz | 235 paints for 239 requests | 1 paint for 239 requests |
| same at 144 Hz | 563 paints for 575 requests | - |

Both ways follow the requested rate, and a page that does not change paints once whatever is requested. An engine that copies
only when a paint arrives therefore copies nothing while the interface is still.

## Options of the CEF application that close this path

`SimpleCEFApp` (`frontend/CEF.hpp`) passes `--disable-gpu` and `--disable-gpu-compositing`. **Either one alone** turns
`OnAcceleratedPaint` into `OnPaint`, without any error. Its other switches that were tried (`--disable-gpu-sandbox`,
`--disable-software-rasterizer`, `--use-views`) keep the accelerated path.

These switches belong to the browser process, and a process has one CEF: the off-screen view must initialize CEF with its own
`CefApp` without the two switches, and leave `CEFFrontend`'s unchanged. One process cannot have both.

## Why ozone X11 is refused

Under ozone X11 the description names no layout (`DRM_FORMAT_MOD_INVALID`). Vulkan has no explicit import of such a buffer:
passing that value as a modifier is not allowed, although RADV returned the right pixels when an early version of the probe
did it, with validation errors (`VUID-VkImageCreateInfo-pNext-00990` and others). An unknown or invalid modifier is refused,
by the probe too. A plain background would have hidden a wrong layout: the probe checks a grid whose cells have different
colours.

On a pure X11 session CEF has no Wayland platform, so the accelerated path is not available there: the adapter does not
offer shared images without a Wayland session ([verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api)).

## Chosen first configuration

**Linux, CEF on ozone Wayland, DMA-BUF imported into Vulkan, AMD RADV.**

- It is the only accelerated path that could be observed on a physical GPU here.
- The description is complete (format, modifier, planes) and the import is valid Vulkan.
- The host window is independent of CEF's platform, since CEF is windowless. It must offer `Presentation::nativeTarget`
  (`Composition::uiTexture` requires it), which GTK 4 does not: the example needs a window of its own with a Vulkan
  swapchain.

It is not a promise for other drivers ([verdicts](NATIVE_RENDERING.md#shared-images-by-system-and-api)).

## Reproduce

```bash
cmake -S test/tools/cef-offscreen-probe -B build-probe -DCMAKE_BUILD_TYPE=Release
cmake --build build-probe --parallel
B=build-probe/WebFrontCefOffscreenProbe
$B --animated                                        # the default platform
$B                                                   # a page that does not move
$B --animated --switch=ozone-platform=x11            # or wayland, headless
$B --animated --switch=use-angle=vulkan              # or gl-egl, swiftshader
$B --animated --switch=disable-gpu-compositing       # falls back to OnPaint
$B --software --animated                             # both GPU switches of SimpleCEFApp
$B --animated --external-begin-frame --rate=144
$B --flash --width=2560 --height=1600                # is each image complete, and newer than the one before?
env -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR XDG_SESSION_TYPE=x11 xvfb-run -a $B --animated
VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation $B --animated
```

On macOS, `B=build-probe/WebFrontCefOffscreenProbe.app/Contents/MacOS/WebFrontCefOffscreenProbe`; on Windows, `build-probe/WebFrontCefOffscreenProbe.exe`,
built with Ninja from a developer prompt and with the Vulkan SDK.

Without `XDG_RUNTIME_DIR` removed, libwayland finds the session's compositor even under `xvfb-run` or without
`WAYLAND_DISPLAY`, and the run stays accelerated: it is not the CI environment.

Observed on 2026-12-17, on Linux: Linux 7.0.0, Ubuntu 26.04, GCC 16.1, Mesa 26.2.4, Vulkan validation layer 1.4.341, a Wayland session.
