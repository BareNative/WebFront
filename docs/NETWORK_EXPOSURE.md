# Reaching an application from another machine

An application listens on the loopback (`127.0.0.1`) and needs nothing of this page. One whose interface is shown by the
browser of another machine, such as a device without a screen, **declares** it with `WebFrontConfig::exposure`
([ADR-035](adr/ADR-035-exposition-au-reseau.md)).

```cpp
webfront::WebFrontConfig config{.address = "0.0.0.0", .port = "8080"};
config.exposure = webfront::NetworkExposure{
    .publicOrigins = {"http://192.168.1.20:8080"},
    .clients       = webfront::ClientAdmission::anyone,
    .transport     = webfront::RemoteFileTransport::plaintextAccepted};
webfront::WebFrontWithFrontend<webfront::frontend::HeadlessFrontend> app{std::move(config)};
app.show();  // "WebFront: serving http://192.168.1.20:8080/index.html"
```

This example is open to its whole network: every machine that reaches the port may call every registered function that sets no
[requirement](CONTENT_POLICY.md#callback-requirements). **WebFront authenticates no one.** Keep it for an isolated network;
elsewhere, [pair the browsers](#pairing-the-browsers), or put a reverse proxy or a VPN that authenticates in front.

## The declaration

| Member | Meaning |
| --- | --- |
| `publicOrigins` | What the browsers show: `scheme://host[:port]`. They may open the bridge, and a frontend without a window prints them. Choose the port: a free one (`"0"`) cannot be declared. |
| `clients` | `pairing`: a browser is served once it opened an address [drawn by the application](#pairing-the-browsers). `byDeployment`: a proxy or a VPN authenticates every client and the listener is reached no other way. `anyone`: nobody is checked. There is no default. |
| `transport` | `httpsByDeployment`, `encryptedByDeployment` or `plaintextAccepted`, with the meaning they have for `remoteFileTransport`. Not needed with the [integrated TLS](TLS.md). It opens no file: `remoteFileTransport` still decides that. |
| `pairing` | The `webfront::Pairing` that `ClientAdmission::pairing` needs; refused with another choice. |

These are your word: WebFront verifies neither the proxy nor the encryption. It refuses at construction, before it listens, an
address beyond the loopback without a declaration, and a declaration that is incomplete or contradicts the configuration.

An application that listens on the loopback behind a reverse proxy declares its public origin in the same way:

```cpp
webfront::WebFrontConfig config{.port = "8080"};
config.exposure = webfront::NetworkExposure{
    .publicOrigins = {"https://panel.example"},
    .clients       = webfront::ClientAdmission::byDeployment,
    .transport     = webfront::RemoteFileTransport::httpsByDeployment};
```

The window or the system browser that the application opens on its own machine keeps the local address, which is always admitted.

## Pairing the browsers

A device of its own, with no proxy in front, admits the browsers to which somebody gave one of its addresses:

```cpp
#include <webfront/components/pairing/Pairing.hpp>

const auto pairing = std::make_shared<webfront::Pairing>();
config.exposure = webfront::NetworkExposure{
    .publicOrigins = {"https://panel.example"},
    .clients       = webfront::ClientAdmission::pairing,
    .transport     = webfront::RemoteFileTransport::httpsByDeployment,
    .pairing       = pairing};
webfront::WebFrontWithFrontend<webfront::frontend::HeadlessFrontend> app{std::move(config)};
app.show();  // "WebFront: serving https://panel.example/webfront/pair/#3f0c.../index.html"
```

The address holds a secret after its `#`, a part that the browser sends in no request. The page it opens exchanges the secret
for a cookie (`HttpOnly`, `SameSite=Strict`, and `Secure` in HTTPS), then opens the application's page. Without that cookie,
pages, routes and bridge all answer `403`.

- **An address works once**, for ten minutes, or for `PairingOptions::secretLifetime`. Twenty wrong secrets
  (`maxAttempts`) withdraw the addresses not yet used.
- **For another browser, or after that delay**, `pairing->addresses()` draws a new secret and returns the address at each
  public origin. Show it, as a QR code for instance, when somebody at the device asks for it. `pairing->withdraw()` cancels it.
- **To remove a browser**, `pairing->revoke(id)` refuses it and closes its pages; a download being sent finishes.
  `pairing->clients()` lists the browsers, `ui.pairedClient()` names the one that calls, `revokeAll()` removes them all.
- **Every browser is paired**, the window or the system browser of the application included: `show()` and `start()` open such an
  address by themselves. A host that mounts a view itself loads `pairing->entrance(page)`, relative to the application's
  address. A [direct view](FRONTENDS.md#direct-view) crosses no network and needs none.

What it does not do:

- It tells browsers apart, not people: **whoever reads an address first may use it**. An address printed on the standard error
  reaches the logs of a service, and one given to the system browser can be read in the list of processes of the machine.
- With `plaintextAccepted`, whoever observes the network can take the cookie, and then is that browser.
- It gives no authority: a paired browser is not a local client, and a sensitive function keeps its own
  [requirement](CONTENT_POLICY.md#callback-requirements).
- The clients are forgotten when the application ends. Somebody on the network can use the attempts up, and a new address is then needed.
- A link on another site opens the application with a `403`, as the browser withholds the cookie; the page offers to open it again.
- A program without the cookie, a media player given a transferable read ([ADR-020](adr/ADR-020-services-systeme.md)) for instance, is refused.

## What an exposed application refuses

- A bridge connection without `Origin`, or from an origin that is neither its own, nor public, nor in `bridgeAllowedOrigins`.
- A request without `Host`.
- `trustLoopbackClients`, `allowPtyPages`, `contentPolicy.allowAnyBridgeOrigin` and the developer environment, which trust the
  local machine.

A remote browser is never a local client: `ui.isLocalClient()` stays false for it. A page in `http://` of another machine is not
a secure context either, so the browser withholds the features it keeps for those.

## The `Host` of a request

Every application, exposed or not, answers only these names, and refuses the others with `421`:

- `localhost`, `127.x.y.z` and `[::1]`, on any port, so that a port forward works;
- the address it listens on, its public origins, and the origins of `contentPolicy.bridgeAllowedOrigins`.

A foreign site can have its own name resolved to `127.0.0.1` (DNS rebinding) and would otherwise read what the server serves. A
local name of yours, such as `http://app.localhost:9002`, goes in `bridgeAllowedOrigins`. These checks stop browsers, not a
program, which writes the headers it wants.

## The former constructor

`WebFront app("8080", "web")` listens on every interface and serves a directory without any declaration. It is deprecated, keeps
that behaviour, without the check of `Host`, until the next major version, and will then listen on the loopback. Replace it:

```cpp
webfront::WebFront app{webfront::WebFrontConfig{.port = "8080", .documentRoot = "web"}};
```
