#!/bin/bash
# Runs the shared Jasmine specs over the direct view of an iOS application on a booted simulator; its status is that of the specs.
#   RunUIKitJasmine.sh <webfront_uikit_jasmine.app> <pages> [simulator name or UDID, default: booted]
# <pages> is the `pages` directory of the prepared copy of test/web/suite, which the desktop case DirectSuitePages completes
# (test/cmake/PrepareDirectSuite.cmake). It goes in the bundle; the video of the range specs stays in the sources of the build machine.
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
app=$1; pages=$2; device=${3:-booted}
id=org.webfront.tests.uikit-jasmine
[ -f "$pages/direct/app.js" ] || { echo "no built specs in $pages/direct"; exit 1; }
out=$(mktemp -d)
rm -rf "$app/suite"
mkdir -p "$app/suite"
cp -R "$pages" "$app/suite/pages"
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id"
for _ in $(seq 1 330); do
    [ -f "$out/uikit-jasmine.status" ] && break
    sleep 1
done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
[ -f "$out/uikit-jasmine.txt" ] && cat "$out/uikit-jasmine.txt"
[ -f "$out/uikit-jasmine.status" ] || { echo "the application gave no verdict"; exit 1; }
exit "$(cat "$out/uikit-jasmine.status")"
