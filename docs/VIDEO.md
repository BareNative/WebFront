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

Ask for the next image only once the previous one is drawn: a packet that was encoded cannot be skipped. `VideoDecoder`
needs a secure context, so a browser on another machine over plain HTTP receives pixels. WebView2 and WKWebView decode
the stream; the CEF build has no H.264 decoder, and under WebKitGTK it depends on the machine: both fall back.
The [Boing Ball example](HOST_LOOP_EXAMPLE.md) works this way.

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

The backends are tried in that order. **Media Foundation needs nothing to install**: it is part of Windows (an N edition
wants the Media Feature Pack) and is loaded when the program runs.

**NVENC needs no NVIDIA SDK and no CUDA toolkit.** The build uses the interface headers of the FFmpeg project
(`nv-codec-headers` 12.2.72.0, pinned by its SHA-256), and the program loads `nvEncodeAPI64.dll` and `nvcuda.dll` (Linux:
`libnvidia-encode.so.1` and `libcuda.so.1`) from the driver when it runs: 551.76 or newer on Windows, 550.54 or newer on
Linux. Under **WSL 2**, install the driver on Windows only, never a Linux driver inside WSL.

`WEBFRONT_VIDEO_NVENC` is `AUTO` by default: NVENC is built when the machine has the driver's encode library, and then the
first configuration downloads the headers. `ON` builds it anywhere (a build server without a GPU), `OFF` never. The
installed package downloads nothing: give it the headers with `WEBFRONT_NVCODEC_HEADERS_DIR`.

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
617.42. The hosted CI runners have no GPU: they compile it and test that it says it is unavailable. The Jetson Orin Nano
has no video encoder. Media Foundation was run on the same Windows machine, where it reaches the NVIDIA encoder, and its
stream decoded in WebView2; no AMD or Intel GPU was available. Mean time to encode an image there, 100 images, 960 x 720
and 1920 x 1080: NVENC 1.7 and 4.6 ms, Media Foundation 2.7 and 7.3 ms; VA-API under WSL 2, 4.5 and 9.8 ms. VA-API was
run there only, on that NVIDIA GPU through Mesa's D3D12 driver, and its stream decoded in WebView2: no AMD or Intel driver
was tried.
