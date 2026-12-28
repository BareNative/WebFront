# Native rendering surfaces

`include/webfront/components/graphics/` is an optional component: the contract by which an application presents its
own scene, with its own GPU device and at its own rate, into a surface of a host, beside or under a web interface
([ADR-031](adr/ADR-031-surface-de-rendu-natif.md)). Nothing else of WebFront includes it, and it needs no graphics
SDK, JNI, UIKit nor CEF.

**What this delivers is the contract and its first desktop adapters** (Linux, macOS and Windows, #901), not a port to every host: the desktop
adapters route inputs by regions over a proven overlay, which the public API of macOS does not allow today (#902), the [interface texture](INTERFACE_TEXTURE.md) of a windowless CEF view is supported on one Linux configuration and on one Apple M2, with uploaded pixels elsewhere on Linux (#903), Android and iOS have an adapter each, run on an emulator and on a simulator only ([Android](ANDROID.md#a-native-scene-with-the-page), [iOS](IOS.md#a-native-scene-with-the-page), #904), and the displayed
rate was measured up to 120 Hz on Windows and on 60 Hz screens elsewhere ([matrix](NATIVE_RENDERING_MATRIX.md#displayed-cadence-and-latency)). See [what is verified](#what-is-verified).

The application side, with an engine thread, commands and telemetry, is the [native rendering example](NATIVE_RENDERING_EXAMPLE.md).

## Which layout to choose

**Start with the web view of the system**, in the native window of the platform. CEF is a last resort.

| You need | Choose |
| --- | --- |
| A scene with its interface, whatever the engine | **the web view of the system over the scene** on [Windows](NATIVE_RENDERING_WINDOWS_OVERLAY.md) and [Linux](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene), once the window has proved it at run time |
| The same on macOS, or where the overlay is refused | **the web view of the system beside the scene** ([Windows](NATIVE_RENDERING_WINDOWS.md), [macOS](NATIVE_RENDERING_MACOS.md), [Linux](NATIVE_RENDERING_LINUX.md)) |
| An interface inside the image of the engine (placed in the 3D scene, captured with it), on Linux | last resort: [the page as a texture](INTERFACE_TEXTURE.md#before-you-choose-cef), which downloads and ships CEF |

## Who does what

| Object | Owner | Released by |
| --- | --- | --- |
| GPU device, queues, swapchain, presentation policy | the engine (the application) | the engine |
| Interface loop and container (widget, Activity layout, UIKit scene) | the host | the host, never WebFront |
| Session, mounted view, subscription, view proof | the application, through `Session` | `detach()` or its destructor |
| Surface of one **generation** | made by the host, lent by the session | the host's `release`, once, after the last borrow, on the interface thread |
| Borrow (`Lease`) | the engine | `release()` or its destructor, on any thread |

A session is not a connection nor a generation: a view may lose its connection and get it back while the surface stays,
and a surface may disappear and return while the view stays.

A host implements `SurfaceContainer` (`Host.hpp`): `offer()` says what it can do, `mountView()` mounts a web view that
loads the URL it is given, `watch()` reports the container's notifications. Every one is called on the interface thread.
Its loop is one a `frontend::UIExecutorHost` serves: `attach(wake)` on the interface thread, `drain()` when woken.

## Threads

| Thread | What runs there |
| --- | --- |
| Interface | `attach`, `remount`, `detach`, `awaitIdle`, the container's events, the session's listener, native releases |
| Engine | `borrow`, submission, returning the lease, `wait`; WebFront creates none |
| Server | the `cppFunction` callbacks of the views |

A host operation called elsewhere is refused (`wrongThread`). `requestDetach()` and `defer()` are accepted from any
thread and run on the interface thread. `attach` returns before the next turn of the loop and starts none. A thread that
holds a lease must never wait for the interface thread (`invokeOnUIThread`): it would wait for itself.

## One window for the three systems

`frontend/SceneWindow.hpp` opens the window of the system, chooses how the images of the engine reach it, proves the overlay
when it is asked for, and attaches the session, in one call (ADR-034). The same source builds on Windows, Linux and macOS;
the window is over the [adapter](#desktop-adapters) of the target, with the web engine of the system, never CEF.

```cpp
#include <webfront/frontend/SceneWindow.hpp>
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/WebFront.hpp>

int main() {
    // The application serves its page and opens nothing: the window below shows it.
    webfront::WebFrontWithFrontend<webfront::frontend::ServerOnlyFrontend> app{webfront::WebFrontConfig{.port = "0"}};
    app.start();

    webfront::scene::Options options;
    options.title  = "My scene";
    options.url    = "http://127.0.0.1:" + std::string(app.port()) + "/";
    options.proofs = app.viewProofs();
    // options.importProbe = presenter.importProbe();  // Linux: the proof that the images of the engine are imported
    auto window = webfront::scene::Window::open(options);
    if (!window) {
        std::cerr << toString(window.error().step) << ": " << window.error().reason << '\n';
        return 1;
    }
    // ... an engine thread borrows from window->surface() and presents ...
    window->runUntilClosed();
    // ... the engine stops submitting ...
    return window->shutdown() ? 0 : 1;  // false when something is still borrowed after 5 s
}
```

- **Nothing degrades unasked.** The default is the panel, which every system offers. `Layout::overlay` fails where the system
  does not prove it, macOS included, unless `panelFallback` is set. On Linux the opening fails when no import is proved, unless
  `cpuCopyFallback` accepts a copy of each image by the CPU. `refused()` says what a fallback replaced, and why.
- **A failure says its step and its reason**, and leaves no window behind. Each wait of `open()` is bounded by `Options::within`.
- **What one system alone has** stays in its adapter: `Options::adapt` sees its options before the window is made (the profile
  folder of WebView2, the sandbox of WebKitGTK), and `native()` gives its window.
- An engine that measures the window from its own thread holds a `scene::EngineThread` there: it makes the thread see real pixels
  on Windows, and does nothing elsewhere.

An application that lives in a loop of its own does not use this window: it attaches a session to the adapter as below.

### Regions, work on the loop and closing

**Regions.** With `InputRouting::regions`, the window holds what the page's [regions](#regions-published-by-the-page) need.
`scene::Regions` is made on the application before it starts, then given to the options: the window binds it to its session,
routes its inputs and keeps the router in step. The engine takes the inputs of the scene from `inputs()`.

```cpp
webfront::scene::Regions regions{app};   // before app.start(): it registers the functions of the page
regions.onRegions([&](const auto* published, const auto& geometry) { /* draw under the panels */ });
app.start();

options.layout       = webfront::scene::Layout::overlay;
options.overlayInput = webfront::graphics::InputRouting::regions;
options.regions      = regions;          // the window holds them: nothing to route nor to synchronize
auto inputs          = regions.inputs(); // the engine's thread takes the inputs of the scene from here
```

Without `Options::regions`, an application mounts its own router and channel, and calls `routeInputs()` itself.

**Work on the loop.** `window->executor().scheduleAfter(delay)` is a sender which completes on the interface thread, on the
three systems, no sooner than the delay. A stop request ends it, and the end of the loop completes it stopped: nothing runs
after the window. A periodic work waits again each time it has run:

```cpp
webfront::Task poll(webfront::frontend::UIExecutor loop, std::stop_source over) {
    while (!interrupted)   // a flag a signal handler set
        co_await loop.scheduleAfter(std::chrono::milliseconds(50));
    over.request_stop();
}
```

**Closing from elsewhere.** `runUntilClosed(token)` also returns once a stop is requested, from any thread: the window
closes as its user would close it.

```cpp
std::stop_source over;
auto watch = app.spawn(poll(window->executor(), over));
window->runUntilClosed(over.get_token());
watch.requestStop();   // the window closed first
```

## Presenting from Vulkan

`components/graphics/VulkanPresenter.hpp` shows the final image of a Vulkan engine in the surface it borrowed, on Windows,
Linux and Android, with the same code (ADR-034). The engine keeps its instance, its device and its queue, and lends them; the presenter owns
what links an image to the screen: the swapchain of the window, the ring of exported DMA-BUF images, or the buffer of a copy by
the CPU. It needs the Vulkan headers, and links nothing.

```cpp
#include <webfront/components/graphics/VulkanPresenter.hpp>
using webfront::graphics::VulkanPresenter;

// The engine makes its instance and its device with what the presenter needs, besides its own extensions.
auto instanceNames = VulkanPresenter::instanceExtensions();
auto deviceNames   = VulkanPresenter::deviceExtensions(vkGetInstanceProcAddr, instance, physicalDevice);
// ... and picks a queue family for which VulkanPresenter::canPresent(...) is true.

auto presenter = VulkanPresenter::create({.getInstanceProcAddr = vkGetInstanceProcAddr,
                                          .instance            = instance,
                                          .physicalDevice      = physicalDevice,
                                          .device              = device,
                                          .queue               = queue,
                                          .queueFamily         = family,
                                          .extensions          = {deviceNames.begin(), deviceNames.end()},
                                          .queueLock           = &queueLock});
options.importProbe = presenter->importProbe();              // then scene::Window::open(options)
presenter->presentAs(window->configuration().presentation);  // what the session was given

// On the thread of the engine, for each frame:
if (auto lease = surface.borrow()) {
    const auto shown = presenter->present(std::move(*lease),
                                          {.image = image, .width = width, .height = height, .layout = VK_IMAGE_LAYOUT_GENERAL},
                                          [&] { imageIsFree = true; });
    if (!shown && !shown.error().transient)
        report(shown.error().reason);
}
```

- **The image is copied, on the GPU**, by a command submitted after those of the engine: an image (`VulkanImage`) or a buffer that
  a shader wrote (`VulkanBuffer`). An engine that wants to save that copy borrows the surface and presents by itself.
- **The bytes are never converted.** The images are B8G8R8A8 or R8G8B8A8, UNORM or SRGB (`Options::format`), as they must be
  shown, with an alpha of 1. A window of Android takes R8G8B8A8 only, one of Windows usually B8G8R8A8.
- **A frame that is not shown is either transient or a failure.** Transient: the window was resized, hidden or replaced
  meanwhile, or the host still reads every image; draw the next one. In both cases `done` does not run, and the image is still
  the engine's.
- **The queue is shared.** Its lock is taken around each use, from the caller's thread and from the presenter's own; without a
  lock, the queue must be the presenter's alone. The engine does not hold it when it calls `present()`.
- **The surface goes back by itself**, between two frames too: a window keeps its swapchain, and its lease, until the host asks
  for the surface. Call `stop()` before joining the thread of the engine, and destroy the presenter before the device.
- **Nothing is chosen in place of the application.** Where the host imports none of the images, `present()` fails, unless
  `presentAs()` said that the session was given `cpuImageCopy`.

## Presenting from Metal

`components/graphics/MetalPresenter.hpp` does the same on macOS and iOS for a Metal engine, which lends its command queue. It uses Metal
through the Objective-C runtime (with Clang, whose Blocks are on by default there): no Metal header, no link, and the objects are pointers, as metal-cpp or a `__bridge` cast gives
them.

```cpp
#include <webfront/components/graphics/MetalPresenter.hpp>

auto presenter = webfront::graphics::MetalPresenter::create(queue);  // an MTLCommandQueue
// On the thread of the engine, for each frame:
if (auto lease = surface.borrow()) {
    const auto shown = presenter->present(std::move(*lease), webfront::graphics::MetalTexture{.texture = texture}, [&] { textureIsFree = true; });
    if (!shown && !shown.error().transient)
        report(shown.error().reason);
}
```

The rules are those of the Vulkan presenter: a copy on the GPU, bytes never converted, transient or failed frames, `stop()` before
joining the engine. The differences:

- the source is an `MTLTexture` (`BGRA8Unorm` or `BGRA8Unorm_sRGB`) or an `MTLBuffer` (`MetalBuffer`). R8G8B8A8 is refused: a
  `CAMetalLayer` has no such format;
- the layer follows the engine: its device, its format and the size of its images, which the compositor scales to the window;
- the lease goes back when the command buffer completes, and `done` runs on a thread of Metal;
- there is nothing to prove nor to negotiate: neither `importProbe()` nor `presentAs()`.

## Sequence 1: a desktop window

```cpp
#include <webfront/components/graphics/Session.hpp>

using namespace webfront::graphics;

AttachOptions options;
options.capabilities.preferred = {Composition::adjacentViewport, Presentation::nativeTarget, InputRouting::toolkit};
options.url                    = pageUrl;
options.proofs                 = app.viewProofs();          // only for a view that must reach guarded functions
options.listener               = [](const SurfaceSnapshot& state) { log(state.diagnostic); };

auto session = Session::attach(loop.executor(), myContainer, std::move(options));  // interface thread
if (!session)
    return report(session.error().message);                 // why, including each refused configuration
```

1. The host's adapter announces the surface: `events->surfaceAvailable({.kind, .handle, .release, .geometry})`. It first
   takes its own reference on the native object and gives it back in `release`.
2. The engine, on its thread, borrows, draws and returns the lease once the GPU no longer uses the surface:

```cpp
auto surface = session->surface();                          // copyable, any thread
for (std::uint64_t seen = 0; running;) {
    if (auto lease = surface.borrow(); lease && lease->current()) {
        void* target = lease->native();                     // read before the lease moves
        engine.present(target, std::move(*lease));          // paced by the swapchain; released when the fence signals
        continue;
    }
    // Nothing to draw into (no surface, suspended, hidden): sleep until the state changes instead of looping.
    const auto state = surface.wait(seen, std::chrono::milliseconds(100));
    seen             = state.revision;
    if (state.state == SurfaceState::detached)
        break;
}
```

3. A resize is `geometryChanged(generation, geometry, sequence)`; a lost swapchain target is `surfaceLost(generation, why)`
   then a new `surfaceAvailable`. Lost or replaced generations refuse new borrows at once; `current()` turns false.
4. The user closes the window: `containerClosed()`. The view and the subscription are destroyed, every surface is
   released when its last lease returns, the handle answers `attached() == false`.

A host that creates its surface asynchronously asks `surfaceRequested()` first and passes the ticket to the result: a
creation that completes after a later one is refused (`superseded`) and released.

## Desktop adapters

`Desktop.hpp` is the path the desktop adapters (GTK 4, Win32, Cocoa) share, so that each one writes only its toolkit
(#923). It adds no dependency, starts no loop and keeps no window: `show()` keeps its contract and a host with its own loop
keeps it too.

| Piece | What it does |
| --- | --- |
| `DesktopContainer` | The `SurfaceContainer` an adapter derives from. It keeps the session's events and numbers the creations of the surface (tickets), the geometry notifications (sequences) and the generation. The adapter implements `offer()` and `mountView()` and reports its window's life: `windowSurfaceRequested()`, `windowSurface()`, `windowSurfaceFailed()`, `windowSurfaceLost()`, `windowResized()`, `windowSuspended()`/`windowResumed()`, `windowClosed()`, `windowLost()`. A report with no session watching is ignored, and the surface that goes with it is released at once. |
| `planViewLoad()` | Judges the URL of `ViewRequest` with the application's `BoundContentPolicy`, as an embedded frontend judges a navigation, and gives the script of the view's proof (`viewLaunchScript(request.launch)`) to run at the start of its documents. The adapter applies `allowsNavigation()` to every later navigation. |
| `attachDesktop()` | Attaches a session on the interface thread of a loop, from any thread, and returns a `std::future`. It never runs the attachment itself nor a loop: the future is ready after the loop turned. A loop that cannot run it answers `AttachError::noInterfaceLoop`. |
| `adapterConformance()` | The fixture every adapter passes (`AdapterConformance.hpp`): deferred creation, refusal and recovery, an offer of nothing, loss of the target, resize, closing during a borrow and the end of the loop after the release, and two windows that do not disturb each other. It needs no test framework: it returns what it found wrong. |

An adapter provides an `AdapterDriver` over its toolkit and runs the fixture. The test host does so without a GPU
(`test/unit/GraphicsDesktopTests.cpp`); the real adapters run the same scenarios in a real window.

Configuring an application: `webfront_use_native_rendering(<target>)` (`cmake/WebFrontGraphics.cmake`) takes the web engine of the
system, as `webfront_use_native_window()` does and never CEF, finds the headers of Vulkan on Windows and Linux, and defines
`WEBFRONT_NATIVE_SCENE`. When something is missing it stops the configuration and says what to install; with `OPTIONAL` it leaves
the target as it was, and the application tests that definition. `WEBFRONT_VULKAN_INCLUDE_DIR` names the headers of Vulkan when
they are not found: `find_package(WebFront)` downloads nothing, a build with `add_subdirectory` takes the pinned ones.

```cmake
add_executable(viewer main.cpp)
target_link_libraries(viewer PRIVATE WebFront::WebFront)
webfront_use_native_rendering(viewer)
```

An engine that presents by itself with something else than Vulkan calls `webfront_use_native_window()` and the lower-level
`webfront_link_graphics(<target>)`, which marks a program as hosting surfaces. In WebFront's own build, `-DWEBFRONT_ENABLE_NATIVE_RENDERING=ON` asks for the adapters and the
native rendering example, and is off by default: the ordinary configuration needs no graphics SDK, and `GraphicsConsumer`
checks that the headers need none either.

### Window services

The windows of the three desktop adapters also take the same few calls, so that an application does not write them per system
(ADR-034). They belong to the interface thread, and do nothing once the window has closed.

| Service | Effect |
| --- | --- |
| `Options::background` | `0xRRGGBB` where neither the scene nor the page has drawn, such as before the first frame. Black on Windows and the theme's colour elsewhere when it is not set |
| `Options::darkTheme` | a dark or light window, `prefers-color-scheme` of the views included; the session decides when it is empty |
| `setTitle(text)` | the title, in UTF-8 |
| `setFullscreen(on)`, `isFullscreen()` | full screen and back; a request that Linux and macOS answer after some turns of the loop. The geometry is republished as for a resize |
| `renderContent()` | the scene and the page as the window shows them, without its frame, as a `graphics::WindowCapture` (`WindowCapture.hpp`), or the reason why the system gave nothing |

What differs from one system to the other is in each guide.

### What the page asks of its window

The page of these windows has the [window service](FRONTENDS.md#window-control-persistence-and-menus) of any embedded view,
once the application constructs it: nothing else to write, and nothing of the window system.

```cpp
#include <webfront/services/window/WindowService.hpp>

const webfront::services::Window windowService{app};
```

```js
import {windowService} from '@webfront/services';

const view = windowService();
await view.setTitle('blink.vox');
await view.onWindowClosed(page => dockAgain(page));
await view.openWindow('panel.html', {title: 'Layers', width: 360, height: 480, rememberAs: 'layers', satellite: true});
```

`openWindow()` shows another page of the application in a window of its own: the page alone, with no scene, no surface and no
overlay to qualify. It has a proof of its own, runs on the loop of the first window and closes with it; `closeWindow()`,
`onWindowClosed()` and `rememberAs` do what they do beside a window of a frontend. `window->windowControl()` gives the host
the same control as the page, on the interface thread, and `app.openSecondaryWindow(page, options)` the same second window.

| | Linux | Windows | macOS |
| --- | --- | --- | --- |
| Position, always on top, screens | X11 only | yes | yes |
| Application menu | menu bar in the window, over the scene and the page | menu bar; its shortcuts while the page has the keyboard | in the menu bar the application made (`NSApplication.mainMenu`); `window.unsupported` without one |
| Units of `resize()` and of a placement | logical units of the content | pixels of the outer window | points of the frame |
| Size given to `openWindow()` | content, logical units | content, logical units | content, points |

The size of the page's `resize()` is that of the whole window, the scene and the panel; `Window::resize()` of an adapter is that
of the scene. The view of a windowless interface and those of Android and iOS are in no such window: the service still answers
them `window.unsupported`. A second window whose page fails to load stays open, where a frontend closes it: its content is then
the engine's own error page.

## Sequence 2: a mobile view that is recreated

The application holds the `Session` outside the Activity (or the scene's view controller).

1. `onCreate`: `Session::attach` with the adapter's container. `surfaceCreated`: take `ANativeWindow_acquire`, then
   `surfaceAvailable`. A UIKit scene announces its `CAMetalLayer` the same way.
2. `onPause` / `sceneDidEnterBackground`: `suspend()`; new borrows are refused. Suspending waits for nothing. An
   Activity still gets `surfaceDestroyed` when its surface goes; a scene may stay in the background without ever losing
   its layer, and UIKit requires the GPU to be unused by the time the callback returns. So `sceneDidEnterBackground`
   suspends, then **waits until idle** (the loop of step 3), then runs the engine's quiescence before returning.
   `awaitIdle` counts surface borrows only: quiescence is the application's own operation, which returns once the engine
   acknowledged the suspension, will submit nothing before the resume, and its queues are empty.
3. `surfaceDestroyed`: `surfaceLost`, then **wait until that surface was given back before returning**. `events` is what the
   callback's container received. It answers for its own surface even once a remount left that container or the session was
   detached: its notifications are ignored then, its surface already revoked, but the engine may still hold a borrow of it.

```cpp
static_cast<void>(events->surfaceLost(generation, "surfaceDestroyed"));  // ignored if that container was left
for (;;) {
    const auto status = events->awaitRelease(generation, std::chrono::seconds(1));
    if (status && *status == IdleStatus::idle)
        break;                                               // given back: the only answer that allows returning
    if (!status || *status != IdleStatus::timedOut)
        std::abort();                                        // nothing was waited for: returning would be unsafe
    log("the engine still holds a borrow of the surface");
}
```

   The adapters of WebFront do it: [Android](ANDROID.md#a-native-scene-with-the-page), and [iOS](IOS.md#a-native-scene-with-the-page) for a
   scene that goes to the background, with the same `awaitRelease` after `suspend()` and a bounded patience.

4. The Activity is recreated. Either the adapter keeps the view outside the Activity and keeps its container, and only
   announces the new surface: view and proof are unchanged. Or the view dies with the Activity: `containerLost()`, then
   `session.remount(newContainer)`, which mounts a new view with a new proof, on the same configuration.
5. `onResume`: `resume()`. A new mount starts active: a suspension belongs to the container it was asked for.
6. The system removes the scene: `containerClosed()`. Late notifications of a former container change nothing.

Two scenes are two sessions with no shared state.

## Release deadlines

- Revocation is asynchronous: losing, replacing or detaching never waits for the engine.
- `awaitIdle(timeout)`, and `ContainerEvents::awaitRelease(generation, timeout)` for one surface, are the only waits, for a host whose
  system demands them. `idle`: nothing is borrowed and revoked
  surfaces are released. `timedOut`: nothing was released under a borrow, and returning from a callback that removes the
  surface is not safe: wait again. `presenting`: the surface is still available; suspend or lose it first.
- A release runs exactly once, on the interface thread. Close the loop only after `detach()` and `idle`: releases left
  when a loop ends run at the next interface operation of the session, and are otherwise not run at all, rather than
  called from another thread. If every wake of the loop fails and both the session and the container's events are gone,
  a queued release is not run either.

## Capabilities and fallbacks

A configuration is a composition (`adjacentViewport`, `overlay`, `uiTexture`, `uiTextureUpload`), a presentation (`nativeTarget`,
`imageImport`, `cpuImageCopy`) and an input routing (`toolkit`, `page`, `regions`). The container offers, the
application asks for one and lists the fallbacks it accepts, in order. Only those can be selected: WebFront never moves
to a CPU copy, a video or an external browser by itself. The selection is `session.selection()`; a refusal names each
configuration and what it lacks. A remount requires the same configuration (`capabilitiesChanged` otherwise).

A host without graphics support answers `Offer::none(why)`: the application keeps its other way to show images
([image streams](IMAGE_STREAMS.md), [video](VIDEO.md)) if it chooses to.

## The interface texture

With `uiTexture`, a view without a window paints the interface and the engine composites it into its own image
([ADR-031](adr/ADR-031-surface-de-rendu-natif.md), section 11). `UiTexture.hpp` is the exchange between the view's
adapter and the engine. The engine gives it a factory of textures; a texture knows how to fill itself from the image the
browser lends, during the paint only:

```cpp
UiTextureExchange interface{std::make_shared<MyTextures>(device)};   // create(size) and copy(source)
auto view = interface.beginView(viewId, {1280, 720});                // the adapter, on the interface thread
interface.publish(view, UiLayer::page, source);                      // in the browser's paint: copies, then returns

if (auto frame = interface.acquire()) {                              // the engine, each frame: never waits
    engine.composite(static_cast<MyTexture&>(*frame->page()));
    engine.releaseWhenDone(std::move(*frame));                       // when the GPU finished reading it
}
```

- `acquire()` gives the last complete image, again and again while the page does not change: a still interface costs no
  copy. The engine holds at most `UiExchangeOptions::framesInFlight` frames, so at most that many plus two textures
  exist per layer (the page, and the popup of a drop-down list).
- A faster view replaces the image nobody composed; the statistics count it.
- `beginView`, `resize`, `replaceFactory` (a lost device), `endView` and `stop` end the current state: a held frame says
  `stale` (give it back) or `resized` (it may be composed unscaled until the next image), and late paints are refused.
- `copy()` returns only when the source is no longer read and the texture is complete: the browser reuses the resource as
  soon as the paint returns.
- `uiTextureUpload` is the same with pixels in CPU memory, chosen by name: an exchange takes one way or the other.

`TestInterface.hpp` simulates the view and the textures.

### A windowless CEF view

CEF is a last resort: see [before you choose it](INTERFACE_TEXTURE.md#before-you-choose-cef).

`frontend/CEFOffscreen.hpp` (with `WEBFRONT_EMBED_CEF`) mounts such a view in the host's own loop, by one of two paths
that the application asks for by name, with an exchange of that composition:

- `Composition::uiTextureUpload`: the page is painted in memory and the engine uploads the pixels;
- `Composition::uiTexture` (Linux on a Wayland session, macOS): the runtime is started with `OffscreenSettings::accelerated`, the browser lends each
  image as a DMA-BUF or an IOSurface during `OnAcceleratedPaint` and the engine copies it before the call returns; nothing of it, a
  descriptor included, is kept. Where the browser paints in memory after all (no accelerated painting), or the engine
  cannot import the image (another GPU, a layout it cannot read), the view offers nothing and `failure()` says why. The
  adapter never changes path by itself: the application that lists the CPU path detaches and asks for it.

Any other request is refused with its reason. `CEFFrontend` and its applications are unchanged.

```cpp
int main() {
    webfront::cef::initialize();                        // first: CEF's subprocesses are this executable started again
    webfront::cef::OffscreenRuntime cef{{.wake = [&] { loop.wake(); }}};   // thread-safe: only post
    UiTextureExchange interface{textures, {.composition = Composition::uiTextureUpload}};
    auto view = std::make_shared<webfront::cef::OffscreenContainer>(cef, interface, policy);
    auto session = Session::attach(cef.executor(), view, {.capabilities = wanted, .url = url, .proofs = app.viewProofs()});
    view->hostSurface(windowSurface);                   // the host's window, with its geometry
    loop.run([&] { return cef.pump(); });               // pump() when woken, and at the latest after what it returned
}
```

- **Loop**: the host keeps its loop (CEF's external message pump). `pump()` also runs the interface executor, on the
  thread the runtime was made on, which is the thread of every call of the runtime and its containers.
- **Life**: CEF starts once in a process, and not beside `CEFFrontend`. Destroying the runtime closes the views still
  open, waits for their browsers (ten seconds at most) and ends CEF, unless a browser did not close. Closing a view does not ask the page.
- **Kept from `CEFFrontend`**: the content policy (mounting and navigation), the view proof, the refusal of popups.
  There is no window to put a dialog on: dialogs are dismissed, file choosers cancelled and downloads refused unless
  `OffscreenViewOptions` answers them; there is no context menu.
- **Geometry**: the view takes its size, scale, visibility and refresh rate from `hostSurface()` and `hostGeometry()`;
  a hidden view does not paint. CEF 156 paints one pixel per unit of the view rectangle it is given, so the adapter gives
  it the size in pixels and applies the scale as a zoom: the page keeps its logical CSS size and its `devicePixelRatio`.
  Chromium keeps a zoom by origin, so two views of one origin at different scales are not supported.
- **Where shared images are offered**: on Linux in a Wayland session only ([verdicts](#shared-images-by-system-and-api)).

What is supported, what it costs and when to choose a texture: [INTERFACE_TEXTURE](INTERFACE_TEXTURE.md).

#### Shared images by system and API

| Pair | Verdict | What a request for `uiTexture` gets |
|---|---|---|
| Linux, Wayland session, DMA-BUF to Vulkan, AMD RADV | **supported** | the offer; images imported by the example's engine |
| Linux, X11 session or XWayland platform for CEF, DMA-BUF to Vulkan | **refused**: the images name no layout (`DRM_FORMAT_MOD_INVALID`, [observed](CEF_OFFSCREEN.md#why-ozone-x11-is-refused)) | no offer, with that reason (`CEFOffscreen-x11`) |
| Linux, Wayland, NVIDIA or Intel drivers | **untested** (no hardware) | the offer, **provisional** until the proof below; a refused proof gives no image and the cause |
| Linux, two GPUs | **untested** (one physical GPU) | the same; a GPU and a software device were tried in their place: refused at import, with that cause (`NativeRenderingInterfaceSharedRefused`) |
| Windows, D3D11 shared handle to Vulkan, NVIDIA GeForce RTX 4060 Ti and Intel Iris Plus 655 | **supported** ([example](NATIVE_RENDERING_EXAMPLE.md#on-windows), `CEFOffscreen-shared`, `CEFOffscreenRendering-shared`; run by hand, CI does not build CEF on Windows) | the offer, **provisional** until the proof below |
| Windows, another GPU or two GPUs | **untested** (one physical GPU in each machine) | the same; an engine on another adapter, here the software one, is refused at import with that cause (`CEFOffscreen-elsewhere`) |
| macOS, IOSurface to Metal, Apple M2 | **supported** ([example](NATIVE_RENDERING_EXAMPLE.md#on-macos), `CEFOffscreen-shared`, `CEFOffscreenRendering-shared`; run by hand, CI does not build CEF on macOS) | the offer; another GPU is **untested** and provisional until the proof below |

**The proof (#1075).** The offer of `uiTexture` is provisional until a 64 x 64 test image of four colours, painted by a small
view opened beside the interface's, was imported by the engine, read back and compared (2 per channel;
`graphics::proveSharedImage`, `UiTextureExchange::proofState()`, `OffscreenContainer::sharedImagesProof()`). The interface
loads meanwhile. A refused proof, or a test image that did not come in 5 s, ends the view with its cause. The engine
implements `UiTexture::read()` for it (the example's Vulkan and Metal engines do). The simulated engine runs the proof on every
machine. On a machine with a GPU, two cases run it with the browser's own images, in a GNOME Shell without a screen:
`NativeRenderingInterfaceShared` (proved on an AMD Radeon AI PRO R9700, Mesa RADV, 2026-12-24, and again on 2026-12-28) and
`NativeRenderingInterfaceSharedRefused`, whose engine runs on a software device that cannot import the image of the GPU: the
proof is refused with that cause, and the application's fallback shows the interface. Both are skipped without a GPU, GNOME
Shell or Xwayland, so a run on NVIDIA, on Intel or with two GPUs is `ctest -R NativeRenderingInterfaceShared` away.

Reading the test image back and comparing its colours took 0.33 ms (median of 25 starts of the composition example, 0.26 to
1.57 ms, 90th centile 0.37 ms), measured on 2026-12-27 on the same Radeon AI PRO R9700 (Mesa 26.2.4), in a GNOME Shell
without a screen on a machine with other work (load about 3). The time runs from just before `UiTexture::read()` to the
verdict, with a temporary timer that is not kept in the sources; the image's import and its copy, before it, are not in it.

Where there is no offer, or the proof is refused, the application that lists `uiTextureUpload` asks for it (`NativeRenderingInterfaceFallback`).
The adapter was built and run on Linux and, by hand, on macOS (Apple M2, 2026-12-28): both paths, the refusal and its fallback, in an
application bundle with CEF's subprocesses. On Windows the same was run by hand (GeForce RTX 4060 Ti and Intel Iris Plus 655, 2026-12-28).

On the supported pair, the composition example ran on a physical GPU with shared images: still and blocked page, new window
size, drop-down list, composed image against source-over of the page. The reference colours at several scales, the lost
render and GPU processes and the closes were run with uploaded pixels only.

#### What the engine composes

- **Colours**: each pixel is sRGB, 8 bits, **premultiplied** by its alpha, as the browser paints it: no colour channel is
  above the alpha, soft edges of text and shadows included, and `#808080` arrives as 128. The page's background is
  transparent unless the page paints one. The engine composes `ui + scene * (1 - alpha)` without converting again; a
  target in another space (linear, HDR) is the engine's conversion.
- **Drop-down lists** are an image of their own (`UiFrame::popup()`, placed at `popupRect()` in the view's pixels), to
  compose above the page. They leave the frames when the list closes.
- **Sizes**: an image is offered only at the size of the view it was painted for; after a change of size or scale the
  engine composes the previous image unscaled, never stretched, until the new one comes. Old textures are given back.

| Loss | What happens | Seen with |
|---|---|---|
| The engine's device | The application gives a new factory (`UiTextureExchange::replaceFactory`): old images are dropped, a copy in progress on the old device is discarded, frames held become stale and are freed once, a factory that cannot create textures fails each publication with its reason, and the view paints again. The proof of shared images starts again. A factory that answers `deviceLost()` keeps the view through a paint that meets the loss first: that paint ends with `UiPublishError::deviceLost` instead of ending the view. | `UiTextureTests`, `UiProofTests` (simulated device) and `NativeRenderingInterfaceDeviceLoss` (the example's Vulkan engine, uploaded pixels), every CI run; `CEFOffscreenRendering` (textures in memory); the example's `--lose-device` with shared images on a physical GPU |
| The page's render process | No image, `failure()` says why; `remount()` gives a new view. | `CEFOffscreen` |
| CEF's GPU process | CEF starts another; painting went on, or `failure()` says why. | `CEFOffscreenRendering`, images painted in memory; the example's `--kill-gpu-process` with shared images on a physical GPU: another process lent the next ones, and the scene went on. A run with no GPU process to stop ends **skipped** (exit 77), never passed |
| Close: before a surface, before the first image, with a list open, a new size pending, the runtime with a view open | The browser closes, no image stays offered. | `CEFOffscreenRendering` |

The composition example shows the recovery of an engine: its device, its swapchain and its textures go, another device is
opened, the exchange is given its factory, and the page and its connection stay. It gives up with an error after three losses,
or when no device can be opened. The loss is **injected**: from then on every submission answers `VK_ERROR_DEVICE_LOST`. A real
reset of the GPU was not provoked, since it takes the desktop of the machine with it; what the driver then does to the window
and to CEF's own device is not known from these checks. Shared images were seen on one GPU only (AMD, RADV). What the exchange
does when a device is replaced under a copy or a held frame is checked without any GPU. The reference colours are compared within **2 per
channel** (`CEFOffscreenRendering`); the proof of shared images uses the same tolerance (`uiProofTolerance`).

#### Inputs of a windowless view

A view without a window receives nothing by itself: the host gives the container what its own window reports, on the
interface thread.

| Call | What the page gets |
|---|---|
| `pointer(PointerEvent)` | A mouse as mouse events (double and triple clicks counted), a finger or a pen as touch events only, so a tap makes one click. Positions are those of `Geometry::bounds`; scale and zoom are applied. A cancelled contact makes no click. |
| `wheel(WheelEvent)` | A wheel event, with the neutral direction. |
| `key(KeyInput)` | Key down, the character it types, key up, with modifiers: the Windows virtual key code, the system's code and the character. With `meta` or `control` held nothing is typed; a host says AltGr with `KeyModifiers::altGraph`. |
| `focus(bool)` | The page's focus; losing it takes back every button and contact, from the page and the scene. |
| `compose()`, `commit()`, `cancelComposition()` | The text of the host's input method; `caret()` says where to show its candidates. |
| `selectedText()` | The selection, for the host's clipboard or menu. |
| `OffscreenViewOptions::cursorChanged` | The shape the page asks of the pointer, which the host's window shows. |

`routeInputs()` gives the router of [input routing](#input-routing) and offers `InputRouting::regions`: what starts outside
the page's regions goes to the scene's queue. The causes of release apply: focus lost, surface hidden, view replaced or
closed. A drag the page starts is followed inside the view and dropped there.

Limits, by type of input (`inputLimits()`):

| Input | `page` | `regions` | Seen with |
|---|---|---|---|
| Mouse, wheel, keyboard | page only | routed (keyboard: page) | events given to the adapter, `CEFOffscreenInput` |
| Touch | page only | routed | events given to the adapter; no real screen |
| Pen | unverified | unverified | nothing: given as a pen, no test |

- **Input method**: the host gives the text being composed to the view (`compose`), then the choice (`commit`), and shows the
  candidates at `caret()` (`graphics::candidateSpot` gives the device pixels). The caret is known only while the page shows a
  composition: before the first key, give the input method the place of the field, or its list opens where the last one did. A
  composition is dropped when the focus is lost, when the field changes (`OffscreenViewOptions::textInputChanged` reports the
  focus entering or leaving a text field; a move from one field to the next may go unreported, so the example has its page tell
  it) and when the view closes. The example's `--ime` does it for an X11 window (`X11InputMethod.hpp`: XIM, on the spot, which
  the page needs to know its caret; IBus commits a composition that is reset, and that text is dropped).

  | Input method | Seen with |
  |---|---|
  | IBus 1.5.34 on Linux, X11 (XIM) | real keys (XTest) through the real input method: a table with candidates (Cangjie 5) at scales 1 and 2, and dead keys (`NativeRenderingInterfaceIbus-*`, skipped where IBus is not installed) |
  | Any, on Linux | events given to the view: `CEFOffscreenInput`, `--ime-inject` of the example |
  | fcitx, a Wayland window (`text-input`), an input method for Japanese or Korean | not tested |
  | Windows (TSF), macOS (`NSTextInputClient`) | not tested: the host maps them onto `compose`, `commit` and `caret` itself |

  IBus moves a list that is already open only at the next key, and puts it above the caret when there is no room below.
- **Not tested**: a real device of any kind, the input methods named above, gestures of
  a touchpad, a drag from or to another application (not supported), the `Tab` key leaving the last control of the page.
- **No context menu**, and no clipboard of the system beyond what Chromium does by itself.
- The host that owns no toolkit translates its own events; the example does not forward its window's inputs.

#### Accessibility of a windowless view

Off screen, Chromium can compute the page's accessibility tree but creates **no object of the platform's accessibility
API** (no AT-SPI, UI Automation or NSAccessibility node): there is no window for them to belong to. A screen reader sees
the host's window and nothing of the page in it; keyboard focus moves inside the page without being announced.

A relay would have to enable Chromium's accessibility (`SetAccessibilityState`), receive its tree and updates
(`CefAccessibilityHandler`), build and keep the platform's objects in the host's window, carry positions through scale
and scrolling, and route the reader's actions back. WebFront does not do it, and nothing here was tried with a reader.
**When accessibility is required, use another composition**: a windowed view beside the scene (`adjacentViewport`, the
system's web view or `CEFFrontend`'s window), or an `overlay` whose accessibility was checked.

The `CEFOffscreen` test runs the CPU path with the real engine under Xvfb, on Linux; on macOS it was run by hand, in memory and with
shared images, in an application bundle, and on Windows in the same two ways. The
accelerated path is run on a physical GPU with [the example](NATIVE_RENDERING_EXAMPLE.md#scene-and-interface-in-one-gpu-frame).

## Diagnostics

| Value | Meaning | What to do |
| --- | --- | --- |
| `AttachError::noInterfaceLoop`, `wrongThread`, `invalidContainer` | misuse of `attach` or `remount` | fix the caller |
| `AttachError::capabilities`, `capabilitiesChanged` | the offer does not cover the request | read `message`, add a fallback or drop graphics |
| `AttachError::hostFailure` | the container threw, mounted nothing or closed meanwhile | read `message` |
| `AttachError::reentrant`, `detached` | remount from inside a remount, or after the detach | call later, or attach again |
| `SessionError` from a container event | wrong thread, detached session, surface without handle, stale or invalid input | the adapter logs it; a refused surface is released |
| `BorrowError::noSurface`, `suspended`, `notPresentable`, `detached` | nothing to draw into | wait on `Surface::wait` |
| `SurfaceSnapshot::diagnostic` | why there is no surface, or why its recreation failed | show or log it |
| `ViewAccessError::notAView`, `foreignView`, `replacedView`, `detached` | the caller has no right on this session | refuse the request |

## Views and access

A native view reaches guarded functions only by proving which view it is. `app.viewProofs()` issues one proof per mounted
view; the adapter runs `viewLaunchScript(request.launch)` at the start of the view's documents, as an embedded frontend
does. Never give it to a system browser. A page identifier or a loopback address grants nothing.

```cpp
app.cppFunction("scene.orbit", [&](App::UI ui, double angle) {
    if (auto allowed = session.defer(ui.viewGrant(), [&, angle] { scene.orbit(angle); }); !allowed)
        throw std::runtime_error(std::string(toString(allowed.error())));
});
```

`accessFor(ui)` answers whether the caller is the current view of this session. `defer` runs work on the interface
thread on the caller's behalf, and drops it if the view was replaced, its proof revoked, its connection closed or the
session detached first. Revoking a proof also ends the connection's standing as an embedded, local client. A view a host
mounted has no `NativeWindow`. A `cppFunction` that does not check is as open as any other.

## Input routing

Under `InputRouting::regions`, an adapter translates its toolkit's events into the neutral ones of `Input.hpp` and gives
them to one `InputRouter` (`Routing.hpp`), which applies [ADR-031](adr/ADR-031-surface-de-rendu-natif.md), section 10: the
recipient is chosen when a contact starts and kept until it ends, the scene's inputs go to a bounded `SceneInputQueue`
that the engine drains on its own thread, and without valid regions the page receives everything.

```cpp
auto scene = std::make_shared<SceneInputQueue>(256, [&engine] { engine.wake(); });
InputRouter router{scene};
router.view(viewId);                              // the mounted view
router.surface(generation, geometry);             // each surface, and each change of geometry
if (router.pointer(event).to == Recipient::page)  // from the toolkit's callback, on the interface thread
    forwardToWebView(nativeEvent);
for (auto contact : router.release(ReleaseCause::focusLost))
    cancelInWebView(contact);
```

| What the adapter gets back | What it does |
| --- | --- |
| `Recipient::page` | gives the event to the web view |
| `Recipient::scene` | nothing: the router queued it, with its position in logical units and in pixels of the surface |
| `Recipient::none` | swallows it |
| `Route::leavePage`, `cancelledInPage`, the contacts of `release()` and `view()` | tells the web view its pointer left, or cancels the contact there |

The engine reads `queue->drain()`. A queue that is full merges the moves and refuses new contacts; a contact it accepted
always gets its end.

`PointerEvent`, `WheelEvent` and `GestureEvent` carry in `modifiers` the keys held when the event happened, as bits of
`graphics::modifier` (`shift`, `control`, `alt`, `meta`), so a scene tells a Control + wheel from a wheel without a key
of its own, in order with the contact:

```cpp
if (const auto* wheel = std::get_if<SceneWheel>(&input); wheel && (wheel->event.modifiers & modifier::control))
    scene.magnify(wheel->event.deltaY);
```

A key pressed or released while the pointer does not move is no event: the next input says it. A cancellation the adapter
makes itself may carry none. No key event reaches the scene. The wheel and gesture movements of two entries of the queue
are added up only under the same keys.

`SurfaceContainer::inputLimits()` says what an adapter does with a mouse, a finger and a pen; it
claims nothing by default.

## Regions published by the page

The page says what is its own with the optional package `@webfront/regions` (`js/regions/`, outside the core's embedded
resources), and `RegionChannel` (`RegionChannel.hpp`) brings the publications to the router:

```js
import {publishRegions} from '@webfront/regions';
publishRegions(webFront);      // elements marked data-webfront-region; "scene" makes a hole
```

```cpp
RegionChannel<App> channel{router, [&session] { return std::shared_ptr<Session>{std::shared_ptr<void>{}, &session}; }};
channel.install(app);          // graphics.regions.attach and graphics.regions.publish
// interface thread, before routing an event and from the session's listener:
for (auto contact : channel.synchronize())
    cancelInWebView(contact);
```

### Drawing under the panels of the page

Over a scene, `backdrop-filter` sees only the page: frosted glass, a shadow or a dimmed background must be drawn by the
engine, which needs to know where each panel is and how it looks. The regions say it for the elements that ask:

```html
<aside data-webfront-region data-webfront-region-tag="glass">…</aside>
```

```js
publishRegions(webFront, {follow: 'animations'});   // at each frame while a panel moves or fades
```

```cpp
channel.onRegions([&engine](const RegionSet* regions, const Geometry& geometry) {   // interface thread
    std::vector<Glass> panels;
    for (const auto& region : regions ? regions->regions : std::vector<Region>{})   // null: they are dropped
        if (const auto& look = region.appearance; look && look->tag == "glass")
            panels.push_back({.box     = sceneRect(*regions, geometry, look->x, look->y, look->width, look->height),
                              .radius  = look->radius * scenePixelsPerCssPixel(*regions, geometry),
                              .opacity = look->opacity});
    engine.setGlass(std::move(panels));
});
```

- `appearance` is the whole box of the element, the radius of its top left corner as it is drawn, its opacity with that of
  its ancestors, and the value of the attribute, which is the application's own (256 bytes at most). The region itself stays
  what is left of the box once its ancestors and the viewport clip it.
- A tagged element that takes no pointer (`pointer-events: none`, a panel that closes) is published as
  `RegionKind::visual`: drawn, and what is under it receives the contacts. An untagged one is not published, as before.
- The listener hears each accepted publication, then null once when the regions are dropped: the page closed or was
  replaced, published something refused, or the surface was lost. After a resize, the previous regions stand until the page
  publishes again, at the next frame.
- `follow: 'animations'` measures at each frame from `transitionrun` or `animationstart`, and for what already runs, until
  nothing does any more. An endless animation counts only when it holds a region, so that a spinner costs nothing. An
  animation started by `element.animate()` announces nothing: call `refresh()`, which follows it too.
- The engine draws what the page measured at least one frame earlier: nothing ties the two compositions together.
- With `InputRouting::regions` the window calls `synchronize()` before each event. Where the page keeps the inputs, nothing does: call it
  from the listener of the surface (`scene::Options::listener`), or the page is not told of a new size to measure for.

The [example](NATIVE_RENDERING_EXAMPLE.md#frosted-glass-under-a-panel) draws the glass under its panel this way, and
[what following a transition costs](INPUT_ROUTING_MEASURE.md#following-a-panel-during-its-transition-on-linux) was measured.

A page that tags nothing publishes exactly what it did.

### Getting the package

With developer environment 1.5.1 or later there is nothing to install: `wf`
[provides](DEVELOPER_ENVIRONMENT.md#the-packages-wf-provides) `@webfront/regions`, in the version that goes with it, to any project
whose lock has no package of that name. The package is not on npm.

A page that is a plain directory embedded from CMake names it in that call, and a relative path in its module:

```cmake
webfront_embed_directory(app ui CLASS AppUI NAMESPACE app PACKAGES regions)
```

```js
import {publishRegions} from './@webfront/regions/index.mjs';
```

The module is the one of the WebFront the application links ([embedding](EMBEDDED_ASSETS.md#embedding-an-interface-directory-from-cmake)).
With an environment before 1.5.1, copy `js/regions/index.mjs`, its declarations and its licence from those same sources, and
again when the library is updated.

`synchronize()` gives the router the view, surface and suspension of the session, drops the regions of a page that closed
and tells the page the generation and epoch to measure for. A publication of another view is refused (`Session::defer`,
`ui.viewGrant()`), one out of bounds is rejected and leaves the page with everything, and `router.diagnostic()` says why.
The page publishes again after a scroll, a resize, a zoom or a change of the document, at most once per frame; an open menu
or modal takes the whole view. A change that no event announces needs `refresh()`. A page that does not use the package
behaves as before.

What the toolkit, page and region paths cost, on one macOS, one Linux and one Windows machine: [latency of the input routing paths](INPUT_ROUTING_MEASURE.md).

## The input regression page

`test/web/InputRegression.hpp` is one page (controls, field, selection, list, slider, scroller, modal, scene element) and one list
of scenarios that the three surface adapters run with real events, and the windowless CEF view with events given to it
(`CEFOffscreenInput`, both routings) (`input-regression` beside the scene,
`input-regression-overlay` with page routing over it). Each line says `PASS`, `FAIL` or `NOT RUN` with its reason. Touch,
the composition of an input method, drag and drop and the accessibility tree the system exposes are run under Wayland only, where
a private GNOME Shell makes them; the other platforms report them not run. A pen and the cursor's shape are run nowhere. On macOS the overlay is only reached with the test's non-public setting
(the product refuses it), and drop-down menus are operated by the keyboard.

## Testing without a toolkit

`TestHost.hpp` gives `testing::TestLoop` (turned by the test) and `testing::TestContainer` (injectable failures and
resource counters). A project outside the tree can also write its own host, as
`test/cmake/graphics-consumer/host.cpp` does.

```cpp
webfront::graphics::testing::TestLoop loop;
auto container = webfront::graphics::testing::TestContainer::make();
auto session   = webfront::graphics::Session::attach(loop.executor(), container, {});
container->close();
loop.runUntilIdle();
assert(container->resources().views == 0);
```

## What is verified

On real devices (touch, stylus, software keyboard, screen reader) input routing is **not tested**, fingers and an input method being
simulated by the compositor under Wayland only: the
[scenario and the matrix](INPUT_DEVICE_QUALIFICATION.md) say what remains.

| | Status |
| --- | --- |
| Contract on the test host: window, loss during a frame, rotation, remount, failures, concurrency | simulated, unit tests on Linux, macOS and Windows |
| Android activity, SurfaceView and TextureView, the page over the scene and beside it: conformance fixture on a double of the host, then pixels on the screen, touch in the page, contacts split by regions (finger, pen, mouse, wheel, two fingers), hidden view, background, rotation, end ([Android](ANDROID.md#a-native-scene-with-the-page)) | real activity and real Vulkan engine on an API 35 emulator with a software GPU; **no physical device** |
| UIKit view controller, the page over the scene and beside it: conformance fixture on a double of the host, then pixels on the screen, background, resize, new controller, disconnection, the views UIKit finds at a point ([iOS](IOS.md#a-native-scene-with-the-page)) | real UIKit and real Metal engine on the simulator; the touches are made by the test; **no physical device** |
| Two UIKit scenes | simulated on the test host |
| Proof of a hosted view through WebFront.js, reconnection included | real engine: the `hosted-view` lifecycle case of the embedded frontends |
| Use from another CMake project, with its own host | `GraphicsConsumer` |
| Input routing: coordinates, contact ownership, release causes, regions, bounded queue | simulated events, unit tests; compiled by `GraphicsConsumer` without any SDK |
| Publication of regions and of their appearance: invalid, stale, too large or foreign publications, loss of surface, reload, view change, what the application hears | unit tests with a double of the application |
| `@webfront/regions`: scroll, zoom, menu, modal, stacking, appearance, followed transitions, publications | real engine: the browser suite, with a double of the host |
| The desktop path (`Desktop.hpp`) and its conformance fixture, on the test host | unit tests, and out of the tree by `GraphicsConsumer` |
| GTK 4 and WebKitGTK 6 window: conformance fixture, pixel copy, DMA-BUF import with a GPU buffer ([Linux guide](NATIVE_RENDERING_LINUX.md)) | real window on Wayland and under Xvfb |
| Linux example stage: Vulkan compute engine handing DMA-BUF images (or pixels) to the GTK window beside the page: shown pixels against the reference, resize, commands, lost target, close, absent backend ([Linux guide](NATIVE_RENDERING_LINUX.md#the-examples-engine-and-window)) | real window, real engine (AMD GPU and lavapipe); one GPU vendor |
| The Vulkan presenter: images and buffers, both byte orders, refusals, a host that holds every image, a revoked surface; then in the common window: pixels read back, resize, lost target, close under an engine that draws ([presenting from Vulkan](#presenting-from-vulkan)) | real window under Xvfb, by import and by copy, on an AMD GPU and lavapipe, without an error of the Khronos validation layers |
| Linux overlay: the page over the real engine's scene, offered only after the proof: scene and translucency read back, real X events (click, keys, wheel, focus), static and animated HUD, blocked script, strict refusal and requested fallback ([Linux guide](NATIVE_RENDERING_LINUX.md#the-overlay-with-the-real-engine)) | Xvfb in CI (Cairo, copy); headless Wayland by hand; cadence on one 60 Hz screen (Wayland and Xwayland); no real X11 session |
| macOS AppKit window with a `CAMetalLayer` beside a WKWebView: conformance fixture, resize, zero size, closing with a command in flight, lost target, page and commands, absence of Metal ([macOS guide](NATIVE_RENDERING_MACOS.md)) | real window, real Metal engine (compute shader, or CPU ray tracing on request, presented through Metal); Apple M2, one screen |
| Windows Win32 window with a scene HWND beside a WebView2 controller: conformance fixture, scene and panel layout, resize, DPI scale, hide, closing with a command in flight, lost target, page and commands, absent runtime ([Windows guide](NATIVE_RENDERING_WINDOWS.md)) | real window, real Vulkan engine (compute shader, or CPU ray tracing on request, presented through a swapchain); one RTX 4060 Ti and one Intel Iris Plus 655, one monitor each; composition times of the panel [at 60 Hz](NATIVE_RENDERING_WINDOWS.md#campaign-on-a-real-screen) and of the four modes [at 120 Hz](NATIVE_RENDERING_WINDOWS.md#campaign-at-120-hz) |
| Windows overlay: a WebView2 composition controller in a DirectComposition tree over the scene window, offered only after a measured proof; refusal and panel fallback, input relay, static and animated HUD against the panel ([Windows overlay guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md)) | real window, real Vulkan engine; one RTX 4060 Ti, one monitor; touch not exercised |
| A displayed rate on Linux: compositor or window manager times on one 60 Hz screen, one AMD GPU ([Linux guide](NATIVE_RENDERING_LINUX.md#cadence-on-a-real-screen)) | native Wayland and Xwayland; no real X11 session, no latency |
| A displayed rate on macOS: the panel on one 60 Hz screen, one Apple M2 ([macOS guide](NATIVE_RENDERING_MACOS.md#measuring-the-window)) | camera changes posted to the controls; no system input |
| The page of the common window places it, names it, gives it a menu and opens satellites with the window service; the satellites end with it ([what the page asks](#what-the-page-asks-of-its-window)) | real window and real web engine on the three systems, and beside the example's engine; order and failures in unit tests over a window without a toolkit |
| Scan out on Windows, any rate above 120 Hz there and above 60 Hz elsewhere, the rate or the latency of an Android or iOS surface | **not verified** |

[The matrix](NATIVE_RENDERING_MATRIX.md) says, for each configuration of the panel and of the HUD on the three systems, what is
demonstrated, refused and not tested.

## Public surface

| Header | Public names |
| --- | --- |
| `Capabilities.hpp` | `InputSupport`, `InputLimits`, `Composition`, `Presentation`, `InputRouting`, `Configuration`, `incompatibility`, `Offer`, `Request`, `Rejection`, `CapabilityError`, `Selection`, `Refusal`, `negotiate`, `toString` |
| `PageWindows.hpp` | `PageWindows`, `backgroundOf`: the second windows of a desktop adapter's window |
| `Host.hpp` | `ViewId`, `Generation`, `CreationTicket`, `IdleStatus`, `SurfaceKind`, `NativeSurface`, `SessionError`, `SessionResult`, `ViewRequest`, `MountedView`, `Subscription`, `ContainerEvents`, `SurfaceContainer` |
| `Geometry.hpp` | `LogicalRect`, `PixelRect`, `Insets`, `Rotation`, `Geometry` |
| `Input.hpp` | `Point`, `PointerType`, `PointerPhase`, `ContactId`, `PointerEvent`, `GesturePhase`, `WheelEvent`, `GestureKind`, `GestureEvent`, `ScenePoint`, `scenePoint`, `ScenePointer`, `SceneWheel`, `SceneGesture`, `SceneInput`, `SceneInputQueue` |
| `Regions.hpp` | `regionsVersion`, `maxRegions`, `maxRegionPosition`, `styledRegionsVersion`, `maxRegionTag`, `RegionKind`, `RegionAppearance`, `Region`, `RegionSet`, `RegionsVerdict`, `supportedRegionsVersion`, `withinBounds` |
| `NativeInput.hpp` | `RoutedInput`, `MouseStream`: what the desktop adapters share |
| `Routing.hpp` | `Recipient`, `Route`, `ReleaseCause`, `RegionsState`, `InputRouter`, `SceneRect`, `sceneRect`, `scenePixelsPerCssPixel` |
| `RegionChannel.hpp` | `RegionChannel`, `regionSetOfPage`, `regionValues`, `styledRegionValues` |
| `OverlayMemory.hpp` | `OverlayMemory`, `overlayTextName`: the proof of an overlay kept from one start to the next, used by the Windows window ([overlay guide](NATIVE_RENDERING_WINDOWS_OVERLAY.md#one-measure-for-several-starts)) |
| `Surface.hpp` | `BorrowError`, `SurfaceState`, `SurfaceSnapshot`, `Lease`, `Surface` |
| `SceneOpening.hpp` | `scene::Layout`, `Step`, `Refused`, `OpeningPlan`, `Opened`, `ScenePlatform`, `openScene`: the order and the fallbacks of the common window, over a description of a platform |
| `webfront/frontend/SceneWindow.hpp` | `scene::Options`, `Window`, `EngineThread`, `adapter` (the namespace of the adapter of the target) |
| `VulkanPresenter.hpp` | `VulkanPresenter`, `VulkanDevice`, `VulkanImage`, `VulkanBuffer` (Windows, Linux and Android; needs the Vulkan headers) |
| `webfront/frontend/AndroidInput.hpp`, `AndroidScene.hpp`, `AndroidSurface.hpp` | `androidsurface::Motion`, `PagePart`, `MotionSplit`; `Layout`, `Placement`, `ScenePort`, `Options`, `pageUrl`, `Scene`; `attachScene`, `mainLoop` (Android, `WEBFRONT_EMBED_ANDROID_WEBVIEW`) |
| `MetalPresenter.hpp` | `MetalPresenter`, `MetalTexture`, `MetalBuffer` (macOS and iOS) |
| `webfront/frontend/UIKitScene.hpp`, `UIKitSurface.hpp` | `uikitsurface::Layout`, `Placement`, `Touch`, `ScenePort`, `Options`, `pageUrl`, `Scene`; `attachScene`, `mainLoop` (iOS, `WEBFRONT_EMBED_UIKIT`) |
| `NotPresented.hpp` | `NotPresented`, `PresenterStatistics`: what both presenters answer |
| `WindowCapture.hpp` | `WindowCapture`: what `renderContent()` of the desktop adapters gives |
| `Desktop.hpp` | `ViewLoad`, `planViewLoad`, `DesktopContainer`, `DesktopAttachment`, `attachDesktop` |
| `ImageSink.hpp` | `ImageSink`, `DmabufFormat`, `DmabufImage`, `DmabufPlane`, `ProbeImage`, `ImportProbe`, `CpuImage`, `fourccArgb8888`, `fourccXrgb8888` (the surface of kind `imageSink`) |
| `UiTexture.hpp` | `UiSize`, `UiRect`, `UiPixelFormat`, `UiSharedImage`, `UiSource`, `sizeOf`, `UiTexture`, `UiTextureFactory`, `UiLayer`, `UiImageId`, `UiViewToken`, `UiPublishError`, `UiPublishFailure`, `UiAcquireError`, `UiValidity`, `UiExchangeOptions`, `UiStatistics`, `UiFrame`, `UiTextureExchange` |
| `TestInterface.hpp` | `testing::UiTextureLog`, `testing::UiTextureControl`, `testing::TestUiTexture`, `testing::TestUiFactory`, `testing::TestInterfaceProducer`, `testing::markOf`, `testing::shown`, `testing::shownPopup` |
| `AdapterConformance.hpp` | `AdapterKind`, `AdapterResources`, `AdapterDriver`, `AdapterFactory`, `adapterConformance` |
| `Measure.hpp` | `measure::Stage`, `Source`, `DisplayKind`, `FrameRecord`, `Trace`, `Summary`, `summarize`, `toJson`, `samplesCsv`, `frameBudgetMs` ([PRESENTATION_MEASURE](PRESENTATION_MEASURE.md)) |
| `Session.hpp` | `AttachError`, `ViewAccessError`, `AttachFailure`, `AttachOptions`, `Session` |
| `TestHost.hpp` | `testing::TestLoop`, `testing::TestContainer`, `testing::Resources` |
| `webfront/ViewAssociation.hpp` | `ViewLaunch`, `viewLaunchScript`, `ViewProofs`, `ViewMatch`, `ViewGrant` |

With `BasicWF::viewProofs()`, `UI::viewId()` and `UI::viewGrant()`. Names in a `detail` namespace are not part of it.
WebFront is before 1.0 of this component: the adapters of #901 to #904 may still require changes, which the
[changelog](CHANGELOG.md) will record.
