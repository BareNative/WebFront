# Sending images to the page

A host that produces images (a camera, a renderer, a CUDA computation) has several ways to put them on a canvas. This
page records the measurements of #769, the track selected from them and how to run both again.

## What to use

**Send JPEG frames over the bridge, let the page ask for the next one only once it has drawn the previous one, and keep
typed-array pixels as the fallback.** The runnable example is `examples/image-stream/`:

```bash
cmake --build build --target WebFrontImageStream --parallel 2
build/examples/WebFrontImageStream          # JPEG when the build found libjpeg
build/examples/WebFrontImageStream --raw    # the typed-array fallback
```

- The page calls `image.next(after, jpeg)` and receives the newest image after `after`. What it has no time for is
  skipped, so latency does not grow when the page or the network is slow. No `WebFront.js`, wire format or core change.
- JPEG is encoded with libjpeg, searched by default on Linux only (`-DWEBFRONT_IMAGE_STREAM_JPEG=ON` elsewhere, with a
  libjpeg of your toolchain). Without it, or when the page cannot decode, the pixels are sent as they are.
- Which format is faster depends on the engine and the machine. Under WebKitGTK, CEF and WebView2, JPEG had the lower
  latency; on the hosted macOS runner, where WKWebView decoded a JPEG slowly, raw pixels did as well at 960 x 720 and
  better at 1920 x 1080 (see below). Measure on your target; `--raw` is one option away.

The example asks for one image at a time. The benchmark keeps two in flight, so its throughput figures are higher than
the example's would be; its latencies at 30 images a second are the relevant comparison.

## What was measured

> **Pacing of the source (changed after the figures below were recorded).** The source ticks every 1/30 s. Earlier
> runs advanced the tick once per prepared frame, so when preparing a frame took longer than the period the ticks that
> went by were neither counted as skipped nor dropped, and the source could burst afterwards. The tick now moves to the
> first one in the future and the missed ticks are counted in `skippedPerSecond`
> (`test/web/ImageStreamPacing.hpp`, tested by `ImageStreamPacingTests`). **Figures recorded before this change that may
> be affected: the 30 images a second rows whose frame preparation is close to or above 33 ms, that is the Jetson
> 1920 x 1080 JPEG rows (libjpeg 34 ms) and, less, the Jetson 960 x 720 JPEG rows; their fps, skipped and latency are
> to be replaced.** The PC (encoding 2 and 6 ms) and the Windows and macOS runners (the page encodes there, the host
> only copies) prepare each frame well within the period and the maximum rate rows have no source tick, so they should
> not change; they are marked as recorded with the earlier pacing until measured again.

`image_stream_bench` (`test/web/ImageStreamBenchmark.cpp`) runs the same page in the engine of the browser tests. The
host holds 16 synthetic RGBA frames (gradients, a moving checkerboard, three bits of noise in every channel) and sends
them by one track; the page draws each frame, reads one pixel back, and acknowledges it. At most two frames are
unacknowledged. **Latency** is read on the host's clock from the start of a frame's preparation (JPEG encoding included)
to the reception of its acknowledgement, so it includes the way back of a small message. **CPU** is in cores: the host
process, and the engine's own processes (Linux and Windows). Each case runs 5 s after 1 s of warm-up, at 30 images a
second and as fast as the acknowledgements allow.

| Track | Host to page |
| --- | --- |
| raw-bridge | RGBA as a typed array, one bridge call per frame |
| raw-route | RGBA in one long response of an `addRoute` route, read with `fetch` |
| jpeg-bridge | JPEG quality 0.85 (libjpeg), bridge call, `createImageBitmap` |
| jpeg-route | the same JPEG through the route |
| raw-shared | WebKitGTK only, prototype: POSIX shared memory read by a web process extension, one copy in the web process |

