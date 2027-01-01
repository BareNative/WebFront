# Test execution and profiling

Run the complete fixture graph, resetting the projects and profiles on every pass:

```sh
cmake -DBUILD_DIR=build -DCONFIG=Release -DREPEAT=3 -DPARALLEL=4 -P test/cmake/RunTestSuite.cmake
```

`PARALLEL` is a positive CTest worker bound (default 4). Start with four test workers and two compiler workers;
raise them only after measuring peak process-family RSS on the actual machine. Nested embedded builds account for two
CTest processors. On Linux this runner owns one dedicated Xvfb display for the entire invocation. Direct `ctest` commands
still get a private display per browser process. Neither mode opens windows on the user's Linux desktop.

On a virtual Mac, a repeated suite counts the video clients of the kernel before each pass, and does not begin the pass that would
reach about 1000 of them. macOS 26 keeps one `AppleVideoToolboxParavirtualizationUserClient` for each process that asked
VideoToolbox anything, even which formats it decodes, and does not free it when the process ends. WebKit's graphics processes ask. Near
1024 clients, each further process waits 15 seconds for the answer: WebKit then ends its graphics processes one after the other and the
browser tests fail together (#1295). A small program without WebFront shows the same wait, while Metal goes on working. Three series of
complete passes stopped at the thirteenth on their machine. Only another machine starts from zero. The class was absent from the one
physical Mac looked at.

## One process per wf command

Every `WfDriver*`, `Journey*`, `SelfBuild*`, `WebSuite*`, `ReactAdapter*` and publication case runs `webfront-wf` once:
one browser, its exit status, output and report checked by `test/cmake/RunWfDriver.cmake`. A case runs one command, except
the steps of a journey that nothing separates (below). Filter the
familiar names with `ctest --test-dir build -R WfDriverTestFails --output-on-failure`; CTest adds the fixtures the case
requires. Repetition must repeat the complete fixture graph, rather than `ctest --repeat` on individual stateful commands.

Grouping compatible commands in one browser (`WEBFRONT_TEST_SESSIONS`, #544) was retired by #570. A session reserved four
CTest processors for its window, which serialized commands that otherwise run side by side, and it needed a suite file,
a report per case, a reader per report and a regression of its own failure path. On Windows (MSVC Release, WebView2,
12 threads, four workers, warm caches), the 60 driver cases with their fixtures, measured twice in each mode:

| Mode | Cases | Wall time |
| --- | --- | --- |
| Sessions (eight shared windows) | 70 | 99.4 s, 83.4 s |
| One process per command | 60 | 60.8 s, 62.6 s |

The complete suite without the portability tier then takes 159 s for 169 cases on that machine.

The driver's optional `--command-timeout` starts after bootstrap, just before the command runs; `--timeout` bounds the
whole invocation. `WfDriverTimeout` uses a deliberately slow bootstrap and a four-second command limit, requiring the
sleeping command's start marker as well as native watchdog status 71. `WfDriverBlockedPage` blocks the page's script
instead: the driver closes the window with `requestClose()`, which needs nothing from the page, and still reports. The command and its Jasmine runner are displayed
in the native window.

Browser tests and driver cases bind loopback port `0`; `TCPStdnet` atomically binds an OS-assigned port.
`app.port()` and frontend navigation use that actual port, as does the HTTP/WebSocket content policy. Custom network
providers without `acceptor.local_endpoint().port()` retain their previous port forwarding. Each driver workspace,
profile and project has a separate directory. Tests that mutate the same project retain a resource lock and ordered
fixtures. Native lifecycle tests using fixed URLs keep the `webfront_port_9002` lock. CEF driver processes additionally override Chromium's
root/cache profile; its default beside the executable would otherwise forward a second process into the first browser
singleton even with independent HTTP ports. Nested builds retain that lock
and `webfront_build_tree` to protect shared browser DLLs and build outputs on Windows, while unrelated unit tests can run.

Automation uses independent ports and project/temporary directories; browser storage isolation
still depends on the frontend, as documented in [AUTOMATION.md](AUTOMATION.md). Its functional MCP scenario does not
hold `webfront_port_9002`. The watchdog case (MCP; the CLI shares the same native revocation, and
`AutomationCliWatchdog` was retired in #570) replaces only the operation body of its test archive with a marker
followed by a synchronous loop; signed dispatch, the native deadline, shutdown grace and process/endpoint cleanup
stay real. A single three-second startup delay exceeds its two-second operation budget, avoiding repeated long
bootstrap/Jasmine waits.
Mutated test archives use gzip level 1 to reduce fixture-generation CPU cost. The CLI restart checks
endpoint reuse and Unicode bootstrap error delivery together; successful builds remain covered by
the functional owned/shared-window scenario.

### The steps of a journey (#966)

`webfront-wf -- check --then test --then embed AppUI` runs its commands one after the other in the same page, as in a terminal,
and stops at the first that fails, with its status. `JourneyStart`, `JourneyBuild`, `JourneyRestore`, `StoreStarterStart` and
`StoreStarterBuild` use it: 27 cases become 16, and 20 windows 9. This is not the shared session of #544: nothing is reserved,
since these commands already waited for each other, and there is neither a suite file nor a reader of reports. A case whose status
or output is a refusal keeps a process of its own.

Measured on Linux (WebKitGTK, Release, four cores of a Ryzen 9 3900X, four workers, the machine busy with other work), the
`Journey*` and `StoreStarter*` cases without the compiled application, the two layouts run in turn, three times each:

| Layout | CPU time | Wall time |
| --- | --- | --- |
| One process per command | 85.1 s, 92.3 s, 120.6 s | 38.5 s, 43.9 s, 63.7 s |
| Commands in turn | 72.1 s, 69.1 s, 87.9 s | 32.2 s, 30.2 s, 41.8 s |

## Visible windows and retained lifecycle contracts

Browser tests keep their windows visible by default on Windows and macOS. Their rendering is a daily visual check;
`WEBFRONT_TEST_VISIBLE=1` is no longer needed. Reduce repeated openings by reusing a window, rather than hiding it.
Linux's real windows remain on the suite's Xvfb display. Explicit tests of hidden-window behavior still use that option.

On macOS, `WEBFRONT_TEST_DISCREET_WINDOWS=1` keeps the suite out of the way of the person using the machine: the windows are
drawn but transparent, and leave the keyboard, the mouse and the front alone ([WKWebView](WKWEBVIEW.md#window-visibility)).
The local Mac of the maintainer sets it (`.github/macos-runner`); hosted runners do not, so they still run the windows as an
application opens them. `WKWebViewLifecycle-agent-application`, `-load-reveal` and `-present-timeout` ignore it, because the
Dock policy and the window becoming opaque are what they check: each shows a window for a moment. `-window-context` opens a
native menu, which AppKit cannot make transparent, for less than a tenth of a second. The tests that read what the window
shows also open an ordinary one, since the system composites nothing of a transparent window: `MetalPresenter-window`,
`-window-buffer`, `NativeSceneStage-scene`, `-hud` and `-glass`. Each takes the keyboard for at most a few seconds, and may fail if
it is covered meanwhile.

The six developer integration parts (`DeveloperBrowserIntegration`, `-scripts`, `-typescript`, `-jasmine`, `-terminal`,
`-workspace`) are six processes, each with its project, origin and visible window, which CTest runs side by side.
The shared window that hosted them as panes (`DeveloperBrowserSession`, #556) was retired by #570, because its gain was
never shown and it failed more often than the parts it replaced:

| Platform | Six processes, four workers | One shared window |
| --- | --- | --- |
| Windows, MSVC Release, WebView2 | 26.89 s | 28.69 s |
| macOS 27, WKWebView, 8 cores | 10.8 to 11.4 s | 10.8 to 11.4 s |

The parts' total is bound by the JavaScript and Worker work of each page, not by the number of windows. Over the 82
completed runs of `BuildAndTest.yml` before #570, `DeveloperBrowserSession` and its failure regression failed 7 times
on macOS and Linux, and the session needed a report per part, a reader per report, a nested CTest regression and a
native deadline that wrote the reports of the parts it interrupted.

Failed navigation, native close, startup failures, watchdogs and cancellation remain real process tests. The two macOS
executable/dylib registration orders remain separate images and processes. `ConsumerJasmine` modes and `Automation*`
retain their own visible windows; no whole-suite budget of two or three visible openings is claimed. Hidden WKWebView
tests require macOS 14+ and a WindowServer session, and check both native invisibility and
`inactiveSchedulingPolicy == None` (the documented rejection on macOS 13.3, which lacks that preference).
The timed `ConsumerJasmine-capture` sequence reserves four CTest processors, so another test cannot cover its
visible window and throttle WebKit's rendering while it records.

## The WebView2 early-close failure (#564)

`WebView2Lifecycle-native-early-close` posts a native close while the window is being created, twice in one process,
and required the thread's COM apartment to be released after each `show()`. It was the most frequent failure of the
suite: 13 of the 82 completed runs before #570. On a 12-thread Windows 11 machine with runtime 157.0.4341.46:

| Condition | Failures |
| --- | --- |
| Idle machine, 30 runs | 0 |
| 16 busy threads, 40 runs | 29, always at the second `show()` |
| Same load, `repeated-show` (six windows that run to their end), 6 runs | 0 |

In passing and failing runs alike, the environment is created, the controller creation is started, the close arrives
and the creation completes with `E_ABORT` while the window is destroyed. Exactly one COM initialization then remains on
the thread, which five seconds of message pumping do not release. Waiting for the controller, then closing it, before
destroying the window leaves the same initialization behind. The frontend's own `CoInitializeEx` and `CoUninitialize`
are paired by `Apartment`: the remaining one belongs to the runtime. The case therefore keeps what the frontend answers
for (the close is honoured, a second window opens, no bridge connects), the released apartment is required after
windows that ran to their end (`repeated-show`), and a unit scenario checks that `Apartment` leaves a thread as it
found it. After that change the case passes 50 of 50 runs under the same load. The limit is listed in
[PROJECT_STATUS.md](PROJECT_STATUS.md#contracts-and-limitations).

## Inventory and intermittent failures

Tracked lines on `develop` before #570 (13 November 2026), fuzz corpus excluded: `test/unit` 24 771, `test/web` 11 990,
`test/cmake` 5 358, `test/tools` 1 581, `test/driver` 882, `test/fuzz` 500. The largest files are
`test/web/developer-specs.mjs` (1 530), `NativeStorageTests.cpp` (1 320), `WebFrontTests.cpp` (1 203),
`MessagesTests.cpp` (1 072), `DeveloperTests.cpp` (1 021) and `test/web/JasmineTest.cpp` (893).

Failed CTest cases of the 82 completed runs of `BuildAndTest.yml` listed by `FlakeReport.py --limit 100` on that date,
31 of which failed. Cases that failed on every platform of one run are regressions of that branch, not flakes, and are
left out:

| Case | Failures | Where | State after #570 |
| --- | --- | --- | --- |
| `WebView2Lifecycle-native-early-close` | 13 | Windows | Explained above; assertion scoped |
| `DeveloperBrowserSession`, `DeveloperBrowserSessionFailure` | 7 | macOS, Linux | Removed with the shared window |
| `DeveloperBrowserIntegration-workspace` | 5 | Windows 4, macOS 1 | Open |
| `Running out of descriptors does not mark the root as moved` | 4 | `gcc13-arm64` | Open |
| `ConsumerJasmine-capture` | 3 | Windows 2, macOS 1 | Open |
| `DeveloperBrowserIntegration-scripts` | 3 | Linux | Open |
| `A large body is streamed without being held` | 3 | `gcc13-arm64` | Open |
| `AutomationConsumerWindow`, `AutomationMcpWindow` | 3 | Windows 2, Linux 1 | Open |
| `JourneyBuildSession` | 1 | Windows | Removed with the driver sessions |
| Two unit scenarios under ThreadSanitizer (fallback logger, streamed reply) | 2 | `sanitizers (thread)` | Open |
| Step `Analyze CTest timings`, no failed case | 3 jobs | all desktops | Step removed |

Durations and coverage per file are not in this table: the JUnit reports of a run give the durations, and the coverage
capture runs on Linux only.

## Inventory of the cases (#966)

The cases of one pull request that ran everything (it changed the workflow; run 52499026044), by family: how many on Linux,
Windows and macOS, what they prove, and the worker time of each system in seconds. One run, not a median: the same family varies
by a factor of two or more from a run to the next on a hosted runner (the Windows lifecycle cases: 47 s in run 52406777053, 144 s
here). "On a pull request" is what an ordinary pull request into `develop` runs (`docs/TEST_TIERS.md`); a push to `develop` runs
every row on the three systems.

| Family | Cases | What it proves | Linux | Windows | macOS | On a pull request |
| --- | --- | --- | --- | --- | --- | --- |
| Unit shards and fast tier | 4 shards | The library over deterministic doubles; scripts of the repository that answer in seconds | 93 | 70 | 73 | Everywhere |
| `WebFront<Engine>Integration` | 1, 1, 1 | The shared Jasmine suite of the bridge in the native engine | 88 | 33 | 41 | Everywhere |
| `<Engine>Lifecycle-*`, `FrontendLifecycle*`, `FrontendSelection` | 23, 49, 60 | Start, close, dialogs, files, services and failures of the window of a frontend, one process a mode | 45 | 144 | 223 | Everywhere |
| `<Engine>Surface*`, `WebKitGTKNativeRendering*`, `WebKitGTKAdapter*`, direct view, shared images, transport contracts, start-up time | 72, 35, 30 | The native rendering contract of ADR-031 on a real window (surface, overlay, inputs, measures) and what is particular to an engine | 328 | 161 | 187 | Everywhere |
| `SceneWindow*`, `NativeSceneStage*`, `VulkanPresenter*`, `MetalPresenter*` | 22, 17, 18 | The common window of ADR-034 and the presenters, over the adapters | 27 | 30 | 42 | Everywhere |
| `DeveloperBrowserIntegration*` | 7 | The developer journey in a browser, in parts | 362 | 186 | 159 | The first part and the terminal everywhere; the other parts on Linux (`one-system`) |
| `AutomationMcpWindow`, `AutomationMcpWatchdog`, `AutomationStableMcp`, `AutomationConsumerWindow` | 4 | The session of an agent with the application, and its watchdog | 176 | 153 | 118 | The watchdog everywhere; the sessions on Linux (`one-system`) |
| `SelfBuild*` | 12 | The environment builds itself with `wf`, byte for byte | 172 | 64 | 99 | `SelfBuildSite*` and the permissions case on Linux (`one-system`); the rest everywhere |
| `WfDriver*` | 15 | Status, output and time limit of the driver | 120 | 82 | 105 | The cases that end a window everywhere; the others on Linux (`one-system`) |
| `Journey*`, `StoreStarter*` | 18 | A project from `wf create` to its embedded build | 138 | 85 | 161 | Linux (`one-system`) |
| `ConsumerJasmine*` | 18 | The Jasmine runner of a consuming application | 49 | 57 | 90 | The runs an engine carries out everywhere; reports and refusals on Linux (`one-system`) |
| `Embed*`, `AddSubdirectoryNativeConsumer`, `FrontendConsumerConfiguration`, `NativeAutodetectReconfiguration`, `ApplicationPackageConfiguration`, `InstalledPackageLayout`, `WebFrontDistribution`, the packages | 21 | WebFront configured, built or packaged from another project | 220 | 405 | 568 | When the build system changes (`configuration`), or on Linux (`one-system`) |
| `McpExposeRejects*`, `McpValuesRejects*` | 5, 0, 0 | Exposures the compiler must refuse | 106 | 0 | 0 | Linux |
| `McpReferenceHost*`, `CodeSandbox*`, `CodeModeReplay`, `CodeViewProcessLoss`, `McpViewRefusals` | 8, 9, 9 | MCP Apps in the reference host; the sandbox of an agent's script, engine by engine | 59 | 62 | 81 | The reference host on Linux (`one-system`); the sandbox everywhere |
| `HostLoop*`, `ImageStream*`, `MultiInstance*` | 10 | The examples that keep their own loop, stream images, or run twice | 33 | 29 | 48 | Everywhere |
| `WebSuiteInstall`, `TestRegistry`, `DirectSuiteBuild`, `DeveloperSpecs`, `DeveloperFixtures` | 5, 4, 4 | The fixtures of the suites and the specs of the environment | 87 | 46 | 79 | The fixtures everywhere; `DeveloperSpecs` on Linux (`one-system`) |
| Every other case | 52, 30, 33 | Mostly the repository: layout, headers, documentation, versions, pins, freshness of the embedded assets | 88 | 52 | 68 | The `repository` cases on Linux; the others everywhere |

The overlaps found and removed are in the next section. Two remain on purpose: the lifecycle of a window is checked by each
engine's own program and by `FrontendLifecycle`, which proves the contract over a frontend that fails on demand; and an input that
reaches the page is checked by the surface of each engine and by the common window, which is another path to the same adapter.

## Cases removed, merged or moved (#966)

No contract goes without a test: each case that left a pull request names what keeps its contract.

| Case | Contract | What happened | Where the contract stays |
| --- | --- | --- | --- |
| `WfDriverPinned` | The pinned environment runs a command by itself | Removed | `TestRegistry` runs a script in the pinned environment with no registry, on the three systems |
| `WfDriverBadTimeout` | A refused `--timeout` is a usage error | Removed | The unit scenario "A single-command watchdog has a separate budget after bootstrap" (`test/unit/WfDriverTests.cpp`) checks the message; `WfDriverUsage` checks that a usage error ends the program before an engine starts |
| `WfDriverManifestDirectoryUnsafe` | An unsafe `--manifest-dir` is a usage error | Removed | The same unit scenario, and the path rule in `test/unit/DeveloperTests.cpp` |
| `WfDriverIncompatibleProtocol` | An environment of another protocol is refused with status 70 | Removed | `WfDriverIncompatibleApi` passes through the same refusal with the versions the application declares; `test/developer/specs/environment-specs.mjs` checks both messages |
| `WfDriverInstall`, `WfDriverTestFails`, `WfDriverTestStage` | What the driver reports of `wf test`: status, report, stage at its limit | Linux only on a pull request (`one-system`) | The three systems on a push to `develop`; `WfDriverTimeout` and `WfDriverBlockedPage` still end a window everywhere |
| `ConsumerJasmine-pending`, `-broken`, `-report-bounds`, `-async-diagnostics`, `-host-denied`, `-host-unauthorized`, `-host-timeout`, `-host-launch`, `ConsumerJasmineReportShapes` | Reports and refusals of the consumers' Jasmine runner that no engine shapes | Linux only on a pull request (`one-system`) | The three systems on a push to `develop`; `test/unit/JasmineConsumerTests.cpp` and `test/unit/HostTests.cpp` on every system |
| `AutomationMcpWindow`, `AutomationStableMcp`, `AutomationConsumerWindow`, `AutomationSdkWindow` | The session of an agent with the application: tools, refusals, grants, preview, cleanup | Linux only on a pull request (`one-system`), unless it changes the automation, MCP or frontend headers | The three systems on a push to `develop`; `AutomationMcpWatchdog` on every system; the unit tests of `include/webfront/automation/` on every system |

Two unit scenarios of `test/unit/WebFrontTests.cpp` (a failing `open()` stops the server before it propagates; `open()` runs on the
calling thread) are removed: `test/unit/FrontendContractTests.cpp` checks both for the two actions of a frontend, with the state of
the server loop at each step.

The tests keep a short lambda on one line (`AllowShortLambdasOnASingleLine: All` in `test/.clang-format` only): the C++ sources of
`test/` went from 94,972 lines to 88,499 with no other change than their format. The library and the examples keep their style.

The modes of the `*Lifecycle` programs stay one process each. In the jobs of one ordinary pull request (run 52406777053) they
took 47 s for 47 cases on Windows, 96 s for 57 on macOS and 22 s for 21 on Linux: one to two seconds a case, most of it the
window the mode is about. Grouping them could not take back more than a part of that, and one process a mode keeps a start
that fails, a watchdog and a native close apart. The same job spent 155 s in 32 `WebView2Surface` cases and 109 s in five
`Automation*` cases: the worker time is there.
Starting the lifecycle program and leaving it at once takes 0.09 s on a development machine, where a mode takes 1.1 s on
average (56 s for the 49 cases): one process for several modes would save that start and nothing of the window.

Coverage of the Linux job, which runs every case of a pull request (`lcov --list` of the push to `develop`): 91.6 % of 90,859
lines before the cases above were removed or moved (run 52415703812) and 91.7 % of 90,820 after (run 52488090700);
`test/driver/WfDriver.hpp`, whose four cases went to a unit scenario, stays at 82.2 % of 398 lines. No workflow and no CTest
case of the project repeats a failed test: the only retries are those of downloads (`curl`, `apt-get`, Gradle), and no commit
of #966 lengthened a timeout.

The error paths of the driver that need no browser are a unit scenario (`test/unit/WfDriverTests.cpp`). Those of the consumers'
Jasmine runner stay cases: the verdict of a suite that is empty, broken or too long for its report is computed by the script
of the page (`jasmineScriptBody` in `include/webfront/testing/Jasmine.hpp`), so it needs a JavaScript engine, which the project
has only in a browser. Their C++ side is already at the unit level on every system: the configuration and the session in
`test/unit/JasmineConsumerTests.cpp`, the programs a spec may run, their refusals and their limits in `test/unit/HostTests.cpp`.

Two Windows cases waited the delays an application waits. `WebView2Lifecycle-refused-view-for-good` asked again for a view
after 250 ms, then twice as long each time, 7.75 s in all: the delays are checked on the policy itself, and the window now
starts from 10 ms (10.3 s to 3.1 s on a development machine). `WebView2Surface-controller-failure` waited the 15 s a view
gives the runtime to make its controller; its view now gives 3 s (15.1 s to 3.4 s). Neither value changes for an application.

Unstable cases: in the 1,000 runs of `BuildAndTest.yml` from 18 to 29 December 2026, 88 of which failed, no case failed in
more than two runs, and `AutomationMcpWindow`, `AutomationConsumerWindow` and `CodeModeReplay` failed in none. The report of
ThreadSanitizer on `A server is not destroyed before a blocked open() returns` was a release of the exception that libc++abi
counts out of its sight, settled in #1318.

## Persistent HTTP connections (#765)

Ninety 4 KiB responses of one route, fetched one after another by one `curl` 8.18.0 invocation over the loopback, median of
15 runs of the summed transfer times; Release-like (`-O2`) server, Linux, Ryzen 9 3900X, 2026-12-05.

| Transport | Closing after every response | Persistent connections |
| --- | --- | --- |
| HTTP | 25.0 ms, 90 connections | 15.8 ms, 1 connection |
| HTTPS (ECDSA P-256) | 238.8 ms, 90 connections | 28.8 ms, 1 connection |

This isolates the connection cost: it is not a measure of a browser loading the developer environment's page, which opens
several connections in parallel and was not measured.

## Reading the durations

The JUnit report of each pass (`build/test-results-<pass>.xml`) holds the duration of every case, and
`ctest --test-dir build --show-only=json-v1` the dependencies and locks. The tools that ranked and sampled them
(`ProfileTests.py`, `MeasureCommand.py`, `CompareCoverage.py`) and their CI steps were removed by #570: no decision
relied on their reports, and the analysis step itself failed three jobs of the last 82 runs. JUnit rounds suite wall
time to whole seconds, and a sum of case durations is not wall time.

Each desktop job writes a summary (run page, and the log of the step "Summarize timings"): the compiler, the hits of the
compiler cache, the duration of the build and of the test steps, the worker time and the ten slowest cases.
`test/tools/CiTimings.py` writes it from the JUnit reports and reads nothing else from GitHub, so it also runs on a
local build directory: `python3 test/tools/CiTimings.py --build-dir build --junit 'build/test-results-*.xml'` (#966).

`DeveloperBrowserIntegration` and its five sibling parts emit begin/end timestamps for each major phase and every actual command, including
expected failures. `DeveloperSpecs` reports both ends of each spec. The driver reports browser opening/return and shutdown, so process-exit costs remain distinguishable. `LastTest-<pass>.log` keeps the full transcript of each pass; the suite
runner raises the CTest output cap to 2 MiB per case so JUnit retains these details too. WASM compilation/initialization, command preparation, publication, navigation and execution can be
located by the enclosing command and spec; these spans include waits and bridge traffic, not just CPU time.

The esbuild helper used by developer specs initializes its WASM compiler in a Worker, matching
the developer environment and avoiding off-screen frame timer throttling. Its rebuild spec changes
an imported file, checks a syntax error and checks recovery.

## CI, caches, coverage and fuzzers

Windows and macOS start independently of `linux-image`; only Linux waits for its Dockerfile-hashed image. The image
already supplies GCC/WebKitGTK and the fast JSON module. Desktop, CEF and sanitizer
jobs explicitly enable and report sccache. Verified bootstrap and registry archives are cached with keys containing their pin/manifest; configure still checks their integrity. Dependency caches retain their existing keys.
reproducibility outputs are rebuilt rather than restored from a cache.

A dispatched run reads the compiler cache and writes nothing to it (`SCCACHE_GHA_RW_MODE`): GitHub gives each branch its
own entries, no other run reads them, and they evicted those of `develop` from a 10 GB cache (4.2 GB of 9.9 GB on
2026-12-16, #966). A dispatched run of a branch therefore recompiles what `develop` has not compiled, every time.

The coverage step forces `lcov_json_module=JSON::XS`, about eight times faster than the pure-Perl parser. Public header
coverage and the existing exclusions are unchanged. The module selection is part of [lcov's JSON support](https://github.com/linux-test-project/lcov/blob/v2.3.1/lib/lcovutil.pm).

The five fuzzers run with two workers by default, each retaining its 1 GiB RSS limit, its own log, artifact prefix and
writable corpus (including a separate gzip differential corpus). All are awaited and any failure fails the step:

```sh
python3 test/fuzz/RunFuzzers.py build-sanitizers/test/fuzz --jobs 2 --seconds 30
```

`--jobs` is configurable; budget at least 1 GiB per worker plus the runner and sanitizer overhead. CI retains logs and
JUnit reports and prints cache statistics. Qualification dispatches `BuildAndTest.yml` with `repeat_desktop_tests=true`
for `desktop_passes` complete desktop passes (three by default) plus GCC/Clang CEF and sanitizers. First-pass fixtures/profiles are fresh; later passes reset them too but may
benefit from OS/filesystem and compiler caches. They are not measurements of a physically cold OS page cache.

## Investigating intermittent failures

Read the failures of recent workflow runs, including earlier attempts of a run that later passed:

```sh
python3 test/tools/FlakeReport.py --limit 100
python3 test/tools/FlakeReport.py --days 7
```

`--days` keeps the runs of the last N days (GitHub applies the window; up to 1000 runs are listed, and the report warns when that limit, or `--limit`, cut the window short). The report ends with the reruns each job needed before going green (the failed
attempts of runs that finally passed): run it weekly and compare the counts to measure reliability (#628).

This read-only tool requires authenticated `gh`. Correlate the case, platform and revision before treating a failure as
intermittent. Repeat the complete fixture graph with `RunTestSuite.cmake` as above; repeating an individual stateful
command does not reset its inputs. Do not add automatic CI retries.

The developer integration executable, `webfront-wf`, the browser suite driver and the automation consumer log HTTP
requests, response statuses and streaming failures to stderr. The agent does so only in a browser test build.
These logs retain warnings and errors and filter out ordinary bridge traffic to keep resource diagnostics within CTest's output cap; service
tokens and request queries retain the HTTP server's redaction. JSON/MCP stdout stays separate.
The workspace reloading assertion also reports the preview URL, document readiness, displayed root, tab status and
`wf dev` output. A 200 response alone does not prove that a frame executed its script.

The native automation supervisor's unit tests advance a steady-clock time source to check the operation/startup
boundary and the close grace separately. They wait for the supervisor to observe each advance, rather than sleeping
through a 1.1-second deadline. A separate case retains the default real clock. Startup readiness and expiry are checked
under one session lock; time spent sending the browser close request counts toward its grace.

Asynchronous unit-test guards use predicates with early exit: capture tests wait for their published file or collected
result, executor tests wait for attachment/closure, and streamed-reply shutdown waits for a registered deferred send.
A scheduling guard does not change a product deadline. Sleeps that deliberately hold a mock operation, exercise a
process timeout or check that a disarm remains blocked are separate from these readiness waits.

The suite runner is the one way to repeat: manual dispatch with `repeat_desktop_tests=true` runs `desktop_passes`
complete desktop graphs (three by default), resetting the fixtures on each pass and stopping at the first failure.
`-f desktop_passes=20` qualifies a reliability fix; more than three passes raise the job budget from 90 to 300 minutes.
More than ten passes are divided between two macOS machines (jobs `all` and `again`), for the reason given under the first command of this page.
A single case is repeated locally with `ctest -R <name> --repeat until-fail:<n>` when it owns no fixture state.

## Recording a run

Write JUnit reports under the build directory.
CI uploads these as workflow artifacts; keep issue-specific before/after observations in the issue
or pull request. Record the revision, platform, compiler, configuration, worker bounds, case/spec
counts and cache state so another run can be interpreted. Historical local profiles and
[the #388 measurement summary](https://github.com/ambroise-leclerc/WebFront/blob/cce1927ec952cb5d80b7bb130e9eaddbd1744885/docs/TEST_PERFORMANCE.md#measurements)
remain available at cce1927, the last revision containing the
[raw reports](https://github.com/ambroise-leclerc/WebFront/tree/cce1927ec952cb5d80b7bb130e9eaddbd1744885/docs/test-performance).

Consumer and embedded tests compile real C++ consumers of public headers. Frontend configuration
checks need independent CMake scopes. Read slow cases with their phase transcripts and these
compilation constraints before changing their coverage.

GCC parallel coverage relies on libgcov's filesystem locking; filesystems without locking require
isolated profiles and merging. macOS failures retain WebKit system/crash diagnostics and phase logs.

Build-time measurements (compiler cache scenarios, grouping, precompiled headers, `/analyze`) and the decisions taken are in
[BUILD_TIME_STUDY.md](BUILD_TIME_STUDY.md).
