# Changelog

All notable changes to WebFront, newest first. The format follows [Keep a Changelog](https://keepachangelog.com/) and
[Common Changelog](https://common-changelog.org/); see [Changelog format](../.github/CONTRIBUTING.md#changelog-format).

Each version opens with a short summary, then lists `Breaking`, `Added`, `Changed`, `Fixed` and `Security` entries
(empty categories are omitted). An entry is one line that says what changes for you and ends with its references.
Mechanisms, error codes and platform details live in the cited ADR, guide or pull request. The earlier, detailed text of
these entries stays in the GitHub releases and the Git history.

## Unreleased

A contract to present an application's own GPU scene into a surface of a host, and its first adapters, a GTK 4 window on
Linux, an AppKit window with a Metal layer on macOS and a Win32 window with a scene HWND beside WebView2 on Windows. No breaking change.

### Added

- Measures, support matrix and choice criteria of the interface texture, a `--measure` mode of the composition example, and ADR-031 1.4 accepting it ([INTERFACE_TEXTURE](INTERFACE_TEXTURE.md), #1024)
- Shared images of a windowless CEF view are offered on a Linux Wayland session only, with a verdict for each system and API; under X11 the offer now says why ([NATIVE_RENDERING](NATIVE_RENDERING.md#shared-images-by-system-and-api), #1023)
- Drop-down lists of a windowless CEF view, composed above the page by the composition example, with the colour, size and loss behaviour documented and replayed without a GPU ([NATIVE_RENDERING](NATIVE_RENDERING.md#what-the-engine-composes), #1021)
- The inputs of a windowless CEF view: mouse, touch, pen, wheel, keys, focus, composed text, cursor, selection and the page's own drag, with region routing to the scene and documented accessibility and input limits; the common input regression page passes on it ([NATIVE_RENDERING](NATIVE_RENDERING.md#inputs-of-a-windowless-view), #1022)
- A windowless CEF view lends GPU images (`OffscreenSettings::accelerated`, Linux), and the example `WebFrontNativeInterface` composes them over the Boing Ball in one Vulkan frame, with no copy while the page is still ([NATIVE_RENDERING_EXAMPLE](NATIVE_RENDERING_EXAMPLE.md#scene-and-interface-in-one-gpu-frame), #1020)
- A windowless CEF view in the host's own loop (`frontend/CEFOffscreen.hpp`), painted on the CPU into the interface texture, which an application asks for as `uiTextureUpload` ([NATIVE_RENDERING](NATIVE_RENDERING.md#a-windowless-cef-view), #1019)
- The interface texture of a windowless view (`UiTextureExchange`): complete images copied during the browser's paint and lent to the engine, with bounded textures, invalidation and a simulated view; a new composition `uiTextureUpload` names the CPU path; no browser feeds it yet ([NATIVE_RENDERING](NATIVE_RENDERING.md#the-interface-texture), #1018)
- ADR-031 1.3 proposes the interface texture of a windowless view: what the browser lends, the engine's copy, its identity and invalidation, synchronization, images in flight and a CPU path asked for by name ([ADR-031](adr/ADR-031-surface-de-rendu-natif.md), #1017)
- What the pinned CEF hands to a windowless view on Linux, and the probe that shows it: the accelerated paint is observed on an AMD GPU under ozone Wayland, not under Xvfb or with the frontend's GPU switches ([CEF_OFFSCREEN](CEF_OFFSCREEN.md), #1016)
- `WebFrontNativeRendering --window --report` on macOS measures the Metal window with the display's own times: intervals, displayed rate, latency of a camera change, and what a blocked page script or a miniaturized window does ([NATIVE_RENDERING_MACOS](NATIVE_RENDERING_MACOS.md#measuring-the-window), #932)
- `WebFrontNativeRendering --window --report` measures the Windows window: GPU time of each frame, and when the composed desktop first showed it, read by DXGI desktop duplication from a marker drawn in the frame; first campaign on a 60 Hz screen (#932)
- The Windows engine of the native rendering example ray traces the scene in a Vulkan compute shader (`--cpu` keeps the CPU) (#932)
- The macOS engine of the native rendering example ray traces the scene in a Metal compute shader (`--cpu` keeps the CPU), and a measured run reports the GPU time of each frame (#932)
- A matrix of what native rendering has demonstrated, refused and not tested on Windows, macOS and Linux, and a first campaign of the macOS panel on a 60 Hz screen; no configuration is qualified at 240 Hz ([NATIVE_RENDERING_MATRIX](NATIVE_RENDERING_MATRIX.md), #932)
- A scenario to qualify input routing on real devices, its result format and matrix (nothing observed on a device yet), and `input-by-hand` modes of the surface tests to run it ([INPUT_DEVICE_QUALIFICATION](INPUT_DEVICE_QUALIFICATION.md), #1004)
- A measure of the latency of the toolkit, page and region input paths, run by hand on macOS with injected events, up to the GPU completion of the frame ([INPUT_ROUTING_MEASURE](INPUT_ROUTING_MEASURE.md), #1003)
- The GTK 4 overlay routes inputs by regions (`routeInputs`) with a capture-phase controller: the page receives its own events, the scene's stop before it; verified with XTest on a private X server, not on Wayland nor with a touch or pen device ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md#routing-by-regions), #1002)
- The Windows overlay routes inputs by regions (`routeInputs`): only the page's gestures are relayed to WebView2, the scene gets the others; verified with posted messages, not with a touch or pen device ([NATIVE_RENDERING_WINDOWS_OVERLAY](NATIVE_RENDERING_WINDOWS_OVERLAY.md#routing-by-regions), #1000)
- The macOS overlay routes inputs by regions (`routeInputs`), with AppKit's public API: the page keeps its gestures, the scene gets the others, even while the page is busy; like the overlay itself it is offered only where the proof passes, which the public API does not allow today ([NATIVE_RENDERING_MACOS_OVERLAY](NATIVE_RENDERING_MACOS_OVERLAY.md#routing-by-regions), #1001)
- The native rendering example orbits and zooms the camera by pointer, wheel, pinch and keyboard over the scene, relayed by its page with Pointer Events ([NATIVE_RENDERING_EXAMPLE](NATIVE_RENDERING_EXAMPLE.md#gestures-over-the-scene), #998)
- One regression page runs on the three surface adapters with real events, beside the scene and over it: HTML keeps its behaviour, and what a session cannot inject (touch, pen, input method, drag and drop, cursor, system accessibility tree) is reported as not run; the adapters' conformance fixture now routes inputs over the published geometry (#999)
- A page drawn over a native scene publishes the regions that are its own (`@webfront/regions`, `RegionChannel`), with a safe fallback to the page when they are missing, stale or out of bounds ([NATIVE_RENDERING](NATIVE_RENDERING.md#regions-published-by-the-page), #997)
- An input router for a page drawn over a native scene: contact ownership, release causes, regions and a bounded queue of the scene's inputs, without any toolkit ([NATIVE_RENDERING](NATIVE_RENDERING.md#input-routing), #996)
- ADR-031 1.2 proposes how inputs are routed between the scene and the page: contact ownership, release causes, interactive regions and a safe fallback ([ADR-031](adr/ADR-031-surface-de-rendu-natif.md), #995)
- `frontend::WKWebViewFrontendWithOptions` gives a `BasicWF` application the options of its WKWebView window, a hidden window among them, as `WebView2FrontendWithOptions` does ([WKWEBVIEW](WKWEBVIEW.md#window-visibility), #942).
- TypeScript declarations of an application's MCP catalogue (`mcp::typeScriptDeclarations`, `Service::declarations`), and a development warning for a tool of the model that announces no `outputSchema`; the served catalogue does not change ([APPLICATION_MCP](APPLICATION_MCP.md#results-for-a-program-as-well-as-for-a-model), #945).
- The `mcp-code` example, a replay of the code mode protocol with the executor (`CodeModeReplay`) and its figures, and a guide to when to enable the tools that run scripts ([APPLICATION_MCP](APPLICATION_MCP.md#when-to-enable-the-tools-that-run-scripts), [CODE_MODE_BASELINE](CODE_MODE_BASELINE.md#results), #952).
- The isolation of the Worker that runs an agent's script, qualified on WebKitGTK, CEF, WKWebView and WebView2 with a witness for each refusal, visible and, where the engine has one, in a hidden window, with its bounds on result, log and calls; the matrix of the engines says what each does not refuse or bound ([PROJECT_STATUS](PROJECT_STATUS.md#scripts-of-an-agent-isolation-by-engine), #951).
- Dictionaries with text keys (`std::map`, `std::unordered_map`) and `std::variant` in the value contract of an application's MCP tools, with their schemas, the TypeScript declarations and the shapes of the views ([BRIDGE_TYPES](BRIDGE_TYPES.md#what-crosses-the-applications-mcp), ADR-030 1.8, #946).
- The tools `code_read`, `code_run` and `code_api` of an application's MCP, activated explicitly and offered by client (`mcp/CodeTools.hpp`, `mcp::Options::offerTool`; [APPLICATION_MCP](APPLICATION_MCP.md#the-tools-that-run-scripts), ADR-032, #950).
- The sandbox of an agent's script (`mcp/CodeView.hpp`), a Worker in a sandboxed frame of a web view relayed by the page, and the choice of the view that runs it from the proof of the view, with a refusal that says nothing ran when there is none (`mcp/CodeRunner.hpp`, [APPLICATION_MCP](APPLICATION_MCP.md#where-an-agents-script-runs), ADR-032, #948, #949).
- Runs of the code mode protocol with two clients and their models, their records, and `--direct` in the `mcp-code` example for the runs without the script tools ([CODE_MODE_BASELINE](CODE_MODE_BASELINE.md#results), #942).
- ADR-032, accepted, lets an application's MCP run an agent's script, which calls the exposed tools, in a Worker inside a sandboxed iframe of a web view, with no other JavaScript engine; nothing bounds the memory of the script, which can cost the application its window ([ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md), #942, #943, #994).
- An optional contract of native rendering surfaces: capabilities with explicit fallbacks, sessions on a host's loop, borrowed surfaces and a test host ([NATIVE_RENDERING](NATIVE_RENDERING.md), ADR-031, #900).
- The path that desktop adapters of native rendering surfaces share: container events, view load plan with content policy and proof, non-blocking attachment and a conformance fixture, with `webfront_link_graphics()` and the opt-in `WEBFRONT_ENABLE_NATIVE_RENDERING` ([NATIVE_RENDERING](NATIVE_RENDERING.md#desktop-adapters), #923).
- An optional example of native rendering: a reproducible Boing Ball scene, commands and telemetry through the bridge, and an engine thread that keeps its lease until the GPU is done ([NATIVE_RENDERING_EXAMPLE](NATIVE_RENDERING_EXAMPLE.md), #924).
- A protocol and a bench to compare presentation paths: traces with production, submission, presentation and display stages, percentiles, missed intervals, input latency, unavailable measures and JSON and CSV exports ([PRESENTATION_MEASURE](PRESENTATION_MEASURE.md), #925).
- A GTK 4 and WebKitGTK 6 window that lends an image sink to native rendering: pixel copy always, DMA-BUF import only once validated on the display, geometry by revision, loss and close handled ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md), #930).
- `WebFrontNativeRendering --window` on Linux: a Vulkan engine ray traces the scene on the GPU and hands the GTK 4 window DMA-BUF images, or pixels as the explicit fallback, beside the page ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md#the-examples-engine-and-window), #930).
- The GTK 4 window can draw the page over the scene (`Layout::overlay`): offered only after a measured proof that the scene shows through the transparent page and that the control is over it, with page input routing, and refused with its reason otherwise ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene), #931).
- `WebFrontNativeRendering --window --mode static-hud` or `animated-hud` on Linux draws the page over the Vulkan scene, falls back to the panel only with `--panel-fallback`, and `--report` gives the cadence of the engine and, on X11, of the window manager's report; pointer, keys, scroll and focus are tested with X events ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md#the-overlay-with-the-real-engine), #931).
- `--size WxH` for the Linux window, and `test/tools/PresentationCampaign.py` to measure the three layouts on a GNOME screen, with the figures of one 60 Hz screen, Wayland and Xwayland ([NATIVE_RENDERING_LINUX](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen), #931). GTK's presentation times on Wayland are estimates and are no longer reported as display times.
- A macOS window with a `CAMetalLayer` beside a WKWebView that lends the layer to native rendering (`cocoaLayer`), with Retina scale, resize, zero size, loss and close during a Metal command handled, and an example engine that presents through Metal ([NATIVE_RENDERING_MACOS](NATIVE_RENDERING_MACOS.md), #928).
- The macOS window measures whether a WKWebView can be drawn over the scene with public API only, refuses the overlay with the measure (the view stays opaque on macOS 27) and keeps the panel as the explicit fallback; a test hook proves the proof on a transparent view ([NATIVE_RENDERING_MACOS_OVERLAY](NATIVE_RENDERING_MACOS_OVERLAY.md), #929).
- A Win32 window with a scene HWND beside a windowed WebView2 that lends the HWND to native rendering (`win32Window`), with per-monitor DPI, resize, zero size, hide, loss and close during a GPU command handled, and an example Vulkan engine that presents through a swapchain ([NATIVE_RENDERING_WINDOWS](NATIVE_RENDERING_WINDOWS.md), #926).
- The Win32 window can draw the page over the scene (`Layout::overlay`, WebView2 composition in a DirectComposition tree): offered only after a measured proof that the scene shows through and a control is over it, with input relayed, else refused with the measure and the panel as fallback ([NATIVE_RENDERING_WINDOWS_OVERLAY](NATIVE_RENDERING_WINDOWS_OVERLAY.md), #927).
- A view a host mounts itself can prove which view it is, and its rights end with its proof ([NATIVE_RENDERING](NATIVE_RENDERING.md#views-and-access), #910).

### Changed

- The test driver gives a window that does not close its own exit status 73 (it was 71, the status of a time limit), keeps the command's output and report, says where the close got to and, on Windows, writes a memory dump (#888)
- The pull-request CI spends less time on Windows and macOS: `McpExposeRejects` checks on Linux only, six more heavy test units compile four to a file, `EmbedDirectoryArguments` configures once and a Windows build stops at its first error (#966).

### Fixed

- `setup_cef_for_target` and `webfront_setup_frontends_for_target` called from a parent project now copy CEF's resource and runtime files instead of copying none (#1016)

### Security

- A script of an agent can no longer stop the application with a deeply nested result, nor report its own failure as a timeout or a lost view: the value nests at most 31 levels and a failure of the script is `webfront.code.script` ([APPLICATION_MCP](APPLICATION_MCP.md#the-tools-that-run-scripts), ADR-032, #942).

## [1.5.1] - 2026-12-11

WebFront 1.5.1 keeps developer environment 1.5.0. The application's MCP gets tools with their own schemas, a notice of
each session that opens and a token the application may choose. No breaking change.

### Added

- A tool of the application's MCP may give its own input and output schemas and exchange JSON text, for values the value contract does not describe ([APPLICATION_MCP](APPLICATION_MCP.md#tools-with-their-own-schemas), #890).
- The application's MCP can tell the application of each session that opens, with the client's declared name, version and chosen headers ([APPLICATION_MCP](APPLICATION_MCP.md#sessions), #891).
- An application may give the token of its MCP, so that a client configured by a file stays configured across restarts ([APPLICATION_MCP](APPLICATION_MCP.md#the-token), #892).

## [1.5.0] - 2026-12-10

WebFront 1.5 ships with developer environment 1.5.0. An application can now serve its own functions to AI hosts over MCP, in
distribution builds too, and show its pages in their conversation as MCP Apps views; the API of these views is frozen.
Windows and `wf` processes start faster. No breaking change.

### Added

- An application can serve its own functions to MCP clients: `webfront::mcp::serve`, `cppFunction` with `mcp::expose` and `app.mcpTool`, in distribution builds too, apart from the developer automation ([APPLICATION_MCP](APPLICATION_MCP.md), #841).
- Tools of the application's MCP may answer later with a `ResultTask`, are stopped by cancellation, delay, session or shutdown, and `setWritesAllowed(false)` refuses writes ([APPLICATION_MCP](APPLICATION_MCP.md#writes), #843).
- `webfront_mcp_view()` builds an MCP Apps view as one document, which the application's MCP serves as a `ui://` resource ([APPLICATION_MCP](APPLICATION_MCP.md#views-mcp-apps), #844).
- A view calls the application with `webFront.ready` and `webFront.cppFunction` as the window does, and reads its host with `webFront.host` ([APPLICATION_MCP](APPLICATION_MCP.md#the-page-of-a-view), #845).
- The `mcp-measure` example shows one measure in the window, to an MCP client and in its view ([APPLICATION_MCP](APPLICATION_MCP.md#example), #846).
- The `McpReferenceHost` browser test runs the `mcp-measure` example on the reference host of the MCP Apps SDK, view and button included ([APPLICATION_MCP](APPLICATION_MCP.md#example), #872).
- `WEBFRONT_STARTUP_TRACE=1` also times the application, the navigation and the page of a WebKitGTK window, and `test/tools/StartupBenchmark.py` measures start-up time and memory ([PERFORMANCE](PERFORMANCE.md), #857).

### Changed

- The MCP listener accepts `Sec-Fetch-Mode: cors`, which the `fetch` of Node.js, hence VS Code, adds to its requests; `Origin` and every other `Sec-Fetch-*` stay refused ([ADR-025](adr/ADR-025-mcp-http-dans-l-application.md), #873).
- ADR-030 is accepted and the API of the MCP Apps views is frozen ([APPLICATION_MCP](APPLICATION_MCP.md#the-frozen-api-of-the-views), #875).
- A developer application unpacks its cached environment once per launch instead of twice, which shortens the start of every `wf` process by 150 to 200 ms ([PERFORMANCE](PERFORMANCE.md#wf-commands-from-a-script), #863).
- A WebKitGTK window in distribution mode probes `bwrap` while its libraries load, which takes about 10 ms off the initialization ([WEBKITGTK](WEBKITGTK.md#startup-and-first-display), #858).

## [1.4.0] - 2026-12-08

WebFront 1.4 ships with developer environment 1.4.0. The bridge carries standard containers and your own structures, streams
values, cancels and times out calls, and can reconnect; `wf dev` replaces modules in place; embedded windows gain menus, tray
icons and global shortcuts; and an application can be installed, packaged, updated and checked for accessibility. It has
breaking changes, in the wire protocol, the content policy and `@webfront/react`; each entry below gives its migration.

### Breaking
- Call and return messages have a 12-byte header: a page and a server of different versions no longer understand each other, so reload a cached `WebFront.js` (#759, ADR-003).
- A framed page gets no bridge and embedded HTML carries a `Content-Security-Policy` limited to the application: list frames in `contentPolicy.framedBridgePaths`, and replace or empty `contentSecurityPolicy` for another origin (#761, ADR-008, `docs/CONTENT_POLICY.md`).
- A type the bridge does not carry (an enumeration, a class of yours, a container of `char`) no longer compiles, where it was silently left out: convert it, or describe a structure (#757, `docs/BRIDGE_TYPES.md`).
- `webFront.list()` accepts numbers, booleans and nested lists, and sends `null` or `undefined` as an absent value instead of throwing: a callback without `std::optional` still rejects with `webfront.malformed` (#757, ADR-003).
- `@webfront/react` 0.2.0 depends on the new `@webfront/store` 0.1.0: update the version in your project and run `wf install` (#767, ADR-010, `docs/STORE.md`).
- A type that converts to `std::string_view` without being a string is no longer written as text by the BDD reports: specialize `webfront::bdd::isString` or `Printer` (#739, `docs/BDD.md`).

### Added
- Pass standard containers, `std::optional`, `std::variant`, `std::expected` and structures described with `webfront::bridge::Struct<T>` through the bridge, and watch them with `app.watch` (#756, #757, ADR-003, `docs/BRIDGE_TYPES.md`).
- Stream typed values to the page with `webfront::Stream<T>` and `cppStream`, and cancel or time-limit calls in both directions (#758, #759, ADR-004, `docs/ASYNC_EXECUTION.md`).
- Reconnect a lost bridge by setting `webFront.reconnect`, and recognize the page in C++ with `ui.pageId()` (#760, ADR-004, `docs/ASYNC_EXECUTION.md`).
- Declare who may call a C++ function with `webfront::callers`; others are refused with `webfront.denied` (#761, ADR-008, `docs/CONTENT_POLICY.md`).
- Check calls both ways with `wf bindings`, `app.expectJsFunction` and `wf check` (#755, #774, ADR-027, `docs/DEVELOPER_ENVIRONMENT.md`).
- `wf dev` replaces modules in place with React Fast Refresh and `import.meta.hot`, and applies a stylesheet change without reloading (#763, ADR-014, `docs/DEVELOPER_ENVIRONMENT.md`).
- Use C++ state stores from any UI library with `@webfront/store`, start one with `wf create store`, and bundle packages that use `#` imports, such as Svelte 5 (#767, ADR-010, `docs/STORE.md`).
- Control embedded windows from C++ and the page: states, position, menus, context menus, notification icon and global shortcuts, with `unsupported` where the toolkit cannot (#764, ADR-020, `docs/FRONTENDS.md`).
- Check accessibility in `wf test` with `toBeAccessible()`, give an agent the page's roles and names over MCP, and use the terminal, inspectors and Life with the keyboard (#768, `docs/ACCESSIBILITY.md`).
- Use `find_package(WebFront)`, vcpkg or Conan, and ship with `webfront_package()` installers, an SPDX bill of materials and a signed updater with rollback (#762, ADR-028, `docs/DISTRIBUTION.md`).
- Show images of the host in the page, with H.264 hardware encoding or JPEG on NVIDIA where available (#769, `docs/IMAGE_STREAMS.md`, `docs/VIDEO.md`).
- Share large images with a WebKitGTK page through shared memory, and ask for GPU buffers with `WindowOptions::hardwareBuffers` (#769, #827, `docs/WEBKITGTK.md`).
- Include the light `webfront/Bridge.hpp` in units that only use the bridge, which then compile in about a third of the time (#766, ADR-029, `docs/BUILD_TIME_STUDY.md`).
- Redirect from a route with `http::redirectReply`, and answer `/` with `app.addRootRoute` (#740, #741, `docs/HTTP_ASSETS.md`, `docs/SPACES.md`).
- `app.bootstrap("developer")` prints the project and data directories it uses (#746, `docs/DEVELOPER_ENVIRONMENT.md`).

### Changed
- HTTP/1.1 connections persist between requests, bounded by `WebFrontConfig::keepAlive`: a client that reads until the connection closes must send `Connection: close` (#765, `docs/HTTP_ASSETS.md`).
- `<webfront/WebFront.hpp>` no longer includes `<regex>`: include it in your own file if you use it (#766, `docs/BUILD_TIME_STUDY.md`).
- The French and Chinese READMEs move to `docs/` (#752).

### Fixed
- A native window loads its page whatever the spelling of an IPv6 `WebFrontConfig::address`, and allowed origins match in any spelling (#831).
- `checkEqual` and `requireEqual` compare a type that merely converts to `std::string_view` with `==`, instead of converting it and throwing (#739, `docs/BDD.md`).

## [1.3.0] - 2026-11-28

WebFront 1.3 ships with developer environment 1.3.0. The developer environment gains inspectors of the running application
(registered functions, browsers and tasks, watches declared with `app.watch`, locked packages, the bridge), which an agent can
also read through MCP; one process can serve several independent users with application spaces, under a sub-path of a site;
a plain interface directory can be embedded from CMake; and the BDD framework splits into lighter headers. It has breaking
changes: Ctrl+C in the terminal, custom frontends that prove their view, the reserved `webfront.inspector.` names and external
tools that write the project; each entry below gives its migration.

### Breaking
- In the developer environment's terminal, Ctrl+C no longer interrupts a command nor clears the line: press Escape (with no text selected) or the terminal's **Stop** button; the interruption is unchanged (exit code 130, `webfront.commands.cancel`, the grace period of scripts, status `interrupted`), its messages say `interrupted` (#721, `docs/DEVELOPER_ENVIRONMENT.md`).
- A custom frontend whose `open()` takes `const ViewLaunch&` declares `static bool providesViewProof()`, `true` when it gives the proof to its view and `false` otherwise, or the developer environment no longer compiles with it: undeclared, its proven view would leave project writes and C++ commands unguarded (#680, ADR-027, `docs/FRONTENDS.md`).
- `cppFunction` (and `Space::cppFunction`) refuses the names starting with `webfront.inspector.`, reserved to the inspectors, with `std::invalid_argument`: rename such a function, and its `webFront.cppFunction(...)` calls in the page, to a name of your own (#680, ADR-027).
- An external tool that writes the project (`webfront.developer.*` writes) or starts terminal commands (`webfront.commands.start`, `cancel`) through the bridge is refused with `webfront.inspector.denied` when the frontend proves its view: run it in that view, use MCP automation, or set `trustLoopbackClients` knowingly (#680, ADR-027, `docs/DEVELOPER_ENVIRONMENT.md`).

### Added
- Copy, paste, cut and select all in the terminal of the developer environment with the system's shortcuts, Ctrl+C/V/X/A (Cmd on macOS), on CEF, WebView2, WebKitGTK, WKWebView and a system browser: they no longer become control characters, and a paste of several lines still runs them one after the other (#721, `docs/DEVELOPER_ENVIRONMENT.md`).
- Open the inspectors from the WebFront tab's menu, floating in the page or detached to a native window: **Functions** (TypeScript signatures, calls, failures, durations; `app.registeredFunctions()` in C++), **Browsers and tasks**, **Packages** (the lock as a tree with `wf why` chains) and **Bridge** (`webFront.ready`, pending calls, rejected Promises) (#680, #681, #683, #684, ADR-027, `docs/DEVELOPER_ENVIRONMENT.md`).
- Declare watches with `app.watch(name, source)`, whose handle removes the watch, and explore them in the **Watches** panel as a tree refreshed while the interface runs, by pages, with a pause and the changed values highlighted; a distribution build registers nothing (#680, #682, #723, ADR-027, `docs/WATCHES.md`).
- Choose how a watch reaches its object (a visitor under your lock, a reference on its executor, a copy, a source owning its state), page a large container with `inspect::PagedSource`, and edit a writable watch (`Visit<T>`) in place, applied only if the target still shows what was displayed (#682, ADR-027, `docs/WATCHES.md`).
- Let an agent read the running application through MCP with the `state` grant (`webfront.state.*`: registered functions, calls to JavaScript, browsers and tasks, watches, read-only) and the locked packages with the `packages` grant (`list`, `why`, `info`, environment 1.2.1 or later) (#685, ADR-027, `docs/DEVELOPING_WITH_AGENTS.md`, `docs/AUTOMATION.md`).
- Embed a plain interface directory (HTML, JavaScript, CSS, vendored files) from CMake with `webfront_embed_directory(app ui CLASS AppUI)`, without the developer environment: the build regenerates the provider when a file changes, and `fs::DocumentRootFirstFSWith<AppUI>` lets a development root serve in front of it (#675, `docs/EMBEDDED_ASSETS.md`).
- Set from the configuration `Referrer-Policy` (`contentPolicy.referrerPolicy`: `"no-referrer"` forbids explicitly that a capability in your URLs leaves in `Referer`), `X-Content-Type-Options: nosniff` (`noSniff`) and the `Cache-Control` of HTML pages (`htmlCacheControl`), on files, route and generated replies unless a reply sets its own (#674, `docs/CONTENT_POLICY.md`).
- Keep a capability carried by your URLs out of WebFront's logs with `app.addSecretPrefix("/s/")`: the segment after the prefix is logged as `*` (`/s/*/index.html`) for files, routes, WebSocket upgrades and their failures, whose error messages are not logged (#673, `docs/HTTP_ASSETS.md`).
- Serve several independent users from one process with application spaces: `app.spaces("/s/", resolver)` gives each `/s/<id>/` its own `cppFunction`s, page handlers, broadcasts and routes (`WebFront::Space`) and tells the application when its last page closes; `ui.path()` gives the path from which a browser opened its bridge (#671, #672, `docs/SPACES.md`).
- Write tests with lighter headers and richer checks: `<webfront/testing/bdd/Core.hpp>` and only the parts a file uses, `checkEqual`/`requireEqual` reporting both operands (`webfront::bdd::Printer` for your types), `approx(v)` with `.epsilon()` and `.margin()`, and a `runEnding` listener called before the summary and the JUnit report (#669, `docs/BDD.md`).
- The test helpers, `webfront_add_jasmine_test` included, export the real `XDG_DATA_HOME` and `XDG_CACHE_HOME` as `WEBFRONT_TEST_REAL_XDG_DATA_HOME` and `WEBFRONT_TEST_REAL_XDG_CACHE_HOME`, so an application under test can keep the throwaway WebKitGTK profile away from the programs it starts ([#664](https://github.com/ambroise-leclerc/WebFront/issues/664), `docs/CONSUMER_TESTING.md`).

### Changed
- Detach and attach an inspector panel with small icons, a frame with an arrow leaving it or entering it, instead of the **Detach** and **Attach** words; their tooltip and accessible name say the action, and a greyed detach icon still says why (#722, `docs/DEVELOPER_ENVIRONMENT.md`).
- `wf test` stopped at its time limit or by an interruption says how far its runner got, in its message and in the report's new `stage`: the last step reached, the spec in progress, and the runner files that never finished loading (#690, `docs/DEVELOPER_ENVIRONMENT.md`).
- Destroying the handle of a watch (`inspect::Watch`) waits for an operation of the inspectors in progress on another thread: destroy it outside every lock its source takes, or declare the watch with the state it owns (#682, ADR-027, `docs/WATCHES.md`).
- `cppFunction` and `Space::cppFunction` take a last, defaulted `std::source_location`, which the inspectors show; existing calls compile unchanged, the explicit `cppFunction<R, Args...>` form included (#681, ADR-027).
- Document the security contract of the application's callbacks: one that writes the project or what the server serves, starts a process or exposes a sensitive state takes the calling `UI` and checks `ui.isLocalClient()`, since WebFront guards only its own functions (#686, ADR-027, `docs/DEVELOPING_WITH_AGENTS.md`).
- `WebFront.js` opens its WebSocket on the directory of the page (`ws://host/dir/` instead of `ws://host`), which tells the server a page's space (#671) and lets an application be deployed under a sub-path of a site (#672).
- A file request whose path holds a control character (`%00`...) is refused with 400, as a `..` already was, and a `+` in its path is a literal `+`, as for the routes, the spaces and `ui.path()`: `/a+b.html` serves `a+b.html`, which `/a%20b.html` no longer shares (#672).

### Fixed
- A client connected to the MCP listener when it closes, because the session closed or the application stopped, and completes its request within a second reads its answer (a closed session says so) instead of a connection reset; a request that arrived just before its peer's two-second deadline is served rather than reset (#720, `docs/AUTOMATION.md`).
- A closed secondary window disconnects at once, its WKWebView page closed explicitly and never suspended while inactive on macOS 14+, its WebView2 page navigated to `about:blank` first, and a WebView2 one opened while the first starts waits for its load (#681, #702, #708, #716, `docs/WKWEBVIEW.md`, `docs/WEBVIEW2.md`).
- A WKWebView page whose web content process ends says why: its memory or CPU limit, the application's request, or a crash of the WebKit engine, which `DeveloperBrowserIntegration-jasmine` met on the macOS runner while esbuild ran in its Worker, instead of only that the process terminated (#706, `docs/WKWEBVIEW.md`).
- `webfront.session` names the native deadline that revoked a session (`revocation`: `operation-deadline` or `startup-deadline`, empty otherwise), and `Session::revokedBy()` gives it in C++: `AutomationMcpWatchdog` no longer fails when the window closes after the deadline, since its host recognised only a reason that the deadline never wrote (#709, `docs/AUTOMATION.md`).
- An invalid content policy (an origin of `bridgeAllowedOrigins` or `navigationAllowedOrigins`, a `referrerPolicy`, a `htmlCacheControl`) throws `std::invalid_argument` before the server binds its port, as documented, instead of an "address already in use" error when that port is taken (#674).
- Browser tests that a loaded runner failed: `CEFLifecycle-navigation-allow-list` counts only the cancellation of its own navigation (#731), `WebFrontBrowserIntegration` on CEF has 120 s and a `wf test` stopped by the driver's limit names the stage it reached (#730), and `DeveloperBrowserIntegration-workspace` gives the relaunched page 60 s to start and to draw its collapsed terminal's prompt (#660, #729).
- Applications started from the terminal of a Snap-packaged editor (VSCodium) now run on WebKitGTK without cleaning the environment by hand; `WEBFRONT_KEEP_SNAP_ENVIRONMENT=1` opts out (#662, `docs/WEBKITGTK.md`).

### Security
- Require an admitted client for developer project writes and native terminal commands when the frontend proves its view (ADR-027, #680).

## [1.2.0] - 2026-11-24

WebFront 1.2 ships with developer environment 1.2.0. The application itself becomes the MCP server that a coding agent drives
(`enableAutomation`), and it can open a second native window, serve HTTPS and run beside other applications on a free port.
It has breaking changes: `WebView2Options` becomes `ViewOptions`, `webfront-agent` is removed and the CEF profile moves; each
entry below gives its migration.

### Breaking
- `WebView2Options` is now `ViewOptions`, shared with WKWebView: `userDataFolder` moves after `launch`, so a positional initialization of `WebView2Options` stops compiling, and so does a designated one that writes `.userDataFolder` before `.contentPolicy`, `.window`, `.visible` or `.launch` (write it last) (#652, `docs/FRONTENDS.md`).
- `webfront/automation/Enable.hpp` no longer compiles with `WEBFRONT_DISTRIBUTION`: gate `enableAutomation` out of the distribution build, as the guide already advised (#632, ADR-025).
- `webfront-agent` is removed with its JSON CLI, MCP on stdio, `--serve`, `--attach`, `--list` and `--print-mcp-config`, as are `WEBFRONT_BUILD_AUTOMATION`, `WEBFRONT_AUTOMATION_FRONTEND` and `webfront_add_agent()`: connect the MCP client to the URL the application prints (#632, ADR-025, `docs/AUTOMATION.md`).
- `AutomationOptions::listen` becomes `directory` and may stay empty (a private directory named after the session is created), `Automation::endpoint()` becomes `directory()`, and the JSON-lines attachment channel (`ChannelServer`, `ChannelClient`) is gone (#632).
- The CEF profile is now `cef_cache/<executable>`, not `cef_cache`: an application starts with an empty profile (localStorage, cookies); to keep the data, move the old contents of `cef_cache` into `cef_cache/<executable>` once (#617, `docs/HOST_INTEGRATION.md`).

### Added
- Open a second native window with `app.openSecondaryWindow(page, WindowOptions)` (WebKitGTK, WKWebView, WebView2; elsewhere `std::logic_error`, which `app.canShowSecondaryWindow()` predicts): it shares the server, the `cppFunction`s, the `jsFunction` subscribers and the view proof of the first window; `app.requestClose(page)` closes it, and closing the first closes the others (#616, `docs/FRONTENDS.md`).
- Write your own scenarios with the public `webfront::bdd` framework: `<webfront/testing/Bdd.hpp>`, the `WebFront::Bdd` target, the installable `WebFrontBdd` package and `webfront_bdd_discover_tests()` (prefix, properties, shards) replace the internal `test/unit/Bdd.hpp` and `bdd_discover_tests`, and follow WebFront's versions (#647, `docs/BDD.md`).
- Configure a stable MCP port and application-supplied Bearer token, or explicitly disable authentication for trusted development (#637, ADR-026, `docs/AUTOMATION.md`).
- Connect an MCP client to the application itself: `enableAutomation(app, {.grants = {...}})` serves MCP over Streamable HTTP on a loopback port of its own, prints its URL and writes a private `mcp.json` with the URL and a session Bearer token, so several applications run side by side with no other program (#632, ADR-025, `docs/AUTOMATION.md`).
- Use a custom network provider with `DeveloperAppWithNetwork`. The `BasicDeveloperApp` alias selects the existing TCP provider (#631).
- Pass the MSVC code analysis on the automation host probe and the discovery directory of `Enable.hpp` (C6031, C6244), which stopped the Windows desktop job of a dispatch or pull request at its build (#638).
- Serve HTTPS and WSS with the optional header-only TLS 1.3 listener and reload its PEM identity after renewal (#631, `docs/TLS.md`).
- Start an application with no port setting when `9002` is taken: an empty `WebFrontConfig::port` falls back to a free port, a chosen port is never replaced, and CEF and WebKitGTK give each live instance its own profile directory (#617, `docs/HOST_INTEGRATION.md`).
- Start several applications side by side: the default port follows `WEBFRONT_PORT` (a number from 0 to 65535, `0` asks for a free port, `9002` remains the default), the examples take `--port`, the server announces the port really bound, and a failed bind names the address, the port and the cause (#617, `docs/HOST_INTEGRATION.md`).

### Fixed
- Check the leftover STA of a WebView2 window only after a page that ran to its end, not after one that closes the window on a load failure: the runtime can keep a COM initialization of its own then, in about one `show()` in 500 under load, and the limit is documented with its measurements (#638, `docs/PROJECT_STATUS.md`).
- Refuse every `Sec-Fetch-*` request header on the MCP listener, including `Sec-Fetch-Dest`, in both authenticated and unauthenticated modes (#637).

## [1.1.1] - 2026-11-20

WebFront 1.1.1 ships with developer environment 1.0.1. It repairs the desktop CI jobs that the 1.1.0 release exposed (a Windows
code-analysis error in the PTY, a macOS socket option error) and removes the GCC 13 warnings. No breaking change.

### Added
- Run the MSVC code analysis in a pull request into `develop` that changes Windows code, and list the reruns each job needed before going green with `FlakeReport.py --days` (#628, `docs/TEST_TIERS.md`, `docs/TEST_PERFORMANCE.md`).

### Fixed
- Pass the compiler analysis on the Windows pseudoterminal when it cannot prove the attribute list non-null (C6387), stop a unit test from opening the developer's real browser (the directory of its replacement opener was removed before the shell found it), and keep an accepted connection whose `TCP_NODELAY` the system refuses, as macOS does after a reset (#628).

## [1.1.0] - 2026-11-20

WebFront 1.1 ships with developer environment 1.0.1. It adds POST routes with a bounded body, application-selected programs
in a native pseudoterminal, and a faster, less flashy start of the native windows. No breaking change.

### Added
- Answer `POST` on a dynamic route that opts in with `http::RouteOptions::postBodyLimit`: the body, bounded by `Content-Length`, reaches the handler as `RouteRequest::body`; `Response::accepted` (202) and `Response::unauthorized` (401) have their reason phrases (#619, `docs/HTTP_ASSETS.md`).
- CEF supports `WindowOptions::background` and shows its window when the first document has loaded or after one second (#611, `docs/FRONTENDS.md`).
- Print a hint on standard error when the development file system serves a stylesheet whose `font-family` lists four or more costly families (#611, `docs/WEBKITGTK.md`).
- Run the start-up time of the native windows, cold and warm (cold is fully cold on Linux only), as `<Frontend>StartupTime-cold` and `-warm` (label `startup`) with generous limits, timed from the start of the program so that the frontend's initialization counts (#611, `docs/WEBKITGTK.md`).
- Run application-selected programs in a native pseudoterminal with an optional xterm.js page adapter and replay across reloads (#613, `docs/PTY.md`).
- Skip GStreamer's initialization, and its plugin scan, in WebKitGTK for an application whose pages never use audio or video, with `WindowOptions::media = false`; the default keeps media (#611, `docs/WEBKITGTK.md`).
- WKWebView supports `WindowOptions::background`, translucent colours included, and `WEBFRONT_STARTUP_TRACE=1` (#611, `docs/WKWEBVIEW.md`).
- WebView2 supports `WindowOptions::background` and `WEBFRONT_STARTUP_TRACE=1` (#611, `docs/WEBVIEW2.md`).
- Choose the colour of the WebKitGTK view under the page with `WindowOptions::background` (WebKitGTK; the other embedded frontends are listed here), and read the start-up milestones of a WebKitGTK view with `WEBFRONT_STARTUP_TRACE=1` (#611, `docs/WEBKITGTK.md`).

### Changed
- The whole C++ code base is reformatted with `clang-format` and every source starts with a normalized header (SPDX, author, creation date, role, thread and allocation model, reading hint); CI checks both (`SourceHeaders` case, `.github/workflows/SourceFormat.yml`), and `.git-blame-ignore-revs` skips the reformatting in `git blame` (#653, `.github/CONTRIBUTING.md`).
- WebKitGTK takes a `startupTimeout` (30 s by default), and WebView2 refuses a secondary window once the first one closed, even for a page already open (#652).
- Open every native window from one `ViewOptions` (`WKWebViewOptions` and `WebView2Options` are aliases), whose test injections reach the secondary windows too (#652, `docs/FRONTENDS.md`).
- Write a native frontend from shared headers: `EmbeddedFrontend` (facade and every `open()` overload), `WindowRegistry`/`InterfaceSession`, `StartupTrace` and `Presentation`, tested on Linux with fake windows (#652, `docs/FRONTENDS.md`).
- Reveal the WKWebView window when the document has loaded or after one second (#611, `docs/WKWEBVIEW.md`).
- Reveal the WebView2 window after the first frame or one second (#611, `docs/WEBVIEW2.md`).
- Show the WebKitGTK window when the page reports its first frame, or when a one-second timer fires, even if the page has not painted, instead of at once; the embedded pages, the starter and the examples use the cheap `sans-serif` and `monospace` font stacks (#611, `docs/WEBKITGTK.md`).

### Fixed
- Accept HTTP request headers with optional spaces or tabs after the colon, tabs in values, and empty values (#621).
- Read an obsolete line fold in a request header as one space (RFC 9112, section 5.2), not as the two lines glued together: a `Content-Length` folded as `1` and `0` was read as `10` (#619).
- Keep the input focus of the developer terminal after a click on the page around it (title, notice, blank areas) while the terminal has the window, selection and controls excepted (#608).
- Remove the white flash of an embedded view between the developer environment's bootstrap page and the project's page, by giving the window the environment's dark colour (`#141821`) when the application sets none; on macOS the view then no longer paints its own white behind it (#611, `docs/WKWEBVIEW.md`).
- Select detected GPU architectures supported by nvcc by default for the host-loop CUDA renderer (`docs/HOST_LOOP_EXAMPLE.md`).

## [1.0.0] - 2026-11-17

WebFront 1.0 ships with developer environment 1.0.0. This release adds host-loop integration, developer tools and
platform qualification; see the breaking changes below when upgrading.

### Breaking
- WebKitGTK defaults to development mode with its sandbox disabled; packaged applications must select `WEBFRONT_DISTRIBUTION=ON` or `webfront_use_distribution(target)` to require it, independently of Debug/Release (#596, `docs/WEBKITGTK.md`).
- Reserve more command names for the terminal: an application command named `ls`, `cat`, `tree`, `mounts`, `cd`, `pwd`, `cp`, `mv`, `rm`, `mkdir`, `rmdir`, `touch`, `edit`, `find`, `grep`, `head`, `tail`, `less`, `stat`, `du` or `df` is now refused by `webfront::Commands::add` and must be renamed (#575, ADR-023).

### Added
- Capture numbered PNG sequences with a fixed simulation clock using `WebFrontHostLoop --capture-frames`; `--capture-demo` hides statistics and switches materials continuously. Illustrate the bilingual README with the CUDA checkered ball followed by illuminated glass (#602, `docs/HOST_LOOP_EXAMPLE.md`).

- Qualify real X11 Canvas/WebGL presentation on NVIDIA EGL, the GNOME file portal and fullscreen Life React on Orin Nano Super; retain captures, an EGL diagnostic and the limits of nested Wayland testing (#528, `docs/JETSON.md`).
- Add an isolated, low-priority Jetson Orin hardware workflow with persistent caches, complete CEF-off tests, WebKitGTK integration, required CUDA regression and workflow security checks (#529, `docs/JETSON_RUNNER.md`).
- Turn the `WebFrontHostLoop` example into a ray-traced Boing Ball computed by the host's own loop on the CPU or with an optional CUDA unit, shown full-window by an embedded page that receives at most one image at a time; a glass ball with coloured beams is the workload that separates the two engines. Measured on a Jetson Orin Nano (#530, `docs/HOST_LOOP_EXAMPLE.md`).
- Generate a per-executable AppArmor profile for application packaging with `webfront_generate_webkitgtk_profile`; select the distribution policy per target with `webfront_use_distribution`, without adding a runtime (#596, `docs/WEBKITGTK.md`).
- Look at the project from the terminal with `ls`, `cat`, `tree` and `mounts` (read-only), and at the installed packages with `wf list --tree`, `wf why <package>` and `wf info <package>`; a `wf` command typed without its prefix answers with the line to type. The `wf` prefix stays (#575, ADR-023, `docs/DEVELOPER_ENVIRONMENT.md`).
- Add WebFront to an application that keeps its own loop: `app.start()` opens the system browser and returns at once, `app.requestClose()` ends an embedded window's `show()` from any thread, and `webfront::UIThread<App>` runs an application on a secondary thread where the frontend allows it (WebView2). New `WebFrontHostLoop` example (#567, `docs/HOST_INTEGRATION.md`, ADR-007).
- Tell an agent at first contact how an application is developed (C++ with a TypeScript/TSX interface in `ui/`, `wf dev`) and that it can run `wf` itself in JSON or MCP: a README section before the tutorial, `webfront_write_agent_guide()`, and notices at configuration, in the terminal and at startup (#561, `docs/DEVELOPING_WITH_AGENTS.md`).
- Add the `app` starter (`wf create app`: a minimal TypeScript interface without dependency), `wf help <command>` and `wf help agents`, and make a missing manifest, a missing entry and an unknown starter answer with the next steps. Environment 0.9.2 (#561, `docs/DEVELOPER_ENVIRONMENT.md`).
- Build and test with GCC 13 on a hosted Linux aarch64 runner in the weekly and `master` checks (`gcc13-arm64`), and let `setup-cmake` install CMake on aarch64 (#548, `docs/TEST_TIERS.md`).

### Changed

- Launch the developer environment from its verified cache without rewriting it while its published files match the archive: a `wf` command of the tests starts in 1.6 s instead of 2.5 s (#570, `docs/DEVELOPER_ENVIRONMENT.md`).
- Replace Catch2 with `test/unit/Bdd.hpp`, a single-header BDD framework: scenarios are `Scenario` objects whose `given`/`when`/`then` sections are lambdas, checked with `require`/`check`. The tests no longer download or compile Catch2; `tests` takes `--exact`, `--list`, `--junit` and the former filters, order and shard options (ADR-012, `docs/TEST_TIERS.md`).
- Wait for asynchronous states in unit tests with `requireEventually`, `checkEventually`, `requireReady` and `checkReady` of `Bdd.hpp`, which report the delay and the time waited and replace nine local helpers; `WEBFRONT_TEST_TIMEOUT_FACTOR` lengthens the delays of a slow job (#582, `docs/TEST_TIERS.md`, ADR-012).
- Run each developer integration part and each wf command of the tests in a process of its own again: the shared windows of #544 and #556 made the driver cases about a third slower on Windows and failed more often. Remove the timing analysis tools and their CI steps, and repeat the desktop suite through one path, with `desktop_passes` on a manual dispatch (#570, `docs/TEST_PERFORMANCE.md`).
- Close the test driver's window with `requestClose()` instead of asking the page: a spec that blocks the page now ends with the driver's timeout report instead of a forced exit (#570).
- Keep the configure downloads of the tests (bootstrap environment, test registry, jasmine-core) once per machine, in `WEBFRONT_DOWNLOAD_CACHE`, and try a failed download three times: a new build tree links the verified archives instead of downloading them again (#570, `docs/DEVELOPER_ENVIRONMENT.md`).
- Declare GCC 13 as the best-effort S2 minimum for the library and examples, document the GCC 14 exit clause and qualified Clang scope, and add GCC 13 ASan/UBSan fast tests (#525, ADR-022).

- Open the developer page on the interface, over the whole window, once the project has a preview; the terminal moves to a floating, movable window behind a tab on the right edge that shows the session's state, and keeps its session when collapsed. Its shortcut is F9, or the manifest's new optional `developer.terminalShortcut`. Introduced in environment 0.9.1 (#539, `docs/DEVELOPER_ENVIRONMENT.md`).
- Make the default test build the quick one: the heavy unit tests compile four to a file, the MSVC code analysis and the reproducibility proofs are off unless `-DWEBFRONT_MSVC_ANALYZE=ON` or `-DWEBFRONT_TEST_REPRODUCIBILITY=ON` asks for them. The CI passes every option explicitly and checks what it checked before (#546).

### Fixed
- Build the host-loop capture example with AppleClang when ignoring the frame number (#602, `docs/HOST_LOOP_EXAMPLE.md`).
- Deduplicate the host-loop example's frame requests through rendering until each delivery starts, and expose its status messages to assistive technologies (#599, `docs/HOST_LOOP_EXAMPLE.md`).
- Make the host-loop example reject `--capture` without a native window or with `--benchmark`, and return a failure when the capture cannot be saved or the window closes before it completes (#599, `docs/HOST_LOOP_EXAMPLE.md`).
- Enforce the WebKitGTK distribution policy across translation units and inherited environments; bound launcher checks and restore the development opt-out before callbacks or system-browser fallback (#596, `docs/WEBKITGTK.md`).
- On Windows, a slow HTTP client no longer blocks the publication of developer resources, and removing a log sink no longer returns while one of its callbacks is still running (#542, `docs/validation/ci-flakes-542.md`).
- The Linux interface loop shuts down without leaving work behind, and the automation deadlines are decided consistently when a window is ready at the moment its startup expires. The ThreadSanitizer job no longer needs its GLib suppression (#542, `docs/validation/ci-flakes-542.md`).
- `WebView2Lifecycle-native-early-close` no longer fails under load: the COM initialization that the WebView2 runtime keeps after a window closed during its startup is a documented limit, and the frontend's own apartment has a unit test (#564, #570, `docs/PROJECT_STATUS.md`).

- Restore the terminal prompt with exit code 1 when `wf dev` starts without a project or a selectable entry; compilation errors still keep watching for edits. Environment 0.9.2 (#560).
- Read all six developer integration reports in CTest after a part fails, and keep the successful parts' dependent tests runnable, also when the session's native deadline ends it (#556).
- On Windows, `wf install`, `wf build` and `wf test` no longer fail with `rename: Access is denied` while another process, such as an antivirus scan, still reads the files just written: the developer store tries the rename again for up to 635 ms; `wf test` also empties the directory of an interrupted run (#542).

- Build with `-DWEBFRONT_EMBED_CEF=ON` on Linux aarch64 instead of failing on `-m64`, and cross-compile CEF: WebFront pins CEF 156.0.28, whose package selects the archive and `PROJECT_ARCH` from the target (#523).


## [0.9.0] - 2026-11-10

Last minor revision before 1.0, with the developer environment at the same number. It lays the groundwork for the
system services of [ADR-020](adr/README.md): confined writable storage, native window access, an interface-thread executor,
ranged and dynamic HTTP routes. **One migration:** libraries and developer environments older than 0.6.5 must be rebuilt,
because they pin a distribution address that no longer bootstraps. Developer environment 0.9.0 is the first one published
by the `release-developer` workflow.

### Breaking

- Rebuild libraries and developer environments older than 0.6.5 against current sources: they pin the former distribution address, which redirects to `https://dist.webfront.fr/` without the CORS headers a browser needs, so `bootstrap("developer")` no longer starts (#478, ADR-021).

### Added

- Send long strings, homogeneous lists of strings, tuples, typed arrays and bitsets through the bridge, raise typed errors with application codes, and let a `cppFunction` callback return a `webfront::ResultTask<R>` or another sender (#456–#459, ADR-003, `docs/ASYNC_EXECUTION.md`).
- Add `fs::Storage`, `fs::NativeStorage` and `fs::MemoryStorage`: writable storage confined to declared roots, with atomic commits (#460, ADR-002).
- Add `frontend::NativeWindow` and `UI::nativeWindow()`: typed access to the native window of an embedded view (#463, ADR-020).
- Add `frontend::UIExecutor` and `BasicWF::uiExecutor()`: a sender that completes on the interface thread, for every frontend (#462, ADR-007).
- Add `BrowserWithUILoopFrontend`: the system browser with an optional minimal interface loop (#462).
- Add `app.addRoute(prefix, handler)`: dynamic `GET`/`HEAD` routes with streamed bodies (#454).
- Add `Range` support (`206`, `416`) for files of known size (#455).
- Add `app.addReadRoute`, `ui.grantRead` and `webFront.bound`: HTTP reads bound to one browser client (#469, ADR-020).
- Add `UI::isEmbeddedView()` and `UI::isLocalClient()`: a connection proves it comes from the embedded view (#453, ADR-020).
- Support `alert`, `confirm` and `prompt` in WKWebView, and `<input type="file">` and downloads in the embedded frontends (#451, #452).
- Add `webfront::automation::enableAutomation(app, options)`, `webfront-agent --list`, `--print-mcp-config` and the `call` operation, to drive an application's own window (#501, ADR-019).
- Add the `@webfront/services` package skeleton and `wf run services-package` (#461, ADR-010).
- Add the `release-developer` workflow that builds, tags and publishes the developer environment (#482, ADR-021).

### Changed

- Serve the developer distribution from `https://dist.webfront.fr/` (#478, ADR-021), as the breaking entry above explains.
- Stream unencoded files of known size instead of loading them whole (#454).
- Make `wf run pin` fail when the pinned URL leaves `baseUrl`'s origin, redirects or lacks CORS (#482).
- Make `wf check` without a `tsconfig.json` root the project's own `.d.ts`, `.d.mts` and `.d.cts` files (#501).
- Make `safeRelativePath` refuse the device names Windows reserves, and names ending with a dot or a space (#460).
- Diagnose asynchronous media and file-services specs before Jasmine's generic timeout (#504).

### Fixed

- Stop `Server::drain()` and `shutdown()` from throwing `std::logic_error` while a route handler is running (#469).
- Build the unit tests with GCC 16.1 and make the native storage tests independent of the umask (#517).

### Security

- Refuse a read grant to any connection that is not the embedded view, unless `WebFrontConfig::remoteFileTransport` declares the transport (#469, ADR-020).
- Refuse a root or directory that another POSIX user could move (`unsafeDirectory`), and a link or reparse point inside a storage root (#460, ADR-002).

## [0.8.0] - 2026-11-01

Automation, consumer tests and embedded engines. **No breaking change.**

### Added

- Add `PROGRAMS` and `webFrontHost.run(...)` to run authorized native programs from the specs of `webfront_add_jasmine_test` (#445).
- Add `makeTemp`, `withTemp`, `writeFile` and `readFile`: private temporary spaces for those specs (#445).
- Add `webFrontCapture.screenshot(name)` and `record(name, options)`: PNG captures of the web view (#468).
- Add `webfront::embeddedFrontendAvailable` and `webfront::EmbeddedWebFront`, usable without consumer-side macros (#467).
- Make `init`, `create`, `install`, `restore` and `embed` available to `webfront-agent`, each behind its own `--allow` grant (#466).

### Changed

- Fail at startup when an older environment is granted an operation it lacks, naming the operation (#466).

## [0.7.0] - 2026-10-31

Test and CI housekeeping, with one **breaking** change to CMake option names.

### Breaking

- Prefix WebFront's test, fuzzing, coverage and sanitizer CMake options with `WEBFRONT_`, for example `WEBFRONT_ENABLE_TESTING`. Unprefixed names and old cache entries no longer configure WebFront (#412).

### Changed

- Cut pull-request CI time: four-file unity batches, no example or MSVC analysis on pull requests into `develop` (#435, `docs/BUILD_TIME_STUDY.md`).
- Include `developer_integration` in the documented Linux CEF build commands (#434).

### Fixed

- Remove the Windows agent's native profile after a forced exit (#439).

## [0.6.0] - 2026-10-31

Release of the DOM, forms, React and automation layers, with **two breaking changes** to the C++ API: values of `UI`,
`JsFunction` and `JsFunctionSender` can no longer be built by hand, and `BasicWF` is no longer copyable or movable.
The largest version of the pre-1.0 series, condensed from 49 entries.

### Breaking

- Use the `UI` that `onUIStarted`, `subscribeUIStarted` or a callback hands over instead of constructing `UI`, `JsFunction` or `JsFunctionSender` yourself: their public constructors take the connection generation as an extra argument (#428).
- Do not copy or move a `BasicWF`: it is now non-copyable and non-movable, which the pointer held by `UI` requires (#400).

### Added

- Add `ui.document()`: per-browser DOM islands with batched writes and awaitable events (#380, #381, #384, `docs/DOM.md`).
- Add type descriptors and generated forms and inspectors, with an optional C++26 reflection layer (#383, `docs/FORMS.md`).
- Add the `@webfront/react` adapter: coalesced C++ stores and `Island` (#382, `docs/REACT.md`).
- Add `app.broadcast(name, options)(...)` and `app.forEachUI(function)` to reach every browser (#401).
- Add `webfront-agent`, local automation of the developer window through stdio MCP and a JSON CLI (#403, ADR-019, `docs/AUTOMATION.md`).
- Add consumer Jasmine/CTest integration with `webfront_add_jasmine_test` (#402, `docs/CONSUMER_TESTING.md`).
- Add `frontend::nativeWebViewAvailable` and `frontend::NativeOrBrowserFrontend` (#398).
- Take the native window's title and initial size from `WebFrontConfig::window`.
- License WebFront under Apache-2.0 OR CECILL-B, at the recipient's option.

### Changed

- Make `BasicUI` (`UI`) an assignable value type that holds a pointer to the application (#400).
- Enable native-window detection by default for `add_subdirectory` and CPM consumers (#397).

### Fixed

- Reject a stale `UI` after its connection identifier is reused: calls are dropped and typed calls fail (#428).
- Keep automation shutdown and cleanup reliable on Windows and under load (#416, #439).

## [0.5.0] - 2026-10-26

The developer environment becomes a complete, standalone `wf` toolchain, and the library moves under `include/webfront/`.
Three **breaking** changes. Condensed from 62 entries.

### Breaking

- Include headers as `<webfront/WebFront.hpp>`, `<webfront/http/...>` and so on. The former spellings are removed with no redirect headers (ADR-016).
- Replace `BasicWF::getLink(id)` with `findLink(id)`, which shares the link and is null once the browser is gone.
- Remove `webfront::Terminal`, `terminal::Shell`, `ToolManager` and the related filesystems; use the developer environment's terminal and `webfront::Commands` (#313).

### Added

- Add `wf run`, `exec`, `check`, `test`, `build`, `dev` and `restore`, and the `webfront.project.json` manifest and lock (#308–#310, `docs/DEVELOPER_ENVIRONMENT.md`).
- Add `webfront-wf`, the non-interactive driver, so tests, regeneration and CI need no JavaScript runtime or package manager (#318, #321).
- Make the developer environment build itself (#315).

### Changed

- Guard the minimal core's embedded assets with `MinimalCoreAssets` (#314, ADR-016).
- Run the browser integration suite through `wf test` (#311).
- Remove vendored `third_party/` sources and the retired PI starter (#319).

### Fixed

- Report a browser's disconnection and release its connection (`WebLink` emits `closed` once).
- Stop the bridge encoder from writing diagnostics on every message (#363).

## [0.4.0] - 2026-10-21

Repository and CI reorganisation. **No new library functionality, no breaking change.**

### Changed

- Move the public examples to `examples/`, keeping Hello World and Game of Life.
- Rework the README around a minimal Hello World and a step-by-step developer walkthrough.
- Combine per-change CI into three native desktop jobs; extended CEF, sanitizer and fuzz checks run weekly.

## [0.3.0] - 2026-10-21

Coroutines and the opt-in developer environment. One **breaking** change to the low-level API.

### Breaking

- Pass an external `networking::TaskScope&` to the low-level `WebSocket::create` and `WebLink` constructors, and drain it before releasing their dependencies. Server shutdown now joins a counting scope.

### Added

- Add `std::bitset<N>` arguments and results, packed as `Uint8Array`.
- Add `NativeApp::bootstrap("developer")`, the opt-in developer environment.
- Add `webfront::Task`, `app.spawn(task)` and `ui.spawn(task)` for application-owned coroutines.
- Add `ui.jsFunctionSender<R>(name)(...)`, a lazy sender cancellable through its receiver's stop token.

### Changed

- Fail decoding when a bridge integer is out of the requested C++ range, instead of invoking undefined behavior.

[Unreleased]: https://github.com/BareNative/WebFront/compare/v1.5.1...HEAD
[1.5.1]: https://github.com/BareNative/WebFront/compare/v1.5.0...v1.5.1
[1.5.0]: https://github.com/BareNative/WebFront/compare/v1.4.0...v1.5.0
[1.4.0]: https://github.com/BareNative/WebFront/compare/v1.3.0...v1.4.0
[1.3.0]: https://github.com/ambroise-leclerc/WebFront/compare/v1.2.0...v1.3.0
[1.2.0]: https://github.com/ambroise-leclerc/WebFront/compare/v1.1.1...v1.2.0
[1.1.1]: https://github.com/ambroise-leclerc/WebFront/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/ambroise-leclerc/WebFront/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.9.0...v1.0.0
[0.9.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.8.0...v0.9.0
[0.8.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.7.0...v0.8.0
[0.7.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/ambroise-leclerc/WebFront/compare/v0.2.0...v0.3.0
