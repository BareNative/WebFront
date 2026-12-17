# Latency of the input routing paths

[Back to native rendering](NATIVE_RENDERING.md) · [presentation measure](PRESENTATION_MEASURE.md)

What the three ways of giving a gesture to the engine cost (#1003), measured on **one machine, with injected events and no
frame shown on a screen**. These are not the latencies a user feels, and nothing here compares the operating systems.

## What was run

`WKWebViewSurface input-latency` (`test/web/WKWebViewInputLatency.hpp`), by hand, never by CTest:

```bash
build/test/web/wkwebview_surface.app/Contents/MacOS/wkwebview_surface input-latency
```

| Path | The press | What gives it to the engine |
| --- | --- | --- |
| toolkit | on a plain `NSView` over the scene pane, beside the page (`Layout::panel`) | its `mouseDown:` |
| page | on the web view over the scene (`Layout::overlay`, `page` routing) | the page's `pointerdown`, then `webFront.cppFunction` |
| regions | on the adapter's input view (`routeInputs`) | the router's queue, drained at once by the consumer |

The stamps, all of `std::chrono::steady_clock`: the injection (just before the event is given to the view), the delivery (the
engine's side changes the settings of the scene), the submission of the first frame made with them (the engine of the example,
60 Hz) and the completion of that frame by the GPU. **The last stage is GPU completion seen by the CPU**: no stamp observes the
display. Each cell discards 10 presses, then keeps 100 (20 with the page blocked for a second, pressed 200 ms into the block).

## Results

Apple M2, macOS 27.2.1, WebKit of the system, the screen locked (the engine presents into a window nobody sees). The overlay
uses the non-public transparency setting of the tests' positive control: the product does not offer it
([why](NATIVE_RENDERING_MACOS_OVERLAY.md)). Milliseconds, p50 / p95 / p99, second of two runs:

| path | page | delivered to the engine | frame submitted | frame finished by the GPU | lost |
| --- | --- | --- | --- | --- | --- |
| toolkit | idle | 0.0 / 0.0 / 0.0 | 36.9 / 48.1 / 49.4 | 37.5 / 48.7 / 50.0 | 0 |
| toolkit | animated | 0.0 / 0.0 / 0.0 | 37.7 / 47.6 / 50.3 | 38.3 / 48.2 / 50.9 | 0 |
| toolkit | blocked 1 s | 0.0 / 0.0 / 0.0 | 42.8 / 58.3 / 68.2 | 43.4 / 59.0 / 68.8 | 0 |
| page | idle | 17.2 / 105.4 / 1003.8 | 65.9 / 143.0 / 1048.7 | 66.7 / 143.8 / 1049.5 | 6 |
| page | animated | 2.2 / 10.6 / 15.5 | 63.4 / 72.4 / 73.8 | 64.1 / 73.1 / 74.5 | 0 |
| page | blocked 1 s | 775.4 / 783.7 / 785.1 | 832.5 / 842.8 / 843.4 | 833.3 / 843.5 / 844.1 | 0 |
| regions | idle | 0.0 / 0.0 / 0.0 | 64.4 / 70.8 / 72.1 | 65.1 / 71.5 / 72.8 | 0 |
| regions | animated | 0.0 / 0.0 / 0.0 | 61.3 / 72.2 / 74.4 | 62.1 / 73.0 / 75.2 | 0 |
| regions | blocked 1 s | 0.0 / 0.0 / 0.1 | 62.9 / 85.1 / 87.8 | 63.8 / 85.9 / 88.7 | 0 |

The router itself, with 256 regions (the most a publication may hold), 10 000 publications in a row: `publish` 0.6 µs at p50,
0.9 µs at p99; finding that no region matches, 0.25 µs at p50.

## What it says, and what it does not

* **Delivery is what routing changes.** Toolkit and regions deliver within the measure's resolution (under 0.05 ms) whatever
  the page does. The page path waits for the page: a few milliseconds at p50 when it is animating, the rest of the block when
  its script holds the process.
* **The 60 Hz frame pipeline dominates** what follows delivery.
* Toolkit frames are submitted sooner than the two overlay paths. That difference is between a panel and an overlay window, not
  between routing modes (page and regions, both overlays, are alike); its cause was **not investigated**.
* With an idle page, 6 presses in 100 were not answered within 3 s in both runs, and the tail reaches one second. It was **not
  diagnosed**: WebKit slowing down a view nobody sees is a possibility, not a finding.
* Not measured: real devices, the event queue of the system before a view gets the event, the compositor and the display,
  touch and pen, Windows and Linux (their adapters can use the same scenarios).
