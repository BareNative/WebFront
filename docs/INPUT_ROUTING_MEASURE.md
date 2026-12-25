# Latency of the input routing paths

[Back to native rendering](NATIVE_RENDERING.md) · [presentation measure](PRESENTATION_MEASURE.md)

What the three ways of giving a gesture to the engine cost (#1003), measured on **one macOS machine and one Linux machine, with
injected events and no frame shown on a screen**. These are not the latencies a user feels, and the two tables do not compare the
operating systems: the machines, the engines and the last stage differ.

## On macOS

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

### Results on macOS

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

## On Linux

`webkitgtk_native_rendering input-latency` (`test/web/WebKitGTKInputLatency.hpp`), by hand, never by CTest, under a GNOME Shell of
its own, without a screen:

```bash
test/tools/WithGnomeShell.sh build/test/web/webkitgtk_native_rendering input-latency
```

The press is made **inside the compositor**, by a virtual pointer, and takes the ordinary path to a Wayland client; the compositor
says when it made it, in the clock of the other stamps (`CLOCK_MONOTONIC`). So the time to reach the application is measured here,
which macOS does not allow. The toolkit path is an event controller on the window; the page path is the page's `pointerdown` and
the command `scene.camera` of the example, carried out on the interface thread; the regions path is `routeInputs`. The last stage
is the first frame GTK began to paint once the GPU had finished the image, an upper bound of its start. GTK only estimates its
presentation times on Wayland, so none is given, and **no stamp observes a display**.

AMD Ryzen 9 3900X, AMD Radeon AI PRO R9700 (Mesa 26.2.4, RADV), Linux 7.0.0-48, GNOME Shell 50.1 at 60 Hz, GTK 4.22.4 with its Vulkan
renderer, WebKitGTK 2.52.6, GCC 16.1 in Release, images shared as DMA-BUF, 2026-12-24, load average between 4 and 7 on 24
threads. Milliseconds from the event, p50 / p95 / p99, second of two runs; 100 presses in a cell, 20 with the page blocked:

| path | page | received by the window | delivered to the engine | frame submitted | frame finished by the GPU | painted by GTK | late | lost |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| toolkit | idle | 0.4 / 0.5 / 0.8 | 0.4 / 0.5 / 0.8 | 8.8 / 16.0 / 16.8 | 9.0 / 16.2 / 17.0 | 14.8 / 27.6 / 46.5 | 0 | 0 |
| toolkit | animated | 0.4 / 0.5 / 0.6 | 0.4 / 0.5 / 0.7 | 7.9 / 16.0 / 16.8 | 8.1 / 16.5 / 17.2 | 16.3 / 28.8 / 29.9 | 0 | 0 |
| toolkit | blocked 1 s | 0.4 / 0.7 / 0.8 | 0.4 / 0.7 / 0.8 | 10.5 / 16.3 / 16.8 | 10.7 / 16.7 / 17.1 | 13.6 / 24.5 / 24.5 | 0 | 0 |
| page | idle | 0.4 / 0.5 / 0.6 | 0.9 / 1.1 / 1.5 | 9.1 / 16.7 / 17.7 | 9.3 / 17.1 / 18.0 | 15.8 / 23.8 / 34.2 | 0 | 0 |
| page | animated | 0.4 / 0.5 / 0.5 | 0.8 / 1.2 / 1.5 | 8.1 / 16.7 / 17.5 | 8.3 / 16.8 / 17.7 | 12.9 / 22.0 / 22.4 | 0 | 0 |
| page | blocked 1 s | 0.4 / 0.4 / 0.5 | 790.6 / 791.2 / 791.3 | 802.0 / 807.0 / 807.3 | 802.2 / 807.2 / 807.5 | 808.5 / 813.5 / 813.5 | 0 | 0 |
| regions | idle | 0.4 / 0.5 / 0.6 | 0.4 / 0.6 / 0.9 | 9.5 / 16.4 / 16.8 | 9.7 / 16.7 / 17.0 | 18.0 / 29.5 / 30.7 | 0 | 0 |
| regions | animated | 0.4 / 0.6 / 0.7 | 0.4 / 0.6 / 1.5 | 7.8 / 15.8 / 16.9 | 8.0 / 16.0 / 17.1 | 14.8 / 29.3 / 38.1 | 0 | 0 |
| regions | blocked 1 s | 0.4 / 0.6 / 0.7 | 0.4 / 0.9 / 1.1 | 10.5 / 16.0 / 17.3 | 10.8 / 16.2 / 17.5 | 18.4 / 20.6 / 20.6 | 0 | 0 |

In the first run, delivery differed by at most 0.1 ms at p50 and 0.6 ms at p99, and the submission of the frame by at most 3.4 ms at
p50. *Painted by GTK* varied more, by up to 8 ms at p50: it depends on how the frames of the engine and of GTK fall together, which each start of the window settles again.
The router, on this machine: `publish` 0.97 µs at p50 and 1.18 µs at p99 with 256 regions, 0.29 µs to find that none matches.

## Following a panel during its transition, on Linux

`publishRegions(webFront, {follow: 'animations'})` publishes the regions at each frame while a panel moves, so that the engine
[draws under it](NATIVE_RENDERING.md#drawing-under-the-panels-of-the-page) (#1226). `native_scene_stage transition-cost`
(`test/web/TransitionCost.hpp`), by hand, never by CTest, compares it with the default, which publishes when the transition ends:

```bash
test/tools/WithGnomeShell.sh build/test/web/native_scene_stage transition-cost
```

The panel of the example, one tagged region and one plain one, opens or closes in 300 ms, 24 times in each row, on the Linux machine above, the same
day or the next, with a load average near 13 on 24 threads. The engine draws one frame a second and no glass: what is measured is the page
and its host. Processor time is that of all the threads of a process, per transition; both runs are given:

| path | published | publications in a transition | web process, ms | host, ms |
| --- | --- | --- | --- | --- |
| toolkit | at the end | 2.4, 2.5 | 24.2, 23.2 | 17.3, 16.1 |
| toolkit | each frame | 18.0, 18.1 | 29.7, 26.9 | 18.0, 18.0 |
| page | at the end | 2.5, 2.4 | 18.9, 20.8 | 16.4, 16.1 |
| page | each frame | 18.0, 17.9 | 25.8, 25.4 | 16.8, 19.8 |
| regions | at the end | 2.3, 2.4 | 20.4, 20.1 | 16.1, 17.1 |
| regions | each frame | 17.9, 18.0 | 24.2, 28.7 | 19.2, 17.8 |

* **Following a transition costs 4 to 9 ms of processor in the web process and 0.4 to 4 ms in the host**, for about 16 more publications:
  under half a millisecond for each, across all threads. The transition itself, which the page draws in any case, costs more.
* **The routing changes nothing to it**: the page measures and publishes the same way in the three, and the differences between them
  are those between two runs.
* Measuring the regions of this page once takes 0.11 to 0.15 ms, the style it recalculates included.
* Every publication was heard, 2 or 3 ms after the page sent it (p50, 4 ms at most at p95; WebKit rounds its clock to the millisecond).

Not measured: more panels, a page with many elements, the cost of the glass for the GPU, macOS and Windows.

## What it says, and what it does not

* **Delivery is what routing changes.** On macOS, toolkit and regions deliver within the measure's resolution (under 0.05 ms)
  whatever the page does; on Linux, as soon as the window has the event, 0.4 ms after the compositor made it.
  The page path waits for the page: 7 to 8 ms at p50 on macOS and half a millisecond on Linux when the page is free, the rest of
  the block when its script holds the process.
* **The 60 Hz frame pipeline dominates** what follows delivery.
* On macOS, toolkit frames are submitted sooner than the two overlay paths; on Linux they are not. That difference is between a panel and an overlay window, not
  between routing modes (page and regions, both overlays, are alike); its cause was **not investigated**.
* On macOS, the presses of the page path that were not answered within 3 s were **not lost**: they arrived about 3.1 s later, when the
  host evaluated a script in the page, which the page then said was `hidden` (the screen asleep). WebKit holds the events of a
  view nobody sees until something wakes it, and the cases are those of an unattended machine; on a screen that is on this
  may not happen, and it was **not measured** there. The program now asks the page something after 3 s, counts the press as
  *late* if it then arrives and as *lost* only if it does not.
* macOS gives no stamp for the reception of an event by the application and none for the display of a frame: the
  injection stands for the first and the GPU's completion for the last (the program prints this under its title). The compositor
  and the drivers are those of the machine named above; the commands are the ones of this page.
* Not measured: real devices, a display, touch and pen, and Windows (its adapter can use the same scenarios).
