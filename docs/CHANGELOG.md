# Changelog

All notable changes to WebFront, newest first. The format follows [Keep a Changelog](https://keepachangelog.com/) and
[Common Changelog](https://common-changelog.org/); see [Changelog format](../.github/CONTRIBUTING.md#changelog-format).

Each version opens with a short summary, then lists `Breaking`, `Added`, `Changed`, `Fixed` and `Security` entries
(empty categories are omitted). An entry is one line that says what changes for you and ends with its references.
Mechanisms, error codes and platform details live in the cited ADR, guide or pull request. The earlier, detailed text of
these entries stays in the GitHub releases and the Git history.

## Unreleased

`webfront-wf` provides every page-side package of WebFront by default.

### Breaking

- An application that listens beyond the loopback declares it with `WebFrontConfig::exposure` (public origins, clients, transport), and is refused at construction otherwise ([network exposure](NETWORK_EXPOSURE.md), #498, [ADR-035](adr/ADR-035-exposition-au-reseau.md))
- A server answers only its own names: list a local name of yours in `contentPolicy.bridgeAllowedOrigins`, or the public one of a reverse proxy in `exposure.publicOrigins`; any other `Host` gets 421, which stops DNS rebinding ([network exposure](NETWORK_EXPOSURE.md#the-host-of-a-request), #498)

### Added

- An application reached from other machines can admit only the browsers that opened an address it drew, good for one use, and revoke them: `webfront::Pairing` with `ClientAdmission::pairing` ([network exposure](NETWORK_EXPOSURE.md#pairing-the-browsers), #498, [ADR-035](adr/ADR-035-exposition-au-reseau.md))
- The image stream example with `--vision` draws the results of a detector, sent as a typed array, over the image they were computed from ([images](IMAGE_STREAMS.md#results-of-a-detector-over-the-image), #498)
- A unit that includes only `webfront/Bridge.hpp` registers the functions of a space (`webfront::bridgeFunctions(space)`) and reads `BridgeUI::pendingWrites()`, so that one compiled bridge serves the application and its spaces ([ADR-029](adr/ADR-029-en-tete-leger-du-bridge.md), #1358)
- `frontend::HeadlessFrontend` serves without a window, for a device without a screen: `show()` prints the address and returns at `requestClose()`; as the fallback of `NativeOrBrowserFrontendFor`, one application takes a window where one can open ([frontends](FRONTENDS.md#serving-without-a-screen), #498)
- `WebFrontConfig::deferFrontend` leaves the engine to the first `show()`: an application with a native window can serve without it, and without a graphical session, so a program that falls back to a browser compiles one application type ([frontends](FRONTENDS.md#one-application-type-with-or-without-its-window), #1359)
- The CI job `footprint` fails when the smallest window grows over its recorded size or memory on Linux x86-64 ([footprint](PERFORMANCE.md), #498)
- The scene window holds the regions of its page (`scene::Regions`, `Options::regions`), and `runUntilClosed()` takes a `std::stop_token`; `UIExecutor::scheduleAfter()` defers a work on the interface loop and `postToUIThread()` posts one without waiting ([one window](NATIVE_RENDERING.md#regions-work-on-the-loop-and-closing), #1244)
- The native rendering example measures its four modes on Windows (`--report --mode`), also on a monitor turned upright; at 120 Hz it displayed 120 frames a second in each ([campaign](NATIVE_RENDERING_WINDOWS.md#campaign-at-120-hz), #932)
- `--change-screen` measures the native rendering example while its window visits another screen, on [Windows](NATIVE_RENDERING_WINDOWS.md#measuring-the-window), [macOS](NATIVE_RENDERING_MACOS.md#measuring-the-window) and [Linux](NATIVE_RENDERING_LINUX.md#between-two-screens), where it ran between a 60 Hz and a 120 Hz screen (#932)
- The input latency of the three routing paths is measured on Windows too, to the composed desktop, with injected presses: under 1 ms to reach the engine without the page, 12 to 14 ms through a free page at p50 ([INPUT_ROUTING_MEASURE](INPUT_ROUTING_MEASURE.md#on-windows), #1265)
- A windowless CEF view lends its images to a Metal engine on macOS (`Composition::uiTexture`, an IOSurface), and `WebFrontNativeInterface` composes them with the scene there; one Apple M2 ([shared images](NATIVE_RENDERING.md#shared-images-by-system-and-api), #1074)
- A windowless CEF view runs on Windows, and lends its images as D3D11 textures (`Composition::uiTexture`) to a Vulkan engine on the same adapter, as `WebFrontNativeInterface` shows; one GeForce RTX 4060 Ti and one Intel Iris Plus 655 ([shared images](NATIVE_RENDERING.md#shared-images-by-system-and-api), #1073)

### Changed

- The `wf` commands that build in the same page share one compiler Worker instead of compiling esbuild again for each ([type checking and builds](DEVELOPER_ENVIRONMENT.md#type-checking-wf-check), #1295)
- The constructor `WebFront(port, documentRoot)`, which listens on every interface, is deprecated: pass a `WebFrontConfig` ([network exposure](NETWORK_EXPOSURE.md#the-former-constructor), #498)
- A debug build opens the cached developer environment about twice as fast (#1295)
- A page that gives up on H.264 says in its console at which image, after how long, and what its decoder held ([video](VIDEO.md#showing-it-in-the-page), #1295)
- A pull request into `develop` runs the iOS and Android CI jobs only when it changes what they compile or run; a push to `develop` runs them all ([test tiers](TEST_TIERS.md#mobile-jobs), #966)
- A pull request into `develop` that changes the bridge or the CEF frontend runs the CEF browser integration by itself, and the sanitizers when it changes the bridge, the server or the network, with no manual dispatch ([test tiers](TEST_TIERS.md#advanced-checks), #966)
- A pull request into `develop` runs the automation session cases (`AutomationMcpWindow`, `AutomationStableMcp`, `AutomationConsumerWindow`, `AutomationSdkWindow`) on Linux only, unless it changes the automation, MCP or frontend headers; `AutomationMcpWatchdog` stays on the three systems ([test tiers](TEST_TIERS.md#what-one-system-is-enough-for), #966)
- A pull request into `develop` that changes only documents runs the fast tier alone on Windows and macOS; Linux keeps its whole standard tier, with the checks that read the documents ([test tiers](TEST_TIERS.md#a-pull-request-of-documents-only), #966)
- The MSVC code analysis of a pull request into `develop` runs in its own CI job, beside the Windows one, whose tests no longer wait 11 to 21 minutes for it ([study](BUILD_TIME_STUDY.md#windows-the-analysis-of-a-pull-request-1273), #966)
- A pull request into `develop` compiles and tests Windows in three parallel CI jobs: the unit tests, the browser tests and the native scenes ([study](BUILD_TIME_STUDY.md#windows-a-pull-request-in-three-jobs-966), #966)
- `webfront-wf` and `webfront_embed_project()` run developer environment 1.7.1 by default instead of 1.5.1: every page-side package is provided by name without `--environment sources`, and `wf embed --check` works ([packages](DEVELOPER_ENVIRONMENT.md#the-packages-wf-provides), #1222)

### Fixed

- WebKitGTK no longer waits for the sandbox probe it abandons, on a system where `posix_spawn` returns before the new process has its group, as under QEMU (#498)
- On Windows, `NativeOrBrowserFrontend` opens the system browser when the WebView2 runtime is not installed or not compiled in: `initialize()` reports it, before the server starts, and constructing the application then throws as on Linux and macOS ([frontends](FRONTENDS.md#native-window-with-browser-fallback), #1359)
- WebKitGTK reports a missing display each time: GTK answers a second initialization in the same process as if it had one, and the window then crashed (#1359)
- `@webfront/regions` no longer publishes, for an instant, a panel near the start of a slide that just ended: WebKit places it there when the page was busy (#1295)
- An application whose file provider always throws compiles again with Visual Studio 2022 when its warnings are errors: `HTTPServer.hpp` had unreachable code there (C4702, #1247)
- On macOS, a discreet window (`ViewOptions::discreet`) stays drawn under a video that another application plays in full screen: its page was suspended there ([window visibility](WKWEBVIEW.md#window-visibility), #1295)
- On macOS, the page of a hidden window (`visible = false`) no longer runs at the background priority of the system, where a busy machine could leave it unanswered for tens of seconds ([window visibility](WKWEBVIEW.md#window-visibility), #1295)
- Several CEF programs of one directory build in parallel on Windows: each copied CEF's files there at the same time, and a build could fail with "Error copying directory" (#1073)
- CEF on macOS is no longer unloaded once `webfront::cef::initialize()` returns, nor loaded twice in some subprocesses, and a windowless view understands keys given by their Windows code only (#1074)
- On Android a page reads a range that starts past the first byte, which failed, so a video can be sought; the answer to a `HEAD` gives its length (#1079)
- A file provider that may wait, the document root and the developer environment's published files among them, is opened and read off the server's thread: a slow disk no longer holds the bridge or the embedded resources. An application's own provider asks for it with `opensMayWait()` ([provider threads](HTTP_ASSETS.md#provider-threads), #1247)
- `BundleInputsFresh` no longer advises to rebuild the bundles in an old Windows checkout whose files only have CRLF line endings: it names them and the command that restores them (#1275)
- On Windows, `webfront_bdd_discover_tests()` keeps the accents of a title when the build runs in a console that is not in UTF-8: the case was registered under an altered name and failed with "No scenario matches the filters" ([BDD](BDD.md), #1168)
- The native rendering example holds the pace asked for on Windows, where the steps of the system's timer lost up to a fifth of the frames at 120 Hz, and a minimized window no longer fails a frame of its measured run (#932)
- A task whose stop is requested just as its `app.resumeAfter()` delay ends no longer goes on: with the grace delay of the [spaces guide](SPACES.md#lifetime), a page that came back and left at that moment lost its space (#1295)
- A lost scene window on Windows no longer freezes the application on an Intel GPU: the adapter makes the next one once the engine returned the old one ([Windows adapter](NATIVE_RENDERING_WINDOWS.md), #1274)
- On macOS, a `Pty` opens although other processes open and close terminals at the same moment: the system could refuse it with "Device not configured" (#1115)

## [1.7.1] - 2026-12-26

WebFront 1.7.1 comes with developer environment 1.7.1, whose `wf` provides every page-side package by name. A native scene
opens from one source on Windows, Linux and macOS, reaches Android and iOS (not a supported level yet), and may draw under the
panels of the page. No breaking change, but `PreferenceStore::set()`, `remove()` and `clear()` now return the number of the
change: code that names their former type, `std::expected<void, PreferenceFailure>`, uses `PreferenceStore::Status` (#1223).

### Added

- A native Metal scene in a UIKit view controller, with the page over it or beside it: `frontend/UIKitSurface.hpp` lends a `CAMetalLayer` to your engine through the background, resizes and a new controller, `graphics::MetalPresenter` presents into it, and the touches outside the regions of the page go to the engine ([iOS](IOS.md#a-native-scene-with-the-page), #904)
- On Android, the contacts over a native scene are split between the page and the engine by the regions the page publishes, one finger at a time: `Scene::routeInputs()` takes the router as on the desktop, for fingers, a pen, a mouse and a wheel ([Android](ANDROID.md#a-native-scene-with-the-page), #904)
- An engine can draw under the panels of the page, as frosted glass: a region tagged with `data-webfront-region-tag` is published with its box, corner radius and opacity, `RegionChannel::onRegions()` gives them to the application, also at each frame of a transition, and the example does it in Vulkan and Metal ([native rendering](NATIVE_RENDERING.md#drawing-under-the-panels-of-the-page), #1226)
- `webfront_application_unit()` compiles the unit that creates your application at `-O1` in release builds: about a third less time with GCC, for nothing a user can see ([measures](BUILD_TIME_STUDY.md#a-lower-optimization-level-for-the-application-unit-1228), #1228)
- `webfront_embed_project()` compiles and embeds an interface developed with `wf` when your application is built, with no generated header to commit; `webfront-wf` builds without the tests (`WEBFRONT_BUILD_WF_DRIVER`), its GitHub action works from your repository, and `wf embed --check` compares a header you keep ([in the build](DEVELOPER_ENVIRONMENT.md#in-the-build-of-an-application), #1224)
- `watch()` of the preferences service tells a page what another window, another page or C++ changes, and `PreferenceStore::subscribe()` tells C++; the calls that change a preference answer the number of the change ([preferences](FRONTENDS.md#preferences), #1223)
- A page embedded with `webfront_embed_directory()` takes the regions, services and store packages of the WebFront it links with `PACKAGES`, without `wf` and with nothing to copy, and a second directory in the `webfront` namespace costs the configuration nothing more ([embedding](EMBEDDED_ASSETS.md#embedding-an-interface-directory-from-cmake), #1229)
- The page of a native rendering window places it, names it, gives it a menu and opens other pages of the application beside it, satellites included, with the window service and no code of the window system; in C++, `scene::Window::windowControl()` and `UI::openSecondaryWindow()` do the same ([the page and its window](NATIVE_RENDERING.md#what-the-page-asks-of-its-window), #1221)
- From developer environment 1.7.1, `wf` provides every page-side package of WebFront by name (`@webfront/services`, `store`, `react`, `pty`, `regions`), with nothing to install, `webfront-wf --environment sources` uses the environment of its own sources, and the page says on the console when a service and the library do not go together ([packages](DEVELOPER_ENVIRONMENT.md#the-packages-wf-provides), #1222)
- A native Vulkan scene in an Android activity, with the page over it or beside it: `WebFrontScene` (a `SurfaceView` or a `TextureView`) and `frontend/AndroidSurface.hpp` lend an `ANativeWindow` to your engine through losses, the background and rotations, and `graphics::VulkanPresenter` presents into it ([Android](ANDROID.md#a-native-scene-with-the-page), #904)
- The interface texture and the native overlay are compared on one machine with the screen on, at two sizes, and `docs/INTERFACE_TEXTURE.md` says which to choose ([measures](INTERFACE_TEXTURE.md#measures), #1078)
- On Linux, the input regression page is also run with fingers, an input method, a drag and drop and the accessibility tree ([page](NATIVE_RENDERING.md#the-input-regression-page), #902), and the input latency of the three routing paths is measured: 0.4 ms to reach the window ([INPUT_ROUTING_MEASURE](INPUT_ROUTING_MEASURE.md#on-linux), #1003)
- CI runs the shared Jasmine suite on the iOS simulator over the direct view, and checks there that the page of the iOS Game of Life shows the generation `life.step` computed ([iOS tests](IOS.md#tests), #1131, #1133)
- An interface texture survives the loss of the engine's device even when a paint meets it first: `UiTextureFactory::deviceLost()` keeps the view until `replaceFactory()`, and the composition example shows the whole recovery ([losses](NATIVE_RENDERING.md#what-the-engine-composes), #1076)
- The iOS guide shows how a SwiftUI application holds a WebFront page that survives the removal of its view, run on the simulator in CI ([iOS](IOS.md#in-a-swiftui-application), #1134)
- CEF is presented as what it is, a last resort: the README, the agent guides and the native rendering guides say to start with the native window and the web engine of the system, and `WEBFRONT_EMBED_CEF=ON` warns before its download of 300 to 900 MB, naming the engine of the system or the package to install, unless `WEBFRONT_CEF_REASON` says why CEF is needed ([build options](FRONTENDS.md#build-options), #1193)
- On macOS, automated tests can run without disturbing the person using the machine: `ViewOptions::discreet` keeps a WKWebView window drawn and its page focused, but transparent and without the keyboard, the mouse or the front ([window visibility](WKWEBVIEW.md#window-visibility))
- The native rendering example opens its window from one source on Windows, Linux and macOS, over `scene::Window` and the presenters: the code to copy into an application; `frontend::ServerOnlyFrontend` serves the pages of one that shows them in a window of its own ([the example](NATIVE_RENDERING_EXAMPLE.md#the-window), #1192)
- `webfront_use_native_rendering(<target>)` prepares a target for a native scene in CMake: the web engine of the system, the headers of Vulkan where they serve, and what to install when something is missing ([configuring](NATIVE_RENDERING.md#desktop-adapters), #1192)
- `graphics::VulkanPresenter` (Windows, Linux) and `graphics::MetalPresenter` (macOS) show the final image of your engine in the window, on the device or queue you already have, and own the swapchain or the exported images ([from Vulkan](NATIVE_RENDERING.md#presenting-from-vulkan), [from Metal](NATIVE_RENDERING.md#presenting-from-metal), ADR-034, #1192)
- `scene::Window` opens a native scene with its page on Windows, Linux and macOS from the same source: it proves what the machine offers, takes only the fallbacks you allow, and says the step and the reason of a failure ([one window for the three systems](NATIVE_RENDERING.md#one-window-for-the-three-systems), ADR-034, #1192)
- The native rendering windows of Windows, Linux and macOS take the same services: title, full screen, dark theme, background colour, and a capture of the scene with its page ([window services](NATIVE_RENDERING.md#window-services), ADR-034, #1192)

### Changed

- A change to the content of an interface embedded with `webfront_embed_directory()` compiles its bytes alone, and no longer the unit of the application (1.2 s instead of 54 s on an example), and the generated files hold no absolute path, so that another checkout finds them in a compilation cache ([embedding](EMBEDDED_ASSETS.md#embedding-an-interface-directory-from-cmake), #1227)
- JSON strings are written and read by runs of ordinary characters instead of one temporary string per character: 1.5 to 8 times faster on a text of 1 MiB, for the file of the preferences, the inspectors and MCP (#1189)

### Fixed

- On macOS, closing a terminal or the application no longer waits for ever for a shell hung up as it starts ([terminal sessions](PTY.md), #1115).
- An engine that starts a frame just as its GTK surface is lost has it dropped, instead of being told that the host imports none of its images ([surfaces](NATIVE_RENDERING_LINUX.md), #904)
- An application closed while the fallback page still loads no longer leaves a WebKitGTK web process busy for ten seconds: that page waits for nothing at the top level of its module, and the guide says how to keep yours from it ([WebKitGTK](WEBKITGTK.md#a-module-that-waits-when-its-view-closes), #904)
- A WebView2 window opens and stays open where it failed at a first refusal: it asks again for a view the engine did not create, until its start deadline while the application's previous browser is still closing, and survives a refused focus or opacity ([WebView2](WEBVIEW2.md#runtime-timeout-and-profile-options), #1115)
- `webfront-wf` ends with status 74, and says what it knows, when the application does not shut down within 20 seconds of the end of its window, instead of waiting for the limit of the test ([driver](DEVELOPER_ENVIRONMENT.md), #1115)
- Closing the automation no longer ends the application with status 72 when its MCP listener takes longer than `closeGrace` to end its connections, and that status now says why on stderr ([Automation](AUTOMATION.md), #1115)
- The native rendering example works with a real X input method: `--ime` was refused by every one of them, the page now shows the text being composed, and the candidates open under its caret, as tests check with IBus ([inputs](NATIVE_RENDERING.md#inputs-of-a-windowless-view), #1077)
- On iOS, a muted `<video playsinline>` plays in the page of an iPhone, where WebKit refused its `play()` ([IOS](IOS.md), #1131)
- In a direct view (`webfront://app`), the DOM driven from C++ accepts links and images of the page's own origin, and a `HEAD` or `fetch()` answer carries its `Content-Length` ([direct view](FRONTENDS.md#direct-view), #1105)
- Large files are served five to seven times faster on an idle machine, in chunks of 64 KiB instead of 8, and on macOS a response is no longer cut when the system has no network buffer for a moment ([assets](HTTP_ASSETS.md), #1115)
- The script of an agent is no longer starved by Windows on a busy machine, which could make it reach its delay before it ran ([MCP](APPLICATION_MCP.md), #1115)

## [1.7.0] - 2026-12-23

WebFront 1.7.0 comes with developer environment 1.5.1. A page can manage the windows of its application, keep preferences and
be served with no socket at all, and the library gains first frontends for Android and iOS, neither of them a supported
level yet. No breaking change, but the page of a secondary window now acts on its own window, not on the first one (#1178).

### Added

- On Android, `AndroidWebViewFrontend` shows the page in the system WebView of an `Activity`, with no socket and no permission; an AAR is attached to the release. Tried on an emulator and one tablet, not a supported level yet ([Android](ANDROID.md), ADR-033, #1083, #1084, #1086, #1087, #1089)
- On iOS and iPadOS, `UIKitWKWebViewFrontend` shows the page in a `WKWebView` of your view controller, with no socket and with several scenes. Run on the simulator only, not a supported level yet ([iOS](IOS.md), #1093, #1094, #1095, #1096, #1097)
- A secondary window can be a satellite of the first one: it stays above it, and the shortcuts of the application menu answer while it has the keyboard (`WindowOptions::satellite`, `satellite` of `openWindow()` in the page's window service; [satellite windows](FRONTENDS.md#satellite-windows), #1191)
- A page keeps values between sessions in a file of the application, the same in every frontend and at every port, where `localStorage` follows the origin and the engine's profile: the optional service `webfront::services::Preferences` and `preferences()` of `@webfront/services` ([preferences](FRONTENDS.md#preferences), #1189)
- C++ shows a file dialog of the system over its window (open one or several files, choose a folder, save) and receives the paths, which the page never reads: `WindowControl::showFileDialog()`, the feature `fileDialogs` and the test injection `ViewOptions::answerFileDialog` ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1188)
- On Windows, an application that sets `win32surface::Options::profileFolder` measures the overlay once: `qualifyOverlay()` takes the proof back at the next starts until the runtime, Windows, a driver or a display setting changes ([overlay guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md#one-measure-for-several-starts), #1183)
- An application knows the screens and the part of each a window may use, to place a window on a chosen one: `WindowControl::screenAreas()`, `screens()` of the page's window service and the feature `screens` ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1182)
- An application is told when a secondary window closes, whoever closed it: `app.subscribeWindowClosed()` in C++ and `onWindowClosed()` of the page's window service ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1181)
- A page opens and closes windows of the application itself: `openWindow()` and `closeWindow()` of the window service ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1180)
- An application changes the title of its window after it opened: `WindowControl::title()` and `setTitle()`, `title()` and `setTitle()` of the page's window service, and the feature `title` ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1177)
- `qualifyOverlay()` no longer fills the Windows window with its test colours: they show only in a few pixels around the points read, and `win32surface::Options::background` colours the rest, also before the first frame ([overlay guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md#how-the-proof-is-made), #1171)
- `webfront::frontend::win32surface::DpiScope` gives a render thread of the host the DPI awareness it needs to present into the lent Windows window; without it the scene is stretched above 100 % ([Windows guide](NATIVE_RENDERING_WINDOWS.md#geometry-and-dpi), #1170)
- The pointer, wheel and gesture events of a native scene say which of Shift, Control, Alt and Meta were held, in `modifiers` ([input routing](NATIVE_RENDERING.md#input-routing), #1169)
- The library compiles for Linux riscv64 with `-Wcast-align` as an error, and its unit scenarios run under QEMU with the toolchain file `cmake/toolchains/linux-riscv64.cmake` ([cross-compiling](CROSS_COMPILING.md#linux-riscv64-under-qemu), #498)
- The example of native rendering connects its X11 window to the X input method with `--ime` (`--ime-inject` checks the page's side of a composition); `OffscreenViewOptions::textInputChanged` and `graphics::candidateSpot` serve a host's own input method ([native rendering](NATIVE_RENDERING.md#inputs-of-a-windowless-view), #1077)
- A loss of the engine's device under a copy or a held frame, and a device that cannot create textures, are replayed without a GPU in `UiTextureTests`; the run of `CEFOffscreenRendering` that had no GPU process to stop ends skipped instead of passed ([native rendering](NATIVE_RENDERING.md#a-windowless-cef-view), #1076)
- Shared images of a windowless CEF view (`uiTexture`) are provisional until a test image of four colours went through the engine: `UiTextureExchange::proofState()`, `graphics::proveSharedImage`, `UiTexture::read()`, `OffscreenContainer::sharedImagesProof()`; a refusal ends the interface's view with its cause and the application takes the fallback it listed ([ADR-031](adr/ADR-031-surface-de-rendu-natif.md), #1075)
- A WebKitGTK window can load its pages without HTTP, from the origin `webfront://app`: `WebFrontConfig::directView`, and `listen = false` to bind no socket at all; Windows has no direct view ([direct view](FRONTENDS.md#direct-view), ADR-017, #1104)
- The bridge of a direct WebKitGTK view goes through the view's own channel, so an application can run with no socket at all; it is not faster than the WebSocket, a framed page has no bridge there and such a page belongs to no space ([direct view](FRONTENDS.md#direct-view), ADR-017, #1105)
- The bridge no longer depends on a WebSocket: `app.attachTransport()` connects a page through the message channel of a view (`weblink::ChannelTransport`), and `WebFront.js` uses the channel an adapter defined before the page's scripts; browsers keep the WebSocket ([direct engine access](FRONTENDS.md#direct-engine-access), ADR-017, #1103)
- Compiled for Android or iOS, the library no longer selects the desktop web views or runs `xdg-open` or `open`: `NativeWebViewFrontend` and `DefaultBrowserFrontend` throw a diagnostic that names the platform, and a cross build no longer trusts the build machine's pkg-config to detect WebKitGTK ([cross-compiling](CROSS_COMPILING.md), #1101)
- An application is told why the web process of its WKWebView, WebKitGTK, WebView2 or CEF window was lost and may load the page again, with `ViewOptions::webProcessLost`; `WebKitGTKFrontendWithOptions` and `CEFFrontendWithOptions` give those windows their options ([lost web process](FRONTENDS.md#lost-web-process), #994)
- From developer environment 1.5.1, `wf` provides `@webfront/regions` to a project that has not locked it, so a consuming project needs nothing but its sources and manifest ([regions](NATIVE_RENDERING.md#getting-the-package), #1052)
- The GTK window of native rendering goes full screen and back, changes its title, can ask for the dark theme and gives its `GtkWindow` as an escape hatch; the example has a full screen button ([Linux](NATIVE_RENDERING_LINUX.md#window-controls), #1051)

### Changed

- On Windows, `qualifyOverlay()` waits for the pixels it reads instead of fixed times, which took 3.2 s on any machine; a refusal still takes seconds ([overlay guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md#how-the-proof-is-made), #1183)
- The page of a secondary window reaches its own window through the window service, where it used to act on the first one; `ui.windowPage()` and `ui.windowControl()` tell C++ which window a connection comes from ([window control](FRONTENDS.md#window-control-persistence-and-menus), #1178)
- With MSVC, a project that adds WebFront as a subdirectory gets `/bigobj` from the `WebFront::WebFront` target, as one that uses the installed package already did (#1104)
- The qualification scenario of input on devices has steps for rotation, a field hidden by the software keyboard and the keyboard alone, and its matrix covers the routing modes, fallbacks and the windowless CEF view, none of them run on a device yet ([INPUT_DEVICE_QUALIFICATION](INPUT_DEVICE_QUALIFICATION.md), #1004)
- The input latency measure of macOS tells a press that the page held while hidden from one that was lost, and its report names the stamps the system does not give ([INPUT_ROUTING_MEASURE](INPUT_ROUTING_MEASURE.md), #1003)
- Qualifying the GTK overlay no longer shows its test colours: the window is all but transparent meanwhile (#1050)

### Fixed

- On Windows, a `webfront::bdd` scenario whose title holds an accent is found by `--exact`, by a filter and by its CTest case ([BDD](BDD.md), #1168)
- The library and its tests compile again with MSVC 14.44 (Visual Studio 2022 17.14), now the declared minimum on Windows, which a CI job checks ([ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md), #1168)
- With input routing by regions under GTK, a page is told that the pointer passed to the scene: its hover ends (#1049)
- Under Linux, a session without a settings service no longer leaves a WebKitGTK page on a 0 x 0 viewport, and an overlay whose page has none is refused (#1048)
- A script that posts messages without end is stopped by its frame after 40 000 messages (`webfront.code.limit`) instead of leaving a queue that delayed the page and the next script by seconds ([ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md), #1067).

## [1.6.0] - 2026-12-17

WebFront 1.6.0 keeps developer environment 1.5.0. An application can present its own GPU scene in a window of the
system, with its page beside or over it, or compose a CEF page as a texture into its engine's image, and its MCP can run
an agent's script. No breaking change.

### Added

- An optional contract of native rendering surfaces: negotiated capabilities with explicit fallbacks, sessions on the host's loop, borrowed surfaces, the path desktop adapters share and a test host ([NATIVE_RENDERING](NATIVE_RENDERING.md), ADR-031, #900, #923).
- Windows that lend a surface beside the page: GTK 4 with WebKitGTK 6, AppKit with WKWebView (`cocoaLayer`) and Win32 with WebView2 (`win32Window`) ([Linux](NATIVE_RENDERING_LINUX.md), [macOS](NATIVE_RENDERING_MACOS.md), [Windows](NATIVE_RENDERING_WINDOWS.md), #926, #928, #930)
- The page drawn over the scene on GTK 4 and Windows, only after a measured proof; refused with its reason otherwise, and on macOS, where the public API does not allow it ([Windows overlay](NATIVE_RENDERING_WINDOWS_OVERLAY.md), [macOS](NATIVE_RENDERING_MACOS_OVERLAY.md), #927, #929, #931)
- Input routing between a page and the scene by regions the page publishes (`@webfront/regions`, `routeInputs`); touch and pen devices are not qualified ([NATIVE_RENDERING](NATIVE_RENDERING.md#input-routing), #995, #996, #997, #999, #1000, #1001, #1002, #1004)
- A windowless CEF view in the host's loop whose page is an interface texture of the engine's image, copied on the CPU (`uiTextureUpload`) or lent as GPU images ([NATIVE_RENDERING](NATIVE_RENDERING.md#a-windowless-cef-view), #1017, #1018, #1019, #1020)
- Its drop-down lists, and the inputs the host gives it: mouse, touch, pen, keys, composed text, cursor, selection and drag; no screen reader reaches it ([NATIVE_RENDERING](NATIVE_RENDERING.md#inputs-of-a-windowless-view), #1021, #1022)
- Its shared GPU images are offered on a Linux Wayland session only, with a verdict for each system and API; Windows and macOS are not qualified ([NATIVE_RENDERING](NATIVE_RENDERING.md#shared-images-by-system-and-api), [CEF_OFFSCREEN](CEF_OFFSCREEN.md), #1016, #1023)
- The optional example of native rendering: a Boing Ball ray traced on the GPU (Vulkan, Metal, or `--cpu`), camera gestures, and `WebFrontNativeInterface` composing the page over it ([NATIVE_RENDERING_EXAMPLE](NATIVE_RENDERING_EXAMPLE.md), #924, #930, #932, #998)
- Measures of presentation, latency and the interface texture, their protocol and the matrix of what is demonstrated, refused and not tested; nothing is qualified at 240 Hz ([MATRIX](NATIVE_RENDERING_MATRIX.md), [INTERFACE_TEXTURE](INTERFACE_TEXTURE.md), #925, #932, #1003, #1024)
- A view a host mounts itself can prove which view it is, and its rights end with its proof ([NATIVE_RENDERING](NATIVE_RENDERING.md#views-and-access), #910).
- The tools `code_read`, `code_run` and `code_api` of an application's MCP, activated explicitly and offered by client, which run an agent's script calling the exposed tools ([APPLICATION_MCP](APPLICATION_MCP.md#the-tools-that-run-scripts), ADR-032, #950)
- The script runs in a Worker in a sandboxed frame of a web view, qualified engine by engine; nothing bounds its memory, which can cost the application its window ([PROJECT_STATUS](PROJECT_STATUS.md#scripts-of-an-agent-isolation-by-engine), ADR-032, #948, #949, #951)
- The `mcp-code` example, the code mode protocol, the runs with two clients and a guide to when to enable these tools ([CODE_MODE_BASELINE](CODE_MODE_BASELINE.md#results), #942, #952)
- TypeScript declarations of an application's MCP catalogue, and dictionaries with text keys and `std::variant` in its tools' values ([BRIDGE_TYPES](BRIDGE_TYPES.md#what-crosses-the-applications-mcp), #945, #946)
- `frontend::WKWebViewFrontendWithOptions` gives a `BasicWF` application the options of its WKWebView window, a hidden window among them ([WKWEBVIEW](WKWEBVIEW.md#window-visibility), #942)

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

[Unreleased]: https://github.com/BareNative/WebFront/compare/v1.7.1...HEAD
[1.7.1]: https://github.com/BareNative/WebFront/compare/v1.7.0...v1.7.1
[1.7.0]: https://github.com/BareNative/WebFront/compare/v1.6.0...v1.7.0
[1.6.0]: https://github.com/BareNative/WebFront/compare/v1.5.1...v1.6.0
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
