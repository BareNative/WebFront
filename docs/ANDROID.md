# Android

`AndroidWebViewFrontend` shows the page of an application in the system WebView of an `Activity`, with no listening socket and no
`android.permission.INTERNET`: the page's resources come from the application's own server through `WebViewClient.shouldInterceptRequest`,
and its bridge goes through one message port of the WebView ([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md), measures of
[#1081](https://github.com/BareNative/WebFront/issues/1081)). It is optional, direct only, and **not a supported level yet**: it ran on an
API 35 emulator in CI, and one tablet (Android 13, arm64-v8a) was qualified by hand; no other device ran it ([ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md), [status](PROJECT_STATUS.md)).

## Using it

The Java side is `org.webfront.android.WebFrontView` of the AAR ([distribution](DISTRIBUTION.md)); the C++ side is compiled by your own NDK build
from the headers of the same release, with `WEBFRONT_EMBED_ANDROID_WEBVIEW` defined (`webfront_link_android_webview(<target>)` when you build
with the installed CMake package, `target_compile_definitions` with the Prefab package). `test/mobile/android-direct-view/` is a working
application, built from the Maven directory alone by `test/mobile/RunAndroidDirectView.sh`.

```java
WebFrontHost.requireHeaders(headersVersion());          // the host and the headers are one release
WebFrontView view = new WebFrontView(this);             // on the main thread, in onCreate
setContentView(view.view());
start(view);                                            // your native method
```

```cpp
using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>,
                                          webfront::frontend::AndroidWebViewFrontend>;
App app{webfront::WebFrontConfig{.port = "0", .documentRoot = root, .directView = true, .listen = false}};
app.cppFunction("twice", [](int value) { return 2 * value; });
webfront::frontend::AndroidWebViewFrontend::attachTo(env, view);   // the only JNI type of the API
app.show("index.html");                                            // returns once the page is loading
```

`show()` runs on the main thread, as the system owns that loop: it neither runs nor closes it, and `requestClose()` removes the view. The
page is `https://appassets.androidplatform.net/<page>`, the origin of `WebViewAssetLoader`, a secure context without a certificate.
`WebFrontConfig::directView` is required: the HTTP path would need a listening socket.

## What it does

- **Resources.** Each request of that origin is answered by the application's server over a connection that crosses no network, as for
  every direct view (`DirectResources`); the engine's request thread waits for it. A request that fails gets a 503 and never reaches the
  network. A request to another origin is left to the engine and the page's content policy.
- **Bridge.** One message port, named by a secret of the launch, defined at the start of the main document and given to the main frame of
  the application's origin only. A frame, or a document of another origin, is refused by the native session (a rejected Promise, as a refused
  WebSocket), whatever the Java side forwarded. The page takes the port out of `window` once its script holds it.
- **View proof.** `ui.isEmbeddedView()` is true for the page of the view.
- **Navigation.** A main-frame navigation stays in the view only when the content policy admits it ([ADR-008](adr/ADR-008-politique-de-contenu.md));
  `http`, `https`, `mailto` and `tel` go to the system, anything else is refused.
- **Threads.** JNI is in `AndroidJni.hpp` only. Messages arrive on the main thread and the bridge hands them to the application's context
  before any callback runs; what the application sends from any thread joins the main thread, in order, before it reaches the page.
  Nothing C++ throws crosses JNI and no Java exception stays pending when a native returns.
- **Bytes across JNI.** Direct buffers were considered after the measures of #1081 and are not used: the engine's message API hands the
  host a `byte[]` and takes a `byte[]` to answer (`WebMessageCompat.getArrayBuffer()`, `JavaScriptReplyProxy.postMessage(byte[])`), so a
  direct buffer would only add a copy on the Java side. Each message is copied once into or out of native memory with
  `GetByteArrayRegion` or `SetByteArrayRegion` (the string transport, where the engine lacks `ArrayBuffer` messages, adds the conversion
  of each byte to a character that the measures charged to it).
- **Completion rules.** Those of [Asynchronous execution](ASYNC_EXECUTION.md) hold as on the HTML path: a call completes on the thread
  that delivers its result, disconnection or stop, which here is the application's context since messages are handed to it before any
  decoding, and exactly one terminal completion wins. Two differences: a send from any thread takes a hop through the main thread, in
  order, before it reaches the page (an extra delay, no change of what completes where), and a call in flight when the page's document is
  replaced or its render process is lost fails as a disconnection, as the connections of the former document are closed (see the lifecycle
  section).

## A native scene with the page

An engine of the application draws in a surface of the activity, with the page over it or beside it, under the contract of
[native rendering](NATIVE_RENDERING.md) (ADR-031). The engine knows neither JNI nor the activity: it borrows an `ANativeWindow`, or gives its
images to `graphics::VulkanPresenter`, with the code it has on Windows and Linux. An application that does not draw includes nothing of this.

```java
// In onCreate, on the main thread:
WebFrontScene scene = new WebFrontScene(this, new WebFrontView(this), WebFrontScene.SURFACE_VIEW);
setContentView(scene.view());
start(scene);                                           // your native method
```

```cpp
#include <webfront/frontend/AndroidSurface.hpp>
#include <webfront/frontend/ServerOnly.hpp>
namespace surface = webfront::frontend::androidsurface;

// Once in the process: an application with frontend::ServerOnlyFrontend, WebFrontConfig::directView and listen = false, then app.start().
// In each activity:
auto scene = surface::attachScene(env, view, {.layout = surface::Layout::over, .direct = app.directViewAccess()});
if (session && session->attached())
    static_cast<void>(session->remount(scene));         // the activity was recreated: the same session, a new view, a new surface
else
    session = graphics::Session::attach(surface::mainLoop(), scene, {
        .capabilities = {.preferred = {graphics::Composition::overlay, graphics::Presentation::nativeTarget, graphics::InputRouting::page}},
        .url          = surface::pageUrl("scene.html"),
        .proofs       = app.viewProofs()});
```

Link `android` and `log`; the Vulkan loader is the engine's affair (`libvulkan.so`). The page over the scene needs a transparent background.
With `Layout::beside` ask for `adjacentViewport` and `InputRouting::toolkit`: the scene and the page share the window clear of the system
bars, one above the other when it is upright and side by side when it is wide. `test/mobile/android-direct-view/` (`SceneActivity`,
`scene.cpp`) is the whole of it with a Vulkan engine.

| Event | What the session sees |
| --- | --- |
| The system takes the surface (`surfaceDestroyed`) | It is revoked at once, and the callback returns only when the engine gave its borrow back: an engine that keeps it holds the main thread, and the log says so each second. The next surface is a new generation. |
| A view hidden in a visible activity | A `SurfaceView` loses its surface. A `TextureView` keeps it, not presentable: nothing would take its images. |
| `onStop`, `onStart` | `suspended`, then `available`: nothing is presented in the background, and the page and its connection stay. |
| The activity is recreated (rotation) | The session stays attached, without a surface, and the scene of the next activity is given to `remount()`. The page is a new `UI`, whose view is proven again. |
| The activity finishes | The session is detached. |

**Prefer `SURFACE_VIEW`.** Its frames go to the system's compositor, and the window is not drawn again; those of a `TEXTURE_VIEW` are drawn by
the window. While only the scene changed under a still page, during three seconds on the emulator, the window was drawn 0 or 1 time for
13 to 19 frames of the engine with a `SurfaceView`, and 17 times for 18 frames with a `TextureView`. Take `TEXTURE_VIEW` when the scene must
be faded, turned or clipped as any view. Both show the page over the scene with the same pixels.

**Input.** Over the scene, the page receives every touch and tells the application what concerns the scene, as with `InputRouting::page`
elsewhere. Beside it, `scene.sceneView()` receives the touches of the scene as any view: give it your listener.

Over the scene, the contacts may also be split by the [regions the page publishes](NATIVE_RENDERING.md#input-routing): those that start in a
region of the page are its own, all the others reach the engine without crossing the page. Give the router before the session is attached, or
before `remount()` for the scene of a new activity, and ask for `InputRouting::regions`:

```cpp
scene->routeInputs({&router, [&] { return regions.synchronize(); }});   // graphics::InputRouter, graphics::RegionChannel<App>
```

- A finger stays with whoever got its beginning, wherever it goes, and the fingers of one gesture may be on both sides: one holds a button of
  the page while two others turn the scene. The page sees a gesture made of its own fingers only.
- The page that keeps clear of the system bars or of the keyboard leaves the rest of the window to the scene, whose geometry says where the
  page is (`Geometry::page`).
- A pen gives its pressure and its button, a mouse its buttons and its hover, a wheel 48 logical units a step.
- A palm that the system withdraws (Android 13) is a cancelled contact, not a tap. A cancellation takes all the fingers of the page together,
  as `MotionEvent` does.
- Without valid regions (a page that loads, a rotation until the page published again) the page receives everything, as before.
- The keys and the screen reader are the page's. While touch exploration is on, the hover it makes goes to the page only.

**What ran:** the four combinations, on every pull request that changes Android code ([test tiers](TEST_TIERS.md#mobile-jobs)), on an API 35 emulator whose GPU is software (`test/mobile/RunAndroidScene.sh`):
the pixels on the screen against those of the engine, a touch in the page, a view hidden three times while the engine draws, the background,
a rotation, and the end of the activity followed by another in the same process. For the regions, upright then turned: a finger, a pen, a mouse
and a wheel injected by the system on each side, then the hover of a mouse and two fingers of one gesture, given to the window by the test because nothing injects them
from outside. No physical device, so no rate, latency, real stylus or palm, screen reader, thermal behaviour nor consumption is known.

## What a page expects of a browser

`WebFrontView` gives the page what a bare `WebView` does not. The native session decides what may be given (a dialog only to a frame of the application's origin, a chooser or a download only while
the view shows the application's page); the Java side shows the system's boxes.

| Behaviour | What happens |
| --- | --- |
| `alert`, `confirm`, `prompt`, `beforeunload` | A system dialog of the activity. `ViewOptions::answerScriptDialog` answers in place of the box, as on the other embedded frontends; a frame of another origin gets a dismissed answer. A dialog still open when the view closes or its render process is lost is answered as dismissed. |
| File chooser | `onShowFileChooser` starts the system's chooser with `startActivityForResult`. The application forwards `onActivityResult` to `WebFrontView.onActivityResult`; an activity that does not leaves the chooser cancelled when it resumes. One chooser at a time: a second request while the first picker is open is cancelled. The engine does not say which frame asked: a frame that the application's page embeds can open the chooser too, and the user picks the file in the system's picker. |
| Download | A resource of the application's own origin is read from the session and saved in `WebFrontView.downloadDirectory()` (the application's directory of downloads: no permission). The engine gives the URL, not the request: the session reads it again with a plain `GET` (no cookie, no header of the original request), so a one-time URL or a resource that depends on the request's headers is not suited. The name comes from `Content-Disposition` or the URL, not from the `download` attribute. A `blob:`, `data:` or other origin's download is refused with a toast and a log line. |
| Links outside the application | `http`, `https`, `mailto` and `tel` go to the system; anything else is refused (see Navigation). |
| Back | `WebFrontView.goBack()` goes back in the page's history and returns false when there is none: the application then decides (finish, ask, do something else). Call it from `onBackPressed` or an `OnBackPressedCallback`. |
| System bars and keyboard | By default the view keeps clear of the bars and of the keyboard (window insets applied as padding of the view's container; the activity declares `adjustResize` for the keyboard below API 30). `setFitSystemBars(false)` leaves the whole window to the page. |
| Camera, microphone, position | Refused: the page's own promise rejects (`NotAllowedError`, position error code 1) and a line is logged. |
| Window service ([ADR-020](adr/ADR-020-services-systeme.md)) | Absent: `webfront.services.window.*` rejects with `window.unsupported` (`app.windowControl()` answers `unsupported`), as there is no window to place, no menu bar and no tray on a phone. |

## Hello World, from a clean machine

`examples/android/` holds Hello World (`hello`: a page that asks the application for 2 x 21 through the bridge) and the Game of Life of the
README walkthrough (`life`, below). Both are built from the published AAR as an application of yours would be: the project sees a Maven
directory and nothing else of the repository. What the machine needs, and nothing more:

1. **A JDK 17 or later with `javac`** (`JAVA_HOME`), **Gradle 9** (`gradle` on the `PATH`, or `GRADLE`), **CMake 4** and **Ninja**, and, as the AAR is
   made from a host build of the repository, **a C++23 compiler** (GCC 13 is enough) and **`git`** (the first configure fetches the pinned
   dependencies with it). Distribution packages are often older than that: Gradle 9 comes from `services.gradle.org/distributions`
   and CMake 4 from `cmake.org/download` (Ubuntu 24.04 packages CMake 3.28).
2. **The Android SDK** (`ANDROID_HOME`) with its command-line tools (the "Command line tools only" download of `developer.android.com/studio`, unpacked as
   `$ANDROID_HOME/cmdline-tools/latest`), then, with `sdkmanager` (accept the licenses once: `sdkmanager --licenses`):
   `"ndk;30.0.14904198" "cmake;3.31.6" platform-tools`. The Android Gradle plugin installs the platform and the build tools it needs itself,
   and the network is needed for the first configure (the pinned dependencies of WebFront) and for Gradle's plugins.
3. **An emulator or a device** on `adb`. For an emulator: `sdkmanager emulator "system-images;android-35;google_apis;x86_64"`, then
   `test/mobile/BootEmulator.sh` creates the virtual device and boots it headless; it prints its serial. A device needs the developer options with USB debugging and a
   WebView that has what Limits lists.
4. **Run it:** `echo "sdk.dir=$ANDROID_HOME" > platform/android/local.properties`, then `test/mobile/RunAndroidExamples.sh [serial]`. It builds the
   AAR from an installation of the repository, publishes it to a temporary Maven directory, builds Hello World from that directory,
   installs it, starts it and checks the answer its page got from C++.

These steps were followed from a bare Ubuntu 24.04 container (JDK 17, Ninja, `curl` and `unzip` from the distribution, then what is named above), the
build running there and the emulator being the host's, reached through its `adb` server (`ADB_SERVER_SOCKET`); creating the emulator in the container
was not tried, `test/mobile/BootEmulator.sh` does it in CI.

The steps that script runs, by hand (`<maven>` is the directory the AAR was published to, `<version>` its version, which `RunAndroidExamples.sh`
prints in its log; `test/mobile/AndroidAar.sh` shows how the AAR is made):

```sh
cd examples/android
gradle -PwebfrontRepository=<maven> -PwebfrontVersion=<version> :hello:assembleDebug
adb install -r hello/build/outputs/apk/debug/hello-debug.apk
adb shell am start -n org.webfront.examples.hello/.HelloActivity
```

In your own project, `implementation("org.webfront:webfront:<version>")` and `buildFeatures { prefab = true }` give the Java classes and the
headers; the native library is compiled by your own NDK build, `find_package(webfront REQUIRED CONFIG)` and `webfront::webfront` (see
`examples/android/hello/`). The activity copies its pages from the assets to the files directory, the document root of the application's server
(assets are not files), and asks nothing of the user: the manifest has no permission. Name your page anything but `index.html`: the
embedded `IndexFS` of the example's file system serves a fallback page of that name before the document root does.

**Production builds.** Both examples define a `release` build type: minified Java, native code optimised and stripped, not debuggable.
`WEBFRONT_EXAMPLES_VARIANT=release test/mobile/RunAndroidExamples.sh` builds, installs and starts them and prints the sizes (about 3.2 MB each
for arm64 against 8.5 MB for the debug build, which carries symbols). The release is signed with the debug key so that a device accepts it when you try it:
sign what you distribute with your own key. The answer of Hello World is read through `run-as`, which a release refuses, so this variant checks that the
applications start and do not crash, not what the page says.

**The Game of Life** (`life`) exists when the interface it embeds is given, as on iOS: build it with `wf embed` as the README walkthrough
shows, then `LIFE_ASSETS=<path of LifeUI.hpp> test/mobile/RunAndroidExamples.sh` builds it and starts it (or `-PlifeAssets=<that header>
-PlifeSources=<examples/life>` to Gradle). No file is copied: the interface is in the native library and served over the view's own channel.
CI builds and runs Hello World (job `android-direct-view`) and, in the job `android-life`, builds the Game of Life from the interface that the desktop job's developer journey embedded and starts it on the emulator, which checks that the application runs without crashing and not what the page shows. The same job then runs the shared Jasmine specs ([Tests](#tests)).

## Development loop

- **Inspecting the page.** `ContentPolicy::devToolsEnabled` turns on `WebView.setWebContentsDebuggingEnabled`: with the device or the emulator on
  `adb`, `chrome://inspect` of the desktop Chrome lists the page of the view and opens its developer tools. Leave it off in what you
  distribute. No test opens the inspector; the setting is the engine's own.
- **Changing the page.** There is no live reload: the pages of an application are its assets, copied at each start, so a change is a
  rebuild and `gradle :hello:installDebug`. The HTML path of the loopback server, which would let the desktop browser open the page of the
  phone, is not offered ([#1090](https://github.com/BareNative/WebFront/issues/1090): the measures of
  [#1081](https://github.com/BareNative/WebFront/issues/1081) did not justify a listening socket and a permission for it).
- **Rebuilding.** The application is an ordinary Gradle project (`gradle :hello:installDebug`). The
  developer environment (`wf`) builds the TypeScript interface on your computer, as for the desktop; `wf embed` then generates the header
  the application embeds.

## What the Android port does not offer

The application's MCP ([ADR-030](adr/ADR-030-mcp-de-l-application-et-mcp-apps.md)) and the code mode of the agent
([ADR-032](adr/ADR-032-execution-de-code-par-l-agent.md)) are not offered on Android: the first needs a loopback listener, which this direct mode does
not open (and an `INTERNET` permission the application does not hold), and the second a sandboxed Worker view that was not qualified on the
Android WebView. The examples do not include them. The window service ([ADR-020](adr/ADR-020-services-systeme.md)) is absent (see above).

## Lifecycle

The system owns the loop and may pause the activity, destroy and recreate it, end the render process of the WebView or the process itself.
WebFront maps each event to a contract that exists and replays nothing ([ADR-006](adr/ADR-006-taches-structurees-et-arret.md)):

| Event | What happens |
| --- | --- |
| Pause, resume | The view is paused and resumed with its activity (`WebView.onPause`, `onResume`). |
| Background, foreground | The bridge crosses no socket, so nothing disconnects: the page and its connections are those the application left, and no task or subscription is created again. `observeLifecycle()` tells `AndroidLifecycle::background` (`onStop`) and `foreground` (`onStart`, also at launch). The system gives no time at `background`: an application that must stop and join its tasks before a suspension does it there. |
| Memory trim | `memoryWarning` for `onTrimMemory` at `TRIM_MEMORY_RUNNING_LOW` or worse, and for `onLowMemory`; `TRIM_MEMORY_UI_HIDDEN` is not one. |
| Activity destroyed (rotation, recreation, back) | The page is closed with its activity: a call in flight fails as a disconnection (ADR-004), the view is removed, and `destroyed` is told after that. The next activity creates its own `WebFrontView`, gives it to `attachTo()` and calls `show()` again: the same application shows a **new `UI`**, and the former one receives nothing. The application, its callbacks and its tasks stay as they were; `ui.pageId()`, or an identifier the page keeps in its DOM storage, lets the application attach its state again. A view that is destroyed after its successor was shown does not close it. |
| Render process ended (crash, memory) | The page's connections close and a call in flight fails like a disconnection. The engine's contract is that the dead view is not used again: it is replaced by a new `WebView` in the same place of the layout, set up as the first one was. `ViewOptions::webProcessLost` (`setDefaultOptions()`) decides whether the page loads again, as a new `UI`, or stays blank. |
| Process ended | Nothing of the application remains, and nothing is told. The system restores the task with the state the activity saved in `onSaveInstanceState`: the new process starts the application again, a new `UI`, and the application gives its own state back (the test keeps a counter in the `Bundle`). The system also ends the processes of an application whose WebView provider is updated: that is this case. |

`test/mobile/RunAndroidLifecycle.sh` drives these on the emulator as the system would, from outside: a broadcast ends the render process
(`chrome://crash`), `KEYCODE_HOME` and `am send-trim-memory` send the application to the background, a rotation recreates the activity, and `am kill`
ends the process before the task is restored. The application reports what C++ saw: the pending call that fails as lost, the new `UI` each time
and no other, nothing created twice by a resume, the same page identifier across the recreation and the state given back after the death.

**Not automatable, to qualify by hand on a device:** the time the system really grants before it suspends or ends the process, a render process
ended for memory under pressure (the test ends it by a crash), a WebView provider updated while the application runs, and the behaviour of
the engine of each device and each OEM.

## Limits

- **Requires** a WebView with `WEB_MESSAGE_LISTENER` and `DOCUMENT_START_SCRIPT` (androidx.webkit 1.18.0 is a dependency of the AAR);
  `show()` fails with a message that says so when the device's WebView lacks them.
- **Shrinking.** The native frontend finds `WebFrontView` by name: the AAR ships consumer rules that keep it, and `android-direct-view` builds its
  application with R8 shrinking and renaming on, which fails without them.
- **Bytes as bytes, where the WebView can.** With `WEB_MESSAGE_ARRAY_BUFFER` the messages of the bridge cross as `ArrayBuffer`s, with no
  conversion of bytes to characters (the host logs `Bridge transport: binary`); without it they cross as strings, each byte a character, as
  before. On the emulator's WebView 124 a mebibyte of every byte value goes to the application and comes back, through the whole transport
  and the codec, in about 100 ms. The string transport is not compared on the same case; the raw figures of
  [#1081](https://github.com/BareNative/WebFront/issues/1081) (3.7 ms against 25 ms for 1 MiB) are those of the engine's messages alone.
  The string fallback is covered by the unit scenarios and not run on a WebView that lacks the feature.
- **No request body.** `shouldInterceptRequest` gives no body: a `POST` to the application's resources reaches it empty. Use the bridge.
- **2 GiB.** The engine counts the bytes of an intercepted answer in an `int`: a range that starts past 2 GiB fails, and a `HEAD` answer gives no
  length above it.
- **No redirection.** The engine refuses a redirection answered by an interception (the page gets a 502). The request's `Accept-Encoding` is not forwarded: the engine does not decode.
- **One page.** No secondary window, and one activity shows it at a time: `show()` of a second view while the first is live throws, and a
  recreation destroys the first activity before the second one is created.
- **Web behaviours.** Not handled: a chooser that opens the camera, `blob:` downloads, `window.open` and secondary windows, the Android
  permission prompts (camera, microphone, position are refused), notifications, payments, the print dialog. A `beforeunload` box and the
  keyboard are shown by the system; their wording and layout are the device's. Qualified by hand, not by the test: choosing a file in the
  system's picker (the test opens and cancels it), the layout under a display cutout and with a gesture navigation bar, a hardware keyboard.
- **Zoom of regions.** Before Chromium 128 an element under CSS `zoom` is measured in its own zoomed units, so `@webfront/regions` places the
  regions of a zoomed page wrongly on such a WebView.
- **No suspension time.** The application has no time at `background` that the system promises; nothing was observed on a device.
- **Debugging.** `ContentPolicy::devToolsEnabled` enables `WebView.setWebContentsDebuggingEnabled`; the HTML path of the loopback server is
  not offered ([#1090](https://github.com/BareNative/WebFront/issues/1090), not justified by the spike).

## Tests

The session is tested on a desktop host over a double of the Java host (`test/unit/AndroidSessionTests.cpp`: origin rules, message order, sends
from any thread, shutdown during a send) and on the emulator by `test/mobile/RunAndroidDirectView.sh` (CI job `android-direct-view`, every pull request that changes Android code;
[test tiers](TEST_TIERS.md#mobile-jobs)): a real application whose page calls C++ and is called back, with a second connection, a framed document that gets no channel,
a range, a missing resource, no `INTERNET` permission and no socket in `LISTEN` for its uid. The same job runs `RunAndroidLifecycle.sh` on the
application it just built (see above), and `RunAndroidBehaviours.sh`, which drives the web behaviours from outside as a person would
(`uiautomator` finds the buttons of the boxes): `alert`, `confirm` and `prompt` answered by OK and by Cancel, the history of the page and then the
application on the back button, the system's file chooser opened and cancelled, a download saved and a `blob:` one refused, the camera,
microphone and position refused, the window service refused as unsupported, a viewport smaller than the screen and smaller again with the
keyboard, and a `beforeunload` box answered by staying. `RunAndroidScene.sh`, on the same
application, is the test of [the native scene](#a-native-scene-with-the-page).

The shared Jasmine specs of `test/web/suite/` run over the direct view with `test/mobile/RunAndroidJasmine.sh <pages> [serial]` (CI job
`android-life`), with their expectations unchanged; `<pages>` is what the desktop case `DirectSuitePages` prepares. The specs left out are named
with their reason in `test/web/suite/direct/skipped.mjs`: they need a WebSocket, a cookie, a process or a newer engine. The script sets the
screen to two pixels for one of the page while it runs, because a scroll stops on a pixel of the screen.
