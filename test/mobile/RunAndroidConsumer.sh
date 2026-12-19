#!/bin/bash
# Builds the Android AAR of WebFront from an installation, publishes it to a Maven directory, builds the consumer project from that
# directory only (outside the repository: it sees a Maven repository and nothing else), then runs it on the connected emulator or device.
#   RunAndroidConsumer.sh [adb serial]
# Needs ANDROID_HOME (platform-tools, NDK 30.0.14904198, CMake 3.31.6), JAVA_HOME (a JDK 17 or later with javac), Gradle 9 as `gradle`
# (or GRADLE), CMake and Ninja, and network access for the first configure (pinned dependencies) and for Gradle's plugins.
set -euo pipefail
adb=${ADB:-adb}
[ -n "${1:-}" ] && adb="$adb -s $1"
gradle=${GRADLE:-gradle}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=${WEBFRONT_CONSUMER_WORK:-$(mktemp -d)}
echo "work directory: $work"

# 1. The installation, made by a host build of the repository, and the content of the AAR written from it.
cmake -S "$repo" -B "$work/host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_BUILD_EXAMPLES=OFF >/dev/null
cmake --install "$work/host" --prefix "$work/prefix" --component WebFront >/dev/null
cmake -DWEBFRONT_PREFIX="$work/prefix" -DWEBFRONT_ANDROID_PACKAGE_DIR="$work/package" -P "$repo/cmake/packaging/android/WebFrontAndroidPackage.cmake"
version=$(sed -n 's/.*version *= *"\([^"]*\)".*/\1/p' "$work/package/include/webfront/WebFront.hpp" | head -1)

# 2. The AAR, published to a Maven directory.
(cd "$repo/platform/android" && $gradle -PwebfrontPackage="$work/package" -PwebfrontRepository="$work/maven" :webfront:publish)
aar="$work/maven/org/webfront/webfront/$version/webfront-$version.aar"
[ -f "$aar" ] || { echo "the AAR was not published: $aar"; exit 1; }
# Headers only: no compiled library may be in the package (ADR-033).
if unzip -l "$aar" | grep -E '\.(so|a)$'; then echo "the AAR holds a compiled library"; exit 1; fi

# The licenses of what the headers bundle (WebFront, stdnet, stdexec) travel in the AAR.
unzip -p "$aar" classes.jar >"$work/classes.jar"
for license in LICENSE stdnet-LICENSE stdexec-LICENSE.txt; do
    unzip -l "$work/classes.jar" | grep -q "META-INF/licenses/WebFront/$license" || { echo "the AAR holds no $license"; exit 1; }
done

# 3. The consumer, built from the Maven directory alone.
copy="$work/consumer"
rm -rf "$copy" && cp -R "$here/android-consumer" "$copy"
[ -f "$repo/platform/android/local.properties" ] && cp "$repo/platform/android/local.properties" "$copy/local.properties" || true
(cd "$copy" && $gradle -PwebfrontRepository="$work/maven" -PwebfrontVersion="$version" ${WEBFRONT_CONSUMER_ABIS:+-PconsumerAbis=$WEBFRONT_CONSUMER_ABIS} :app:assembleDebug)

# 4. It runs: its native library reports the version of the headers of the AAR, which the host accepts, and refuses another.
package=org.webfront.consumer
$adb install -r "$copy/app/build/outputs/apk/debug/app-debug.apk" >/dev/null
$adb shell run-as $package rm -f files/consumer.txt 2>/dev/null || true
$adb shell am start -W -n $package/.MainActivity >/dev/null
result=""
for _ in $(seq 1 60); do
    result=$($adb shell run-as $package cat files/consumer.txt 2>/dev/null | tr -d '\r' || true)
    [ -n "$result" ] && break
    sleep 1
done
$adb shell am force-stop $package
[ "$result" = "consumer=$version" ] || { echo "the consumer reported '$result', expected consumer=$version"; exit 1; }
echo "consumer=$version from the AAR; headers only, one release"
