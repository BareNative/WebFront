# Distributing an application

Four things help to ship a WebFront application ([ADR-028](adr/ADR-028-distribution.md)): the installed library with its
vcpkg port and Conan recipe, a CPack installer, a bill of materials and an optional verified updater. WebFront publishes no
package, holds no key and runs no server: publishing, signing and serving updates are the application's.

The packages of the platforms that are planned and not yet supported (an AAR for Android, a Swift Package for iOS, a Yocto
layer, an ESP-IDF component) are the subject of a proposed decision, [ADR-033](adr/ADR-033-distribution-par-plateforme.md);
the Swift Package and the AAR exist below, the Yocto layer and the ESP-IDF component do not yet.

## Consuming WebFront as a package

`cmake --install <build> --prefix <prefix>` of a top-level WebFront build (`WEBFRONT_INSTALL`, on by default there) installs
the headers, the pinned stdnet and stdexec (apart, in `include/webfront-deps/`), their licenses and the CMake files:

```cmake
find_package(WebFront CONFIG REQUIRED)              # with a frontend: ... COMPONENTS WebKitGTK
add_executable(app main.cpp)
target_link_libraries(app PRIVATE WebFront::WebFront)
```

The configuration downloads nothing. It defines `WebFront::WebFront`, `WebFront::Bdd` and the public helpers
(`webfront_use_native_window`, `webfront_use_native_rendering`, `webfront_embed_directory`, `webfront_write_agent_guide`, `webfront_write_sbom`,
`webfront_mcp_view` (see [APPLICATION_MCP](APPLICATION_MCP.md)),
`webfront_package`, `webfront_use_updater`, `webfront_use_distribution`, `webfront_generate_webkitgtk_profile`,
`webfront_bdd_discover_tests`). Differences from `add_subdirectory` or CPM:

- no frontend is detected: ask for it with a component (`WebKitGTK`, `WKWebView`, `WebView2`) or `-DWEBFRONT_EMBED_...=ON`;
- WebView2 also needs `WEBFRONT_WEBVIEW2_SDK_DIR`, an extracted `Microsoft.Web.WebView2` NuGet package;
- CEF, `webfront_add_jasmine_test` and the `wf` tools are not part of the package;
- a target `stdnet::stdnet` or `STDEXEC::stdexec` that your project already defines is used instead of the bundled headers.

A WebFront installed with a compiler whose standard library has `std::execution` holds no stdexec, and is refused by a
compiler without it.

### vcpkg and Conan

Both recipes are in the repository and build the checkout they sit in. They are not published in the vcpkg or Conan
registries. Their installation step downloads the pinned stdnet and stdexec archives and verifies their digests; afterwards
your project configures with no network.

```bash
vcpkg install webfront --overlay-ports=<checkout>/cmake/packaging/vcpkg
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake

conan create <checkout>/cmake/packaging/conan -s compiler.cppstd=23
# conanfile.txt: [requires] webfront/1.3.0, [generators] CMakeDeps CMakeToolchain
conan install . -s compiler.cppstd=23 --output-folder=build
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=build/conan_toolchain.cmake
```

vcpkg's binary cache does not see changes of the checkout: use `--binarysource=clear` after changing WebFront.

To build WebFront itself without downloading, give the sources of the pinned dependencies
(`cmake/WebFrontDependencies.cmake`): `-DWEBFRONT_STDNET_SOURCE_DIR=... -DWEBFRONT_STDEXEC_SOURCE_DIR=...`.

### iOS and iPadOS

The iOS frontend is headers only (ADR-033): there is no XCFramework, no static library and no compiled host code to ship. An application
compiles the C++ it uses, with its own options, from the installed headers, in one of two ways.

**CMake.** Install WebFront on a Mac, then configure your project with the toolchain the installation carries:

```bash
cmake --install build --prefix <prefix> --component WebFront
cmake -S . -B build-ios -G Ninja -DCMAKE_TOOLCHAIN_FILE=<prefix>/share/cmake/WebFront/toolchains/ios.cmake \
      -DWebFront_DIR=<prefix>/share/cmake/WebFront        # WEBFRONT_IOS_PLATFORM=device for an iPhone or iPad
```

