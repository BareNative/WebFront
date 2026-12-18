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

The stamps, all of `std::chrono::steady_clock` (the clock of `Trace`): the injection (just before the event is given to the view), the delivery (the
engine's side changes the settings of the scene), the submission of the first frame made with them (the engine of the example,
60 Hz) and the completion of that frame by the GPU. **The last stage is GPU completion seen by the CPU**: no stamp observes the
display. Each cell discards 10 presses, then keeps 100 (20 with the page blocked for a second, pressed 200 ms into the block).

## Results

Apple M2 (Mac14,2), macOS 27.2.1, WebKit of the system, the screen asleep (the engine presents into a window nobody sees, and
the page says `hidden`). The overlay uses the non-public transparency setting of the tests' positive control: the product
does not offer it ([why](NATIVE_RENDERING_MACOS_OVERLAY.md)). Milliseconds, p50 / p95 / p99, second of two runs:

| path | page | delivered to the engine | frame submitted | frame finished by the GPU | late | lost |
| --- | --- | --- | --- | --- | --- | --- |
| toolkit | idle | 0.0 / 0.0 / 0.0 | 48.2 / 57.7 / 60.0 | 49.0 / 58.3 / 60.7 | 0 | 0 |
| toolkit | animated | 0.0 / 0.0 / 0.0 | 44.8 / 55.7 / 59.8 | 45.6 / 56.3 / 60.5 | 0 | 0 |
| toolkit | blocked 1 s | 0.0 / 0.0 / 0.0 | 52.6 / 66.9 / 68.8 | 53.3 / 67.9 / 69.6 | 0 | 0 |
| page | idle | 7.9 / 41.7 / 94.2 | 56.1 / 86.9 / 152.6 | 56.9 / 87.9 / 153.4 | 1 | 0 |
| page | animated | 7.1 / 42.7 / 88.3 | 57.9 / 87.9 / 155.4 | 58.8 / 88.7 / 156.2 | 2 | 0 |
| page | blocked 1 s | 774.8 / 783.1 / 786.6 | 842.6 / 853.5 / 859.7 | 843.5 / 854.4 / 860.6 | 0 | 0 |
| regions | idle | 0.0 / 0.0 / 0.0 | 52.9 / 82.4 / 85.3 | 53.1 / 83.2 / 86.1 | 0 | 0 |
| regions | animated | 0.0 / 0.0 / 0.0 | 53.7 / 88.1 / 91.3 | 54.5 / 88.9 / 92.1 | 0 | 0 |
| regions | blocked 1 s | 0.0 / 0.0 / 0.1 | 71.6 / 100.7 / 113.4 | 72.5 / 101.7 / 114.2 | 0 | 0 |

*late*: not answered within 3 s, answered once the host asked the page something; these presses are in no percentile. In the
first run of the same session the page path had 5 late presses in each of two cells, and its p95 and p99 reached seconds;
the other paths were as above. The numbers of the page path therefore vary from run to run; the others hardly do.

The router itself, with 256 regions (the most a publication may hold), 10 000 publications in a row: `publish` 0.75 µs at p50,
0.8 µs at p99; finding that no region matches, 0.25 µs at p50.

## What it says, and what it does not

* **Delivery is what routing changes.** Toolkit and regions deliver within the measure's resolution (under 0.05 ms) whatever
  the page does. The page path waits for the page: from a few milliseconds to some twenty at p50 otherwise, the rest of the block when
  its script holds the process.
* **The 60 Hz frame pipeline dominates** what follows delivery.
* Toolkit frames are submitted sooner than the two overlay paths. That difference is between a panel and an overlay window, not
  between routing modes (page and regions, both overlays, are alike); its cause was **not investigated**.
* The presses of the page path that were not answered within 3 s were **not lost**: they arrived about 3.1 s later, when the
  host evaluated a script in the page, which the page then said was `hidden` (the screen asleep). WebKit holds the events of a
  view nobody sees until something wakes it, and the cases are those of an unattended machine; on a screen that is on this
  may not happen, and it was **not measured** there. The program now asks the page something after 3 s, counts the press as
  *late* if it then arrives and as *lost* only if it does not.
* The system gives no stamp for the reception of an event by the application and none for the display of a frame: the
  injection stands for the first and the GPU's completion for the last (the program prints this under its title). The compositor
  and the drivers are those of the machine named above; the commands are the ones of this page.
* Not measured: real devices, the event queue of the system before a view gets the event, the compositor and the display,
  touch and pen, Windows and Linux (their adapters can use the same scenarios).
