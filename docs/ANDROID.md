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
- **One page.** No secondary window. A lost render process closes the page's connections and the view is not made again
  ([#1085](https://github.com/BareNative/WebFront/issues/1085)); dialogs, downloads, file choosers and permissions are not handled either
  ([#1086](https://github.com/BareNative/WebFront/issues/1086)).
- **Debugging.** `ContentPolicy::devToolsEnabled` enables `WebView.setWebContentsDebuggingEnabled`; the HTML path of the loopback server is
  not offered ([#1090](https://github.com/BareNative/WebFront/issues/1090), not justified by the spike).

## Tests

The session is tested on a desktop host over a double of the Java host (`test/unit/AndroidSessionTests.cpp`: origin rules, message order, sends
from any thread, shutdown during a send) and on the emulator by `test/mobile/RunAndroidDirectView.sh` (CI job `android-direct-view`, every pull
request): a real application whose page calls C++ and is called back, with a second connection, a framed document that gets no channel,
a range, a missing resource, no `INTERNET` permission and no socket in `LISTEN` for its uid.
