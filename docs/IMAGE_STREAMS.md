# Sending images to the page: first measurements

Measurements for #769, on one machine, of what the page side of an image stream costs. They are **not** a comparison of
complete pipelines: no encoding on the host was measured.

## Configuration

AMD Ryzen 9 3900X, Linux x86_64, under Xvfb (no GPU acceleration to rely on), Release build, 2026-12-05. CEF
(Chromium 156) and WebKitGTK 6.0 (2.52.6). Mean of 30 iterations after one warm-up.

The frame is synthetic (gradients, a checkerboard, three bits of noise in one channel). Its JPEG at quality 0.85 is
very small (17 KB for 960 x 720): a camera image is typically many times larger, so the JPEG figures are optimistic.

`echo` is a call of a C++ function that returns the bytes it received: the frame travels **both ways** and is copied on
the C++ side. A stream from the host pays one of the two ways.

## Results

| | CEF 960x720 | CEF 1920x1080 | WebKitGTK 960x720 | WebKitGTK 1920x1080 |
| --- | --- | --- | --- | --- |
| Raw RGBA, bytes | 2.8 MB | 8.3 MB | 2.8 MB | 8.3 MB |
| JPEG, bytes | 17 KB | 41 KB | 17 KB | 41 KB |
| Raw echo | 24.8 ms | 75.8 ms | 32.8 ms | 90.4 ms |
| JPEG echo | 0.5 ms | 0.8 ms | 0.6 ms | 0.9 ms |
| Raw draw (`putImageData`) | 0.1 ms | 0.7 ms | 0.9 ms | 2.6 ms |
| JPEG decode and draw (`createImageBitmap`) | 2.0 ms | 6.2 ms | 14.9 ms | 35.1 ms |

`VideoDecoder.isConfigSupported` answered:

| Codec | CEF | WebKitGTK |
| --- | --- | --- |
| VP8 | yes | yes |
| VP9 | yes | yes |
| H.264 baseline | **no** | yes |

## What can be concluded

- Raw frames are dominated by the transport at these sizes; a compressed frame moves that cost to encoding and decoding.
- Where JPEG pays off depends on the engine: decoding costs several times more under WebKitGTK than under CEF here, and
  at 1920 x 1080 it alone exceeds a 30 images per second budget there.
- WebCodecs exists in both engines, but an H.264 stream cannot be assumed: the CEF build used here does not decode it.

No transport is selected. Still to measure: host-side encoding (software and NVENC), actual WebCodecs decoding latency,
shared memory, back-pressure under load, CPU load, WebView2, WKWebView and a Jetson Orin Nano.

## Running it again

`test/web/suite/bench/image-streams.mjs` is not part of the suite. Add `import '../bench/image-streams.mjs';` at the end
of `test/web/suite/specs/webfront-specs.mjs`, run the browser integration test with `ctest -V` and read the
`IMAGE-STREAMS` line. Keep the rest of the suite: the test program also requires what the regular specs report. The
suite then runs longer; raise its `--timeout` if it stops before the report.
