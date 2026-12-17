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
still in flight draws into a valid window; the release destroys it. A lost target (`dropTarget()`) revokes the generation and
makes a new scene window, of a new generation, at the next turn. The release only destroys a window that is still of the class
of the adapter and still carries the number of its own surface, never another window that reused the handle.

## Geometry and DPI

The thread is made per-monitor DPI aware (v2) when the window is created, so that the layout, the geometry and WebView2 agree on
pixels. Published by revision from what Windows reports, and only when it changed: the size of the scene window's client area in
logical units (1/96 inch), the scale (`GetDpiForWindow / 96`), whether the window is visible (shown, not minimized, not cloaked by
another virtual desktop) and the refresh rate of its monitor (`EnumDisplaySettings`). A resize, a `WM_DPICHANGED`, a minimization,
a hide and a display change each republish it. A scene of zero width or height is not presentable: borrows are refused as
`notPresentable` and the same generation presents again once it has a size.

The web view is a column of `Options::panelWidth` logical units beside the scene; the scene takes the rest. Both are laid out on
every resize. Windows reports no true occlusion by other windows: a window covered by another still counts as visible.

## The web view

The view the session mounts is a WebView2 with its own temporary profile folder, removed with the window, and in InPrivate mode
where the runtime has it. It loads the URL of the session after the application's content policy admitted it, every later
navigation is judged by the same policy (`BoundContentPolicy::allowsNavigation`), and a page cannot open another window. The proof
of the view (`viewLaunchScript`) runs at the start of each of its documents, which is what lets `ui.viewGrant()` tell the view of a
session from any other connection. If the environment or the controller cannot be created (the runtime refuses the profile folder,
for instance) the view reports why (`failure()`) and the scene keeps working.

## Vulkan engine of the example

`examples/native-rendering/VulkanEngine.hpp` is what presents the scene: a compute shader (`BoingScene.comp`, from its committed
SPIR-V, the one the Linux engine runs) ray traces the frame into a buffer of the GPU, and the same command buffer copies it into
the image the swapchain gave, which the engine presents: no pixel is read or written by the CPU. `--cpu` ray traces on the CPU
instead (`boing::pixel`, as in the host-loop example) and keeps the same copy and presentation. The load of the scene is how many
times the shading is done. The shader writes `B8G8R8A8_UNORM`: a surface without it, or a device that refuses the pipeline, fails
its frames with the reason, and the engine never changes to the CPU by itself. The swapchain is made again at each size and after an out-of-date presentation; its surface
and swapchain are destroyed after the device went idle, at `retire()` or when the engine is given another window. A frame ends
when its fence signals. "Presented" counts the presentations that the swapchain accepted, **not** frames seen on a screen.

## The example

```powershell
cmake -S . -B build -DWEBFRONT_EMBED_WEBVIEW2=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --target WebFrontNativeRendering
.\build\examples\WebFrontNativeRendering.exe --window --seconds 10      # --seconds 0: until the window is closed
```

Prerequisites: Windows 10 or later, the WebView2 Evergreen runtime, a Vulkan driver (`vulkan-1.dll` and a device that can present to
a window), and the Vulkan headers at build time. Without the runtime or a Vulkan device the example exits with 77 and says which.

## What was validated

Machine: Windows 11 Pro for Workstations 10.0.22631, NVIDIA GeForce RTX 4060 Ti (driver 32.0.16.1742), WebView2 runtime
159.0.4402.55, one monitor at 96 dpi (scale 1). Tests in `test/web/WebView2Surface.cpp`, each a real window with a real scene
window and the real WebView2, and the real Vulkan engine where a frame is needed.

| Mode (`ctest -R WebView2Surface`) | What it proves |
| --- | --- |
| `conformance` | the fixture of the desktop adapters: deferred creation, refusal and recovery, loss of the target, resize, closing during a borrow, two windows |
| `scene` | the surface is a child window of its own, of the class of the adapter, distinct from the web view's window and not overlapping it; the geometry is the scene in pixels |
| `resize` | the panel keeps its width, the scene takes the rest, the geometry is republished at each size, the page is laid out in the panel (`innerWidth`) |
| `zero-size` | a scene of no width is not presentable, borrows are refused for that reason, the generation survives |
| `hide` | hiding and minimizing publish that the surface is not visible and refuse borrows; showing it again restores the same generation |
| `scale` | the scale is the DPI of the window over 96, an unchanged geometry is not republished (a move between monitors of different DPI is **not exercised**: one monitor) |
| `page` | a click delivered to the web view reaches the page; a navigation outside the application's origin is refused; a view with no URL is not mounted and leaves nothing counted; the panel is laid out again when a page over it goes |
| `controller-failure` | a profile folder the runtime cannot use makes the view report the failure while the scene stays presentable |
| `replaced-session` | a second session replaces the first, which loses its surface at once |
| `gpu-frame` | what the compute shader draws is what `boing::pixel()` computes, for the opaque ball and for the glass one under load |
| `present-cpu` | as `present`, with the CPU ray tracing |
| `present` | 12 frames of the example engine complete on the GPU and the swapchain accepts them; the engine's swapchain and the surface are destroyed before the window; everything is given back |
| `swapchain` | the window is resized while frames are presented: a swapchain is made at each size and no frame fails |
| `close-in-flight` | a command that waits on the GPU (a `VkEvent` the test sets) is in flight when the window closes: the lease stops being current, the session detaches, the scene window is **not** destroyed and `awaitIdle` times out; once the command completes the window is released exactly once |
| `target-lost` | the lease of a lost scene window stops being current, the window is destroyed only after its command, a new generation presents |
| `command` | the page of the example, served by a real WebFront application to the web view the window mounted, proves it is that view and sets the camera of the controls; a value out of range rejects the page's Promise and changes nothing |
| `absent` | no WebView2 runtime (simulated): the window offers nothing and says so, `negotiate()` carries the sentence, the attachment fails as a refusal of the capabilities |

What this does not prove:

- The [presentation measure](PRESENTATION_MEASURE.md) (#925) has not been run on this path: the figures above are counts, not a
  latency or a displayed rate.
- A move between monitors of different DPI, a change of DPI by the system, touch input, a refresh rate other than the monitor's
  and a monitor that goes away.
- The compute shader on a GPU other than the RTX 4060 Ti.
- A Direct3D engine, and routing by regions over the page (the overlay itself is [NATIVE_RENDERING_WINDOWS_OVERLAY](NATIVE_RENDERING_WINDOWS_OVERLAY.md), regions are #902).
- A run on a GitHub-hosted runner: those have no GPU, so the Vulkan modes skip there (exit 77) and the others run.
