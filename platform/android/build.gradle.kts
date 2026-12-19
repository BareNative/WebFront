// The Android host of WebFront (ADR-033): an AAR with the Java classes of the host and the headers of the library, which Prefab
// exposes to the application's own CMake as a header-only module. Nothing is compiled in advance: the application's NDK build compiles
// the C++ it uses. Build it from an installation, with test/mobile/RunAndroidConsumer.sh, or by hand (docs/DISTRIBUTION.md):
//   cmake --install <build> --prefix <prefix> --component WebFront
//   cmake -DWEBFRONT_PREFIX=<prefix> -DWEBFRONT_ANDROID_PACKAGE_DIR=<package> -P cmake/packaging/android/WebFrontAndroidPackage.cmake
//   ANDROID_HOME=<sdk> gradle -PwebfrontPackage=<package> -PwebfrontRepository=<maven directory> :webfront:publish
// Gradle 9 and a JDK 17 or later with javac.
plugins {
    id("com.android.library") version "9.5.3" apply false
}
