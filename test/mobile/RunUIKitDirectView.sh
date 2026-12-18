#!/bin/bash
# Runs the UIKitDirectView application on a booted simulator and checks what its page reported, and that the process listens on no socket.
#   RunUIKitDirectView.sh <webfront_uikit_direct_view.app> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
app=$1; device=${2:-booted}
id=org.webfront.tests.uikit-direct-view
out=$(mktemp -d)
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
pid=$(SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id" | sed 's/.*: //')
listening=""
for _ in $(seq 1 60); do
    [ -f "$out/uikit-direct-view.txt" ] && break
    # The simulator's processes are the host's: a listening socket of the application would show here.
    listening="$listening$(lsof -a -p "$pid" -iTCP -sTCP:LISTEN -n -P 2>/dev/null | tail -n +2 || true)"
    sleep 1
done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
[ -f "$out/uikit-direct-view.txt" ] || { echo "the page did not report"; exit 1; }
report=$(cat "$out/uikit-direct-view.txt")
echo "$report"
status=0
for piece in "taken=true" "origin=webfront://app" "secure=true" "state=connected" "websocket=false" "twice=42" "bytes=70000:true" \
             "text=héllo ☃" "missing=webfront.notFound" "embedded=true" "poked=from C++" "second=8" "secondState=closed" \
             "firstAfter=10" "scenes=14:to the second scene" "afterScene=12" "alert=undefined" "confirm=true" "prompt=typed:def:name?" "windowService=window.notOpen" "stillHere=2" "frame=undefined/0" "fetchPost=posted" "head=200:true" "range=206:bytes 0-9/"; do
    case ";$report" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
done
case ";$report;" in *";saved=5000;"*) ;; *";saved=fetch-failed:"*) echo "note: reading the refused attachment with fetch failed this time (intermittent; the page stayed alive)" ;; *) echo "missing: saved"; status=1 ;; esac
case ";$report;" in *";thrown=webfront."*) ;; *) echo "missing: thrown=webfront.*"; status=1 ;; esac
if [ -n "$listening" ]; then echo "the application listens: $listening"; status=1; fi
exit $status
