# Hardware video encoding

`include/webfront/components/video/` is an optional component that encodes the images of a host in H.264 on the video
encoder of its machine, behind one interface. Nothing else of WebFront includes it.

```cpp
#include <webfront/components/video/HardwareEncoder.hpp>

auto encoder = webfront::video::makeHardwareEncoder(1920, 1080);   // throws video::Unavailable without one
auto packet  = encoder->encode(rgba);                              // width * height * 4 bytes, R, G, B, A
```

- `makeHardwareEncoder` returns the first encoder of the build that opens on this machine; `encoder->name()` says which.
- One encoder is one stream for one viewer. The first packet is a keyframe (SPS, PPS, IDR, Annex B); every later one
  needs all those before it, so a packet that was encoded is never dropped. No B pictures: one image in, one packet out (an encoder of
  Windows that keeps images back shows them that many images late).
- `Unavailable` says that this machine cannot encode that way (no driver, no encoder, no session left). An application
  keeps another way to show its images.
- Both sides of an image are even, at most 16384. Use one encoder from one thread at a time.

## Showing it in the page

`BrowserVideo.hpp` keeps one stream per browser and holds the page script that decodes and draws it with WebCodecs.
The application keeps its own way to send pixels, used whenever video is not possible. A stream, and its encoder, ends
when its browser leaves; call `videos.release(ui)` for one that now wants pixels:

```cpp
webfront::video::BrowserVideo videos{app};               // the machine's hardware encoder
// the page, before its own script:
ui.addScript(webfront::video::pageScript);
// for each image of a browser that said it decodes video:
if (const auto video = videos.encode(ui, rgba, width, height))
    ui.jsFunction("show")(std::span<const std::uint8_t>{video->packet.bytes}, video->packet.keyframe);
else
    ui.jsFunction("showPixels")(pixels);
```

```js
const painter = webFrontVideo.painter(canvas);
const decodesVideo = await painter.accepts();             // tell the host with each request
const drawn = await painter.draw(packet, keyframe);       // false: ask again, accepts() is now false
```

`BrowserVideo` also writes into the sequence parameters of an encoder that leaves it out that no image is reordered
(`bitstream_restriction`): without it WKWebView keeps the images of VideoToolbox and the page waits in vain.

A `draw` that fails writes in the console which image it was, the time it took, the state and the queue of the decoder, and how
many images it had given: a decoder has 5 seconds for each.

Ask for the next image only once the previous one is drawn: a packet that was encoded cannot be skipped. `VideoDecoder`
needs a secure context, so a browser on another machine over plain HTTP receives pixels. WebView2 and WKWebView decode
the stream; the CEF build has no H.264 decoder, and under WebKitGTK it depends on the machine: both fall back.
The [Boing Ball example](HOST_LOOP_EXAMPLE.md) works this way.

## JPEG where there is no video

Some machines have a GPU but no video encoder, the Jetson Orin Nano among them. `makeHardwareJpegEncoder()` gives a JPEG
encoder there (nvJPEG, the GPU library of the CUDA toolkit), or throws `Unavailable`:

```cpp
auto encoder = webfront::video::makeHardwareJpegEncoder();
auto file    = encoder->encode(rgba, width, height);      // a whole JPEG, quality 85, 4:2:0
```

A JPEG stands alone: one encoder serves every browser and any size, and an image that is not needed may be skipped. The
page draws it with `createImageBitmap`, which needs no secure context. It is lossy, and not worth it for an image that
run lengths already shrink well.

The encoder may be used from another thread than the one that made it, and stays on the GPU that was current then. It
selects that GPU, not a CUDA context: a program that makes contexts of its own current (Driver API) keeps the same one
current to make, use and destroy it.

## Building

```cmake
webfront_link_video(my_application)   # after find_package(WebFront) or add_subdirectory
```

| Backend | Where | What the build needs | What the machine needs |
| --- | --- | --- | --- |
| NVENC | Windows, Linux, WSL 2 | MIT interface headers (see below) | an NVIDIA GPU with a video encoder and its driver |
| Media Foundation | Windows (MSVC) | nothing | a GPU whose driver brings an H.264 encoder: AMD, Intel, NVIDIA and others |
| VideoToolbox | macOS | nothing | the video encoder of the Mac |
| VA-API | Linux | the headers of libva (`libva-dev`) | `libva2`, `libva-drm2`, a driver that encodes H.264 and access to `/dev/dri/renderD*` |
| nvJPEG (JPEG, not video) | Linux | the headers of the CUDA toolkit | `libnvjpeg` and `libcudart` of that toolkit's major version, and an NVIDIA GPU |

The video backends are tried in that order. **Media Foundation needs nothing to install**: it is part of Windows (an N edition
wants the Media Feature Pack) and is loaded when the program runs.

