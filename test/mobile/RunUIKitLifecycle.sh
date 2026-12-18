#!/bin/bash
# Runs the UIKitLifecycle application on a booted simulator and checks what C++ saw: a lost web content process, a pending call that fails
# as a lost connection, the page reloaded as a new UI, the system's background, memory warning and foreground.
#   RunUIKitLifecycle.sh <webfront_uikit_lifecycle.app> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
app=$1; device=${2:-booted}
id=org.webfront.tests.uikit-lifecycle
out=$(mktemp -d)
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id" >/dev/null
for _ in $(seq 1 90); do [ -f "$out/uikit-lifecycle.txt" ] && break; sleep 1; done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
[ -f "$out/uikit-lifecycle.txt" ] || { echo "the application did not report"; exit 1; }
report=$(cat "$out/uikit-lifecycle.txt"); echo "$report"
status=0
for piece in "first=connected" "pendingFailed=true" "pendingOutcome=failed-as-lost" "reloaded=second-ui" "hellos=2" "newUiAnswers=42" \
             "afterResume=1" "hellosAfterResume=2"; do
    case ";$report" in *";$piece"*) ;; *) echo "missing: $piece"; status=1 ;; esac
done
# The system also told the foreground of the launch before the test sent the application to the background and back.
case "$report" in *"background,memory,foreground,;"*) ;; *) echo "missing: events ...background,memory,foreground"; status=1 ;; esac
case ";$report" in *";lost="*) ;; *) echo "missing: lost=<reason>"; status=1 ;; esac
exit $status
