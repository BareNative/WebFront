#!/bin/bash
# Installs the spike on the booted simulator, runs it in one mode and prints its two reports.
#   run.sh <WebFrontIosSpike.app> <direct|loopback> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
app=$1; mode=$2; device=${3:-booted}
out=$(mktemp -d)
xcrun simctl install "$device" "$app"
xcrun simctl terminate "$device" org.webfront.IosSpike 2>/dev/null || true
SIMCTL_CHILD_SPIKE_MODE=$mode SIMCTL_CHILD_SPIKE_OUT=$out xcrun simctl launch "$device" org.webfront.IosSpike >/dev/null
for _ in $(seq 1 180); do [ -f "$out/native-to-js.json" ] && break; sleep 1; done
xcrun simctl terminate "$device" org.webfront.IosSpike 2>/dev/null || true
cat "$out/report.json"; echo; cat "$out/native-to-js.json" 2>/dev/null || echo "(no native-to-js.json)"; echo