**NVENC needs no NVIDIA SDK and no CUDA toolkit.** The build uses the interface headers of the FFmpeg project
(`nv-codec-headers` 12.2.72.0, pinned by its SHA-256), and the program loads `nvEncodeAPI64.dll` and `nvcuda.dll` (Linux:
`libnvidia-encode.so.1` and `libcuda.so.1`) from the driver when it runs: 551.76 or newer on Windows, 550.54 or newer on
Linux. Under **WSL 2**, install the driver on Windows only, never a Linux driver inside WSL.

`WEBFRONT_VIDEO_NVENC` is `AUTO` by default: NVENC is built when the machine has the driver's encode library, and then the
first configuration downloads the headers. `ON` builds it anywhere (a build server without a GPU), `OFF` never. The
installed package downloads nothing: give it the headers with `WEBFRONT_NVCODEC_HEADERS_DIR`.

`WEBFRONT_VIDEO_NVJPEG` is `AUTO` by default: built when `nvjpeg.h` and the `cuda_runtime_api.h` of CUDA 11 or newer are found
(`ON`, `OFF`).
No CUDA compiler is involved and nothing of the toolkit is linked.

**VA-API** is what AMD and Intel GPUs offer on Linux: install the driver of the GPU (`mesa-va-drivers` for AMD,
`intel-media-va-driver` for Intel) and put the user that runs the program in the group of the render node, usually
`render`. `vainfo` lists `VAEntrypointEncSlice` for a profile the GPU encodes. libva is loaded when the program runs, so a
program built with it still starts without it. `WEBFRONT_VIDEO_VAAPI` is `AUTO` by default (built when the headers are
there), `ON` or `OFF`. Under WSL 2, VA-API reaches the Windows GPU through Mesa: run the program with
`LIBVA_DRIVER_NAME=d3d12 GALLIUM_DRIVER=d3d12` (NVENC needs neither and comes first on an NVIDIA GPU).

## Testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_TESTING=ON
cmake --build build --target video_encoder_test --parallel 2
build/test/unit/video_encoder_test --require NVENC   # or "Media Foundation"; without --require, no encoder means skipped
```

NVENC was run this way on Windows 11 (MSVC) and under WSL 2 (Ubuntu 26.10, GCC 15), with a GeForce RTX 4060 Ti and driver
617.42. The hosted CI runners have no GPU: they compile it and test that it says it is unavailable. Media Foundation was run on the same Windows machine, where it reaches the NVIDIA encoder, and its
stream decoded in WebView2; no AMD GPU was available. Mean time to encode an image there, 100 images, 960 x 720
and 1920 x 1080: NVENC 1.7 and 4.6 ms, Media Foundation 2.7 and 7.3 ms; VA-API under WSL 2, 4.5 and 9.8 ms. VA-API has
encoded there only, on that NVIDIA GPU through Mesa's D3D12 driver, and its stream decoded in WebView2: no AMD driver nor
Intel's own VA-API driver was tried.

On an Intel Iris Plus 655 (Core i5-8279U, Windows 11 build 26200, driver 31.0.101.2146), Media Foundation passes the same
test. Mean time to encode an image, three series of 100 images after ten of warm-up: 4.3 to 4.4 ms at 960 x 720, 11.9 to 12.2 ms at
1920 x 1080 (p95 12.5 to 13.0 ms). Under WSL 2 on that machine (Ubuntu 26.04, Mesa 26.2.4), Mesa's D3D12 driver decodes
H.264 but offers no encoder: `makeHardwareEncoder` says so, and the test skips.

## Jetson Orin

Observed on 2026-12-07 on an Orin Nano Super 8 GB (L4T R39.2.2, CUDA 13.2, `nvgpu` driver stack):

- **No H.264 encoder.** The device tree marks `nvenc` disabled, and GStreamer has no `nvv4l2h264enc`. The NVENC backend is
  built (`libnvidia-encode.so.1` is in `/usr/lib/aarch64-linux-gnu/nvidia`) and says `Unavailable`: that library needs
  `libnvcuvid.so.1`, which the loader of this stack does not find. Given it by hand, NVENC still reports an unsupported
  device. The application falls back, as above.
- **JPEG** at quality 85 from an RGBA image in memory, one synthetic test image, mean of 100:

  | Encoder | 960 x 720 | 1920 x 1080 |
  | --- | ---: | ---: |
  | libjpeg-turbo, one core | 4.1 ms | 12.4 ms |
  | nvJPEG on the GPU (this component) | 2.2 ms | 4.5 ms |
  | NVJPG engine through GStreamer (`nvvidconv ! nvjpegenc`) | 4.7 ms | 11.9 ms |

  nvJPEG reports no hardware engine on Jetson and refuses its `HARDWARE` backend, so it computes on the GPU, beside the
  renderer. The NVJPG engine itself is fast (1.2 and 2.7 ms once the image is I420 in its memory), but turning RGBA into
  that on the VIC costs what it saves: WebFront has no backend for it.
- The NX and AGX modules have a video encoder, reached through NVIDIA's Multimedia API. WebFront has no backend for that
  API and none of those boards was tried.
