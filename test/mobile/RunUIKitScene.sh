#!/bin/bash
# Runs the UIKitScene application on a booted simulator, with the page over the scene then beside it (UIKitSurface.hpp, ADR-031): a Metal
# engine draws in the layer of a view controller. Its pixels are compared with those of the screen; another application takes the screen and
# gives it back; the view is resized, its controller replaced, its scene disconnected.
#   RunUIKitScene.sh <webfront_uikit_scene.app> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
app=$1; device=${2:-booted}
id=org.webfront.tests.uikit-scene
status=0

# Compares "x,y,red,green,blue" points with a BMP of the screen. The simulator converts the colours to those of its display: 48 of 255.
compare() {
    python3 - "$1" "$2" <<'PYTHON'
import struct, sys
data = open(sys.argv[1], 'rb').read()
start, = struct.unpack_from('<I', data, 10)
width, height, _, bits, compression = struct.unpack_from('<iiHHI', data, 18)
shifts = (16, 8, 0)
if compression == 3:
    shifts = tuple((mask & -mask).bit_length() - 1 for mask in struct.unpack_from('<III', data, 54))
stride, wrong, points = (width * bits // 8 + 3) // 4 * 4, 0, open(sys.argv[2]).read().split()
for point in points:
    x, y, *colour = map(int, point.split(','))
    row = height - 1 - y if height > 0 else y
    pixel = int.from_bytes(data[start + row * stride + x * bits // 8:][:bits // 8], 'little')
    seen = [pixel >> shift & 255 for shift in shifts]
    far = max(abs(a - b) for a, b in zip(colour, seen)) > 48
    wrong += far
    print(f'  {x},{y}: drawn {colour}, on the screen {seen}{" WRONG" if far else ""}')
sys.exit(1 if wrong or len(points) < 6 else 0)
PYTHON
}

# After a wrong capture, which stays a failure: keeps it in WEBFRONT_TEST_CAPTURES (a job may stop before its end), then says what the
# application knew, when the scene came to the screen, and when the system opened and showed the application.
explain() {
    if [ -n "${WEBFRONT_TEST_CAPTURES:-}" ]; then
        mkdir -p "$WEBFRONT_TEST_CAPTURES"
        sips -s format png "$out/screen.bmp" --out "$WEBFRONT_TEST_CAPTURES/uikit-scene-$layout.png" >/dev/null || true
    fi
    echo "$layout, the application so far, at $(date +%T): $(tr -d '\n' < "$out/partial.txt")"
    local since=$SECONDS later="not in 20 s"
    while [ $((SECONDS - since)) -lt 20 ]; do
        xcrun simctl io "$device" screenshot --type=bmp "$out/later.bmp" >/dev/null 2>&1 || true
        if compare "$out/later.bmp" "$out/expected.txt" >/dev/null 2>&1; then later="$((SECONDS - since)) s later"; break; fi
        sleep 0.5
    done
    echo "$layout, the scene on the screen: $later"
    xcrun simctl spawn "$device" log show --last 180s --style compact --info \
        --predicate 'process == "SpringBoard" AND eventMessage CONTAINS "uikit-scene" AND (category == "SceneDeactivation" OR eventMessage BEGINSWITH "Executing request" OR eventMessage CONTAINS "lifecycle state did change")' 2>&1 | cut -c1-300 | tail -n 60 || true
}

for layout in over beside; do
    out=$(mktemp -d)
    xcrun simctl terminate "$device" "$id" 2>/dev/null || true
    xcrun simctl install "$device" "$app"
    SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out SIMCTL_CHILD_WEBFRONT_TEST_LAYOUT=$layout xcrun simctl launch "$device" "$id" >/dev/null
    for _ in $(seq 1 240); do
        [ -f "$out/scene.txt" ] && break
        if [ -f "$out/ask-pixels" ] && [ ! -f "$out/done-pixels" ]; then
            sleep 1  # the last frames of the still scene reach the screen
            xcrun simctl io "$device" screenshot --type=bmp "$out/screen.bmp" >/dev/null 2>&1
            echo "$layout: the scene on the screen"
            compare "$out/screen.bmp" "$out/expected.txt" || { echo "the screen does not show the scene"; status=1; explain; }
            touch "$out/done-pixels"
        fi
        if [ -f "$out/ask-leave" ] && [ ! -f "$out/left" ]; then
            touch "$out/left"
            xcrun simctl launch "$device" com.apple.Preferences >/dev/null
            sleep 3  # in the background, whether or not the system lets the application run there
            xcrun simctl launch "$device" "$id" >/dev/null
        fi
        sleep 0.5
    done
    xcrun simctl terminate "$device" "$id" 2>/dev/null || true
    [ -f "$out/scene.txt" ] || { echo "$layout: the application did not finish"; cat "$out/partial.txt" 2>/dev/null || true; status=1; continue; }
    report=$(tr -d '\n' < "$out/scene.txt")
    echo "$layout: $report"
    wanted="drawn=yes page=yes still=yes pixels=yes left=yes idle=yes quiet=yes returned=yes same=yes resized=yes remounted=yes detached=yes views=0"
    [ "$layout" = over ] && wanted="$wanted regions=yes sceneView=WebFrontSceneTouches touches=touch-down,touch-move,touch-up,pen-down-pressed,pen-cancel-pressed,"
    for piece in $wanted; do
        case ";$report" in *";$piece;"*) ;; *) echo "$layout, missing: $piece"; status=1 ;; esac
    done
    case ";$report" in
        *";remounted=yes;"*) ;;
        *)  # what WebKit did of the second page: its process, its navigation, its resources; and what became of the launch of that process, from
            # the request to the process and back. RunningBoard was seen to launch one process at a time (iOS 26.5): every launch is shown, since a long one holds the next.
            echo "$layout: WebKit and the launches of the system in the last minute"
            webkit='process == "webfront_uikit_scene" AND subsystem == "com.apple.WebKit" AND category IN {"Loading", "ResourceLoading", "Process"}'
            asked='process IN {"webfront_uikit_scene", "runningboardd"} AND subsystem == "com.apple.extensionkit" AND category == "launch"'
            launched='process == "runningboardd" AND (eventMessage BEGINSWITH "Executing launch request" OR eventMessage CONTAINS ": start ")'
            spawned='process == "launchd_sim" AND subsystem CONTAINS "com.apple.WebKit." AND NOT eventMessage BEGINSWITH "internal event" AND NOT eventMessage BEGINSWITH "job state"'
            answered='process == "webfront_uikit_scene" AND subsystem == "com.apple.runningboard" AND eventMessage CONTAINS "launch request"'
            xcrun simctl spawn "$device" log show --last 60s --style compact --info \
                --predicate "($webkit) OR ($asked) OR ($launched) OR ($spawned) OR ($answered)" 2>&1 | cut -c1-300 | tail -n 600 || true ;;
    esac
    if [ "$layout" = over ]; then
        case ";$report" in *";blockView=page,"*) ;; *) echo "over: the block of the page is not a view of WebKit"; status=1 ;; esac
    fi
    case ";$report" in *";failed=0 "*) ;; *) echo "$layout: frames failed"; status=1 ;; esac
done
exit $status
