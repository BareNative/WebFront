# The host-loop example: a ray-traced Boing Ball

[Back to host integration](HOST_INTEGRATION.md)

`examples/host-loop/` (`WebFrontHostLoop`) is an application that keeps its own loop and gets a WebFront interface. Its
loop ray-traces a red and white checkered ball that bounces and rolls above a gridded floor, with a moving light, a
sharp shadow and a reflection on the floor. On request the ball turns into tinted glass that reflects and refracts, and
sends a coloured beam through each of its red squares: the beams show in a haze and light the floor. Every pixel is
computed in C++, on the CPU or with CUDA; the page only draws on a canvas what the host sends: H.264 from the video
encoder of the machine ([VIDEO](VIDEO.md)) when it has one and the page decodes it, otherwise a JPEG from its GPU or a
typed array of pixels. No WebGL, no
JavaScript renderer: the page is a string in the executable and loads no local file or remote resource. WebFront
serves it over loopback HTTP and carries calls over WebSocket.

![The example captured in its native window on a Jetson Orin Nano: CUDA checkered ball, then glass and beams](images/host-loop-boing.gif)

It is an example of integration, not a renderer: one sphere, one plane, one point light, a bounded number of bounces.
Soft shadows and caustics are out of its scope, and the beams are neither reflected nor refracted by the ball.

**Two workloads.** The opaque ball is cheap to compute and its image is made of flat colours. The glass ball is the
heavy one: each ray also takes 32 samples of the beams along its path, about thirty times the work. It is there to
show what CUDA brings: the opaque ball is computed fast enough by both engines for the display to be the limit.

## Build and run

