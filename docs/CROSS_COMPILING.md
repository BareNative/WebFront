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
| Linux riscv64, cross-compiled | The library and the whole fast tier of the tests compile with GCC 15 and pass under QEMU (job `riscv64-qemu`, weekly); nothing ran on a board, no supported level |
| Android | The library and its mobile unit tests compile for `x86_64` and `arm64-v8a` with NDK r30; the tests run on an emulator in CI (`android-emulator`). `AndroidWebViewFrontend` ([Android](ANDROID.md)) shows a page on the emulator in CI (`android-direct-view`) and was qualified by hand on one tablet. Level S3, not a supported platform ([ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md)) |
| iOS, iPadOS | The library and its mobile unit tests compile for the simulator and for a device (`arm64`) with Xcode; the tests run on the simulator. `UIKitWKWebViewFrontend` ([iOS](IOS.md)) shows a page on the simulator in CI (`ios-simulator`); no physical device was tried. Level S3, not a supported platform |

Nothing in this table but its first line is a supported platform. The mobile frontends are optional: without them a
mobile application gets the diagnostic described below. [Project status](PROJECT_STATUS.md) says what each was tried on.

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

## Linux riscv64 under QEMU

[`cmake/toolchains/linux-riscv64.cmake`](../cmake/toolchains/linux-riscv64.cmake) selects the GNU cross compilers of the
distribution (`g++-riscv64-linux-gnu`). The fast tier of the tests runs on the build machine under `qemu-user`. Several of its
scenarios start programs of their own, and others follow a path from `/`. The kernel must therefore know how to run a riscv64
program, and its libraries must be those of the distribution (`libstdc++6:riscv64`, `libglib2.0-0t64:riscv64`,
`libssl-dev:riscv64`). `qemu-riscv64 -L <directory>` is not enough: it starts no other program, and shows that directory in place
of `/`. The job `riscv64-qemu` of `BuildAndTest.yml` has the complete commands, for a container of Ubuntu 26.04:

```bash
test/tools/RegisterRiscv64.sh   # as the superuser of a container made for it: it changes what the kernel runs
WEBFRONT_TEST_TIMEOUT_FACTOR=5 cmake -S . -B build-riscv64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/linux-riscv64.cmake" -DCMAKE_BUILD_TYPE=Release \
  -DWEBFRONT_ENABLE_TESTING=ON -DWEBFRONT_BUILD_EXAMPLES=OFF -DWEBFRONT_AUTODETECT_NATIVE=OFF -DWEBFRONT_TEST_UNIT_SHARDS=4
cmake --build build-riscv64 --target test/unit/all --parallel 4
ctest --test-dir build-riscv64 -L '^fast$' --parallel 4 --output-on-failure   # not as the superuser
```

Observed on 2027-01-01 with GCC 15.2 and QEMU 10.2 (Ubuntu 26.04): the tier, with its 1,011 unit scenarios, has no failure; the
case of the hardware video encoder is skipped. riscv64 asks for aligned accesses, which GCC reports where a pointer is cast to
a more aligned type: a message of the bridge is read in place at the start of the buffer its transport allocated, and the code
says so. No browser test runs there, and an emulator is not a board: nothing here says how the library performs or behaves on
hardware.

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
test/mobile/RunAndroidUnitScenarios.sh build-android/webfront_mobile_tests   # each scenario in a process of its own, as CI does
```

`test/mobile/BootEmulator.sh` boots a headless API 35 `x86_64` emulator (and creates its virtual device) from an SDK that has the
emulator and the `system-images;android-35;google_apis;x86_64` package.

Observed on 2026-12-18 with NDK r30 (Clang 21) at API level 28, for `arm64-v8a` and `x86_64`: the library and the 336
scenarios compile with the project's `-Werror`; on an API 35 `x86_64` emulator they pass, each in a process of its own (six runs out of six). In one
process a scenario that depends on timing fails now and then, which is why CI runs them one by one. Below API 28 the C library lacks `getentropy`, which the loopback credentials
use, and below 29 `std::timespec_get`. The segments of the executables are aligned on 16 KiB pages without an option. This
is an observation, not a supported level: ADR-022 lists it at S3, and the unit scenarios have not run on a device. The CI job `android-emulator` builds both ABIs and runs the `x86_64` scenarios on an emulator.

## iOS and iPadOS

[`cmake/toolchains/ios.cmake`](../cmake/toolchains/ios.cmake) selects the SDK of Xcode, the architecture and the minimum
iOS version (`WEBFRONT_IOS_PLATFORM` `simulator` or `device`, `WEBFRONT_IOS_DEPLOYMENT`, `WEBFRONT_IOS_ARCHITECTURES`).
Xcode must be installed and selected: the Command Line Tools have no iOS SDK. [`test/mobile/`](../test/mobile/CMakeLists.txt)
is a project of its own that builds the scenarios of `test/unit/` which exercise the library alone:

```bash
export CPM_SOURCE_CACHE=$HOME/.cache/CPM
cmake -S test/mobile -B build-ios-sim -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake
cmake --build build-ios-sim
xcrun simctl create wf-iphone iPhone-17 iOS-27-3 && xcrun simctl boot wf-iphone   # any installed iOS runtime
xcrun simctl spawn booted build-ios-sim/webfront_mobile_tests
# a device: -DWEBFRONT_IOS_PLATFORM=device (compiles and links; running it needs a signed application)
```

Observed on 2026-12-18 (Xcode 27.3, iOS 16.4 deployment target): 332 scenarios, 15,094 assertions, all passed on the iOS 27.3 simulator. This is a profile at level S3 ([ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md)), not a supported platform.

What the iOS SDK refuses, and what was done (the library compiles at iOS 16.4 without any other iOS-specific code):

| Finding | Where | Resolution |
| --- | --- | --- |
| `getentropy` and `<sys/random.h>` do not exist | MCP credentials, TLS | `webfront::mcp::transport::platform::entropy()` uses `arc4random_buf` on Apple |
| `std::from_chars` for floating-point types is available from iOS 26 only | `testing/Host.hpp`, the native rendering example | Not in the library. Those two are not built for a phone |
| `system()`, `posix_spawn_file_actions_addchdir_np` and `libproc.h` are unavailable | `testing/Process.hpp`, the PTY component, tests that start a process | A phone application starts no process: these scenarios are not in `test/mobile/` |

The scenarios that need the repository, a browser or another process (the developer environment, the browser frontends,
the PTY, the native rendering example) are not in `test/mobile/`; the others are, and the project compiles them with the
warnings of the main project as errors.

## How the guards are tested

The CTest cases `MobilePlatformGuards.Android` and `MobilePlatformGuards.iOS` compile `test/unit/MobilePlatformGuards.cpp`
on the build machine with `WEBFRONT_TARGET_ANDROID=1` or `WEBFRONT_TARGET_IOS=1` defined beforehand, which
`Platform.hpp` accepts for that purpose. They need neither an NDK nor Xcode, and fail when a frontend header goes back
to testing `__linux__` or `__APPLE__`. `NativeAutodetectReconfiguration` covers the CMake rules above. An application
never defines these macros.
