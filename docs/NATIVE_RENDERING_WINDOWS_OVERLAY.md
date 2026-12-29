# Native rendering on Windows: the overlay with WebView2

`win32surface::Window` with `Options::layout = Layout::overlay` draws the page **over** the scene instead of beside it
(ADR-031, #927). The page is a WebView2 *composition* controller, drawn by a DirectComposition tree of the top-level window
above the scene `HWND`, with a transparent background. The window offers `{overlay, nativeTarget, page}` only after
`qualifyOverlay()` measured on this machine that the scene shows through the page and that a control of the page is drawn over
it. Before the proof, and after a refused one, the offer is empty and carries the reason; the panel (`Layout::panel`, the
windowed WebView2 of [NATIVE_RENDERING_WINDOWS](NATIVE_RENDERING_WINDOWS.md)) is the explicit fallback an application chooses by
creating a panel window instead. WebFront never declares the overlay available without a measure, made now or at an earlier start
[on the same configuration](#one-measure-for-several-starts).

## The two paths compared

| | Windowed WebView2 (panel) | WebView2 composition (overlay) |
| --- | --- | --- |
| Page | its own child window beside the scene | a visual of the top window's DirectComposition tree, over the scene |
| Transparency | none: a child window is opaque | `DefaultBackgroundColor` with alpha 0; the visual blends with what is under it |
| Input | the web view's window receives the pointer, keys and touch | the top window receives them and relays them (`SendMouseInput`, `SendPointerInput`); the scene window answers `HTTRANSPARENT` |
| Cursor and focus | the web view's | the cursor the page asks for (`WM_SETCURSOR`), the focus moved to the page on a press |
| Offered | `{adjacentViewport, nativeTarget, toolkit}` | `{overlay, nativeTarget, page}`, only once measured |

## How the proof is made

`Window::qualifyOverlay()` runs before any session, on the interface thread, with the window shown (it makes the window topmost
for the measure, then restores it):

1. The scene window paints a colour A1 in a small square around each of the two points read, and a transparent page with one
   small opaque control at (30, 30) is mounted over it. The rest of the window keeps `Options::background`: an application
   that gives the background of its page shows its user, during the measure, that colour and three dots of a few pixels.
2. The desktop is read at two points (`BitBlt` with `CAPTUREBLT` from the screen, in this process, no permission) with the web
   view **hidden, then shown**: the scene point must read the same in both, the control point must read the control's colour.
3. The scene changes to A2 and the measure is made again: what shows through must follow, and the control must not move. An
   opaque page painted with the scene's colour passes a colour check and fails here.
4. `WM_NCHITTEST` of the scene window gives the pointer to the page for a transparent point and for the control.

Each reading of steps 2 and 3 waits until the two points show what a good overlay shows, and still show it 60 ms later; there is
no fixed wait. A machine that qualifies takes a few frames for each (`OverlayProof::reading` is the total), and a refusal waits
for up to two seconds, so that a slow machine is not refused for its slowness.

### One measure for several starts

What is proven depends on the machine, not on the run. An application that gives `Options::profileFolder` a folder of its own
measures once: the accepted proof is kept there (`webfront-overlay-proof.txt`), and the next `qualifyOverlay()` takes it back
without showing nor reading anything (`OverlayProof::remembered`). Without that option the profile is a temporary folder, removed
with the window, and each start measures.

The proof is kept with a readable key, and any difference means a new measure: the version of the WebView2 runtime and
the `WEBVIEW2_*` variables and the policies that choose it or add to its command line, the build of Windows with its cumulative update, every display adapter with its driver,
the window's monitor, its scale, colour space and depth, a remote session, the high contrast, `Options::opaquePage` and
the page of the proof. When the system, an adapter or the monitor cannot be identified, nothing is kept (`Window::overlayKey()` is then
empty). A refusal is never kept, and a damaged file counts as none.

The key does not see everything, such as a program that changes how windows are composed. Only the last proof is kept: a window
that opens on another monitor measures again. An
application whose user reports a page that hides the scene calls `Window::forgetOverlayProof()`, then qualifies again. The
proof is as trustworthy as the profile folder: a program that can write there can declare the overlay proven, on a machine where
the page would then hide the scene; it gains nothing else.

A machine whose desktop cannot be read from the process (a locked screen, no display, a window covered by another) does not get
a verdict: the call returns the sentence "the overlay cannot be measured: ..." and the tests skip. The outcome is in
`Window::overlayProof()`. Qualifying under a mounted view or an attached session is declined and withdraws nothing.
`Options::opaquePage` keeps the opaque background WebView2 gives a page, which is how the tests show a refusal.

## Measured

Windows 11 build 22631, RTX 4060 Ti, WebView2 runtime 159.0.4402.55, one monitor at 96 dpi (~59 Hz), the CPU ray tracer of the
example presenting through the Vulkan swapchain:

* Qualified: scene `#2040C0` alone and through the page, control `#2040C0 -> #E01010`.
* With the opaque default background: refused ("the scene reads #2040C0 and the window #FFFFFF where the page is transparent").
* A static and an animated HUD (button, counter moving every animation frame) over the live scene: the click reaches the control,
  the scene is on the screen behind the page, and the engine keeps presenting while a script of the page blocks for a second.

| One second | Overlay | Panel (same scene size) |
| --- | --- | --- |
| Frames completed, static HUD | 56 | 58 |
| ... during a one-second script block | 60 | 55 |
| Frames completed, animated HUD | 55 | 57 |
| ... during a one-second script block | 60 | 54 |

These counts are a first comparison on one machine, not the [presentation measure](PRESENTATION_MEASURE.md).

## Routing by regions

After the proof the window also offers `{overlay, nativeTarget, regions}`. `Window::routeInputs({&router, synchronize})` makes
the relay ask the [router](NATIVE_RENDERING.md#input-routing) first: only the page's gestures reach WebView2
(`SendMouseInput`, `SendPointerInput`), the scene's are queued for the engine, and a mouse message that Windows synthesizes from
a touch or a pen is dropped. The scene keeps the capture of a gesture it started, has the arrow cursor, and loses the gesture
when the window is no longer active, loses the capture or closes. The keyboard stays the page's. A busy page does not delay the
scene.

| Input | State |
| --- | --- |
| Mouse press, drag, wheel; busy page; deactivation and closing during a gesture | simulated in CI with posted messages (`input-regression-regions`); **not observed with a device** |
| Touch and pen (`WM_POINTER*`), their pressure and cancellation; cursor; capture taken by another window | implemented, **not run** |
| Input method, drag and drop, system gestures, UI Automation, several monitors of different DPI | **not run** |

## Transparent zones and controls

The page decides what is transparent: where it paints nothing the scene shows. Under `InputRouting::page` a pointer over the
whole scene belongs to the page, so a transparent zone of the page still receives it; under `regions` the page publishes which
areas pass through to the scene.

## What the tests check

Modes of `ctest -R WebView2Surface`:

| Mode | What it checks |
| --- | --- |
| `overlay-qualify` | not offered before the proof; qualified with the transparent default; the offer is `overlay` with page or region routing only; a panel window has nothing to qualify |
| `overlay-refused` | opaque default: refused with the measure, `negotiate()` carries it, the panel fallback is negotiated, a page of the scene's colour is refused for transparency, a refused window attaches nothing |
| `overlay-control` | an opaque page and a page with no control are refused; the overlay qualifies again; under an attached session it is not measured again and stays offered |
| `input-regression`, `-overlay`, `-regions` | the [common input page](NATIVE_RENDERING.md#the-input-regression-page), beside the scene, over it, and routed by regions |
| `overlay-remembered` | with a profile folder, the next window takes the proof back without a measure and attaches; another page, an opaque page, a damaged file and a forgotten proof are measured |
| `overlay-input` | the pointer over a transparent area, a click on the control and a wheel turn reach the page; the page covers the scene; typing is reported (Windows decides the foreground), not asserted |
| `static-hud`, `animated-hud` | the real Vulkan engine under a transparent HUD: a click reaches the control, the scene is on the screen behind the page, frames keep completing while the page's script blocks; `static-hud` then runs the same engine beside the page, as the reference |

## Reproducing

```powershell
cmake -S . -B build -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON -DWEBFRONT_EMBED_WEBVIEW2=ON
cmake --build build --target webview2_surface
build\test\web\webview2_surface.exe overlay-refused
build\test\web\webview2_surface.exe animated-hud
```

## Limits

* Two machines were measured, one monitor each: the one above, and an Intel Iris Plus 655 where the overlay also qualifies
  ([its results](NATIVE_RENDERING_WINDOWS.md#on-an-intel-gpu)). DirectComposition above a child window with its own swapchain worked
  on both; another driver or compositor can differ, which is what the proof is for.
* Touch and pen are relayed (`SendPointerInput`) but no touch device was available: **not exercised**. Mouse, wheel and
  keyboard are.
* The conformance fixture of the desktop adapters is not run on the overlay window yet.
* Typing in the page depends on the process owning the foreground; the test reports it instead of asserting it.
* A move between monitors of different DPI and the HUD under a high-DPI display are not exercised.
