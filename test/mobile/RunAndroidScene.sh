#!/bin/bash
# Installs the direct view test application on the connected emulator or device and drives its scene test from outside (AndroidSurface.hpp,
# ADR-031): a Vulkan engine draws in the surface of an activity, under the page then beside it, in a SurfaceView then in a TextureView. The
# pixels of the screen are compared with those the engine draws in memory; the surface goes and comes back while the engine draws, the
# activity goes to the background and is recreated by a rotation, then ends and starts again in the same process. Last, the contacts are split
# between the scene and the block of the page that covers it: finger, pen, mouse and wheel, then two fingers of one gesture.
#   RunAndroidScene.sh <app-debug.apk> [adb serial]
set -euo pipefail
apk=$1
adb=${ADB:-adb}
[ -n "${2:-}" ] && adb="$adb -s $2"
package=org.webfront.directview
activity=$package/.SceneActivity
screen=/data/local/tmp/webfront-scene.raw  # on the device

cleanup() {
    upright >/dev/null 2>&1 || true  # what the next test starts from
    $adb shell cmd window user-rotation free </dev/null >/dev/null 2>&1 || true
    order finish 2>/dev/null || true  # as leave() does, without a verdict: the test has its own
    for _ in $(seq 1 20); do
        look
        [ "$(value state)" = detached ] && break
        sleep 0.5
    done
    $adb shell am force-stop $package </dev/null >/dev/null 2>&1 || true
    $adb shell rm -f "$screen" </dev/null >/dev/null 2>&1 || true
}
trap cleanup EXIT

