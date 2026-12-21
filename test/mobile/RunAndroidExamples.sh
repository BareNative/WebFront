#!/bin/bash
# Builds the Android AAR of WebFront from an installation, publishes it to a Maven directory, builds the examples of examples/android from that
# directory only (outside the repository: it sees a Maven repository and nothing else) and runs Hello World on the connected emulator or device:
# its page calls the application, which writes the answer to a file. The Game of Life is built and started too when LIFE_ASSETS names the
# LifeUI.hpp that `wf embed` generated (README walkthrough).
#   RunAndroidExamples.sh [adb serial]
# WEBFRONT_EXAMPLES_VARIANT=release builds, installs and starts the production builds instead (minified, stripped, not debuggable): the
# answer of Hello World is read through `run-as`, which a release refuses, so only that each application starts and does not crash is
# checked, and the sizes of the APKs are printed.
# Needs what RunAndroidConsumer.sh needs.
set -euo pipefail
adb=${ADB:-adb}
[ -n "${1:-}" ] && adb="$adb -s $1"
gradle=${GRADLE:-gradle}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=${WEBFRONT_CONSUMER_WORK:-$(mktemp -d)}
echo "work directory: $work"

source "$here/AndroidAar.sh"
publish_aar "$repo" "$work"

copy="$work/examples"
rm -rf "$copy" && cp -R "$repo/examples/android" "$copy"
[ -f "$repo/platform/android/local.properties" ] && cp "$repo/platform/android/local.properties" "$copy/local.properties" || true
variant=${WEBFRONT_EXAMPLES_VARIANT:-debug}
[ "$variant" = debug ] || [ "$variant" = release ] || { echo "WEBFRONT_EXAMPLES_VARIANT is debug or release, not '$variant'"; exit 1; }
Variant=$(echo "${variant:0:1}" | tr a-z A-Z)${variant:1}
life=()
tasks=(:hello:assemble$Variant)
if [ -n "${LIFE_ASSETS:-}" ]; then
    life=(-PlifeAssets="$LIFE_ASSETS" -PlifeSources="$repo/examples/life")
    tasks+=(:life:assemble$Variant)
fi
(cd "$copy" && $gradle -PwebfrontRepository="$work/maven" -PwebfrontVersion="$version" ${WEBFRONT_CONSUMER_ABIS:+-Pabis=$WEBFRONT_CONSUMER_ABIS} ${life[@]+"${life[@]}"} "${tasks[@]}")

package=org.webfront.examples.hello
hello_apk="$copy/hello/build/outputs/apk/$variant/hello-$variant.apk"
$adb install -r "$hello_apk" >/dev/null
if [ "$variant" = release ]; then
    $adb logcat -c || true
    $adb shell am start -W -n $package/.HelloActivity >/dev/null
    sleep 8
    $adb shell pidof $package >/dev/null || { echo "Hello World is not running"; $adb logcat -d | grep -E 'AndroidRuntime|WebFront' | tail -30 || true; exit 1; }
    if $adb logcat -d | grep -q 'FATAL EXCEPTION'; then echo "Hello World crashed"; exit 1; fi
    $adb shell am force-stop $package
    echo "Android examples: the release build of Hello World started ($(stat -c %s "$hello_apk") bytes)"
else
    $adb shell run-as $package rm -f files/hello.txt 2>/dev/null || true
    $adb shell am start -W -n $package/.HelloActivity >/dev/null
    result=""
    for _ in $(seq 1 60); do
        result=$($adb shell run-as $package cat files/hello.txt 2>/dev/null | tr -d '\r' || true)
        [ -n "$result" ] && break
        sleep 1
    done
    $adb shell am force-stop $package
    [ "$result" = "consumer=42" ] || { echo "Hello World reported '$result', expected consumer=42"; $adb logcat -d | grep -E 'AndroidRuntime|WebFront|chromium' | tail -30 || true; exit 1; }
    echo "Android examples: Hello World answered 2 x 21 = 42 through the page and the bridge"
fi

if [ -n "${LIFE_ASSETS:-}" ]; then
    life_package=org.webfront.examples.life
    life_apk="$copy/life/build/outputs/apk/$variant/life-$variant.apk"
    $adb install -r "$life_apk" >/dev/null
    $adb logcat -c || true
    $adb shell am start -W -n $life_package/.LifeActivity >/dev/null
    sleep 8
    $adb shell pidof $life_package >/dev/null || { echo "the Game of Life is not running"; $adb logcat -d | grep -E 'AndroidRuntime|WebFront' | tail -30 || true; exit 1; }
    if $adb logcat -d | grep -q 'FATAL EXCEPTION'; then echo "the Game of Life crashed"; exit 1; fi
    $adb shell am force-stop $life_package
    echo "Android examples: the Game of Life started with its interface embedded ($variant, $(stat -c %s "$life_apk") bytes)"
fi
