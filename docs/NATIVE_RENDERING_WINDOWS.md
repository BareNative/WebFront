# Native rendering on Windows: Win32, Vulkan and WebView2

[Back to native rendering](NATIVE_RENDERING.md)

`include/webfront/frontend/WebView2Surface.hpp` is the Windows adapter of the [native rendering contract](NATIVE_RENDERING.md)
(ADR-031, #926). It is a `DesktopContainer`: a top-level Win32 window that holds two sibling child windows on the thread that
created it, a **scene window** that only the engine draws into, and the windowed `ICoreWebView2Controller` of the view that the
session mounts beside it. It is built with `WEBFRONT_EMBED_WEBVIEW2=ON` and, for its test and example,
`WEBFRONT_ENABLE_NATIVE_RENDERING=ON`.

The adapter needs no graphics SDK: the surface is an `HWND`. The example's Vulkan engine loads `vulkan-1.dll` at run time and
needs only the Vulkan headers to compile (the installed SDK when CMake finds it, the pinned Khronos headers otherwise).

```cpp
namespace win32 = webfront::frontend::win32surface;
auto window = win32::Window::create();       // an STA thread; throws otherwise. orUnavailable() offers nothing and says why
window->show();
auto attachment = webfront::graphics::attachDesktop(window->interfaceLoop().executor(), window, options);
// ... the engine makes its swapchain on the HWND of the lease, presents, and gives every lease back ...
window->runUntilClosed();                    // returns once the window closed; the application then waits for its engines:
session->awaitIdle(5s);                      // the window never stops a loop that borrows still need
```

`pump()` / `pumpFor()` turn the message loop for a program that has none. The window also reacts to its own messages (size,
DPI, show and hide, close), so an application that runs its own `GetMessage` loop publishes geometry without them; that case is
**not covered by a test**.

## What the surface is

The window lends a surface of kind `SurfaceKind::win32Window` whose handle is the scene `HWND`: a `WS_CHILD | WS_CLIPSIBLINGS`
window of the class `WebFrontSurfaceScene` that is distinct from the window of the web view and never overlaps it. The engine
creates its own `VkSurfaceKHR` (or DXGI swapchain) on it, presents into it, and gives the lease back **after the last command that
uses its image completed**, not after it was submitted.

| Configuration offered | When |
| --- | --- |
| adjacent viewport, native target, toolkit input | when the WebView2 runtime is installed |
| anything else | never: no `imageImport`, no `cpuImageCopy`, no overlay unless it was measured ([NATIVE_RENDERING_WINDOWS_OVERLAY](NATIVE_RENDERING_WINDOWS_OVERLAY.md)) |

A machine without the WebView2 runtime, or a window created with `Options::withoutBackend`, offers nothing and says why
(`offer().unavailable`); `negotiate()` and a refused attachment carry that sentence. The application lists its fallbacks
explicitly, as the contract requires.

A generation is one scene `HWND`. The surface owns it until `release` runs (exactly once, on the interface thread, after the
revocation and the last borrow): **closing the window hides it and keeps the scene window alive**, so an engine whose command is
still in flight draws into a valid window; the release destroys it. A lost target (`dropTarget()`) revokes the generation; the
new scene window, of a new generation, is made **once the engine returned its last borrow of the old one**: some drivers hold
`CreateWindowExW` until the work on the old window ends (Intel, #1274), and the interface thread must not wait there for work
that may need it. An engine that never returns a borrow gets no new surface. A new session that
replaces another does not wait: it takes its window at once, whatever the replaced one still borrows. The release only destroys a window that is still of the class
of the adapter and still carries the number of its own surface, never another window that reused the handle.

## Geometry and DPI

The thread is made per-monitor DPI aware (v2) when the window is created, so that the layout, the geometry and WebView2 agree on
pixels. Published by revision from what Windows reports, and only when it changed: the size of the scene window's client area in
logical units (1/96 inch), the scale (`GetDpiForWindow / 96`), whether the window is visible (shown, not minimized, not cloaked by
another virtual desktop) and the refresh rate of its monitor (`EnumDisplaySettings`). A resize, a `WM_DPICHANGED`, a minimization,
a hide and a display change each republish it. A scene of zero width or height is not presentable: borrows are refused as
`notPresentable` and the same generation presents again once it has a size.

**A thread of the host that presents into the scene window needs that awareness too**, and the adapter cannot give it: it
has it only on the interface thread, while it works. Unless the application is declared per-monitor aware (manifest, or
`SetProcessDpiAwarenessContext` before any window), a render thread is answered a virtualised client area above 100 %: the
`currentExtent` of the Vulkan surface is smaller than `geometry->pixels()`, and the scene is stretched, cropped and no
longer under the regions of the page. At 100 % nothing shows. The first line of that thread:

```cpp
#include <webfront/frontend/Win32Dpi.hpp>

const webfront::frontend::win32surface::DpiScope dpi;  // per-monitor v2 for as long as it lives
```

The example's Vulkan engine takes it around each presentation.

The web view is a column of `Options::panelWidth` logical units beside the scene; the scene takes the rest. Both are laid out on
every resize. Windows reports no true occlusion by other windows: a window covered by another still counts as visible.

## Window controls

The [services common to the desktop adapters](NATIVE_RENDERING.md#window-services), on the interface thread:

- `setFullscreen(true)` takes effect at once: the window loses its frame and covers the monitor it is on, the taskbar
  included, and follows a change of the display. `setFullscreen(false)` gives back the place, the size and the state it had.
  `resize()` leaves full screen first.
- `Options::darkTheme` makes the title bar dark (`DWMWA_USE_IMMERSIVE_DARK_MODE`, Windows 10 20H1 or later) and is the
  `PreferredColorScheme` of the WebView2 profile, so views that share a profile folder share it.
  The page is also told by an emulation of `prefers-color-scheme`: runtime 158 takes the scheme of the profile and leaves the
  page with the theme of the system. A frame that the browser runs in a process of its own (another site) may keep the latter.
- `renderContent()` asks the compositor for the window (`PrintWindow` with `PW_RENDERFULLCONTENT`), so another window may
  cover it, but a minimized or hidden one is refused.

## The web view

The view the session mounts is a WebView2 with its own temporary profile folder, removed with the window, and in InPrivate mode
where the runtime has it. It loads the URL of the session after the application's content policy admitted it, every later
navigation is judged by the same policy (`BoundContentPolicy::allowsNavigation`), and a page cannot open another window. The proof
of the view (`viewLaunchScript`) runs at the start of each of its documents, which is what lets `ui.viewGrant()` tell the view of a
session from any other connection. If the environment or the controller cannot be created (the runtime refuses the profile folder,
for instance) the view reports why (`failure()`) and the scene keeps working.

## Vulkan engine of the measures

`examples/native-rendering/VulkanEngine.hpp` presents the scene by itself in the measured runs, and in the tests of this adapter: a compute shader (`BoingScene.comp`, from its committed
SPIR-V, the one the Linux engine runs) ray traces the frame into a buffer of the GPU, and the same command buffer copies it into
the image the swapchain gave, which the engine presents: no pixel is read or written by the CPU. `--cpu` ray traces on the CPU
instead (`boing::pixel`, as in the host-loop example) and keeps the same copy and presentation. The load of the scene is how many
times the shading is done. The shader writes `B8G8R8A8_UNORM`: a surface without it, or a device that refuses the pipeline, fails
its frames with the reason, and the engine never changes to the CPU by itself. The swapchain is made again at each size and after an out-of-date presentation; its surface
and swapchain are destroyed after the device went idle, at `retire()` or when the engine is given another window. A frame ends
when its fence signals. "Presented" counts the presentations that the swapchain accepted, **not** frames seen on a screen.

An engine that waits for the time of its next frame needs a finer timer than the one Windows gives by default, whose steps last up
to 15.6 ms: the thread of the example (`Presenter.hpp`) holds `timeBeginPeriod(1)` while it runs (`FineTimer.hpp`). Without it, a
run that asked for 120 frames a second displayed 96 to 101 on a 120 Hz screen.

## The example

```powershell
cmake -S . -B build -DWEBFRONT_EMBED_WEBVIEW2=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --target WebFrontNativeRendering
.\build\examples\WebFrontNativeRendering.exe --window --seconds 10      # --seconds 0: until the window is closed
```

Prerequisites: Windows 10 or later, the WebView2 Evergreen runtime, a Vulkan driver (`vulkan-1.dll` and a device that can present to
a window), and the Vulkan headers at build time. The window is the [stage common to the three
systems](NATIVE_RENDERING_EXAMPLE.md#the-window), whose engine gives its images to
[`VulkanPresenter`](NATIVE_RENDERING.md#presenting-from-vulkan); `--report` and `--cpu` run the Windows stage of the measures
(`WinWindow.hpp`), in [any of the four modes](#measuring-the-window). Without the runtime or a Vulkan device the example exits with 77 and says which.

## Measuring the window

```powershell
$env:WEBFRONT_DISPLAY_KIND = "physical"
.\build\examples\WebFrontNativeRendering.exe --window --report --seconds 10 --output results
```

`--report` puts the window above the others, keeps the display on, warms up for one second, then records for `--seconds` (at least
3) the engine's stamps, a camera change posted every 100 ms, the time the GPU ran each command buffer (timestamp queries) and, for
each frame, when the composed desktop first showed it. `--output` writes `<mode>.json` and `<mode>.csv` in the format of
[the presentation measure](PRESENTATION_MEASURE.md). `--mode` chooses the layout: `panel` (the default), `static-hud` or
`animated-hud` (the page over the scene; 77 where `qualifyOverlay()` refuses it), or `engine-only`, a window with no web view
(the runtime must be installed all the same: this adapter lends no surface without it). The scene has the same size in each: that of `--size WxH`, and a run whose monitor
cannot show it whole is refused; without the option, 1100x640 or what Windows makes of it on a narrower monitor, which the
summary gives. The measure starts once the page is loaded. `--block-js` makes the page's script loop for one second in the middle of the
run, `--minimize` minimizes the window for one second, and `--change-screen` puts it on another monitor for one second, then back
(77 with one monitor; a monitor of another scale also changes the size of the scene in pixels for that second); one at a time. A session that shows no window (locked, or a window over
the scene) measures nothing and exits with 77; during a run, the summary counts the looks that found the scene covered. A run
without display times, or whose capture stopped before its end, writes its report and also exits with 77.

**Where the display times come from.** A measured frame carries a marker: 32 black and white cells, 128 x 4 pixels at its top left,
that spell its sequence. A thread duplicates the desktop (DXGI desktop duplication), reads those pixels at each update and dates the
frame with the time Windows gives the update (`LastPresentTime`, on the performance counter). The summary calls this **compositor
feedback**. Its limits:

- it is the time of the composition that showed the frame, not of the pixels on the panel: the scan out and the monitor add their
  own delay, which only an external capture or a photodiode sees;
- duplicating the desktop may keep composed a window that Windows would otherwise have shown directly;
- an update that comes and goes between two looks of the thread has no time (the summary counts them, whatever drew them);
- when the window moves, the desktop is duplicated again where it went: the frames shown in between have no time, so the longest
  time without a new frame of `--change-screen` includes that of the measure itself;
- a remote desktop or a locked session gives no time, and the summary says why.

A monitor that Windows turns is measured too: the marker is read where the duplicated image, which is not turned, holds it. One
turned by three quarters was tried on a screen; the other two turns are checked by a unit test only. The run moves the
window when its scene does not start on the monitor, which happens when the monitor is narrower than the window.

`VK_EXT_present_timing` was tried first, on driver 617.42: at 60 frames a second it dated every other frame only (a time of zero
for the others) while the duplication of the desktop saw 60 changes a second. It is not used.

### Campaign on a real screen

[Raw summaries](benchmarks/windows-native-rendering-screen-2026-12-17.json), 2026-12-17: RTX 4060 Ti, driver 617.42, one
1920x1080 monitor at 59.9 Hz, scene of 1100x640 pixels, three runs of 10 s per line, on a desktop in use (load not controlled).

| Run | Displayed a second | Interval p50 / p99 (ms) | Posted camera change to display, p50 (ms) | GPU time p50 / p99 (ms) |
| --- | --- | --- | --- | --- |
| steady | 59.8 to 59.9 | 16.7 / 19.6 to 20.5 | 76 to 91 | 0.5 / 2.2 to 2.8 |
| `--rate 30` | 30.1 | 33.4 / 52 | 24 to 29 | 0.4 / 0.5 to 1.0 |
| `--rate 240` | 59.4 to 59.8 | 16.7 / 19.8 to 21.3 | 76 to 80 | 0.5 / 2.4 to 2.7 |
| `--load 8` | 59.6 to 59.9 | 16.7 / 19.0 to 21.3 | 64 to 80 | 5.6 to 6.3 / 7.6 to 8.4 |
| `--block-js` | 59.8 to 59.9 | 16.7 / 19.0 to 20.4 | 79 to 93 | 0.5 / 2.5 to 2.6 |
| `--minimize` | 52.3 to 52.7 (1 s minimized) | 16.7 / 32 | 81 to 95 | 0.3 to 0.5 / 2.2 to 2.7 |
| `--cpu` | 52.1 to 52.9 | 16.7 / 35 to 43 | 38 to 44 | copy only: 1.7 / 3.2 to 3.9 |

- While the page's script was blocked for 1 s, 60 frames reached the desktop during that second, in each of the three runs.
- Minimized for about 1 s, one frame reached the desktop meanwhile; the longest time without a new one was 1.1 to 1.2 s.
- The higher latency at 60 frames a second than at 30 is consistent with frames waiting in the FIFO swapchain when they are
  produced at the display's pace; this was not isolated.
- The CPU engine used two to three cores (CPU 200 to 280 %) and missed frames; the GPU engine used 1 to 3 % of one core.

### Campaign at 120 Hz

[Raw summaries](benchmarks/windows-native-rendering-screen-2026-12-27.json), 2026-12-27: Intel Iris Plus 655 (Core i5-8279U),
driver 31.0.101.2146, Windows 11 build 26200, one monitor at 120 Hz turned upright (1080x1920), three runs of 10 s per line, with
`--rate 120 --size 700x640`: 1100x640 does not fit this monitor. The budget of a frame is 8.33 ms.

| Run | Displayed a second | Interval p50 / p95 / p99 (ms) | Longest interval (ms) | Posted camera change to display, p50 (ms) | GPU time p50 / p99 (ms) |
| --- | --- | --- | --- | --- | --- |
| `--mode engine-only` | 119.9 to 120.1 | 8.3 / 8.5 to 8.7 / 8.7 to 8.8 | 8.8 to 9.6 | 13 to 20 | 0.8 to 1.9 / 0.9 to 2.4 |
| `--mode panel` | 119.9 to 120.0 | 8.3 / 8.6 / 8.8 to 8.9 | 9.3 to 9.7 | 20 to 27 | 0.8 / 1.1 |
| `--mode static-hud` | 119.9 to 120.0 | 8.3 / 8.6 to 8.9 / 8.7 to 9.6 | 9.3 to 10.1 | 13 to 20 | 0.8 / 1.0 to 2.7 |
| `--mode animated-hud` | 120.0 | 8.3 / 8.7 to 8.8 / 8.9 | 9.1 to 9.6 | 19 to 21 | 0.8 / 0.9 |
| panel, `--block-js` | 119.9 to 120.0 | 8.3 / 8.6 to 8.7 / 8.7 to 8.9 | 9.2 to 9.7 | 21 to 28 | 0.8 / 1.1 |
| static HUD, `--block-js` | 119.9 to 120.0 | 8.3 / 8.6 to 8.9 / 8.8 to 9.6 | 9.2 to 9.9 | 14 to 19 | 0.8 / 1.0 to 2.8 |
| animated HUD, `--block-js` | 120.0 | 8.3 / 8.7 / 8.9 | 9.0 to 9.4 | 20 to 21 | 0.8 / 0.9 |
| panel, `--minimize` | 105.6 to 107.0 (1 s minimized) | 8.3 / 8.6 / 8.8 to 8.9 | 9.8 to 10.0 | 20 to 21 | 0.8 / 1.0 |
| panel, `--load 8` | 19.0 to 19.4 | 50 / 83 / 83 to 90 | 242 to 291 | 113 to 141 | 50 / 60 to 258 |
| panel, `--cpu` | 75.1 to 79.5 | 16.4 to 16.6 / 16.9 / 17.0 to 17.2 | 17.4 to 25.3 | 24 | copy only: 0.2 / 0.3 |
| panel, `--rate 240` | 120.0 to 120.1 | 8.3 / 8.6 / 8.8 to 8.9 | 9.5 to 9.6 | 22 to 25 | 0.8 / 1.2 |

- **The four modes display 120 frames a second** at load 1: no interval passed 1.5 periods in their twelve runs, and at most one
  frame a run was never seen. The page, beside the scene or over it, costs no displayed frame here. These are times of the
  composed desktop, with [their limits](#measuring-the-window), not of the pixels on the panel.
- The page of `animated-hud` ran 1202 to 1203 frames of its own animation in the same 10 s. Blocked for 1 s, the page stops and
  the scene does not: 120 frames reached the desktop during that second, in each of the nine runs.
- `--minimize`: one frame reached the desktop while the window was minimized; the interval column leaves that second out.
- **Not reached**: the glass ball in eight passes takes 50 ms of this GPU, six times the budget, and the CPU ray tracing uses
  almost seven of the eight threads for 75 to 80 frames a second.
- Asked for 240, the engine shows 120: the FIFO swapchain follows the monitor.
- The machine was not idle: Windows Defender took most of the 1 to 5 % of the processor that other programs used. A rule fixed
  beforehand repeated the runs where they reached 5 %: five were, four of them with `--cpu`, and the raw file keeps them apart. A
  campaign run earlier that day, without that rule and while other programs loaded the processor, was discarded whole.

## What was validated

Machine: Windows 11 Pro for Workstations 10.0.22631, NVIDIA GeForce RTX 4060 Ti (driver 32.0.16.1742), WebView2 runtime
159.0.4402.55, one monitor at 96 dpi (scale 1). A second machine is [below](#on-an-intel-gpu). Tests in `test/web/WebView2Surface.cpp`, each a real window with a real scene
window and the real WebView2, and the real Vulkan engine where a frame is needed.

| Mode (`ctest -R WebView2Surface`) | What it proves |
| --- | --- |
| `conformance` | the fixture of the desktop adapters: deferred creation, refusal and recovery, loss of the target, resize, closing during a borrow, two windows |
| `frozen-browser` | a browser process suspended while the view is made is named and dumped by the report of a stalled test (#1253) |
| `scene` | the surface is a child window of its own, of the class of the adapter, distinct from the web view's window and not overlapping it; the geometry is the scene in pixels |
| `resize` | the panel keeps its width, the scene takes the rest, the geometry is republished at each size, the page is laid out in the panel (`innerWidth`) |
| `zero-size` | a scene of no width is not presentable, borrows are refused for that reason, the generation survives |
| `hide` | hiding and minimizing publish that the surface is not visible and refuse borrows; showing it again restores the same generation |
| `scale` | the scale is the DPI of the window over 96, an unchanged geometry is not republished, a move to another monitor keeps the surface and publishes the scale and the refresh rate found there, where a second monitor exists (**not exercised**: one monitor) |
| `page` | a click delivered to the web view reaches the page; a navigation outside the application's origin is refused; a view with no URL is not mounted and leaves nothing counted; the panel is laid out again when a page over it goes |
| `controller-failure` | a profile folder the runtime cannot use makes the view report the failure while the scene stays presentable |
| `replaced-session` | a second session replaces the first, which loses its surface at once |
| `gpu-frame` | what the compute shader draws is what `boing::pixel()` computes, for the opaque ball and for the glass one under load |
| `present-cpu` | as `present`, with the CPU ray tracing |
| `display-times` | the GPU times every frame, and a duplication of the desktop sees each of 30 frames, which stays until it is seen, after its submission and in their order, also once the window moved on its monitor; CTest runs it alone, and its window stays above those of other programs (skips without a visible window or where the desktop cannot be duplicated) |
| `minimized-frame` | a frame that reaches the engine once the window is minimized is dropped, not failed, and the scene goes on when the window is back |
| `measured-modes` | the measured window runs for a second in each of its four modes, with a scene of the size asked for, and names its files after the mode |
| `present` | 12 frames of the example engine complete on the GPU and the swapchain accepts them; the engine's swapchain and the surface are destroyed before the window; everything is given back |
| `swapchain` | the window is resized while frames are presented: a swapchain is made at each size and no frame fails |
| `close-in-flight` | a command that waits on the GPU (a `VkEvent` the test sets) is in flight when the window closes: the lease stops being current, the session detaches, the scene window is **not** destroyed and `awaitIdle` times out; once the command completes the window is released exactly once |
| `target-lost` | the lease of a lost scene window stops being current, the window is destroyed only after its command, no new window is made before then, a new generation presents |
| `command` | the page of the example, served by a real WebFront application to the web view the window mounted, proves it is that view and sets the camera of the controls; a value out of range rejects the page's Promise and changes nothing |
| `absent` | no WebView2 runtime (simulated): the window offers nothing and says so, `negotiate()` carries the sentence, the attachment fails as a refusal of the capabilities |

### On an Intel GPU

The same tests on an Intel Iris Plus 655 (Core i5-8279U, driver 31.0.101.2146, Vulkan 1.3), Windows 11 build 26200, WebView2
runtime 159.0.4402.78, on 2026-12-27: `gpu-frame` passes, so the compute shader draws the reference scene there too, and so do
the other modes, `display-times` on its monitor turned upright (1080 x 1920) included, with one exception:

- `overlay-qualify` failed once in four runs, on a measure of the overlay that took more than the 3 s it allows.

`target-lost` hung there at each run (#1274): with a frame held on the GPU, `CreateWindowExW` of the new scene window did not
return until that frame was released, here from another thread to prove it (the call returned after 3040 ms for a release at
3 s). The adapter now makes the window after the release, and the test passes.

With that change, `target-lost` also passes on the first machine, the NVIDIA GeForce RTX 4060 Ti (driver 32.0.16.1742), with
WebView2 runtime 159.0.4402.78: ten runs out of ten on 2026-12-28, 0.6 to 1.3 s each (commit 87b56b62, Release).

What this does not prove:

- These tests count frames, not a latency or a displayed rate: those are in the campaigns [at 60 Hz](#campaign-on-a-real-screen) and [at 120 Hz](#campaign-at-120-hz).
- A move between monitors of different DPI, a change of DPI by the system, touch input, a refresh rate other than 60 and 120 Hz
  and a monitor that goes away.
- The compute shader on an AMD GPU.
- A Direct3D engine, and routing by regions over the page (the overlay itself is [NATIVE_RENDERING_WINDOWS_OVERLAY](NATIVE_RENDERING_WINDOWS_OVERLAY.md), regions are #902).
- A run on a GitHub-hosted runner: those have no GPU, so the Vulkan modes skip there (exit 77) and the others run.