report=
look() { report=$($adb shell run-as $package cat files/scene.txt </dev/null 2>/dev/null | tr -d '\r' || true); }
value() { local rest=";$report"; case "$rest" in *";$1="*) rest=${rest#*";$1="}; echo "${rest%%;*}" ;; esac; }
order() { $adb shell am broadcast -a org.webfront.scene.ORDER -p $package --es order "$1" </dev/null >/dev/null; }
fail() {
    echo "$1"
    look
    echo "seen: $report"
    $adb logcat -d </dev/null | grep -E ' (WebFront|chromium|AndroidRuntime|DEBUG|libc|vulkan) *:' | tail -40 || true
    exit 1
}
# Waits until the values of the report satisfy the test expression $1, where @name stands for a value.
await() {
    local wanted=$1 name text
    for _ in $(seq 1 90); do
        look
        text=$wanted
        while [[ $text =~ @([a-z]+) ]]; do
            name=${BASH_REMATCH[1]}
            text=${text/@$name/\"$(value "$name")\"}
        done
        if [ -n "$report" ] && eval "[ $text ]" 2>/dev/null; then return 0; fi
        sleep 0.5
    done
    fail "the application did not reach: $wanted"
}
# Turns the screen upright under the activity: a rotation asked over the home screen, which does not turn, is undone when it is left, and
# would recreate the activity under test.
upright() {
    local turned
    $adb shell am start -W -n $activity </dev/null >/dev/null
    $adb shell cmd window user-rotation lock 0 </dev/null
    for _ in $(seq 1 30); do
        sleep 1
        turned=$($adb shell dumpsys window displays </dev/null | tr -d '\r')
        grep -q 'mCurrentRotation=ROTATION_0' <<<"$turned" && grep -q 'mUserRotation=ROTATION_0' <<<"$turned" && return 0
    done
    return 1
}
# Ends the activity, waits until its engine and its views have let go of the surface, then ends the process. A process killed while it draws
# in a TextureView leaves fences behind, and the kernel of the emulator (6.6.50) then panics now and then in goldfish_sync_timeline_signal():
# Android starts again under the next test, and adb only says that the device is offline (#1295).
leave() {
    order finish  # not the BACK key, which is lost while the window has no focus yet
    await '@state = detached'
    $adb shell am force-stop $package </dev/null
}
# Takes a picture of the screen and prints, for each place x,y given, a line of its red, green and blue: 16 bytes of header, whose first
# four are the width, then rows of R, G, B, A. The picture stays on the device: its 2.6 MB cut the connection of adb to the emulator about
# once in 35, for want of memory for the packets (BootEmulator.sh).
pixels() {
    $adb shell "screencap >$screen && width=\$(od -An -tu4 -N 4 $screen | tr -d ' ') && for each in $*; do
        od -An -tu1 -j \$((16 + (\${each#*,} * width + \${each%,*}) * 4)) -N 3 $screen; done" </dev/null | tr -d '\r'
}
near() {
    local place=$1 red=$2 green=$3 blue=$4 tolerance=$5 r=$6 g=$7 b=$8
    [ $((r > red ? r - red : red - r)) -le "$tolerance" ] && [ $((g > green ? g - green : green - g)) -le "$tolerance" ] && [ $((b > blue ? b - blue : blue - b)) -le "$tolerance" ] \
        || { echo "pixel $place of the screen is $r,$g,$b, not $red,$green,$blue"; return 1; }
}
# The still scene and the block of the page are on the screen, both at once: a frame may still be on its way when the picture is taken.
photograph() {
    local where at block found places colours each x y red green blue r g b
    order still
    await '-n @expected -a -n @block'
    where=$(value expected) at=$(value at) block=$(value block)
    places=$block colours=0,200,100
    for each in $where; do
        IFS=, read -r x y red green blue <<<"$each"
        places="$places $((${at%,*} + x)),$((${at#*,} + y))" colours="$colours $red,$green,$blue"
    done
    for _ in $(seq 1 10); do
        sleep 0.5
        found=$(
            {
                for each in $places; do
                    red=${colours%% *} colours=${colours#* }
                    read -r r g b <&3 || { echo "the screen could not be read at $each"; break; }
                    near "$each" ${red//,/ } 2 "$r" "$g" "$b" || true
                done
            } 3<<<"$(pixels $places)"
        )
        [ -z "$found" ] && break
    done
    order go
    [ -z "$found" ] || fail "$found"
}

$adb install -r "$apk" >/dev/null
for variant in surface-over surface-beside texture-over texture-beside; do
    texture=false beside=false
    case $variant in texture-*) texture=true ;; esac
    case $variant in *-beside) beside=true ;; esac
    upright || fail "the screen did not come back upright"
    await '@state = available'
    leave
    $adb shell pm clear $package </dev/null >/dev/null 2>&1 || true
    $adb logcat -c </dev/null || true
    $adb shell am start -W -n $activity --ez texture $texture --ez beside $beside </dev/null >/dev/null
    await '@state = available -a @presented -ge 10 -a @hellos = 1 -a @proven = 1'

    # How often the window is drawn again while only the scene changes: never for a surface of its own, at each frame for a texture.
    shown=$(value presented)
    $adb shell dumpsys gfxinfo $package reset </dev/null >/dev/null
    sleep 3
    redrawn=$($adb shell dumpsys gfxinfo $package </dev/null | tr -d '\r' | sed -n 's/^Total frames rendered: //p' | head -1)
    look
    echo "$variant: $(($(value presented) - shown)) frames of the engine in 3 s, the window drawn ${redrawn:-?} times ($(value device))"

    photograph
    block=$(value block)
    $adb shell input tap "${block%,*}" "${block#*,}" </dev/null
    await '@touches = 1'

    # Frames submitted before the view was hidden, and counted as presented only when the GPU has finished them, may still arrive:
    # as many as the engine has in flight, VulkanPresenter::Options::framesInFlight. An engine that went on drawing gives more in 2 s.
    inflight=2

    # The view of the scene is hidden while the engine draws, and shown again; the page stays. A SurfaceView loses its surface and makes
    # another, a TextureView keeps the one it has: nothing is presented meanwhile in either.
    for _ in 1 2 3; do
        order hide
        await '@shown = no'
        shown=$(value presented)
        sleep 2
        look
        [ $(($(value presented) - shown)) -le $inflight ] || fail "$(($(value presented) - shown)) frames were presented in a hidden view"
        order show
        await '@shown = yes'
        shown=$(value presented)
        await "@presented -gt $((shown + 2))"
    done
    [ "$(value hellos)" = 1 ] || fail "the page was loaded again with the surface"
    $texture || [ "$(value generation)" = 4 ] || fail "a SurfaceView hidden three times is at generation $(value generation), not 4"

    # In the background nothing is presented; the return shows the same page.
    $adb shell input keyevent KEYCODE_HOME </dev/null
    await '@shown = no'
    shown=$(value presented)
    sleep 2
    look
    [ $(($(value presented) - shown)) -le $inflight ] || fail "$(($(value presented) - shown)) frames were presented in the background"
    $adb shell am start -n $activity --ez texture $texture --ez beside $beside </dev/null >/dev/null 2>&1
    await "@state = available -a @presented -gt $((shown + 5))"
    [ "$(value hellos)" = 1 ] && [ "$(value mounts)" = 1 ] || fail "the return from the background loaded or mounted the page again"

    # A rotation: another activity, the same session, a new view proven, a surface of the new size.
    generation=$(value generation)
    $adb shell cmd window user-rotation lock 1 </dev/null
    await "@mounts = 2 -a @state = available -a @generation -gt $generation -a @hellos = 2 -a @proven = 2"
    size=$(value size)
    [ "${size%x*}" -gt "$((${size#*x} / 2))" ] || fail "the surface is $size after the rotation"
    shown=$(value presented)
    await "@presented -gt $((shown + 5))"
    photograph

    # The end of the activity ends the session; the next activity of the process starts another. The home screen is upright, so the system
    # may create the activity upright first and once more when the screen turns.
    $adb shell input keyevent KEYCODE_BACK </dev/null
    await '@state = detached'
    shown=$(value presented)
    $adb shell am start -n $activity --ez texture $texture --ez beside $beside </dev/null >/dev/null
    await "@mounts -ge 3 -a @state = available -a @hellos -ge 3 -a @presented -gt $((shown + 5))"
    [ "$(value failed)" = 0 ] || fail "$(value failed) frames failed"
    [ "$(value late)" = 0 ] || fail "$(value late) frames were drawn for a surface that is not presentable"
    if $adb logcat -d </dev/null | grep -E 'FATAL EXCEPTION|Fatal signal|still holds the surface'; then fail "the log tells of a failure"; fi
    leave
    echo "$variant: pixels, touch, hidden three times, background, rotation and end"
done
# The contacts split by the regions of the page (AndroidInput.hpp). The block is the page's, the rest of the window the scene's.
upright || fail "the screen did not come back upright"
await '@state = available'
leave
$adb shell pm clear $package </dev/null >/dev/null 2>&1 || true
$adb logcat -c </dev/null || true
$adb shell am start -W -n $activity --ez regions true </dev/null >/dev/null
await '@state = available -a @presented -ge 10 -a @hellos = 1 -a @regions = valid'
# Does $1 (an `input` command whose place is %s) in the block then on the scene, and expects what each saw.
both() {
    local command=$1 page=$2 scene=$3
    order places  # also forgets what was seen
    await '-n @block -a -z @page -a -z @scene'
    local block=$(value block) at=$(value at) size=$(value size)
    $adb shell "input ${command//%s/${block%,*} ${block#*,}}" </dev/null
    await "@page = $page"
    [ -z "$(value scene)" ] || fail "the scene saw what was done in the block of the page: $1"
    $adb shell "input ${command//%s/$((${at%,*} + ${size%x*} / 2)) $((${at#*,} + ${size#*x} / 5))}" </dev/null
    await "@scene = $scene"
    [ "$(value page)" = "$page" ] || fail "the page saw what was done on the scene: $1"
}
split() {
    order places
    await '-n @block -a -z @page -a -z @scene'
    order "$1"
    await "@page = $2 -a @scene = $3"
}
# A mouse without a button goes from the block to the scene. WebView looks at it once a frame: it goes on when the page has seen it, whatever
# the time a frame takes, or the page would see neither its arrival nor its departure.
hover() {
    order places
    await '-n @block -a -z @page -a -z @scene'
    order hover-page
    await '@page = mouse-enter'
    [ -z "$(value scene)" ] || fail "the scene saw the mouse over the block of the page"
    order hover-scene
    await '@page = mouse-enter,mouse-leave -a @scene = mouse-hover'
}
contacts() {
    both 'tap %s' touch-down,touch-up,click touch-down,touch-up
    both 'stylus tap %s' pen-down,pen-up,click pen-down,pen-up
    both 'mouse tap %s' mouse-down,mouse-up,click mouse-down,mouse-up
    both 'mouse scroll %s --axis VSCROLL,-1' wheel-down wheel-down
    hover
    split page-second touch-down,touch-up,click touch-down,touch-up
    split page-first touch-down,touch-cancel touch-down,touch-cancel
}
contacts
$adb shell cmd window user-rotation lock 1 </dev/null
await '@mounts = 2 -a @hellos = 2 -a @state = available -a @regions = valid'
size=$(value size)
[ "${size%x*}" -gt "$((${size#*x} / 2))" ] || fail "the surface is $size after the rotation"
contacts
if $adb logcat -d </dev/null | grep -E 'FATAL EXCEPTION|Fatal signal'; then fail "the log tells of a failure"; fi
leave
echo "regions: finger, pen, mouse, wheel and two fingers, upright and turned"
echo "scene: a native surface under the page and beside it, in a SurfaceView and in a TextureView"