```cmake
find_package(WebFront CONFIG REQUIRED)
add_executable(MyApp main.cpp index.html index.mjs)
set_source_files_properties(index.html index.mjs PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_link_libraries(MyApp PRIVATE WebFront::WebFront)
webfront_link_uikit(MyApp)
webfront_uikit_bundle(MyApp IDENTIFIER com.example.MyApp PRIVACY_MANIFEST)
```

**Swift Package (Xcode).** `cmake -DWEBFRONT_PREFIX=<prefix> -DWEBFRONT_SWIFT_PACKAGE_DIR=<directory> -P cmake/packaging/swift/WebFrontSwiftPackage.cmake`
writes a local package from the installation: the headers (with the pinned stdnet and stdexec and their licenses) and a `Package.swift`
whose single target holds no compiled code. Add the directory to an Xcode project with *Add Package Dependencies > Add Local*, and
include `<webfront/...>` from the C++ or Objective-C++ files of your target, which Xcode compiles with C++23 and Blocks. A package cannot give its definitions to its dependents: your target sets `STDNET_USE_STDEXEC=1`, `WEBFRONT_EMBED_UIKIT` and `-fblocks` (`test/mobile/swift-consumer/Package.swift` is a working manifest). The generator refuses a directory that overlaps the installation it reads. WebFront does
not publish this package in a registry (ADR-033): you build it from your checkout.

`test/mobile/RunIosConsumer.sh` does both from an installation, outside the repository: it builds a Hello World from the installed
package for the simulator, builds the Swift Package's target and a target that depends on it (`test/mobile/swift-consumer/`) with SwiftPM for `arm64-apple-ios16.4-simulator`, runs the application on a
booted simulator and checks its answer. The installation downloads nothing; the first configure of the checkout fetches the pinned
dependencies.

**What the application owns.** Signature, provisioning profile and the stores (ADR-028). The application's resources
(`NativeAppWithAssets<Provider>` or the files of the bundle as above) are in the bundle: nothing is downloaded at run time.
`PRIVACY_MANIFEST` adds an empty `PrivacyInfo.xcprivacy` (no tracking, no collected data, no required-reason API): the frontend and the
bridge import none of Apple's required-reason APIs (`nm -u` of the test applications lists no `stat`, boot-time, disk-space or
`NSUserDefaults` symbol), but the application compiles the headers it uses and must scan its own binary and declare the reasons of what its
own code calls. `webfront_write_sbom()` lists the system WebKit when `webfront_link_uikit()` was called.

### Android

An Android application's C++ is compiled by its own NDK build (API 28 or later, NDK r30, [ADR-022](adr/ADR-022-profils-et-niveaux-de-support.md));
WebFront ships no compiled library. The **AAR** is what a Gradle application adds: the Java classes of the host
(`org.webfront.android.WebFrontHost` so far, whose `VERSION` is the one of the headers) and the headers, as a header-only
[Prefab](https://developer.android.com/build/native-dependencies) package. It is built from an installation of your checkout and
published to a Maven directory. A release attaches that directory as `webfront-android-<version>-maven.zip`, with its SHA-256
(`.github/workflows/ReleaseVersion.yml`): unzip it and name it as the repository below. ADR-033 publishes the AAR nowhere else while
the project is pre-alpha; Maven Central is planned once the interface is stable, and is not available today:

```bash
cmake --install build --prefix <prefix> --component WebFront
cmake -DWEBFRONT_PREFIX=<prefix> -DWEBFRONT_ANDROID_PACKAGE_DIR=<package> -P cmake/packaging/android/WebFrontAndroidPackage.cmake
cd platform/android && gradle -PwebfrontPackage=<package> -PwebfrontRepository=<maven directory> :webfront:publish
```

The application then names the repository and the dependency, turns Prefab on and uses the package from its CMake project
(`test/mobile/android-consumer/` is a working one):

```kotlin
// settings.gradle.kts, dependencyResolutionManagement { repositories { ... } }: no public repository is asked for WebFront
exclusiveContent {
    forRepository { maven { url = uri("<maven directory>") } }
    filter { includeGroup("org.webfront") }
}
// app/build.gradle.kts
android { buildFeatures { prefab = true } }
dependencies { implementation("org.webfront:webfront:<version>") }
```

```cmake
find_package(webfront REQUIRED CONFIG)
add_library(app SHARED app.cpp)
target_compile_features(app PRIVATE cxx_std_23)
target_compile_definitions(app PRIVATE STDNET_USE_STDEXEC=1)   # a Prefab module cannot give definitions to its users
target_link_libraries(app PRIVATE webfront::webfront)
```

The package holds the headers of the library with the pinned stdnet and stdexec merged in, no `.so` or `.a`, and no permission:
the application's manifest asks for none while the transport is direct (ADR-017). A host and headers of different versions are
refused: the application's native code passes `webfront::version` to `WebFrontHost.requireHeaders`, which throws and names both. The
AAR also holds the Java side of the Android frontend, `org.webfront.android.WebFrontView` (`docs/ANDROID.md`), which depends on
androidx.webkit; nothing here says that Android is supported (`docs/PROJECT_STATUS.md`). The application's resources are compiled into its library, with an embedded provider (`fs::DefaultFSWith<Provider>`, which is what
`NativeAppWithAssets<Provider>` composes for a desktop window; the Android frontend is the one you pass to `BasicWF`): nothing is
downloaded at run time. The Game of Life of `examples/android/life/` is built that way from the AAR alone, with the interface that
`wf embed` generates, and started on the emulator by the CI job `android-life`.

