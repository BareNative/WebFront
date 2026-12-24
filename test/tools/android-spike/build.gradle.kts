// Prototype of the Android frontend (#1081), a Gradle project of its own, built only when someone measures:
//   ANDROID_HOME=~/Android/Sdk gradle -PspikeAbis=x86_64 :app:assembleRelease     (Gradle 9, a JDK 17 or later with javac, NDK r30, CMake 3.31.6 of the SDK)
//   test/tools/android-spike/run.sh app/build/outputs/apk/release/app-release.apk direct   # or loopback
// It is a spike: no public API, and the build of WebFront does not include it.
plugins {
    id("com.android.application") version "9.5.3" apply false
}