Configuration: AMD Ryzen 9 3900X (24 threads), Ubuntu 26.04, GCC 16.1 Release, Xvfb (no GPU acceleration to rely on),
WebKitGTK 2.52.6 and CEF (Chromium 156), 2026-12-06, one run each. **The machine was not idle** (load average about 15
from other builds): compare the tracks of one table, and read small differences as noise.

### WebKitGTK

Latency is the median / 95th percentile in milliseconds; CPU is host + engine.

| Track | 960x720 at 30 fps: latency, CPU | 960x720 max fps | 1920x1080 at 30 fps: fps, latency, CPU | 1920x1080 max fps |
| --- | --- | ---: | --- | ---: |
| raw-bridge | 15.6 / 18.5, 0.68 + 0.58 | 97 | 29.9, 50.8 / 54.5, 0.81 + 1.41 | 40 |
| raw-route | 17.3 / 39.1, 1.01 + 1.53 | 59 | 21.3, 65.8 / 110, 1.29 + 3.05 | 22 |
| jpeg-bridge | 8.1 / 10.5, 0.72 + 0.31 | 190 | 30.1, 17.3 / 20.5, 0.82 + 0.49 | 75 |
| jpeg-route | 40.7 / 44.0, 0.64 + 0.31 | stalled | 30.1, 49.3 / 52.5, 0.82 + 0.53 | 55 |
| raw-shared | 2.9 / 4.8, 0.70 + 0.15 | 443 | 30.1, 6.0 / 8.6, 0.69 + 0.22 | 145 |

### CEF

| Track | 960x720 at 30 fps: latency, CPU | 960x720 max fps | 1920x1080 at 30 fps: fps, latency, CPU | 1920x1080 max fps |
| --- | --- | ---: | --- | ---: |
| raw-bridge | 8.1 / 11.3, 0.06 + 0.31 | 123 | 29.9, 21.6 / 26.1, 0.13 + 0.83 | 42 |
| raw-route | 12.0 / 18.7, 0.33 + 0.73 | 89 | 26.7, 53.9 / 80.2, 0.98 + 1.97 | 23 |
| jpeg-bridge | 5.5 / 6.7, 0.09 + 0.13 | 286 | 30.1, 18.7 / 23.9, 0.23 + 0.37 | 87 |
| jpeg-route | 6.0 / 7.1, 0.09 + 0.14 | 265 | 30.1, 18.5 / 22.9, 0.27 + 0.40 | 92 |

The WebKitGTK host figures are higher than the CEF ones for the same host work; the cause was not looked for.

A JPEG frame is about 81 KB at 960 x 720 and 238 KB at 1920 x 1080 (raw: 2.8 MB and 8.3 MB). libjpeg took about 2 ms
and 6 ms per frame; drawing it took the page 3 to 5 ms and 10 to 12 ms.

### WebView2 and WKWebView (hosted runners)

Recorded on 2026-12-06 by the `image_streams` dispatch of `BuildAndTest.yml`, Release builds, one run each, on GitHub's
hosted virtual machines: `windows-2025` (4 logical processors reported to the page, Edge WebView2 158) and `macos-26`
(3 reported, system WKWebView). Their GPU and the load of their physical hosts are unknown, so **do not compare these
figures with the tables above**. Neither host had a JPEG library: the page encoded the JPEG frames once, beforehand, so
**the latencies contain no encoding time** and are not comparable with the JPEG latencies above either. There is no
shared memory track, and on macOS the engine's CPU is not measured.

| Track, WebView2 | 960x720 at 30 fps: latency, CPU | 960x720 max fps | 1920x1080 at 30 fps: fps, latency, CPU | 1920x1080 max fps |
| --- | --- | ---: | --- | ---: |
| raw-bridge | 4.5 / 10.2, 0.02 + 0.21 | 218 | 30.0, 11.9 / 14.2, 0.07 + 0.49 | 76 |
| raw-route | 10.5 / 12.1, 0.32 + 0.57 | 98 | 30.0, 31.9 / 36.6, 1.08 + 1.61 | 32 |
| jpeg-bridge | 3.3 / 3.7, 0.02 + 0.13 | 405 | 30.0, 7.3 / 7.8, 0.02 + 0.26 | 147 |
| jpeg-route | 3.3 / 3.6, 0.02 + 0.15 | 396 | 30.0, 7.5 / 8.1, 0.04 + 0.29 | 149 |

