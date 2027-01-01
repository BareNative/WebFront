# Measuring presentation and input latency

[Back to native rendering](NATIVE_RENDERING.md) · [the example](NATIVE_RENDERING_EXAMPLE.md)

The protocol of the campaigns of #901: compare presentation paths (a native surface beside or under the web interface, an
image stream, a video) at **equal load, resolution and target cadence**, and say what each number is. It needs no SDK:
`webfront/components/graphics/Measure.hpp` computes and exports, the engine and the host provide the stamps.

## Four instants, never mistaken for one another

| Stage | Meaning | Typical source |
| --- | --- | --- |
| `production` | the frame's content is known | the program's monotonic clock |
| `submission` | the frame is handed to the GPU queue | the program's monotonic clock around the call |
| `presentation` | the GPU or the presentation engine says it finished or queued it | GPU timestamps, a swapchain's present timing |
| `display` | the display showed it | the compositor's feedback, or an external capture |

A `measure::Trace` records, for each frame, the stamps that exist, and for each stage the **source** of its stamps
(`cpuClock`, `simulated`, `gpuTimestamp`, `presentFeedback`, `compositorFeedback`, `externalCapture`). `summarize()` gives, for each
stage: the frames recorded, **missed sequences** (frames with no stamp between the first and the last) and **missed
intervals** (longer than 1.5 periods of the target cadence), and the intervals between consecutive frames as
nearest-rank **p50, p95, p99** and maximum. It also gives the **input-to-image latency** (to the display when it was observed, else to the
deepest stage there is, and the summary says which), the CPU and GPU load and the copies of the image per frame.

Three rules hold:

- **A measure that was not made is absent, never zero.** `unavailable` lists each one with its reason, and the JSON carries `null`.
- **A trace of submissions never announces a displayed rate.** `displayedHz` exists only when stamps of a source that observes
  the display (`compositorFeedback`, `externalCapture`) exist; a present feedback tells when a frame was presented, not shown.
- **A virtual display is not a screen.** `DisplayKind` is `physical`, `virtualMachine`, `xvfb` or `unknown`; on anything but a
  physical display the rate is kept but marked *not what a user would see*. Xvfb has no refresh, and a virtual machine's
  compositor paces itself on the host's: use them to check that a path works, not to compare how fast it displays.

## The bench

`WebFrontNativeBench` (built with `-DWEBFRONT_ENABLE_NATIVE_RENDERING=ON`; never run as a measure by CTest) runs the four
modes of the example (`engine-only`, `panel`, `static-hud`, `animated-hud`) with a warm-up, a duration and repetitions that you set:

```bash
cmake --build build --target WebFrontNativeBench
./build/examples/WebFrontNativeBench --mode all --warmup 1 --seconds 10 --repeat 5 --rate 240 --load 8 --output results/
```