The example is built with the other examples, with no option:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target WebFrontHostLoop --parallel
build/examples/WebFrontHostLoop
```

| Option | Effect |
| --- | --- |
| `--engine cpu\|cuda` | The renderer at start (default `cpu`). `cuda` where it is unavailable is an error, not a silent CPU run. |
| `--quality 0-3` | 0: 320 x 240; 1: 640 x 480; 2: 640 x 480 with 4 rays per pixel; 3: 960 x 720 with 4 rays per pixel (default). |
| `--glass` | Start with the glass ball and its beams. |
| `--browser` | Open the system browser even when the native window is built. |
| `--stats` | Print the transport and timings of an image every second. |
| `--no-video` | Send pixels even when the machine has a video or JPEG encoder. |
| `--no-shared-memory` | Native WebKitGTK window: send the images over the bridge, as to a browser. |
| `--capture-frames <1-600>` | With `--capture`, save numbered PNGs (`file-0000.png`, …) with a fixed 25 fps simulation clock. Each step waits for drawing and capture before advancing; rendering or PNG overhead never skips scene time. Default: one PNG at the exact `--capture` path. Failed frames return nonzero; earlier files remain. |
| `--capture-demo` | With `--capture`, capture one continuous sequence, switch to glass after two thirds through the UI's settings handler, hide the statistics panel and use a 640 × 480 CSS-pixel window. Default: 300 frames (12 seconds at 25 fps); an explicit count must be a multiple of three. Combine with `--quality 0` for a 320 × 240 scene. |
| `--capture <file.png>` | Write a PNG of what the native window shows after six seconds (`frontend::capturePng`), then stop the host. Requires a native frontend; incompatible with `--browser` and `--benchmark`. An unsuccessful capture or write, or closing before capture, returns a nonzero status. |
| `--benchmark` | Time both renderers without any interface, and exit. |

The image fills the window and the controls float over it: a large **CUDA** switch, lit in green while CUDA computes
and dark while the CPU does, the quality, "Glass and beams", "Pause", and a button that stops the host. A panel shows
the engine really used, the size and rays of the image, how it was sent, and five times and a rate measured where they
happen. The switch is the example's own drawing, not NVIDIA's logo.

**CUDA is optional.** `WEBFRONT_HOST_LOOP_CUDA` is `AUTO` by default: the CUDA renderer is built when CMake finds a
working CUDA compiler, and the example is complete without one. `ON` makes a missing toolkit a configuration error and
`OFF` never looks for one. nvcc does not compile C++23 and bounds the host compiler it accepts: the renderer is one
`.cu` unit compiled at C++17, and `CMAKE_CUDA_HOST_COMPILER` names another host compiler when nvcc refuses the default
one. At run time the engine is offered only when a device answers.

On a fresh native build, CMake selects installed NVIDIA GPUs that `nvcc` supports and embeds native code for them. This
avoids depending on the driver's PTX compiler, which may be older than the toolkit. If detection is unavailable, CMake
keeps the compiler's default. Explicit `CMAKE_CUDA_ARCHITECTURES` and `CUDAARCHS` choices take precedence; select all
target architectures for a distribution or cross-build. A previous build retains its cached choice: remove that cache
entry to redetect the local GPU. If the redetection fails (`nvidia-smi` unavailable), CMake keeps no architecture in an
already configured build directory: give `CMAKE_CUDA_ARCHITECTURES` explicitly or start from a fresh build directory
before generating `WebFront_boing_cuda`. With a Visual Studio generator, rebuild `WebFront_boing_cuda` after changing it, since
MSBuild may otherwise retain the previous CUDA object.

**The window.** With the platform's native engine in the build (WebKitGTK on Linux, autodetected), the example opens
a native window; otherwise, or with `--browser`, it opens the system browser. On a Jetson Orin (L4T R39.2.1,
Ubuntu 24.04) the native window opens with no change to the system: no AppArmor profile, no sysctl, no package.

> This is a **development build** of WebFront: it disables the sandbox of WebKitGTK's web process and says so when it
> starts. That is acceptable here because the page is the application's own, embedded, and loads nothing remote. It is
> not a deployment: a packaged application selects the distribution mode, in which the sandbox is required; see
> [development and distribution](WEBKITGTK.md#development-and-distribution). The example neither selects that mode nor
> changes any system policy.

### Reproduce the README animation

The GIF is one continuous CUDA sequence captured on the Orin Nano: 200 checkered-ball frames followed by 100
illuminated-glass frames. The simulation advances by exactly 40 ms per captured image, independently of rendering
and PNG encoding time. Playback at 25 fps preserves the scene's normal speed: eight seconds, then four. The same
position, bounce, spin and light clock continue across the material switch, as when using the interface's checkbox.
The GIF is resized to 480 × 360. The statistics panel is hidden; the CUDA indicator and controls remain part of the captured application. This offline
capture is an illustration, not a throughput measurement. From the repository root with a native-window CUDA build:

```sh
mkdir -p build/boing-capture
build/examples/WebFrontHostLoop --engine cuda --quality 0 --capture build/boing-capture/frame.png --capture-demo
```

Assemble the PNGs with Python and Pillow (an image-authoring tool, not an application dependency):

```sh
python3 docs/images/render-boing.py build/boing-capture
```

The script keeps the captured content at 480 × 360, adding a title bar, window controls and border
for a 482 × 394 GIF with transparent outer corners and no surrounding margin. This illustrative native-window framing is added during assembly because `capturePng`
returns only the web view's content, without operating-system decorations. It does not change the simulation
clock, frame count or continuous material transition.

## How it is put together

| File | Role |
| --- | --- |
| `BoingScene.hpp` | The colour of one pixel as a function of the scene of a frame, and the scene as a function of time. Plain C++17, compiled by both renderers. |
| `BoingCuda.cu`, `BoingCuda.hpp` | The CUDA kernel (one thread per pixel calls the same `pixel()`), behind three plain functions. Includes no WebFront header. |
| `BoingHost.hpp` | The host: settings, clock, CPU renderer, run-length packing, and the loop. Knows nothing of WebFront. |
| `HostLoopUI.hpp` | What WebFront adds: four callbacks and the page. |
| `HostLoop.cpp` | `main`: the two ways to open the interface around the same loop. |
| `HostLoopCapture.hpp` | Validation of capture mode and saving the PNG, including write and close errors. |

**The loop belongs to the host.** Each iteration reads the words other threads left (settings, requests, stop),
advances the scene by the time elapsed unless paused, and computes an image only if a browser waits for one. The scene
goes on whether or not anyone watches. With the system browser, `app.start()` returns and the loop keeps the main
thread ([first path](HOST_INTEGRATION.md#1-return-to-the-host-start)). A native window owns the main thread, so the
same loop runs on a thread of the host, which closes the window when the loop ends and is stopped and joined when the
user closes the window first ([third path](HOST_INTEGRATION.md#3-the-interface-owns-the-main-thread-show-and-requestclose)).

**Callbacks compute nothing.** They run on WebFront's server thread and return at once: `host.settings` validates and
stores, `host.nextFrame` records who asks, `host.stop` raises a flag. The interface stays responsive however long an
image takes. A setting the host cannot honour (an unknown quality, CUDA without a device) rejects the Promise and
changes nothing; the page shows the reason.

**At most one image is on its way to a browser.** The page asks for the next image from the animation frame in which
it has drawn the previous one. The loop answers each request with exactly one image, the first it computes afterwards,
sent from its own thread with `ui.jsFunction`. Nothing is queued: a slow page makes the loop compute fewer images, a
hidden page none, and a disconnected browser's image is dropped. When the loop ends it drops the pending requests, so
nothing still refers to a browser when the application is destroyed.

**The WebKitGTK window reads the pixels in shared memory.** The host writes each image in memory it
[shares with its window](WEBKITGTK.md#shared-images) and only its number crosses the bridge: no encoding, no packing the
page would undo, no message of several megabytes. It takes precedence over what follows, which is for every other page:
a system browser, another engine, a machine without the headers of the extension, or `--no-shared-memory`.

**Video where it can, with nothing to choose.** Where the build has a video encoder that the machine runs
([VIDEO](VIDEO.md)) and the page decodes H.264 (`VideoDecoder`: WebView2, WKWebView, Chrome, Edge), the images travel as
video, encoded on the host loop's thread; the panel names the encoder and the size of the packet. A page that cannot
decode, or whose decoder fails, says so in its next request and receives pixels. CUDA, the renderer, and NVENC, the
encoder, are independent.

**Without video, the opaque image travels as runs, the glass one as JPEG or pixels.** Carrying the pixels is what costs most once CUDA
computes them (see the measurements). The opaque ball stands before flat colours, so the host packs its image by run
length: each run of equal pixels becomes its length and the pixel, and the page expands them. The beams of the glass
ball leave hardly two neighbours alike: its runs would take more room than its pixels (144 % at 640 x 480 with 4 rays),
so that image goes as a JPEG encoded on the GPU where the build and the machine have nvJPEG
([VIDEO](VIDEO.md#jpeg-where-there-is-no-video)), such as a Jetson Orin Nano, and as it is elsewhere, or for a page that
fails to decode it. The choice follows the ball and the machine; over the bridge, only `--no-video` asks for pixels.

### The bridge

| Call | Direction | Meaning |
| --- | --- | --- |
| `host.info()` → `[device, threads]` | page → C++ | The CUDA device (`""` when there is none) and the number of CPU threads. |
| `host.settings(engine, paused, glass, quality)` → `revision` | page → C++ | `engine` 0 (CPU) or 1 (CUDA), `quality` 0 to 3. Rejects what the host cannot honour. Images computed with these settings carry at least this revision. |
| `host.nextFrame(framesPerSecond, drawMs, bridgeMs, decodesVideo, decodesJpeg, readsShared)` | page → C++ | The calling browser has shown its image, measured this, says whether it decodes H.264 and JPEG and reads the shared memory, and wants the next one. |
| `host.stop()` | page → C++ | Ends the host's loop. |
| `hostLoop.onShared(number, [sequence, width, height, raysPerPixel, revision], [engine, paused, glass, quality], [computeMs, copyMs, writeMs])` | C++ → page | Instead of the three calls below, for a page that reads the shared memory: the pixels are there under `number`. |
| `hostLoop.onVideo(packet, [sequence, width, height, raysPerPixel, revision, keyframe, encoder], [engine, paused, glass, quality], [computeMs, copyMs, encodeMs])` | C++ → page | Instead of `onFrame`: one H.264 packet (Annex B) of this browser's stream. |
| `hostLoop.onJpeg(file, [sequence, width, height, raysPerPixel, revision, encoder], [engine, paused, glass, quality], [computeMs, copyMs, encodeMs])` | C++ → page | Instead of `onFrame`, without video, for an image that is not packed: a whole JPEG file. |
| `hostLoop.onFrame(data, [sequence, width, height, raysPerPixel, revision, packed], [engine, paused, glass, quality], [computeMs, copyMs, packMs])` | C++ → page | `data` is a `Uint32Array`: the `width * height` pixels, whose bytes are R, G, B, A (the page wraps the buffer in an `ImageData`), or, when `packed`, their runs (a length, then the pixel). |

Every image carries the settings it was computed with, so several browsers show the same state and a refused choice
returns to the real one. The page lets an image set its controls only if its revision is at least the one its last
`host.settings` call returned: an image computed just before a choice does not undo that choice on screen.

## What is measured

| Value | Measured by | What it covers |
| --- | --- | --- |
| compute | the host | The whole computation of the image. For CUDA it ends when the device has finished (`cudaDeviceSynchronize`), not when the kernel is launched. |
| copy | the host | Bringing the pixels back from device memory. Zero on the CPU, which computes in place. |
| pack | the host | The run-length encoding of the opaque image. Zero for the glass one. |
| encode | the host | In place of pack when the image travels as video or JPEG: the encoder. |
| write | the host | In place of pack when the image goes through shared memory: the copy into it, with the runs the loop packed before knowing. |
| bridge | the page | The time between its request and the image, less compute, copy and pack: the request, the wait for the loop, the encoding, the WebSocket, and the decoding of the typed array in JavaScript. |
| draw | the page | Expanding the runs, if any, and `putImageData` on the canvas; for a JPEG, decoding it and `drawImage`. |
| displayed | the page | The images it really drew in animation frames during the last second: the rate seen, not the rate computed. |

The clock of a WebKitGTK page has a resolution of 1 ms, so `draw` below that reads 0 or 1.

A line of `--stats` joins the image the loop just sent with what a browser last reported, `bridge`, `draw` and the
rate, which are those of the image before it: read them over a steady run, not across a change of settings or between
two browsers.

When the display is what limits the rate, the page is busy painting when the next image arrives, and that wait is
counted in `bridge`: read `bridge` as "everything between the host and the canvas", not as the cost of the WebSocket alone.

## Measurements on a Jetson Orin Nano

The [last ones](#measurements-of-2026-12-08) are of the current example, whose window reads its images in shared memory.
The earlier series are of images carried over the bridge, which the window still does with `--no-shared-memory`, and are
kept as recorded.

Conditions, 2026-11-16: Jetson Orin Nano Super developer kit (8 GB), L4T R39.2.1, Ubuntu 24.04, power mode 25 W;
CUDA 13.2.86 with GCC 13.3.0 as host compiler, WebFront built in Release (`-O3`) by GCC 13.3.0; the CPU renderer on the
6 cores (6 threads); native WebKitGTK 2.52.6 window on X11, WebFront in **development mode**. The board and its
qualification are described in [the Jetson guide](JETSON.md).

**The computation alone** (`WebFrontHostLoop --benchmark`: mean of 60 images after 3 unmeasured ones, no interface):

| Image | Ball | CPU compute | CUDA compute | CUDA copy |
| --- | --- | ---: | ---: | ---: |
| 320 x 240, 1 ray | opaque | 2.4 ms | 0.2 ms | 0.1 ms |
| 320 x 240, 1 ray | glass | 45.8 ms | 1.2 ms | 0.1 ms |
| 640 x 480, 1 ray | opaque | 8.6 ms | 0.6 ms | 0.4 ms |
| 640 x 480, 1 ray | glass | 175 ms | 4.8 ms | 0.3 ms |
| 640 x 480, 4 rays | opaque | 24.9 ms | 0.8 ms | 0.3 ms |
| 640 x 480, 4 rays | glass | 675 ms | 18.8 ms | 0.4 ms |
| 960 x 720, 4 rays | opaque | 53.9 ms | 2.0 ms | 0.7 ms |
| 960 x 720, 4 rays | glass | 1505 ms | 41.2 ms | 0.7 ms |

**What is displayed** (`WebFrontHostLoop --stats` at the default quality, 960 x 720 with 4 rays per pixel, in the native
window at its default size, 800 x 600; typical values after 15 s):

| Ball, transport | Engine | compute | copy | pack | bridge | draw | displayed |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| opaque, runs | CPU | 60 to 66 ms | 0 | 1.3 ms | 5 to 7 ms | 4 to 6 ms | 12 images/s |
| opaque, runs | CUDA | 2.5 to 5 ms | 0.8 ms | 1.4 ms | 32 to 36 ms | 5 to 7 ms | 20 images/s |
| glass, pixels | CPU | 1.5 s | 0 | 0 | 35 to 37 ms | 1 to 2 ms | fewer than 1 image/s |
| glass, pixels | CUDA | 39 to 59 ms | 0.8 ms | 0 | 23 to 32 ms | 1 ms | 12 images/s |

How to read them:

- **The window itself displays about 20 images per second.** A page that only repaints a canvas at every animation
  frame, with no bridge and no computation, shows 18 to 23 images per second in this window, at 320 x 240 as at
  960 x 720, although its animation frames alone run at 62 per second. WebKitGTK's rendering on this board is the limit
  ([#528](https://github.com/ambroise-leclerc/WebFront/issues/528)); it is not a limit of CUDA or of the bridge.
- **With the opaque ball, CUDA reaches that limit and the CPU does not**: 20 images per second against 12. The
  computation is 20 to 30 times faster, the display 1.7 times: beyond the limit of the window a faster computation
  shows nothing.
- **What the page paints counts as much as what the host computes.** In a 1200 x 900 window the same page displays
  12 images per second with either engine, and drop shadows under the floating panels brought every configuration down
  to 7 or 8: the panels have none, and the window opens at 800 x 600. Enlarging it lowers the rate on this board.
- **With the glass ball the engines part**: 12 images per second against fewer than one. This is the workload in which
  the computation, not the display, decides.
- **Carrying the pixels costs more than computing them with CUDA.** One raw 960 x 720 image takes about 29 ms through
  the bridge; as runs, about 12 ms including their expansion in the page (measured apart, on the opaque image). The
  decoding in JavaScript is about 3 ms of the raw figure; most of the rest is spent sending the 2.7 MB.

These first figures describe this board, this development build and this window. The follow-up below covers the
system browser and distribution; another power mode remains unmeasured.

### System browser and distribution follow-up

Measured on the same board on 2026-11-16, still at 25 W, Release (`-O3`), GCC 13.3 and CUDA 13.2.86, with six CPU
threads. The scene is 960 x 720 with four rays per pixel. Both interfaces have an 800 x 600 CSS-pixel content area
and a device scale factor of 2, on the real X11 desktop. Builds were suspended during measurements. Each configuration
warms up for 15 s, followed by 20 s of observation; the times below are medians, not guarantees or an isolated measure
of the sandbox's cost.

**System browser:** `WebFrontHostLoop --browser --stats`, using the system's default browser, Brave 157.1.99.57
(Chromium 157.0.8103.79), with a separate temporary profile and a visible application window. The content dimensions
were checked through DevTools. Brave reports NVIDIA Tegra Orin through ANGLE, with GPU compositing and Canvas 2D
enabled. DevTools reads the page's existing statistics once a second; the display rate uses the difference in image
sequence numbers over the observation interval, including the CPU glass case where the page's integer one-second
counter cannot express a rate below one. The page's Stop button ended the host with exit status 0.

| Ball, transport | Engine | compute | copy | pack | bridge | draw | displayed |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| opaque, runs | CPU | 59.1 ms | 0 | 1.4 ms | 3.8 ms | 9.1 ms | 10.4 images/s |
| opaque, runs | CUDA | 1.2 ms | 0.7 ms | 1.5 ms | 4.3 ms | 9.6 ms | 30.0 images/s |
| glass, pixels | CPU | 1578 ms | 0 | 0 | 15.9 ms | 0.7 ms | 0.63 images/s |
| glass, pixels | CUDA | 51.5 ms | 0.8 ms | 0 | 16.6 ms | 0.6 ms | 11.0 images/s |

**Distribution:** a separate build with `WEBFRONT_DISTRIBUTION=ON` and WebKitGTK 2.52.6. The executable was installed
temporarily at `/opt/webfront-host-loop-599/WebFrontHostLoop`, with its per-executable profile generated by
`webfront_generate_webkitgtk_profile(APPARMOR_ABI 4.0 ...)` and loaded by the package's installation hook. The
upstream sandbox opt-out and the development strict-mode override were unset; no software-rendering or DMA-BUF
override was set. The package is removed after qualification, unloading its profile; the global user-namespace
restriction remains enabled. See [packaging the profile](WEBKITGTK.md#package-the-applications-profile).

The live WebKit process had a different mount namespace from the host, a nested PID namespace, `CapEff=0`,
`NoNewPrivs=1` and `Seccomp=2`. CUDA still runs in the C++ host. WebKit logged NVIDIA memory-manager and EGL
initialization failures inside the sandbox, although the scene was visible and its PNG capture succeeded. These
measurements therefore qualify the sandboxed window and bridge, **not NVIDIA acceleration inside WebKit's sandbox**.
They do not establish the rendering path or performance of every distribution package.

| Ball, transport | Engine | compute | copy | pack | bridge | draw | displayed |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| opaque, runs | CPU | 66.0 ms | 0 | 1.4 ms | 6.0 ms | 5.0 ms | 12 images/s (11 to 13) |
| opaque, runs | CUDA | 2.1 ms | 0.8 ms | 1.4 ms | 32.0 ms | 5.0 ms | 21 images/s (20 to 21) |
| glass, pixels | CPU | 1600 ms | 0 | 0 | 34.2 ms | 1.0 ms | about 0.6 images/s |
| glass, pixels | CUDA | 48.7 ms | 0.8 ms | 0 | 28.5 ms | 1.0 ms | 12 images/s (11 to 12) |

Distribution timings and integer display counts come from `--stats`. For the CPU glass case, each completed image
takes longer than a second and produces one report; 12 reports in the 20 s interval give about 0.6 images/s. The
other display figures are the median and range of the reported one-second counts. Captures of the real native window
were inspected after each interval. All four hosts stopped with status 0.

Brave lifts the opaque CUDA case from about 20 to 30 images/s, while the CPU glass case stays limited by computation.
The sandboxed native window remains close to the earlier development measurements on this board, with the NVIDIA
initialization limitation above. Neither result is a general browser or sandbox performance guarantee.

### Measurements of 2026-12-07

Same board, L4T R39.2.2, Ubuntu 24.04.5, power mode `MAXN_SUPER` (not the 25 W of the series above, so do not compare
them one to one); CUDA 13.2.86, GCC 13.3.0, Release (`-O3`), six CPU threads. Scene 960 x 720 with four rays per pixel,
800 x 600 CSS pixels of content at a device scale factor of 2 on the real X11 desktop, on a screen refreshing at 30 Hz,
the ceiling of every rate here. WebKitGTK 2.52.6 window in
development mode (sandbox disabled); Brave 158.1.100.62 with a temporary profile, opened by `--browser`. Each
configuration warms up for 15 s and is observed for 20 s: medians of the `--stats` lines. `--stats` writes at most one
line a second and counts whole images; an image of the CPU glass ball takes more than a second and gives a line of its
own, so its rate is the 17 or 18 lines of the 20 s, about 0.85 images/s.

**The computation alone** (`--benchmark`), 960 x 720 with 4 rays: opaque 44.0 ms on the CPU and 2.2 ms with CUDA (0.7 ms
of copy), glass 1119 ms and 33.6 ms (0.7 ms).

The board has no video encoder ([Jetson Orin](VIDEO.md#jetson-orin)): the page receives runs for the opaque ball, and for
the glass one JPEG, or pixels with `--no-video`. `bridge` leaves out the encoding.

| Ball, transport | Interface | Engine | compute | copy | pack | bridge | draw | displayed |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| opaque, runs | window | CPU | 44.8 ms | 0 | 1.1 ms | 4.9 ms | 5 ms | 15 images/s |
| opaque, runs | window | CUDA | 1.7 ms | 0.8 ms | 1.4 ms | 6.5 ms | 9 ms | 25 images/s (20 to 29) |
| glass, JPEG | window | CPU | 1132 ms | 0 | 0 | 3.4 ms | 13 ms | about 0.85 images/s |
| glass, JPEG | window | CUDA | 45.8 ms | 0.8 ms | 0 | 3.7 ms | 16 ms | 13 images/s |
| glass, pixels | window | CPU | 1117 ms | 0 | 0 | 23.9 ms | 1 ms | about 0.85 images/s |
| glass, pixels | window | CUDA | 45.1 ms | 0.8 ms | 0 | 34.5 ms | 1 ms | 12 images/s |
| opaque, runs | Brave | CPU | 44.2 ms | 0 | 1.0 ms | 3.1 ms | 7.1 ms | 16 images/s |
| opaque, runs | Brave | CUDA | 2.5 ms | 0.8 ms | 1.1 ms | 3.5 ms | 11.4 ms | 30 images/s |
| glass, JPEG | Brave | CPU | 1135 ms | 0 | 0 | 3.5 ms | 6.5 ms | about 0.85 images/s |
| glass, JPEG | Brave | CUDA | 42.0 ms | 0.8 ms | 0 | 2.4 ms | 13.5 ms | 15 images/s |
| glass, pixels | Brave | CPU | 1133 ms | 0 | 0 | 9.7 ms | 0.5 ms | about 0.85 images/s |
| glass, pixels | Brave | CUDA | 42.1 ms | 0.8 ms | 0 | 15.8 ms | 0.6 ms | 15 images/s |

Encoding the JPEG of the glass ball takes about 5 ms, which `--stats` reports as `encode` and the table leaves out; it
was read later in a run under a virtual X server, which also named the transport (`glass, JPEG`) and displayed 15
images/s.

One pass per configuration. An earlier pass the same day gave the same figures within a frame per second, except the
opaque CUDA ball in the window (17 images/s) and the JPEG against pixels of the glass one there (13 against 11).

JPEG shortens the transport and drawing (`bridge` and `draw`: 36 ms to 20 ms in the window with CUDA, the 5 ms of
encoding not counted)
and sends about a fortieth of the bytes (some 70 KB instead of 2.7 MB), which matters more to a browser on another machine than over loopback.
The rate gains little: one or two images per second in the window, nothing in Brave. Trying it for the opaque ball too, in
a prototype, raised no rate and made drawing slower, so that image stays as runs.

### Why the window trails the browser

A native window has no reason to be slower than a browser. Two things make it so on this board, both measured on
2026-12-07.

**WebKit does not use GPU buffers.** WebKit's own report (`webkit://gpu`) shows `Renderer: DMABuf (Supported buffers:
Shared Memory)`, from which we infer that each frame is drawn on the GPU, read back, and uploaded again by the window;
no trace of the buffers was taken. With `WEBKIT_FORCE_DMABUF_RENDERER=1` it reports `Hardware, Shared Memory`, and the
rates below rise. WebKit does not offer this by default on this
driver, so WebFront leaves it off unless the application asks with
[`WindowOptions::hardwareBuffers`](WEBKITGTK.md#gpu-buffers); the window displayed correctly with it in the captures
taken here, which says nothing of other drivers or of long runs. The example asks with:

```sh
build/examples/WebFrontHostLoop --engine cuda --hardware-buffers
```

**Raw pixels are slow to arrive.** The 2.7 MB of the glass ball sent as pixels show a bridge time of about 35 ms in the
window, 16 ms in Brave. Shared memory read by a web process extension avoids the WebSocket for the image. This was tried
with the [prototype of the image streams](IMAGE_STREAMS.md#why-the-other-tracks-were-not-selected), outside the example:
every image, opaque included, sent as pixels through it. With the same raw pixels and hardware buffers on both sides,
three passes each, the transport alone changes the bridge time from 34.5 to 3.4 ms and the glass ball from 11 to 17
images per second. That does not say which part of the WebSocket path takes the time.

The table below compares whole configurations, not the transport alone: the shared memory rows also drop the JPEG
encoding and decoding of the glass ball.

CUDA engine, two passes of each, images per second:

| Interface | Opaque ball | Glass ball |
| --- | ---: | ---: |
| window, as it is (runs, JPEG) | 24, 24 | 13, 14 |
| window, hardware buffers | 30, 30 | 14, 14 |
| window, hardware buffers and shared memory (prototype) | 30, 30 | 18, 18 |
| Brave (runs, JPEG) | 30, 30 | 15, 15 |

The hardware buffers of that table were asked with the variable. Measured again through `--hardware-buffers`, two passes
each: the opaque CUDA ball goes from 27 and 26 to 30 and 30 images/s, the glass one from 14 and 13 to 14 and 14, and the
CPU rates do not change (15 to 16 on the opaque ball, about 0.85 on the glass one).

With both, the window passes the browser on the glass ball, where the rate is not capped by the screen. The figures of
shared memory above are the prototype's; the [integrated path](#measurements-of-2026-12-08) is measured below.

### Measurements of 2026-12-08

The native window with the shared memory of the example, against the same window with `--no-shared-memory`. Same board,
software, scene and window as on [2026-12-07](#measurements-of-2026-12-07), `MAXN_SUPER`, 30 Hz screen, development mode
(sandbox disabled). Each configuration warms up for 15 s and is observed for 20 s: medians of the `--stats` lines, two
passes of each, seven for the opaque CUDA ball in the window without `--hardware-buffers`. A CPU image of the glass ball
takes more than a second and gives a line of its own: its rate is the 17 lines of the 20 s.

```sh
build/examples/WebFrontHostLoop --engine cuda --glass --stats                                  # shared memory
build/examples/WebFrontHostLoop --engine cuda --glass --stats --no-shared-memory --no-video    # pixels over the bridge
```

Through shared memory, in the window without `--hardware-buffers`:

| Ball | Engine | compute | copy | write | bridge | draw | displayed |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| opaque | CPU | 45 ms | 0 | 1.3 ms | 2.2 to 2.7 ms | 1 ms | 18 to 19 images/s |
| opaque | CUDA | 2 ms | 0.8 ms | 1.4 to 2.6 ms | 3.9 to 4.7 ms | 1 ms | 17 to 23 images/s |
| glass | CPU | 1136 ms | 0 | 0.4 ms | 4 to 5 ms | 1 ms | about 0.85 images/s |
| glass | CUDA | 44 ms | 0.8 ms | 0.4 ms | 3 ms | 1 ms | 18 images/s |

**The transport alone**, glass ball with CUDA, the same raw pixels on both sides, with and without
`--hardware-buffers`: over the bridge, a bridge time of 34 ms and 12 images/s; through shared memory, 3 ms and
18 images/s.

**Against what the bridge sends** (runs for the opaque ball, JPEG for the glass one), images per second:

| Transport | Window | opaque, CPU | opaque, CUDA | glass, CUDA |
| --- | --- | ---: | ---: | ---: |
| bridge | default | 15 to 16 | 17 to 27 | 13 to 14 |
| bridge | GPU buffers | 16 | 30 | 14 |
| shared memory | default | 18 to 19 | 17 to 23 | 18 |
| shared memory | GPU buffers | 19 | 30 | 18 |

Shared memory raises the rates the computation and the screen leave room to raise: the glass ball with CUDA, the opaque
one on the CPU. The opaque CUDA ball reaches the screen's 30 Hz with GPU buffers either way. Without them its rate
varies from run to run over both transports, and these passes do not separate the two. The CPU glass ball stays bound by
its computation.

## Limits

- The glass ball at the default quality is not usable on the CPU of the board (one image every 1.5 s); the interface
  stays responsive, and a lower quality or the CUDA engine is one click away.
- A CUDA failure after start (the device lost, for instance) ends the loop with its reason on the console; the example
  does not fall back to the CPU by itself.
- Settings are those of the host, shared by every connected browser; there is no per-browser scene.
- The example opens a native window when the engine is built and does not fall back to the browser when that window
  cannot open (no display): use `--browser`.
