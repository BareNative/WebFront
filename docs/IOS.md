# iOS and iPadOS

`webfront::frontend::UIKitWKWebViewFrontend` shows the page of a WebFront application in a `WKWebView` that a UIKit view controller of
your application holds. **There is no listening socket**: the page and its resources come from the engine's own scheme
(`webfront://app`, a `WKURLSchemeHandler` answered by the application's server over a connection that crosses no network), and the
bridge goes through a script message handler with reply ([ADR-017](adr/ADR-017-acces-direct-aux-frontends.md)). No ATS exception is
needed. The wire format and the contracts of the bridge are those of every other frontend.

> **Level.** Nothing here is a supported platform yet: see [ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md) (level S3) and the
> limits at the end. The frontend was run on the iOS 27.3 simulator only.

## Using it

From an installed WebFront or a Swift Package, see [DISTRIBUTION](DISTRIBUTION.md#ios-and-ipados). In a checkout:

```cmake
# CMAKE_SYSTEM_NAME iOS: cmake -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake (docs/CROSS_COMPILING.md)
add_executable(MyApp main.cpp ui/index.html)
target_link_libraries(MyApp PRIVATE WebFront::WebFront)
webfront_link_uikit(MyApp)                                     # defines WEBFRONT_EMBED_UIKIT, links UIKit and WebKit
webfront_uikit_bundle(MyApp IDENTIFIER com.example.MyApp)      # the Info.plist with the scene manifest
```

```cpp
#include <webfront/WebFront.hpp>
#include <webfront/frontend/UIKitHost.hpp>

using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::DefaultFS, webfront::frontend::UIKitWKWebViewFrontend>;
std::unique_ptr<App> application;

int main(int argc, char** argv) {
    return webfront::frontend::runUIKitApplication(argc, argv, [](void* viewController) {
        application = std::make_unique<App>(webfront::WebFrontConfig{.port = "0", .documentRoot = /* or an embedded provider */ "",
                                                                    .directView = true, .listen = false});
        application->cppFunction("twice", [](int value) { return 2 * value; });
        webfront::frontend::UIKitWKWebViewFrontend::attachTo(viewController);
        application->show("index.html");  // returns once the view is attached: the system owns the main loop
    });
}
```

- **The system owns the loop.** `show()` attaches the view and returns; the server stays up. `requestClose()` removes the view.
  The frontend never runs or closes a loop. Call `attachTo()` and `show()` on the main thread.
- **Scenes.** With the SDK of iOS 26 and later UIKit stops an application that does not adopt the scene lifecycle. `UIKitHost.hpp` does it
  for you (the scene delegate class `WebFrontSceneDelegate`, named by the Info.plist `webfront_uikit_bundle()` writes); an application
  that has its own scenes calls `attachTo()` with the view controller of its scene instead.
- **Several scenes (iPad windows).** Each scene is one view and one `UI`: call `UIKitWKWebViewFrontend::openScene(viewController, page)` from
  `scene:willConnectToSession:` of the further scene, and `closeScene(viewController)` when it disconnects (its connection closes like a
  lost one, ADR-004). Scenes share the application's functions and handlers and nothing else: two scenes are two `UI`, with their own
  connections, messages and pageId. Only the first scene is published as the native window (`NativeWindowKind::uikit`).
- **Threads.** The engine delivers messages on the main thread. The bridge hands each one to the server's execution context before any
  application decoding, so a callback never runs on the main thread unless you decide it (`ui.uiExecutor()`); C++ sends from any thread
  and returns to the main thread for the engine. The completion rules are those of the HTML path ([ASYNC_EXECUTION](ASYNC_EXECUTION.md));
  no difference was found. The public API shows `void*` for view controllers and no Objective-C type: a Swift host (a target of the Swift Package, compiled with C++ interoperability or an Objective-C++ file) passes
  `Unmanaged.passUnretained(controller).toOpaque()`.
- **SwiftUI.** The library has no SwiftUI view: see [below](#in-a-swiftui-application) for the few lines an application writes.
- **Video.** A `<video playsinline>` plays in the page, on an iPhone too (`allowsInlineMediaPlayback`). The rules of WebKit on what may start
  without a touch stay: a page starts a video by itself only when it is muted.
- **`directView` is required.** The HTTP path would need a listening socket; use it only to debug the page from a browser.
- **Distribution.** Use an embedded provider (`NativeAppWithAssets<Provider>`): the application starts no development server and
  downloads nothing at run time.

## In a SwiftUI application

WebFront is headers of C++: a SwiftUI view would be Swift that it compiles for you, which [ADR-033](adr/ADR-033-distribution-par-plateforme.md)
leaves out while UIKit is reached without it. The application writes the view, over a controller that it keeps:

```swift
@MainActor
final class WebFrontPage {
    static let shared = WebFrontPage()
    let controller = UIViewController()
    private init() { webfront_start(Unmanaged.passUnretained(controller).toOpaque()) }  // C++: attachTo(controller), then show()
}

struct WebFrontView: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> UIViewController { WebFrontPage.shared.controller }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
}
```

- **Keep the controller**, as `shared` does here. SwiftUI removes and makes its views as it likes; with a controller of its own the page,
  its state and its `UI` stay when the view goes and comes back. `attachTo()` does not retain the controller.
- `webfront_start` is a C function of the application (`extern "C"`), declared in its bridging header: Swift needs no C++ interoperability.
- The scene is SwiftUI's own: do not name `WebFrontSceneDelegate` in the `Info.plist`, nor call `runUIKitApplication()`.

`test/mobile/swiftui/` is that application, which `test/mobile/RunIosSwiftUI.sh` builds with `swiftc` and runs on the simulator in CI: the
page calls C++, SwiftUI hides the view and shows it again, and the page must still be the same one.

## What it does

| Subject | Behaviour |
| --- | --- |
| Origin | `webfront://app` is a secure context: `crypto.subtle`, `localStorage`, ES modules and `Range` requests work. |
| Channel | A script that runs at the start of the main document gives `WebFront.js` its channel. The handler name is a secret of the launch. A frame, or any origin other than `webfront://app`, is refused: a same-origin `iframe` sees no channel and no handler. |
| Binary data | Each byte of a message is one character of a string (no base64); `fetch` on the scheme carries bodies without any encoding. |
| Compression | WebKit does not decode `Content-Encoding: gzip` of an application scheme: resources are served as they are, never compressed. |
| Navigation | The application's own origin loads in the window; `http`, `https`, `mailto` and `tel` links go to the system; everything else is cancelled. |
| Lost web process | The connections of the page close, then `ViewOptions::webProcessLost` decides: `reload` loads the page again as a new `UI`. |
| Attestation | `ui.isEmbeddedView()` is true for the page of this window ([view association](FRONTENDS.md#view-association)). |

## Standard web behaviours

What a page expects of a browser, in a `WKWebView` under UIKit (the equivalent of the AppKit work of #446):

| Behaviour | Status |
| --- | --- |
| `alert`, `confirm`, `prompt` | A `UIAlertController` presented by the scene's view controller (`WKUIDelegate`); only for the application's own frames, dismissed otherwise or when no window is on screen. `ViewOptions::answerScriptDialog` answers them for tests (run on the simulator). **Qualified by hand** on the iOS 27.3 simulator (`WEBFRONT_TEST_REAL_DIALOGS=1`, screenshot of the box): the box appears; answering it by a tap is not automated. |
| External links, `mailto:`, `tel:` | `http`, `https`, `mailto` and `tel` leave the window and open in the system; any other scheme is cancelled. |
| File chooser | Offered by the system's own picker for `<input type="file">`: no WebFront code, none to configure. Not run on a device. |
| Downloads | **Not supported.** WebKit starts no `WKDownload` for a response of an application scheme: a main-frame navigation to `Content-Disposition: attachment` (or to a type the engine cannot show) is cancelled and logged, the page stays. Fetch the resource and save a Blob from the page (`fetch` of the scheme works, tested). |
| Virtual keyboard, safe areas, orientation, iPad window sizes | The view fills its view controller's `view` and follows it (`autoresizingMask`); WebKit moves the content for the keyboard and exposes the safe areas as `env(safe-area-inset-*)` with `viewport-fit=cover`. Not measured beyond the simulator's portrait phone. |
| Back and forward gestures | `allowsBackForwardNavigationGestures` is on (set, not exercised: the simulator test has no history). |
| Popups (`window.open`) | Refused, as on the desktop frontends. |
| Window service (ADR-020) | Absent: a call of `webfront.services.window.*` rejects with the readable code `window.notOpen` (this frontend publishes no window control: nothing to move, resize or give a menu or tray). No silent failure; tested. |

## Lifecycle

The system owns the loop and may suspend the application or end its web content process. WebFront maps these events to the contracts
that exist, and replays nothing:

| Event | What happens |
| --- | --- |
| Background, suspension, foreground | The bridge crosses no socket, so nothing disconnects: the page and its connections are those the application left. `observeLifecycle()` tells `Lifecycle::background` (a background task is held until `foreground` or its expiry, so that the application can stop and join its own tasks), `foreground`, `memoryWarning`. No task or subscription is created or duplicated by a resume. |
| Web content process ended (crash, memory) | The page's connections close; a call in flight fails like a disconnection (ADR-004). `ViewOptions::webProcessLost` (`setDefaultOptions()`) decides: `reload` loads the page again as a **new `UI`** (`onUIStarted`, `ui.pageId()` attach the state again), the former `UI` receives nothing. |
| Scene disconnected | `closeScene()` (see above): its connection closes as a lost one. The last scene closes the frontend. |
| Process terminating | `Lifecycle::terminating` after the views were closed and their connections failed. The system gives no time to join tasks then: do it at `background`. |

`test/mobile/RunUIKitLifecycle.sh` runs these on the simulator: it kills the real web content process, checks the pending call and the
new `UI`, and posts the system's background, memory warning and foreground notifications.

**Not automatable, to qualify by hand on a device:** a real suspension of the process (the simulator does not suspend), the system
ending the web content process for memory under pressure, and the time the system really grants at `background`.

## Examples and development loop

`examples/ios/` is a project of its own (the iOS toolchain file is required):

```bash
cmake -S examples/ios -B build-ios -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake \
      [-DWEBFRONT_LIFE_ASSETS=<LifeUI.hpp generated by wf embed>]
cmake --build build-ios
xcrun simctl install booted build-ios/WebFrontHelloIos.app && xcrun simctl launch booted org.webfront.examples.hello
```

`WebFrontHelloIos` is the Hello World (its page calls the application over the channel); `WebFrontLifeIos` is the Game of Life of the
README walkthrough with its React interface embedded, built only when `WEBFRONT_LIFE_ASSETS` names the header `wf embed` generated. Both
were run on an iPhone and an iPad simulator. CI builds and runs both on an iPhone simulator (job `ios-life`, `test/mobile/RunIosExamples.sh`,
with the interface that the Linux desktop job embedded): the page of the Game of Life takes one step, and must show the generation that
`life.step` computed. To run it yourself: `LIFE_ASSETS=<path of LifeUI.hpp> test/mobile/RunIosExamples.sh build-ios-examples`.

The interface is developed on the desktop with the same page (`wf dev`, then the desktop frontends), then packaged. On the simulator or a
device, `ContentPolicy::devToolsEnabled` (true by default) makes the view inspectable: Safari's Develop menu lists it, with the Web
Inspector and the console. Turn it off for a distributed application.

## Limits

- No native rendering surface (ADR-031): a scene of the application drawn with Metal beside the page or under it has no adapter here. The
  frontend it was waiting for exists; what is missing is a container that lends a `CAMetalLayer` of the scene, its geometry with the safe areas
  and the keyboard, its suspension in the background before the release deadline of the system, and a device to qualify it on (#904).
- One page per scene; no secondary windows, window control or menus (`WindowOptions` is ignored).
- Reading the bytes of a refused attachment with `fetch`, right after the refused navigation, fails now and then (`Load failed`); `RunUIKitDirectView.sh` records it without failing, and requires that the page stays alive.
- Suspension was not observed on a real device; do not rely on more than the table above.
- Not qualified on a physical iPhone or iPad, nor on an iOS older than 27.3.
- The application's MCP (ADR-030) and the code mode of the agent (ADR-032) are not offered on iOS: the first needs a loopback listener, which this direct mode does not open, and the second a sandboxed Worker view that was not qualified on WKWebView under UIKit. The examples do not include them.

- The engine keeps no cookie for the origin of a direct view, so [bound HTTP reads](HTTP_ASSETS.md) do not work there: use a route
  that takes its grant another way, or the bridge.

## Tests

CI runs them: `ios-simulator` on every pull request (unit scenarios, one process each through `RunUnitScenarios.sh` as CTest does on a desktop, since several scenarios assume they are alone with the static state of the mock sockets; `RunUIKitDirectView.sh`, `RunUIKitLifecycle.sh`, `RunIosSwiftUI.sh`, on the simulator of the macOS runner), `ios-life` on every pull request (the examples and the shared Jasmine suite, below) and `ios-consumer` weekly and into `master` (`RunIosConsumer.sh`). `test/mobile/BootSimulator.sh` boots a simulator for them. A failing job fails the check; nothing is skipped silently.

`test/mobile/` builds the unit scenarios that need nothing of a desktop and `webfront_uikit_direct_view`, a real application that
`test/mobile/RunUIKitDirectView.sh` installs on a booted simulator: it checks the handshake over the channel, calls in both directions,
a 70,000-byte typed array, an error and a missing function, the view attestation, a second connection, the refusal of a frame, a POST
body, a `HEAD` and a `Range` request, a second scene with its own `UI`, and that the process listens on no TCP port.

The shared Jasmine suite of `test/web/suite/` runs over the direct view too, with its expectations unchanged. A desktop job builds the
page (`test/web/suite/direct/`), since iOS starts no process; `webfront_uikit_jasmine` holds it with the C++ callbacks of `webtest`, and
`test/mobile/RunUIKitJasmine.sh <webfront_uikit_jasmine.app> <pages>` installs it on the booted simulator, prints each failure and ends
with the status of the suite; `<pages>` is what the desktop case `DirectSuitePages` leaves in `test/web/web-suite-project/pages`. `skipped.mjs`, beside the page, names each spec that does not run and why: a framed page, a WebSocket, a page
served over HTTP, a cookie, a native process.
