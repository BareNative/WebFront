#!/bin/bash
# Builds the Android AAR of WebFront from an installation, builds an application from it alone (outside the repository) whose page, resources
# and bridge go through AndroidWebViewFrontend, runs it on the connected emulator or device and checks what its page reported, that the
# application holds no permission and that its process listens on no socket (ADR-017), then runs its lifecycle test (RunAndroidLifecycle.sh).
#   RunAndroidDirectView.sh [adb serial]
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

copy="$work/direct-view"
rm -rf "$copy" && cp -R "$here/android-direct-view" "$copy"
cp "$repo/js/regions/index.mjs" "$copy/app/src/main/assets/www/regions.mjs"
[ -f "$repo/platform/android/local.properties" ] && cp "$repo/platform/android/local.properties" "$copy/local.properties" || true
(cd "$copy" && $gradle -PwebfrontRepository="$work/maven" -PwebfrontVersion="$version" -PsceneSources="$repo/examples" ${WEBFRONT_CONSUMER_ABIS:+-PconsumerAbis=$WEBFRONT_CONSUMER_ABIS} :app:assembleDebug)

package=org.webfront.directview
$adb install -r "$copy/app/build/outputs/apk/debug/app-debug.apk" >/dev/null
$adb shell pm clear $package >/dev/null 2>&1 || true
$adb logcat -c || true
$adb shell am start -W -n $package/.MainActivity >/dev/null
report=""
for _ in $(seq 1 90); do
    report=$($adb shell run-as $package cat files/direct-view.txt 2>/dev/null | tr -d '\r' || true)
    [ -n "$report" ] && break
    sleep 1
done

status=0
if [ -z "$report" ]; then
    echo "the page did not report"; $adb logcat -d | grep -E 'WebFront|chromium|AndroidRuntime|DEBUG|webfront' | tail -40
    status=1
else
    echo "$report"
fi

# No permission, and no listening socket in the process (a socket of the application's uid in state LISTEN, 0A, in /proc/net).
uid=$($adb shell pm list packages -U $package </dev/null | tr -d '\r' | sed -n "s/^package:$package uid://p")
permissions=$($adb shell dumpsys package $package </dev/null)
if grep -q 'android.permission.INTERNET' <<<"$permissions"; then echo "the application holds android.permission.INTERNET"; status=1; fi
[ -n "$uid" ] || { echo "no uid for $package"; status=1; }
listening=$($adb shell "cat /proc/net/tcp /proc/net/tcp6 /proc/net/udp /proc/net/udp6" </dev/null | tr -d '\r' | awk -v uid="$uid" '$4 == "0A" && $8 == uid' || true)
if [ -n "$listening" ]; then echo "the application listens: $listening"; status=1; fi
$adb shell am force-stop $package

for piece in "taken=true" "origin=https://appassets.androidplatform.net" "secure=true" "portHidden=true" "state=connected" "websocket=false" "twice=42" \
             "bytes=70000:true" "bytes1m=1048576:true" "text=héllo ☃ 😀" "missing=webfront.notFound" "embedded=true" "poked=from C++" "second=8" "secondState=closed" \
             "firstAfter=10" "frame=undefined" "head=200:$(stat -c %s "$copy/app/src/main/assets/www/direct.mjs"):application/javascript" "range=206:bytes 0-9/" \
             "ranges=true,true,true,true,true,true" "notFound=404"; do
    case ";$report" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
done
case ";$report;" in *";thrown=webfront."*) ;; *) echo "missing: thrown=webfront.*"; status=1 ;; esac
# Where the WebView carries ArrayBuffers (the emulator's does) the bytes of the bridge cross as bytes, which the host says in the log.
$adb logcat -d | grep -q "WebFront: Bridge transport: binary" || { echo "the bridge did not use ArrayBuffer messages"; status=1; }
case "$report" in *"bytes1mMs="*) echo "1 MiB echoed in $(echo "$report" | grep -o 'bytes1mMs=[0-9]*' | cut -d= -f2) ms" ;; esac
[ $status -eq 0 ] && echo "direct view: the page, its resources and its bridge, no permission, no listening socket"
# The same application, built once, also carries the lifecycle test: its own activity, driven from outside by RunAndroidLifecycle.sh.
"$here/RunAndroidLifecycle.sh" "$copy/app/build/outputs/apk/debug/app-debug.apk" ${1:-} || status=1
# And the web behaviours test: dialogs, the way back, files, downloads, permissions, the keyboard.
"$here/RunAndroidBehaviours.sh" "$copy/app/build/outputs/apk/debug/app-debug.apk" ${1:-} || status=1
# And the scene test: a native surface under the page and beside it, through its losses, the background and a rotation.
"$here/RunAndroidScene.sh" "$copy/app/build/outputs/apk/debug/app-debug.apk" ${1:-} || status=1
exit $status
