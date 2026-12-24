#!/bin/bash
# Installs the direct view test application on the connected emulator or device and drives its web behaviours test from outside, as a person would:
# the boxes of alert, confirm, prompt and beforeunload are answered by their buttons, the back button goes through the page's history before the
# application, a file chooser opens and is cancelled, a download is saved, the keyboard takes its place. The page reports what it got and the
# script checks it (RunAndroidDirectView.sh builds the application; docs/ANDROID.md, docs/FRONTENDS.md).
#   RunAndroidBehaviours.sh <app-debug.apk> [adb serial]
set -euo pipefail
apk=$1
adb=${ADB:-adb}
[ -n "${2:-}" ] && adb="$adb -s $2"
package=org.webfront.directview
activity=$package/.BehavioursActivity
downloads=/sdcard/Android/data/$package/files/Download

cleanup() {
    $adb shell settings put secure show_ime_with_hard_keyboard 0 </dev/null >/dev/null 2>&1 || true
    $adb shell am force-stop $package </dev/null >/dev/null 2>&1 || true
}
trap cleanup EXIT

report() {
    $adb shell run-as $package cat files/behaviours.txt </dev/null 2>/dev/null | tr -d '\r' || true
}
# Waits until the application's report holds $1.
await() {
    for _ in $(seq 1 60); do
        case "$(report)" in *"$1"*) return 0 ;; esac
        sleep 1
    done
    echo "the application did not reach: $1"
    echo "seen: $(report)"
    $adb logcat -d </dev/null | grep -E 'WebFront|chromium|AndroidRuntime|DEBUG|webfront' | tail -40 || true
    return 1
}
# Presses a button of the dialog on screen (android:id/button1 is its positive button, android:id/button2 its negative one).
press() {
    for _ in $(seq 1 20); do
        $adb shell uiautomator dump /sdcard/wf-ui.xml </dev/null >/dev/null 2>&1 || true
        local bounds
        bounds=$($adb shell cat /sdcard/wf-ui.xml </dev/null 2>/dev/null | tr '>' '\n' | grep "resource-id=\"$1\"" | head -1 \
                 | grep -o 'bounds="\[[0-9]*,[0-9]*\]\[[0-9]*,[0-9]*\]"' | grep -o '[0-9]*' | tr '\n' ' ' || true)
        if [ -n "$bounds" ]; then
            set -- "$1" $bounds
            $adb shell input tap $(( ($2 + $4) / 2 )) $(( ($3 + $5) / 2 )) </dev/null
            return 0
        fi
        sleep 1
    done
    echo "no button $1 on screen"
    return 1
}
# A tap in the middle of the page (a user gesture, which the engine wants for a chooser, a download and a navigation that asks to stay).
tap_page() {
    local size
    size=$($adb shell wm size </dev/null | tr -d '\r' | grep -o '[0-9]*x[0-9]*' | tail -1)
    $adb shell input tap $(( ${size%x*} / 2 )) $(( ${size#*x} / 3 )) </dev/null
}

# Taps until the application reports $1. A tap sent as the window regains the focus (after the system's chooser, say) can be lost, and the
# page, which waits for one click, then waits for ever: the tap is repeated every few seconds, and a tap the page took is not repeated
# because the report then holds $1.
tap_until() {
    local _
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        tap_page
        for _ in 1 2 3 4 5 6; do
            case "$(report)" in *"$1"*) return 0 ;; esac
            sleep 1
        done
    done
    await "$1"
}

$adb install -r "$apk" >/dev/null
$adb shell pm clear $package </dev/null >/dev/null 2>&1 || true
$adb shell rm -rf "$downloads" </dev/null || true
$adb shell settings put secure show_ime_with_hard_keyboard 1 </dev/null
$adb logcat -c </dev/null || true

status=0
$adb shell am start -W -n $activity </dev/null >/dev/null
await "alert=open"
echo "dialogs"
press android:id/button1
await "confirmOk=open"
press android:id/button1
await "confirmCancel=open"
press android:id/button2
await "promptOk=open"
press android:id/button1
await "promptCancel=open"
press android:id/button2

await "history=tap"
tap_page
await "back=waiting"
echo "back: the page's history, then the application"
# The page needs two backs to walk its history. A keyboard that stayed up after a dialog's field takes a back of its own on some devices, so
# the button is pressed until the page has seen both, and no more: the next one is the application's.
for _ in 1 2 3 4 5; do
    $adb shell input keyevent KEYCODE_BACK </dev/null
    sleep 1
    case "$(report)" in *"backInPage="*) break ;; esac
done
await "backInPage="
$adb shell input keyevent KEYCODE_BACK </dev/null
await "backToApplication=true"

await "chooser=tap"
echo "file chooser"
tap_page
sleep 3
chooserTop=$($adb shell dumpsys activity activities </dev/null | tr -d '\r' | grep -E "ResumedActivity|topResumedActivity" | head -2 || true)
echo "top: $chooserTop"
case "$chooserTop" in *documentsui*) ;; *) echo "the system's file chooser did not open"; status=1 ;; esac
$adb shell input keyevent KEYCODE_BACK </dev/null
await "chooserResult=cancelled"

await "download=tap"
echo "download"
tap_until "blobDownload=tap"
saved=$($adb shell "cat $downloads/payload.txt" </dev/null 2>/dev/null | tr -d '\r' || true)
echo "saved: $saved"
tap_page
await "keyboard=tap"
echo "keyboard"
tap_page
await "keyboardResult="
await "beforeUnload=tap"
echo "beforeunload"
tap_page
press android:id/button2
await "done=true"
sleep 1
result=$(report)
echo "$result"

for piece in "microphone=NotAllowedError" "position=code1" "alertDone=true" "confirmOkResult=true" "confirmCancelResult=false" "promptOkResult=dflt" \
             "promptCancelResult=null" "backInPage=1>" "chooserResult=cancelled" "stayed=true" "backToApplication=true"; do
    case ";$result" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
done
case "$result" in *"windowService="*"unsupported"*) ;; *) echo "missing: windowService refused as unsupported"; status=1 ;; esac
[ "$saved" = "downloaded payload" ] || { echo "the download was not saved: '$saved'"; status=1; }
$adb logcat -d </dev/null | grep -q "A download the view cannot read was refused: blob" || { echo "the blob download was not refused and said"; status=1; }
# The page keeps clear of the system bars and of the keyboard: its viewport is smaller than the screen, and smaller still with the keyboard.
case "$result" in
    *"insets="*) inner=${result#*insets=}; inner=${inner%%;*}
                 [ "${inner%/*}" -lt "${inner#*/}" ] || { echo "the page sits under the system bars: $inner"; status=1; } ;;
esac
case "$result" in
    *"keyboardResult="*) keys=${result#*keyboardResult=}; keys=${keys%%;*}
                         [ "${keys#*>}" -lt "${keys%>*}" ] || { echo "the keyboard did not shrink the page: $keys"; status=1; } ;;
esac
[ $status -eq 0 ] && echo "behaviours: dialogs, back, file chooser, download, permissions, keyboard, beforeunload handled"
exit $status