| Track, WKWebView | 960x720 at 30 fps: fps, latency, host CPU | 960x720 max fps | 1920x1080 at 30 fps: fps, latency, host CPU | 1920x1080 max fps |
| --- | --- | ---: | --- | ---: |
| raw-bridge | 28.0, 17.0 / 31.0, 0.09 | 110 | 28.2, 24.6 / 41.0, 0.13 | 50 |
| raw-route | 25.4, 32.8 / 105, 0.45 | 32 | 12.6, 158 / 176, 0.60 | 10 |
| jpeg-bridge | 28.4, 18.1 / 42.2, 0.04 | 52 | 29.4, 34.6 / 72.3, 0.04 | 30 |
| jpeg-route | 17.2, 47.7 / 169, 0.04 | stalled | 24.6, 67.3 / 84.3, 0.10 | 31 |

The JPEG frames each engine encoded at "quality 0.85" differ in size: 53 KB and 153 KB under WebView2, 155 KB and 461 KB
under WKWebView. Drawing one took 2.5 ms and 6.5 ms under WebView2, 16 ms and 31 ms under WKWebView.

WebCodecs, same method as below (median / 95th percentile):

| Codec | WebView2 960x720 | WebView2 1920x1080 | WKWebView 960x720 | WKWebView 1920x1080 |
| --- | --- | --- | --- | --- |
| VP8 | 2.9 / 3.3 ms | 7.7 / 8.7 ms | 41 / 70 ms | 46 / 77 ms |
| VP9 | 2.7 / 3.2 ms | 7.3 / 8.3 ms | 27 / 53 ms | 39 / 51 ms |
| H.264 baseline (Annex B) | 2.3 / 2.8 ms | 6.3 / 7.3 ms | 29 / 39 ms | 37 / 51 ms |

### Jetson Orin Nano

Recorded on 2026-12-06 by a maintainer dispatch of the hardware validation (run 47639415990, WebKitGTK, 6 cores,
`aarch64`, JPEG encoded on the host with libjpeg, shared memory track present), one run each. **The runner is deliberately
throttled** ([JETSON_RUNNER](JETSON_RUNNER.md)): `nice 15`, idle I/O priority and a service limit of 1.5 cores, so the
host CPU column cannot exceed about 1.5 and every figure is that of a board that shares its time. The load of the board
besides the job is unknown. The figures are not comparable with the PC's.

| Track | 960x720 at 30 fps: fps, latency, CPU | 960x720 max fps | 1920x1080 at 30 fps: fps, latency, CPU | 1920x1080 max fps |
| --- | --- | ---: | --- | ---: |
| raw-bridge | 19.4, 69.1 / 114, 0.91 + 0.53 | 21.8 | 11.2, 165 / 186, 0.72 + 0.72 | 12.6 |
| raw-route | 9.4, 182 / 271, 0.75 + 0.70 | 10.0 | 4.6, 400 / 427, 0.52 + 0.96 | 4.8 |
| jpeg-bridge | 21.0, 69.7 / 103, 1.10 + 0.34 | 21.3 | 15.6, 99.8 / 156, 1.01 + 0.45 | 15.4 |
| jpeg-route | 13.6, 107 / 171, 1.16 + 0.29 | 19.0 | 10.0, 182 / 267, 1.05 + 0.42 | 11.1 |
| raw-shared | 27.4, 9.7 / 67.0, 1.20 + 0.23 | 56.3 | 23.8, 21.8 / 76.4, 1.14 + 0.30 | 36.0 |

