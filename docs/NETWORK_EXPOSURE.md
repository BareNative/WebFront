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
[requirement](CONTENT_POLICY.md#callback-requirements). **WebFront authenticates no client.** Keep it for an isolated network;
elsewhere, put a reverse proxy or a VPN that authenticates in front.

## The declaration

| Member | Meaning |
| --- | --- |
| `publicOrigins` | What the browsers show: `scheme://host[:port]`. They may open the bridge, and a frontend without a window prints them. Choose the port: a free one (`"0"`) cannot be declared. |
| `clients` | `byDeployment`: a proxy or a VPN authenticates every client and the listener is reached no other way. `anyone`: nobody is checked. There is no default. |
| `transport` | `httpsByDeployment`, `encryptedByDeployment` or `plaintextAccepted`, with the meaning they have for `remoteFileTransport`. Not needed with the [integrated TLS](TLS.md). It opens no file: `remoteFileTransport` still decides that. |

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