| Option | Default | Meaning |
| --- | --- | --- |
| `--mode` | `all` | one of the four modes |
| `--warmup`, `--seconds`, `--repeat` | 0.5, 2, 3 | the warm-up (discarded), the measured duration, the repetitions |
| `--rate`, `--load` | 60, 1 | the target cadence of the engine and the load of the scene, equal in every mode |
| `--gpu-us` | 2000 | the simulated GPU time of the engine that draws nothing |
| `--block-js` | off | the simulated page stops answering for one second in the middle of the run; **only the bench does this** |
| `--display` | `auto` | `physical`, `virtual-machine`, `xvfb` or `auto` (a hypervisor flag, or Xvfb's authority file; `WEBFRONT_DISPLAY_KIND` declares it) |
| `--output` | none | a directory: each run's `<mode>-<n>.csv` (samples), `<mode>-<n>.json` (summary) and `campaign.json` (parameters and every summary) |

The mode changes what the page costs: none, one telemetry message, ten a second, one for every frame. An input (a camera
change) is posted every 100 ms and stamped; the first frame made with the resulting settings answers it.

On the test host (this build) the engine is `SimulatedEngine`: the traces have `cpuClock` for production and submission and
`simulated` for the presentation, **no stamp that observes a display**, and the summary says so. A campaign on hardware runs the
same bench with the real engine of an adapter filling `Trace` with GPU timestamps and the compositor's feedback; the files are
the same, and #902 and #903 compare them as they are.

A real window of the example measures itself with `--report`: on Linux
([cadence on a real screen](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen)), on macOS
([measuring the window](NATIVE_RENDERING_MACOS.md#measuring-the-window)) and on Windows
([measuring the window](NATIVE_RENDERING_WINDOWS.md#measuring-the-window)), whose display times come from a duplication of the desktop.

## Format

`webfront.presentation-summary.v1` (one run) and `webfront.presentation-campaign.v1` (parameters and runs): the bench adds `scriptStalled` to each run (whether the stall of `--block-js` began in the measured window; a run where it did not makes the command fail) and `scriptStallMs` (its start and its end in that window, or `null`: on a busy machine it may end after the window), UTF-8 JSON with
`name`, `clock` (the clock of the stamps, as the trace named it), `targetHz`, `periodMs`, `display`, `displayedHz` (or `null`), `inputToImageMs` and `latencyEnd`, `cpuPercent`, `gpuPercent`,
`copiesPerFrame` (each a number or `null`), `stages` (stage, source, recorded, missedSequences, missedIntervals (`null` without a target cadence or without two consecutive stamps of the stage to compare: it was not measured, which is not zero), `intervalMs`
with p50, p95, p99 and max in milliseconds), `unavailable` and `notes`. The samples are a CSV with one frame a line:
`sequence,production_ns,submission_ns,presentation_ns,display_ns,input_ns`, an empty cell where nothing was recorded. Times are
nanoseconds on the clock named by the trace.

## Tools by system

None is required: they are where the stamps come from.

| System | Presentation and display | GPU and CPU | Latency to the screen |
| --- | --- | --- | --- |
| Linux, Wayland | the `wp_presentation` protocol (feedback with the display's time, sequence and refresh); `WAYLAND_DEBUG=1` to see it | `nvidia-smi dmon`, `intel_gpu_top`, `radeontop`; `perf stat`, `pidstat` | a high-speed camera or a photodiode |
| Linux, X11 | the Present extension's `PresentCompleteNotify`; `VK_GOOGLE_display_timing` or `VK_EXT_present_timing` where the driver has them | as above | as above |
| Windows | DXGI desktop duplication (the time of each composed desktop), DXGI frame statistics (`GetFrameStatistics`), PresentMon, the ETW events of DXGI and DWM | PresentMon, the GPU counters of the driver, Task Manager | a capture card or a photodiode |
| macOS | `MTLDrawable.presentedTime` and `addPresentedHandler`, the Metal System Trace of Instruments | Instruments, `powermetrics` | a high-speed camera |

## Clocks

All the stamps of a trace must be on **one clock**, named in `Trace::clock`. The CPU stamps use the program's monotonic clock
(`CLOCK_MONOTONIC`, `QueryPerformanceCounter`, `mach_absolute_time`). GPU timestamps are in the device's own units and must be
calibrated to it at the start and the end of the run: `vkGetCalibratedTimestampsEXT`, the calibration of Direct3D 12
(`GetClockCalibration`) or of Metal (`sampleTimestamps`). The presentation feedback of a compositor is usually in `CLOCK_MONOTONIC`
(Wayland names its clock; check it). A drift between the calibration at the start and at the end is an error bar, not something to correct silently.
An external capture is on the camera's clock, tied to the program's by an event both see (a flash, a first frame).

## The budget

The interval between two frames is the budget of everything on the path: the engine, the copy if any, the compositor's pass.

| Rate | 60 Hz | 120 Hz | 144 Hz | 165 Hz | 240 Hz |
| --- | --- | --- | --- | --- | --- |
| Budget | 16.67 ms | 8.33 ms | 6.94 ms | 6.06 ms | **4.17 ms** |

A frame whose interval exceeds 1.5 periods is counted as a missed interval; the p99 of the interval, not its mean, says
whether a path holds its rate. A mean of 4.17 ms with a p99 of 12 ms drops frames a user sees.

## What is verified

`test/unit/GraphicsMeasureTests.cpp` checks the percentiles, the missed sequences and intervals, the absent data, the claims of a displayed rate
and the exports on synthetic traces whose values are computed by hand. `NativeBenchCommand` runs one short campaign and checks its files.

A first campaign with a real engine on a physical screen is in the
[Linux adapter's guide](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen): display times from a compositor, one 60 Hz screen, one
GPU. A second one is in the [macOS guide](NATIVE_RENDERING_MACOS.md#measuring-the-window): one 60 Hz screen, with the latency of a
camera change posted to the controls, not of a system input. A third one is in the [Windows guide](NATIVE_RENDERING_WINDOWS.md#campaign-on-a-real-screen): the same, with the
times of the composed desktop. A fourth one ran the four modes at [120 Hz on Windows](NATIVE_RENDERING_WINDOWS.md#campaign-at-120-hz),
the only campaign above 60 Hz: see [the matrix](NATIVE_RENDERING_MATRIX.md).

A toolkit's "presentation time" is not necessarily one: GTK 4.22's on Wayland is an estimate from the frame callback. Name the
source only after checking where the stamp comes from.