`test/mobile/RunAndroidConsumer.sh` does all of it: it installs, writes the package, publishes the AAR, builds the consumer from that
Maven directory alone (outside the repository), checks that the AAR holds no compiled library, and runs the consumer on an emulator,
which reports the version of the headers and checks that another is refused. `webfront_write_sbom()` lists the system WebView when
you ask for it with `ENGINES AndroidWebView` (the application that uses `AndroidWebViewFrontend` says so); that entry also lists the AAR (at the version of the headers)
and `androidx.webkit`, its Gradle dependency, with the version the AAR requests in a comment: the version shipped, and the libraries it
pulls in, are resolved by the application's Gradle build, which the SBOM does not see.
`test/mobile/RunAndroidDirectView.sh` does the same for an application that shows a page through the frontend, with no permission and no
listening socket.

## Installers

```cmake
webfront_package(app NAME "My App" VERSION 1.2.0 VENDOR "Me" CONTACT "me@example.org" IDENTIFIER org.example.app
    APPARMOR_ABI 4.0 LICENSE_FILE LICENSE
    SBOM SBOM_ARGUMENTS LOCK "${CMAKE_SOURCE_DIR}/webfront-packages.lock.json"
    SIGN_COMMAND codesign --force --sign "My identity")
```

Then `cmake --build <build> --target package` (or `cpack` in it) writes one installer of that application only:

| System | Format | Installs | Removal |
| --- | --- | --- | --- |
| Linux | Debian package | `/usr/bin`, a desktop entry, `/usr/share/<name>` (SBOM, `FILES`), `/usr/share/doc/<name>` (license) | `apt remove` / `dpkg --purge` |
| macOS | disk image (DragNDrop) | the `.app` bundle, copied by the user | deleting the bundle |
| Windows | NSIS installer (NSIS 3 required to build it) | `Program Files`, a start-menu entry | its uninstaller, also in Settings |

- **WebKitGTK.** The application is built for distribution (the sandbox is required) and the package depends on
  `libwebkitgtk-6.0-4`. `APPARMOR_ABI 4.0` adds the [sandbox profile](WEBKITGTK.md) of the installed executable, loaded at
  installation, for Ubuntu 24.04 and later; without it, no profile is packaged. RPM and AppImage are not produced.
- **WebView2.** The installer looks for the Evergreen runtime. When it is absent it runs `WEBVIEW2_BOOTSTRAPPER`, the
  `MicrosoftEdgeWebview2Setup.exe` you downloaded from Microsoft and ship under its terms; without one it only says so.
- **Signing.** `SIGN_COMMAND` runs on the staged executable, or the macOS bundle, with its path appended: `codesign`,
  `signtool sign /fd SHA256 ...`, or your own tool, with your identity. A failure stops the packaging. Signing the installer
  itself, notarizing a disk image and signing a Debian repository are done afterwards with the platform's tools; without
  them, macOS Gatekeeper and Windows SmartScreen warn or refuse.
- Libraries that the application needs and the system lacks are yours to install (`FILES`, `DEPENDS`). Link the MSVC runtime
  statically, as [the Life package](../examples/life/package/CMakeLists.txt) does, or ship its redistributable.

