#!/bin/bash
# Runs the shared Jasmine specs over the direct view of an Android application on the connected emulator or device; its status is that of the
# specs. The application is built from the AAR of WebFront and the callbacks of test/web.
#   RunAndroidJasmine.sh <pages> [adb serial]
# <pages> is the `pages` directory of the prepared copy of test/web/suite, which the desktop case DirectSuitePages completes
# (test/cmake/PrepareDirectSuite.cmake). Needs what RunAndroidConsumer.sh needs.
set -euo pipefail
pages=$1
adb=${ADB:-adb}
[ -n "${2:-}" ] && adb="$adb -s $2"
gradle=${GRADLE:-gradle}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=${WEBFRONT_CONSUMER_WORK:-$(mktemp -d)}
package=org.webfront.jasmine
archive=/data/local/tmp/webfront-suite.tar  # on the device
[ -f "$pages/direct/app.js" ] || { echo "no built specs in $pages/direct"; exit 1; }
echo "work directory: $work"

source "$here/AndroidAar.sh"
publish_aar "$repo" "$work"
copy="$work/jasmine"
rm -rf "$copy" && cp -R "$here/android-jasmine" "$copy"
[ -f "$repo/platform/android/local.properties" ] && cp "$repo/platform/android/local.properties" "$copy/local.properties" || true
(cd "$copy" && $gradle -PwebfrontRepository="$work/maven" -PwebfrontVersion="$version" -PwebfrontSources="$repo" ${WEBFRONT_CONSUMER_ABIS:+-PconsumerAbis=$WEBFRONT_CONSUMER_ABIS} :app:assembleDebug)

# The document root: the pages, and the video of the range specs beside them.
rm -rf "$work/suite" && mkdir -p "$work/suite"
cp -R "$pages" "$work/suite/pages"
cp "$repo/test/web/fixtures/media/seek.webm" "$work/suite/"
tar -C "$work" -cf "$work/suite.tar" suite

cleanup() {
    [ -z "${density+set}" ] || $adb shell wm density "${density:-reset}" </dev/null >/dev/null 2>&1 || true
    $adb shell am force-stop $package </dev/null >/dev/null 2>&1 || true
    $adb shell rm -f "$archive" </dev/null >/dev/null 2>&1 || true
}
trap cleanup EXIT
$adb install -r "$copy/app/build/outputs/apk/debug/app-debug.apk" >/dev/null
$adb shell pm clear $package </dev/null >/dev/null 2>&1 || true
$adb push "$work/suite.tar" "$archive" >/dev/null
$adb shell "run-as $package mkdir -p files && run-as $package tar -C files -xf $archive" </dev/null
# Two pixels of the screen for one of the page: the specs expect whole positions, and a scroll stops on a pixel of the screen.
density=$($adb shell wm density </dev/null | tr -d '\r' | sed -n 's/^Override density: //p')  # what the device had, given back at the end
$adb shell wm density 320 </dev/null >/dev/null
$adb logcat -c </dev/null || true
$adb shell am start -W -n $package/.JasmineActivity </dev/null >/dev/null
status=
for _ in $(seq 1 330); do
    status=$($adb shell run-as $package cat files/jasmine.status </dev/null 2>/dev/null | tr -d '\r' || true)
    [ -n "$status" ] && break
    sleep 1
done
$adb shell run-as $package cat files/jasmine.txt </dev/null 2>/dev/null || true
if [ "$status" != 0 ]; then
    [ -n "$status" ] || echo "the application gave no verdict"
    $adb logcat -d </dev/null | grep -E ' (WebFront|chromium|AndroidRuntime|DEBUG|libc) *:' | tail -60 || true
    exit 1
fi