libjpeg took 10 to 14 ms per frame at 960 x 720 and 34 ms at 1920 x 1080, on one thread: at 1080p the encoding alone is
the whole frame period. Drawing a JPEG took the page 30 to 42 ms and 44 to 58 ms. Frames were about the same size as on
the PC (81 KB and 238 KB). The WebCodecs test failed for VP8, VP9 and H.264 at both sizes (`EncodingError: Decode error`):
**no decoding figure** for the board.

What the board changes in the conclusions:

- **Holds:** the streamed route is the worst track everywhere, and shared memory the best by a wide margin. JPEG over the
  bridge is the better of the two portable tracks at 1920 x 1080 (15.6 fps and 100 ms, where raw reaches 11.2 fps and
  165 ms).
- **Differs:** at 960 x 720 JPEG and raw pixels are equal here (21.0 and 19.4 fps, 70 and 69 ms), because the host encoding
  and the page decoding cost what the transfer saves. **Neither portable track holds 30 images a second on the board,
  even at 960 x 720**, within the CPU limit of this runner; an unthrottled board was not measured. A host that needs 30
  images a second at 1080p on this class of hardware needs more than a single libjpeg thread.
- The host used about one core in every case, up against the runner's limit, which may bound the figures; they say how
  the board behaves under this limit, not what its hardware can do.

### Encoding on the host

`test/web/image-stream/host-encoders.sh` times ffmpeg 8.0.1 on the same frames (160 per size, RGBA input, conversion
included), wall / CPU milliseconds per frame and bytes per frame:

| Encoder | 960x720 | 1920x1080 |
| --- | --- | --- |
| mjpeg `-q:v 4` | 2.1 / 8.5, 32 KB | 4.1 / 25, 93 KB |
| libx264 ultrafast zerolatency | 2.7 / 12, 8 KB | 6.6 / 37, 16 KB |
| libvpx (VP8) realtime | 26 / 256, 17 KB | 36 / 368, 26 KB |
| libvpx-vp9 realtime | 13 / 44, 16 KB | 23 / 107, 18 KB |
| h264_vaapi (AMD GPU) | 1.9 / 6.7, 4 KB | 4.0 / 18, 8 KB |
| h264_nvenc, h264_v4l2m2m | unavailable on this machine | unavailable |

The encoders were not tuned to one quality, so sizes are not a comparison of compression. **NVENC was not measured**: this
machine has no NVIDIA GPU, and NVIDIA lists the Jetson Orin Nano without a hardware video encoder. **On the Jetson
runner the probe found** `/dev/dri/renderD128`, `/dev/dri/renderD129` and `/dev/nvidia0`, no `nvv4l2h264enc` GStreamer
element, and no `ffmpeg`, so no encoder was timed there: NVENC, and any host video encoder on the board, stay
unmeasured. Install `ffmpeg` or a GStreamer NVIDIA plugin set on the runner to change that.

### Decoding with WebCodecs

The page encodes 90 frames with the engine's `VideoEncoder`, then times each from `decode()` to the drawn output of the
same timestamp, one at a time (median / 95th percentile); a frame not given within 250 ms is counted as held back and not
timed. The content differs from the frames above.

The figures here and for WebView2 and WKWebView were recorded before the page matched outputs by timestamp. They are not
affected: a wrong match needed a held-back frame first, and every codec that decoded gave all 90 outputs in time, with
none held back.

| Codec | WebKitGTK 960x720 | WebKitGTK 1920x1080 | CEF 960x720 | CEF 1920x1080 |
| --- | --- | --- | --- | --- |
| VP8 | 5 / 7 ms | 10 / 14 ms | 4.2 / 5.4 ms | 10.3 / 13.2 ms |
| VP9 | 5 / 7 ms | 11 / 14 ms | 5.0 / 6.8 ms | 10.8 / 13.7 ms |
| H.264 baseline (Annex B) | `EncodingError: Decode error` | same | decoding not supported | decoding not supported |

## Why the other tracks were not selected

