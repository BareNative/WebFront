# WebFront project status

Release history belongs in the [changelog](CHANGELOG.md)
and Git; architecture decisions and their evidence are indexed in [the ADRs](adr/README.md).

## Compiler support

GCC 13 is the minimum for the library and examples, with best-effort S2 support: the
weekly and `master` PR ARM64 job builds everything without `-Werror`, runs the fast tier,
and repeats that tier under ASan/UBSan. Browser frontends are disabled in this job.
GCC 16 remains the reference compiler. Clang 23 is qualified in the extended jobs;
no older upstream Clang minimum is qualified. AppleClang and MSVC follow the native CI images.
MSVC 14.44 (Visual Studio 2022 17.14) is the minimum for Windows, with S2 support: a weekly and
`master` PR job builds everything with it, warnings as errors, and runs the fast tier.
Optional C++26 reflection and mddlog retain their separate compiler requirements.
The [support ADR](adr/ADR-022-profils-et-niveaux-de-support.md) defines the GCC 14 exit clause.

## Supported paths

WebFront is a header-only C++23 HTTP/WebSocket core plus a standalone developer environment.

- **C++ applications.** Link `WebFront::WebFront` from a CMake parent project. The default
  `webfront::WebFront` uses the system browser. Native applications explicitly select WebView2,
  WKWebView, WebKitGTK or CEF. Standalone and consumer builds detect the platform's native
  engine when its dependencies are available (outside test/fuzzing builds).
  `webfront_use_native_window(target)` provides target setup and a definition for selecting
  the native adapter with a browser fallback; see the [consumer example](../README.md#use-webfront-in-your-project)
  and [frontends](FRONTENDS.md). An application that keeps its own loop uses `app.start()` with the
  system browser, `app.requestClose()` from another thread, or `webfront::UIThread` where the frontend
  accepts a secondary thread (WebView2); a host loop cannot share the main thread with an embedded
  window. See [host integration](HOST_INTEGRATION.md).
  A second native window of the same application (`app.openSecondaryWindow()`, #616) exists on WebKitGTK, WKWebView and WebView2; CEF
  and the system browser refuse it with `std::logic_error` (`app.canShowSecondaryWindow()` tells it beforehand, also after `NativeOrBrowserFrontend` fell back to the browser), and the position of the window is left to the toolkit. The call waits
  for the interface thread: a `cppFunction` callback runs it on `app.uiExecutor()` rather than hold the server's thread.
- **Images from the host.** [The image stream example](IMAGE_STREAMS.md) sends JPEG frames (libjpeg, searched on Linux by
  default) or typed-array pixels over the bridge; with `--vision` it draws [the results of a
  detector](IMAGE_STREAMS.md#results-of-a-detector-over-the-image) over the image they come from, without a real model; it is checked in the browser tests' engine. On the Jetson Orin Nano
  runner neither portable track holds 30 images a second at 960 x 720; its figures are in that guide.
- **Native rendering surfaces.** The Windows window displayed 120 frames a second in its four modes, by the times of the composed desktop, on one Intel
  machine ([campaign](NATIVE_RENDERING_WINDOWS.md#campaign-at-120-hz)); no other system was measured above 60 Hz. The
  [matrix](NATIVE_RENDERING_MATRIX.md) says what each system demonstrates, refuses and has not tested. The optional `components/graphics/` component fixes how a host lends a
  surface to an application's engine and how a hosted view proves itself ([guide](NATIVE_RENDERING.md), ADR-031). It is
  verified on a test host that simulates a window, an Android Activity and UIKit scenes. Android lends the surface of an activity
  to a Vulkan engine, with the page over it or beside it, on an emulator only ([guide](ANDROID.md#a-native-scene-with-the-page)), and iOS the layer of a view controller to a Metal engine, on the simulator only ([guide](IOS.md#a-native-scene-with-the-page)). Linux has a GTK 4 and
  WebKitGTK 6 window ([guide](NATIVE_RENDERING_LINUX.md)) that lends an image sink: `cpuImageCopy`, and `imageImport` only
  once a GPU DMA-BUF was imported and read back on that display (validated on Wayland and Xvfb, GL and Vulkan renderers). The
  example's Vulkan engine ray traces the scene on the GPU and hands it DMA-BUF images beside the page (one AMD GPU and
  lavapipe; no NVIDIA driver nor Intel's Linux one, no real X11 session). The page is drawn over that scene where the window proves it can:
  real click, key, wheel and focus events tested with XTest under Xvfb and with those of a headless GNOME Shell under Wayland. On one 60 Hz screen under GNOME, the panel and both HUDs
  held 60 Hz at p95 both as Wayland clients and as X11 clients through Xwayland. The desktop
  adapters can route inputs by regions over a proven overlay (not on macOS with its public API); this is checked with injected
  events only (touch and an input method under Wayland only), and [no touch screen, stylus, software keyboard or screen reader](INPUT_DEVICE_QUALIFICATION.md) was tried. Input
  latency was [measured with injected events on one machine of each of macOS, Linux and Windows, to GPU completion, to the paint of the toolkit or to the composed desktop](INPUT_ROUTING_MEASURE.md). macOS has an AppKit
  window with a `CAMetalLayer` beside a WKWebView ([guide](NATIVE_RENDERING_MACOS.md)) that lends the layer as a `cocoaLayer`
  surface to the example's Metal engine (the scene is ray traced by a compute shader, or on the CPU on request); verified on an Apple M2 with one
  screen, its cadence measured on that 60 Hz screen only; the page cannot be drawn over that scene with public API (the web
  view stays opaque, the overlay is refused with its measure, [guide](NATIVE_RENDERING_MACOS_OVERLAY.md)). Windows has a
  Win32 window with a scene HWND beside a windowed WebView2 ([guide](NATIVE_RENDERING_WINDOWS.md)) that lends the HWND as a
  `win32Window` surface to the example's Vulkan engine (the scene is ray traced by a compute shader, or on the CPU on request); verified on
  one RTX 4060 Ti and one Intel Iris Plus 655 ([the loss of the surface](NATIVE_RENDERING_WINDOWS.md#on-an-intel-gpu) included, #1274), one
  monitor each, its cadence measured at 59.9 Hz on the first and 120 Hz on the second, a move between monitors of different DPI not
  exercised. The page can be drawn over that scene by a WebView2 composition tree, offered only after a measured proof
  ([guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md)); touch is relayed but was not exercised.
- **The interface as a texture (opt-in, CEF).** A windowless view composed by the application's engine: shared images on
  Linux in a Wayland session (one AMD GPU) and on macOS (one Apple M2, run by hand: CI does not build CEF there), pixels
  painted in memory on Linux otherwise; on Windows both were run by hand on one GeForce and one Intel GPU. No screen reader reaches the page. See [the guide](INTERFACE_TEXTURE.md) for the matrix and measures.
- **Application spaces.** One process serves several independent users, each under `prefix/<segment>/` with its own
  functions, page handlers, broadcasts and routes (`app.spaces()`, `WebFront::Space`, #671); the application owns the
  spaces and ends them. A space isolates dispatch, not users of one process from each other. See [spaces](SPACES.md).
- **Native pseudoterminals (opt-in).** `webfront::Pty` uses a Unix PTY on Linux and macOS or ConPTY on Windows 10 version 1809 and later. The page adapter requires a loopback bind and the application’s own browser origin. See the [PTY guide and standalone example](PTY.md).
- **Developer environment.** `NativeApp::bootstrap("developer")` loads the verified, pinned
  environment selected by `DeveloperReleaseData.hpp`. Its terminal provides `wf init`, `create`,
  `install`, `restore`, `run`, `exec`, `check`, `test`, `build`, `dev`, `preview`, `embed`, `list`, `why`, `info` and `help`, beside the terminal's own read-only `ls`, `cat`, `tree` and `mounts` (ADR-023). The manifest and lock describe
  dependencies, entries, providers, scripts and permissions. TypeScript/TSX compilation uses
  esbuild-wasm; type checking uses the project's locked TypeScript. Application commands use
  `webfront::Commands`. From environment 0.9.1, a project that has a preview opens
  on its interface over the whole window, with the terminal in a floating window behind a tab on the window's edge. See the
  [developer reference](DEVELOPER_ENVIRONMENT.md).
- **State inspectors (development only).** The menu of the environment's tab opens the inspectors of the running
  application ([ADR-027](adr/ADR-027-inspecteurs-de-l-etat-de-l-application.md)): the registered C++ functions, the
  connected browsers and tasks, the [watches](WATCHES.md) the application declares with `app.watch`, the locked packages
  and the state of the bridge in the page. A panel opens in a floating window of the page and detaches to a native
  secondary window with WebKitGTK, WKWebView and WebView2, or to a tab of the system browser with `trustLoopbackClients`.
  See [the inspectors](DEVELOPER_ENVIRONMENT.md#the-page-interface-and-floating-terminal).
- **Distribution.** `wf embed` generates the application's compressed C++ provider, which `webfront_embed_project()` runs in the
  [build of the application](DEVELOPER_ENVIRONMENT.md#in-the-build-of-an-application). An interface kept as a plain
  directory, with no build step, is embedded from CMake alone by `webfront_embed_directory()` (identity encoded; see
  [embedded assets](EMBEDDED_ASSETS.md#embedding-an-interface-directory-from-cmake)).
  `NativeAppWithAssets<Provider>` runs without project files, developer callbacks or tool cache.
  `find_package(WebFront)` (with a vcpkg overlay port and a Conan recipe, neither published in a registry),
  `webfront_package()` installers and an optional verified updater are described in [distribution](DISTRIBUTION.md); the
  installers' CI installs and checks the embedded Life without opening its window, signs nothing, and the updater's swap on Windows is one
  `ReplaceFile` call, not an atomic primitive. Publication, signing identities and update serving remain application work. The [README walkthrough](../README.md)
  covers the console, developer and embedded Game of Life stages; Hello World and the host loop
  (`examples/host-loop/`, a Boing Ball ray-traced by the host on the CPU or with optional CUDA; see
  [the host-loop example](HOST_LOOP_EXAMPLE.md) for its measurements and limits) are also in the default build.
- **Developer automation (opt-in).** An application that calls `automation::enableAutomation` serves MCP itself over
  Streamable HTTP, on a loopback listener of its own with a session Bearer token, prints its URL and writes a private
  `mcp.json` client configuration; no other program is built or launched ([ADR-025](adr/ADR-025-mcp-http-dans-l-application.md),
  #632). Native grants select check/build/test/preview, bounded inspection, semantic actions, the setup operations and the
  owner's allow-listed callbacks (`call`). Several instances run side by side, each with its own URL and discovery record.
  A fixed MCP port and application-supplied token can keep a client configuration stable; authentication can also be
  explicitly disabled for development, with the local-process risks described in [Automation](AUTOMATION.md) (#637).
  With the `state` grant, the `webfront.state.*` tools read what the inspectors show (functions, browsers, tasks, watches),
  never write, and keep one memory of the watches for all the MCP clients of the application.
  Remote access is out of scope and automation does not compile with `WEBFRONT_DISTRIBUTION`. This does not isolate
  untrusted project code. [Automation](AUTOMATION.md) documents the listener, lifecycle, limits and the supported MCP profile.
  The `webfront-agent` launcher, its JSON CLI and MCP on stdio were removed. The environment 1.0.2 pinned in
  [`DeveloperReleaseData.hpp`](../include/webfront/system/DeveloperReleaseData.hpp) describes MCP;
  the starter guidance for stable client configuration is in the 1.0.3 sources and will reach `wf create` in the next
  environment release. Until then agents can follow `docs/DEVELOPING_WITH_AGENTS.md`. First-contact
  guidance for agents (README section, `docs/DEVELOPING_WITH_AGENTS.md`, `webfront_write_agent_guide()`, configuration and
  startup notices) comes with the library.
- **MCP of an application (opt-in, in distribution too).** `webfront::mcp::serve` serves the functions an application
  exposes on its own loopback listener, and `webfront_mcp_view()` adds MCP Apps views ([guide](APPLICATION_MCP.md),
  [ADR-030](adr/ADR-030-mcp-de-l-application-et-mcp-apps.md), accepted; the API of the views is
  [frozen](APPLICATION_MCP.md#the-frozen-api-of-the-views)). Automated tests cover the protocol as a
  terminal client and as a client with MCP Apps, the view in a frame of the browser suite with a simulated host, and the
  measure example on the reference host of the MCP Apps SDK (`McpReferenceHost`). No
  streams, no push of state, no web or remote host.

  | MCP Apps host | Version | Platform | Date | Relay | Result |
  | --- | --- | --- | --- | --- | --- |
  | Reference host of the MCP Apps SDK (`basic-host`, `ext-apps` 2.1.0, `@modelcontextprotocol/client` 2.0.0), through the relay of the test, which adds the token | 2.1.0 | Linux, x86-64, CEF; CI runs it on its browser frontends | 2026-12-10 | The test's, which adds the token: a web page cannot connect | Works, automated: `measure` called, textual result, `ui://measure/measure` read and shown, the view's button measures again on the window's simulation. Its client does not declare `io.modelcontextprotocol/ui`: the test adds the declaration. |
  | Goose desktop (extension `streamable_http` through a local relay that added the token; model `qwen2.5-coder:14b` on Ollama) | 1.62.0 | Linux (Ubuntu), x86-64 | 2026-12-09 | Yes; not tried without | Works: `measure` called from the conversation (textual result), `ui://measure/measure` read and shown, the view's button measures again and its pin can be changed (`measure` and `history` called by the view). |
  | Goose desktop (extension `streamable_http` with `${WEBFRONT_MCP_URL}` and `${WEBFRONT_MCP_TOKEN}`, the entry of the [guide](APPLICATION_MCP.md#connecting-a-host-without-a-relay); `mcp-measure` built for distribution; model `gemma4` on Ollama) | 1.63.0 | Linux (Ubuntu), x86-64 | 2026-12-16 | None | Works: `measure` called from the conversation, the view shown, its button measures again and its pin can be changed. No file of Goose held the token. With `qwen2.5-coder:14b` the model wrote the call as text and nothing was called. |
  | ChatGPT Desktop (Codex runtime, `[mcp_servers]` of `~/.codex/config.toml`, HTTP with `Authorization`) | 26.1201.41126 | Linux (Ubuntu), x86-64 | 2026-12-09 | Yes, to observe the exchanges; its runtime connects without | Tool call from the conversation works, the textual result is right (`sample` 3, same simulation as the window); **no view shown**, text only, although the host declares `io.modelcontextprotocol/ui` and reads `ui://measure/measure` (seen through a logging relay that added the token). Not accepted: the host's rendering is behind a staged rollout, see below. |
  | Vibe Desktop (`streamable-http` server through a local relay that added the token) | 1.8.0 | macOS, arm64 | 2026-12-09 | Yes; not tried without | Text only: `measure` is called from the conversation (0.802 V on pin 4), but the host declares no `io.modelcontextprotocol/ui` (`capabilities={}`) and never reads `ui://measure/measure`: no view. Not accepted. |
  | Runtime bundled in ChatGPT Desktop (`codex app-server`), `bearer_token_env_var` | 0.174.0-alpha.17 | Linux (Ubuntu), x86-64 | 2026-12-10 | None | Connection check, no conversation: `measure` called, `ui://measure/measure` read; nothing renders a view. |
  | MCP client of Vibe CLI, `api_key_env` | 3.2.2 | Linux (Ubuntu), x86-64 | 2026-12-10 | None | Connection check, no conversation: `measure` listed. |
  | VS Code with GitHub Copilot (`mcp-measure` built for distribution) | 1.150.0 | Linux (Ubuntu), x86-64 | 2026-12-10 | **Required**: the relay removed `Sec-Fetch-Mode` and added the token | Through the relay: `measure` called from the conversation, `ui://measure/measure` read and shown, the view's button measures again. WebFront then refused `Sec-Fetch-Mode: cors` (403), which it accepts since (ADR-025 1.7, next row). |
  | VS Code with GitHub Copilot (`mcp-measure` built for distribution, token given by `${input:…}`), with `Sec-Fetch-Mode: cors` accepted | 1.150.0 | Linux (Ubuntu), x86-64 | 2026-12-10 | None | Works: VS Code connects and discovers the 2 tools, the measure from the conversation and its view work. |

  **Vibe Desktop without a relay** (#873) is not established. No trial was run after the one through a relay: on 2026-12-16,
  Mistral's documentation asks for a sign-in with a Mistral account, does not say where the desktop application takes a local
  MCP server, and says that it does not embed the CLI, so the check of Vibe CLI says nothing about it.

  **Why ChatGPT Desktop shows no view** (#874, examined on 2026-12-10). In 26.1201.41126 the application's own code renders
  MCP Apps views only when the parameter `enable_mcp_apps` of its staged rollout is on, and takes it as off when the rollout
  does not set it. A server cannot turn it on; no response of WebFront changes it. That this account had it off on
  2026-12-09 is inferred from the code and the observation, not read from the account. WebFront's side was checked with the
  runtime bundled in the application (`codex app-server` 0.174.0-alpha.17, token given by `bearer_token_env_var`, no
  relay): the conversation's session declares the extension and receives `_meta.ui.resourceUri`, the tool call succeeds
  and `resources/read` returns `ui://measure/measure` as `text/html;profile=mcp-app` with an empty content security
  policy and no permission. The application itself was not tried again.

  The reference host of the MCP Apps SDK is a web page: it reaches the loopback listener only through a relay that adds
  the token, which the `McpReferenceHost` test provides for itself. A desktop host has to be tried by hand before a row is
  written.
- **Scripts of an agent (opt-in, experimental).** `mcp::code::CodeTools` adds `code_read`, `code_run` and `code_api`: the script runs in a Worker of a sandboxed frame of a window of the application, through the path of a direct call ([guide](APPLICATION_MCP.md#where-an-agents-script-runs), [ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md)). Qualified on WebKitGTK, CEF, WKWebView and WebView2 ([matrix](#scripts-of-an-agent-isolation-by-engine)); nothing bounds the memory of a script. Measured with two clients and their models ([results](CODE_MODE_BASELINE.md#results)): a script pays for large results and long sequences with a client that has no code mode, and not with one that has its own.
- **Maintaining WebFront.** The repository is itself a `wf` project, selected with
  `--manifest-dir js/developer`. Build and publish its environment using
  [PUBLISHING](../js/developer/tools/PUBLISHING.md). Regenerate the core's versioned headers
  with CMake's `webfront-embedded-assets` target; see [embedded assets](EMBEDDED_ASSETS.md).

No JavaScript runtime or package manager is required on the host. Dependencies are downloaded
and verified at configuration or first use. No third-party sources are vendored. The core's
closed resource list and 150 KiB decoded budget are guarded by `MinimalCoreAssets`
([ADR-016](adr/ADR-016-bootstrap-comme-socle.md)).

## Validation and diagnostics

Consumers can explicitly instrument their real application page with
`webfront::testing::JasmineTest` and register it through `webfront_add_jasmine_test`.
This optional [Jasmine/CTest path](CONSUMER_TESTING.md) supports precompiled classic JavaScript
specs and external process deadlines; it does not compile TS or isolate untrusted application code. It can also
write PNG screenshots and image sequences of the web content on WebKitGTK, WKWebView, WebView2 and CEF (#468), and let the
specs run programs the test's owner authorizes (`PROGRAMS`), with private temporary spaces (#445); its browser specs run on
Linux only (the runner's unit tests also run on Windows and macOS).

The CEF-off build and complete CTest commands are in [AGENTS.md](../AGENTS.md).
The suite includes deterministic C++ unit-test regressions, CMake consumer/configuration checks,
asset freshness checks and, with an enabled engine, real-browser Jasmine and lifecycle tests.
`Journey*` builds a UI with the rebuilt environment and local registry, then compiles and runs
its generated provider from an empty directory. Configured tests need no public network.

The [Jetson hardware runner](JETSON_RUNNER.md) adds trusted weekly and maintainer-dispatched
CEF-off, CUDA and WebKitGTK validation on the board (#529). It is S2 evidence and never
blocks a PR or merge when the workstation is unavailable. Three consecutive green weekly
runs and observed workstation usability remain acceptance criteria, not a claim made by
adding the workflow.

[Tiers](TEST_TIERS.md) defines the desktop and extended CI scope, including the GCC 13 Linux aarch64 job (#548) and its weekly CEF and WebKitGTK browser jobs (#524).
The [Jetson Orin qualification](JETSON.md) records the separate on-board work (#528):
the JetPack 7 upgrade identifies L4T R39.2.1, Ubuntu 24.04 and GCC 13.3 on an Orin
Nano Super 8 GB. The [final desktop record](validation/jetson-528/README.md)
qualifies X11 Canvas/WebGL presentation on native NVIDIA EGL contexts, the real
GNOME file chooser and parent export, and fullscreen Life React with its C++
panel updating after a click. No DMA-BUF opt-out was needed. A Wayland graphics
client passed under Weston 13 nested on X11; its missing portal-parent export
is retained as a negative result. Native GNOME Wayland is disabled in GDM and
was not qualified. NX/AGX physical behavior, a locked-down kiosk and fresh-flash
acceptance are not inferred from this existing-workstation qualification.
Ubuntu 24.04's AppArmor user-namespace policy
refuses WebKit's bubblewrap sandbox on that installation (`bwrap` cannot write the
UID map). Development builds explicitly disable the WebKit sandbox by default,
so native windows and Jasmine run without a system change. Distribution builds
select `WEBFRONT_DISTRIBUTION=ON` (or `webfront_use_distribution(target)`) and
require the sandbox; `webfront_generate_webkitgtk_profile` prepares the application's
per-executable authorization for normal package installation. Neither the library
nor its CMake helpers load policy on the development machine. See
[WebKitGTK](WEBKITGTK.md#development-and-distribution). JetPack 6 remains a
historical S3 path; the on-board X11 S2 profile names the measured L4T stack
rather than inferring a JetPack package set from an absent metapackage.
This does not erase the earlier JetPack 6 WebKitGTK qualification recorded in
[draft PR #558](https://github.com/ambroise-leclerc/WebFront/pull/558): 28/28
adapter/lifecycle cases and 7/7 Jasmine/fixture cases passed under Xvfb. That PR
is not merged; its file-reader fix is carried by #596. The JetPack 7 pass uses a
different OS, kernel, engine and security policy; the launch failure came from
that policy, not from a WebFront regression.
[Test execution and profiling](TEST_PERFORMANCE.md) documents fixture locks, complete-suite repetition, the intermittent
failures of the last runs and why shared browser sessions were retired (#570); each wf command is a driver process
on an OS-assigned loopback port. Manual transport measurements
remain separate from the short native transport contract tests.

The [#542 investigation](validation/ci-flakes-542.md) reproduces and fixes Windows developer publication held open by
an HTTP reader and concurrent fallback logger delivery. Its qualification passes 20 selected browser graphs on each
native engine and 1,000 repetitions of each Linux closure case. The historical Linux internal stall was not reproduced;
the report distinguishes that evidence from proven causes. The Windows early-close COM failure
([#564](https://github.com/ambroise-leclerc/WebFront/issues/564)) is reproduced and attributed to the runtime
([measurements](TEST_PERFORMANCE.md#the-webview2-early-close-failure-564)); its limit is listed below.
The [diagnostic workflow](TEST_PERFORMANCE.md#investigating-intermittent-failures) preserves failed attempts and HTTP
transcripts without automatic retries.

[Local-model qualification](validation/automation-models-2026-10-29.md) records five installed
models driving the real MCP window through an external LM Studio measurement adapter. It distinguishes
final source correctness (30/30 host-verified tasks) from completed verification observed by the model
(29/30 conversations). The report retains per-task data, token costs and the incomplete Flint case.
The maintained benchmark's built-in inference protocol remains Ollama; the measurement adapter is
not a supported launcher dependency or an additional benchmark CLI mode. These limited tasks do not
establish general model reliability. [ADR-019](adr/ADR-019-developpement-automatisable-et-agents.md)
accepts the implemented local contract and records these limits and its evidence.

The #376 regressions cover response-owned HTTP status storage, `Connection: close` and
failed gzip response leases occupying their admission slot until destruction. Repetition
recreates the entire fixture graph rather than repeating individual stateful cases.
The original WKWebView content-process termination was not reproduced locally, so its cause
remains unproven. Phase/spec progress, native watchdog failures and macOS crash/system logs
are retained for investigation; diagnostics alone do not establish a correction.

## Scripts of an agent: isolation by engine

The Worker in a sandboxed frame that runs an agent's script ([ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md),
[APPLICATION_MCP](APPLICATION_MCP.md#where-an-agents-script-runs)) is qualified on each engine by `CodeSandbox`
(`test/web/CodeSandboxTest.cpp`): every refusal comes with a witness that the page reaches the same server by the same
request, and the checks that rest on the policy of the document alone run with the removal of the globals turned off.
Measured on 2026-12-16 by the CI jobs of [#979](https://github.com/BareNative/WebFront/pull/979) (Release): WebKitGTK and
CEF (Chrome 156) on Linux under Xvfb, WKWebView on the macOS runner, WebView2 (runtime 158.0.4370.61) on the Windows
runner. Each run made 79 checks with no failure. For the requests the test server answers only in plain text (`WebSocket`,
`EventSource`, font, nested Worker), the witness that the page can reach it is the count of what the server received.

| Property | WebKitGTK | CEF | WKWebView | WebView2 |
| --- | --- | --- | --- | --- |
| Tools in parallel, log, result, errors with their code | pass | pass | pass | pass |
| `fetch`, `XMLHttpRequest`, `WebSocket` (also to another port and `WebSocketStream`), `EventSource`, dynamic `import`, `importScripts`, font, nested Worker refused by the policy alone | pass | pass | pass | pass |
| `indexedDB` and the origin's private file system refused by the policy alone | pass | pass | pass | pass |
| `CacheStorage` refused by the policy alone | **no**: `caches.open` succeeds | pass | **no**: `caches.open` succeeds | pass |
| `WebAssembly` | runs: the policy allows the evaluation a script needs; it gives no access the globals do not | runs | runs | runs |
| Same globals absent once removed (`fetch`, `Worker`, `caches`, ...) | pass | pass | pass | pass |
| No `window`, `document`, `webFront`, `parent`, `top`, storage in the Worker | pass | pass | pass | pass |
| Forged, oversized and flooding messages bounded, the page still answering | pass, under 0.1 s | pass, under 0.1 s | pass, up to 0.5 s | pass, under 0.1 s visible, **up to 3 s hidden** |
| Endless loop stopped by its owner, frame gone, page and next script unaffected | pass | pass | pass | pass |
| Result, log and number of calls bounded; the next script runs afterwards | pass | pass | pass | pass |
| The page that reloads ends its scripts with `webfront.code.viewlost` | pass | pass | pass | pass |
| A hidden window | refused: no hidden mode | refused: no hidden mode | pass (`WKWebViewFrontendWithOptions`, macOS 14 or later) | pass (`WebView2FrontendWithOptions`) |
| Memory allocated by a script without the engine stopping it | 1 GiB | 256 MiB (all that was asked) | 1 GiB | 1 GiB |
| A script that allocates **without end** | window lost under a 3 GiB cap (`viewlost` after 2 s); without a cap, WebKit killed the process at 11 GB, the call ended at its delay and the next run was not reached | ends at its delay, the next run works (3 GiB cap) | window lost: process killed or crashed after 24 to 30 s (`viewlost`) | ends at its delay; the next run was not reached within the 180 s of the test, and the next WebView2 test could not create a view |
| An empty run, median of five / 100 calls in one script | 35 ms / 192 ms | 66 to 82 ms / 186 to 232 ms | 30 ms / 196 ms (hidden: 34 / 426 ms) | 32 ms / 130 ms (hidden: 95 / 65 ms) |

The endless allocation was observed apart from the ordinary runs, which bound it: WKWebView, WebView2 and WebKitGTK by
[a dispatched CI run](https://github.com/BareNative/WebFront/actions/runs/49875394473) with
`WEBFRONT_CODE_MEMORY_MIB=Infinity` and a delay of 60 s; CEF and WebKitGTK also on a Linux machine, in a memory-capped
scope. **Only CEF, under a memory cap, left the application usable** (it was not observed without one): an application that offers
these tools accepts that a script can cost it its window. Surviving the loss of the web process is followed in
[#994](https://github.com/BareNative/WebFront/issues/994).

A script that posts without end left a queue that the frame, and the page where it shares the thread, had to dispatch after the
run was stopped: measured on WebView2 (Windows 11, visible window, Release), the page took 1.4 to 3 s to answer after a flood and
the next script waited behind it ([#1067](https://github.com/BareNative/WebFront/issues/1067)). The frame now stops a Worker that
posts more than 40 000 messages (the test's 20 000 lines of log stay under it) and ends the run with `webfront.code.limit`; the
same measure then reads 0.2 to 0.45 s and the whole case runs in 10 s instead of 17 to 20 s. The cells of the table above predate
that bound and are measured again by the next run of each engine.

The latencies are one CI run each, on shared runners: they give an order of magnitude, not a comparison of the engines. In
the hidden WebView2 window the flood of calls ended at its delay (`webfront.timeout`) before it reached the bound on calls.

What this does not show: that no sandbox escape exists in an engine (the policy and the frame are the engine's, so its
updates matter), that **nothing bounds the memory** of a script (WebFront does not, and no engine stopped the allocations
above), or its CPU within its delay. The delay, the size of the result and of the log, and the number of calls are the bounds
WebFront enforces, on the side of C++.

## Contracts and limitations

- A WebKitGTK window can load its pages through its own resource scheme, without HTTP and without a listening socket
  (`WebFrontConfig::directView`, `listen`). The requests reach the application's server by a connection made inside the
  process, so routes, ranges and headers are those of HTTP, and its bridge goes through the view's own channel. An answer
  is read whole before it is shown, a framed page has no bridge there, the page belongs to no space, and neither Windows
  nor the other engines have a direct view. The bridge over the channel was measured slower than the WebSocket. The
  shared Jasmine suite runs over it, less the specs that need a socket, a framed page, a cookie or media
  ([direct view](FRONTENDS.md#direct-view)).
- The bridge can be carried by something other than a WebSocket (`weblink::Transport`, `app.attachTransport()`), which
  unit tests and a relay in the browser suite exercise. Only the direct view of WebKitGTK uses it: every other window loads
  its page over HTTP and opens a WebSocket, and a page attached over a channel belongs to no space ([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md)).
- iOS and iPadOS have an optional frontend, `UIKitWKWebViewFrontend` ([iOS](IOS.md)): the page, resources and bridge of a direct view
  through the engine's scheme, no listening socket, run on the iOS simulator only (level S3, ADR-022): the CI job `ios-simulator` (every pull request that changes iOS code, every push to `develop`) runs the unit scenarios, a real application (page, resources and bridge without a socket, two scenes, a killed web content process, background and foreground) and `ios-consumer` (weekly, and into `master`) builds a project from an installed package and the generated Swift Package. The shared Jasmine suite runs there over the channel, less the specs that need a socket, a framed page, a cookie or a process ([tests](IOS.md#tests)). No physical iPhone or iPad was tried, and a real suspension was not observed. `examples/ios/` holds Hello World and the Game of Life, both built and run by the CI job `ios-life` on an iPhone simulator; the iPad was only looked at by hand. Android has an optional frontend, `AndroidWebViewFrontend` ([Android](ANDROID.md)), and `NativeWebViewFrontend` still throws a diagnostic on both. Without the frontend: compiled for them, the library selects no desktop web view and starts no system
  command, and `NativeWebViewFrontend` and `DefaultBrowserFrontend` throw a diagnostic naming the platform. The guards
  are checked by simulation on a desktop host; the library and its mobile unit tests (`test/mobile/`) were compiled with the Android NDK r30 at
  API level 28 and the CI job `android-emulator` (every pull request that changes the library, every push to `develop`) passes them on an API 35 emulator, one scenario per process (level S3); `AndroidWebViewFrontend` (the page, its resources and its bridge through `shouldInterceptRequest` and a message port, no socket and no permission, bytes as ArrayBuffers where the WebView carries them and strings elsewhere, one page; dialogs, file chooser, downloads, back, system bars and keyboard handled) runs in a real application on that emulator, the CI job `android-direct-view` (every pull request that changes Android code, every push to `develop`), which also runs its lifecycle test (a render process that ends, the background and a memory trim, a rotation that recreates the activity, a process that dies and a task restored) and its web behaviours test (dialogs, back, file chooser, download, refused permissions, keyboard, `beforeunload`); one Android device qualified by hand on 2026-12-21 (CUBOT Tab S9, Android 13, API 33, arm64-v8a, Android System WebView 159.0.8154.107, 1200x1920 at 240 dpi, a `user` build over USB): Hello World, the direct view (1 MiB through the binary transport in 188 ms, the lifecycle test, the web behaviours test) and the consumer from the AAR pass, with `test/mobile/AndroidDeviceReport.sh` for the record; the time the system grants before it suspends the process, a vendor's file picker and any other device were not observed. The shared Jasmine specs run over it on the emulator (CI job `android-life`), less those that need a WebSocket, a cookie, a framed page, a process or Chromium 128. Hello World (`examples/android/`, built from the AAR alone) runs on the emulator in the same job; the Game of Life, whose interface `wf embed` generates, is built from the AAR and started on the emulator by the CI job `android-life` (as often, after the desktop job that embeds it; it checks that the application runs, not what the page shows). The application's MCP and the code mode are not offered on Android ([guide](ANDROID.md)). An AAR (headers as a Prefab module and the version check of the host, [distribution](DISTRIBUTION.md)) is built by `test/mobile/RunAndroidConsumer.sh`, and the CI job `android-consumer` (weekly, and into `master`) builds a project from it and runs it on an emulator ([cross-compiling](CROSS_COMPILING.md)). A release attaches the AAR as a zipped Maven directory with its SHA-256 (`ReleaseVersion.yml`, not yet run on a release); it is on no registry, Maven Central being planned once the project is stable.
  With Xcode 27.3 the library compiles for iOS 16.4 (simulator and `arm64` device) and 332 unit scenarios pass on the iOS 27.3 simulator (`test/mobile/`, level S3 in ADR-022); nothing ran on a physical device; the simulator is covered by CI (above, [cross-compiling](CROSS_COMPILING.md)).
- Bridge calls from JavaScript always return Promises and reject on failure, including `void`
  callbacks. Untyped C++ calls are fire-and-forget; typed calls return futures. Result types
  are scalar, string, tuple, numeric typed-array and packed bitset values, and the containers of the standard library
  (sequences, sets, maps, adaptors, `std::optional`, `std::variant`, `std::expected`), nested, and the structures an application describes with `bridge::Struct<T>`, as the tuple of their fields
  (plain JavaScript objects do not cross it). Strings and messages are bounded by the buffers policy's message size (64 MiB by default), and the element
  headers and lone scalars of a list by its `functionCallBufferSize`. See [bridge types](BRIDGE_TYPES.md) and
  [ADR-003](adr/ADR-003-protocole-binaire-et-bornes.md).
- `webfront::Task`, `app.spawn` / `ui.spawn` and `TaskHandle` provide owned coroutine lifetime
  and individual cancellation. Typed senders support local cancellation, JavaScript Promises an
  `AbortSignal` that stops the C++ `ResultTask`; futures have none. Already-dispatched JavaScript and
  synchronous callbacks continue running. Calls have no delay unless one is set (`timeout`,
  `WebFrontConfig::callTimeout`, `webFront.defaultTimeout`). See [asynchronous execution](ASYNC_EXECUTION.md).
- HTTP/1.1 connections persist within [bounds](HTTP_ASSETS.md#persistent-connections), without pipelining or chunked
  encoding; the first request of a connection has no read timeout. WebSocket connections remain open. Accepted stdnet sockets
  enable `TCP_NODELAY`. Gzip fallback has bounded decoding, cache retention and worker admission;
  reads from filesystem providers remain synchronous on the I/O context. See [HTTP assets](HTTP_ASSETS.md).
- Hot replacement in `wf dev` (React Fast Refresh, `import.meta.hot`) is in environment 1.3.2 and later, exercised by the browser suite under WebView2, WKWebView, WebKitGTK and CEF with React 19.3.1. A hot preview is a development build run through a module registry, not the bundle `wf build` makes. Literal dynamic imports are replaced in place from environment 1.3.3 (sources), and an `import()` of a computed specifier is left to the browser; a top-level `await` is previewed with a full reload, and stylesheets are plain CSS (no CSS Modules).
- The developer environment and `NativeDebugFS` are trusted development facilities, not sandboxes.
  Manifest permissions bound only the scripts' `context` API. Only browser packages install;
  installation scripts and native add-ons do not run. The [content policy](CONTENT_POLICY.md)
  restricts browser origins and navigation. The optional [TLS listener](TLS.md) adds HTTPS and WSS
  with TLS 1.3 and ChaCha20-Poly1305. Each listener admits 16 concurrent handshakes on the I/O thread.
  An application that other machines reach [declares it](NETWORK_EXPOSURE.md), and may admit only the browsers it paired.
  WebFront has no accounts: telling people apart remains the responsibility of the application or of its proxy. The pairing is
  tested in real browsers on the loopback, not yet from another machine.
- The state inspectors and their reserved `webfront.inspector.*` functions exist only in the developer environment; a
  distribution build compiles none of them, and `app.watch` returns an empty handle there. They answer only an admitted
  page (`ui.isLocalClient()`): the view of an embedded frontend, which proves itself, and, only when the application sets
  `trustLoopbackClients`, any loopback page. With the system browser they are therefore refused by default. When the
  frontend proves its view, the environment's project writes and the start or cancellation of terminal commands are
  reserved to admitted pages too; with the system browser, which proves no view, they stay open to every client the origin
  check admits. The application's own callbacks are not guarded: one that acts must check `ui.isLocalClient()` itself
  ([ADR-027](adr/ADR-027-inspecteurs-de-l-etat-de-l-application.md), section 2). An inspector writes only a value the
  application made writable; a write is refused as stale unless the target and its ancestors still show what was
  displayed, which cannot detect a move between two elements without keys that are identical in every visible way. A late
  page of a large container without random access (`std::list`, `std::map`) is reached by a linear walk, under the
  application's lock; a `PagedSource` pages itself. See [Watches](WATCHES.md).
- `fs::NativeStorage` confines writable storage to a declared root while resolving each path, but
  on POSIX it cannot prevent the effective user or the superuser from moving a directory out of the
  root during an operation: it detects such a move before a commit and after each operation, at
  best. Windows prevents those moves while an operation holds its directories; links are always
  refused there. A `shared` root lifts the POSIX ownership checks. No service uses the storage yet
  (ADR-020). See [ADR-002](adr/ADR-002-systemes-de-fichiers-composables.md).
- A synchronous infinite loop in a spec blocks the page hosting `wf test`; the native test
  driver closes its window natively when its time limit elapses and reports the timeout. Windows file reads beyond 260
  characters remain unsupported (#349).
- Native windows require their platform event loop; WKWebView, WebKitGTK and CEF also require the main thread, while
  WebView2 runs on any thread that is not already MTA (`webfront::UIThread`). Hidden WKWebView tests
  require macOS 14+ and a WindowServer session. Automated CEF coverage is Linux/Xvfb;
  Windows/macOS CEF deployment is not qualified; the windowless view and its composition with a scene were tested on one Apple M2 and on one Windows machine. WebView2 needs its installed Evergreen runtime;
  fixed-version runtime packaging and accessibility remain application work (`webfront_package()` detects the runtime,
  [distribution](DISTRIBUTION.md); checks and measured limits: [accessibility](ACCESSIBILITY.md)).
- `WebView2Frontend::open()` releases the STA it initialized. When a window is closed while the runtime is still
  starting, or by a page that closes it on a load failure, the WebView2 runtime (observed with 157.0.4341.46) can keep a
  COM initialization of its own: the thread is then still in an STA (apartment type 3, qualifier 0) when `open()` returns
  (#564, #638). Measured on the Windows CI runner under load, over repeated `show()` calls of the
  `WebView2Lifecycle-repeated-show` case (the repetition and its apartment log were temporary): a page whose bridge
  connection is rejected and that closes the window (`rejected-ready.html`) left an STA in 2 of 600 calls, then in 1 of 1031
  with `open()` dispatching the messages queued on the thread before it released its apartment, so that drain does not
  remove it and was not kept; a page that closes its window (the encoded-path page) and a page that ran to its end and
  closed it (`no-bridge.html`) left none in more than 1600 calls each. That is 3 cases in about 1600 calls after a load
  failure, of the order of one in 500; the cause is not established. In the one case where another `show()` followed on the
  same thread, the remainder was gone after that `show()`, so it can be a delayed release rather than a permanent one; one
  case does not prove it. Do not rely on the thread being out of its STA immediately after `open()` returns. The test
  checks the apartment only after a page that ran to its end.
- The low-level DOM batch command and optional embedded interpreter are implemented; see
  [the wire contract](adr/ADR-003-protocole-binaire-et-bornes.md#commande-dom-dombatch-code-5-version-1).
  The per-connection document/node API, events (callbacks or `co_await node.next(name)`) and grouped
  sender reads are available; see
  [DOM from C++](DOM.md). A direct engine transport remains future work.
  The optional [React adapter](REACT.md) provides a coalesced C++ store and a StrictMode-safe
  `Island`, demonstrated in the Life variant. Its npm archive is prepared locally; public
  registry publication is a separate action. `@webfront/store` carries the same C++ snapshots to any library; Solid 1.9.9, Preact 10.27.2, Vue 3.5.45 (`@vue/runtime-dom`, not `.vue` files), Lit 3.3.3 and Svelte 5.60.2 (`svelte/store`, not `.svelte` components) are tested beside React 19.3.1 against the same C++ store, each at that version only. The `store` starter (environment 1.3.2 and later) uses a copy of the package without a UI library; depending on the package instead waits for its registry publication.
  Optional [forms and inspectors](FORMS.md) are generated from C++23 type descriptors, which also
  produce TypeScript declarations for `wf check`; an optional C++26 layer reflects the descriptors
  from annotations and is compiled and tested only with GCC 16 (`-std=c++26 -freflection`).
  [ADR-018](adr/ADR-018-acces-au-dom.md) describes DOM islands;
  [ADR-017](adr/ADR-017-acces-direct-aux-frontends.md) retains transport experiments and acceptance criteria.
