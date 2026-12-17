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
| toolkit | idle | 0.0 / 0.0 / 0.0 | 39.7 / 51.2 / 52.9 | 40.3 / 51.8 / 53.6 | 0 |
| toolkit | animated | 0.0 / 0.0 / 0.0 | 39.3 / 50.7 / 51.2 | 39.9 / 51.3 / 51.9 | 0 |
| toolkit | blocked 1 s | 0.0 / 0.0 / 0.0 | 43.3 / 59.3 / 59.5 | 43.9 / 59.9 / 60.2 | 0 |
| page | idle | 22.8 / 36.6 / 106.8 | 65.2 / 76.7 / 143.6 | 65.9 / 77.6 / 144.4 | 1 |
| page | animated | 6.7 / 35.4 / 37.0 | 62.6 / 74.5 / 77.9 | 63.4 / 75.2 / 78.7 | 2 |
| page | blocked 1 s | 775.9 / 784.8 / 785.2 | 833.4 / 847.7 / 849.6 | 834.2 / 848.5 / 850.4 | 0 |
| regions | idle | 0.0 / 0.0 / 0.0 | 64.7 / 73.6 / 75.9 | 65.4 / 74.3 / 76.7 | 0 |
| regions | animated | 0.0 / 0.0 / 0.0 | 64.9 / 74.8 / 78.4 | 65.6 / 75.6 / 79.2 | 0 |
| regions | blocked 1 s | 0.0 / 0.0 / 0.0 | 47.4 / 72.9 / 74.0 | 48.2 / 73.6 / 74.8 | 0 |

The router itself, with 256 regions (the most a publication may hold), 10 000 publications in a row: `publish` 0.75 µs at p50,
0.8 µs at p99; finding that no region matches, 0.25 µs at p50.

## What it says, and what it does not

* **Delivery is what routing changes.** Toolkit and regions deliver within the measure's resolution (under 0.05 ms) whatever
  the page does. The page path waits for the page: from a few milliseconds to some twenty at p50 otherwise, the rest of the block when
  its script holds the process.
* **The 60 Hz frame pipeline dominates** what follows delivery.
* Toolkit frames are submitted sooner than the two overlay paths. That difference is between a panel and an overlay window, not
  between routing modes (page and regions, both overlays, are alike); its cause was **not investigated**.
* One or two presses in 100 of the page path were not answered within 3 s, in both runs. It was **not diagnosed**: WebKit
  slowing down a view nobody sees is a possibility, not a finding.
* Not measured: real devices, the event queue of the system before a view gets the event, the compositor and the display,
  touch and pen, Windows and Linux (their adapters can use the same scenarios).
