# Pull-request CI time (#435)

Pull-request runs of `BuildAndTest.yml` took about 6 minutes, or 20 when the pull request touched a header that every heavy
unit includes (`WebFront.hpp`: #400, #401, #428). The cause is compile time: about 26 translation units instantiate a full
application and cost 28 to 113 s each on MSVC, and a changed header misses the compiler cache for all of them.

This page keeps what was measured and what was decided. The measurements come from GitHub-hosted runners, with a throwaway
workflow (in the history of pull request #436) that timed clean builds of the `tests` target with an empty compiler cache
(`cold`), a complete one (`warm`) and a complete one but for the files a pull request changes (`header`, `heavy-test`,
`light-test`). Hosted Windows runners vary by up to 1.5x between identical jobs, so Windows figures are the median of three
runs; Linux runs are steadier.

## Decisions

| Change | Effect |
|---|---|
| `--parallel 4` on the desktop builds | Linux `tests` 280 -> 170 s cold, `all` 520 -> 255-375 s; Windows `tests` 820 -> 640 s, `all` 1240 -> 1080 s. Each compiler stayed under 1 GB then; the groups of tests below need more. |
| The heavy unit tests (the `_heavy` list of `test/unit/CMakeLists.txt`, 24 since #966) compile four to a file (`WEBFRONT_TEST_UNITY_BATCH=4`, the default) | Windows cold 640 -> 355 s, `WebFront.hpp` changed 298 -> 111 s; Linux 202 -> 143 s and 88 -> 45 s. Less memory. |
| With GCC and Ninja, `tests` compiles one unit at a time per 5000 MB of the machine's memory (`webfront_unit_groups`, 3 on a hosted runner) | A group needs 2.8 to 5.4 GB at `-O0` with the coverage (GCC 16.1): four at once passed the 16 GB of a hosted runner, which stopped with status 137 when its compiler cache was empty (#1115). |
| MSVC `/analyze` and the examples only in the master and weekly tier | `/analyze` is about 22 % of a Windows build (640 -> 497 s cold); the examples about 190 s of compiler time. |
| On a pull request into `develop`, `/analyze` only for Windows code, never for documents (`.github/scripts/msvc-analysis.cmake`, #1273) | Three documents, one of them named for Windows, had cost a cold build: 34 min 24 s instead of about 1 min. |
| That analysis has its own job, on the units concerned alone (`.github/scripts/msvc-analysis-units.cmake`, #1273, #966) | The build keeps the compiler cache of `develop`, and the tests do not wait for the analysis; see below. |
| The reproducibility builds only when a pull request changes their inputs | About 45 s of worker time per job (`SelfBuildRepeat`, `SelfBuildRefresh`). |
| `JourneyEmbeddedBuild` and `LifeEmbeddedBuild` do not hold `webfront_port_9002` | They only compile; the lock had serialised 175 s (Linux) and 203 s (Windows) of tests. |
| `RunWithDeadline.sh` returns when its command does | Six Linux `ConsumerJasmine-*` cases waited 30 s each for nothing. |
| `DeveloperBrowserIntegration` in five parts | The dependency chain 186 -> 130 s on Linux; see below. |

On a pull request that touches a core header (this one, after merging `develop`), the build step went from 328 to 85 s on Linux
and from 876 to 213 s on Windows, and the Windows job from about 20 to 7.7 minutes.

## Measured and not adopted

- **Precompiled headers.** sccache cannot cache an MSVC compilation that uses one, so a complete cache still recompiles every
  unit (warm 32 -> 231 s on Windows) and the build needs 1.7 GB. On GCC it was slower than no precompiled header.
- **Grouping every test file** does not compile: the light units share helper names. Only the heavy units are grouped, and the
  helpers they share were renamed. Groups of 4 beat groups of 6 and 12 in every scenario on both systems: a change to one
  heavy test recompiles at most three others, and four groups still spread over four jobs.
- **Sharing instantiations between executables** (`extern template`). `life_journey` and `life_embedded` compile the same file
  against different generated headers, and the developer application is instantiated with a different frontend or filesystem
  in each executable. Identical function instantiations that occur in more than one unit of `tests` account for at most 9 %
  of its compile time (Clang `-ftime-trace`, an upper bound).
- **Merging the small executables** (`jasmine_consumer`, `frontend_lifecycle`, `webview2_*`, 66 to 69 s each on MSVC): each
  instantiates its own frontend type, and separate processes are part of what several cases prove.

Where one compile goes (the floor of a heavy unit): `HelloWorld.cpp` costs 11 s with GCC (Debug, coverage: 21 % parsing,
23 % instantiation, 49 % optimisation and code generation), 22 s with Clang, 61 s with MSVC, where `WebFront.hpp` alone takes 8 s
to parse and the front end runs a second time for `/analyze`.

## What one application unit pays (#766)

Measured on one Linux x86_64 machine, GCC 16.1, `-O3 -DNDEBUG`, no compiler cache, single runs unless said. Compare the
figures with each other, not with the runner figures above.

| What is compiled | Time | Peak memory |
| --- | --- | --- |
| `HelloWorld.cpp` | 33 s | 1.4 GB |
| `HelloWorld.cpp`, `-fsyntax-only` (front end) | 10.5 s | 1.0 GB |
| `HelloWorld.cpp`, `-O0` | 19.8 s | |
| `HelloWorld.cpp`, `WEBFRONT_DISTRIBUTION=1` (no inspectors) | 33 s | 1.4 GB |
| A second unit that only calls `ui.jsFunction` on a `WebFront::UI` | 15.7 s (`-O0`: 11.7 s) | 1.1 GB |

GCC's `-ftime-report` for `HelloWorld.cpp`: 14 % parsing, 17 % deferred processing, 69 % optimisation and code generation.

Front end alone (`-fsyntax-only`) of one include:

| Header | Time |
| --- | --- |
| `webfront/WebFront.hpp` | 7.1 s |
| `webfront/weblink/WebLink.hpp`, `webfront/JsFunction.hpp` | 5.1 s |
| `webfront/Introspection.hpp` | 4.9 s |
| `webfront/http/HTTPServer.hpp`, `webfront/frontend/Frontend.hpp` | 4.3 s |
| `webfront/dom/Document.hpp` | 3.6 s |
| `exec/task.hpp` (stdexec) | 2.5 s |
| `stdexec/execution.hpp` | 2.1 s |
| `<iostream>`, `<regex>`, `<future>` | under 0.9 s each |

The rows overlap: they cannot be added.

- **`<regex>`** was included by `HTTPServer.hpp` and used nowhere. The include is removed; the effect on `HelloWorld.cpp`
  is within the noise (32.9 s and 33.5 s).
- **The development components** (inspectors, introspection) do not change the cost measurably in a minimal application.
- **A lighter header** is delivered: `webfront/Bridge.hpp`, below.
- **`import webfront;`** (a module whose global module fragment includes `WebFront.hpp`) is not adopted. Tried again with
  the light header: GCC 16.1 still ends with an internal compiler error (`stdexec/__detail/__query.hpp`), and Clang 22
  precompiles a module whose import then fails to compile in stdexec (`no matching function for call` from
  `__detail/__storage.hpp`). MSVC 19.52 fails the same way (section MSVC below).

## The light header (#766, ADR-029)

A unit that only registers C++ functions or calls JavaScript includes `webfront/Bridge.hpp` and takes a
`webfront::BridgeFunctions` or a `webfront::BridgeUI`; the unit that includes `WebFront.hpp` makes them with
`webfront::bridgeFunctions(app)` and `webfront::bridgeUI(ui)`.

Same machine, GCC 16.1, medians of three runs, no compiler cache, while the machine had some other load (average 4 to 12
on 24 threads).

| What is compiled | `-O3 -DNDEBUG` | `-O0` | Peak memory (`-O3`) |
| --- | --- | --- | --- |
| A second unit that calls `ui.jsFunction`, with `WebFront.hpp` | 17.8 s | 11.8 s | 1.1 GB |
| The same with `Bridge.hpp` | 2.3 s | 1.9 s | 0.33 GB |
| `test/unit/BridgeLightPage.cpp`: eight functions, two JavaScript calls | 5.4 s | 3.2 s | 0.42 GB |
| `Bridge.hpp` alone, `-fsyntax-only` | 1.8 s | | 0.29 GB |
| `HelloWorld.cpp` before the change | 35.6 s | | 1.4 GB |
| `HelloWorld.cpp` after the change | 32.8 s | | 1.4 GB |

- The target of a secondary application unit under 5 s with GCC is met for a unit that calls JavaScript. A unit pays for
  each signature it instantiates: eight registrations are at 5.4 s with optimisation.
- **`HelloWorld.cpp` does not get cheaper**: the difference above is within the noise. It instantiates the application,
  which `Bridge.hpp` does not touch. The target of 30 % less on `HelloWorld.cpp` is **not met**. The MSVC figures are in
  the section below.
- Clang 22 `-ftime-trace` on `HelloWorld.cpp` (38 s): 17.5 s front end and 20.4 s back end. The largest instantiations,
  which overlap, are `webfront::BasicWF` (12.5 s) and `webfront::http::Server` (8.5 s), then the senders of stdexec.
  Reducing it means instantiating less of the server and the application, or compiling them once, which a header-only
  core does not do (ADR-001).
- `<regex>` is no longer included anywhere under `include/`: nothing is left to rewrite by hand.

## A lower optimization level for the application unit (#1228)

`webfront_application_unit(<target> <source>...)` (`cmake/ApplicationUnit.cmake`) compiles the unit that instantiates the application at `-O1`
in Release and RelWithDebInfo, and nothing else of the target. It is a choice of the application: WebFront applies it to nothing by itself.

What it saves on `HelloWorld.cpp`, GCC 16.1 on a Ryzen 9 3900X, processor time, median of three:

| | `-O3` | `-O2` | `-O1` | `-Og` | `-O0` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Compile time | 35.5 s | 32.0 s | **24.1 s** (−32 %) | 19.8 s | 19.6 s |
| Peak memory | 1.65 GB | 1.60 GB | 1.50 GB | 1.46 GB | 1.46 GB |

The same program in a project that calls the function: 35.4 to 36.3 s before, 24.0 to 25.1 s after.

What it costs, with the whole unit at each level (`application_unit_benchmark_<level>`, built by hand: `test/web/ApplicationUnitBenchmark.cpp`,
a page in WebKitGTK): median over six runs, the levels interleaved, on that machine under a load of about 30 on 24 threads. Wall time, then processor time of the
application, for one operation:

| Operation | `-O3` | `-O2` | `-O1` | `-Og` |
| --- | ---: | ---: | ---: | ---: |
| JavaScript calls C++, 64 characters | 137 / 27.5 µs | 130 / 25.1 | 132 / 27.8 | 144 / 34.3 |
| C++ calls the page and waits | 134 / 28.1 µs | 128 / 25.5 | 131 / 29.7 | 144 / 34.9 |
| Echo of 1,000 names | 3620 / 686 µs | 3455 / 670 | 3420 / 655 | 3725 / 868 |
| Echo of 1 MiB of numbers | 9463 / 3379 µs | 9413 / 3267 | 9963 / 3993 | 10225 / 4435 |
| A page of 3 KiB over HTTP | 414 / 250 µs | 398 / 256 | 419 / 266 | 433 / 286 |
| A file of 1 MiB over HTTP | 4338 / 1312 µs | 4350 / 1283 | 4225 / 1262 | 4750 / 1365 |

- **`-O1` is within the noise**, but for a mebibyte of numbers in one call: 18 % more processor time in the application, 5 % more wall time. An
  application whose interface moves such arrays all the time leaves its unit alone.
- **`-Og` is not offered.** It takes 9 to 31 % more processor time everywhere, for four more seconds saved.
- **What the unit contains goes down with it.** A computation written there runs at `-O1`: put it in a source of its own. A function that is
  `inline` or a template and that another unit also instantiates has one copy in the program, which the linker takes from either unit.
- **Clang gains less.** Clang 22 on a hosted runner (median of three): 28.0 s at `-O3`, 25.0 s at `-O1` (−11 %), 16.7 s at `-O0`. None of the
  operations above is measurably slower at `-O1` there, the mebibyte of numbers included.
- **MSVC: no effect, on purpose.** `/O1` saves 13 % there, in both runs made on hosted runners (MSVC 14.52, median of three compiles: 47.2 s at `/O2`,
  41.1 at `/O1`, 30.4 at `/Od`; then 29.4, 25.7 and 18.4), and `cl` warns of each option it overrides (D9025). At run time `/O1` showed no
  loss in a page of WebView2; `/Od` takes four times the processor time to echo 1,000 names. `/Od` is what the pull requests of WebFront use on Windows, for
  [its own tests only](#windows-pull-requests-without-optimization-978).
- Not measured: the presentation of an image, which the application's engine does in its own units, and a build with a precompiled header.

## MSVC (#766)

One Windows 11 machine (Intel Core i7-8700, 12 threads, 16 GB), MSVC 19.52, `-std:c++latest /EHsc /MT`, a direct `cl /c` of
each unit with the include paths of the CMake build, no compiler cache, three runs each, with the machine's usual background
load. The peak is the largest working set of the compiler's processes, sampled every 200 ms (one run each). Compare these figures with each other, not with the GCC ones or the runner figures above.

| What is compiled | `/O2 /DNDEBUG` | `/Od` | Peak memory |
| --- | --- | --- | --- |
| `HelloWorld.cpp` | 29.5 to 29.9 s | | 0.90 GB |
| `HelloWorld.cpp`, `/Zs` (front end only) | 16.7 to 16.9 s | | 0.87 GB |
| A second unit that only calls `ui.jsFunction`, with `WebFront.hpp` | 18.7 to 19.2 s | 15.4 to 15.7 s | 0.77 GB |
| `test/unit/BridgeLightPage.cpp` (eight functions, two JavaScript calls), with `Bridge.hpp` | 4.2 to 4.3 s | 3.3 to 4.2 s | 0.25 GB |

- The unit with the light header, which does more than the heavy one, takes about a quarter of the time with optimisation
  (GCC: 5.4 s against 17.8 s, a third) and a third of the memory (0.25 GB against 0.77 GB; GCC: 0.42 GB against 1.1 GB). The front end is 57 % of `HelloWorld.cpp` on MSVC.
- **`import webfront;`** is not adopted with MSVC either: a module interface unit whose global module fragment includes
  `WebFront.hpp` compiles in 14 s, and a unit that imports it and calls `ui.jsFunction` stops with
  `C1116: unrecoverable error importing module 'webfront'` (specialization of `stdexec::connect_result_t` for `starts_on_t`
  over `TaskScope::Joined`), the same class of failure as with Clang 22: the sender machinery of stdexec.

### Where `HelloWorld.cpp` goes, and why 30 % is not reached

Measured on 2026-12-06 on the same machine, with the sources of the window, accessibility and hot-replacement work of #763,
#764 and #768 (whose headers `HelloWorld.cpp` includes): MSVC 19.52 29.8 s (`/Zs` 16.2 s), as before. `clang-cl` 23 with
`-ftime-trace` takes 27.3 s:

| Part of the compile | Time |
| --- | --- |
| Front end | 17.0 s |
| of which reading and parsing the headers (`Source`) | 11.8 s |
| of which checking constraints (concepts, mostly stdexec's) | 5.2 s |
| of which instantiating functions | 7.6 s |
| Back end (optimisation and code generation of 2 789 functions) | 10.3 s |

Grouped by what they instantiate or generate (events of 100 µs or more, self time): stdexec 2.7 s, the HTTP server 1.0 s,
the inspectors' registries and watches 1.1 s, the developer store 0.2 s, the bridge 0.4 s, the DOM 0.1 s; the back end
spreads over its 2 789 functions, none above 0.1 s.

No part reaches the 9 s a 30 % cut needs, and the largest ones are what the unit is for: parsing the headers of the
standard library and of stdexec, checking the concepts of stdexec, and the server with its senders. Leaving out the
inspectors and the developer machinery (an opt-out macro) would save about 1.5 s, 5 %, and change what the application's
`WebFront.hpp` provides. **The target of 30 % on `HelloWorld.cpp` is therefore not met**, and is not reachable without one of:
replacing the stdexec senders of the server and of the bridge by plain coroutines (a rewrite of ADR-006's execution model),
or compiling the application once in a library (excluded by ADR-001). What #766 delivered is the light header of ADR-029: a
secondary unit at 2.3 s with GCC and 4.2 s with MSVC, under the 5 s of the issue.

## One application type instead of two (#1359)

A program that opens a window when it can, and serves a browser otherwise, used to instantiate `EmbeddedWebFront` and
`WebFront`, with its functions registered on both. With `WebFrontConfig::deferFrontend` it instantiates the first only
([frontends](FRONTENDS.md#one-application-type-with-or-without-its-window)). Measured on 2026-12-31 on another Windows 11
machine (Intel Core i5-8279U, 4 cores, 16 GB): MSVC 19.52, `-std:c++23 /O2 /MD`, a direct `cl /c` of the single unit of the
program with the WebView2 frontend, no compiler cache, the two forms compiled in turn (four times with 10 functions, three with
50). The functions take and return numbers, strings and numeric vectors, and some call JavaScript.

| Functions registered | Two types | One type | Peak memory | Object |
| --- | --- | --- | --- | --- |
| 10 | 69.8 to 71.0 s | 65.6 to 66.4 s | 1103 then 1067 MiB | 39.3 then 33.0 MiB |
| 50 | 83.3 to 85.0 s | 69.6 to 74.2 s | 1268 then 1170 MiB | 67.6 then 47.0 MiB |

The headers and the server, which the two types share, are most of the time, so the second type is cheap by itself: what it
costs is each function compiled again, and the gain grows with their number (about 5 s with 10, 9 to 15 s with 50). A unit that
registers its functions through `webfront/Bridge.hpp` does not pay it in either form.

## What the HTTPS browser test compiles (#977)

`webtest_tls` compiled the sources of `webtest` a second time, with `tls::Server` as the network: the application type
changes, so no object file was shared. It is now `test/web/TlsBrowserTest.cpp`, one unit with the few callbacks of the
specs that depend on the transport. Linux, g++ 15, Release with CEF, two compiles at a time, one run: the units of
`webtest` that the program repeated take 337 s of compiler time in all, `TlsBrowserTest.cpp` takes 85 s.

`WebFrontCEFHTTPSIntegration` runs `specs/tls-specs.mjs` (10 specs): `https:` and `wss:`, the origin checks of the bridge,
messages over a TLS record and over 64 KiB in both directions, a WebSocket closed by the page, calls from C++ including from another thread, a streamed
reply, and a read bound by a `Secure` cookie.

No longer run over HTTPS: the rest of `webfront-specs.mjs` (bridge types and their refusals, DOM islands, forms,
inspectors and watches, MCP view, media ranges, spaces, reconnection, a failing route). `WebFrontBrowserIntegration` runs
all of it over HTTP, so their contracts stay tested; what no test runs any more is their combination with TLS, in
particular a hosted MCP view opened from an `https:` origin.

## Windows: what each unit of a pull request costs (#974)

Measured on 2026-12-16 by `.github/workflows/MeasureBuildCost.yml` (run by hand: `gh workflow run MeasureBuildCost.yml`),
which runs `.github/measure/measure.ps1`: `windows-2025` with 4 vCPU, image 20261207.335.1 (one run on 20261213.340.1),
MSVC 14.52.37025, the options of the Windows job of a pull request (Release, no examples, no `/analyze`, WebView2, native
rendering), `cmake --build build --parallel 4` from an empty tree. It reads and writes no shared compiler cache. These are
times of the whole build of one configuration; they do not compare with the single units of #766 or the local runs of #435.

Three builds without grouping (`WEBFRONT_TEST_UNITY_BATCH=0`, no compiler cache) took 2435, 2460 and 3133 s: **2460 s**
(41 min) in the median, 9671 s of compiler time over 159 units. Three builds as a pull request does them (groups of 4, a
local sccache that starts empty) took 1804, 2631 and 2703 s, median **2631 s**; a warm cache brings it to 13 s, and a line
added to `WebFront.hpp` costs 2072 s. The two variants ran on machines of different speed and only one pays for a cache, so
their wall times do not compare. Within one build they do: the 24 heavy files of `tests` cost 0.46 times the rest of the
build when compiled apart (3051 s for 6444 s) and 0.28 times when grouped (1573 s for 5441 s).

The program `tests` takes 61 % of the compiler time without grouping and `webtest` 10 %; every other program is a single
unit of 2.7 % or less. The first 25 units make 45 %. Medians of the three builds without grouping, four compiles at a time:

| Unit | Program | Seconds | Share |
|---|---|---:|---:|
| `WebFrontTests.cpp` | `tests` | 277 | 2.9 % |
| `FrontendLifecycle.cpp` | `frontend_lifecycle` | 257 | 2.7 % |
| `ViewAssociationTests.cpp` | `tests` | 236 | 2.4 % |
| `DeveloperTests.cpp` | `tests` | 235 | 2.4 % |
| `AutomationHost.cpp` | `automation_host` | 221 | 2.3 % |
| `FrontendContractTests.cpp` | `tests` | 206 | 2.1 % |
| `McpApplicationTests.cpp` | `tests` | 202 | 2.1 % |
| `AutomationStateTests.cpp` | `tests` | 196 | 2.0 % |
| `JasmineTest.cpp` | `webtest` | 192 | 2.0 % |
| `JasmineLists.cpp` | `webtest` | 184 | 1.9 % |
| `McpCallTests.cpp` | `tests` | 170 | 1.8 % |
| `SpaceTests.cpp` | `tests` | 169 | 1.8 % |
| `DeferredCallTests.cpp` | `tests` | 164 | 1.7 % |

With groups of 4, the largest units of the build are the six groups: 511, 490, 349, 326, 310 and 168 s (medians).

Where the time goes, for the heaviest units recompiled alone (`/Bt+`, `/d1reportTime`, first build): the code generator
(`c2`) takes the larger part, 27 to 65 s against 22 to 36 s for the front end (`c1xx`); `FrontendLifecycle.cpp` is the
exception (53 s of front end for 50 s). In the front end, reading the headers is about 10 s whatever the unit, and the
rest is class and function definitions, template instantiations included.

To treat first: the grouped heavy files of `tests`, which bound the build, then `frontend_lifecycle`, `automation_host` and
the units of `webtest`. Parsing is a minority of the time (about 10 s of a unit that takes a minute or more alone): what costs is what the
units instantiate and generate.

## Which test units could use the light header (#975)

None of the unit tests. Of the files of `test/unit` that include `WebFront.hpp`, all instantiate the application, use
`BasicUI`, which that header defines (`JsFunctionSenderTests`), or have the header as their subject (`CEFMacrosTests`,
`VideoEncoderTest`). `BridgeLightPage` already uses `Bridge.hpp`.

In `webtest`, the callbacks that only exchange values (the echoes of lists, containers and bitsets) were moved to a unit of
their own on `Bridge.hpp`, and not adopted. MSVC 14.52.37025 on an i7-8700, four compiles at a time, one clean build of each: the
seven units of `webtest` took 428 s of compiler time before, the eight after took 433 s. The new unit costs 18 s, and every
unit that keeps `WebFront.hpp` and the application costs 45 s or more whatever it defines: moving callbacks out of such a
unit saves nothing unless the unit itself disappears.

## Merging test programs that instantiate the same application (#976)

Adopted for one pair: `code_sandbox` and `code_mode_replay` are now `code_engine_tests`, compiled as one unit
(`UNITY_BUILD`), with one command and one process per CTest case (`CodeSandbox`, `CodeModeReplay`). MSVC 14.52.37025 on
an i7-8700, one compile at a time, two runs: apart they took 40 to 42 s each, together they take 42 s. A change to either
file costs what it cost before. Two translation units in one program would have saved a link only.

The other programs, with what they instantiate and their compiler time on the hosted runner (medians of #974):

| Program | Application | Seconds |
|---|---|---:|
| `frontend_lifecycle` | test frontends of its own, three application types | 257 |
| `automation_host` | developer application, driver frontend | 221 |
| `webview2_surface` | native rendering host | 148 |
| `developer_integration` | developer application, test frontend, fixture filesystem | 143 |
| `mcp_code_example` | the example, built so that it does not drift | 141 |
| `jasmine_consumer` | `BasicWF`, driver frontend, `DefaultFS` | 140 |
| `webfront-wf` | the driver's application | 140 |
| `mcp_measure_recipe` | `webfront::WebFront` | 134 |
| `webview2_transport_contracts` | WebView2 transport | 134 |
| `mcp_measure_example` | the example | 132 |
| `host_loop_video`, `reference_host`, `image_stream_example`, `tls_interop`, `webview2_lifecycle` | one each | 101 to 122 |
| `mcp_view_test`, `mcp_declarations`, `multi_instance` | `webfront::WebFront` | 82 to 116 |
| `inspector_distribution`, `mcp_distribution` | compiled with `WEBFRONT_DISTRIBUTION=1` | 103, 24 |

Not merged, because nothing was measured: `mcp_view_test`, `mcp_measure_recipe`, `mcp_declarations` and `multi_instance`
share `webfront::WebFront`, the next candidates, but the first two generate views of the same name. Not candidates: the
programs whose start-up, watchdog or native close is what the case proves, those of another distribution or frontend type,
and the examples.

## Windows pull requests without optimization (#978)

Adopted: a Windows pull request into `develop` compiles with `/Od /Ob0 /DNDEBUG /wd4702`, and `webtest` with `/O2`
(`WEBFRONT_WEBTEST_OPTIMIZE`). Pushes and the full tier keep `/O2`. Measured on 2026-12-16 by the workflow of #974, three
runs of each on `windows-2025` (runs 49847983016, 49862699073 and 49871638500), medians, local cache empty at the start:

| | `/O2` | `/Od` everywhere | `/Od`, `webtest` at `/O2` |
|---|---:|---:|---:|
| Cold build | 2631 s | 1062 s | 1121 s |
| Warm cache | 13 s | 16 s | 16 s |
| `WebFront.hpp` changed | 2072 s | 751 s | 859 s |
| Standard tier | 350 s | 404 s | 366 s |
| Object files | 2.3 GB | 3.0 GB | 2.9 GB |

- `/Od` everywhere is not usable: in all three runs the Jasmine suite of `webtest` passed the time limit of the driver (80 s,
  25 to 50 s at `/O2`), while reading a stream of a hundred thousand values from C++. No test limit was lengthened.
- With `webtest` optimized, two runs passed all 217 tests; in the third `DeveloperBrowserIntegration-hot` failed, a case
  that also fails now and then at `/O2`. One `/Od` run everywhere also ended `CodeModeReplay` on an incomplete HTTP answer,
  not seen in the three runs of the adopted setting.
- At `/Od`, MSVC reports C4702 (unreachable code) 736 times where `/O2` reports none; it is disabled for that build only.
- The cache of an `/O2` build serves no `/Od` compile. The workflow `CompilerCache.yml` builds the `/Od` set on each
  push to `develop`, and once a day when the image of the runner is one it has not built with; without it an ordinary pull request would compile everything, where it takes about 5 minutes today
  (83 to 96 % of hits).

## Windows: the analysis of a pull request (#1273)

An `/analyze` build has other options than the one that warms the cache, so it shares none of its objects: on 2026-12-26 a pull
request with the analysis had 8 hits for 158 misses and built in 34 min 24 s, the one beside it without it 166 hits and
1 min 04 s. Two answers were possible:

- **Warm the cache with the analysis options too.** Not adopted: the 10 GB of the repository are already full (below), and
  a second set of objects of `develop` would push others out.
- **Build without the analysis, then analyze the units concerned.** Adopted. The build reads the cache like that of any
  pull request, and the analysis (`/analyze:only`, no code generated) costs what the change reaches: the units that include a
  changed file of Windows code, according to the dependencies Ninja recorded.

On an Intel Core i5-8279U (MSVC 14.52.37025, four at a time, one run), the analysis of the five units that include
`WebView2Surface.hpp` took 313 s after a build that was already there. A change to the warnings, a CMake module or the
workflow has no such file: every unit that includes Windows code is analyzed then.

It ran in the Windows job, between the build and the tests, which waited for it: in 16 of the 19 analyses of 26 to 29 December 2026
it took 11 to 21 minutes, for 57 or 87 units (87 is every unit with Windows code, in 14 of them). The job `msvc-analysis` now
runs it beside the Windows one, in two parts (#966). It compiles nothing: what a unit includes is read in the sources instead of the
dependencies that Ninja records during a build, which takes about two seconds. The reading follows every `#include`, whatever the
conditions around it. Against the dependencies that GCC 16 gives for 184 units of the Linux build, it missed no file of the repository and
had 3.7 files too many on average, those of the other systems. An `#include` that names a macro is not followed; the only two
name generated pages.

What this does not check: a warning of the analyzer in a file that is not Windows code, as before, and in a Windows file
that no unit of the pull request build compiles (the examples are not built), which the script names.

## Windows: a pull request in three jobs (#966)

A pull request into `develop` compiles and tests Windows in three jobs. Two are the directories of the tests: `unit` builds `test/unit/all` and runs
its cases and those of the root, `web` builds `test/web/all` and runs its cases (label `web-programs`). The compiler time of the
`/Od` builds of 16 December 2026 (#978, three runs, empty cache, four compiles at a time) divides almost evenly, 143 units and
48 units; the last two columns give what four workers need for each part when its units start in the same order:

| Run | Whole build, measured | `unit`, computed | `web`, computed |
|---|---:|---:|---:|
| 1 | 909 s | 517 s | 402 s |
| 2 | 1120 s | 641 s | 494 s |
| 3 | 1254 s | 697 s | 575 s |

No fixture crosses the two directories. Two programs of `test/unit` are started by cases of `test/web` and are built with them
(`web_cases_other_programs`). The programs that open a window all are in `test/web`, so their chain stays in one job. It costs one more
Windows runner, and a second configuration. A push, the weekly run and the full tier keep one job.

The third job, `scenes`, takes from `web` the programs of the native scenes (`webview2_surface`, `scene_window`, `native_scene_stage`,
`vulkan_presenter`: label `scene-programs`, target `scene_programs`). The programs that open a window run one at a time, because a
window that another covers is not verified, and that chain was the length of the `web` job: 266 s of the 273 s of its test step on
30 December 2026 (run 52771406806), of which 145 s for the scene programs. On a machine each, a window still has the screen to itself.
The scene programs need no fixture and
compile four units; `web` is configured without `WEBFRONT_ENABLE_NATIVE_RENDERING`, which is what registers them, so no unit is
compiled twice. With the option, the cases of `test/web` are those of `scenes` and those of `web` without it, none in both.

## Who writes the shared compiler cache

GitHub keeps 10 GB of caches for the repository, and drops what was read the longest ago. A pull request reads its own
objects and those of `develop` and `master`, never those of another pull request, the one below it in a stack included.
Measured on 2026-12-24 with eleven pull requests open, eight of which change a central header:

| Who | Objects | Read by its last run |
|---|---:|---:|
| Each of these eight pull requests | 800 to 910 MiB | 85 to 95 % |
| `develop` | 250 MiB, of about 1.1 GB | none of it recently |
| Whole repository | 10.0 GiB, 3.4 GiB of them distinct | |

- **A pull request keeps writing its cache.** What it wrote is what it compiles again: with a cache it can only read, each
  push would compile the same units from nothing (2631 s at worst, above). Bounding it per pull request gains little,
  since its last run read nearly all of it.
- **A closed pull request leaves nothing for long.** `CompilerCache.yml` deletes its caches on each push to `develop` and once a day,
  the largest first (`.github/scripts/forget-closed-pull-requests.sh`): nobody can read them, and they push the objects of `develop`
  out. Until 29 December 2026 it was to do so when the pull request closed, but GitHub refused to start each of its 96 runs
  (`pull_request_target` on a public repository): fifteen closed pull requests then held 5.5 of the 10 GiB.
- **A run started by hand writes nothing** (`SCCACHE_GHA_RW_MODE`): the CEF and sanitizer jobs of a branch read the cache only.
- The summary of every desktop job gives the compiler and the share of hits.

## Run time

The suite took 256 s (Linux) and 271 s (Windows). Its chain of dependent cases is `SelfBuildSession` -> `DeveloperFixtures`
-> `DeveloperBrowserIntegration` -> `LifeEmbeddedBuild` -> `LifeEmbeddedIntegration`: the first builds the environment under test
from the current sources and the later ones run it, so the order cannot be shortened.

`SelfBuildSession` (59 s on a loaded Linux runner, 44 s on a quiet machine) is five `wf` commands in one browser session:
install 0.4 s, build the environment 8.5 s, its 121 JavaScript specs 16.3 s, a second build to prove the bytes equal 11.7 s,
and the refusal of a write outside the permissions 6.4 s. It is a product build and the test suite of the environment, run
by the product itself in WASM, so it cannot be a 3 s test.

`DeveloperBrowserIntegration` was one script in one browser over one project (59 to 113 s). It is five parts
(`--part=app|scripts|typescript|jasmine|terminal`), each from its own project on a port the system picks, so none holds the port
lock. On a quiet Mac each part takes 3 to 6 s. On a four-vCPU runner the chain is shorter and the suite is not faster:
with four workers it is bound by its worker time divided by four (735 s / 4 = 184 s on Linux against a wall time of 195 s),
and the parts add worker time (each repeats the bootstrap, `wf create` and `wf init`, and five browsers contend for four cores).
Shortening the suite further means removing worker time; the largest cases on Linux are `AutomationMcpWindow` (62 s),
`SelfBuildSession` (59 s), `SelfBuildRefresh` (34 s) and `JourneyBuildSession` (31 s).

`FrontendConsumerConfiguration` and `AddSubdirectoryNativeConsumer` (about 65 s each on Windows) configure and build separate
projects on purpose, each proving another option set from a clean state; they are off the chain.

After #966, an ordinary pull request (one that changes neither the build system, the workflow nor the developer environment)
spent 618 s of worker time in its Windows job (run 52406777053, 200 cases, 7 min 29 s of job): 79 s in the fast tier and the unit
shards, 155 s in the 32 `WebView2Surface` cases, 109 s in five `Automation*` cases, 47 s in the 47 `WebView2Lifecycle` and
`FrontendLifecycle` cases, 52 s in the thirteen cases of the consumers' Jasmine runner and of the driver, and the rest in single cases of
1 to 20 s. Three of the automation cases then left the Windows and macOS jobs of such a pull request (72 s,
`docs/TEST_TIERS.md`). A start of the WebView2 window takes 4 to 6 s on the hosted runner, which is most of a case that needs one.

The job of that pull request took 7 min 29 s: 16 s to configure, 62 s to build with a warm compiler cache, 21 s of fast tests and
317 s for the other tests. The programs that open a window share one CTest lock, since they share the display, the keyboard
focus and the machine's time: the 114 cases that hold it took 304 s one after another, which is the length of the step, whatever
the number of workers. Half of it is `WebView2Surface` (155 s); then `WebView2Lifecycle` (47 s), `CodeSandbox` (24 s) and the
shared Jasmine suite (22 s). A second taken from a case of this chain is a second of the job; the automation and driver cases hold
other locks and count in worker time only. Of the last 40 Windows jobs of pull requests that passed (to 29 December 2026), the
median is 13.0 min and the shortest 7.5 min: most pull requests change the library, the build system or the workflow, and run more
than this one.