The CI packages the embedded Game of Life this way on the three systems, installs it, runs `--check` and removes it
(`test/cmake/CheckLifeInstaller.cmake`). The removal is checked beyond the application's directory: on Windows the entries of
Settings and of the start menu are the same before the installation and after the uninstaller; on Debian every file of the
package is gone after `dpkg --purge` and dpkg forgets the package; on macOS the bundle is the whole installation. The check does
not open the installed application's window.

## Verified updates

`<webfront/components/update/Updater.hpp>` is optional and outside the core ([ADR-010](adr/ADR-010-composants-et-outils-optionnels.md)).
It replaces one executable file with a candidate whose signature matches the application's public key:

```cmake
webfront_use_updater(app)   # CNG on Windows, Security.framework on macOS, OpenSSL's libcrypto 3 elsewhere
```

```cpp
using namespace webfront::update;
Updater updater{executablePath()};
updater.recover();                                    // first thing at start-up
// ... download the new executable and its signature, by your own means ...
updater.apply(candidate, signature, PublicKey::fromPem(myPublicKey));  // then restart
// ... in the new version, once it works:
updater.confirm();
```

The signature is ECDSA P-256 with SHA-256 in DER, which the three systems verify natively; WebFront implements no
cryptography. Create the key and sign a release with OpenSSL, and keep the private key off the build and update servers:

```bash
openssl ecparam -name prime256v1 -genkey -noout -out update-key.pem
openssl ec -in update-key.pem -pubout -out update-key.pub    # embed this one
openssl dgst -sha256 -sign update-key.pem -out app.sig app
```

- The candidate is copied beside the executable and the copy is verified: a refused signature changes nothing.
- The former executable stays beside it until `confirm()`. `rollback()` restores it; `recover()` restores it too after three
  starts without confirmation (`recover(n)` changes the number), or after an interrupted update that left no executable.
- Linux and macOS swap with one atomic rename. Windows swaps with one `ReplaceFile` call, which works while the former
  executable runs and keeps it as the backup; that call is the system's and not an atomic primitive, so a power cut during it
  can leave no executable under its name. `recover()` restores it, and must then be run by what starts the application (a
  launcher, a service or the installer).
- The signature says who produced the file, not that it is newer: compare versions, from data you trust, before `apply()`.
- It replaces one file. It does not update a macOS bundle (replacing its executable breaks the bundle's signature), an
  application installed where it cannot write (`/usr/bin`, `Program Files` without elevation), or resources beside it.
- One updater at a time works on an executable.

## Bill of materials

```cmake
webfront_write_sbom(
    OUTPUT  "${CMAKE_BINARY_DIR}/myapp.spdx.json"
    NAME    myapp
    VERSION 1.2.0
    LICENSE MIT
    LOCK    "${CMAKE_SOURCE_DIR}/webfront-packages.lock.json"
    PACKAGE extra 2.0 https://example.org/extra
    SYSTEM  libfoo 3.1
    LICENSES extra BSD-3-Clause)
```

It writes SPDX 2.3 JSON at configure time (and again at the next build when the lock or a Git revision of those sources
changes), listing:

- WebFront, stdnet and, when it is used, stdexec, at the commit of the sources the build uses (`NOASSERTION` for a copy
  without Git history; an installed package records the revisions it was built from). A `STDEXEC::stdexec` of your own is not
  listed: add it with `PACKAGE`;
- every package of the `wf` lock, with its version, integrity and the license of its manifest. A lock also holds development
  tools whose code is not in the shipped bundle: the list is an upper bound of the JavaScript you ship;
- the C++ standard library of the compiler, and OpenSSL when `webfront_use_updater()` was called before;
- the web engines of the enabled frontends (WebKitGTK with the version of the build machine, the WebView2 SDK and runtime,
  macOS's WebKit, CEF), or those given with `ENGINES` (`NONE` for none);
- your `PACKAGE` and `SYSTEM` entries.

Licenses are those the sources declare, or yours (`LICENSE`, `LICENSES`); the others are `NOASSERTION`, and nothing is
concluded. It is not a scan of the binary and not a statement of compliance. Set `SOURCE_DATE_EPOCH` for the same bytes from
the same inputs.

## Elsewhere

- WebKitGTK sandbox profile: [WebKitGTK](WEBKITGTK.md).
- Embedding the interface in the executable: [embedded assets](EMBEDDED_ASSETS.md) and `wf embed`.
