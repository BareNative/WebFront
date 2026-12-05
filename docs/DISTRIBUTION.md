# Distributing an application

WebFront does not package, sign or update an application: those remain application work
([ADR-028](adr/ADR-028-distribution.md)). What it provides today is a bill of materials.

## Bill of materials

```cmake
webfront_write_sbom(
    OUTPUT  "${CMAKE_BINARY_DIR}/myapp.spdx.json"
    NAME    myapp
    VERSION 1.2.0
    LOCK    "${CMAKE_SOURCE_DIR}/webfront-packages.lock.json"
    PACKAGE WebView2 1.0.3537.50 https://www.nuget.org/packages/Microsoft.Web.WebView2)
```

The function is defined once WebFront is part of the build (`add_subdirectory` or CPM). It writes SPDX 2.3 JSON at
configure time (and again at the next build when the lock or a Git revision of those sources changes), listing:

- WebFront, stdnet and, when stdnet takes it from FetchContent, stdexec, at the commit checked out in the sources the build
  uses (`NOASSERTION` for a copy without Git history). A `STDEXEC::stdexec` of your own is not listed: add it with
  `PACKAGE`;
- every package of the `wf` lock given with `LOCK`, with its version and integrity. A lock also holds development
  tools whose code is not in the shipped bundle: the list is an upper bound of the JavaScript you ship;
- what you add with `PACKAGE <name> <version> <download location>`.

It does not list the compiler's libraries, system libraries or the engine of an embedded frontend, and it declares no
license: add what you ship, and complete the licenses with your own tooling. Set `SOURCE_DATE_EPOCH` for the same bytes
from the same inputs.

## Elsewhere

- WebKitGTK sandbox profile: [WebKitGTK](WEBKITGTK.md).
- Embedding the interface in the executable: [embedded assets](EMBEDDED_ASSETS.md) and `wf embed`.
