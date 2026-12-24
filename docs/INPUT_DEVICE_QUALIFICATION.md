# Qualifying input routing on real devices

[Back to native rendering](NATIVE_RENDERING.md)

The automated tests inject events. They say nothing about a finger, a stylus, a software keyboard or a screen reader. This is
the scenario a person runs on a device (#1004), how to write the result down, and what is known today. **No step of it has
been run on a real device yet**: the author had no touch screen, stylus, software keyboard or screen reader to run it on, so
the matrix below announces no support for any of them. The first result file in `docs/validation/` changes the cells it
covers, and only those.

## The program

The surface test of each adapter has two modes for a person, with the [common input page](NATIVE_RENDERING.md#the-input-regression-page)
over the scene: `input-by-hand` (page routing) and `input-by-hand-regions` (the scene element is the scene's).

```bash
cmake -S . -B build -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON   # plus the frontend of the system
build/test/web/webkitgtk_surface input-by-hand-regions                                   # Linux (-DWEBFRONT_EMBED_WEBKITGTK=ON)
build/test/web/webview2_surface.exe input-by-hand-regions                                # Windows (-DWEBFRONT_EMBED_WEBVIEW2=ON)
build/test/web/wkwebview_surface.app/Contents/MacOS/wkwebview_surface input-by-hand-regions  # macOS (-DWEBFRONT_EMBED_WKWEBVIEW=ON)
```

They print every input the scene receives (type, contact, phase, position, pressure) and, when they change, the counters of
the page (`go`, `down`, `up`, `wheel`, `camera`, `keys`, `shortcut`), the focused element and the text of the first field.
Do not resize the window: the regions are published once. On macOS the overlay uses the tests' non-public setting, so a result
there does not apply to a product (which is refused the overlay).

## The scenario

The scene element is the area labelled "scene" at the bottom of the page. For each step, run it with each device present.

| Step | Do | Expected with `regions` |
| --- | --- | --- |
| 1 | Tap or click "go" | `go` +1; nothing for the scene |
| 2 | Tap or click the scene element | `scene <type> began`, then `ended`, at that place; the page's counters unchanged |
| 3 | Drag from the scene onto "go", release | one `began`, `moved`…, `ended` for the scene; `go` unchanged |
| 4 | Select text of the page by dragging | the text is selected; nothing for the scene |
| 5 | Scroll the panel, then over the scene (wheel, two fingers) | the panel scrolls; then `scene wheel`, down is positive |
| 6 | Two contacts at once: one on the scene, one on "go" | each keeps its own recipient |
| 7 | Pinch and rotate on the scene (touchpad, screen) | `scene gesture`, or two contacts; the page is not zoomed |
| 8 | Press with a stylus, lightly then hard | type `pen`, a pressure that follows |
| 9 | Keep a contact on the scene and switch to another window | `cancelled`, and no contact stays held |
| 10 | Tap the first field, type with the software keyboard, then touch the scene | the text arrives; the keyboard stays with the field |
| 11 | Compose with an input method (an accent, a CJK word) in the field | the composition arrives whole |
| 12 | Drag a file or a selection from another application over the page and the scene | the page behaves as without routing |
| 13 | With the screen reader on, move through the controls and activate "go" | every control is reachable and named; `go` +1 |
| 14 | With the screen reader on, explore the scene element | record what is announced: the scene itself has no accessible content |
| 15 | Use the gestures of the system (back, overview, notification) from over the scene | the system acts; the scene gets `cancelled` if it had the contact |
| 16 | Rotate the screen (or resize the window to the other orientation) with a contact on the scene, then touch it again | the contact is `cancelled`; after the rotation the scene element's regions are those of the new size, the next contact lands on the scene, and nothing reaches the page |
| 17 | Scroll the page until the first field is at the bottom of the screen, tap it so that the software keyboard rises | record whether the field stays visible or is hidden by the keyboard; the page's scroll is the page's, and a touch on the part of the scene still visible is for the scene |
| 18 | Without touch, mouse or touchpad: reach "go", the field and the scene element with Tab and Shift+Tab, activate "go" with Space or Enter, type in the field | focus order follows the page; the focus ring is visible; `go` +1; `keys` counts what was typed in the field; `shortcut` shows what the scene receives. Record whether the scene can be reached or operated by keys at all (it is not required to be) |

## Writing a result down

One file per device in `docs/validation/`, named `input-<system>-<device>-<date>.md`, holding:

```text
Device:        model, screen scale, touch / stylus / touchpad
System:        name and version; on Linux the display system (Wayland, X11, Xwayland) and compositor
Web engine:    version
WebFront:      commit
Mode:          input-by-hand or input-by-hand-regions
Screen reader: name and version, or none
Steps:         one line each: number, device used, pass / fail / not applicable / not run, what was seen
Trace:         the program's output
```

A step passes only if it was done with the device named. A failure is kept, with its trace.

## Matrix

**observed** on a device · **simulated** by injected events in CI · **refused** by the product · **not tested**.

| Input, with `regions` | Linux X11 | Linux Wayland | macOS | Windows |
| --- | --- | --- | --- | --- |
| The overlay itself | simulated (Xvfb) | simulated (headless GNOME Shell) | refused (public API) | simulated |
| Mouse: press, drag, wheel | simulated | simulated | simulated¹ | simulated |
| Loss of focus, closing during a gesture | simulated | simulated | simulated¹ | simulated |
| Touchpad scroll momentum, pinch, rotation | not tested | not tested | not tested | not tested |
| Touch | not tested | simulated | refused (no touch screen) | not tested |
| Stylus and pressure | not tested | not tested | not tested | not tested |
| Software keyboard | not tested | not tested | not tested | not tested |
| Input method composition | not tested | simulated | not tested | not tested |
| Drag and drop | not tested | simulated | not tested | not tested |
| Screen reader | not tested | not tested | not tested | not tested |

¹ With the tests' transparency setting, which a product does not have.

The other modes and views, for what is demonstrated by tests and what no device has exercised (the same four words; every
cell not tested is a cell for the scenario above):

| Mode or view | Mouse | Touch, stylus | Software keyboard, input method | Screen reader |
| --- | --- | --- | --- | --- |
| `toolkit` routing (scene beside the page: `input-regression`) | simulated, real events on each of the three desktop adapters | touch simulated under Wayland; stylus not tested | input method simulated under Wayland; software keyboard not tested | not tested; under Wayland the accessibility tree has the controls and the scene |
| `page` routing (the page over the scene: `input-regression-overlay`) | simulated, real events on each of the three desktop adapters¹ | touch simulated under Wayland; stylus not tested | input method simulated under Wayland; software keyboard not tested | not tested; under Wayland the accessibility tree has the controls and the scene |
| `regions` routing | see above | see above | see above | see above |
| A fallback the application listed (no adapter chooses one by itself) | the negotiation is simulated; the input of a fallback is not run on its own | not tested | not tested | not tested |
| Windowless CEF view (`CEFOffscreenInput`, both routings) | simulated, events given to the view; each line says `PASS`, `FAIL` or `NOT RUN` | not tested | not tested | not tested |

No Android or iOS adapter exists (#904).
