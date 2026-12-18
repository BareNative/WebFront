# Native rendering on macOS: the overlay with a WKWebView

Can the page be drawn **over** the Metal scene, with a transparent background, instead of beside it (#929, after
[NATIVE_RENDERING_MACOS](NATIVE_RENDERING_MACOS.md))? Short answer: **not with public API, on the system measured**. The window
refuses the overlay with the measure that shows why, and the panel is the explicit fallback. A test-only hook shows that the proof
itself passes on a view that really is transparent.

## The result

Measured on an Apple M2, macOS 27.2.1, Retina, one screen, with `qualifyOverlay()`:

| Page | Public API only | `drawsBackground = NO` by KVC (non-public, test only) |
| --- | --- | --- |
| transparent CSS (`html, body { background: transparent }`) | **opaque**: the window reads white where the scene reads blue | the scene shows through and follows its changes |
| plus `underPageBackgroundColor = clear` | opaque too | not needed |
| `WKWebView.takeSnapshot` | alpha 1.0 over the transparent areas | alpha 0 |

So the overlay is **not offered**: `Window::offer()` is empty and carries the sentence of the proof ("the scene does not show
through the page: ... the web view is opaque with the public API"), `negotiate()` fails with it, `attachDesktop()` refuses, and an
application chooses the panel itself: an overlay window that was refused offers nothing, so the fallback is a **panel window** (`Layout::panel`) that the application creates and attaches instead, as `overlay-refused` does; a fallback in the request only helps against the offer of a window that can provide it. WebFront never depends on `drawsBackground` by KVC and never
infers transparency from `underPageBackgroundColor` alone.

## How the proof is made (public API only)

`Window::qualifyOverlay()` runs before any session, on the main thread, with the window shown:

1. The scene view shows a plain layer of a known colour A1; a web view with a transparent page and one opaque control at (10, 10)
   points is mounted over it.
2. The window is composited in this process (`bitmapImageRepForCachingDisplayInRect:` and `cacheDisplayInRect:toBitmapImageRep:`:
   no screen capture and no permission) **with the web view hidden, then shown**. A point the page leaves transparent must read the
   same in both (the scene), and the point under the control must differ.
3. The scene changes to A2 and the measure is made again. The result must follow the scene, and the control must not move: an
   opaque page painted with the scene's colour passes a colour check and fails here.
4. The window's hit test must give the page, not the scene, for a transparent point and for the control.

The comparison is against the same window with the view hidden, so the colour space of the readback does not matter. The outcome is
in `Window::overlayProof()`.

Only after the three checks pass does the offer say `{overlay, nativeTarget, page}` (page input routing: the page covers the scene
and relays its actions), and `{overlay, nativeTarget, regions}` (below). It never offers `adjacentViewport` or `toolkit`
routing for an overlay window. With the public API the proof refuses, so neither is offered to an application today.

## Routing by regions

`Window::routeInputs({&router, synchronize})` puts a view over the web view whose `hitTest:` answers only for the points the
[router](NATIVE_RENDERING.md#input-routing) gives to the scene: AppKit then keeps a gesture with whoever got its start, and
the page receives its own events from AppKit, never re-sent. The scene gets the mouse, the wheel and a trackpad's scroll
(momentum included), pinch and rotation; the keyboard stays the page's, so a shortcut keeps working after a gesture in the
scene. A gesture of the scene is cancelled when the window stops being the key window or closes. A busy page does not delay
the scene.

| Input | On macOS 27.2.1, Apple M2, with the positive control |
| --- | --- |
| Mouse press, drag, wheel; busy page; loss of focus and closing during a gesture | verified with events given to AppKit's views (`input-regression-regions`) |
| Trackpad momentum, pinch, rotation; hover and cursor; first click in an inactive window | implemented, **not run** |
| Pen pressure, input method, drag and drop, system gestures, VoiceOver | **not run**; no pen is read |

## The positive control

`Options::configureView` runs on every web view the window makes. The tests use it to apply the non-public KVC setting, which
shows that the proof, the offer, the conformance fixture and the HUD below work on a view that really is transparent. An embedder
that accepts a non-public setting can do the same at their own risk; the overlay is then offered only if `qualifyOverlay()`
measures it, so a system that ignores the setting is still refused.

## What the tests check

Modes of `ctest -R WKWebViewSurface`, on the real window, WKWebView and Metal engine:

| Mode | What it checks |
| --- | --- |
| `overlay-refused` | public API only: not offered before and after the proof, the refusal is the measured one, `negotiate()` carries it, the panel fallback is negotiated, a refused window attaches nothing (if a system makes the view transparent, the qualified contract is checked instead) |
| `overlay-control` | the control qualifies; an opaque page and an opaque page of the scene's colour are refused for the transparency, not the control; the overlay is offered with page and region routing only |
| `overlay-declined` | qualifying under an attached session is declined and withdraws nothing |
| `input-regression`, `-overlay`, `-regions` | the [common input page](NATIVE_RENDERING.md#the-input-regression-page), beside the scene, over it, and routed by regions |
| `conformance-overlay` | the fixture of the desktop adapters on the overlay window (skipped if the control is not transparent) |
| `overlay-static-hud`, `overlay-animated-hud` | a real Metal engine under a transparent HUD: a click reaches the control, typing reaches the field, frames keep completing while the page's script blocks for a second, a resize keeps both usable; the same run in the panel layout is the reference (this machine: about 110 frames in the overlay against 155 in the panel over the same time, and 17 completed during the one-second script block) |

The scene seen through the page is proven by the probe (a layer of known colour). AppKit may not composite a `CAMetalLayer` into
the readback of the HUD runs: the test then prints `NOT VERIFIED` for the engine's pixels instead of passing.

## Reproducing the refusal

```bash
cmake -S . -B build -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON -DWEBFRONT_EMBED_WKWEBVIEW=ON
cmake --build build --target wkwebview_surface
build/test/web/wkwebview_surface.app/Contents/MacOS/wkwebview_surface overlay-refused
```

The output names the colours read. A system that offers a public way to make the web view transparent turns that test into the
qualified branch, and the overlay becomes offered with no other change.

## Limits

One machine and one macOS version were measured. The HUD counts are not the [presentation measure](PRESENTATION_MEASURE.md); a
move between screens and a refresh rate other than 60 Hz are not covered.
