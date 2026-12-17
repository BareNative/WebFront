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
| toolkit | idle | 0.0 / 0.0 / 0.0 | 39.1 / 51.2 / 52.5 | 39.7 / 51.8 / 53.1 | 0 |
| toolkit | animated | 0.0 / 0.0 / 0.0 | 40.5 / 50.9 / 53.6 | 41.1 / 51.5 / 54.2 | 0 |
| toolkit | blocked 1 s | 0.0 / 0.0 / 0.0 | 51.6 / 60.1 / 61.0 | 52.2 / 60.8 / 61.7 | 0 |
| page | idle | 19.5 / 35.0 / 865.8 | 64.7 / 75.3 / 929.1 | 65.5 / 76.1 / 929.9 | 6 |
| page | animated | 2.2 / 10.9 / 12.2 | 67.5 / 76.8 / 80.8 | 68.2 / 77.5 / 81.6 | 0 |
| page | blocked 1 s | 776.4 / 782.4 / 783.4 | 831.7 / 847.3 / 847.3 | 832.4 / 848.2 / 848.2 | 0 |
| regions | idle | 0.0 / 0.0 / 0.0 | 62.1 / 71.4 / 75.2 | 62.8 / 72.1 / 75.9 | 0 |
| regions | animated | 0.0 / 0.0 / 0.0 | 62.7 / 71.8 / 73.0 | 63.4 / 72.6 / 73.8 | 0 |
| regions | blocked 1 s | 0.0 / 0.0 / 0.0 | 56.4 / 71.6 / 80.7 | 57.2 / 72.4 / 81.6 | 0 |

The router itself, with 256 regions (the most a publication may hold), 10 000 publications in a row: `publish` 0.7 µs at p50,
0.75 µs at p99; finding that no region matches, 0.25 µs at p50.

## What it says, and what it does not

* **Delivery is what routing changes.** Toolkit and regions deliver within the measure's resolution (under 0.05 ms) whatever
  the page does. The page path waits for the page: from a few milliseconds to some twenty at p50 otherwise, the rest of the block when
  its script holds the process.
* **The 60 Hz frame pipeline dominates** what follows delivery.
* Toolkit frames are submitted sooner than the two overlay paths. That difference is between a panel and an overlay window, not
  between routing modes (page and regions, both overlays, are alike); its cause was **not investigated**.
* With an idle page, 6 presses in 100 were not answered within 3 s in both runs, and the tail reaches one second. It was **not
  diagnosed**: WebKit slowing down a view nobody sees is a possibility, not a finding.
* Not measured: real devices, the event queue of the system before a view gets the event, the compositor and the display,
  touch and pen, Windows and Linux (their adapters can use the same scenarios).