- **WebCodecs.** Decoding a frame costs about what decoding a JPEG does, or more (WKWebView on the hosted runner). What
  it saves is bandwidth, which the loopback does not lack. It needs a video encoder in the host: the software VP8 and
  VP9 timings above are close to or beyond the frame period at 1920 x 1080, and H.264, the codec with fast and hardware
  encoders, decodes under WebView2 and WKWebView but not under WebKitGTK (which accepts the configuration and then
  fails on the stream its own encoder produced; whether another H.264 stream decodes was not tried) nor the CEF build.
  Reconsider it for a remote browser on a narrow link.
- **Streamed route.** It depends on the engine. Under WebView2 and CEF its JPEG figures equal the bridge's. Under
  WKWebView it fell behind (17 and 25 images a second where 30 were asked, and the same stall of the unpaced 960 x 720
  JPEG case as under WebKitGTK). In WebKitGTK, at 30 images a second, a frame arrived about one frame period later than
  over the bridge, as if the end of each frame were held until more data came, and the unpaced 960 x 720 JPEG case
  stalled. Both WebKit engines being affected points to WebKit's side of the exchange; the cause was not identified.
  Raw frames were slower than over the bridge in all four engines (the server sends a route's body in chunks of 8 KiB,
  each read on a worker thread, which may explain it). One viewer also holds one of the 4 route worker threads for as
  long as it watches ([HTTP_ASSETS](HTTP_ASSETS.md#streaming-and-dynamic-routes-454)).
- **Shared memory.** By far the fastest, and the only track that holds 1920 x 1080 raw frames comfortably. It is not
  selected: it was prototyped for one embedded engine only, needs a native web process extension in the page's process,
  needs WebKitGTK's sandbox disabled (the development mode), offers nothing to a browser on another machine, and the
  prototype filters neither origin nor frame as [ADR-017](adr/ADR-017-acces-direct-aux-frontends.md) requires. ADR-017 is
  therefore unchanged. A zero-copy variant was tried and **fails**: giving the page an `ArrayBuffer` over the mapping
  (`jsc_value_new_array_buffer`) kills the web process with `Disabling Primitive gigacage is forbidden`.
  WebView2's shared buffers (measured at small sizes in ADR-017) were not tried with images; WKWebView has no public
  shared memory API; CEF was not prototyped.

## Not measured

- **Jetson Orin Nano: no figures.** The measurement is part of the manual hardware validation
  ([JETSON_RUNNER](JETSON_RUNNER.md)), but its job was skipped when dispatched: its guard still requires the repository
  name `ambroise-leclerc/WebFront`, which no longer matches since the move to BareNative. Changing that guard is a
  maintainer's decision.
- Host-side JPEG encoding on Windows and macOS, and the engine's CPU on macOS.
- A GPU-accelerated display, a physical screen, a browser on another machine.

## Running it again

On the Jetson, the full hardware validation builds for over an hour; to measure alone (about ten minutes once built), dispatch
a trusted branch with both inputs:

```bash
gh workflow run BuildAndTest.yml --ref <trusted-branch> -f jetson_orin=true -f jetson_orin_measure_only=true
```

The figures are the `image stream bench:`, `IMAGE-STREAMS` and `ENCODER` lines of the job log. The same workflow records
the other engines with `-f image_streams=true`. On a workstation:

```bash
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_EMBED_CEF=OFF \
  -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_WEBTEST_FRONTEND=WebKitGTK
cmake --build build-bench --target image_stream_report --parallel   # under xvfb-run without a display
test/web/image-stream/host-encoders.sh build-bench/test/web/image_stream_bench "$(mktemp -d)"
```

The report is `build-bench/image-streams.json`. For CEF, configure with `-DWEBFRONT_EMBED_CEF=ON` instead of the two
WebKitGTK options. The benchmark is never part of the default build or of CTest; the example is checked in a real
engine by the `ImageStreamExample-jpeg` and `ImageStreamExample-raw` cases.
