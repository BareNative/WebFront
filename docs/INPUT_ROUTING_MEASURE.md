# Latency of the input routing paths

[Back to native rendering](NATIVE_RENDERING.md) · [presentation measure](PRESENTATION_MEASURE.md)

What the three ways of giving a gesture to the engine cost (#1003, #1265), measured on **one machine of each of macOS, Linux and
Windows, with injected events**; only the Windows campaign sees the frame on a desktop. These are not the latencies a user feels,
and the tables do not compare the operating systems: the machines, the engines and the last stage differ.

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

## On Windows

`webview2_surface input-latency` (`test/web/WebView2InputLatency.hpp`), by hand, never by CTest, on an unlocked session that
nobody touches meanwhile: it moves the pointer, and stops if another window comes under it.

```powershell
build\test\web\webview2_surface.exe input-latency
```

The press is **injected** by `SendInput`, not made by a device; it takes the ordinary path of the system to whatever lies under
the pointer. The toolkit path is the window procedure of the scene window (`Layout::panel`); the page path is the page's
`pointerdown`, then `webFront.cppFunction` (`Layout::overlay`, `page` routing); the regions path is `routeInputs` (`regions`
routing). The stamps, all of `std::chrono::steady_clock`, from the injection:

- **received by the system**: a low-level mouse hook, on a thread of its own, saw the event. Windows dates it only to the
  millisecond of its tick count, so the stamp is taken in the hook;
- **received by the window**: the interface thread took the message from its queue;
- **delivered**: the engine's side changed the settings of the scene;
- **submitted** and **finished**: the first frame made with them, by the Vulkan engine of the example at 60 Hz, then its
  completion by the GPU, seen by the CPU;
- **shown**: the first update of the desktop that holds that frame, read by desktop duplication with the marker of the frame
  (the [measured modes](NATIVE_RENDERING_WINDOWS.md#measuring-the-window) use the same). It is the composition of the desktop,
  **not the light of the panel**: Windows gives no stamp of that.

Intel Iris Plus 655 (Core i5-8279U, 16 GB, driver 31.0.101.2146, Vulkan 1.3.215), Windows 11 build 26200.10253, the desktop
composed by DWM on one screen of 1920 x 1080 at 120 Hz turned upright, scale 1, WebView2 runtime 159.0.4402.78, MSVC
14.52.37025 in Release, balanced power plan, 2026-12-27, the machine left alone (its load was not recorded). Milliseconds from
the injection, p50 / p95 / p99, second of two runs; 100 presses in a cell, 20 with the page blocked, after 10 discarded:

| path | page | received by the system | received by the window | delivered to the engine | frame submitted | frame finished by the GPU | shown on the desktop | late | lost |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| toolkit | idle | 0.1 / 0.4 / 1.0 | 0.8 / 1.5 / 2.1 | 0.8 / 1.5 / 2.1 | 9.0 / 17.0 / 17.6 | 11.5 / 19.5 / 20.2 | 19.5 / 27.8 / 28.3 | 0 | 0 |
| toolkit | animated | 0.1 / 0.7 / 0.9 | 0.9 / 1.7 / 1.9 | 0.9 / 1.7 / 1.9 | 8.0 / 16.0 / 18.0 | 11.1 / 19.7 / 22.2 | 19.5 / 28.2 / 29.7 | 0 | 0 |
| toolkit | blocked 1 s | 0.2 / 0.3 / 10.0 | 0.8 / 1.2 / 10.7 | 0.8 / 1.2 / 10.7 | 5.9 / 17.0 / 18.0 | 8.2 / 19.3 / 20.1 | 16.2 / 26.9 / 27.0 | 0 | 0 |
| page | idle | 6.2 / 9.9 / 10.5 | 6.8 / 10.5 / 11.1 | 12.5 / 16.6 / 18.1 | 21.3 / 29.1 / 29.5 | 24.3 / 32.4 / 32.8 | 27.2 / 34.6 / 36.4 | 0 | 0 |
| page | animated | 7.1 / 10.2 / 10.6 | 7.4 / 10.5 / 11.0 | 12.3 / 16.8 / 18.6 | 22.7 / 29.0 / 29.5 | 25.8 / 32.1 / 32.6 | 27.8 / 34.0 / 35.0 | 0 | 0 |
| page | blocked 1 s | 5.7 / 9.3 / 9.7 | 6.4 / 9.9 / 10.4 | 790.1 / 790.9 / 791.6 | 801.0 / 806.0 / 806.4 | 804.3 / 809.3 / 809.8 | 806.9 / 818.7 / 819.2 | 0 | 0 |
| regions | idle | 0.1 / 0.6 / 3.4 | 0.8 / 1.5 / 5.2 | 0.9 / 1.6 / 5.3 | 9.0 / 16.9 / 18.0 | 12.1 / 20.1 / 21.2 | 14.6 / 28.0 / 30.5 | 0 | 0 |
| regions | animated | 0.1 / 0.6 / 0.8 | 0.7 / 1.4 / 1.6 | 0.8 / 1.5 / 1.7 | 10.0 / 16.0 / 17.0 | 12.9 / 19.0 / 19.9 | 14.8 / 21.8 / 22.1 | 0 | 0 |
| regions | blocked 1 s | 0.2 / 4.5 / 9.4 | 0.7 / 5.0 / 10.1 | 0.8 / 5.0 / 10.2 | 12.9 / 15.9 / 15.9 | 15.8 / 18.8 / 19.0 | 18.3 / 27.9 / 28.5 | 0 | 0 |

Every press counted was dated on the desktop. In the first run, delivery differed by at most 1.2 ms at p50, the submission of
the frame by at most 5.2 ms and the desktop by at most 5.9 ms: the last two depend on how the frames of the engine fall with
the presses and with the composition. The router, on this machine: `publish` 2.4 µs at p50 and 5.6 µs at p99 with 256 regions,
0.5 µs to find that none matches.

Two things these figures show and the campaign does not explain. The page path is seen by the system's hook 4 to 7 ms after the
injection at p50, against 0.1 to 0.2 ms for the two others, and delivery follows about 6 ms later with a free page. And a p99
of delivery reaches 5 to 11 ms in some toolkit and regions cells, already at the hook.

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
  whatever the page does; on Linux, as soon as the window has the event, 0.4 ms after the compositor made it; on Windows, under
  1 ms after the injection at p50.
  The page path waits for the page: 7 to 8 ms at p50 on macOS, half a millisecond on Linux and 12 to 14 ms on Windows when the page is free, the rest of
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
* Not measured: real devices, the light of a panel, touch and pen.
