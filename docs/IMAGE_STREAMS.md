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
- At 960 x 720 the fallback is usable on a desktop; at 1920 x 1080 and 30 images a second it costs a large part of the
  frame period (see below).

The example asks for one image at a time. The benchmark keeps two in flight, so its throughput figures are higher than
the example's would be; its latencies at 30 images a second are the relevant comparison.

## What was measured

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
machine has no NVIDIA GPU, and NVIDIA lists the Jetson Orin Nano without a hardware video encoder.

### Decoding with WebCodecs

The page encodes 90 frames with the engine's `VideoEncoder`, then times each from `decode()` to the drawn output, one at a
time (median / 95th percentile). The content differs from the frames above.

| Codec | WebKitGTK 960x720 | WebKitGTK 1920x1080 | CEF 960x720 | CEF 1920x1080 |
| --- | --- | --- | --- | --- |
| VP8 | 5 / 7 ms | 10 / 14 ms | 4.2 / 5.4 ms | 10.3 / 13.2 ms |
| VP9 | 5 / 7 ms | 11 / 14 ms | 5.0 / 6.8 ms | 10.8 / 13.7 ms |
| H.264 baseline (Annex B) | `EncodingError: Decode error` | same | decoding not supported | decoding not supported |

## Why the other tracks were not selected

- **WebCodecs.** Decoding a frame costs about what decoding a JPEG does. What it saves is bandwidth, which the loopback
  does not lack. It needs a video encoder in the host: the software VP8 and VP9 timings above are close to or beyond the
  frame period at 1920 x 1080, and H.264, the codec with fast and hardware encoders, did not decode in either engine
  tested (WebKitGTK accepts the configuration and then fails on the stream its own encoder produced; whether another
  H.264 stream decodes was not tried). Reconsider it for a remote browser on a narrow link.
- **Streamed route.** In WebKitGTK, at 30 images a second, a frame arrived about one frame period later than over the
  bridge, as if the end of each frame were held until more data came, and the unpaced 960 x 720 JPEG case stalled. CEF
  showed no such delay, which points to the WebKit side of the exchange; the cause was not identified. Raw frames were
  slower than over the bridge in both engines (the server sends a route's body in chunks of 8 KiB, each read on a worker
  thread, which may explain it). One viewer also holds one of the 4 route worker threads for as long as it watches
  ([HTTP_ASSETS](HTTP_ASSETS.md#streaming-and-dynamic-routes-454)).
- **Shared memory.** By far the fastest, and the only track that holds 1920 x 1080 raw frames comfortably. It is not
  selected: it was prototyped for one embedded engine only, needs a native web process extension in the page's process,
  needs WebKitGTK's sandbox disabled (the development mode), offers nothing to a browser on another machine, and the
  prototype filters neither origin nor frame as [ADR-017](adr/ADR-017-acces-direct-aux-frontends.md) requires. ADR-017 is
  therefore unchanged. A zero-copy variant was tried and **fails**: giving the page an `ArrayBuffer` over the mapping
  (`jsc_value_new_array_buffer`) kills the web process with `Disabling Primitive gigacage is forbidden`.
  WebView2's shared buffers (measured at small sizes in ADR-017) were not tried with images; WKWebView has no public
  shared memory API; CEF was not prototyped.

## Not measured

- WebView2 and WKWebView: no maintainer machine used here runs them. The `image_streams` dispatch of `BuildAndTest.yml`
  records them on hosted runners (artifacts `image-streams-*`); their host has no JPEG library, so the page encodes the
  JPEG tracks and there is no host encoding figure. On macOS the engine's CPU is not measured. **No figures are recorded
  here yet.**
- Jetson Orin Nano: measured by a manual dispatch of the hardware validation ([JETSON_RUNNER](JETSON_RUNNER.md)). **No
  figures are recorded here yet.**
- A GPU-accelerated display, a physical screen, a browser on another machine.

## Running it again

```bash
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_EMBED_CEF=OFF \
  -DWEBFRONT_EMBED_WEBKITGTK=ON -DWEBFRONT_WEBTEST_FRONTEND=WebKitGTK
cmake --build build-bench --target image_stream_report --parallel   # under xvfb-run without a display
test/web/image-stream/host-encoders.sh build-bench/test/web/image_stream_bench "$(mktemp -d)"
```

The report is `build-bench/image-streams.json`. For CEF, configure with `-DWEBFRONT_EMBED_CEF=ON` instead of the two
WebKitGTK options. The benchmark is never part of the default build or of CTest; the example is checked in a real
engine by the `ImageStreamExample-jpeg` and `ImageStreamExample-raw` cases.
