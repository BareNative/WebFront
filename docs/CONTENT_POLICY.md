# Content policy

`WebFrontConfig::contentPolicy` is a per-application `webfront::ContentPolicy`, copied into the
HTTP server and passed to built-in frontends for each opening. It applies to the system browser,
CEF, WebView2, WKWebView and WebKitGTK as described below. This experimental library still targets trusted application
content; origin checks do not make arbitrary application scripts safe.

## Defaults and migration

The defaults are tightened in #260: the bridge accepts the configured application origin,
embedded top-level navigation stays on that origin, and embedded popups are blocked. DevTools
and context menus remain enabled for development. Native clients that omit `Origin` remain
allowed; set `allowMissingOrigin = false` to require it. There is no authentication of native
clients: they can forge this header. This is browser cross-origin protection, not a credential.

| Member | Default | Meaning |
| --- | --- | --- |
| `bridgeAllowedOrigins` | empty | Additional HTTP(S) origins allowed to open a bridge WebSocket. |
| `navigationAllowedOrigins` | empty | Additional HTTP(S) origins allowed in the embedded top-level window. This does not grant bridge access. |
| `allowAnyBridgeOrigin` | `false` | Explicit development opt-out accepting any well-formed HTTP(S) origin. |
| `allowAnyNavigation` | `false` | Explicit development opt-out allowing any HTTP(S) top-level navigation. |
| `allowMissingOrigin` | `true` | Accept clients without `Origin`. |
| `popups` | `PopupPolicy::block` | Cancel new windows; `systemBrowser` forwards user-initiated HTTP(S) destinations to the system browser instead. |
| `devToolsEnabled` | `true` | Enable embedded engine DevTools entry points. |
| `contextMenusEnabled` | `true` | Enable embedded default context menus. |
| `referrerPolicy` | empty | `Referrer-Policy` of every HTTP reply that does not set its own; empty sends none. See [deployment headers](#deployment-headers). |
| `noSniff` | `false` | `X-Content-Type-Options: nosniff` on every HTTP reply that does not set its own. |
| `htmlCacheControl` | empty | `Cache-Control` of the HTML files the server serves; empty sends none. |

```cpp
webfront::WebFrontConfig config;
config.contentPolicy.bridgeAllowedOrigins = {"http://localhost:5173"};
config.contentPolicy.navigationAllowedOrigins = {"https://docs.example.com"};
config.contentPolicy.popups = webfront::PopupPolicy::systemBrowser;
config.contentPolicy.devToolsEnabled = false;
config.contentPolicy.contextMenusEnabled = false;
webfront::WebFrontWithFrontend<webfront::frontend::CEFFrontend> app(config);
app.show();
```

Allow-list entries must be origins (`scheme://host[:port]`), without paths, trailing slashes,
credentials, queries, fragments or wildcards. Invalid configuration throws `std::invalid_argument`
before the listener is bound. HTTP/HTTPS schemes and hosts are compared case-insensitively and
default ports are normalized. IPv6 uses bracketed addresses, in any spelling: `[0:0:0:0:0:0:0:1]`
and `[::1]` are the same origin, in the allow-lists as in `WebFrontConfig::address`. Different hostnames (including `localhost` versus `127.0.0.1`), ports and schemes
are different origins, even when they reach the same machine. Wildcard binds (`0.0.0.0`, `::`)
use their matching loopback origin; explicitly list any additional origin used to access the app.
The request's `Host` header never grants bridge permission; a server
answers only its own names ([the `Host` of a request](NETWORK_EXPOSURE.md#the-host-of-a-request)).

Every WebSocket upgrade is checked before the server sends `101` or creates a `WebLink`.
Disallowed, malformed, opaque (`null`) and duplicate `Origin` headers receive `403 Forbidden`.
The development opt-out still rejects malformed and opaque origins and duplicates. An ordinary
HTTP request is unaffected. No JavaScript bridge protocol changes are needed. A browser sees
its usual WebSocket connection failure, so `webFront.ready` rejects; applications must handle it.
The refusal includes a plain-text HTTP body and a warning log pointing to
`contentPolicy.bridgeAllowedOrigins`, `allowMissingOrigin` and the loopback-only wildcard-bind
default. The browser WebSocket API does not expose that HTTP response body to JavaScript;
inspect the native log or network diagnostics when debugging a connection from another host.

| `framedBridgePaths` | empty | Directories whose pages may open the bridge from a frame. See [frames](#frames). |
| `contentSecurityPolicy` | unset | `Content-Security-Policy` of embedded HTML. See [Content-Security-Policy](#content-security-policy). |

## Direct origin

A [direct view](FRONTENDS.md#direct-view) loads its pages from `webfront://app` instead of HTTP. A policy reads URLs of
that origin as the application's own only when it is the policy of such a view: the page may then navigate within it and
its Blobs are its own. The policy of an application served over HTTP does not admit that origin for navigation or for the
bridge, even with `allowAnyNavigation`, and nothing that hands a URL to the system (popups sent to the system browser)
takes that scheme for a web address. `bridgeAllowedOrigins` and `navigationAllowedOrigins` stay lists of HTTP(S) origins.

## Frames

A page in an `<iframe>` or `<frame>` gets no bridge: `WebFront.js` marks its upgrade (`wf-frame=1`) and the server answers
403, so `webFront.ready` rejects. `framedBridgePaths` lists the directories that are admitted anyway, each starting and
ending with `/` (`"/widgets/"`, or `"/"` for every page).

The page says itself that it is framed. This stops an application page embedded by mistake or by another page from using
the bridge; it is **not a sandbox**: a script of the same origin can reach the bridge of its parent, or open a WebSocket
without the mark, and a native client can omit it. The developer environment (`bootstrap("developer")`) admits every
frame, because its preview and its test runner are frames.

## Content-Security-Policy

HTML files served from assets compiled into the program carry:

```
default-src 'self'; connect-src 'self' <ws or wss of the host the browser asked>; script-src 'self' 'unsafe-inline' 'wasm-unsafe-eval';
style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; media-src 'self' blob:; object-src 'none'; base-uri 'self'
```

Pages therefore load nothing from another origin and connect nowhere else. Inline scripts stay allowed because
`UI::addScript()` runs one: the policy does not stop injected markup from running. Set `contentSecurityPolicy` to your own
value, or to an empty string to send none. Files of a document root, replies of routes and, unless the application sets a
policy, the developer environment's pages carry no default policy. **Migration:** an embedded page that loads a font, a
script or an image from another site, or calls another server, now needs its own policy.

## Callback requirements

The origin check admits a page to the bridge; a registration can ask more of the caller:

```cpp
app.cppFunction("app.saveScript", saveScript, webfront::callers::localView);
```

| Requirement | Admits |
| --- | --- |
| `callers::anyone` | every admitted browser, declared on purpose |
| `callers::localView` | the proven view of an embedded frontend |
| `callers::localClient` | what `UI::isLocalClient()` admits |
| `callers::space(prefix)` | pages of a space whose path starts with `prefix` |
| `callers::when(label, predicate)` | what the predicate accepts; a throw refuses |

Requirements combine with `&&`. WebFront checks them before the function runs; a refused Promise rejects with the code
`webfront.denied` and the refusal is logged. The label appears in `registeredFunctions()` and as a comment in the generated
declarations. A function without a requirement is callable by every admitted browser; a distribution build
(`WEBFRONT_DISTRIBUTION`) logs a warning for each when it is registered.

## Deployment headers

A page whose URL carries a capability (a session `/s/<id>/` under [`app.spaces`](SPACES.md)) depends, without a
`Referrer-Policy`, on the browser's default. Current engines default to `strict-origin-when-cross-origin`: a request to
another site carries only the page's origin in `Referer` (and none from HTTPS to HTTP), while a same-origin request carries
the full URL. The path can still leave the application when the effective policy is less strict: an older engine or one
configured otherwise, or a page, a `<meta name="referrer">` or a `referrerpolicy` attribute that loosens it
(`unsafe-url`, `no-referrer-when-downgrade`). `no-referrer` states the policy explicitly instead of relying on that
default: no `Referer` at all, the application's own requests included (WebFront itself never reads it); a document or an
element can still override it, so the application's pages must not loosen it.

The last three members let the application set, from the configuration, the headers a public deployment expects on the
replies WebFront writes. They are sent by the HTTP server whatever the frontend, embedded or system browser:

```cpp
webfront::WebFrontConfig config;
config.contentPolicy.referrerPolicy   = "no-referrer";
config.contentPolicy.noSniff          = true;
config.contentPolicy.htmlCacheControl = "no-cache";
```

- `referrerPolicy` and `noSniff` go with the served files, the replies of the routes, the refusals of a mount's resolver,
  and the replies the server generates (404, 405, 413, 500...). A reply that already holds the header, compared without
  case, keeps its own: a route or a `harden` function can choose another policy for its answers. A WebSocket `101` carries
  none.
- `htmlCacheControl` goes with the `.html` and `.htm` files of the providers (the embedded pages, the document root), so
  that a browser revalidates a page after a new version of the application; their scripts and styles are left to the
  browser's heuristics. A route sets its own `Cache-Control`.
- `referrerPolicy` is a token of the Referrer Policy specification (`no-referrer`, `no-referrer-when-downgrade`, `origin`,
  `origin-when-cross-origin`, `same-origin`, `strict-origin`, `strict-origin-when-cross-origin`, `unsafe-url`), or a
  comma-separated list of them, written in lower case. Any other value, and a `htmlCacheControl` holding a control
  character, throw `std::invalid_argument` before the listener is bound.

The defaults send none of these headers, as before #674. Behind a reverse proxy, the proxy may add or replace them; the
origin the browser sees is then the proxy's, which `bridgeAllowedOrigins` must list. `Strict-Transport-Security` and
the `Content-Security-Policy` of routes and document-root files stay with the proxy or the application: the first only
makes sense on the public HTTPS name, the second depends on the application's own pages.

## Frontend mapping and scope

| Frontend | Navigation and popups | DevTools and context menus |
| --- | --- | --- |
| System browser | The external browser owns navigation and new windows; the adapter cannot intercept them. Server bridge checks still apply. | Controlled by the user's browser. |
| CEF | `OnBeforeBrowse` checks top-level navigations, including redirects; `OnOpenURLFromTab` handles new-tab requests, and `OnBeforePopup` always cancels unmanaged windows. | Context-menu filtering and Chrome command handling control DevTools; context menus can be cleared. |
| WKWebView | Navigation action/response delegates check top-level destinations; unmanaged popup creation is cancelled. All popups are blocked, including `systemBrowser`, because the public API lacks a reliable user-activation flag. | Public `inspectable` controls Safari inspection; a view override clears disabled context menus. |
| WebView2 | `NavigationStarting` cancels disallowed top-level navigations, including redirects; `NewWindowRequested` is always marked handled. | `AreDevToolsEnabled` and `AreDefaultContextMenusEnabled` settings. |
| WebKitGTK | Main-document response decisions check origins before commit (the request may already have reached its destination); new-window decisions block or forward user-initiated HTTP(S) popups. Navigation actions also reject opaque schemes such as `data:` and `blob:` in every frame. | `enable-developer-extras` setting and the `context-menu` signal. |

Same-origin page references, query strings and fragments continue working. A denied later
navigation leaves the current page alive. Popup forwarding intentionally does not use the
navigation allow-list: it opens outside the embedded window and grants no bridge access. Only
HTTP(S) destinations can be forwarded; `file:`, `javascript:`, `data:` and opaque URLs are blocked.
Forwarding requires the engine's user-initiation flag (`user_gesture` in CEF and
`IsUserInitiated` in WebView2); repeated script-only popup requests never launch the system browser.
On Windows the launcher converts UTF-8 URLs to UTF-16 for `ShellExecuteW`.
Popup launch failures are logged by both adapters and leave the application session running.
WebView2 still reports failures to read popup event data or mark it handled as session errors.

This is a top-level navigation policy, not a subresource/iframe/network sandbox. Frames, fetches,
third-party scripts, downloads, OS protocol handlers and browser extensions need separate host
controls. A same-origin script already has the application's bridge authority. The optional [TLS listener](TLS.md)
protects the transport and authenticates the server. The application owns client authentication.
Keep the default loopback bind unless remote access is deliberate.
DevTools settings control the adapter's engine UI, not inspection by native host code or an external debugger.

Custom frontends can opt into `open(address, port, page, const ContentPolicy&)`; `BasicWF` prefers
it over the legacy three- and two-argument overloads. Custom adapters are responsible for mapping
the policy to their engine; server bridge checks apply even with legacy adapters.

## Regression coverage

The unit tests check exact origin matching, normalization, allow-lists, absent/malformed/duplicate headers,
HTTP status, popup delegation, and the deployment headers on a file, a route reply, a mount's refusal and the generated
404 and 405, absent by default and kept when a route sets its own; an invalid policy throws `std::invalid_argument`
even when the requested port is already in use. Jasmine verifies the normal same-origin bridge and real denied
connections from a foreign-origin iframe and a sandboxed opaque origin, bracketed by positive
connections to the same endpoint. Rejected probes report only after the WebSocket close event,
before their parent removes their frame. Positive controls run in the original test document
and remain open until suite teardown.
Shared CEF/Xvfb, WebView2 and WKWebView lifecycle cases use native navigation cancellation notifications
and destination-page reports to exercise blocked popups/navigation and an explicitly
allowed navigation, without fixed scheduling delays. A CEF runtime probe checks every DevTools
command ID, menu filtering, user-gesture popup/new-tab forwarding and actual DevTools creation via `OnBeforeDevToolsPopup`, then closes
DevTools and verifies that the application can still navigate. DevTools use a separate client so
their internal navigation and closure do not inherit the application's policy or lifetime handlers.
WebView2 COM mocks check user-initiation flags, both engine settings and non-fatal launcher errors.
Windows launcher tests verify UTF-16 delivery without opening a desktop browser. Handshake tests
check the refusal body, its length and the warning log. All browser tests are unattended,
timeout-bounded and report a nonzero status on failure. See [frontend test commands](FRONTENDS.md#lifecycle-tests).
