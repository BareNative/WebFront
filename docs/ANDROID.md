# Android

`AndroidWebViewFrontend` shows the page of an application in the system WebView of an `Activity`, with no listening socket and no
`android.permission.INTERNET`: the page's resources come from the application's own server through `WebViewClient.shouldInterceptRequest`,
and its bridge goes through one message port of the WebView ([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md), measures of
[#1081](https://github.com/BareNative/WebFront/issues/1081)). It is optional, direct only, and **not a supported level yet**: it ran on an
API 35 emulator in CI and nothing ran on a device ([ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md), [status](PROJECT_STATUS.md)).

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
- **Strings only.** Messages cross as strings (the bytes of the bridge as characters); the measures of #1081 favour `ArrayBuffer` messages
  from 256 KiB (3.7 ms against 25 ms for 1 MiB). It is not done yet.
- **No request body.** `shouldInterceptRequest` gives no body: a `POST` to the application's resources reaches it empty. Use the bridge.
- **No redirection, no `HEAD` length.** The engine refuses a redirection answered by an interception (the page gets a 502), and gives a
  `HEAD` answer the `Content-Length: 0` of its empty body. The request's `Accept-Encoding` is not forwarded: the engine does not decode.
- **One page.** No secondary window, and one activity shows it at a time: `show()` of a second view while the first is live throws, and a
  recreation destroys the first activity before the second one is created. Dialogs, downloads, file choosers and permissions are not handled
  ([#1086](https://github.com/BareNative/WebFront/issues/1086)).
- **No suspension time.** The application has no time at `background` that the system promises; nothing was observed on a device.
- **Debugging.** `ContentPolicy::devToolsEnabled` enables `WebView.setWebContentsDebuggingEnabled`; the HTML path of the loopback server is
  not offered ([#1090](https://github.com/BareNative/WebFront/issues/1090), not justified by the spike).

## Tests

The session is tested on a desktop host over a double of the Java host (`test/unit/AndroidSessionTests.cpp`: origin rules, message order, sends
from any thread, shutdown during a send) and on the emulator by `test/mobile/RunAndroidDirectView.sh` (CI job `android-direct-view`, every pull
request): a real application whose page calls C++ and is called back, with a second connection, a framed document that gets no channel,
a range, a missing resource, no `INTERNET` permission and no socket in `LISTEN` for its uid. The same job runs `RunAndroidLifecycle.sh` on the
application it just built (see above).
