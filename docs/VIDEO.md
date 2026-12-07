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
  needs all those before it, so a packet that was encoded is never dropped. No B pictures: one image in, one packet out.
- `Unavailable` says that this machine cannot encode that way (no driver, no encoder, no session left). An application
  keeps another way to show its images.
- Both sides of an image are even. Use one encoder from one thread at a time.

## Building

```cmake
webfront_link_video(my_application)   # after find_package(WebFront) or add_subdirectory
```

| Backend | Where | What the build needs | What the machine needs |
| --- | --- | --- | --- |
| NVENC | Windows, Linux, WSL 2 | MIT interface headers (see below) | an NVIDIA GPU with a video encoder and its driver |

**NVENC needs no NVIDIA SDK and no CUDA toolkit.** The build uses the interface headers of the FFmpeg project
(`nv-codec-headers` 12.2.72.0, pinned by its SHA-256), and the program loads `nvEncodeAPI64.dll` and `nvcuda.dll` (Linux:
`libnvidia-encode.so.1` and `libcuda.so.1`) from the driver when it runs: 551.76 or newer on Windows, 550.54 or newer on
Linux. Under **WSL 2**, install the driver on Windows only, never a Linux driver inside WSL.

`WEBFRONT_VIDEO_NVENC` is `AUTO` by default: NVENC is built when the machine has the driver's encode library, and then the
first configuration downloads the headers. `ON` builds it anywhere (a build server without a GPU), `OFF` never. The
installed package downloads nothing: give it the headers with `WEBFRONT_NVCODEC_HEADERS_DIR`.

## Testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_TESTING=ON
cmake --build build --target video_encoder_test --parallel 2
build/test/unit/video_encoder_test --require NVENC   # without --require, a machine without an encoder is skipped
```

NVENC was run this way on Windows 11 (MSVC) and under WSL 2 (Ubuntu 26.10, GCC 15), with a GeForce RTX 4060 Ti and driver
617.42. The hosted CI runners have no GPU: they compile it and test that it says it is unavailable. The Jetson Orin Nano
has no video encoder.
