# Cross-compiling WebFront

WebFront is header-only: cross-compiling it means compiling your application for another machine with WebFront's
headers and its two dependencies, stdexec and stdnet. This guide says what the build system does when the target is
not the build machine, and what exists today for each family of targets. The supported compilers and their levels are
in [ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md); the platforms that are planned and not yet supported are in
[project status](PROJECT_STATUS.md).

## What is qualified

| Target | State |
| --- | --- |
| Linux aarch64, built on the target | Qualified, tested in CI ([tiers](TEST_TIERS.md)) |
| Linux aarch64, cross-compiled | Configuration rules below; no CI job runs it |
| Android | The library and its mobile unit tests compile for `x86_64` and `arm64-v8a` with NDK r30 and the tests pass on an emulator; no frontend, no supported level, no CI job ([profile](adr/ADR-022-profils-et-niveaux-de-support.md)) |
| iOS, iPadOS | Platform guards only; never compiled with an iOS SDK in this repository |

Nothing in this table but its first line is a supported platform. A mobile application cannot show an interface yet:
the Android and iOS frontends are planned work.

## The target is named once

`include/webfront/Platform.hpp` names the target: `WEBFRONT_TARGET_WINDOWS`, `WEBFRONT_TARGET_MACOS`,
`WEBFRONT_TARGET_LINUX`, `WEBFRONT_TARGET_ANDROID` and `WEBFRONT_TARGET_IOS`, of which at most one is 1, with the
`webfront::platform` constants beside them. A mobile target is decided first, because the compiler takes Android for a
Linux (`__linux__`) and iOS for a Darwin (`__APPLE__`).

The code that selects a frontend, opens a window or starts a command of the system tests these macros, never the
compiler's own. On Android and iOS:

- `NativeWebViewFrontend` is declared and throws a diagnostic that names the platform when it is initialized or
  opened; no desktop adapter (WebView2, WKWebView on AppKit, WebKitGTK) is selected, and `nativeWebViewAvailable` is
  false.
- `DefaultBrowserFrontend` throws as well: a mobile process starts no browser, and neither `xdg-open` nor `open` is
  ever run.
- The interface-thread loop of `BrowserWithUILoopFrontend` reports that the platform has none: the system owns the main
  loop.

Code that only uses a facility of the kernel or of the C library (a file descriptor, a path, a clock) may keep testing
the compiler's macros.

## CMake

- **Frontend options.** `WEBFRONT_EMBED_WEBKITGTK`, `WEBFRONT_EMBED_WKWEBVIEW`, `WEBFRONT_EMBED_WEBVIEW2` and
  `WEBFRONT_EMBED_CEF` are checked against `CMAKE_SYSTEM_NAME`: with `Android` or `iOS` none of them can be enabled,
  and none is probed.
- **Automatic detection.** `WEBFRONT_AUTODETECT_NATIVE` probes WebKitGTK with pkg-config. When cross-compiling, a
  WebKitGTK found on the build machine says nothing about the target: the engine stays off unless pkg-config searches
  the target's packages, either through `PKG_CONFIG_LIBDIR`, as cross toolchains and Yocto set it, or because
  `PKG_CONFIG_EXECUTABLE` is a pkg-config of the target (`aarch64-linux-gnu-pkg-config`). `PKG_CONFIG_SYSROOT_DIR`
  alone is not enough: it prefixes the paths of a package found on the host without redirecting the search. An
  explicit `-DWEBFRONT_EMBED_WEBKITGTK=ON` always wins.
- **Examples.** They are desktop applications and are not built for `Android` or `iOS`, whatever
  `WEBFRONT_BUILD_EXAMPLES` says.
- **Dependencies.** A sealed build gives the sources of stdexec and stdnet with `WEBFRONT_STDEXEC_SOURCE_DIR` and
  `WEBFRONT_STDNET_SOURCE_DIR` instead of downloading them ([distribution](DISTRIBUTION.md)).
- **Tests.** `WEBFRONT_ENABLE_TESTING` downloads tools that run on the build machine and builds browser tests: keep it
  `OFF` for a mobile target. For Linux, `CMAKE_CROSSCOMPILING_EMULATOR` lets CTest run the unit tests under an
  emulator.

## Linux aarch64

[`cmake/toolchains/linux-aarch64.cmake`](../cmake/toolchains/linux-aarch64.cmake) is an example toolchain file for the
GNU cross compilers of a distribution. Copy it and adapt it to your compiler and sysroot:

```bash
cmake -S . -B build-aarch64 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-aarch64.cmake \
  -DWEBFRONT_SYSROOT=/path/to/sysroot
cmake --build build-aarch64 --parallel
```

Without `WEBFRONT_SYSROOT` the library, the system browser frontend and the unit tests build; a native window needs
the sysroot, where WebKitGTK 6.0 and its development files are installed.

## Android

The NDK brings its own toolchain file, which sets `CMAKE_SYSTEM_NAME` to `Android`:

```bash
cmake -S . -B build-android \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28
```

The unit scenarios that exercise the library alone are a project of their own, `test/mobile/`, built from the sources of
`test/unit` (the main project's tests need a process to start, a browser and the build machine's files). The NDK's own CMake
and Ninja come with the SDK package `cmake;3.31.6`:

```bash
cmake -S test/mobile -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-28 -DCMAKE_BUILD_TYPE=Release \
  -DWEBFRONT_MOBILE_SOURCE_DIR=/data/local/tmp/webfront-src
cmake --build build-android --parallel 6
test/mobile/run-android.sh build-android/webfront_mobile_tests   # an emulator or a device on adb
```

Observed on 2026-12-18 with NDK r30 (Clang 21) at API level 28, for `arm64-v8a` and `x86_64`: the library and the 333
scenarios compile with the project's `-Werror`; on an API 35 `x86_64` emulator they pass, except that a scenario that depends
on timing fails now and then in a complete run. Below API 28 the C library lacks `getentropy`, which the loopback credentials
use, and below 29 `std::timespec_get`. The segments of the executables are aligned on 16 KiB pages without an option. This
is an observation, not a supported level: ADR-022 lists it at S3, nothing ran on a device, and no CI job runs it.

## iOS and iPadOS

CMake targets iOS with `-DCMAKE_SYSTEM_NAME=iOS` and an Xcode installation. The platform guards are checked by
simulation only (below); the library has not been compiled with an iOS SDK in this repository.

## How the guards are tested

The CTest cases `MobilePlatformGuards.Android` and `MobilePlatformGuards.iOS` compile `test/unit/MobilePlatformGuards.cpp`
on the build machine with `WEBFRONT_TARGET_ANDROID=1` or `WEBFRONT_TARGET_IOS=1` defined beforehand, which
`Platform.hpp` accepts for that purpose. They need neither an NDK nor Xcode, and fail when a frontend header goes back
to testing `__linux__` or `__APPLE__`. `NativeAutodetectReconfiguration` covers the CMake rules above. An application
never defines these macros.
