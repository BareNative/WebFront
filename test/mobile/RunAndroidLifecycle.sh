#!/bin/bash
# Installs the direct view test application on the connected emulator or device and drives its lifecycle test from outside, as the system would:
# the render process of its view ends, it goes to the background and receives a memory trim, its activity is recreated by a rotation, and its process
# is killed and the task is restored. The application reports what C++ saw (RunAndroidDirectView.sh builds it; ADR-004, ADR-006, docs/ANDROID.md).
#   RunAndroidLifecycle.sh <app-debug.apk> [adb serial]
set -euo pipefail
apk=$1
adb=${ADB:-adb}
[ -n "${2:-}" ] && adb="$adb -s $2"
package=org.webfront.directview
activity=$package/.LifecycleActivity

cleanup() {
    $adb shell settings put system user_rotation 0 </dev/null >/dev/null 2>&1 || true
    $adb shell settings put system accelerometer_rotation 1 </dev/null >/dev/null 2>&1 || true
    $adb shell am force-stop $package </dev/null >/dev/null 2>&1 || true
}
trap cleanup EXIT

read_file() {
    $adb shell run-as $package cat "files/$1" </dev/null 2>/dev/null | tr -d '\r' || true
}
# Waits until the application's report holds $1 (what it has seen so far is in <file>.partial until it finishes).
await() {
    local piece=$1 file=${2:-lifecycle.txt}
    for _ in $(seq 1 120); do
        case "$(read_file "$file.partial")" in *"$piece"*) return 0 ;; esac
        sleep 1
    done
    echo "the application did not reach: $piece"
    echo "seen: $(read_file "$file.partial")"
    $adb logcat -d </dev/null | grep -E 'WebFront|chromium|AndroidRuntime|DEBUG|webfront' | tail -40 || true
    return 1
}

$adb install -r "$apk" >/dev/null
$adb shell pm clear $package </dev/null >/dev/null 2>&1 || true
$adb shell settings put system accelerometer_rotation 0 </dev/null
$adb shell settings put system user_rotation 0 </dev/null
$adb logcat -c </dev/null || true

status=0
$adb shell am start -W -n $activity </dev/null >/dev/null
await "A=waiting"
echo "render process: ended"
$adb shell am broadcast -a org.webfront.lifecycle.CRASH -p $package </dev/null >/dev/null
await "B=waiting"
echo "background, memory trim, foreground"
$adb shell input keyevent KEYCODE_HOME </dev/null
sleep 2
$adb shell am send-trim-memory $package RUNNING_CRITICAL </dev/null
sleep 1
$adb shell am start -n $activity </dev/null >/dev/null
await "C=waiting"
echo "rotation: the activity is recreated"
$adb shell settings put system user_rotation 1 </dev/null
await "D=waiting"
sleep 1
report=$(read_file lifecycle.txt)
echo "$report"

for piece in "first=connected" "renderLostCall=failed-as-lost" "renderReloaded=second-ui" "renderNewUiAnswers=42" "renderUis=1" \
             "afterResume=1" "hellosAfterResume=2" "resumeUis=1" "rotationCall=failed-as-lost" "recreated=third-ui" "rotationUis=1" \
             "destroyedTold=true" "sameAppId=true" "afterRotation=5" "counter=11"; do
    case ";$report" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
done
case ";$report" in *";lost=the render process"*) ;; *) echo "missing: lost=the render process ..."; status=1 ;; esac
case "$report" in *"background,memory,foreground,"*) ;; *) echo "missing: events ...background,memory,foreground"; status=1 ;; esac

# The process dies while the application is in the background; the system restores the task with the state the activity saved.
echo "process death: the task is restored"
$adb shell input keyevent KEYCODE_HOME </dev/null
# `am kill` ends only a process that the system can already do without: on a slow emulator the activity is still leaving the screen, and the
# process that stays would restore nothing. Ask again until it is gone.
gone=
for _ in $(seq 1 30); do
    sleep 1
    $adb shell am kill $package </dev/null
    [ -z "$($adb shell pidof $package </dev/null | tr -d '\r')" ] && { gone=yes; break; }
done
[ -n "$gone" ] || { echo "the process stayed alive in the background"; exit 1; }
$adb shell am start -n $activity </dev/null >/dev/null
if await "restoredUi=" lifecycle-restored.txt; then
    sleep 1
    restored=$(read_file lifecycle-restored.txt)
    echo "$restored"
    for piece in "restoredCounter=11" "restoredUi=connected" "pageGot=11"; do
        case ";$restored" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
    done
else
    status=1
fi
[ $status -eq 0 ] && echo "lifecycle: render process, background, rotation and process death handled"
exit $status
