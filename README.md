<div align="center">

# <img src="docs/images/webfront-icon.svg" width="24" height="24" alt=""> BareNative WebFront

**The native GUI that C++ was missing. GPU speed, modern interfaces, one header-only C++23 library.**

Not a tool for making websites: a window for your C++ application. Your engine draws in it at its own pace, with Vulkan or Metal. Over the scene or beside it, an animated interface in TypeScript, with React or the browser packages you choose, shown by the web engine your system already has. No dependency and no development environment to install: WebFront uses neither Node.js nor npm.

[English](README.md) · [Français](docs/README.fr.md) · [简体中文](docs/README.zh-CN.md)

[See it](#see-it) · [Performance](#fast-and-measured) · [Who uses it](#built-with-webfront) · [How it works](#how-it-works) · [Build it with an agent](#describe-the-interface-your-agent-builds-it) · [Hello World](#hello-world) · [Platforms](#platforms-and-deployment) · [Website and book](https://webfront.fr/en/)

<a href="https://github.com/ambroise-leclerc/ScanForge"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/hero.webp" width="100%" alt="ScanForge, a WebFront application: a gallery of cards floats over a galaxy of points, the Mont-Saint-Michel assembles itself from its point cloud, then its colours change in a wave from the centre"></a>

<sub><a href="https://github.com/ambroise-leclerc/ScanForge">ScanForge</a>, a WebFront application, recorded by the program itself in real time. Vulkan draws the 226-million-point survey; the cards, the dock and the panels are a React page. Data: IGN LiDAR HD and orthophotos.</sub>

[![CI](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml/badge.svg?branch=develop)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Windows · MSVC](https://img.shields.io/badge/CI-Windows%20%C2%B7%20MSVC-0078D4)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![macOS · Apple Clang](https://img.shields.io/badge/CI-macOS%20%C2%B7%20Apple%20Clang-555555)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Linux · GCC](https://img.shields.io/badge/CI-Linux%20%C2%B7%20GCC-E95420)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Linux · aarch64](https://img.shields.io/badge/CI-Linux%20%C2%B7%20aarch64%20%C2%B7%20GCC%2013-E95420)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Jetson Orin](https://img.shields.io/badge/CI-Jetson%20Orin-76B900)](docs/JETSON.md)
[![Android · API 28+](https://img.shields.io/badge/CI-Android%20%C2%B7%20API%2028%2B%20%C2%B7%20emulator-3DDC84)](docs/ANDROID.md)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C)](CMakeLists.txt)
[![Header-only](https://img.shields.io/badge/library-header--only-2EA043)](include/)

</div>

## See it

<table>
<tr>
<td width="50%"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/glass.webp" width="100%" alt="The dock grows under the pointer and the panels change shape over the Eiffel Tower"><br><b>Transparent panels, native glass.</b> The dock and the panels are HTML animated with React and Motion. The page sends their outline to the engine, and a Vulkan pass bends and blurs the scene behind them.</td>
<td width="50%"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/reveal.webp" width="100%" alt="The point cloud of San Francisco assembles itself from its centre"><br><b>13 billion points, streamed.</b> The view decides which parts of San Francisco to read. The page never receives a point: it sends commands and shows the telemetry. Data: USGS 3DEP.</td>
</tr>
</table>

While the view of San Francisco turns, ScanForge draws **25 million points in 9.5 ms of GPU time per frame, at 60 frames a second**, in a 1600 × 1000 window. That is [its own measure](https://github.com/ambroise-leclerc/ScanForge/blob/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/README.md#how-it-works), on Linux with a Radeon AI PRO R9700 and a virtual 60 Hz screen, so 60 is the ceiling. WebFront's own measurements cover Windows, macOS and Linux.

## Fast, and measured

Your engine writes to a surface of the window, not to a web page: no frame is encoded, copied into JavaScript or sent through the bridge.

| | Measured | Where |
| --- | --- | --- |
| **120 images a second on an integrated GPU** | 119.9 to 120.1 displayed, for 0.8 ms of GPU time each, with the interface beside the scene, over it, or absent | Intel Iris Plus 655, Windows 11, 120 Hz screen |
| **A busy page does not stop the scene** | JavaScript blocked for one second: 60 images out of 60 reached the display, 120 out of 120 at 120 Hz (on Windows, the composed desktop) | Apple M2 at 60 Hz; Windows 11 at both |
| **The processor stays yours** | 1 to 3 % of one core for the application at 60 images a second, 6 to 19 % at 120 | Windows 11: RTX 4060 Ti at 60 Hz, Intel Iris Plus 655 at 120 Hz |
| **A call from the page to C++ and back** | 0.14 ms, median | WebKitGTK, Ryzen 9 3900X, machine under load |
| **An embedded page paints at once** | about 24 ms from the start of its navigation to its first paint, for an empty page; what yours draws comes on top | WebKitGTK, same processor, machine idle |

These are the figures of the machines named, with the light scene of the [example](docs/NATIVE_RENDERING_EXAMPLE.md): a heavier scene costs what your engine makes it cost. The conditions, the other systems and what was not reached are in [native GPU rendering](#native-gpu-rendering), the [matrix](docs/NATIVE_RENDERING_MATRIX.md), the [bridge benchmark](docs/BUILD_TIME_STUDY.md#a-lower-optimization-level-for-the-application-unit-1228) and [start-up and memory](docs/PERFORMANCE.md), which also says what the system's web engine takes: about 195 MiB for an empty window on Linux.

## Built with WebFront

<table>
<tr>
<td width="50%"><a href="https://github.com/UnusMundusWave/Halo"><img src="https://raw.githubusercontent.com/UnusMundusWave/Halo/443a473090a344365953df6ff08ade560bd2deb3/docs/images/galaxy.webp" width="100%" alt="Halo: the words of an answer light up in a galaxy of 4,864 words, joined to the text by threads"></a><br><b><a href="https://github.com/UnusMundusWave/Halo">Halo</a>.</b> A 95-billion-parameter language model, seen from the inside while it answers. The C++ and Vulkan engine carries the probes; the page draws what they read, live.</td>
<td width="50%"><a href="https://github.com/james-smith-not-an-ia/fractal-explorer"><img src="https://raw.githubusercontent.com/james-smith-not-an-ia/fractal-explorer/929f7c5d0fd53413231a7bba34bd112a7983d3ba/docs/images/mandelbulb.jpg" width="100%" alt="FractalExplorer: the Mandelbulb under translucent panels"></a><br><b><a href="https://github.com/james-smith-not-an-ia/fractal-explorer">FractalExplorer</a>.</b> Twelve fractals in two and three dimensions, computed by Vulkan as you move, under panels of glass.</td>
</tr>
<tr>
<td width="50%"><a href="https://github.com/camille-martin-paris/ImpactSim"><img src="https://raw.githubusercontent.com/camille-martin-paris/ImpactSim/8a90b05e80a681af211fa8c4f6691a72b5857a8f/docs/interface.gif" width="100%" alt="ImpactSim: a saloon against an SUV, played in several views"></a><br><b><a href="https://github.com/camille-martin-paris/ImpactSim">ImpactSim</a>.</b> A vehicle crash simulator for teaching: four solvers, articulated dummies, a Vulkan renderer.</td>
<td width="50%"><a href="https://github.com/ambroise-leclerc/VoxelKit"><img src="https://raw.githubusercontent.com/ambroise-leclerc/VoxelKit/689b22cf3cc8c9a0221ec32aa98d4d557aafba86/docs/images/vortex.jpg" width="100%" alt="VoxelKit: a volume in space and its three linked cuts"></a><br><b><a href="https://github.com/ambroise-leclerc/VoxelKit">VoxelKit</a>.</b> Medical and scientific volumes over time, cut in any direction, annotated and measured.</td>
</tr>
<tr>
<td width="50%"><a href="https://github.com/james-smith-not-an-ia/BeamFormers"><img src="https://raw.githubusercontent.com/james-smith-not-an-ia/BeamFormers/6af5b2834dfb1522f4570e90eeb70700a539fdfc/docs/images/matrix.jpg" width="100%" alt="BeamFormers: a matrix of 144 elements forms a volume"></a><br><b><a href="https://github.com/james-smith-not-an-ia/BeamFormers">BeamFormers</a>.</b> How arrays of ultrasound transducers form images, simulated on the GPU while you move the controls.</td>
<td width="50%"><a href="https://github.com/ambroise-leclerc/SiliconForge"><img src="https://raw.githubusercontent.com/ambroise-leclerc/SiliconForge/9179e443ca332bf3fd31fd7af443ab651187da76/docs/images/counter.png" width="100%" alt="SiliconForge: a counter on a breadboard, its signals and the registers of the processor"></a><br><b><a href="https://github.com/ambroise-leclerc/SiliconForge">SiliconForge</a>.</b> A microcontroller emulator: a cycle-accurate core, a breadboard, a logic analyser and a serial monitor.</td>
</tr>
</table>

<sub>Images from the projects themselves, under their own licences; each one links to its repository.</sub>

And [ScanForge](https://github.com/ambroise-leclerc/ScanForge) above, [LocalMind](https://github.com/BareNative/LocalMind) (large language models on your own machine), [Partition](https://github.com/ambroise-leclerc/Partition) (learning the piano with a score that follows you) and [WorldBolt](https://github.com/ambroise-leclerc/WorldBolt) (a research workshop for world models). The [list of public projects](docs/WEBFRONT_USERS.md) gives the build file and the version of each. Yours is welcome there.

## How it works

```mermaid
flowchart LR
    subgraph window ["One native window"]
        P["Page: TypeScript, React, transparent"]
        S["Surface lent by WebFront"]
    end
    E["Your engine: Vulkan or Metal, its own thread"]
    E -- "images, never through the bridge" --> S
    P -- "commands, typed" --> E
    E -- "telemetry, typed" --> P
```

- **Native where it counts.** The engine keeps its GPU device, its thread and its pace. No frame is encoded or sent to the page, and a page blocked for one second did not stop the scene beside it in our [tests on Windows and macOS](docs/NATIVE_RENDERING_MATRIX.md).
- **Modern where it shows.** CSS transparency and animation, React, Motion, web fonts: `wf` installs packages that run in a browser and locks their versions.
- **Header-only.** Include `<webfront/WebFront.hpp>`, link `WebFront::WebFront`, and embed the finished interface in your executable.

**Where the page can cover the scene:** on Windows and Linux, after a [check](docs/NATIVE_RENDERING_MATRIX.md) that the application runs on the display. On macOS, WebFront places the page beside the scene, because the public API keeps the web view opaque. Without a GPU engine, the same interface runs on every [supported platform](#platforms-and-deployment), in a native window or a browser.

## Describe the interface, your agent builds it

Coding agents already know TypeScript, CSS and React. WebFront gives them the rest of the loop through MCP: create, preview in your application's window, check the types against your C++ functions, test and embed. A request can be as short as this:

```text
Add a floating dock at the bottom of the window that grows under the pointer, and a translucent
panel that slides in to choose the palette and the point size. Use React and Motion, call the
C++ function "viewer.set", keep the rest of the page transparent, then check, test and preview it.
```

You change a sentence and see the result in the preview; the C++ functions and the engine stay yours. ScanForge's whole page (gallery, dock, panels, English and French) is **1,077 lines** of TypeScript and CSS. [Set up your agent →](#developing-with-an-agent)

## From the first window to the executable

WebFront is a C++ UI framework that produces modern, reactive interfaces. It is a header-only C++23 library: your application logic stays in C++, the UI is built with TypeScript, React and browser-compatible packages, and the finished application ships as a single executable.

Your application can open its own development environment with `app.bootstrap("developer")`. In that window, `wf` builds and previews the UI, checks types and runs Jasmine tests. You can work in the terminal or let a coding agent drive the same workflow over MCP. There is no dependency and no development environment to install. WebFront compiles TypeScript UI frameworks such as React, Preact, Solid or Lit, locks their versions and embeds them in the application executable, without Node.js or npm.

When the UI is ready, embed its assets in the executable. This produces a compact, self-contained app that runs offline in a native window or via a web browser on embedded and headless systems.

<a href="#game-of-life-from-console-to-native-application"><img src="docs/images/life-bootstrap.gif" width="100%" alt="Game of Life walkthrough: the C++ application beside the WebFront window, where wf create life, dependency installation and wf preview bring the React interface up below the terminal"></a>

The animation shows the C++ application and the Game of Life example, with terminal output and timing condensed and the preview expanded for readability. [Follow the walkthrough below ↓](#game-of-life-from-console-to-native-application)

## What you get

- **Develop with a coding agent.** Let it create the UI, install packages, preview, test and embed through MCP. With the permissions you grant, it can inspect the running application, interact with its interface and call selected C++ functions. [Agent workflow →](#developing-with-an-agent) · [Automation →](#let-an-agent-drive-your-application)
- **See your C++ state live.** In the developer environment, inspectors show the registered C++ functions and their calls, the connected browsers, the locked packages, the bridge, and the objects you declare with `app.watch`, refreshed while the interface runs. [Try it with Life →](#5-try-the-result) · [Watches →](docs/WATCHES.md)
- **Build with locked dependencies.** The pinned developer environment is verified with SHA-512 and cached on first use. The project manifest and lockfile record the dependencies for your team and your agents. [Developer environment →](docs/DEVELOPER_ENVIRONMENT.md)
- **Give existing C++ software a UI.** Keep your event loop, worker threads, device control and SIMD or CUDA workloads. Open a native window or use the system browser, and run multiple applications or windows side by side. [Host integration →](docs/HOST_INTEGRATION.md)
- **Render at native GPU speed.** Present your own Vulkan or Metal scene in the application's window, with the web interface beside it or, where the platform allows, over it. No pixel crosses the bridge, and your engine keeps its own thread and pace even when the page is busy. [Measured results →](#native-gpu-rendering) · [Native rendering →](docs/NATIVE_RENDERING.md)
- **Move typed data directly.** Numeric arrays, packed bitsets, standard containers and your own described structures cross a binary WebSocket bridge without JSON or base64 conversion. C++ can stream values to the page, calls can be cancelled or time-limited, and `wf check` verifies the page against your C++ functions. [Bridge types →](docs/BRIDGE_TYPES.md) · [Execution model →](docs/ASYNC_EXECUTION.md)
- **Test and ship your application.** Use the browser test runner, accessibility checks and the public `webfront::bdd` framework alongside your CMake build. Embed the finished UI, build a platform installer with its bill of materials, and replace executables with signed updates. [Test →](#test-your-application) · [Accessibility →](docs/ACCESSIBILITY.md) · [Distribution →](docs/DISTRIBUTION.md)
- **Choose your UI stack.** Use TypeScript, React and browser-compatible packages, or build DOM islands directly from C++. Optional forms and inspectors derive from C++ type descriptors. [DOM →](docs/DOM.md) · [React →](docs/REACT.md) · [Forms →](docs/FORMS.md)

**Website and book: [webfront.fr](https://webfront.fr/en/)** · [The WebFront Book](https://webfront.fr/en/book/) · [Documentation](docs/) · [Changelog](docs/CHANGELOG.md)

## Platforms and deployment

> **Start with the native window and the web engine of the system**: WebKitGTK on Linux, WKWebView on macOS, WebView2 on Windows. No browser is downloaded nor shipped with the application. **CEF is a last resort**: enable it only when a verified need rules out the engine of the system, and write down which. A missing system package is not such a need: install it.

| Target | Interface options | Validation scope |
| --- | --- | --- |
| Windows | Native WebView2, system browser; CEF (last resort) | Desktop CI with MSVC; WebView2 needs the Evergreen runtime |
| macOS 13.3+ for the native window | System WKWebView, system browser; CEF (last resort) | Desktop CI with AppleClang |
| Linux | Native WebKitGTK 6.0, system browser; CEF (last resort) | Desktop CI with GCC; extended Clang coverage |
| iPhone and iPad (iOS 16.4+) | System WKWebView under UIKit, no socket | **Simulator only** (CI `ios-simulator`, level S3); no device qualified; see the [iOS guide](docs/IOS.md) |
| Android (API 28+) | System WebView in an `Activity`, no socket, no permission; AAR of the host and the headers | **Emulator in CI** (`android-emulator`, `android-direct-view`, `android-life`, level S3) and **one tablet qualified by hand** (Android 13, arm64); no other device; see [Android](#android) |
| Linux ARM64 / NVIDIA Jetson | WebKitGTK where available, system browser; CEF (last resort) | GCC 13 ARM64 CI and on-board **Orin Nano Super 8 GB** validation; see the [Jetson guide](docs/JETSON.md) |

Designed to follow standard C++ across platforms, the core uses standard facilities and a replaceable networking provider. The default browser path avoids linking a native GUI toolkit or web-view engine. A target needs a suitable **C++23 compiler and standard library, OS networking and threads, and a browser**. GCC 13 is the best-effort minimum; the [support policy](docs/adr/ADR-022-profils-et-niveaux-de-support.md) defines tested toolchains and support levels.

**No dependencies. No separate WebFront runtime.** The core follows the standard C++ networking and execution model. While these facilities are being standardized and adopted by standard libraries, CMake supplies pinned external implementations: the maintained `stdnet` networking layer and, when needed, `stdexec` for senders. These provide the interim implementation at build time; there is no WebFront library binary to install. Native web views retain their platform requirements. The developer environment caches verified tools and packages on first use; the embedded production build needs neither that cache nor the UI sources.

### Android

WebFront runs in the system WebView of an `Activity`, with no listening socket and no `INTERNET` permission: the page's resources come
from your application's own server over a connection that crosses no network, and the bridge goes through one message port of the WebView
(ArrayBuffer messages where the WebView carries them, strings elsewhere). Your C++ is compiled by your own NDK build against the headers; the only
code that cannot be a header is a small Java host, shipped in an **AAR** that also carries the headers as a header-only Prefab package
(no compiled library, no permission).

**Support level.** Android is optional and **not a supported level yet**. CI builds it with NDK r30 (API 28 is the floor) and runs it on an API 35
emulator: the unit scenarios, then a real application (resources, bridge, lifecycle, dialogs, file chooser, downloads, back, keyboard), Hello World
and the Game of Life, built from the AAR alone. One tablet (CUBOT Tab S9, Android 13, arm64-v8a, WebView 159) was qualified by hand. No
other device was, and the time the system grants before it suspends your process was not observed. One page per application; the application's
MCP and the code mode are not offered; the shared Jasmine suite does not run over the direct view. [docs/PROJECT_STATUS.md](docs/PROJECT_STATUS.md) has the exact scope.

**Try it.** From a checkout, with the Android SDK, NDK r30, JDK 17, Gradle 9, CMake 4 and an emulator or a device on `adb`:

```bash
test/mobile/RunAndroidExamples.sh                       # builds the AAR and Hello World, runs it, checks the bridge
WEBFRONT_EXAMPLES_VARIANT=release test/mobile/RunAndroidExamples.sh   # the production builds, which must start
```

**In your application**, add the AAR and turn Prefab on, then link the headers from your CMake project:

```kotlin
android { buildFeatures { prefab = true } }
dependencies { implementation("org.webfront:webfront:<version>") }
```

The [Android guide](docs/ANDROID.md) starts from a clean machine and builds Hello World and the Game of Life; [distribution](docs/DISTRIBUTION.md) says how the AAR is made and
consumed. A release build of the Game of Life, with its React interface embedded, is about 3.2 MB for arm64. The AAR is not on a public registry: Maven Central is planned once the project is stable.

### CUDA and embedded applications

**Keep CUDA in your C++ application, including on NVIDIA Jetson Orin Nano.** WebFront does not prescribe the compute backend: your host loop or workers run CPU or CUDA code, while the web interface changes parameters and displays results through typed arrays. Keep `.cu` translation units separate from the C++23 WebFront headers when the CUDA compiler requires it. No CUDA toolkit is needed for applications that do not use CUDA.

**The included [Boing Ball example](docs/HOST_LOOP_EXAMPLE.md) runs on CPU or CUDA.** A checkered ball bounces above a reflective floor; switch to tinted glass to reveal reflection, refraction and coloured light beams. Every pixel is computed by the C++ host, while the page displays on a canvas what it receives: pixels in a typed array, [video or JPEG](docs/VIDEO.md) where the machine can encode them. The same host loop works with a native window or the system browser.

![CUDA Boing Ball animation in a native window on Jetson Orin Nano: checkered ball, then illuminated glass](docs/images/host-loop-boing.gif)

```bash
cmake --build build --target WebFrontHostLoop --parallel 2
build/examples/WebFrontHostLoop --quality 0
# On a CUDA-equipped build and device:
build/examples/WebFrontHostLoop --engine cuda --glass --stats
```

With a multi-configuration generator such as Visual Studio, replace `build/examples/` in the commands above with `build/examples/Debug/`, or `build/examples/Release/` after building with `--config Release`. The executable is named `WebFrontHostLoop.exe`.

Run these commands from the repository root after configuration. CUDA detection is automatic; `-DWEBFRONT_HOST_LOOP_CUDA=OFF` builds the complete CPU example without the toolkit. Add `--browser` to select the system browser. The [example guide](docs/HOST_LOOP_EXAMPLE.md) covers quality, benchmarking and the separate CUDA compiler configuration.

**Qualified on Jetson Orin Nano Super 8 GB:** real-board builds, CPU/CUDA rendering, native-window and bridge tests, and sandboxed distribution checks. A trusted [hardware validation workflow](docs/JETSON_RUNNER.md) complements hosted ARM64 CI. See the [board qualification](docs/JETSON.md) and [rendering measurements](docs/HOST_LOOP_EXAMPLE.md) for the tested software stack and scope. NX/AGX and other JetPack versions require their own qualification; accelerated rendering inside WebKit's sandbox is not established by these results.

On Linux, WebKitGTK defaults to development mode with its sandbox disabled. For distribution, select `-DWEBFRONT_DISTRIBUTION=ON` and package the application's sandbox profile where required. [Development and distribution →](docs/WEBKITGTK.md#development-and-distribution)

## Native GPU rendering

**Your engine draws straight into a native surface, and the web page drives it.** New in 1.6: WebFront lends your engine a surface of the application's window. The engine keeps its GPU device, its thread and its pace; the interface sends commands and receives telemetry through the bridge. No frame is encoded or sent to the page.

The included [example](docs/NATIVE_RENDERING_EXAMPLE.md) ray traces the Boing Ball in a compute shader. Measured on physical screens, at 120 Hz in the first row and 60 Hz in the others, with the interface in a panel beside the scene:

| System | Scene | Displayed interval, p50 / p99 | GPU time per frame, p50 |
| --- | --- | ---: | ---: |
| Windows 11, Intel Iris Plus 655, Vulkan | 700 × 640 | 8.3 / 8.8–8.9 ms | **0.8 ms** |
| Windows 11, RTX 4060 Ti, Vulkan | 1100 × 640 | 16.7 / 19.6–20.5 ms | **0.5 ms** |
| macOS 27, Apple M2, Metal | 1480 × 1280 | 16.67 / 16.67 ms | **1.4 ms** |
| Linux (Wayland), Radeon AI PRO R9700, Vulkan | 2560 × 1440 | 16.67 / 16.67–50.00 ms | not measured |

- **The screen sets the pace.** At 120 Hz, the integrated GPU of an Intel laptop processor displayed 119.9 to 120.1 images a second, with the interface beside the scene, over it, or absent. At 60 Hz, the Windows and macOS runs displayed 59.8 to 59.9; on Linux the engine produced 60 a second, on a machine loaded by other work. A frame lasts 16.67 ms at 60 Hz, so the GPU times above leave most of it to your scene.
- **A busy page does not stop the scene.** With the page's JavaScript blocked for one second, 60 frames still reached the screen on macOS and the composed desktop on Windows, 120 of them at 120 Hz.
- **Little CPU.** On Windows, the process used 1 to 3 % of one core with the GPU engine at 60 Hz, 6 to 19 % at 120 Hz on the Intel one.

These are observations of one or two machines per system, at the example's light load (one pass on Windows and macOS, two on Linux); a heavier scene costs more. From a camera change posted in C++ to its display, the median was 56 to 67 ms on macOS and 76 to 91 ms on Windows at 60 Hz, 20 to 27 ms at 120 Hz. The Windows times are those of the composed desktop, not of the panel's pixels. The [matrix](docs/NATIVE_RENDERING_MATRIX.md) gives the conditions and what is refused or not tested.

**Choose how the page meets the scene.** Start with the native window and the web engine of the system, over the scene or beside it:

| Layout | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Page beside the scene | [Win32 + WebView2](docs/NATIVE_RENDERING_WINDOWS.md) | [AppKit + WKWebView](docs/NATIVE_RENDERING_MACOS.md) | [GTK 4 + WebKitGTK](docs/NATIVE_RENDERING_LINUX.md) |
| Page over the scene | After a [measured check](docs/NATIVE_RENDERING_WINDOWS_OVERLAY.md) at run time | [Refused](docs/NATIVE_RENDERING_MACOS_OVERLAY.md): the public API keeps the view opaque | After a [measured check](docs/NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene) at run time |

Over a scene, the page can publish the [regions](docs/NATIVE_RENDERING.md#input-routing) that receive input, and the scene gets the rest; touch and pen devices are not qualified yet.

**Last resort: the page as a [texture in your engine's image](docs/INTERFACE_TEXTURE.md).** It needs CEF, a download of 300 to 900 MB that the application then ships, and works on Linux only: shared GPU images on Wayland (AMD), or pixels uploaded by the CPU. Take it only for [what a system web view cannot do](docs/INTERFACE_TEXTURE.md#before-you-choose-cef), such as an interface placed in the 3D scene. A still interface costs no new copy there: none over 600 frames with shared GPU images.

To run the example, from the repository root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --config Release --target WebFrontNativeRendering --parallel 2
build/examples/WebFrontNativeRendering --window --seconds 0
```

It needs the platform's [native window engine](#2-add-a-window-and-bootstrap-the-tools) and, on Windows and Linux, the Vulkan prerequisites of the platform guides above. With Visual Studio the executable is in `build/examples/Release/`.

## Performance by design

Keep heavy computation native and send the data the interface needs: numeric buffers stay typed, bitsets stay packed, and bridge calls are asynchronous. The server has its own thread; your compute loop and workers remain independent. The optional React adapter coalesces C++ snapshots per browser, and the DOM API batches writes.

These mechanisms help control serialization, update frequency and UI overhead. End-to-end performance still depends on message size, rendering and the target hardware. Measure computation, transport and display separately; the [execution guide](docs/ASYNC_EXECUTION.md) explains where work runs and how to keep callbacks responsive.

For a measured example, the Boing Ball on **Jetson Orin Nano Super 8 GB** (`MAXN_SUPER` power mode) displays in its native window:

| Scene | Window | CPU (6 threads) | CUDA |
| --- | --- | ---: | ---: |
| Opaque ball | default | 18–19 images/s | 17–23 images/s |
| Opaque ball | GPU buffers | 19 images/s | 30 images/s |
| Glass and light beams | default | About 0.85 images/s | 18 images/s |
| Glass and light beams | GPU buffers | About 0.85 images/s | 18 images/s |

Scene: 960 × 720, four rays per pixel; window: 800 × 600 CSS pixels on an X11 desktop whose screen refreshes at 30 Hz, the ceiling of these figures. Release build, GCC 13.3, CUDA 13.2.86, L4T R39.2.2, WebKitGTK 2.52.6 in development mode (sandbox disabled). The window reads each image in [memory the host shares with it](docs/WEBKITGTK.md#shared-images), without encoding. [GPU buffers](docs/WEBKITGTK.md#gpu-buffers) are an option of the window, off by default (`--hardware-buffers` in the example). Two passes of each; seven for the opaque CUDA ball in the default window, the least stable figure. These are board-specific observations, not universal throughput guarantees. The [measurement report](docs/HOST_LOOP_EXAMPLE.md#measurements-of-2026-12-08) separates compute, transport and drawing, gives their conditions and compares with the images carried over the bridge.

## Find your starting point

- **Work with a coding agent:** [developer workflow](#developing-with-an-agent) and [application automation](#let-an-agent-drive-your-application).
- **Evaluate the library:** [Hello World](#hello-world), then the [Game of Life walkthrough](#game-of-life-from-console-to-native-application).
- **Add a UI to existing software:** [CMake integration](#use-webfront-in-your-project) and the [host loop example](examples/host-loop/HostLoop.cpp).
- **Display a GPU scene:** [native rendering](#native-gpu-rendering) and its [example](docs/NATIVE_RENDERING_EXAMPLE.md).
- **Plan production:** [testing](#test-your-application), [contracts and limitations](#contracts-and-limitations) and [support status](docs/PROJECT_STATUS.md).

## Developing with an agent

If you are a coding agent, or work with one, read this before anything else. The [agent guide](docs/DEVELOPING_WITH_AGENTS.md) has the details.

- **The model.** A WebFront application is a C++ program whose interface is TypeScript/TSX. The interface lives in **`ui/`** of the project directory (`ui/main.ts` or `ui/main.tsx`) and is developed with **`wf dev`**, in the terminal that `app.bootstrap("developer")` opens in the application's window. Pages of hand-written HTML and classic JavaScript served through `documentRoot` are not the development path: none of the tools apply to them.
- **The sequence.** With the pinned developer environment: `wf create app` (the starter name, not your project's name; `store` starts from a C++ state store), `wf init`, `wf install <package>` for browser dependencies, then `wf dev ui/main.ts`. Finish with `wf check`, `wf test` and `wf embed` using the project's configuration. Use `wf create life` for the React walkthrough. `wf help agents` prints the workflow.
- **An agent runs `wf` itself, through MCP.** Do not ask a person to type the commands. In a development build, the application opts in with `webfront::automation::enableAutomation(app, {.grants = {...}})`, whose grants stay the owner's, and becomes the MCP server: no other program is built or launched. It prints its URL and the path of a private client configuration (`mcp.json`, URL and Bearer token, outside the project):

```text
WebFront MCP (grants: check, build, preview): http://127.0.0.1:PORT/mcp - client configuration: .../sessions/SESSION/mcp.json
```

```json
{"mcpServers": {"webfront": {"type": "http", "url": "http://127.0.0.1:PORT/mcp", "headers": {"Authorization": "Bearer TOKEN"}}}}
```

Pass that file to the MCP client (`claude --mcp-config PATH/mcp.json`) and never copy the token into the project. The agent then calls `webfront.start` with `create`, `preview` (after each edit, in place of `wf dev`), `check`, `test` or `embed`, and reads each run with `webfront.result`.

In a project that embeds WebFront, `webfront_write_agent_guide()` writes these rules as `AGENTS.md` at its root, and `wf create` writes them beside the starter's sources.

## From C++ to a reactive UI

Register your simulation, bootstrap the tools, then build the interface in the application's terminal. `life-project` is the working directory for the UI sources:

<details>
<summary>The C++ application of the animation, as text</summary>

```cpp
#include <webfront/WebFront.hpp>
#include <bitset>

using namespace std;
constexpr int N = 32;
using Grid = bitset<N * N>;

Grid nextLife(const Grid& cells) {
    Grid next;
    auto index = [](int x, int y) {
        return size_t((y + N) % N * N + (x + N) % N);
    };
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            int n = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (dx || dy)
                        n += cells[index(x + dx, y + dy)];
            auto i = index(x, y);
            next[i] = n == 3 || (cells[i] && n == 2);
        }
    return next;
}

int main() {
    webfront::NativeApp app{"life-project"};
    app.cppFunction("life.step", &nextLife);
    app.bootstrap("developer");
    app.show();
}
```

</details>

## Hello World

The smallest program, [HelloWorld.cpp](examples/hello-world/HelloWorld.cpp), serves the embedded page and opens it in your browser (`WebFront` always uses the system browser):

```cpp
#include <webfront/WebFront.hpp>

int main() {
    webfront::WebFront app;
    app.show();
}
```

```bash
mkdir build
cd build
cmake ..
cmake --build .
examples/HelloWorld
```

On Windows with Visual Studio run `examples\Debug\HelloWorld.exe` (`--config Release` selects `examples\Release\`). Press Enter in the terminal to stop the server.

The same application can build its page from C++ with the [DOM API](docs/DOM.md), with no UI files. Register the handler before `show()`, which returns only when the server stops:

```cpp
#include <webfront/WebFront.hpp>

int main() {
    webfront::WebFront app;
    app.onUIStarted([](auto ui) {
        auto doc = ui.document();
        auto root = doc.island(); // default: "root"
        auto button = doc.element("button");
        auto label = doc.text("Click me");
        button.append(label);
        button.listen("click", [label](std::string) { label.setText("Clicked"); });
        root.append(button);
    });
    app.show();
}
```

## Game of Life: from console to native application

The example starts with a C++ simulation, adds a React interface, then embeds that interface in the executable. You need Git, CMake **3.31+** and a C++23 compiler (GCC **13+**; GCC 13 has best-effort S2 support). See [build tools on LTS distributions](#build-tools-on-lts-distributions) when your distribution supplies an older CMake, and the [compiler support policy](docs/adr/ADR-022-profils-et-niveaux-de-support.md) for the tested toolchains and limits. The initial CMake configuration, the first bootstrap and the first `wf install` need internet access; afterwards the downloaded environment and packages are cached and can be verified offline.

```bash
git clone https://github.com/BareNative/WebFront.git
cd WebFront
mkdir build
cd build
cmake ..
cmake --build .
```

No option is needed: the build enables this platform's native window engine when its dependencies are found (see [step 2](#2-add-a-window-and-bootstrap-the-tools)). The commands below start from this `build` directory. With a multi-configuration generator such as Visual Studio, executables are in `examples\Debug\` (`--config Release` selects `examples\Release\`).

### 1. Start with the C++ simulation

[Life.hpp](examples/life/Life.hpp) implements Conway's B3/S23 rules on a wrapping 32 × 32 grid. Each step creates a new `std::bitset<1024>`. [LifeConsole.cpp](examples/life/LifeConsole.cpp) runs it without a GUI:

```bash
examples/WebFrontLifeConsole
```

On Windows with Visual Studio run `examples\Debug\WebFrontLifeConsole.exe`.

### 2. Add a window and bootstrap the tools

The essential change in [LifeDeveloper.cpp](examples/life/LifeDeveloper.cpp) is:

```cpp
#include "LifeFrontend.hpp"

webfront::demo::LifeApp app{"life-project"};
app.cppFunction("life.step", &webfront::demo::nextLife);
app.bootstrap("developer");
app.show();
```

The project directory gives the application access to its development files. `bootstrap("developer")` opens the integrated terminal and loads the version-pinned developer environment, checking its SHA-512 integrity. Downloads are cached, so later launches work offline; at launch the application prints the absolute project directory and the data directory (`<project>/.webfront/developer/`) on standard output (`DeveloperBootstrapOptions::announceLocation` turns it off). The terminal runs `wf` commands on the project and has `ls`, `cat`, `tree` and `mounts` to look at it; no system shell is exposed. Tools and packages are cached for this environment, without a host JavaScript installation.

The build you made above is enough. Start the example from the `build` directory:

```bash
examples/WebFrontLifeDeveloper
```

On Windows with Visual Studio run `examples\Debug\WebFrontLifeDeveloper.exe`. Without argument, the example uses `life-project` in the current directory (`build/life-project`), creates it when it is missing and reuses an existing one without touching its files; every `life-project/...` path below is relative to it. The pinned environment is used.

**Native window.** At configuration, CMake enables the native engine of your platform when it finds its dependencies, with no option to pass:

| Platform | Engine | Detected when |
| --- | --- | --- |
| Windows | Microsoft Edge WebView2 Evergreen | an MSVC-compatible compiler is used (the SDK is downloaded; the Evergreen runtime is checked at start) |
| macOS 13.3+ | System Cocoa / WebKit | Clang and a deployment target of at least 13.3 |
| Linux | WebKitGTK 6.0 | `pkg-config webkitgtk-6.0` succeeds; [installation](docs/WEBKITGTK.md) |

On macOS, this opens a WKWebView window using the system Cocoa and WebKit frameworks, with no engine download.
The example constructs the application and calls `show()` on the main thread; the HTTP/WebSocket server runs on its own thread.
Closing the window stops the server and exits the example. An explicit deployment target below 13.3 disables automatic detection;
explicitly enabling WKWebView with such a target fails configuration. See [the macOS guide](docs/WKWEBVIEW.md).

When the engine is missing, configuration still succeeds. CMake prints a `Native window: no native engine will be built` notice that says what to install, and `WebFrontLifeDeveloper` is compiled for the default browser: at start it prints that notice, serves the same application and opens it in your system browser. Install the dependency and run `cmake ..` again to get the native window. Do not replace a missing engine with CEF (`-DWEBFRONT_EMBED_CEF=ON`): it is a last resort for your own applications, which downloads and ships Chromium, and the examples never select it.

<details>
<summary>Advanced native engine and environment options</summary>

- Choose the engine yourself with `-DWEBFRONT_EMBED_WEBVIEW2=ON|OFF`, `-DWEBFRONT_EMBED_WKWEBVIEW=ON|OFF` or `-DWEBFRONT_EMBED_WEBKITGTK=ON|OFF`; an explicit value is never replaced by the detection. `-DWEBFRONT_AUTODETECT_NATIVE=OFF` disables it. Test builds (`-DWEBFRONT_ENABLE_TESTING=ON`) keep the explicit selection.
- Automatic engine choices are recalculated on each configuration and do not create an engine option in the cache. To return from an explicit macOS choice to automatic detection, run `cmake .. -UWEBFRONT_EMBED_WKWEBVIEW` (or remove the corresponding engine option on another platform).
- Another project directory, and another environment archive, can be passed: `examples/WebFrontLifeDeveloper <project> [<environment-url> <sha512-integrity>]`, for instance an environment [built from the sources](docs/DEVELOPER_ENVIRONMENT.md#environment-distribution-and-offline-tests-maintainers).

</details>

The example reports startup failures with a nonzero exit status.

### 3. Create the project and install its dependencies

In the application's terminal, run:

```text
wf create life
wf init
wf install react@19.3.1 react-dom@19.3.1
wf dev ui/main.tsx
```

- `wf create life` writes the editable [TSX and CSS starter](examples/life/ui) into `ui/`; it never overwrites an existing directory. The argument names a starter, not your project: `wf create app` writes a minimal TypeScript interface for a new application instead.
- `wf init` writes `webfront.project.json`, the manifest every other command reads: dependencies, entries, providers, scripts and permissions.
- `wf install` resolves the packages and their dependencies from the registry, verifies their integrity and records exact versions in `webfront-packages.lock.json`. It does not run the installation scripts of packages. `wf restore` rebuilds the cache from the lock on another machine, and `wf restore --offline` verifies it without any network.
- `wf dev` compiles the TSX with esbuild-wasm, opens the interface inside the application and rebuilds it whenever you save a source. React Fast Refresh and `import.meta.hot` replace modules in place, keeping the page's state and connection, and a stylesheet change is applied without a reload; otherwise the page reloads. A build error appears in the terminal and over the preview, which keeps its last good version. Escape or the terminal's Stop button stops it; `wf build` compiles once without opening anything.

Edit `life-project/ui/main.tsx` and `style.css` with your usual editor. React renders the field and controls; each generation awaits the C++ callback:

```js
await webFront.ready;
const step = webFront.cppFunction('life.step');
const next = await step(cells);
```

`cells` and `next` are 128-byte `Uint8Array` grids mapped to C++ `std::bitset<1024>`, least-significant bit first in each byte. JavaScript calls always return a Promise: await them or handle rejection. No Life rules run in JavaScript.

### 4. Run the tests and check the types

`wf test` runs your [Jasmine](https://jasmine.github.io/) specs in the application's window, under the `jasmine-core` your lock pins. Install it, create `life-project/tests/life.spec.js` and list it in `webfront.project.json` (`wf init` does not copy the starter's recipe, so the manifest only holds what you add):

```js
describe('the Life grid', () => {
    it('packs 32 by 32 cells into 128 bytes, least significant bit first', () => {
        const cells = new Uint8Array(32 * 32 / 8);
        for (const i of [330, 331, 332]) cells[i >> 3] |= 1 << (i & 7);
        expect(cells.length).toBe(128);
        expect(cells[41]).toBe(0b00011100);
    });
});
```

```text
wf install jasmine-core@7.0.2
```

```json
"test": {"specs": ["tests/life.spec.js"]}
```

```text
wf test
```

The command ends with a nonzero code when a spec fails.

The builds remove TypeScript types without checking them; `wf check` runs the TypeScript compiler that your lock pins, in the browser. It needs a `tsconfig.json` and the type packages of your imports. A complete one for the starter, the same as the journey tests use, is:

```json
{
  "compilerOptions": {
    "strict": true,
    "target": "ES2022",
    "module": "ESNext",
    "moduleResolution": "Bundler",
    "jsx": "react-jsx",
    "lib": ["ES2022", "DOM", "DOM.Iterable"],
    "noEmit": true
  },
  "include": ["ui"]
}
```

`wf bindings` writes the TypeScript declarations of your registered C++ functions, so that `wf check` also verifies the page's calls; it refuses a stale file.

The type packages come next: `wf install typescript@5.9.3 @types/react@19.3.0 @types/react-dom@19.3.0` then `wf check` type-check the starter. Both commands are described in the [developer environment reference](docs/DEVELOPER_ENVIRONMENT.md).

### 5. Try the result

![Game of Life running in a native window](docs/images/life-preview.jpg)

Play or pause, advance one generation, paint cells, switch patterns, change speed or select a plan view. Generation and population counters reflect the C++ simulation. Only one generation request is outstanding at a time; failures stop playback and appear in the interface.

**Watch the C++ side while it plays.** Right-click the WebFront tab and choose **C++ state ▸ Watches**: the panel opens in a floating window, or detached in a native window beside the game. Expand the `grid` watch: its value, the `std::vector<std::string>` that C++ last computed, is refreshed while the game plays and the rows that changed are highlighted. The `generations` watch is writable: edit its value in place.

<img src="docs/images/life-watches.gif" width="100%" alt="The Game of Life playing in its native window while the Watches panel beside it shows the values of the grid and generations watches, refreshed at each generation with the changed rows highlighted">

[LifeWatches.hpp](examples/life/LifeWatches.hpp) declares both watches; WebFront calls the visitor, which takes the application's lock before passing the object to `visit`:

```cpp
auto gridWatch = app.watch("grid", [&observed](inspect::Visit<const std::vector<std::string>> visit) {
    std::scoped_lock lock{observed.mutex};
    visit(observed.grid);
});
```

The same menu opens **Functions** (each `cppFunction` with its TypeScript signature, calls, failures and durations), **Browsers and tasks**, **Packages** and **Bridge** (pending calls, rejected Promises). Inspectors exist only in the developer environment: in a distribution build, `watch` registers nothing. See [the inspectors](docs/DEVELOPER_ENVIRONMENT.md#the-page-interface-and-floating-terminal) and [Watches](docs/WATCHES.md).

### 6. Embed the interface for distribution

Declare the entry and the provider in `webfront.project.json` (`"entries": {"main": "ui/main.tsx"}` and `"providers": {"LifeUI": {"entry": "main", "output": "generated/LifeUI.hpp"}}`), or pass them explicitly. In the application's terminal:

```text
wf embed ui/main.tsx --output generated/LifeUI.hpp
```

This builds the interface and packages its resources and dependency notices into a compressed C++ header. Close the development window, then reconfigure the same `build` directory (the engine is kept):

```bash
cmake .. -DWEBFRONT_LIFE_ASSETS="$PWD/life-project/generated/LifeUI.hpp"
cmake --build . --target WebFrontLifeEmbedded
examples/WebFrontLifeEmbedded
```

For Visual Studio launch `examples\Debug\WebFrontLifeEmbedded.exe`.

[LifeEmbedded.cpp](examples/life/LifeEmbedded.cpp) replaces the development project and bootstrap with the generated provider:

```cpp
#include "LifeFrontend.hpp"

webfront::demo::LifeAppWithAssets<webfront::fs::LifeUI> app;
app.cppFunction("life.step", &webfront::demo::nextLife);
app.show();
```

Recompilation is explicit. The resulting application runs offline without the project directory, developer callbacks or downloaded tool cache. The selected native engine's deployment requirements still apply; to ship it as an installer, see [distributing an application](docs/DISTRIBUTION.md).

The examples' [LifeFrontend.hpp](examples/life/LifeFrontend.hpp) selects `NativeOrBrowserFrontend` for both stages: a native window when the engine is built and a session exists, the default browser otherwise.
Your own application can select `webfront::NativeApp` or `webfront::NativeAppWithAssets` explicitly when it requires a native window.

## Let an agent drive your application

Your coding agent can type-check, build, preview, inspect and click the interface of **your own application**, in its own
window and with its own C++ callbacks, while you keep the window and decide what the agent may do. Nothing is on by default.

<img src="docs/images/automation-agent.svg" width="100%" alt="Animated transcript. On the left, an agent connects to the application's MCP URL, checks, builds and previews the interface, clicks a button, calls the allow-listed C++ callback bf.render and is refused bf.secret. On the right, the application window shows the interface updating, and the C++ process logs only the callbacks that ran.">

*Abridged transcript of the `AutomationConsumerWindow` regression test, which runs these steps against a real application.*

One call in your C++ turns it on, and the grants are yours, fixed in native code:

```cpp
#include <webfront/automation/Enable.hpp>

webfront::NativeApp app{project};
app.bootstrap("developer");
app.cppFunction("bf.render", render);                  // your callbacks stay yours
auto automation = webfront::automation::enableAutomation(
    app, {.grants    = {"check", "build", "preview", "inspect", "interact", "call"},
          .callbacks = {"bf.render"}});                // the only callback an agent may call
app.show(automation->launchPage());
automation->close();
app.shutdown();
```

- **Visible to you.** The application prints its MCP URL, the window's terminal prints the grants, `wf help` says so, and the window title can carry a marker.
- **Found without being told.** Each running instance writes its URL and the path of its private `mcp.json` (URL and token) to a per-user record, never the token itself; `claude --mcp-config PATH/mcp.json` or any MCP client connects to it. `wf create` adds an `AGENTS.md` that tells the agent how to connect.
- **Bounded.** Each operation is a separate grant; a callback is reachable only by an exact name you listed; a stuck renderer is stopped by native deadlines; project code still runs with your rights (this is not a sandbox).
- **Readable state.** With the `state` grant, the agent reads what the inspectors show (registered functions, browsers and tasks, watches) without ever writing.
- **Optional.** It lives in one header; applications that do not call `enableAutomation` register nothing and open no listener, and a distribution build (`WEBFRONT_DISTRIBUTION`) refuses to compile it.

The [automation guide](docs/AUTOMATION.md#automating-your-own-application) covers grants, callbacks, discovery, deadlines and the MCP profile.

## Give your application to an assistant

The application you ship can serve its own functions to AI hosts over MCP, and show one of its pages inside their conversation ([MCP Apps](https://modelcontextprotocol.io/extensions/apps/overview)). You declare a function once for the window, the model and that view:

```cmake
webfront_mcp_view(MyApp NAME measure ENTRY ui/measure.html)
```

```cpp
#include <webfront/mcp/Application.hpp>

app.cppFunction("measure", measure, webfront::callers::localView,
                webfront::mcp::expose{.model = true, .app = true, .readOnly = true, .view = "measure", .description = "Measure a pin"});

auto mcp = webfront::mcp::serve(app, {.name = "bench"});
```

The service listens on the loopback only and each launch draws its own token. It is apart from the developer automation above and works in distribution builds. Not every host shows views: the [tried hosts](docs/PROJECT_STATUS.md) say which do. [Application MCP guide →](docs/APPLICATION_MCP.md) · [Measure example →](examples/mcp-measure/)

**Let the agent script the loop.** New in 1.6: instead of one model turn for each call, an agent can send a script that calls your exposed functions and returns only the final answer. You activate it explicitly and choose which clients see it:

```cpp
auto code    = webfront::mcp::code::CodeTools<App>::enable(app, {.clients = [](std::string_view client) { return client == "my-agent"; }});
auto service = webfront::mcp::serve(app, {.name = "bench", .offerTool = code->offer()});
code->attach(*service);
```

In the [`mcp-code` example](examples/mcp-code/), eleven measures take one turn instead of twelve. The script runs in a Worker inside a sandboxed frame, with limits on its duration and its calls; nothing bounds its memory, which can cost the application its window. [When to enable it →](docs/APPLICATION_MCP.md#when-to-enable-the-tools-that-run-scripts)

## Capabilities for production projects

Beyond the basic bridge, WebFront provides [owned application coroutines and cancellation](docs/ASYNC_EXECUTION.md), [typed streams and call time limits](docs/ASYNC_EXECUTION.md), opt-in reconnection, [caller policies for C++ functions](docs/CONTENT_POLICY.md), broadcasts to connected browsers, [application spaces](docs/SPACES.md) serving several independent users from one process, [interfaces shown by the browser of another machine](docs/NETWORK_EXPOSURE.md), [C++ DOM islands](docs/DOM.md), [forms and TypeScript declarations](docs/FORMS.md), [window control, menus, notification icons and global shortcuts](docs/FRONTENDS.md), [C++ state stores](docs/STORE.md) for any UI library, the [React `Island` adapter](docs/REACT.md), [image streams](docs/IMAGE_STREAMS.md) with [hardware video encoding](docs/VIDEO.md), and [native GPU rendering](#native-gpu-rendering). Adopt these independently; React is not required by the core. Availability of window features and encoders depends on the platform.

For release history, migration notes and breaking changes, see the [changelog](docs/CHANGELOG.md). The [project status](docs/PROJECT_STATUS.md) records current validation and limitations; it is the reference when selecting a platform or frontend for production.

## Build tools on LTS distributions

WebFront requires CMake **3.31+** for both standalone builds and `add_subdirectory`/CPM consumers, including builds with tests disabled. Ubuntu 22.04 supplies CMake 3.22.1 and Ubuntu 24.04 supplies 3.28.3, so install a newer CMake before configuring. Git 2.34.1, as supplied by Ubuntu 22.04, works with the repository's commit checks. The [tooling decision and audit](docs/adr/ADR-022-profils-et-niveaux-de-support.md#outils-de-construction-distributions-lts-527) explain the common CMake floor; optional mddlog has [separate requirements](docs/mddlog-integration.md).

One option is an isolated Python environment. On Ubuntu, install its prerequisite with `sudo apt-get install python3-venv` if needed, then run:

```bash
python3 -m venv "$HOME/.local/share/webfront-tools"
"$HOME/.local/share/webfront-tools/bin/python" -m pip install 'cmake>=3.31,<4'
export PATH="$HOME/.local/share/webfront-tools/bin:$PATH"
cmake --version
ctest --version
```

The CMake installation itself needs no root access. Run the `export PATH=...` line in each build shell (or add it to your shell profile); it selects the matching `cmake` and `ctest`. Then use the build commands below or the Game of Life walkthrough above. Alternatively, follow the [Kitware APT repository instructions](https://apt.kitware.com/) for your Ubuntu release. A newer CMake does not supply a newer C++ compiler: Ubuntu 22.04's default GCC 11 still needs replacing with a toolchain from the support policy.

## Use WebFront in your project

WebFront's implementation lives under `include/`. There is no WebFront library binary to build; CMake supplies its C++ dependencies and platform settings:

```cmake
add_subdirectory(path/to/WebFront)
add_executable(MyApp main.cpp)
target_link_libraries(MyApp PRIVATE WebFront::WebFront)
```

As a subproject, examples and tests are off by default and compiler settings do not leak into your targets. `WEBFRONT_BUILD_EXAMPLES=OFF` disables examples in a standalone build too.

`WebFront.hpp` is slow to compile. A unit that only registers C++ functions or calls JavaScript can include the light `webfront/Bridge.hpp` instead, and receives `webfront::bridgeFunctions(app)`, `webfront::bridgeFunctions(space)` for [one space](docs/SPACES.md), or `webfront::bridgeUI(ui)` from the unit that creates the application ([ADR-029](docs/adr/ADR-029-en-tete-leger-du-bridge.md), [measurements](docs/BUILD_TIME_STUDY.md)):

```cpp
#include <webfront/Bridge.hpp>

void registerFunctions(webfront::BridgeFunctions& functions) {
    functions.cppFunction("greet", [](webfront::BridgeUI browser, const std::string& name) {
        browser.jsFunction("print")("hello " + name);
    });
}
```

Its callbacks answer at once: [work that answers later](docs/ASYNC_EXECUTION.md#work-of-a-light-unit-that-answers-later) is registered by the unit that creates the application.

The unit that creates the application stays slow to compile, and most of that is the optimization of code that only connects things. With GCC, compiling it at `-O1` in release builds saves about a third of its time; keep in it the application and its registrations, and nothing that must be fast ([what it costs](docs/BUILD_TIME_STUDY.md#a-lower-optimization-level-for-the-application-unit-1228)):

```cmake
webfront_application_unit(MyApp main.cpp)
```

An installed WebFront (`cmake --install`, the vcpkg overlay port or the Conan recipe) is used with `find_package(WebFront CONFIG REQUIRED)`. [Distributing an application](docs/DISTRIBUTION.md) covers it, installers (`webfront_package()`), the bill of materials and verified updates.

<details>
<summary>GCC 16 and C++ module scanning</summary>

GCC 16 crashes inside stdexec (`internal compiler error: Segmentation fault` in `__query.hpp`) when CMake scans C++ modules and adds `-fmodules-ts`, which happens by default for C++20 and later targets (CMP0155, Ninja). WebFront is header-only and needs no module scan. Turn it off for the targets that link WebFront and use no C++ modules, after creating them:

```cmake
add_executable(MyApp main.cpp)
target_link_libraries(MyApp PRIVATE WebFront::WebFront)
webfront_disable_module_scan(MyApp)
```

Alternatively, `set(CMAKE_CXX_SCAN_FOR_MODULES OFF)` before creating your targets does it for all of them; use it only if no target of your project uses C++ modules, since CMake then cannot order their compilation. Targets with source-level scan properties or `CXX_MODULES` file sets are still scanned.

Configuring WebFront as a subproject with GCC 16 and scanning enabled prints a warning naming each affected target, with these workarounds.

</details>

`webfront::WebFront` always uses the system browser. For a native window with the same browser fallback as the Life examples, add this after linking your target (also works after `CPMAddPackage`):

```cmake
webfront_use_native_window(MyApp)
```

Select the application type in `main.cpp` using the definition supplied by the helper:

```cpp
#include <webfront/WebFront.hpp>

#if defined(WEBFRONT_NATIVE_WINDOW)
using App = webfront::WebFrontWithFrontend<webfront::frontend::NativeWebViewFrontend>;
#else
using App = webfront::WebFront;
#endif

int main() {
    App app;
    app.show();
}
```

To get a native window when one can be opened and the system browser otherwise (for example over SSH, in a container or in CI, where no display exists), use `WebFrontWithFrontend<webfront::frontend::NativeOrBrowserFrontend>`: no `#if` is needed, and the reason for a fallback is printed once. See [docs/FRONTENDS.md](docs/FRONTENDS.md).

Native engines are detected by default, except in WebFront's own test and fuzzing builds (`WEBFRONT_ENABLE_TESTING=ON` or `WEBFRONT_ENABLE_FUZZING=ON`); a parent project's own `ENABLE_TESTING` or `ENABLE_FUZZING` affects neither the detection nor WebFront's tests. The helper applies the native engine's target setup and defines `WEBFRONT_NATIVE_WINDOW` only when that engine is enabled; otherwise CMake prints installation advice and the application uses the default browser. On Windows, detection requires an MSVC-compatible compiler and downloads the pinned WebView2 SDK; the Evergreen runtime must be installed separately. Linux needs WebKitGTK 6.0 development files, and macOS needs Clang and macOS 13.3 or later. Explicit `WEBFRONT_EMBED_<ENGINE>=ON|OFF` values take precedence; `WEBFRONT_AUTODETECT_NATIVE=OFF` disables detection. No option needs to be set before `add_subdirectory`/CPM for the default path.

For explicit engine selection, `webfront_native_frontend_option(out)` and `webfront_setup_frontends_for_target(MyApp)` are also callable from the parent or other directories. The latter applies setup for all enabled engines; the native helper selects only the platform's native engine and never CEF. See [WKWebView](docs/WKWEBVIEW.md), [WebKitGTK](docs/WEBKITGTK.md) and the [frontend architecture](docs/adr/README.md).

## Test your application

The optional [Jasmine and CTest integration](docs/CONSUMER_TESTING.md) runs browser specs against your application's page. Specs can capture PNG screenshots and image sequences, and can run native programs explicitly authorized by the test owner with `PROGRAMS`, using private temporary spaces for test files. The native-program browser integration is validated on Linux with CEF; see the guide for platform coverage and limitations. Authorized programs run with the user's permissions, so use trusted test code.

Your own C++ tests can use the framework of WebFront's tests: the public [`webfront::bdd`](docs/BDD.md) header, the `WebFront::Bdd` CMake target and `webfront_bdd_discover_tests()`, which registers one CTest case per scenario.

To select an embedded engine explicitly, `webfront::embeddedFrontendAvailable` reports whether one is compiled in and `webfront::EmbeddedWebFront` selects it. See [frontend selection](docs/FRONTENDS.md).

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_ENABLE_TESTING=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure --parallel 4
```

Configuring with tests enabled downloads, and verifies against their SHA-512, the pinned bootstrap environment and the packages of the test registry; the embedded assets are generated and checked by CMake alone (the `webfront-embedded-assets` target regenerates them). Normal C++ builds use versioned headers. Browser tests require an enabled engine; Linux CEF tests use Xvfb. See [AGENTS.md](AGENTS.md) for contributor commands and [developer environment testing](docs/DEVELOPER_ENVIRONMENT.md#environment-distribution-and-offline-tests-maintainers).

CTest runs up to four tasks at a time; independent driver sessions use OS-assigned ports, while
shared projects and nested builds retain resource locks.
See [test timings and parallelism](docs/TEST_PERFORMANCE.md) for measurements and constraints.
`ctest -L fast` runs the unit tests in about a second; [test tiers](docs/TEST_TIERS.md) describes what CI runs on each pull request, weekly and before a merge into `master`.

CI exercises C++ and native-browser paths on Windows, macOS and Linux. Extended jobs cover Clang, sanitizers, fuzzing, CEF and Linux ARM64, including ARM64 CEF/WebKitGTK browser runs. The [test tiers](docs/TEST_TIERS.md) define the exact schedule and required gates; the [workflow](.github/workflows/BuildAndTest.yml) records toolchains and options. Hosted ARM64 coverage and [real Jetson board qualification](docs/JETSON.md) are separate evidence. Platform badges identify the configured matrix; the CI badge reports its aggregate status.

## Contracts and limitations

- WebFront owns an HTTP/WebSocket server on a background thread. Callbacks run there, one at a time; avoid blocking it. Browser calls (`jsFunction`, `app.broadcast(name)(...)`) can be made from any thread and never wait for it; see [threads](docs/ASYNC_EXECUTION.md#threads). Most native windows (WKWebView, WebKitGTK, CEF) must be created and shown on the main thread; WebView2 accepts a secondary thread. An application that keeps its own loop uses `app.start()` (system browser, returns at once), `app.requestClose()` or `webfront::UIThread`; see [host integration](docs/HOST_INTEGRATION.md). Application coroutines use `app.spawn(task)` or `ui.spawn(task)`; see [execution and cancellation](docs/ASYNC_EXECUTION.md).
- JavaScript calls to C++ always return Promises. C++ `ui.jsFunction(name)(...)` is fire-and-forget; `ui.jsFunction<R>(name)(...)` returns `std::future<R>`. Missing functions, exceptions, malformed replies and disconnects fail the typed call.
- A lost connection is reopened only when the page sets `webFront.reconnect`; nothing is replayed, and C++ sees a new `UI`.
- The binary bridge supports scalars, strings, tuples, numeric typed arrays, packed bitsets, the containers of the standard library, nested (sequences, sets, maps, `std::optional`, `std::variant` and `std::expected`), and structures you describe with `webfront::bridge::Struct<T>` ([bridge types](docs/BRIDGE_TYPES.md)). Undescribed objects do not cross it. Strings and messages are bounded by the message-size policy (64 MiB by default); strings of 65,536 bytes or more use the long-string encoding. See [the bridge contract](docs/adr/ADR-003-protocole-binaire-et-bornes.md).
- Development project access is explicit and intended for trusted local code. Downloaded tools run with the application's bridge authority, and script permissions frame only the `context` API: neither is a sandbox. Only packages that run in a browser are supported; installation scripts and native add-ons are not executed. Builds transform TypeScript without type checking; `wf check` type-checks with the compiler the project locks.
- An opt-in [native pseudoterminal](docs/PTY.md) connects an application-selected program to xterm.js on Linux, macOS and Windows.
- The optional [`@webfront/react` adapter](docs/REACT.md) supplies coalesced C++ stores and empty React islands. `WebFrontLifeReact` demonstrates a C++ panel within the Game of Life React UI; its package archive is prepared locally for registry publication.
- Embedded Linux has ARM64 CI coverage and specific Orin Nano board evidence; other boards, bare-metal targets and microcontrollers are not generally qualified. Check C++23, memory, networking and browser requirements for your target. For HTTPS and WSS, see the [optional TLS listener and remote deployment recipe](docs/TLS.md). Client authentication is an application responsibility.
- Installers, accessibility and native-engine deployment still need application-specific work. The optional [`ui.document()` API](docs/DOM.md) provides DOM islands, automatically batched writes, event callbacks and grouped sender reads. See [project status](docs/PROJECT_STATUS.md) for known limitations.

## License

WebFront is dual-licensed under **Apache-2.0 OR CECILL-B**, at your option.
You may use, modify and redistribute WebFront under either license; you do not
need to comply with both simultaneously. See [LICENSE](LICENSE) for the full
Apache 2.0 and CeCILL-B version 1 texts, including the French and English
versions of CeCILL-B.

Third-party components retain their own licenses and notices. The WebFront
license choice does not replace the licenses of its dependencies or bundled
third-party code.

[Website](https://webfront.fr/en/) · [Book](https://webfront.fr/en/book/) · [Developer environment reference](docs/DEVELOPER_ENVIRONMENT.md) · [architecture decisions](docs/adr/README.md) · [contributing](.github/CONTRIBUTING.md)
